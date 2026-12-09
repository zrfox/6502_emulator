// Regression tests for CPU_6502 that nestest does not cover: decimal mode, JAM, interrupt timing,
// PC wrap-around and the unstable undocumented opcodes.
//
// Standalone (not part of the Visual Studio project, which builds the nestest runner in main.cpp).
// From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\cpu_tests.cpp CPU_6502.cpp /Fe:cpu_tests.exe
//   cpu_tests.exe
// /fsanitize=address is optional; it turns an out-of-bounds memory access into a hard failure.

#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "../CPU_6502.h"

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond) do { ++s_checks; if (!(cond)) { ++s_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

// Load bytes at `address`, point PC there.
static void load(CPU_6502& cpu, uint16_t address, std::initializer_list<uint8_t> bytes)
{
    uint16_t a = address;
    for (uint8_t b : bytes)
        cpu.m_memoryMap[a++] = b;
    cpu.m_programCounter = address;
}

// ---------------------------------------------------------------------------
// Decimal mode, checked exhaustively against the algorithms in Bruce Clark's
// "Decimal Mode" tutorial (6502.org), Appendix A, NMOS 6502 column. These are written
// differently from the CPU code on purpose (signed arithmetic for V).
// ---------------------------------------------------------------------------
struct Result { uint8_t a, c, z, n, v; };

static Result referenceAdcDecimal(int a, int b, int c)
{
    int al = (a & 0x0F) + (b & 0x0F) + c;                 // 1a
    if (al >= 0x0A) al = ((al + 0x06) & 0x0F) + 0x10;     // 1b
    int sum = (a & 0xF0) + (b & 0xF0) + al;               // 1c
    if (sum >= 0xA0) sum += 0x60;                         // 1e
    int signedSum = static_cast<int8_t>(a & 0xF0) + static_cast<int8_t>(b & 0xF0) + al;   // 2c
    Result r;
    r.a = static_cast<uint8_t>(sum);
    r.c = sum >= 0x100;
    r.z = ((a + b + c) & 0xFF) == 0;                      // 6502: Z from the binary sum
    r.n = (signedSum & 0x80) != 0;                        // 2e
    r.v = signedSum < -128 || signedSum > 127;            // 2f
    return r;
}

static Result referenceSbcDecimal(int a, int b, int c)
{
    int al = (a & 0x0F) - (b & 0x0F) + c - 1;             // 3a
    if (al < 0) al = ((al - 0x06) & 0x0F) - 0x10;         // 3b
    int diff = (a & 0xF0) - (b & 0xF0) + al;              // 3c
    if (diff < 0) diff -= 0x60;                           // 3d
    int binary = a - b - (1 - c);                         // 6502: all flags as in binary mode
    int signedBinary = static_cast<int8_t>(a) - static_cast<int8_t>(b) - (1 - c);
    Result r;
    r.a = static_cast<uint8_t>(diff);
    r.c = binary >= 0;
    r.z = (binary & 0xFF) == 0;
    r.n = (binary & 0x80) != 0;
    r.v = signedBinary < -128 || signedBinary > 127;
    return r;
}

static void testDecimalMode()
{
    CPU_6502 cpu;
    int mismatches = 0;
    for (int op = 0; op < 2; op++)
        for (int a = 0; a < 256; a++)
            for (int b = 0; b < 256; b++)
                for (int c = 0; c < 2; c++)
                {
                    load(cpu, 0x0200, { static_cast<uint8_t>(op ? 0xE9 : 0x69), static_cast<uint8_t>(b) });
                    cpu.m_accumulator = static_cast<uint8_t>(a);
                    cpu.m_carry = static_cast<uint8_t>(c);
                    cpu.m_decimal = 1;
                    cpu.executeInstruction();
                    Result e = op ? referenceSbcDecimal(a, b, c) : referenceAdcDecimal(a, b, c);
                    if (cpu.m_accumulator != e.a || cpu.m_carry != e.c || cpu.m_zero != e.z
                        || cpu.m_negative != e.n || cpu.m_overflow != e.v)
                    {
                        if (++mismatches <= 5)
                            std::printf("  %s A=%02X M=%02X C=%d: got A=%02X C%d Z%d N%d V%d, want A=%02X C%d Z%d N%d V%d\n",
                                op ? "SBC" : "ADC", a, b, c, cpu.m_accumulator, cpu.m_carry, cpu.m_zero,
                                cpu.m_negative, cpu.m_overflow, e.a, e.c, e.z, e.n, e.v);
                    }
                }
    ++s_checks;
    if (mismatches) { ++s_failures; std::printf("FAIL decimal mode: %d mismatches\n", mismatches); }

    // a couple of plain BCD sanity values
    load(cpu, 0x0200, { 0x69, 0x01 });                       // 99 + 01 = 00, carry
    cpu.m_accumulator = 0x99; cpu.m_carry = 0; cpu.m_decimal = 1;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x00 && cpu.m_carry == 1);

    load(cpu, 0x0200, { 0xE9, 0x01 });                       // 00 - 01 = 99, borrow
    cpu.m_accumulator = 0x00; cpu.m_carry = 1; cpu.m_decimal = 1;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x99 && cpu.m_carry == 0);

    // NES (2A03) mode: D is set but arithmetic stays binary
    cpu.m_decimalModeEnabled = false;
    load(cpu, 0x0200, { 0x69, 0x01 });
    cpu.m_accumulator = 0x09; cpu.m_carry = 0; cpu.m_decimal = 1;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x0A);
}

