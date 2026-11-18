#include <iostream>
#include <cstring>
#include "CPU_6502.h"

// pc by value so the disassembler never touches the real CPU state
int disassemble6502(unsigned char* codeBuffer, int pc);

// ---------------------------------------------------------------------------
// Base cycle count per opcode (before page-cross / branch-taken penalties).
// 0 = undocumented opcode (currently treated as a 1-byte NOP that costs nothing).
// ---------------------------------------------------------------------------
static const uint8_t s_baseCycles[256] = {
    //  0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F
        7, 6, 0, 0, 0, 3, 5, 0, 3, 2, 2, 0, 0, 4, 6, 0, // 0x
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // 1x
        6, 6, 0, 0, 3, 3, 5, 0, 4, 2, 2, 0, 4, 4, 6, 0, // 2x
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // 3x
        6, 6, 0, 0, 0, 3, 5, 0, 3, 2, 2, 0, 3, 4, 6, 0, // 4x
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // 5x
        6, 6, 0, 0, 0, 3, 5, 0, 4, 2, 2, 0, 5, 4, 6, 0, // 6x
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // 7x
        0, 6, 0, 0, 3, 3, 3, 0, 2, 0, 2, 0, 4, 4, 4, 0, // 8x
        2, 6, 0, 0, 4, 4, 4, 0, 2, 5, 2, 0, 0, 5, 0, 0, // 9x
        2, 6, 2, 0, 3, 3, 3, 0, 2, 2, 2, 0, 4, 4, 4, 0, // Ax
        2, 5, 0, 0, 4, 4, 4, 0, 2, 4, 2, 0, 4, 4, 4, 0, // Bx
        2, 6, 0, 0, 3, 3, 5, 0, 2, 2, 2, 0, 4, 4, 6, 0, // Cx
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // Dx
        2, 6, 0, 0, 3, 3, 5, 0, 2, 2, 2, 0, 4, 4, 6, 0, // Ex
        2, 5, 0, 0, 0, 4, 6, 0, 2, 4, 0, 0, 0, 4, 7, 0, // Fx
};

CPU_6502::CPU_6502()
{
    this->m_memoryMap = std::make_unique<uint8_t[]>(0x10000);
}

// copy memory from file or array to set memoryMap data
void CPU_6502::assignMemory(uint8_t* rom, size_t size)
{
    memcpy(this->m_memoryMap.get(), rom, size);
}

// Power-on / RESET: registers cleared, I set, SP = $FD, PC loaded from the reset vector ($FFFC/$FFFD)
void CPU_6502::reset()
{
    m_accumulator = m_indexRegX = m_indexRegY = 0;
    m_stackPtr = 0xFD;
    m_carry = m_zero = m_decimal = m_overflow = m_negative = 0;
    m_interruptDisable = 1;
    m_programCounter = create16Bit(m_memoryMap[0xFFFC], m_memoryMap[0xFFFD]);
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
    this->m_memoryMap[0x0100 | this->m_stackPtr] = value;
    this->m_stackPtr--;
}

uint8_t CPU_6502::pullStack()
{
    this->m_stackPtr++;
    return this->m_memoryMap[0x0100 | this->m_stackPtr];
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
    m_programCounter = create16Bit(m_memoryMap[vectorAddress], m_memoryMap[vectorAddress + 1]);
}

void CPU_6502::nmi()
{
    interrupt(0xFFFA, false);
    m_totalCycles += 7;
}

void CPU_6502::irq()
{
    if (!m_interruptDisable)
    {
        interrupt(0xFFFE, false);
        m_totalCycles += 7;
    }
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
    return create16Bit(this->m_memoryMap[addressOfLowByte], this->m_memoryMap[addressOfHighByte]);
}

// (Indirect,X): pointer table on zero page, index X added with zero page wrap-around. Always 6 cycles.
uint16_t CPU_6502::getIndexedIndirectAddress(uint8_t tableAddress, uint8_t offset)
{
    uint8_t addressAfterOffset = tableAddress + offset;
    return create16Bit(this->m_memoryMap[addressAfterOffset],
        this->m_memoryMap[static_cast<uint8_t>(addressAfterOffset + 1)]);
}

// (Indirect),Y: 16-bit pointer read from zero page (wrapping), then Y added. Page cross checked after adding Y.
uint16_t CPU_6502::getIndirectIndexedAddress(uint8_t zeroPageLowByte, uint8_t offset, bool& pageCrossed)
{
    uint16_t baseAddress = create16Bit(this->m_memoryMap[zeroPageLowByte],
        this->m_memoryMap[static_cast<uint8_t>(zeroPageLowByte + 1)]);
    uint16_t addressAfterOffset = baseAddress + offset;
    pageCrossed = crossesPage(baseAddress, addressAfterOffset);
    return addressAfterOffset;
}

// ---------------------------------------------------------------------------
// Instruction functions
// ---------------------------------------------------------------------------
void CPU_6502::addWithCarry(uint8_t valueFromMemory)
{
    uint16_t sum = static_cast<uint16_t>(this->m_accumulator) + valueFromMemory + this->m_carry;
    uint8_t result = sum & 0xFF;
    setCarry(sum > 0xFF);
    setOverflow(this->m_accumulator, valueFromMemory, result);   // must run before A is overwritten
    this->m_accumulator = result;
    setZeroNegative(this->m_accumulator);
}

