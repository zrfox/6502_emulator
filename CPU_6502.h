#ifndef CPU_6502_H
#define CPU_6502_H

#include <cstdint>   // uint8_t, uint16_t, size_t
#include <memory>    // std::unique_ptr

class CPU_6502
{
private:
    // Likely best to keep these private, but may need to consider them as public for interacting with rest of code? Idk yet. 
    uint8_t m_accumulator = 0;
    uint8_t m_indexRegX = 0;
    uint8_t m_indexRegY = 0;
    // programCounter holds the address of the current instruction. 
    uint16_t m_programCounter = 0;
    uint16_t m_stackPtr = 0;

    // flags
    uint8_t m_flagRegister = 0;

    uint8_t m_carry = 0;
    uint8_t m_zero = 0;
    uint8_t m_interruptDisable = 0;
    uint8_t m_decimalMode = 0;
    uint8_t m_breakCommand = 0;
    uint8_t m_overflow = 0;
    uint8_t m_negative = 0;

    // memory map.
    std::unique_ptr<uint8_t[]> m_memoryMap;

    // instructions
    void addWithCarry(uint8_t valueFromMemory);
    void logicalAnd(uint8_t valueFromMemory);
    void arithmeticShiftLeft(uint8_t &valueToShift);
    void branchIfCarryClear(uint16_t& pc, uint8_t offset);
    void branchIfCarrySet(uint16_t& pc, uint8_t offset);
    void branchIfEqual(uint16_t& pc, uint8_t offset);
    void branchIfMinus(uint16_t& pc, uint8_t offset);
    void branchIfNotEqual(uint16_t& pc, uint8_t offset);
    void branchIfPositive(uint16_t& pc, uint8_t offset);
    void branchIfOverflowClear(uint16_t& pc, uint8_t offset);
    void branchIfOverflowSet(uint16_t& pc, uint8_t offset);
    void brkForceInterrupt();



    void loadAccumulator(uint8_t byte);

    // address modes
    uint8_t getAddressValue(uint16_t address);
    uint8_t getZeroPageValue(uint8_t zeroPageLowByte);
    uint8_t getZeroPageOffsetValue(uint8_t address, uint8_t offset);
    uint8_t getAbsoluteOffsetValue(uint16_t absoluteAddress, uint8_t offset);
    uint16_t getIndirectValue(uint16_t addressOfLowByte);
    uint8_t getIndexedIndirectValue(uint8_t tableAddress, uint8_t offset);
    uint8_t getIndirectIndexedValue(uint8_t zeroPageLowByte, uint8_t offset);


    // flag functions
    
    // overloaded setCarry functions for when setting by single bit or checking arithmetic sum over 0xFF, respectively
    void setCarry(bool value);
    void setCarry(uint16_t sum);
    void setZero(uint8_t sum);
    void setOverflow(uint8_t val1, uint8_t val2, uint8_t sum);
    void setNegative(uint8_t sum);
    //void setDecimalMode(); <- Decimal mode is disabled for the NES. Might implement later for completeness. 





    // utilities
    uint16_t create16Bit(uint8_t lowByte, uint8_t highByte);
    uint16_t add8To16Bit(uint8_t eightBit, uint16_t sixteenBit);
    void assignMemory(uint8_t* rom, size_t size);

    // Functions made on 9-14-26. Need to double-check
    void bitTest(uint8_t memory);

    // 9-15
    void compare(uint8_t registerVal, uint8_t memoryVal);
    //9-16
    void jumpToSubroutine();
    // 9-17
    void returnToSubroutine();
    // 9-18
    void logicalShiftRight(uint8_t byte);
    void logicalInclusiveOr(uint8_t& registerVal, uint8_t memoryVal);
    void pushAccumulator();



public:
    void executeInstruction();
    uint8_t decodeBase64(const uint8_t charB64);    

    CPU_6502();

    friend int main();

};

#endif