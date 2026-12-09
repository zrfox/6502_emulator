#include <iostream>
#include "CPU_6502.h"

// pc by value so the disassembler never touches the real CPU state
int disassemble6502(unsigned char* codeBuffer, int pc);

// ---------------------------------------------------------------------------
// Base cycle count per opcode (before page-cross / branch-taken penalties), NMOS 6502,
// undocumented opcodes included.
// JAM opcodes ($02, $12, ...) are listed as 1: a jammed CPU is frozen, and every call to
// executeInstruction() just lets one more cycle pass, so cycle-budgeted run loops still end.
// ---------------------------------------------------------------------------
static const uint8_t s_baseCycles[256] = {
    //  0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F
        7, 6, 1, 8, 3, 3, 5, 5, 3, 2, 2, 2, 4, 4, 6, 6, // 0x
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // 1x
        6, 6, 1, 8, 3, 3, 5, 5, 4, 2, 2, 2, 4, 4, 6, 6, // 2x
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // 3x
        6, 6, 1, 8, 3, 3, 5, 5, 3, 2, 2, 2, 3, 4, 6, 6, // 4x
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // 5x
        6, 6, 1, 8, 3, 3, 5, 5, 4, 2, 2, 2, 5, 4, 6, 6, // 6x
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // 7x
        2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4, // 8x
        2, 6, 1, 6, 4, 4, 4, 4, 2, 5, 2, 5, 5, 5, 5, 5, // 9x
        2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4, // Ax
        2, 5, 1, 5, 4, 4, 4, 4, 2, 4, 2, 4, 4, 4, 4, 4, // Bx
        2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6, // Cx
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // Dx
        2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6, // Ex
        2, 5, 1, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7, // Fx
};

CPU_6502::CPU_6502(Bus& bus)
    : m_bus(bus)
{
}

// RESET: registers cleared, I set, SP = $FD, PC loaded from the reset vector ($FFFC/$FFFD).
// Takes 7 cycles. Also the only way out of a JAM.
int CPU_6502::reset()
{
    m_accumulator = m_indexRegX = m_indexRegY = 0;
    m_stackPtr = 0xFD;
    m_carry = m_zero = m_decimal = m_overflow = m_negative = 0;
    m_interruptDisable = 1;
    m_jammed = false;
    m_irqUsesPreviousIFlag = false;
    m_programCounter = create16Bit(read(0xFFFC), read(0xFFFD));
    m_totalCycles += 7;
    return 7;
}

// ---------------------------------------------------------------------------
// General helpers
// ---------------------------------------------------------------------------
uint16_t CPU_6502::create16Bit(uint8_t lowByte, uint8_t highByte)
{
    return (static_cast<uint16_t>(highByte) << 8) | lowByte;
}

// a "page" is the high byte of the address
bool CPU_6502::crossesPage(uint16_t a, uint16_t b)
{
    return (a & 0xFF00) != (b & 0xFF00);
}

// ASCII base64 char -> the 6-bit value it represents ('=' or anything unknown -> 0)
uint8_t CPU_6502::decodeBase64(char charB64)
{
    return (charB64 >= 'A' && charB64 <= 'Z') ? (charB64 - 'A')
        : (charB64 >= 'a' && charB64 <= 'z') ? (charB64 - 'a' + 26)
        : (charB64 >= '0' && charB64 <= '9') ? (charB64 - '0' + 52)
        : (charB64 == '+') ? 62
        : (charB64 == '/') ? 63
        : 0;
}

// Read the next operand byte(s) and move PC past them. PC is uint16_t, so a 16-bit operand that
// starts at $FFFF reads its high byte from $0000.
uint8_t CPU_6502::fetch8()
{
    uint8_t value = read(this->m_programCounter);
    this->m_programCounter++;
    return value;
}

uint16_t CPU_6502::fetch16()
{
    uint8_t lowByte = fetch8();
    uint8_t highByte = fetch8();
    return create16Bit(lowByte, highByte);
}

// Status byte layout: N V 1 B D I Z C
// bit 5 always reads as 1. B is not a real flag: it is only set on the copy pushed by PHP/BRK.
uint8_t CPU_6502::getStatus() const
{
    return (m_negative << 7) | (m_overflow << 6) | 0x20 | (m_decimal << 3)
        | (m_interruptDisable << 2) | (m_zero << 1) | m_carry;
}

void CPU_6502::setStatus(uint8_t status)
{
    m_negative = (status >> 7) & 1;
    m_overflow = (status >> 6) & 1;
    m_decimal = (status >> 3) & 1;
    m_interruptDisable = (status >> 2) & 1;
    m_zero = (status >> 1) & 1;
    m_carry = status & 1;
}

// stack lives on page 1 ($0100-$01FF). SP is 8 bit and wraps silently, like the real hardware.
void CPU_6502::pushStack(uint8_t value)
{
    write(0x0100 | this->m_stackPtr, value);
    this->m_stackPtr--;
}

uint8_t CPU_6502::pullStack()
{
    this->m_stackPtr++;
    return read(0x0100 | this->m_stackPtr);
}

