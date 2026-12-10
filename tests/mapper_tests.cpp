// Tests for mapper 4 (MMC3): bank switching, PRG RAM protection, mirroring, the scanline IRQ together with
// the PPU's fetch timing, and a small program that splits the screen. Also checks on which CPU cycle
// memory accesses reach the hardware, which split screens depend on.
//
// Standalone, like the other tests. From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\mapper_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:mapper_tests.exe
//   mapper_tests.exe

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
static std::vector<uint8_t> makeImage(int prgUnits, int chrUnits, uint8_t flags6 = 0x40)
{
    std::vector<uint8_t> image = { 'N', 'E', 'S', 0x1A, static_cast<uint8_t>(prgUnits), static_cast<uint8_t>(chrUnits),
        flags6, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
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

static void setBank(Cartridge& cart, uint8_t select, uint8_t bank)
{
    cart.cpuWrite(0x8000, select);
    cart.cpuWrite(0x8001, bank);
}

static bool prgIs(Cartridge& cart, int a, int b, int c, int d)
{
    return cart.cpuRead(0x8000, 0) == a && cart.cpuRead(0x9FFF, 0) == a && cart.cpuRead(0xA000, 0) == b
        && cart.cpuRead(0xBFFF, 0) == b && cart.cpuRead(0xC000, 0) == c && cart.cpuRead(0xDFFF, 0) == c
        && cart.cpuRead(0xE000, 0) == d && cart.cpuRead(0xFFFF, 0) == d;
}

static bool chrIs(Cartridge& cart, const std::vector<int>& banks)
{
    for (int i = 0; i < 8; i++)
        if (cart.ppuRead(static_cast<uint16_t>(i * 0x400)) != banks[static_cast<size_t>(i)]
            || cart.ppuRead(static_cast<uint16_t>(i * 0x400 + 0x3FF)) != banks[static_cast<size_t>(i)])
            return false;
    return true;
}

static void testBanks()
{
    auto cart = load(makeImage(16, 16));             // 256 KB PRG (32 banks), 128 KB CHR (128 banks)
    CHECK(cart && cart->mapperNumber() == 4);

    setBank(*cart, 6, 5);
    setBank(*cart, 7, 9);
    CHECK(prgIs(*cart, 5, 9, 30, 31));
    cart->cpuWrite(0x8000, 0x40);                    // PRG mode 1: $8000 and $C000 swap
    CHECK(prgIs(*cart, 30, 9, 5, 31));
    cart->cpuWrite(0x8000, 0x00);
    cart->cpuWrite(0x9FFE, 7);                       // registers are mirrored: $9FFE = $8000, $9FFF = $8001
    cart->cpuWrite(0x9FFF, 33);                      // bank 33 of 32 wraps to 1
    CHECK(prgIs(*cart, 5, 1, 30, 31));

    setBank(*cart, 0, 11);                           // 2 KB banks ignore bit 0
    setBank(*cart, 1, 20);
    for (uint8_t i = 2; i < 6; i++)
        setBank(*cart, i, static_cast<uint8_t>(30 + i));
    CHECK(chrIs(*cart, { 10, 11, 20, 21, 32, 33, 34, 35 }));
    cart->cpuWrite(0x8000, 0x80);                    // CHR mode 1: the pattern tables swap
    CHECK(chrIs(*cart, { 32, 33, 34, 35, 10, 11, 20, 21 }));
    cart->ppuWrite(0x0000, 0xEE);                    // ROM
    CHECK(cart->ppuRead(0x0000) == 32);

    cart->cpuWrite(0xA000, 0);
    CHECK(cart->mirroring() == Mirroring::Vertical);
    cart->cpuWrite(0xA000, 1);
    CHECK(cart->mirroring() == Mirroring::Horizontal);
    auto fourScreen = load(makeImage(2, 1, 0x48));
    fourScreen->cpuWrite(0xA000, 0);
    CHECK(fourScreen->mirroring() == Mirroring::FourScreen);

    cart->cpuWrite(0xA001, 0x80);                    // PRG RAM on
    cart->cpuWrite(0x6123, 0x5A);
    CHECK(cart->cpuRead(0x6123, 0xFF) == 0x5A);
    cart->cpuWrite(0xA001, 0xC0);                    // write protected
    cart->cpuWrite(0x6123, 0x11);
    CHECK(cart->cpuRead(0x6123, 0xFF) == 0x5A);
    cart->cpuWrite(0xA001, 0x00);                    // off: open bus
    CHECK(cart->cpuRead(0x6123, 0xFF) == 0xFF);

    auto chrRam = load(makeImage(2, 0));
    chrRam->ppuWrite(0x0400, 0x77);
    CHECK(chrRam->chrIsRam() && chrRam->ppuRead(0x0400) == 0x77);
}

// ---------------------------------------------------------------------------
// Scanline IRQ
// ---------------------------------------------------------------------------
// Where the IRQ comes in a frame with the counter reloaded during vblank: { scanline, dot }, or { -1, -1 }
static std::pair<int, int> irqPosition(uint8_t ctrl, uint8_t latch, int sprites = 0, uint8_t mask = 0x18)
{
    auto cart = load(makeImage(2, 1));
    Ppu ppu;
    ppu.connectCartridge(cart.get());
    for (int i = 0; i < 64; i++)                     // `sprites` of them on lines 51-58, the rest hidden
    {
        ppu.cpuWrite(4, i < sprites ? 50 : 0xFF);
        for (int j = 0; j < 3; j++)
            ppu.cpuWrite(4, 0);
    }
    ppu.cpuWrite(0, ctrl);
    ppu.cpuWrite(1, mask);
    while (!(ppu.scanline() == 245 && ppu.dot() == 0))
        ppu.clock();
    cart->cpuWrite(0xE000, 0);
    cart->cpuWrite(0xC000, latch);
    cart->cpuWrite(0xC001, 0);
    cart->cpuWrite(0xE001, 0);
    do
    {
        const std::pair<int, int> position = { ppu.scanline(), ppu.dot() };
        ppu.clock();
        if (cart->irq())
            return position;
    } while (!(ppu.scanline() == 245 && ppu.dot() == 0));
    return { -1, -1 };
}

static void testScanlineIrq()
{
    using Position = std::pair<int, int>;
    const Position never = { -1, -1 };

    // Background at $0000, sprites at $1000: A12 rises at the first sprite pattern fetch. The pre-render
    // line loads the latch, every visible line then counts down one.
    CHECK(irqPosition(0x08, 0) == Position(261, 261));
    CHECK(irqPosition(0x08, 1) == Position(0, 261));
    CHECK(irqPosition(0x08, 193) == Position(192, 261));
    CHECK(irqPosition(0x08, 240) == Position(239, 261));
    CHECK(irqPosition(0x08, 241) == never);          // 241 counts per frame, no more

    // The other way round it rises when the next line's first tile is fetched. The pre-render line counts
    // twice: A12 was low all through vblank, so its own first background fetch (dot 5) is a rise as well.
    CHECK(irqPosition(0x10, 0) == Position(261, 5));
    CHECK(irqPosition(0x10, 1) == Position(261, 325));
    CHECK(irqPosition(0x10, 2) == Position(0, 325));
    CHECK(irqPosition(0x10, 240) == Position(238, 325));

    // the number of sprites makes no difference, nor does 8x16 mode with sprites from $1000
    CHECK(irqPosition(0x08, 60, 8) == Position(59, 261));
    CHECK(irqPosition(0x08, 60, 3) == Position(59, 261));
    CHECK(irqPosition(0x20, 60) == Position(59, 261));

    // both in the same table: A12 never goes from a long low to high
    CHECK(irqPosition(0x00, 1) == never);
    // rendering off: nothing is fetched
    CHECK(irqPosition(0x08, 1, 0, 0x00) == never);

    // acknowledging, and disabling
    auto cart = load(makeImage(2, 1));
    uint64_t dot = 0;
    const auto rise = [&] {
        cart->ppuBusAddress(0x0000, dot += 100);
        cart->ppuBusAddress(0x1000, dot += 100);
    };
    cart->cpuWrite(0xC000, 2);
    cart->cpuWrite(0xC001, 0);
    cart->cpuWrite(0xE001, 0);
    rise(); rise();
    CHECK(!cart->irq());
    rise();
    CHECK(cart->irq());
    rise();
    CHECK(cart->irq());                              // held until acknowledged
    cart->cpuWrite(0xE000, 0);
    CHECK(!cart->irq());
    for (int i = 0; i < 10; i++)
        rise();
    CHECK(!cart->irq());                             // counts on, but silently
}

// ---------------------------------------------------------------------------
// The whole console
// ---------------------------------------------------------------------------
static void put(std::vector<uint8_t>& image, int offset, std::initializer_list<uint8_t> bytes)
{
    for (uint8_t b : bytes)
        image[static_cast<size_t>(16 + offset++)] = b;
}

// The background is one tile. The NMI handler gives it colour 1 and sets up the IRQ, and the IRQ
// handler switches CHR banks so that it has colour 2 from there on.
static void testSplitScreen()
{
    for (int line : { 1, 100, 192, 239 })
    {
        auto image = makeImage(2, 1);
        const int chr = 2 * 16384;
        for (int i = 0; i < 8192; i++)               // 2 KB bank n: solid colour n
        {
            const int bank = i / 2048;
            image[static_cast<size_t>(16 + chr + i)] = ((i & 8) ? (bank & 2) : (bank & 1)) ? 0xFF : 0x00;
        }
        const int fixed = 3 * 8192;                  // $E000
        put(image, fixed, {
            0xA9, 0x40, 0x8D, 0x17, 0x40,                                  // no APU frame IRQ
            0xA9, 0x3F, 0x8D, 0x06, 0x20, 0xA9, 0x00, 0x8D, 0x06, 0x20,    // palette at $3F00
            0xA9, 0x0F, 0x8D, 0x07, 0x20, 0xA9, 0x11, 0x8D, 0x07, 0x20,
            0xA9, 0x16, 0x8D, 0x07, 0x20,
            0xA9, 0x00, 0x8D, 0x06, 0x20, 0x8D, 0x06, 0x20,
            0xA9, 0x88, 0x8D, 0x00, 0x20,                                  // NMI on, sprites at $1000
            0xA9, 0x0A, 0x8D, 0x01, 0x20,                                  // background on
            0x58, 0x4C, 0x31, 0xE0 });                                     // CLI / JMP *
        put(image, fixed + 0x100, {                                        // NMI
            0xA9, 0x00, 0x8D, 0x00, 0x80, 0xA9, 0x02, 0x8D, 0x01, 0x80,    // R0 = 2
            0xA9, static_cast<uint8_t>(line), 0x8D, 0x00, 0xC0, 0x8D, 0x01, 0xC0,
            0x8D, 0x00, 0xE0, 0x8D, 0x01, 0xE0, 0x40 });
        put(image, fixed + 0x200, {                                        // IRQ
            0xA9, 0x04, 0x8D, 0x01, 0x80, 0x8D, 0x00, 0xE0, 0x40 });       // R0 = 4, acknowledge
        put(image, fixed + 0x1FFA, { 0x00, 0xE1, 0x00, 0xE0, 0x00, 0xE2 });

        Nes nes(load(image));
        nes.reset();
        CHECK(nes.bus().read(0xE031) == 0x4C);       // the JMP * jumps to itself
        for (int i = 0; i < 4; i++)
            nes.runFrame();

        bool clean = true;
        for (int y = 0; y < Ppu::kHeight; y++)
            for (int x = 0; x < Ppu::kWidth; x++)
                clean = clean && nes.ppu().frame()[y * Ppu::kWidth + x] == (y < line ? 0x11 : 0x16);
        CHECK(clean);
    }
}

// Notes when the CPU's writes to $8000-$FFFF and reads of $6000 arrive, in PPU dots
class TimingCartridge : public Cartridge
{
public:
    explicit TimingCartridge(std::vector<uint8_t> program) : m_program(std::move(program)) {}
    uint8_t cpuRead(uint16_t address, uint8_t) override
    {
        if (address == 0x6000)
            note();
        if (address >= 0xFFFA)
            return (address & 1) ? 0x80 : 0x00;      // every vector: $8000
        const size_t offset = address - 0x8000u;
        return address >= 0x8000 && offset < m_program.size() ? m_program[offset] : 0xEA;
    }
    void    cpuWrite(uint16_t, uint8_t) override { note(); }
    uint8_t ppuRead(uint16_t) override { return 0; }
    void    ppuWrite(uint16_t, uint8_t) override {}

    Ppu* ppu = nullptr;
    std::vector<int> times;

private:
    void note() { times.push_back(ppu->scanline() * 341 + ppu->dot()); }
    std::vector<uint8_t> m_program;
};

static void testAccessTiming()
{
    // { instruction, cycle of its access, cycles in all }
    struct Case { std::vector<uint8_t> code; int accessCycle; int cycles; };
    const Case cases[] = {
        { { 0x8D, 0x00, 0x90 }, 4, 4 },              // STA $9000
        { { 0xAD, 0x00, 0x60 }, 4, 4 },              // LDA $6000
        { { 0x2C, 0x00, 0x60 }, 4, 4 },              // BIT $6000
    };
    for (const Case& c : cases)
    {
        auto owned = std::make_unique<TimingCartridge>(c.code);
        TimingCartridge* cart = owned.get();
        Nes nes(std::move(owned));
        cart->ppu = &nes.ppu();
        nes.reset();
        const int start = nes.ppu().scanline() * 341 + nes.ppu().dot();
        CHECK(nes.step() == c.cycles);
        CHECK(cart->times.size() == 1 && cart->times[0] - start == c.accessCycle * 3);
        CHECK(nes.ppu().scanline() * 341 + nes.ppu().dot() - start == c.cycles * 3);
    }

    // However many accesses an instruction makes, the PPU ends up exactly 3 dots per cycle further
    bool exact = true;
    for (int opcode = 0; opcode < 256; opcode++)
    {
        auto owned = std::make_unique<TimingCartridge>(std::vector<uint8_t>{ static_cast<uint8_t>(opcode), 0x10, 0x02 });
        TimingCartridge* cart = owned.get();
        Nes nes(std::move(owned));
        cart->ppu = &nes.ppu();
        nes.reset();
        const int start = nes.ppu().scanline() * 341 + nes.ppu().dot();
        const int cycles = nes.step();
        exact = exact && nes.ppu().scanline() * 341 + nes.ppu().dot() - start == cycles * 3;
    }
    CHECK(exact);
}

int main()
{
    testBanks();
    testScanlineIrq();
    testSplitScreen();
    testAccessTiming();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
