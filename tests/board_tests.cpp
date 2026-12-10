// Tests for the cartridge boards other than MMC3 (which has mapper_tests.cpp), for save states with every
// board, and for the light gun.
//
// Standalone, like the other tests. From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\board_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:board_tests.exe
//   board_tests.exe

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../Nes.h"

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond) do { ++s_checks; if (!(cond)) { ++s_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

// PRG: every byte is its 8 KB bank number. CHR: every byte is its 1 KB bank number.
static std::vector<uint8_t> makeImage(int mapper, int prgUnits, int chrUnits)
{
    std::vector<uint8_t> image = { 'N', 'E', 'S', 0x1A, static_cast<uint8_t>(prgUnits), static_cast<uint8_t>(chrUnits),
        static_cast<uint8_t>(mapper << 4), static_cast<uint8_t>(mapper & 0xF0), 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < prgUnits * 16384; i++)
        image.push_back(static_cast<uint8_t>(i / 8192));
    for (int i = 0; i < chrUnits * 8192; i++)
        image.push_back(static_cast<uint8_t>(i / 1024));
    return image;
}

static std::unique_ptr<Cartridge> load(const std::vector<uint8_t>& image)
{
    std::string error;
    auto cartridge = Cartridge::fromINes(image.data(), image.size(), error);
    if (!cartridge)
        std::printf("%s\n", error.c_str());
    return cartridge;
}

static std::unique_ptr<Cartridge> board(int mapper, int prgUnits, int chrUnits)
{
    return load(makeImage(mapper, prgUnits, chrUnits));
}

// the 8 KB banks at $8000, $A000, $C000 and $E000
static bool prgIs(Cartridge& cart, int a, int b, int c, int d)
{
    const int expected[4] = { a, b, c, d };
    for (int i = 0; i < 4; i++)
        if (cart.cpuRead(static_cast<uint16_t>(0x8000 + i * 0x2000), 0) != expected[i]
            || cart.cpuRead(static_cast<uint16_t>(0x9FFF + i * 0x2000), 0) != expected[i])
            return false;
    return true;
}

// the 1 KB banks at $0000 and $1000 (and that 4 KB from there follow on)
static bool chrIs(Cartridge& cart, int left, int right)
{
    return cart.ppuRead(0x0000) == left && cart.ppuRead(0x0C00) == left + 3
        && cart.ppuRead(0x1000) == right && cart.ppuRead(0x1C00) == right + 3;
}

// ---------------------------------------------------------------------------
static void testSimpleBoards()
{
    auto uxrom = board(2, 8, 0);
    CHECK(prgIs(*uxrom, 0, 1, 14, 15));
    uxrom->cpuWrite(0x8000, 5);
    CHECK(prgIs(*uxrom, 10, 11, 14, 15));
    uxrom->ppuWrite(0x1234, 0x77);                   // CHR RAM
    CHECK(uxrom->ppuRead(0x1234) == 0x77);

    auto cnrom = board(3, 2, 4);
    cnrom->cpuWrite(0xFFFF, 2);
    CHECK(prgIs(*cnrom, 0, 1, 2, 3) && chrIs(*cnrom, 16, 20));

    auto axrom = board(7, 16, 0);
    axrom->cpuWrite(0x8000, 0x03);
    CHECK(prgIs(*axrom, 12, 13, 14, 15) && axrom->mirroring() == Mirroring::SingleScreenLow);
    axrom->cpuWrite(0x8000, 0x12);
    CHECK(prgIs(*axrom, 8, 9, 10, 11) && axrom->mirroring() == Mirroring::SingleScreenHigh);

    auto colorDreams = board(11, 8, 16);
    colorDreams->cpuWrite(0x8000, 0x52);
    CHECK(prgIs(*colorDreams, 8, 9, 10, 11) && chrIs(*colorDreams, 40, 44));

    auto gxrom = board(66, 8, 4);
    gxrom->cpuWrite(0x8000, 0x21);
    CHECK(prgIs(*gxrom, 8, 9, 10, 11) && chrIs(*gxrom, 8, 12));

    auto bnrom = board(34, 8, 0);
    bnrom->cpuWrite(0x8000, 3);
    CHECK(prgIs(*bnrom, 12, 13, 14, 15));

    auto nina = board(34, 4, 8);
    nina->cpuWrite(0x7FFD, 1);
    nina->cpuWrite(0x7FFE, 3);
    nina->cpuWrite(0x7FFF, 9);
    CHECK(prgIs(*nina, 4, 5, 6, 7) && chrIs(*nina, 12, 36));

    auto camerica = board(71, 8, 0);
    camerica->cpuWrite(0x8000, 7);                   // not a register
    CHECK(prgIs(*camerica, 0, 1, 14, 15));
    camerica->cpuWrite(0xC000, 3);
    CHECK(prgIs(*camerica, 6, 7, 14, 15));
    camerica->cpuWrite(0x9000, 0x10);
    CHECK(camerica->mirroring() == Mirroring::SingleScreenHigh);
}

// ---------------------------------------------------------------------------
static void mmc1Write(Cartridge& cart, uint16_t address, uint8_t value)
{
    for (int i = 0; i < 5; i++)
    {
        cart.cpuClock();
        cart.cpuClock();
        cart.cpuWrite(address, static_cast<uint8_t>((value >> i) & 1));
    }
}

static void testMmc1()
{
    auto cart = board(1, 8, 16);                     // 128 KB PRG, 128 KB CHR
    CHECK(prgIs(*cart, 0, 1, 14, 15));
    mmc1Write(*cart, 0xE000, 3);
    CHECK(prgIs(*cart, 6, 7, 14, 15));               // mode 3: last bank fixed
    mmc1Write(*cart, 0x8000, 0x08);
    CHECK(prgIs(*cart, 0, 1, 6, 7));                 // mode 2: first bank fixed
    mmc1Write(*cart, 0x8000, 0x00);
    CHECK(prgIs(*cart, 4, 5, 6, 7));                 // mode 0: 32 KB, bit 0 ignored

    static const Mirroring modes[4] = { Mirroring::SingleScreenLow, Mirroring::SingleScreenHigh,
        Mirroring::Vertical, Mirroring::Horizontal };
    for (uint8_t i = 0; i < 4; i++)
    {
        mmc1Write(*cart, 0x8000, i);
        CHECK(cart->mirroring() == modes[i]);
    }

    mmc1Write(*cart, 0xA000, 5);
    mmc1Write(*cart, 0xC000, 9);
    CHECK(chrIs(*cart, 16, 20));                     // 8 KB mode
    mmc1Write(*cart, 0x8000, 0x10);
    CHECK(chrIs(*cart, 20, 36));                     // 4 KB mode

    // bit 7 resets the shift register in the middle, and goes back to PRG mode 3
    cart->cpuClock(); cart->cpuClock();
    cart->cpuWrite(0xE000, 1);
    cart->cpuClock(); cart->cpuClock();
    cart->cpuWrite(0xE000, 0x80);
    mmc1Write(*cart, 0xE000, 2);
    CHECK(prgIs(*cart, 4, 5, 14, 15));

    // the second of two writes on consecutive cycles is ignored
    for (int i = 0; i < 5; i++)
    {
        cart->cpuClock(); cart->cpuClock();
        cart->cpuWrite(0xE000, i == 0 ? 1 : 0);
        cart->cpuClock();
        cart->cpuWrite(0xE000, 1);
    }
    CHECK(prgIs(*cart, 2, 3, 14, 15));

    cart->cpuWrite(0x6000, 0x42);
    CHECK(cart->cpuRead(0x6000, 0xFF) == 0x42);
    mmc1Write(*cart, 0xE000, 0x10);                  // PRG RAM off
    CHECK(cart->cpuRead(0x6000, 0xFF) == 0xFF);

    // 512 KB PRG: a CHR bit picks the half. CHR RAM boards also have up to 32 KB of PRG RAM.
    auto big = board(1, 32, 0);
    CHECK(prgIs(*big, 0, 1, 30, 31));
    mmc1Write(*big, 0xA000, 0x10);
    CHECK(prgIs(*big, 32, 33, 62, 63));
    big->cpuWrite(0x6000, 0x11);
    mmc1Write(*big, 0xA000, 0x14);
    big->cpuWrite(0x6000, 0x22);
    mmc1Write(*big, 0xA000, 0x10);
    CHECK(big->cpuRead(0x6000, 0) == 0x11);
}

// ---------------------------------------------------------------------------
static void testMmc2AndMmc4()
{
    for (int mapper : { 9, 10 })
    {
        auto cart = board(mapper, 8, 16);
        cart->cpuWrite(0xA000, 3);
        CHECK(mapper == 9 ? prgIs(*cart, 3, 13, 14, 15) : prgIs(*cart, 6, 7, 14, 15));

        cart->cpuWrite(0xB000, 1);                   // left: $FD = bank 1, $FE = bank 2
        cart->cpuWrite(0xC000, 2);
        cart->cpuWrite(0xD000, 3);                   // right: $FD = bank 3, $FE = bank 4
        cart->cpuWrite(0xE000, 4);
        CHECK(cart->ppuRead(0x0FD8) == 11);          // this fetch still comes from the old bank ...
        CHECK(chrIs(*cart, 4, 16));                  // ... the next from the new one
        CHECK(cart->ppuRead(0x1FDF) == 19);
        CHECK(chrIs(*cart, 4, 12));
        cart->ppuRead(0x0FE8);
        cart->ppuRead(0x1FE8);
        CHECK(chrIs(*cart, 8, 16));
        cart->ppuRead(0x0FDB);                       // another row of the tile: only MMC4's left table cares
        CHECK(chrIs(*cart, mapper == 9 ? 8 : 4, 16));

        cart->cpuWrite(0xF000, 1);
        CHECK(cart->mirroring() == Mirroring::Horizontal);
    }
}

// ---------------------------------------------------------------------------
static void testMmc3Relatives()
{
    const auto setBank = [](Cartridge& cart, uint8_t select, uint8_t value) {
        cart.cpuWrite(0x8000, select);
        cart.cpuWrite(0x8001, value);
    };

    auto txsrom = board(118, 8, 16);                 // nametables follow the CHR banks
    std::vector<uint8_t> vram(4096);
    setBank(*txsrom, 0, 0x80 | 10);
    setBank(*txsrom, 1, 20);
    CHECK(txsrom->ppuRead(0x0000) == 10 && txsrom->ppuRead(0x0800) == 20);
    txsrom->nametableWrite(0x2005, 0x11, vram.data());
    txsrom->nametableWrite(0x2805, 0x22, vram.data());
    CHECK(vram[0x405] == 0x11 && vram[0x005] == 0x22);
    CHECK(txsrom->nametableRead(0x2405, vram.data()) == 0x11 && txsrom->nametableRead(0x2C05, vram.data()) == 0x22);

    auto tqrom = board(119, 8, 8);                   // CHR ROM and RAM
    setBank(*tqrom, 2, 0x40 | 3);
    setBank(*tqrom, 3, 7);
    tqrom->ppuWrite(0x1000, 0x99);
    tqrom->ppuWrite(0x1400, 0x99);
    CHECK(tqrom->ppuRead(0x1000) == 0x99 && tqrom->ppuRead(0x1400) == 7);

    auto dxrom = board(206, 8, 8);                   // no modes, no mirroring register
    setBank(*dxrom, 0xC6, 5);
    CHECK(prgIs(*dxrom, 5, 1, 14, 15));
    const Mirroring before = dxrom->mirroring();
    dxrom->cpuWrite(0xA000, before == Mirroring::Horizontal ? 0 : 1);
    CHECK(dxrom->mirroring() == before);
}

// ---------------------------------------------------------------------------
static void testMmc5()
{
    auto cart = board(5, 16, 32);                    // 256 KB PRG (32 banks), 256 KB CHR
    CHECK(cart->cpuRead(0xE000, 0) == 31);           // boots from the last bank

    const auto set = [&](uint16_t address, int value) { cart->cpuWrite(address, static_cast<uint8_t>(value)); };
    set(0x5114, 0x80 | 3); set(0x5115, 0x80 | 6); set(0x5116, 0x80 | 9); set(0x5117, 0x80 | 12);
    set(0x5100, 3);
    CHECK(prgIs(*cart, 3, 6, 9, 12));
    set(0x5100, 2);
    CHECK(prgIs(*cart, 6, 7, 9, 12));
    set(0x5100, 1);
    CHECK(prgIs(*cart, 6, 7, 12, 13));
    set(0x5100, 0);
    CHECK(prgIs(*cart, 12, 13, 14, 15));

    // PRG RAM: banked at $6000, also at $8000, and write protected until both keys are set
    set(0x5100, 3);
    set(0x5113, 2);
    set(0x6000, 0x55);
    CHECK(cart->cpuRead(0x6000, 0) == 0);
    set(0x5102, 2); set(0x5103, 1);
    set(0x6000, 0x55);
    set(0x5113, 0);
    CHECK(cart->cpuRead(0x6000, 0) == 0);
    set(0x5114, 2);                                  // bit 7 clear: RAM
    CHECK(cart->cpuRead(0x8000, 0) == 0x55);

    set(0x5205, 200); set(0x5206, 123);
    CHECK(cart->cpuRead(0x5205, 0) + 256 * cart->cpuRead(0x5206, 0) == 200 * 123);

    // CHR: four bank sizes
    for (int i = 0; i < 8; i++)
        set(static_cast<uint16_t>(0x5120 + i), 10 + i);
    set(0x5101, 3);
    CHECK(cart->ppuRead(0x0000) == 10 && cart->ppuRead(0x1C00) == 17);
    set(0x5101, 2);
    CHECK(cart->ppuRead(0x0000) == 22 && cart->ppuRead(0x0400) == 23 && cart->ppuRead(0x1C00) == 35);
    set(0x5101, 1);
    CHECK(cart->ppuRead(0x0000) == 52 && cart->ppuRead(0x1C00) == 71);
    set(0x5101, 0);
    CHECK(cart->ppuRead(0x0000) == 136 && cart->ppuRead(0x1C00) == 143);

    // with 8x16 sprites the background uses the second set, for both pattern tables
    set(0x5101, 3);
    for (int i = 0; i < 4; i++)
        set(static_cast<uint16_t>(0x5128 + i), 100 + i);
    cart->ppuBusAddress(0x0000, 0, PpuFetch::Background);
    CHECK(cart->ppuRead(0x0000) == 10);
    cart->ppuControlWrite(0x20);
    CHECK(cart->ppuRead(0x0400) == 101 && cart->ppuRead(0x1400) == 101);
    cart->ppuBusAddress(0x0000, 0, PpuFetch::Sprite);
    CHECK(cart->ppuRead(0x0400) == 11 && cart->ppuRead(0x1400) == 15);

    // nametables: console memory 1, 0, extra RAM, fill mode
    std::vector<uint8_t> vram(4096);
    set(0x5105, 0xE1);
    set(0x5106, 0x77); set(0x5107, 2);
    set(0x5104, 0);
    cart->nametableWrite(0x2003, 0x11, vram.data());
    cart->nametableWrite(0x2403, 0x22, vram.data());
    cart->nametableWrite(0x2803, 0x33, vram.data());
    CHECK(vram[0x403] == 0x11 && vram[0x003] == 0x22);
    CHECK(cart->nametableRead(0x2803, vram.data()) == 0x33);
    CHECK(cart->nametableRead(0x2C03, vram.data()) == 0x77 && cart->nametableRead(0x2FC0, vram.data()) == 0xAA);
    set(0x5104, 2);                                  // extra RAM for the CPU
    CHECK(cart->cpuRead(0x5C03, 0) == 0x33);

    // extended attributes: the extra RAM gives every tile a palette and a 4 KB CHR bank
    set(0x5C05, 0x80 | 7);
    set(0x5104, 1);
    cart->ppuBusAddress(0x2005, 0, PpuFetch::Background);
    cart->nametableRead(0x2005, vram.data());
    CHECK(cart->nametableRead(0x23C1, vram.data()) == 0xAA);
    CHECK(cart->ppuRead(0x0000) == 28 && cart->ppuRead(0x1000) == 28);
}

// Where the IRQ comes for a given line, and whether $5204 says we are in the frame
static void testMmc5Irq()
{
    for (int line : { 1, 100, 239 })
    {
        auto cart = board(5, 2, 1);
        Ppu ppu;
        ppu.connectCartridge(cart.get());
        ppu.cpuWrite(0, 0x08);
        ppu.cpuWrite(1, 0x18);
        cart->cpuWrite(0x5203, static_cast<uint8_t>(line));
        cart->cpuWrite(0x5204, 0x80);
        const auto cycle = [&] { ppu.clock(); ppu.clock(); ppu.clock(); cart->cpuClock(); };
        while (ppu.scanline() != 245)
            cycle();
        CHECK((cart->cpuRead(0x5204, 0) & 0x40) == 0);
        while (!cart->irq() && ppu.scanline() != 244)
            cycle();
        CHECK(ppu.scanline() == line && ppu.dot() < 8);
        CHECK(cart->cpuRead(0x5204, 0) == 0xC0);
        CHECK(!cart->irq());                         // reading acknowledges it
    }
}

// ---------------------------------------------------------------------------
static void testFme7()
{
    auto cart = board(69, 16, 32);
    const auto set = [&](uint8_t command, uint8_t value) {
        cart->cpuWrite(0x8000, command);
        cart->cpuWrite(0xA000, value);
    };
    set(9, 3); set(10, 5); set(11, 7);
    CHECK(prgIs(*cart, 3, 5, 7, 31));
    set(8, 9);                                       // ROM at $6000
    CHECK(cart->cpuRead(0x6000, 0) == 9);
    set(8, 0xC0);                                    // RAM
    cart->cpuWrite(0x6000, 0x42);
    CHECK(cart->cpuRead(0x6000, 0) == 0x42);
    set(8, 0x40);                                    // RAM selected but off
    CHECK(cart->cpuRead(0x6000, 0xFF) == 0xFF);
    for (uint8_t i = 0; i < 8; i++)
        set(i, static_cast<uint8_t>(50 + i));
    CHECK(cart->ppuRead(0x0000) == 50 && cart->ppuRead(0x1FFF) == 57);
    set(12, 3);
    CHECK(cart->mirroring() == Mirroring::SingleScreenHigh);

    set(14, 0x10); set(15, 0x01);                    // $0110 cycles
    set(13, 0x81);
    int cycles = 0;
    while (!cart->irq() && cycles < 1000)
    {
        cart->cpuClock();
        cycles++;
    }
    CHECK(cycles == 0x111);                          // when it goes from 0 to $FFFF
    set(13, 0x00);
    CHECK(!cart->irq());
}

// ---------------------------------------------------------------------------
// Save states. Every 8 KB bank holds the same program, so it doesn't matter what is switched in: it keeps
// writing a counter to the mapper's registers and to video memory, and the NMI handler scrolls.
// ---------------------------------------------------------------------------
static std::vector<uint8_t> busyImage(int mapper)
{
    const bool chrRam = mapper == 2 || mapper == 7 || mapper == 71;
    auto image = makeImage(mapper, 8, chrRam ? 0 : 4);
    const uint8_t program[] = {
        0x78, 0xA9, 0x40, 0x8D, 0x17, 0x40,                                // no APU IRQ
        0xA9, 0x0F, 0x8D, 0x15, 0x40, 0xA9, 0xBF, 0x8D, 0x00, 0x40, 0x8D, 0x03, 0x40,   // a sound
        0xA9, 0x1E, 0x8D, 0x01, 0x20, 0xA9, 0x80, 0x8D, 0x00, 0x20,        // picture and NMI on
        0xE6, 0x00, 0xA5, 0x00, 0x8D, 0x00, 0x80, 0x8D, 0x00, 0xA0,        // $E01D: counter to the mapper ...
        0x8D, 0x00, 0xC0, 0x8D, 0x00, 0x60, 0x8D, 0x05, 0x51, 0x8D, 0x20, 0x51,
        0x8D, 0x07, 0x20, 0x4C, 0x1D, 0xE0 };                              // ... and video memory, for ever
    const uint8_t nmi[] = { 0xE6, 0x01, 0xA5, 0x01, 0x8D, 0x05, 0x20, 0x8D, 0x05, 0x20, 0x8D, 0x02, 0x40, 0x40 };
    const uint8_t vectors[] = { 0x00, 0xE1, 0x00, 0xE0, 0x00, 0xE1 };
    for (std::ptrdiff_t bank = 16; bank < 16 + 8 * 16384; bank += 8192)
    {
        std::copy(std::begin(program), std::end(program), image.begin() + bank);
        std::copy(std::begin(nmi), std::end(nmi), image.begin() + bank + 0x100);
        std::copy(std::begin(vectors), std::end(vectors), image.begin() + bank + 0x1FFA);
    }
    for (size_t i = 16 + 8 * 16384; i < image.size(); i++)   // some variety in the graphics
        image[i] = static_cast<uint8_t>(i * 7 + i / 1024);
    return image;
}

static void testSaveStates()
{
    const auto run = [](Nes& nes, int frames) {
        for (int i = 0; i < frames; i++)
            nes.runFrame();
    };

    for (int mapper : { 0, 1, 2, 3, 4, 5, 7, 9, 10, 11, 34, 66, 69, 71, 118, 119, 206 })
    {
        const auto image = busyImage(mapper);
        Nes nes(load(image));
        nes.reset();
        run(nes, 20);
        for (int i = 0; i < 1234; i++)               // somewhere in the middle of a frame
            nes.step();
        CHECK(!nes.cpu().isJammed() && nes.bus().ram()[1] >= 19);
        const auto saved = nes.saveState();
        run(nes, 15);
        const auto later = nes.saveState();
        CHECK(later != saved);

        // going back and playing on gives exactly the same result, also in a console that was just started
        std::string error;
        CHECK(nes.loadState(saved, error));
        CHECK(nes.saveState() == saved);
        run(nes, 15);
        const bool sameAgain = nes.saveState() == later;
        Nes fresh(load(image));
        fresh.reset();
        CHECK(fresh.loadState(saved, error));
        run(fresh, 15);
        const bool sameFresh = fresh.saveState() == later;
        CHECK(sameAgain && sameFresh);
        if (!sameAgain || !sameFresh)
            std::printf("  mapper %d\n", mapper);
    }

    // bad files are refused and change nothing
    Nes nes(load(busyImage(4)));
    nes.reset();
    run(nes, 3);
    const auto good = nes.saveState();
    std::string error;
    auto damaged = good;
    damaged[damaged.size() / 2] ^= 1;
    CHECK(!nes.loadState(damaged, error) && error.find("damaged") != std::string::npos);
    auto truncated = good;
    truncated.resize(truncated.size() - 1);
    CHECK(!nes.loadState(truncated, error));
    CHECK(!nes.loadState({}, error));
    CHECK(!nes.loadState(std::vector<uint8_t>(5000, 0x41), error));
    auto version = good;
    version[8]++;
    CHECK(!nes.loadState(version, error) && error.find("version") != std::string::npos);
    Nes other(load(busyImage(1)));
    CHECK(!nes.loadState(other.saveState(), error) && error.find("another game") != std::string::npos);
    CHECK(nes.saveState() == good);
}

// ---------------------------------------------------------------------------
static void testZapper()
{
    Nes nes(board(0, 1, 0));
    Ppu& ppu = nes.ppu();
    NesBus& bus = nes.bus();
    const auto runTo = [&](int scanline) {
        do
            ppu.clock();
        while (!(ppu.scanline() == scanline && ppu.dot() == 0));
    };
    const auto backdrop = [&](uint8_t colour) {      // the whole screen, as rendering is off
        ppu.cpuRead(2);
        ppu.cpuWrite(6, 0x3F); ppu.cpuWrite(6, 0x00);
        ppu.cpuWrite(7, colour);
        ppu.cpuWrite(6, 0x00); ppu.cpuWrite(6, 0x00);
        runTo(250);
        runTo(250);
    };
    const auto seesLight = [&] { return (bus.read(0x4017) & 0x08) == 0; };

    bus.zapper().connected = true;
    bus.zapper().x = 100;
    bus.zapper().y = 50;
    backdrop(0x30);                                  // white
    runTo(40);
    CHECK(!seesLight());                             // the beam hasn't got there yet
    runTo(52);
    CHECK(seesLight());
    runTo(90);
    CHECK(!seesLight());                             // faded again
    runTo(52);
    bus.zapper().x = -1;
    CHECK(!seesLight());                             // pointing somewhere else
    bus.zapper().x = 100;
    backdrop(0x0F);                                  // black
    runTo(52);
    CHECK(!seesLight());

    CHECK((bus.read(0x4017) & 0x10) == 0);
    bus.zapper().trigger = true;
    CHECK((bus.read(0x4017) & 0x10) != 0);

    bus.zapper().connected = false;                  // back to a controller
    nes.setButtons(1, Controller::A);
    bus.write(0x4016, 1);
    bus.write(0x4016, 0);
    CHECK((bus.read(0x4017) & 0x19) == 0x01);
}

int main()
{
    testSimpleBoards();
    testMmc1();
    testMmc2AndMmc4();
    testMmc3Relatives();
    testMmc5();
    testMmc5Irq();
    testFme7();
    testSaveStates();
    testZapper();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