// Shared by BRK, IRQ and NMI. Pushes PCH, PCL, status; sets I; loads PC from the vector.
// BRK skips its padding byte (pushes PC+1) and sets the B bit on the pushed status copy.
void CPU_6502::interrupt(uint16_t vectorAddress, bool fromBrk)
{
    uint16_t returnAddress = fromBrk ? static_cast<uint16_t>(m_programCounter + 1) : m_programCounter;
    pushStack(returnAddress >> 8);
    pushStack(returnAddress & 0xFF);
    pushStack(getStatus() | (fromBrk ? 0x10 : 0x00));
    m_interruptDisable = 1;
    m_irqUsesPreviousIFlag = false;
    m_programCounter = create16Bit(read(vectorAddress), read(vectorAddress + 1));
}

// NMI cannot be masked, but a jammed CPU does not respond to anything except reset.
int CPU_6502::nmi()
{
    if (m_jammed)
        return 0;
    interrupt(0xFFFA, false);
    m_totalCycles += 7;
    return 7;
}

// IRQ is level triggered: call it before each instruction for as long as the line is held low.
int CPU_6502::irq()
{
    uint8_t interruptDisable = m_irqUsesPreviousIFlag ? m_previousIFlag : m_interruptDisable;
    if (m_jammed || interruptDisable)
        return 0;
    interrupt(0xFFFE, false);
    m_totalCycles += 7;
    return 7;
}

// ---------------------------------------------------------------------------
// Flag helpers
// ---------------------------------------------------------------------------
void CPU_6502::setCarry(bool value)
{
    this->m_carry = value ? 1 : 0;
}

// overflow can only occur if both operands have the same sign and the result has the opposite sign
void CPU_6502::setOverflow(uint8_t a, uint8_t b, uint8_t result)
{
    this->m_overflow = ((~(a ^ b) & (a ^ result)) & 0x80) ? 1 : 0;
}

void CPU_6502::setZero(uint8_t value)
{
    this->m_zero = (value == 0) ? 1 : 0;
}

void CPU_6502::setNegative(uint8_t value)
{
    this->m_negative = (value & 0x80) ? 1 : 0;
}

void CPU_6502::setZeroNegative(uint8_t value)
{
    setZero(value);
    setNegative(value);
}

// ---------------------------------------------------------------------------
// Address mode helpers. These return ADDRESSES, never values.
// ---------------------------------------------------------------------------
// Zero Page,X / Zero Page,Y: wraps around inside page zero, never crosses a page
uint16_t CPU_6502::getZeroPageOffsetAddress(uint8_t address, uint8_t offset)
{
    uint8_t addressAfterOffset = address + offset;   // uint8_t math = free wrap-around
    return static_cast<uint16_t>(addressAfterOffset);
}

// Absolute,X / Absolute,Y: reports whether the index pushed the address onto another page
uint16_t CPU_6502::getAbsoluteOffsetAddress(uint16_t absoluteAddress, uint8_t offset, bool& pageCrossed)
{
    uint16_t addressAfterOffset = absoluteAddress + offset;
    pageCrossed = crossesPage(absoluteAddress, addressAfterOffset);
    return addressAfterOffset;
}

// JMP ($xxxx) only. Recreates the 6502 bug: if the pointer sits at $xxFF the high byte is read from $xx00.
uint16_t CPU_6502::getIndirectAddress(uint16_t addressOfLowByte)
{
    uint16_t addressOfHighByte = ((addressOfLowByte & 0xFF) == 0xFF)
        ? (addressOfLowByte & 0xFF00)
        : (addressOfLowByte + 1);
    return create16Bit(read(addressOfLowByte), read(addressOfHighByte));
}

// (Indirect,X): pointer table on zero page, index X added with zero page wrap-around. Always 6 cycles.
uint16_t CPU_6502::getIndexedIndirectAddress(uint8_t tableAddress, uint8_t offset)
{
    uint8_t addressAfterOffset = tableAddress + offset;
    return create16Bit(read(addressAfterOffset), read(static_cast<uint8_t>(addressAfterOffset + 1)));
}

// (Indirect),Y: 16-bit pointer read from zero page (wrapping), then Y added. Page cross checked after adding Y.
uint16_t CPU_6502::getIndirectIndexedAddress(uint8_t zeroPageLowByte, uint8_t offset, bool& pageCrossed)
{
    uint16_t baseAddress = create16Bit(read(zeroPageLowByte), read(static_cast<uint8_t>(zeroPageLowByte + 1)));
    uint16_t addressAfterOffset = baseAddress + offset;
    pageCrossed = crossesPage(baseAddress, addressAfterOffset);
    return addressAfterOffset;
}

// ---------------------------------------------------------------------------
// Instruction functions
// ---------------------------------------------------------------------------
void CPU_6502::addBinary(uint8_t valueFromMemory)
{
    uint16_t sum = static_cast<uint16_t>(this->m_accumulator) + valueFromMemory + this->m_carry;
    uint8_t result = sum & 0xFF;
    setCarry(sum > 0xFF);
    setOverflow(this->m_accumulator, valueFromMemory, result);   // must run before A is overwritten
    this->m_accumulator = result;
    setZeroNegative(this->m_accumulator);
}