// A - M - (1-C)  ==  A + ~M + C, so SBC is just ADC with the operand inverted (flags come out right too)
void CPU_6502::subtractWithCarry(uint8_t valueFromMemory)
{
    addWithCarry(valueFromMemory ^ 0xFF);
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
// ---------------------------------------------------------------------------
int CPU_6502::executeInstruction()
{
    uint8_t opcode = this->m_memoryMap[this->m_programCounter];
    this->m_programCounter++;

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
    int      cycles = s_baseCycles[opcode];

    // =====================================================================
    // 1. ADDRESS MODES
    // =====================================================================

    // IMMEDIATE - the operand byte itself is the value, so its address is simply PC
    t("=I====g=====C====I========QBC===BI===Eg====")
    {
        tmpAddress = this->m_programCounter;
        this->m_programCounter++;
    }

    // ZERO PAGE - one byte operand, high byte of the address is $00
    t("gB====H====Y====gB====H====c====wB====H====")
    {
        tmpAddress = static_cast<uint16_t>(this->m_memoryMap[this->m_programCounter]);
        this->m_programCounter++;
    }

    // ZERO PAGE,X - wraps inside page zero, never a page-cross penalty
    t("===Y====gB====G====Y====w=====D====Y====gB=")
    {
        tmpAddress = getZeroPageOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegX);
        this->m_programCounter++;
    }

    // ZERO PAGE,Y - only LDX ($B6) and STX ($96)
    t("=========================B====E============")
    {
        tmpAddress = getZeroPageOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegY);
        this->m_programCounter++;
    }

    // ABSOLUTE - two byte operand, low byte first. Includes JSR ($20) and JMP abs ($4C).
    t("==G==E=c====wB====G====c====wB====H====c===")
    {
        tmpAddress = create16Bit(this->m_memoryMap[this->m_programCounter],
            this->m_memoryMap[this->m_programCounter + 1]);
        this->m_programCounter += 2;
    }

    // ABSOLUTE,X
    t("====gB====G====Y====gB====C====M====gB====G")
    {
        uint16_t baseAddress = create16Bit(this->m_memoryMap[this->m_programCounter],
            this->m_memoryMap[this->m_programCounter + 1]);
        tmpAddress = getAbsoluteOffsetAddress(baseAddress, this->m_indexRegX, pageCrossed);
        this->m_programCounter += 2;
    }

    // ABSOLUTE,Y
    t("====C====I====g=====C====I====gQ====C====I=")
    {
        uint16_t baseAddress = create16Bit(this->m_memoryMap[this->m_programCounter],
            this->m_memoryMap[this->m_programCounter + 1]);
        tmpAddress = getAbsoluteOffsetAddress(baseAddress, this->m_indexRegY, pageCrossed);
        this->m_programCounter += 2;
    }

    // INDIRECT - JMP ($6C) only. The JMP block below does the actual jump.
    t("==================B========================")
    {
        uint16_t addressOfIndirectLowByte = create16Bit(this->m_memoryMap[this->m_programCounter],
            this->m_memoryMap[this->m_programCounter + 1]);
        tmpAddress = getIndirectAddress(addressOfIndirectLowByte);
        this->m_programCounter += 2;
    }

    // (INDIRECT,X) - "indexed indirect", always 6 cycles
    t("C====I====g=====C====I====g=====C====I=====")
    {
        tmpAddress = getIndexedIndirectAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegX);
        this->m_programCounter++;
    }

    // (INDIRECT),Y - "indirect indexed", page cross checked after adding Y
    t("==g=====C====I====g=====C====I====g=====C==")
    {
        tmpAddress = getIndirectIndexedAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegY, pageCrossed);
        this->m_programCounter++;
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
        int8_t  offset = static_cast<int8_t>(this->m_memoryMap[this->m_programCounter]);
        this->m_programCounter++;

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

    // The byte every instruction below reads/modifies. For immediate mode tmpAddress == address of the
    // literal, so this works for it too. For implied instructions it is simply unused.
    uint8_t& operand = accumulatorMode ? this->m_accumulator : this->m_memoryMap[tmpAddress];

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
    // SBC  E1 E5 E9 ED F1 F5 F9 FD
    t("=====================================IiIiIC")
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
        this->m_memoryMap[tmpAddress] = this->m_accumulator;
    }
    // STX  86 8E 96
    t("======================EQ=B=================")
    {
        this->m_memoryMap[tmpAddress] = this->m_indexRegX;
    }
    // STY  84 8C 94
    t("======================BEQ==================")
    {
        this->m_memoryMap[tmpAddress] = this->m_indexRegY;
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
    // PLP  28 - B bit in the pulled byte is ignored
    t("======Q====================================")
    {
        setStatus(pullStack());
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
    // RTI  40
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
    // CLI  58
    t("==============Q============================")
    {
        this->m_interruptDisable = 0;
    }
    // SEI  78
    t("====================B======================")
    {
        this->m_interruptDisable = 1;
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
    // SED  F8 (NES ignores decimal mode, but the flag itself still exists)
    t("=========================================E=")
    {
        this->m_decimal = 1;
    }

    // NOP (EA): nothing to do, its 2 cycles come from the table.

    // =====================================================================
    // 3. CYCLE PENALTIES
    // =====================================================================
    // Read instructions in Absolute,X / Absolute,Y / (Indirect),Y take one extra cycle when the index
    // crosses a page: 11 19 1D 31 39 3D 51 59 5D 71 79 7D B1 B9 BC BD BE D1 D9 DD F1 F9 FD.
    // Stores (91 99 9D) and read-modify-write instructions (1E 3E 5E 7E DE FE) always pay the
    // extra cycle, which is already baked into s_baseCycles, so they are NOT in this string.
    t("==g=i===CIC==IgI==g=i========Igc==g=i===CIC")
    {
        if (pageCrossed)
            cycles += 1;
    }

#undef t

    this->m_totalCycles += cycles;
    return cycles;
}