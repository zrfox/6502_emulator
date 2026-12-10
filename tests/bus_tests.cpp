// Tests for the bus layer: which accesses the CPU makes, the NES memory map, and the iNES loader.
//
// Standalone, like cpu_tests.cpp. From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\bus_tests.cpp CPU_6502.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp /Fe:bus_tests.exe
//   bus_tests.exe

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#include "../CPU_6502.h"
#include "../Cartridge.h"
#include "../NesBus.h"

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond) do { ++s_checks; if (!(cond)) { ++s_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

// ---------------------------------------------------------------------------
// A flat bus that records every access, to check the CPU touches memory exactly like the real chip
// (on the NES a stray read of $2002 / $2007 or a missing double write changes hardware state).
// ---------------------------------------------------------------------------
struct Access { bool isWrite; uint16_t address; uint8_t value; };

class RecordingBus : public FlatBus
{
public:
    uint8_t read(uint16_t address) override
    {
        uint8_t value = FlatBus::read(address);
        log.push_back({ false, address, value });
        return value;
    }
    void write(uint16_t address, uint8_t value) override
    {
        log.push_back({ true, address, value });
        FlatBus::write(address, value);
    }
    std::vector<Access> log;
};

// runs the instruction at $0200 and returns the accesses it made
static std::vector<Access> run(std::initializer_list<uint8_t> bytes)
{
    RecordingBus bus;
    uint16_t a = 0x0200;
    for (uint8_t b : bytes)
        bus[a++] = b;
    CPU_6502 cpu(bus);
    cpu.m_programCounter = 0x0200;
    cpu.executeInstruction();
    return bus.log;
}

static int countAccesses(const std::vector<Access>& log, uint16_t address, bool isWrite)
{
    int n = 0;
    for (const Access& a : log)
        if (a.address == address && a.isWrite == isWrite)
            n++;
    return n;
}

static void testCpuAccessPattern()
{
    // a store never reads its target
    auto log = run({ 0x8D, 0x02, 0x20 });           // STA $2002
    CHECK(countAccesses(log, 0x2002, false) == 0);
    CHECK(countAccesses(log, 0x2002, true) == 1);

    log = run({ 0x8E, 0x07, 0x20 });                // STX $2007
    CHECK(countAccesses(log, 0x2007, false) == 0);

    log = run({ 0x9E, 0x07, 0x20 });                // SHX $2007,Y
    CHECK(countAccesses(log, 0x2007, false) == 0);

    // a load reads it exactly once
    log = run({ 0xAD, 0x02, 0x20 });                // LDA $2002
    CHECK(countAccesses(log, 0x2002, false) == 1);
    CHECK(log.size() == 4);                         // opcode, 2 operand bytes, the load

    // read-modify-write: one read, then the old value and the new value are written
    log = run({ 0xEE, 0x00, 0x30 });                // INC $3000 (holds 0)
    CHECK(countAccesses(log, 0x3000, false) == 1);
    CHECK(countAccesses(log, 0x3000, true) == 2);
    CHECK(log.size() == 6 && log[4].value == 0x00 && log[5].value == 0x01);

    log = run({ 0x0F, 0x00, 0x30 });                // SLO $3000 (undocumented RMW)
    CHECK(countAccesses(log, 0x3000, true) == 2);

    // accumulator mode and implied instructions touch nothing but the opcode
    log = run({ 0x0A });                            // ASL A
    CHECK(log.size() == 1);
    log = run({ 0xE8 });                            // INX
    CHECK(log.size() == 1);

    // JMP / JSR do not read their target
    log = run({ 0x4C, 0x02, 0x20 });                // JMP $2002
    CHECK(countAccesses(log, 0x2002, false) == 0);
    log = run({ 0x20, 0x02, 0x20 });                // JSR $2002
    CHECK(countAccesses(log, 0x2002, false) == 0);

    // undocumented NOPs with an operand DO read it
    log = run({ 0x0C, 0x02, 0x20 });                // NOP $2002
    CHECK(countAccesses(log, 0x2002, false) == 1);
}

// ---------------------------------------------------------------------------
// iNES images built in memory
// ---------------------------------------------------------------------------
static std::vector<uint8_t> makeINes(uint8_t prgBanks, uint8_t chrBanks, uint8_t flags6 = 0, uint8_t flags7 = 0)
{
    std::vector<uint8_t> image = { 'N', 'E', 'S', 0x1A, prgBanks, chrBanks, flags6, flags7, 0, 0, 0, 0, 0, 0, 0, 0 };
    for (size_t i = 0; i < prgBanks * 16384u; i++)
        image.push_back(static_cast<uint8_t>(i >> 8));        // byte = its offset's high byte
    for (size_t i = 0; i < chrBanks * 8192u; i++)
        image.push_back(0xC0);
    return image;
}

static std::unique_ptr<Cartridge> load(const std::vector<uint8_t>& image, std::string& error)
{
    return Cartridge::fromINes(image.data(), image.size(), error);
}

static void testCartridgeLoader()
{
    std::string error;

    // NROM-128: 16 KB appears at both $8000 and $C000
    auto cart = load(makeINes(1, 1), error);
    CHECK(cart != nullptr);
    CHECK(cart->mapperNumber() == 0);
    CHECK(cart->mirroring() == Mirroring::Horizontal);
    CHECK(cart->cpuRead(0x8123, 0) == 0x01 && cart->cpuRead(0xC123, 0) == 0x01);
    CHECK(cart->cpuRead(0xFFFF, 0) == 0x3F);
    cart->cpuWrite(0x8123, 0x99);                   // ROM ignores writes
    CHECK(cart->cpuRead(0x8123, 0) == 0x01);
    cart->cpuWrite(0x6000, 0x5A);                   // PRG RAM
    CHECK(cart->cpuRead(0x6000, 0) == 0x5A);
    CHECK(cart->cpuRead(0x5000, 0xAB) == 0xAB);     // unmapped -> open bus
    CHECK(cart->ppuRead(0x0000) == 0xC0);
    cart->ppuWrite(0x0000, 0x11);                   // CHR ROM ignores writes
    CHECK(cart->ppuRead(0x0000) == 0xC0);

    // NROM-256: 32 KB, no mirroring
    cart = load(makeINes(2, 1, 0x01), error);
    CHECK(cart && cart->cpuRead(0xC000, 0) == 0x40);
    CHECK(cart->mirroring() == Mirroring::Vertical);

    // no CHR ROM -> 8 KB of CHR RAM
    cart = load(makeINes(1, 0), error);
    CHECK(cart && cart->chrIsRam() && cart->chrSize() == 8192);
    cart->ppuWrite(0x1FFF, 0x77);
    CHECK(cart->ppuRead(0x1FFF) == 0x77);

    // errors
    CHECK(load({ 'N', 'O', 'P', 'E' }, error) == nullptr);
    auto truncated = makeINes(2, 1);
    truncated.resize(truncated.size() - 1);
    CHECK(load(truncated, error) == nullptr && error.find("truncated") != std::string::npos);
    CHECK(load(makeINes(1, 1, 0xF0), error) == nullptr && error.find("mapper 15") != std::string::npos);

    // junk in bytes 12-15 ("DiskDude!"): the mapper high nibble in byte 7 is ignored
    auto junk = makeINes(1, 1, 0x00, 0x40);
    junk[12] = 'D'; junk[13] = 'u'; junk[14] = 'd'; junk[15] = 'e';
    cart = load(junk, error);
    CHECK(cart && cart->mapperNumber() == 0);
    // ...but with a clean header it is used (mapper $40 = 64, not supported)
    CHECK(load(makeINes(1, 1, 0x00, 0x40), error) == nullptr);

    // trainer: 512 bytes before PRG, loaded at $7000
    auto trained = makeINes(1, 1, 0x04);
    trained.insert(trained.begin() + 16, 512, 0xEE);
    cart = load(trained, error);
    CHECK(cart && cart->cpuRead(0x7000, 0) == 0xEE && cart->cpuRead(0x8100, 0) == 0x01);
}

// ---------------------------------------------------------------------------
// NES memory map
// ---------------------------------------------------------------------------
static void testNesBus()
{
    std::string error;
    NesBus bus;
    bus.insertCartridge(load(makeINes(1, 1), error));

    // 2 KB of RAM mirrored four times
    bus.write(0x0001, 0x42);
    CHECK(bus.read(0x0801) == 0x42 && bus.read(0x1001) == 0x42 && bus.read(0x1801) == 0x42);
    bus.write(0x1FFF, 0x24);
    CHECK(bus.ram()[0x07FF] == 0x24);

    // $4000 is write only: open bus returns the last value on the data bus
    bus.read(0x0001);
    CHECK(bus.read(0x4000) == 0x42);

    // cartridge space
    CHECK(bus.read(0xC123) == 0x01);
}

// ---------------------------------------------------------------------------
// Controllers ($4016 / $4017)
// ---------------------------------------------------------------------------
static void testControllers()
{
    NesBus bus;
    bus.controller(0).setButtons(Controller::A | Controller::Start | Controller::Right);
    bus.controller(1).setButtons(Controller::B | Controller::Down);

    // strobe, then 8 reads in the order A B Select Start Up Down Left Right, then 1s
    bus.write(0x4016, 1);
    bus.write(0x4016, 0);
    const uint8_t expected1[8] = { 1, 0, 0, 1, 0, 0, 0, 1 };
    const uint8_t expected2[8] = { 0, 1, 0, 0, 0, 1, 0, 0 };
    for (int i = 0; i < 8; i++)
    {
        CHECK((bus.read(0x4016) & 1) == expected1[i]);
        CHECK((bus.read(0x4017) & 1) == expected2[i]);
    }
    CHECK((bus.read(0x4016) & 1) == 1 && (bus.read(0x4016) & 1) == 1);
    CHECK((bus.read(0x4017) & 1) == 1);

    // buttons pressed after the strobe are not seen until the next strobe
    bus.write(0x4016, 1);
    bus.write(0x4016, 0);
    bus.controller(0).setButtons(Controller::B);
    CHECK((bus.read(0x4016) & 1) == 1);    // still the latched A
    CHECK((bus.read(0x4016) & 1) == 0);    // latched B was up

    // while strobe is high every read returns the live A button and nothing shifts
    bus.write(0x4016, 1);
    bus.controller(0).setButtons(Controller::A);
    CHECK((bus.read(0x4016) & 1) == 1 && (bus.read(0x4016) & 1) == 1);
    bus.controller(0).setButtons(0);
    CHECK((bus.read(0x4016) & 1) == 0);

    // $4017 writes are the APU frame counter, not a strobe
    bus.controller(0).setButtons(Controller::A);
    bus.write(0x4016, 0);                  // latch A
    bus.read(0x4016);                      // consume A
    bus.write(0x4017, 1);
    CHECK((bus.read(0x4016) & 1) == 0);    // continued with B, not reloaded

    // bits 5-7 are open bus: after `LDA $4016` that is $40, the operand's high byte
    bus.write(0x4016, 1);
    bus.ram()[0] = 0x40;
    bus.read(0x0000);
    CHECK(bus.read(0x4016) == 0x41);
}

static void testControllerReadByCpu()
{
    std::string error;
    auto image = makeINes(1, 1);
    // $8000: LDA #1 / STA $4016 / LDA #0 / STA $4016 / LDX #8
    // loop:  LDA $4016 / LSR A / ROL $00 / DEX / BNE loop / JAM
    // Result in $00 has A in bit 7 ... Right in bit 0 (the usual polling routine).
    const uint8_t program[] = {
        0xA9, 0x01, 0x8D, 0x16, 0x40, 0xA9, 0x00, 0x8D, 0x16, 0x40, 0xA2, 0x08,
        0xAD, 0x16, 0x40, 0x4A, 0x26, 0x00, 0xCA, 0xD0, 0xF7, 0x02,
    };
    for (size_t i = 0; i < sizeof(program); i++)
        image[16 + i] = program[i];
    NesBus bus;
    bus.insertCartridge(load(image, error));
    bus.controller(0).setButtons(Controller::A | Controller::Up | Controller::Right);
    CPU_6502 cpu(bus);
    cpu.m_programCounter = 0x8000;
    for (int i = 0; i < 100 && !cpu.isJammed(); i++)
        cpu.executeInstruction();
    CHECK(cpu.isJammed());
    CHECK(bus.ram()[0] == 0x89);           // A (bit 7) + Up (bit 3) + Right (bit 0)
}

static void testOamDmaStall()
{
    std::string error;
    auto image = makeINes(1, 1);
    // program at $8000 (offset 16 in the image): LDA #$02 / STA $4014 / NOP
    const uint8_t program[] = { 0xA9, 0x02, 0x8D, 0x14, 0x40, 0xEA };
    for (size_t i = 0; i < sizeof(program); i++)
        image[16 + i] = program[i];
    NesBus bus;
    bus.insertCartridge(load(image, error));
    CPU_6502 cpu(bus);
    cpu.m_programCounter = 0x8000;

    CHECK(cpu.executeInstruction() == 2);          // LDA #
    // cycle count after STA = 2 + 4 = 6 (even) -> 513 stall cycles
    CHECK(cpu.executeInstruction() == 4 + 513);
    CHECK(cpu.executeInstruction() == 2);          // NOP: the stall is not charged twice

    // starting one cycle later flips the parity -> 514
    NesBus bus2;
    bus2.insertCartridge(load(image, error));
    CPU_6502 cpu2(bus2);
    cpu2.m_programCounter = 0x8000;
    cpu2.m_totalCycles = 1;
    cpu2.executeInstruction();
    CHECK(cpu2.executeInstruction() == 4 + 514);
}

int main()
{
    testCpuAccessPattern();
    testCartridgeLoader();
    testNesBus();
    testControllers();
    testControllerReadByCpu();
    testOamDmaStall();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