// Decimal mode follows the NMOS 6502 exactly, including its odd flags:
//   Z comes from the plain binary sum, N and V from the sum after the low digit is fixed up
//   but before the high digit is, and C from the fully corrected BCD result.
void CPU_6502::addWithCarry(uint8_t valueFromMemory)
{
    if (!(this->m_decimal && this->m_decimalModeEnabled))
    {
        addBinary(valueFromMemory);
        return;
    }

    uint8_t a = this->m_accumulator;
    int low = (a & 0x0F) + (valueFromMemory & 0x0F) + this->m_carry;
    if (low >= 0x0A)
        low = ((low + 0x06) & 0x0F) + 0x10;
    int sum = (a & 0xF0) + (valueFromMemory & 0xF0) + low;   // can reach $1xx

    setZero(static_cast<uint8_t>(a + valueFromMemory + this->m_carry));
    setNegative(static_cast<uint8_t>(sum));
    setOverflow(a, valueFromMemory, static_cast<uint8_t>(sum));
    if (sum >= 0xA0)
        sum += 0x60;
    setCarry(sum >= 0x100);
    this->m_accumulator = static_cast<uint8_t>(sum);
}

// A - M - (1-C)  ==  A + ~M + C, so binary SBC is just ADC with the operand inverted (flags come out
// right too). In decimal mode the NMOS 6502 sets every flag exactly as binary SBC would; only A differs.
void CPU_6502::subtractWithCarry(uint8_t valueFromMemory)
{
    if (!(this->m_decimal && this->m_decimalModeEnabled))
    {
        addBinary(valueFromMemory ^ 0xFF);
        return;
    }

    uint8_t a = this->m_accumulator;
    int borrow = 1 - this->m_carry;
    int low = (a & 0x0F) - (valueFromMemory & 0x0F) - borrow;
    if (low < 0)
        low = ((low - 0x06) & 0x0F) - 0x10;
    int result = (a & 0xF0) - (valueFromMemory & 0xF0) + low;
    if (result < 0)
        result -= 0x60;

    addBinary(valueFromMemory ^ 0xFF);   // flags
    this->m_accumulator = static_cast<uint8_t>(result);
}

void CPU_6502::logicalAnd(uint8_t valueFromMemory)
{
    this->m_accumulator &= valueFromMemory;
    setZeroNegative(this->m_accumulator);
}

void CPU_6502::logicalInclusiveOr(uint8_t& registerVal, uint8_t memoryVal)
{
    registerVal |= memoryVal;
    setZeroNegative(registerVal);
}

void CPU_6502::logicalExclusiveOr(uint8_t& registerVal, uint8_t memoryVal)
{
    registerVal ^= memoryVal;
    setZeroNegative(registerVal);
}

// ASL: bit 7 -> C, 0 -> bit 0
void CPU_6502::arithmeticShiftLeft(uint8_t& value)
{
    setCarry(value & 0x80);
    value <<= 1;
    setZeroNegative(value);
}

// LSR: bit 0 -> C, 0 -> bit 7 (so N is always cleared)
void CPU_6502::logicalShiftRight(uint8_t& value)
{
    setCarry(value & 0x01);
    value >>= 1;
    setZeroNegative(value);
}

// ROL: bit 7 -> C, old C -> bit 0
void CPU_6502::rotateLeft(uint8_t& value)
{
    uint8_t oldCarry = this->m_carry;
    setCarry(value & 0x80);
    value = (value << 1) | oldCarry;
    setZeroNegative(value);
}

// ROR: bit 0 -> C, old C -> bit 7
void CPU_6502::rotateRight(uint8_t& value)
{
    uint8_t oldCarry = this->m_carry;
    setCarry(value & 0x01);
    value = (value >> 1) | (oldCarry << 7);
    setZeroNegative(value);
}

// BIT: Z from A & M, V and N copied straight from bits 6 and 7 of M
void CPU_6502::bitTest(uint8_t memoryVal)
{
    setZero(this->m_accumulator & memoryVal);
    this->m_overflow = (memoryVal & 0x40) ? 1 : 0;
    this->m_negative = (memoryVal & 0x80) ? 1 : 0;
}

// CMP / CPX / CPY: flags from (register - memory), nothing stored
void CPU_6502::compare(uint8_t registerVal, uint8_t memoryVal)
{
    uint8_t result = registerVal - memoryVal;
    this->m_carry = (registerVal >= memoryVal) ? 1 : 0;
    setZeroNegative(result);
}

// LDA / LDX / LDY / TAX / TAY / TXA / TYA / TSX / PLA
void CPU_6502::loadRegister(uint8_t& reg, uint8_t value)
{
    reg = value;
    setZeroNegative(reg);
}