// ---------------------------------------------------------------------------
// A 3-byte instruction at $FFFE: its high operand byte is at $0000, not $10000.
// ---------------------------------------------------------------------------
static void testProgramCounterWrap()
{
    CPU_6502 cpu;
    cpu.m_memoryMap[0xFFFE] = 0xAD;   // LDA abs
    cpu.m_memoryMap[0xFFFF] = 0x34;   // low byte
    cpu.m_memoryMap[0x0000] = 0x12;   // high byte, after wrap-around
    cpu.m_memoryMap[0x1234] = 0x5A;
    cpu.m_programCounter = 0xFFFE;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x5A);
    CHECK(cpu.m_programCounter == 0x0001);
}

static void testAssignMemory()
{
    CPU_6502 cpu;
    static uint8_t image[0x10001] = {};
    image[0xFFFF] = 0x42;
    CHECK(cpu.assignMemory(image, 0x10000));
    CHECK(!cpu.assignMemory(image, sizeof(image)));   // too big: truncated, reported
    CHECK(cpu.m_memoryMap[0xFFFF] == 0x42);
}

// ---------------------------------------------------------------------------
// JAM, reset, NMI, IRQ
// ---------------------------------------------------------------------------
static void testJamAndReset()
{
    CPU_6502 cpu;
    cpu.m_memoryMap[0xFFFC] = 0x00; cpu.m_memoryMap[0xFFFD] = 0x80;   // reset -> $8000
    cpu.m_memoryMap[0xFFFA] = 0x00; cpu.m_memoryMap[0xFFFB] = 0x90;   // NMI   -> $9000
    load(cpu, 0x0300, { 0x02, 0xEA });                                // JAM, NOP
    cpu.m_interruptDisable = 0;

    cpu.executeInstruction();
    CHECK(cpu.isJammed());
    CHECK(cpu.m_programCounter == 0x0300);
    uint64_t before = cpu.m_totalCycles;
    CHECK(cpu.executeInstruction() == 1);        // frozen, but time still passes
    CHECK(cpu.m_programCounter == 0x0300);
    CHECK(cpu.m_totalCycles == before + 1);
    CHECK(cpu.nmi() == 0);                       // interrupts ignored while jammed
    CHECK(cpu.irq() == 0);
    CHECK(cpu.m_programCounter == 0x0300);

    before = cpu.m_totalCycles;
    CHECK(cpu.reset() == 7);
    CHECK(!cpu.isJammed());
    CHECK(cpu.m_programCounter == 0x8000);
    CHECK(cpu.m_totalCycles == before + 7);

    before = cpu.m_totalCycles;
    CHECK(cpu.nmi() == 7);
    CHECK(cpu.m_programCounter == 0x9000);
    CHECK(cpu.m_totalCycles == before + 7);

    // every JAM opcode jams
    for (int op : { 0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72, 0x92, 0xB2, 0xD2, 0xF2 })
    {
        cpu.reset();
        load(cpu, 0x0400, { static_cast<uint8_t>(op) });
        cpu.executeInstruction();
        CHECK(cpu.isJammed());
    }
}

