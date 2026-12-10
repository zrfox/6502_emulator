// Tests for the APU: each channel's units, the frame counter, DMC memory reads, IRQs reaching the CPU
// through the Nes console class, and the pitch and cleanness of the generated samples.
//
// Standalone, like the other tests. From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\apu_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:apu_tests.exe
//   apu_tests.exe

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../Apu.h"
#include "../Nes.h"

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond) do { ++s_checks; if (!(cond)) { ++s_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void run(Apu& apu, int cycles)
{
    for (int i = 0; i < cycles; i++)
        apu.clock();
}

// Writing $80 to $4017 clocks a quarter and a half frame at once (3 or 4 cycles later)
static void clockHalfFrame(Apu& apu)
{
    apu.cpuWrite(0x4017, 0x80);
    run(apu, 4);
}

static uint8_t status(Apu& apu) { return apu.readStatus(0); }

// CPU cycles between two rising edges (from 0 to something), or 0 if the channel is silent
static int wavePeriod(Apu& apu, Apu::Channel channel)
{
    int edges = 0, length = 0;
    uint8_t previous = apu.channelOutput(channel);
    for (int i = 0; i < 100000; i++)
    {
        apu.clock();
        const uint8_t now = apu.channelOutput(channel);
        if (edges)
            length++;
        if (!previous && now && ++edges == 2)
            return length;
        previous = now;
    }
    return 0;
}

// 16 KB PRG at $8000 (mirrored at $C000), CHR RAM
struct Image
{
    std::vector<uint8_t> bytes = { 'N', 'E', 'S', 0x1A, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    Image() { bytes.resize(16 + 16384, 0xEA); }
    uint8_t& at(int address) { return bytes[static_cast<size_t>(16 + (address & 0x3FFF))]; }
    void put(int address, std::initializer_list<uint8_t> values)
    {
        for (uint8_t v : values)
            at(address++) = v;
    }
    std::unique_ptr<Cartridge> cartridge()
    {
        std::string error;
        return Cartridge::fromINes(bytes.data(), bytes.size(), error);
    }
};

// ---------------------------------------------------------------------------
static void testLengthCounters()
{
    static const int lengths[32] = {
        10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
        12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30 };
    static const uint16_t control[4] = { 0x4000, 0x4004, 0x4008, 0x400C };

    for (int channel = 0; channel < 4; channel++)
    {
        const uint8_t bit = static_cast<uint8_t>(1 << channel);
        const uint16_t lengthRegister = static_cast<uint16_t>(control[channel] + 3);
        Apu apu;

        apu.cpuWrite(lengthRegister, 0x08);          // ignored while disabled
        CHECK(status(apu) == 0);

        apu.cpuWrite(0x4015, bit);
        bool allRight = true;
        for (int i = 0; i < 32; i++)
        {
            apu.cpuWrite(lengthRegister, static_cast<uint8_t>(i << 3));
            int halfFrames = 0;
            while (status(apu) == bit && halfFrames < 300)
            {
                clockHalfFrame(apu);
                halfFrames++;
            }
            allRight = allRight && halfFrames == lengths[i];
        }
        CHECK(allRight);

        // halted: never runs out
        apu.cpuWrite(control[channel], channel == 2 ? 0x80 : 0x20);
        apu.cpuWrite(lengthRegister, 0x18);          // length 2
        for (int i = 0; i < 10; i++)
            clockHalfFrame(apu);
        CHECK(status(apu) == bit);

        apu.cpuWrite(0x4015, 0);                     // disabling clears it at once
        CHECK(status(apu) == 0);
    }
}

static void testPulse()
{
    Apu apu;
    apu.cpuWrite(0x4015, 0x01);
    apu.cpuWrite(0x4000, 0xBF);                      // 50%, halted, constant volume 15
    apu.cpuWrite(0x4002, 0xFD);
    apu.cpuWrite(0x4003, 0x00);                      // period 253
    CHECK(wavePeriod(apu, Apu::Pulse1) == 16 * 254);

    // how much of the wave is high, for each duty setting
    static const int highEighths[4] = { 1, 2, 4, 6 };
    for (int duty = 0; duty < 4; duty++)
    {
        apu.cpuWrite(0x4000, static_cast<uint8_t>((duty << 6) | 0x3F));
        int high = 0;
        for (int i = 0; i < 16 * 254; i++)
        {
            apu.clock();
            high += apu.channelOutput(Apu::Pulse1) == 15;
        }
        CHECK(high == highEighths[duty] * 2 * 254);
    }

    apu.cpuWrite(0x4002, 7);                         // period < 8 is silent
    CHECK(wavePeriod(apu, Apu::Pulse1) == 0);
    apu.cpuWrite(0x4002, 8);
    CHECK(wavePeriod(apu, Apu::Pulse1) == 16 * 9);
}

static void testSweep()
{
    for (int channel = 0; channel < 2; channel++)
    {
        const uint16_t base = static_cast<uint16_t>(0x4000 + channel * 4);
        const Apu::Channel output = channel ? Apu::Pulse2 : Apu::Pulse1;
        const auto start = [&](Apu& apu, int period, uint8_t sweep) {
            apu.cpuWrite(0x4015, 0x03);
            apu.cpuWrite(base, 0xBF);
            apu.cpuWrite(static_cast<uint16_t>(base + 1), sweep);
            apu.cpuWrite(static_cast<uint16_t>(base + 2), static_cast<uint8_t>(period));
            apu.cpuWrite(static_cast<uint16_t>(base + 3), static_cast<uint8_t>(period >> 8));
        };

        {   // period up by 1/4
            Apu apu;
            start(apu, 0x100, 0x82);
            clockHalfFrame(apu);
            CHECK(wavePeriod(apu, output) == 16 * (0x140 + 1));
        }
        {   // period down by 1/4: pulse 1 subtracts one more
            Apu apu;
            start(apu, 0x100, 0x8A);
            clockHalfFrame(apu);
            CHECK(wavePeriod(apu, output) == 16 * (0xC0 - (channel ? 0 : 1) + 1));
        }
        {   // divider: the period changes every (2 + 1) half frames
            Apu apu;
            start(apu, 0x100, 0xA2);
            clockHalfFrame(apu);                     // divider starts at 0, so this one counts
            CHECK(wavePeriod(apu, output) == 16 * 0x141);
            clockHalfFrame(apu);
            clockHalfFrame(apu);
            CHECK(wavePeriod(apu, output) == 16 * 0x141);
            clockHalfFrame(apu);
            CHECK(wavePeriod(apu, output) == 16 * 0x191);
        }
        {   // a target above $7FF silences the channel even when the sweep is off
            Apu apu;
            start(apu, 0x600, 0x01);
            CHECK(wavePeriod(apu, output) == 0);
            start(apu, 0x600, 0x09);                 // ... but not when sweeping down
            CHECK(wavePeriod(apu, output) == 16 * 0x601);
        }
    }
}

static void testEnvelope()
{
    // loudest value over a whole wave
    const auto volume = [](Apu& apu) {
        int loudest = 0;
        for (int i = 0; i < 16 * 9; i++)
        {
            apu.clock();
            loudest = std::max<int>(loudest, apu.channelOutput(Apu::Pulse1));
        }
        return loudest;
    };

    for (int loop = 0; loop < 2; loop++)
    {
        Apu apu;
        apu.cpuWrite(0x4015, 0x01);
        apu.cpuWrite(0x4000, static_cast<uint8_t>(0x81 | (loop ? 0x20 : 0)));   // decay every 2 quarter frames
        apu.cpuWrite(0x4002, 8);
        apu.cpuWrite(0x4003, 0x08);                  // length 254
        bool allRight = true;
        for (int i = 0; i < 40; i++)
        {
            clockHalfFrame(apu);
            const int expected = loop ? 15 - (i / 2) % 16 : std::max(0, 15 - i / 2);
            allRight = allRight && volume(apu) == expected;
        }
        CHECK(allRight);
    }
}

static void testTriangle()
{
    Apu apu;
    apu.cpuWrite(0x4015, 0x04);
    apu.cpuWrite(0x4008, 0x82);                      // control on, linear counter 2
    apu.cpuWrite(0x400A, 99);
    apu.cpuWrite(0x400B, 0x00);

    run(apu, 1000);
    CHECK(apu.channelOutput(Apu::TriangleChannel) == 15);   // linear counter not loaded yet
    clockHalfFrame(apu);
    CHECK(wavePeriod(apu, Apu::TriangleChannel) == 32 * 100);

    // every level twice: 0 0 1 2 ... 14 15 15 14 ... 1
    while (apu.channelOutput(Apu::TriangleChannel) != 15)
        apu.clock();
    int histogram[16] = {};
    for (int i = 0; i < 32 * 100; i++)
    {
        histogram[apu.channelOutput(Apu::TriangleChannel)]++;
        apu.clock();
    }
    CHECK(std::all_of(histogram, histogram + 16, [](int n) { return n == 200; }));

    // control off: the linear counter runs out after 2 quarter frames, and the level is held
    apu.cpuWrite(0x4008, 0x02);
    apu.cpuWrite(0x400B, 0x08);
    clockHalfFrame(apu);                             // loads 2
    clockHalfFrame(apu);
    run(apu, 100);
    const uint8_t before = apu.channelOutput(Apu::TriangleChannel);
    run(apu, 100);
    CHECK(apu.channelOutput(Apu::TriangleChannel) != before);
    clockHalfFrame(apu);
    const uint8_t held = apu.channelOutput(Apu::TriangleChannel);
    run(apu, 1000);
    CHECK(apu.channelOutput(Apu::TriangleChannel) == held);
    CHECK(status(apu) == 0x04);                      // the length counter is still going
}

static void testNoise()
{
    // the shift register repeats after 32767 steps, or 93 in short mode (from its power-on state)
    for (int shortMode = 0; shortMode < 2; shortMode++)
    {
        Apu apu;
        apu.cpuWrite(0x4015, 0x08);
        apu.cpuWrite(0x400C, 0x3F);
        apu.cpuWrite(0x400E, static_cast<uint8_t>(shortMode ? 0x80 : 0x00));   // a step every 4 cycles
        apu.cpuWrite(0x400F, 0x00);
        const size_t length = shortMode ? 93 : 32767;
        std::vector<uint8_t> bits;
        for (size_t i = 0; i < length * 2; i++)
        {
            run(apu, 4);
            bits.push_back(apu.channelOutput(Apu::NoiseChannel));
        }
        const auto repeatsAfter = [&](size_t n) {
            return std::equal(bits.begin(), bits.begin() + static_cast<std::ptrdiff_t>(length), bits.begin() + static_cast<std::ptrdiff_t>(n));
        };
        CHECK(repeatsAfter(length));
        CHECK(!repeatsAfter(shortMode ? 31 : 4681));   // not a shorter cycle: a divisor of each length
        if (!shortMode)
            CHECK(std::count(bits.begin(), bits.begin() + 32767, 15) == 16383);
    }
}

static void testFrameCounter()
{
    Apu apu;
    run(apu, 29827);
    CHECK(!apu.irq());
    apu.clock();
    CHECK(apu.irq());
    CHECK(status(apu) == 0x40);                      // reading clears it ...
    CHECK(!apu.irq());
    run(apu, 2);
    CHECK(apu.irq());                                // ... but it is set for three cycles
    CHECK(status(apu) == 0x40);
    run(apu, 29827);
    CHECK(!apu.irq());
    apu.clock();
    CHECK(apu.irq());                                // again, 29830 cycles after the first
    apu.cpuWrite(0x4017, 0x40);                      // inhibit clears the flag
    CHECK(!apu.irq());
    run(apu, 100000);
    CHECK(!apu.irq());
    apu.cpuWrite(0x4017, 0x80);                      // 5-step: no IRQ
    run(apu, 100000);
    CHECK(!apu.irq());

    // half frames per second: length 254 lasts 127 4-step sequences, or 127 5-step ones
    for (int fiveStep = 0; fiveStep < 2; fiveStep++)
    {
        Apu timed;
        timed.cpuWrite(0x4017, static_cast<uint8_t>(fiveStep ? 0xC0 : 0x40));
        run(timed, 4);
        timed.cpuWrite(0x4015, 0x01);
        timed.cpuWrite(0x4003, 0x08);
        int cycles = 0;
        while (status(timed) && cycles < 6000000)
        {
            timed.clock();
            cycles++;
        }
        const int expected = fiveStep ? 126 * 37282 + 37281 : 126 * 29830 + 29829;
        CHECK(std::abs(cycles - expected) <= 2);
    }
}

static void testDmc()
{
    Image image;
    image.put(0xC040, { 0xFF, 0x00, 0x0F });
    for (int i = 3; i < 17; i++)
        image.at(0xC040 + i) = 0x55;
    auto cartridge = image.cartridge();

    Apu apu;
    apu.connectCartridge(cartridge.get());
    apu.cpuWrite(0x4017, 0x40);
    apu.cpuWrite(0x4010, 0x8F);                      // IRQ on, 54 cycles per bit
    apu.cpuWrite(0x4011, 64);
    apu.cpuWrite(0x4012, 0x01);                      // $C040
    apu.cpuWrite(0x4013, 0x01);                      // 17 bytes
    CHECK(apu.channelOutput(Apu::DmcChannel) == 64);
    apu.cpuWrite(0x4015, 0x10);
    CHECK(status(apu) == 0x10);
    apu.clock();
    CHECK(apu.takeStallCycles() == 4);               // the first byte is fetched at once
    CHECK(apu.takeStallCycles() == 0);

    // 8 bits up, 8 down, then 4 up and 4 down
    std::vector<int> levels = { 64 };
    for (int i = 0; i < 54 * 8 * 4; i++)
    {
        apu.clock();
        if (apu.channelOutput(Apu::DmcChannel) != levels.back())
            levels.push_back(apu.channelOutput(Apu::DmcChannel));
    }
    std::vector<int> expected = { 64 };
    for (int step : { 2, 2, 2, 2, 2, 2, 2, 2, -2, -2, -2, -2, -2, -2, -2, -2, 2, 2, 2, 2, -2, -2, -2, -2 })
        expected.push_back(expected.back() + step);
    CHECK(levels.size() >= expected.size() && std::equal(expected.begin(), expected.end(), levels.begin()));

    // the IRQ comes when the last byte has been fetched, 17 fetches in all
    int cycles = 54 * 8 * 4;
    while (!apu.irq() && cycles < 100000)
    {
        apu.clock();
        cycles++;
    }
    CHECK(std::abs(cycles - 54 * 8 * 16) <= 54 * 8);
    CHECK(apu.takeStallCycles() == 16 * 4);
    CHECK(status(apu) == 0x80);
    CHECK(apu.irq());                                // reading $4015 doesn't clear this one ...
    apu.cpuWrite(0x4015, 0x00);                      // ... writing it does
    CHECK(!apu.irq());

    // looping: never ends, no IRQ
    apu.cpuWrite(0x4010, 0xCF);
    apu.cpuWrite(0x4015, 0x10);
    run(apu, 54 * 8 * 60);
    CHECK(status(apu) == 0x10);
    CHECK(!apu.irq());

    // the level stays within 0-127
    for (int i = 0; i < 17; i++)
        image.at(0xC040 + i) = 0xFF;
    auto loud = image.cartridge();
    apu.connectCartridge(loud.get());
    apu.cpuWrite(0x4011, 100);
    run(apu, 54 * 8 * 20);
    CHECK(apu.channelOutput(Apu::DmcChannel) == 126);
}

static void testConsole()
{
    // $8000: CLI / JMP *       IRQ: INC $00 / LDA $4015 / RTI
    Image image;
    image.put(0x8000, { 0x58, 0x4C, 0x01, 0x80 });
    image.put(0x9000, { 0xE6, 0x00, 0xAD, 0x15, 0x40, 0x40 });
    image.put(0xFFFC, { 0x00, 0x80, 0x00, 0x90 });
    Nes nes(image.cartridge());
    nes.reset();
    while (nes.cpu().m_totalCycles < 29830 * 10 + 1000)
        nes.step();
    CHECK(nes.bus().ram()[0] == 10);                 // one frame IRQ per sequence, each taken once

    nes.reset();                                     // I is set again until the CLI
    CHECK(nes.bus().read(0x4015) == 0x00);

    // $4015 is inside the CPU: bit 5 is open bus, and reading it doesn't change the open bus value
    nes.bus().write(0x0000, 0xFF);
    CHECK(nes.bus().read(0x4015) == 0x20);
    CHECK(nes.bus().read(0x4000) == 0xFF);

    // DMC fetches slow the CPU down: a looping sample at the fastest rate takes 4 of every 432 cycles
    Image quiet;
    quiet.put(0x8000, { 0x4C, 0x00, 0x80 });         // JMP *, 3 cycles
    quiet.put(0xFFFC, { 0x00, 0x80 });
    Nes slowed(quiet.cartridge());
    slowed.reset();
    slowed.bus().write(0x4010, 0x4F);
    slowed.bus().write(0x4015, 0x10);
    const uint64_t start = slowed.cpu().m_totalCycles;
    uint64_t stepped = 0;
    for (int i = 0; i < 100000; i++)
        stepped += static_cast<uint64_t>(slowed.step());
    CHECK(slowed.cpu().m_totalCycles - start == stepped);
    const double stolen = static_cast<double>(stepped - 300000) / static_cast<double>(stepped);
    CHECK(std::abs(stolen - 4.0 / 432) < 0.0001);
}

// ---------------------------------------------------------------------------
// strength of one frequency in the samples (a single DFT bin, Hann window)
static double strength(const std::vector<float>& samples, double frequency, double sampleRate)
{
    const double pi = 3.14159265358979323846;
    double re = 0, im = 0;
    for (size_t i = 0; i < samples.size(); i++)
    {
        const double t = static_cast<double>(i);
        const double window = 0.5 - 0.5 * std::cos(2 * pi * t / static_cast<double>(samples.size()));
        re += samples[i] * window * std::cos(2 * pi * frequency * t / sampleRate);
        im += samples[i] * window * std::sin(2 * pi * frequency * t / sampleRate);
    }
    return std::sqrt(re * re + im * im) / static_cast<double>(samples.size());
}

static std::vector<float> recordPulse(int period, double adjustment = 1)
{
    Apu apu;
    apu.setSampleRate(48000);
    apu.setRateAdjustment(adjustment);
    apu.cpuWrite(0x4017, 0x40);
    apu.cpuWrite(0x4015, 0x01);
    apu.cpuWrite(0x4000, 0xBF);
    apu.cpuWrite(0x4002, static_cast<uint8_t>(period));
    apu.cpuWrite(0x4003, static_cast<uint8_t>(period >> 8));
    std::vector<float> samples;
    std::vector<float> chunk(4096);
    for (int i = 0; i < 1789773; i++)                // one second
    {
        apu.clock();
        if (i % 29781 == 0 || i == 1789772)
            samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(apu.readSamples(chunk.data(), chunk.size())));
    }
    return samples;
}

static void testSamples()
{
    std::vector<float> a440 = recordPulse(253);      // 440.4 Hz
    CHECK(a440.size() >= 47999 && a440.size() <= 48001);
    const double a = 1789772.73 / (16 * 254);
    // volume 15 is a swing of 0.1488, so the fundamental is 0.1488 * 2 / pi; the Hann-windowed bin shows
    // a quarter of that, and the 440 Hz and 90 Hz high-pass filters leave 0.707 * 0.98 of it
    CHECK(std::abs(strength(a440, a, 48000) - 0.0164) < 0.0005);
    CHECK(strength(a440, a * 1.06, 48000) < 0.001);  // a semitone off: nothing
    const double average = [&] { double sum = 0; for (float s : a440) sum += s; return sum / static_cast<double>(a440.size()); }();
    CHECK(std::abs(average) < 0.001);                // no DC
    CHECK(*std::max_element(a440.begin(), a440.end()) < 1.0f);

    // The 3rd harmonic of a 12.4 kHz pulse is at 37.3 kHz, which would fold back to 10.7 kHz
    std::vector<float> high = recordPulse(8);
    const double f = 1789772.73 / (16 * 9);
    const double alias = strength(high, 48000 - 3 * f, 48000) / strength(high, f, 48000);
    CHECK(alias < 0.001);                            // -60 dB

    const size_t adjusted = recordPulse(253, 1.005).size();
    CHECK(adjusted >= 48239 && adjusted <= 48241);

    // a console nobody listens to: no samples, and unread samples don't pile up
    Apu silent;
    run(silent, 100000);
    CHECK(silent.samplesAvailable() == 0);
    Apu unread;
    unread.setSampleRate(48000);
    run(unread, 2000000);
    CHECK(unread.samplesAvailable() > 0 && unread.samplesAvailable() <= 8192);
}

int main()
{
    testLengthCounters();
    testPulse();
    testSweep();
    testEnvelope();
    testTriangle();
    testNoise();
    testFrameCounter();
    testDmc();
    testConsole();
    testSamples();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