// JSR: PC already points past the operand. The 6502 pushes (return address - 1), i.e. the address of
// the JSR's last byte, high byte first. RTS adds the 1 back.
void CPU_6502::jumpToSubroutine(uint16_t targetAddress)
{
    uint16_t returnAddress = this->m_programCounter - 1;
    pushStack(returnAddress >> 8);
    pushStack(returnAddress & 0xFF);
    this->m_programCounter = targetAddress;
}

void CPU_6502::returnFromSubroutine()
{
    uint8_t pcl = pullStack();
    uint8_t pch = pullStack();
    this->m_programCounter = create16Bit(pcl, pch) + 1;
}

// RTI: pull status, then PC. Unlike RTS, no +1 (interrupts push the exact return address).
void CPU_6502::returnFromInterrupt()
{
    setStatus(pullStack());
    uint8_t pcl = pullStack();
    uint8_t pch = pullStack();
    this->m_programCounter = create16Bit(pcl, pch);
}

void CPU_6502::brkForceInterrupt()
{
    interrupt(0xFFFE, true);
}

// ARR ($6B): A = (A & imm) ROR 1, with its own flag rules (NMOS, as documented by VICE / "No More Secrets").
// Binary:  N/Z from the result, C = bit 6, V = bit 6 XOR bit 5.
// Decimal: N = old C, Z and V from the binary result, then each digit gets a BCD-style fix-up and
//          C is set if the high digit was fixed.
void CPU_6502::andRotateRight(uint8_t immediate)
{
    uint8_t andResult = this->m_accumulator & immediate;
    uint8_t result = (andResult >> 1) | (this->m_carry << 7);

    if (!(this->m_decimal && this->m_decimalModeEnabled))
    {
        setZeroNegative(result);
        this->m_carry = (result >> 6) & 1;
        this->m_overflow = ((result >> 6) ^ (result >> 5)) & 1;
        this->m_accumulator = result;
        return;
    }

    this->m_negative = this->m_carry;
    setZero(result);
    this->m_overflow = ((andResult ^ result) & 0x40) ? 1 : 0;
    if ((andResult & 0x0F) + (andResult & 0x01) > 0x05)
        result = (result & 0xF0) | ((result + 0x06) & 0x0F);
    if ((andResult & 0xF0) + (andResult & 0x10) > 0x50)
    {
        result = (result & 0x0F) | ((result + 0x60) & 0xF0);
        this->m_carry = 1;
    }
    else
    {
        this->m_carry = 0;
    }
    this->m_accumulator = result;
}

// SHA / SHX / SHY / TAS: store (value & (high byte of the BASE address + 1)). If the index crossed a
// page, the real chip also uses that same value as the high byte of the address it writes to.
void CPU_6502::storeAndHighBytePlusOne(uint16_t address, uint8_t index, uint8_t value, bool pageCrossed)
{
    uint16_t baseAddress = address - index;
    uint8_t result = value & static_cast<uint8_t>((baseAddress >> 8) + 1);
    if (pageCrossed)
        address = create16Bit(address & 0xFF, result);
    write(address, result);
}

// ---------------------------------------------------------------------------
// Debug helper: prints every opcode a pattern selects, so new strings can be checked.
// ---------------------------------------------------------------------------
void CPU_6502::dumpPattern(const char* pattern)
{
    for (int op = 0; op < 256; op++)
    {
        if (decodeBase64(pattern[op / 6]) & (1 << (op % 6)))
            std::printf("%02X ", op);
    }
    std::printf("\n");
}