static void testIrqDelayAfterFlagChange()
{
    CPU_6502 cpu;
    cpu.m_memoryMap[0xFFFE] = 0x00; cpu.m_memoryMap[0xFFFF] = 0xA0;   // IRQ -> $A000

    // CLI: an IRQ that is already waiting is only taken after the NEXT instruction
    load(cpu, 0x0200, { 0x58, 0xEA, 0xEA });     // CLI, NOP, NOP
    cpu.m_interruptDisable = 1;
    cpu.reset();                                   // clears any delay state, I = 1
    cpu.m_programCounter = 0x0200;
    cpu.executeInstruction();                      // CLI
    CHECK(cpu.m_interruptDisable == 0);
    CHECK(cpu.irq() == 0);                         // still masked for one instruction
    cpu.executeInstruction();                      // NOP
    CHECK(cpu.irq() == 7);
    CHECK(cpu.m_programCounter == 0xA000);
    // pushed return address is the second NOP
    CHECK(cpu.m_memoryMap[0x01FD] == 0x02 && cpu.m_memoryMap[0x01FC] == 0x02);

    // SEI: an IRQ waiting right at SEI is still taken (with I set in the pushed status)
    cpu.reset();
    load(cpu, 0x0200, { 0x78, 0xEA });             // SEI, NOP
    cpu.m_interruptDisable = 0;
    cpu.executeInstruction();                      // SEI (I was 0 before it)
    CHECK(cpu.irq() == 7);
    CHECK((cpu.m_memoryMap[0x01FB] & 0x04) != 0);

    // RTI restores I with no delay
    cpu.reset();
    cpu.m_stackPtr = 0xFC;
    cpu.m_memoryMap[0x01FD] = 0x20;                // status with I clear
    cpu.m_memoryMap[0x01FE] = 0x00; cpu.m_memoryMap[0x01FF] = 0x03;   // return to $0300
    load(cpu, 0x0200, { 0x40 });                   // RTI
    cpu.executeInstruction();
    CHECK(cpu.m_programCounter == 0x0300);
    CHECK(cpu.irq() == 7);
}

