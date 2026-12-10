// Runs a ROM for a number of frames and saves the last frame as a PNG.
//
//   render_frame <rom.nes> [frames = 60] [out.png = frame.png] [button@frame ...] [sound.wav]
//
// Each button@frame holds that controller-1 button for 4 frames starting at that frame, e.g.
//   render_frame nestest.nes 120 out.png start@30
// Buttons: a b select start up down left right.
// A name ending in .wav also saves the sound of the whole run (48 kHz, 16-bit, mono).
//
// Build from a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /O2 /std:c++17 /W4 tools\render_frame.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:render_frame.exe

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../Nes.h"

namespace
{
    // ---- minimal PNG writer: 8-bit RGB, zlib "stored" (uncompressed) blocks ----
    uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0xFFFFFFFF)
    {
        static uint32_t table[256];
        static bool ready = false;
        if (!ready)
        {
            for (uint32_t n = 0; n < 256; n++)
            {
                uint32_t c = n;
                for (int k = 0; k < 8; k++)
                    c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                table[n] = c;
            }
            ready = true;
        }
        for (size_t i = 0; i < size; i++)
            crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        return crc;
    }

    void putU32(std::vector<uint8_t>& out, uint32_t v)
    {
        out.push_back(static_cast<uint8_t>(v >> 24));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v));
    }

    void putChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
    {
        putU32(out, static_cast<uint32_t>(data.size()));
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        out.insert(out.end(), body.begin(), body.end());
        putU32(out, crc32(body.data(), body.size()) ^ 0xFFFFFFFF);
    }

    bool writePng(const std::string& path, const std::vector<uint8_t>& rgb, int width, int height)
    {
        std::vector<uint8_t> raw;   // each row: filter type 0, then RGB
        for (int y = 0; y < height; y++)
        {
            raw.push_back(0);
            raw.insert(raw.end(), rgb.begin() + y * width * 3, rgb.begin() + (y + 1) * width * 3);
        }

        std::vector<uint8_t> zlib = { 0x78, 0x01 };
        for (size_t pos = 0; pos < raw.size() || pos == 0; )
        {
            size_t len = raw.size() - pos < 65535 ? raw.size() - pos : 65535;
            bool last = pos + len == raw.size();
            zlib.push_back(last ? 1 : 0);
            zlib.push_back(static_cast<uint8_t>(len));
            zlib.push_back(static_cast<uint8_t>(len >> 8));
            zlib.push_back(static_cast<uint8_t>(~len));
            zlib.push_back(static_cast<uint8_t>(~len >> 8));
            zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + len);
            pos += len;
            if (last)
                break;
        }
        uint32_t a = 1, b = 0;   // adler32
        for (uint8_t byte : raw)
        {
            a = (a + byte) % 65521;
            b = (b + a) % 65521;
        }
        putU32(zlib, (b << 16) | a);

        std::vector<uint8_t> png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        std::vector<uint8_t> header;
        putU32(header, static_cast<uint32_t>(width));
        putU32(header, static_cast<uint32_t>(height));
        header.insert(header.end(), { 8, 2, 0, 0, 0 });   // 8-bit, RGB, deflate, no filter, no interlace
        putChunk(png, "IHDR", header);
        putChunk(png, "IDAT", zlib);
        putChunk(png, "IEND", {});

        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        return static_cast<bool>(file);
    }

    bool writeWav(const std::string& path, const std::vector<float>& samples, uint32_t sampleRate)
    {
        std::vector<uint8_t> wav;
        const auto text = [&](const char* s) { wav.insert(wav.end(), s, s + 4); };
        const auto number = [&](uint32_t value, int bytes) {   // little endian
            for (int i = 0; i < bytes; i++)
                wav.push_back(static_cast<uint8_t>(value >> (8 * i)));
        };
        const uint32_t dataSize = static_cast<uint32_t>(samples.size() * 2);
        text("RIFF"); number(36 + dataSize, 4); text("WAVE");
        text("fmt "); number(16, 4); number(1, 2); number(1, 2);   // PCM, mono
        number(sampleRate, 4); number(sampleRate * 2, 4); number(2, 2); number(16, 2);
        text("data"); number(dataSize, 4);
        for (float sample : samples)
        {
            const float clamped = sample < -1 ? -1.0f : sample > 1 ? 1.0f : sample;
            number(static_cast<uint32_t>(static_cast<int>(clamped * 32767)), 2);
        }
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
        return static_cast<bool>(file);
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <rom.nes> [frames = 60] [out.png = frame.png] [button@frame ...] [sound.wav]\n", argv[0]);
        return 2;
    }
    const std::string romPath = argv[1];
    const int frames = argc > 2 ? std::atoi(argv[2]) : 60;
    const std::string outPath = argc > 3 ? argv[3] : "frame.png";

    struct Press { uint8_t button; int frame; };
    std::vector<Press> presses;
    std::string wavPath;
    static const struct { const char* name; uint8_t button; } kButtons[] = {
        { "a", Controller::A }, { "b", Controller::B }, { "select", Controller::Select },
        { "start", Controller::Start }, { "up", Controller::Up }, { "down", Controller::Down },
        { "left", Controller::Left }, { "right", Controller::Right },
    };
    for (int i = 4; i < argc; i++)
    {
        std::string arg = argv[i];
        if (arg.size() > 4 && arg.compare(arg.size() - 4, 4, ".wav") == 0)
        {
            wavPath = arg;
            continue;
        }
        size_t at = arg.find('@');
        uint8_t button = 0;
        for (const auto& b : kButtons)
            if (at != std::string::npos && at == std::strlen(b.name) && arg.compare(0, at, b.name) == 0)
                button = b.button;
        if (!button)
        {
            std::fprintf(stderr, "bad button press '%s' (expected e.g. start@30)\n", arg.c_str());
            return 2;
        }
        presses.push_back({ button, std::atoi(arg.c_str() + at + 1) });
    }

    std::string error;
    std::unique_ptr<Cartridge> cartridge = Cartridge::fromFile(romPath, error);
    if (!cartridge)
    {
        std::fprintf(stderr, "%s: %s\n", romPath.c_str(), error.c_str());
        return 1;
    }

    Nes nes(std::move(cartridge));
    constexpr int kSampleRate = 48000;
    std::vector<float> sound, chunk(2048);
    if (!wavPath.empty())
        nes.apu().setSampleRate(kSampleRate);
    nes.reset();
    for (int i = 0; i < frames; i++)
    {
        uint8_t held = 0;
        for (const Press& p : presses)
            if (i >= p.frame && i < p.frame + 4)
                held |= p.button;
        nes.setButtons(0, held);
        nes.runFrame();
        const size_t count = nes.apu().readSamples(chunk.data(), chunk.size());
        sound.insert(sound.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
    if (!wavPath.empty() && !writeWav(wavPath, sound, kSampleRate))
    {
        std::fprintf(stderr, "could not write %s\n", wavPath.c_str());
        return 1;
    }

    const uint8_t* frame = nes.ppu().frame();
    const uint32_t* palette = Ppu::masterPalette();
    std::vector<uint8_t> rgb;
    rgb.reserve(Ppu::kWidth * Ppu::kHeight * 3);
    for (int i = 0; i < Ppu::kWidth * Ppu::kHeight; i++)
    {
        uint32_t c = palette[frame[i] & 0x3F];
        rgb.push_back(static_cast<uint8_t>(c >> 16));
        rgb.push_back(static_cast<uint8_t>(c >> 8));
        rgb.push_back(static_cast<uint8_t>(c));
    }
    if (!writePng(outPath, rgb, Ppu::kWidth, Ppu::kHeight))
    {
        std::fprintf(stderr, "could not write %s\n", outPath.c_str());
        return 1;
    }

    std::printf("%d frames, PC=%04X%s -> %s\n", frames, nes.cpu().m_programCounter,
        nes.cpu().isJammed() ? " (JAMMED)" : "", outPath.c_str());
    return 0;
}