// ---------------------------------------------------------------------------
// Fetch / decode / execute one instruction.
//
// Dispatch scheme: every t("...") string is 43 base64 characters. Character i covers opcodes
// 6i .. 6i+5, bit 0 being the lowest opcode. '=' is used as a readable 0 ('A' would also work).
//
// Order of the blocks matters:
//   1. address-mode blocks  -> tmpAddress / operand / pageCrossed  (PC moved past operands)
//   2. instruction blocks   -> do the work using operand / tmpAddress
//   3. cycle penalties      -> page-cross table (branch penalties are added in the relative block)
//
// All 256 opcodes are implemented: the 151 documented ones plus the NMOS undocumented ones
// (names as in the "NMOS 6510 Unintended Opcodes" document; nestest calls ISC "ISB").
// ---------------------------------------------------------------------------
int CPU_6502::executeInstruction()
{
    if (this->m_jammed)
    {
        this->m_totalCycles += 1;
        return 1;
    }

    uint8_t opcode = fetch8();

    // which base64 char holds this opcode's bit, and which bit inside that char
    uint8_t index = opcode / 6;
    uint8_t bitmask = 1 << (opcode % 6);

    // static_assert guarantees every pattern is exactly 43 chars (+ NUL), so a typo fails to compile
#define t(pattern) \
    static_assert(sizeof(pattern) == 44, "opcode pattern must be exactly 43 base64 characters"); \
    if (decodeBase64((pattern)[index]) & bitmask)

    uint16_t tmpAddress = 0;      // effective address of the operand (for memory modes)
    bool     pageCrossed = false;  // set by the indexed modes, used for the +1 cycle penalty
    bool     accumulatorMode = false;  // ASL/LSR/ROL/ROR A
    bool     delaysIrq = false;    // CLI / SEI / PLP: see m_irqUsesPreviousIFlag
    uint8_t  interruptDisableBefore = this->m_interruptDisable;
    int      cycles = s_baseCycles[opcode];

    // =====================================================================
    // 1. ADDRESS MODES
    // =====================================================================

    // IMMEDIATE - the operand byte itself is the value, so its address is simply PC
    //   documented: 09 29 49 69 A0 A2 A9 C0 C9 E0 E9
    //   undocumented: 0B 2B 4B 6B 8B AB CB EB, NOP #: 80 82 89 C2 E2
    t("=o====gC====K====o===UgC==QBK===Fo===UgC===")
    {
        tmpAddress = this->m_programCounter;
        this->m_programCounter++;
    }

    // ZERO PAGE - one byte operand, high byte of the address is $00
    //   undocumented: x7 column, NOP zp: 04 44 64
    t("wD====P====8====wD====P====8====wD====P====")
    {
        tmpAddress = fetch8();
    }

    // ZERO PAGE,X - wraps inside page zero, never a page-cross penalty
    //   undocumented: 17 37 57 77 D7 F7, NOP zp,X: 14 34 54 74 D4 F4
    t("===8====wD====P====8====w=====D====8====wD=")
    {
        tmpAddress = getZeroPageOffsetAddress(fetch8(), this->m_indexRegX);
    }

    // ZERO PAGE,Y - LDX ($B6), STX ($96), LAX ($B7), SAX ($97)
    t("=========================D====M============")
    {
        tmpAddress = getZeroPageOffsetAddress(fetch8(), this->m_indexRegY);
    }

    // ABSOLUTE - two byte operand, low byte first. Includes JSR ($20) and JMP abs ($4C).
    //   undocumented: xF column (except 9F BF), NOP abs: 0C
    t("==P==E=8====wD====O====8====wD====P====8===")
    {
        tmpAddress = fetch16();
    }

    // ABSOLUTE,X
    //   undocumented: 1F 3F 5F 7F DF FF, SHY 9C, NOP abs,X: 1C 3C 5C 7C DC FC
    t("====wD====P====8====wD====D====M====wD====P")
    {
        tmpAddress = getAbsoluteOffsetAddress(fetch16(), this->m_indexRegX, pageCrossed);
    }

    // ABSOLUTE,Y
    //   undocumented: 1B 3B 5B 7B DB FB, TAS 9B, LAS BB, SHX 9E, SHA 9F, LAX BF
    t("====K====o====gC====K====oM===gy====K====o=")
    {
        tmpAddress = getAbsoluteOffsetAddress(fetch16(), this->m_indexRegY, pageCrossed);
    }

    // INDIRECT - JMP ($6C) only. The JMP block below does the actual jump.
    t("==================B========================")
    {
        tmpAddress = getIndirectAddress(fetch16());
    }

    // (INDIRECT,X) - "indexed indirect", never a page-cross penalty
    //   undocumented: x3 column of the even rows (03 23 ... E3)
    t("K====o====gC====K====o====gC====K====o=====")
    {
        tmpAddress = getIndexedIndirectAddress(fetch8(), this->m_indexRegX);
    }

    // (INDIRECT),Y - "indirect indexed", page cross checked after adding Y
    //   undocumented: x3 column of the odd rows (13 33 ... F3)
    t("==gC====K====o====gC====K====o====gC====K==")
    {
        tmpAddress = getIndirectIndexedAddress(fetch8(), this->m_indexRegY, pageCrossed);
    }

    // ACCUMULATOR - ASL/LSR/ROL/ROR A. 'operand' below will alias the accumulator.
    t("=Q=====B====E====Q=========================")
    {
        accumulatorMode = true;
    }

    // RELATIVE - all 8 branches (BPL BMI BVC BVS BCC BCS BNE BEQ) are fully handled here.
    // Branch opcodes have the form xxy10000:
    //   xx = which flag: 00 = N, 01 = V, 10 = C, 11 = Z
    //   y  = the value that flag must have for the branch to be taken
    // Cycles: 2 base, +1 if taken, +1 more if the new PC is on a different page.
    t("==Q=====B====E====Q=====B====E====Q=====B==")
    {
        static const uint8_t flagShiftMap[4] = { 7, 6, 0, 1 };   // N, V, C, Z bit positions in the status byte
        uint8_t valueToMatch = (opcode >> 5) & 1;
        uint8_t flag = (getStatus() >> flagShiftMap[opcode >> 6]) & 1;
        int8_t  offset = static_cast<int8_t>(fetch8());

        if (flag == valueToMatch)
        {
            uint16_t target = static_cast<uint16_t>(this->m_programCounter + offset);
            cycles += 1;
            if (crossesPage(this->m_programCounter, target))
                cycles += 1;
            this->m_programCounter = target;
        }
    }

    // IMPLIED mode needs no block: those instructions touch registers/stack directly.
    // That includes the undocumented 1-byte NOPs 1A 3A 5A 7A DA FA.

    // The byte the instructions below work on. Memory is only read for instructions that really
    // read it (on the NES a stray read of e.g. $2002 or $2007 changes PPU state): every memory /
    // immediate mode opcode except the stores (STA STX STY SAX SHA SHX SHY TAS), JMP abs and JSR.
    // Undocumented NOPs with an operand do read it, like the real chip.
    // Read-modify-write instructions change this copy; the WRITE-BACK block stores it.
    uint8_t operand = 0;
    t("6rv+6rv+6rv+qrv+6ru+6XgC==w/6rv+/rv+6/v+6rP")
    {
        operand = read(tmpAddress);
    }
    if (accumulatorMode)
        operand = this->m_accumulator;
    const uint8_t originalOperand = operand;

    // =====================================================================
    // 2. INSTRUCTIONS
    // =====================================================================

    // ---- arithmetic / logic on the accumulator ----
    // ORA  01 05 09 0D 11 15 19 1D
    t("iIiIi======================================")
    {
        logicalInclusiveOr(this->m_accumulator, operand);
    }
    // AND  21 25 29 2D 31 35 39 3D
    t("=====IiIiIC================================")
    {
        logicalAnd(operand);
    }
    // EOR  41 45 49 4D 51 55 59 5D
    t("==========gIiIiI===========================")
    {
        logicalExclusiveOr(this->m_accumulator, operand);
    }
    // ADC  61 65 69 6D 71 75 79 7D
    t("================iIiIi======================")
    {
        addWithCarry(operand);
    }
    // SBC  E1 E5 E9 ED F1 F5 F9 FD, and the undocumented duplicate EB
    t("=====================================IiKiIC")
    {
        subtractWithCarry(operand);
    }
    // CMP  C1 C5 C9 CD D1 D5 D9 DD
    t("================================iIiIi======")
    {
        compare(this->m_accumulator, operand);
    }
    // CPX  E0 E4 EC
    t("=====================================EBE===")
    {
        compare(this->m_indexRegX, operand);
    }
    // CPY  C0 C4 CC
    t("================================R=B========")
    {
        compare(this->m_indexRegY, operand);
    }
    // BIT  24 2C
    t("======BE===================================")
    {
        bitTest(operand);
    }

    // ---- loads / stores ----
    // LDA  A1 A5 A9 AD B1 B5 B9 BD
    t("==========================gIiIiI===========")
    {
        loadRegister(this->m_accumulator, operand);
    }
    // LDX  A2 A6 AE B6 BE
    t("===========================R=BEQ===========")
    {
        loadRegister(this->m_indexRegX, operand);
    }
    // LDY  A0 A4 AC B4 BC
    t("==========================QEQ=BE===========")
    {
        loadRegister(this->m_indexRegY, operand);
    }
    // STA  81 85 8D 91 95 99 9D
    t("=====================ICIiIC================")
    {
        write(tmpAddress, this->m_accumulator);
    }
    // STX  86 8E 96
    t("======================EQ=B=================")
    {
        write(tmpAddress, this->m_indexRegX);
    }
    // STY  84 8C 94
    t("======================BEQ==================")
    {
        write(tmpAddress, this->m_indexRegY);
    }

    // ---- read-modify-write (memory or accumulator via 'operand') ----
    // ASL  06 0A 0E 16 1E
    t("=REQ=B=====================================")
    {
        arithmeticShiftLeft(operand);
    }
    // LSR  46 4A 4E 56 5E
    t("===========QEBEQ===========================")
    {
        logicalShiftRight(operand);
    }
    // ROL  26 2A 2E 36 3E
    t("======ER=BE================================")
    {
        rotateLeft(operand);
    }
    // ROR  66 6A 6E 76 7E
    t("=================REQ=B=====================")
    {
        rotateRight(operand);
    }
    // INC  E6 EE F6 FE
    t("======================================EQ=BE")
    {
        operand++;
        setZeroNegative(operand);
    }
    // DEC  C6 CE D6 DE
    t("=================================BEQ=B=====")
    {
        operand--;
        setZeroNegative(operand);
    }

    // ---- register increments / decrements / transfers (implied) ----
    // INX  E8
    t("======================================Q====")
    {
        loadRegister(this->m_indexRegX, this->m_indexRegX + 1);
    }
    // INY  C8
    t("=================================E=========")
    {
        loadRegister(this->m_indexRegY, this->m_indexRegY + 1);
    }
    // DEX  CA
    t("=================================Q=========")
    {
        loadRegister(this->m_indexRegX, this->m_indexRegX - 1);
    }
    // DEY  88
    t("======================Q====================")
    {
        loadRegister(this->m_indexRegY, this->m_indexRegY - 1);
    }
    // TAX  AA
    t("============================E==============")
    {
        loadRegister(this->m_indexRegX, this->m_accumulator);
    }
    // TAY  A8
    t("============================B==============")
    {
        loadRegister(this->m_indexRegY, this->m_accumulator);
    }
    // TXA  8A
    t("=======================B===================")
    {
        loadRegister(this->m_accumulator, this->m_indexRegX);
    }
    // TYA  98
    t("=========================E=================")
    {
        loadRegister(this->m_accumulator, this->m_indexRegY);
    }
    // TSX  BA
    t("===============================B===========")
    {
        loadRegister(this->m_indexRegX, this->m_stackPtr);
    }
    // TXS  9A - the only transfer that does NOT touch flags
    t("=========================Q=================")
    {
        this->m_stackPtr = this->m_indexRegX;
    }

    // ---- stack ----
    // PHA  48
    t("============B==============================")
    {
        pushStack(this->m_accumulator);
    }
    // PHP  08 - pushed copy always has B and bit 5 set
    t("=E=========================================")
    {
        pushStack(getStatus() | 0x30);
    }
    // PLA  68
    t("=================E=========================")
    {
        loadRegister(this->m_accumulator, pullStack());
    }
    // PLP  28 - B bit in the pulled byte is ignored. The new I only applies to IRQs one instruction later.
    t("======Q====================================")
    {
        setStatus(pullStack());
        delaysIrq = true;
    }

    // ---- jumps / subroutines / interrupts ----
    // JMP  4C 6C - tmpAddress already holds the (possibly indirect) target
    t("============Q=====B========================")
    {
        this->m_programCounter = tmpAddress;
    }
    // JSR  20
    t("=====E=====================================")
    {
        jumpToSubroutine(tmpAddress);
    }
    // RTS  60
    t("================B==========================")
    {
        returnFromSubroutine();
    }
    // RTI  40 - unlike PLP, the restored I takes effect immediately
    t("==========Q================================")
    {
        returnFromInterrupt();
    }
    // BRK  00
    t("B==========================================")
    {
        brkForceInterrupt();
    }

    // ---- flag set / clear ----
    // CLC  18
    t("====B======================================")
    {
        this->m_carry = 0;
    }
    // SEC  38
    t("=========E=================================")
    {
        this->m_carry = 1;
    }
    // CLI  58 - the new I only applies to IRQs one instruction later
    t("==============Q============================")
    {
        this->m_interruptDisable = 0;
        delaysIrq = true;
    }
    // SEI  78 - the new I only applies to IRQs one instruction later
    t("====================B======================")
    {
        this->m_interruptDisable = 1;
        delaysIrq = true;
    }
    // CLV  B8
    t("==============================Q============")
    {
        this->m_overflow = 0;
    }
    // CLD  D8
    t("====================================B======")
    {
        this->m_decimal = 0;
    }
    // SED  F8
    t("=========================================E=")
    {
        this->m_decimal = 1;
    }

    // NOP (EA) and all undocumented NOPs: nothing to do. Their operands were already skipped by the
    // address-mode blocks, and their cycles (incl. the abs,X page-cross penalty) come from the tables.

    // =====================================================================
    // UNDOCUMENTED INSTRUCTIONS (NMOS 6502)
    // =====================================================================

    // ---- stable read-modify-write combos: do the RMW on memory, then the ALU op with the new value ----
    // SLO  03 07 0F 13 17 1B 1F  = ASL mem, then ORA
    t("ICIiIC=====================================")
    {
        arithmeticShiftLeft(operand);
        logicalInclusiveOr(this->m_accumulator, operand);
    }
    // RLA  23 27 2F 33 37 3B 3F  = ROL mem, then AND
    t("=====gIgIiI================================")
    {
        rotateLeft(operand);
        logicalAnd(operand);
    }
    // SRE  43 47 4F 53 57 5B 5F  = LSR mem, then EOR
    t("===========i=iIi===========================")
    {
        logicalShiftRight(operand);
        logicalExclusiveOr(this->m_accumulator, operand);
    }
    // RRA  63 67 6F 73 77 7B 7F  = ROR mem, then ADC (using the carry the ROR produced)
    t("================ICIiIC=====================")
    {
        rotateRight(operand);
        addWithCarry(operand);
    }
    // DCP  C3 C7 CF D3 D7 DB DF  = DEC mem, then CMP
    t("================================ICIiIC=====")
    {
        operand--;
        compare(this->m_accumulator, operand);
    }
    // ISC  E3 E7 EF F3 F7 FB FF  = INC mem, then SBC
    t("=====================================gIgIiI")
    {
        operand++;
        subtractWithCarry(operand);
    }

    // ---- stable loads / stores ----
    // LAX  A3 A7 AF B3 B7 BF  = LDA + LDX with the same value
    t("===========================i=iIg===========")
    {
        loadRegister(this->m_accumulator, operand);
        this->m_indexRegX = this->m_accumulator;
    }
    // SAX  83 87 8F 97  = store A & X, no flags
    t("=====================gIg=C=================")
    {
        write(tmpAddress, this->m_accumulator & this->m_indexRegX);
    }
    // LAS  BB  = A, X and SP all become (mem & SP)
    t("===============================C===========")
    {
        uint8_t value = operand & this->m_stackPtr;
        this->m_stackPtr = value;
        this->m_indexRegX = value;
        loadRegister(this->m_accumulator, value);
    }

    // ---- immediate-only combos ----
    // ANC  0B 2B  = AND #imm, then C = N (bit 7 of the result)
    t("=g=====C===================================")
    {
        logicalAnd(operand);
        this->m_carry = this->m_negative;
    }
    // ALR  4B  = AND #imm, then LSR A
    t("============I==============================")
    {
        logicalAnd(operand);
        logicalShiftRight(this->m_accumulator);
    }
    // ARR  6B  = AND #imm, then ROR A, with its own C/V rules
    t("=================g=========================")
    {
        andRotateRight(operand);
    }
    // SBX  CB  = X = (A & X) - imm, C/Z/N like CMP. No borrow in, never decimal.
    t("=================================g=========")
    {
        uint8_t aAndX = this->m_accumulator & this->m_indexRegX;
        compare(aAndX, operand);
        this->m_indexRegX = aAndX - operand;
    }
    // ANE / XAA  8B  = A = (A | magic) & X & imm. Unstable on real chips: "magic" varies with chip and
    // temperature. $EE is the common value used by VICE and most test suites.
    t("=======================C===================")
    {
        loadRegister(this->m_accumulator, (this->m_accumulator | 0xEE) & this->m_indexRegX & operand);
    }
    // LXA  AB  = A = X = (A | magic) & imm. Unstable like ANE, same magic constant.
    t("============================I==============")
    {
        loadRegister(this->m_accumulator, (this->m_accumulator | 0xEE) & operand);
        this->m_indexRegX = this->m_accumulator;
    }

    // ---- unstable "& (high byte + 1)" stores ----
    // SHA / AHX  93 9F  = store A & X & (H+1)
    t("========================I=I================")
    {
        storeAndHighBytePlusOne(tmpAddress, this->m_indexRegY,
            this->m_accumulator & this->m_indexRegX, pageCrossed);
    }
    // TAS / SHS  9B  = SP = A & X, then store SP & (H+1)
    t("=========================g=================")
    {
        this->m_stackPtr = this->m_accumulator & this->m_indexRegX;
        storeAndHighBytePlusOne(tmpAddress, this->m_indexRegY, this->m_stackPtr, pageCrossed);
    }
    // SHY  9C  = store Y & (H+1)   (abs,X)
    t("==========================B================")
    {
        storeAndHighBytePlusOne(tmpAddress, this->m_indexRegX, this->m_indexRegY, pageCrossed);
    }
    // SHX  9E  = store X & (H+1)   (abs,Y)
    t("==========================E================")
    {
        storeAndHighBytePlusOne(tmpAddress, this->m_indexRegY, this->m_indexRegX, pageCrossed);
    }

    // ---- JAM / KIL ----
    // 02 12 22 32 42 52 62 72 92 B2 D2 F2: the CPU locks up. PC stays on the JAM opcode, interrupts are
    // ignored, and only reset() gets it running again.
    t("E==B=Q==E==B=Q==E==B====E====Q=====B====E==")
    {
        this->m_jammed = true;
        this->m_programCounter--;
    }

    // =====================================================================
    // WRITE-BACK for read-modify-write instructions
    // =====================================================================
    // ASL LSR ROL ROR INC DEC and SLO RLA SRE RRA DCP ISC. The real chip writes the unmodified value
    // back first and then the new one (mappers such as MMC1 react to that double write).
    // Accumulator mode (0A 2A 4A 6A) just puts the result in A.
    t("ITMyIjMxIjMyEjMyITMyID==========IDMyIjMwIjM")
    {
        if (accumulatorMode)
        {
            this->m_accumulator = operand;
        }
        else
        {
            write(tmpAddress, originalOperand);
            write(tmpAddress, operand);
        }
    }

    // =====================================================================
    // 3. CYCLE PENALTIES
    // =====================================================================
    // Read instructions in Absolute,X / Absolute,Y / (Indirect),Y take one extra cycle when the index
    // crosses a page: 11 19 1D 31 39 3D 51 59 5D 71 79 7D B1 B9 BC BD BE D1 D9 DD F1 F9 FD,
    // plus the undocumented reads LAX B3 BF, LAS BB and NOP abs,X 1C 3C 5C 7C DC FC.
    // Stores and read-modify-write instructions always pay the extra cycle, which is already baked
    // into s_baseCycles, so they are NOT in this string.
    t("==g=y===CID==IgM==g=y========og+==g=y===CID")
    {
        if (pageCrossed)
            cycles += 1;
    }

#undef t

    // DMA started by a write in this instruction (NES OAM DMA) holds the CPU for a while
    cycles += m_bus.takeStallCycles(this->m_totalCycles + cycles);

    this->m_irqUsesPreviousIFlag = delaysIrq;
    this->m_previousIFlag = interruptDisableBefore;

    this->m_totalCycles += cycles;
    return cycles;
}