// ---------------------------------------------------------------------------
// Undocumented opcodes that nestest does not exercise
// ---------------------------------------------------------------------------
static void testUnstableOpcodes()
{
    CPU_6502 cpu;

    // ANC #$80, A=$FF -> A=$80, N=1, C=N
    load(cpu, 0x0200, { 0x0B, 0x80 }); cpu.m_accumulator = 0xFF; cpu.m_carry = 0;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x80 && cpu.m_negative == 1 && cpu.m_carry == 1);

    // ALR #$03, A=$FF -> AND = $03, LSR -> $01, C=1
    load(cpu, 0x0200, { 0x4B, 0x03 }); cpu.m_accumulator = 0xFF;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x01 && cpu.m_carry == 1 && cpu.m_zero == 0 && cpu.m_negative == 0);

    // ARR (binary). C = bit 6 of the result, V = bit 6 XOR bit 5
    load(cpu, 0x0200, { 0x6B, 0xC0 }); cpu.m_accumulator = 0xC0; cpu.m_carry = 1; cpu.m_decimal = 0;
    cpu.executeInstruction();                      // $C0 -> ROR with C=1 -> $E0
    CHECK(cpu.m_accumulator == 0xE0 && cpu.m_carry == 1 && cpu.m_overflow == 0 && cpu.m_negative == 1);
    load(cpu, 0x0200, { 0x6B, 0xFF }); cpu.m_accumulator = 0x40; cpu.m_carry = 0;
    cpu.executeInstruction();                      // $40 -> $20
    CHECK(cpu.m_accumulator == 0x20 && cpu.m_carry == 0 && cpu.m_overflow == 1);

    // SBX #imm: X = (A & X) - imm, C like CMP
    load(cpu, 0x0200, { 0xCB, 0x10 }); cpu.m_accumulator = 0xF0; cpu.m_indexRegX = 0x3C;
    cpu.executeInstruction();
    CHECK(cpu.m_indexRegX == 0x20 && cpu.m_carry == 1 && cpu.m_accumulator == 0xF0);
    load(cpu, 0x0200, { 0xCB, 0x40 }); cpu.m_accumulator = 0xF0; cpu.m_indexRegX = 0x3C;
    cpu.executeInstruction();
    CHECK(cpu.m_indexRegX == 0xF0 && cpu.m_carry == 0 && cpu.m_negative == 1);

    // LAS abs,Y: A = X = SP = mem & SP
    cpu.m_memoryMap[0x1234] = 0xF3;
    load(cpu, 0x0200, { 0xBB, 0x34, 0x12 }); cpu.m_indexRegY = 0; cpu.m_stackPtr = 0x5F;
    cpu.executeInstruction();
    CHECK(cpu.m_accumulator == 0x53 && cpu.m_indexRegX == 0x53 && cpu.m_stackPtr == 0x53);

    // SHX abs,Y, no page cross: store X & (H+1)
    load(cpu, 0x0200, { 0x9E, 0x00, 0x10 }); cpu.m_indexRegX = 0xFF; cpu.m_indexRegY = 0x05;
    cpu.m_memoryMap[0x1005] = 0;
    cpu.executeInstruction();
    CHECK(cpu.m_memoryMap[0x1005] == 0x11);
    // SHX with a page cross: the stored value also becomes the high byte of the address
    load(cpu, 0x0200, { 0x9E, 0xFF, 0x10 }); cpu.m_indexRegX = 0x01; cpu.m_indexRegY = 0x02;
    cpu.m_memoryMap[0x0101] = 0xAA; cpu.m_memoryMap[0x1101] = 0xAA;
    cpu.executeInstruction();
    CHECK(cpu.m_memoryMap[0x0101] == 0x01 && cpu.m_memoryMap[0x1101] == 0xAA);

    // SHY abs,X
    load(cpu, 0x0200, { 0x9C, 0x00, 0x20 }); cpu.m_indexRegY = 0xFF; cpu.m_indexRegX = 0x01;
    cpu.executeInstruction();
    CHECK(cpu.m_memoryMap[0x2001] == 0x21);

    // TAS abs,Y: SP = A & X, store SP & (H+1)
    load(cpu, 0x0200, { 0x9B, 0x00, 0x30 }); cpu.m_accumulator = 0xF7; cpu.m_indexRegX = 0x3F; cpu.m_indexRegY = 0;
    cpu.executeInstruction();
    CHECK(cpu.m_stackPtr == 0x37 && cpu.m_memoryMap[0x3000] == 0x31);

    // SHA (zp),Y
    cpu.m_memoryMap[0x0010] = 0x00; cpu.m_memoryMap[0x0011] = 0x40;
    load(cpu, 0x0200, { 0x93, 0x10 }); cpu.m_accumulator = 0xFF; cpu.m_indexRegX = 0xFF; cpu.m_indexRegY = 0x01;
    cpu.executeInstruction();
    CHECK(cpu.m_memoryMap[0x4001] == 0x41);

    // undocumented NOPs skip the right number of bytes and take the right number of cycles
    struct NopCase { uint8_t op; uint16_t length; int cycles; };
    for (NopCase n : { NopCase{ 0x1A, 1, 2 }, NopCase{ 0x80, 2, 2 }, NopCase{ 0x04, 2, 3 },
                       NopCase{ 0x14, 2, 4 }, NopCase{ 0x0C, 3, 4 }, NopCase{ 0x1C, 3, 4 } })
    {
        load(cpu, 0x0200, { n.op, 0x00, 0x00 }); cpu.m_indexRegX = 0;
        CHECK(cpu.executeInstruction() == n.cycles);
        CHECK(cpu.m_programCounter == 0x0200 + n.length);
    }
    load(cpu, 0x0200, { 0x1C, 0xFF, 0x00 }); cpu.m_indexRegX = 1;   // NOP abs,X with a page cross
    CHECK(cpu.executeInstruction() == 5);
}

int main()
{
    testDecimalMode();
    testProgramCounterWrap();
    testAssignMemory();
    testJamAndReset();
    testIrqDelayAfterFlagChange();
    testUnstableOpcodes();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
