#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>

#include "Bus.h"
#include "State.h"

class CPU_6502
{
public:
    // The CPU does every memory access through `bus`, which must outlive the CPU.
    explicit CPU_6502(Bus& bus);

    // reset() / nmi() / irq() return the cycles they took (0 if the interrupt was not taken) and also
    // add them to m_totalCycles, the same as executeInstruction().
    int  reset();
    int  nmi();
    int  irq();
    // executes one instruction and returns the number of cycles it took
    int  executeInstruction();

    // true after a JAM/KIL opcode ($02, $12, ...): the CPU is frozen until reset().
    bool isJammed() const { return m_jammed; }

    void serialize(StateStream& state)
    {
        state(m_programCounter, m_stackPtr, m_accumulator, m_indexRegX, m_indexRegY);
        state(m_carry, m_zero, m_interruptDisable, m_decimal, m_overflow, m_negative);
        state(m_decimalModeEnabled, m_totalCycles, m_jammed, m_irqUsesPreviousIFlag, m_previousIFlag);
    }

    // prints the opcodes a base64 pattern selects (debug helper for building new strings)
    static void dumpPattern(const char* pattern);

    // Registers (public so a debugger / disassembler can poke at them)
    uint16_t m_programCounter = 0;
    uint8_t  m_stackPtr = 0xFD;
    uint8_t  m_accumulator = 0;
    uint8_t  m_indexRegX = 0;
    uint8_t  m_indexRegY = 0;

    // Flags are kept as separate 0/1 bytes and packed on demand (getStatus/setStatus)
    uint8_t m_carry = 0;
    uint8_t m_zero = 0;
    uint8_t m_interruptDisable = 1;
    uint8_t m_decimal = 0;
    uint8_t m_overflow = 0;
    uint8_t m_negative = 0;

    // true  = NMOS 6502: ADC/SBC (and RRA/ISC/ARR) do BCD arithmetic when the D flag is set.
    // false = NES 2A03: the D flag still exists (SED/CLD/PHP/PLP work) but arithmetic stays binary.
    bool m_decimalModeEnabled = true;

    uint64_t m_totalCycles = 0;

private:
    Bus& m_bus;
    bool m_jammed = false;

    // CLI, SEI and PLP change I one instruction "late" as far as IRQs are concerned: the IRQ line is
    // polled before the flag changes. When the last instruction was one of those, irq() checks the
    // value I had before it instead of the current one.
    bool    m_irqUsesPreviousIFlag = false;
    uint8_t m_previousIFlag = 1;

    // general helpers
    static uint16_t create16Bit(uint8_t lowByte, uint8_t highByte);
    static bool     crossesPage(uint16_t a, uint16_t b);
    static uint8_t  decodeBase64(char charB64);
    uint8_t  read(uint16_t address) { return m_bus.read(address); }
    void     write(uint16_t address, uint8_t value) { m_bus.write(address, value); }
    uint8_t  fetch8();
    uint16_t fetch16();
    uint8_t  getStatus() const;
    void     setStatus(uint8_t status);
    void     pushStack(uint8_t value);
    uint8_t  pullStack();
    void     interrupt(uint16_t vectorAddress, bool fromBrk);

    // flag helpers
    void setCarry(bool value);
    void setOverflow(uint8_t a, uint8_t b, uint8_t result);
    void setZero(uint8_t value);
    void setNegative(uint8_t value);
    void setZeroNegative(uint8_t value);

    // address mode helpers
    uint16_t getZeroPageOffsetAddress(uint8_t address, uint8_t offset);
    uint16_t getAbsoluteOffsetAddress(uint16_t absoluteAddress, uint8_t offset, bool& pageCrossed);
    uint16_t getIndirectAddress(uint16_t addressOfLowByte);
    uint16_t getIndexedIndirectAddress(uint8_t tableAddress, uint8_t offset);
    uint16_t getIndirectIndexedAddress(uint8_t zeroPageLowByte, uint8_t offset, bool& pageCrossed);

    // instructions
    void addBinary(uint8_t valueFromMemory);
    void addWithCarry(uint8_t valueFromMemory);
    void subtractWithCarry(uint8_t valueFromMemory);
    void logicalAnd(uint8_t valueFromMemory);
    void logicalInclusiveOr(uint8_t& registerVal, uint8_t memoryVal);
    void logicalExclusiveOr(uint8_t& registerVal, uint8_t memoryVal);
    void arithmeticShiftLeft(uint8_t& value);
    void logicalShiftRight(uint8_t& value);
    void rotateLeft(uint8_t& value);
    void rotateRight(uint8_t& value);
    void bitTest(uint8_t memoryVal);
    void compare(uint8_t registerVal, uint8_t memoryVal);
    void loadRegister(uint8_t& reg, uint8_t value);
    void jumpToSubroutine(uint16_t targetAddress);
    void returnFromSubroutine();
    void returnFromInterrupt();
    void brkForceInterrupt();

    // undocumented instructions that need more than a couple of lines
    void andRotateRight(uint8_t immediate);
    void storeAndHighBytePlusOne(uint16_t address, uint8_t index, uint8_t value, bool pageCrossed);
};
