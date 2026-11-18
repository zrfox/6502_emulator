#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>

class CPU_6502
{
public:
    CPU_6502();

    void assignMemory(uint8_t* rom, size_t size);
    void reset();
    void nmi();
    void irq();
    // executes one instruction and returns the number of cycles it took
    int  executeInstruction();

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

    uint64_t m_totalCycles = 0;
    std::unique_ptr<uint8_t[]> m_memoryMap;

private:
    // general helpers
    static uint16_t create16Bit(uint8_t lowByte, uint8_t highByte);
    static bool     crossesPage(uint16_t a, uint16_t b);
    static uint8_t  decodeBase64(char charB64);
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
};