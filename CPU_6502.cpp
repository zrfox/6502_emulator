#include <iostream>

#include "CPU_6502.h"

// pc arg by value for disassembler? Maybe, we don't necessarily want it to affect the actual CPU? Could we run both CPU and disassembler at the same time for debugging? 
int disassemble6502(unsigned char* codeBuffer, int pc);

CPU_6502::CPU_6502() {
    this->m_memoryMap = std::make_unique<uint8_t[]>(0x10000);
}

// Flag Functions

// not going to implement this at this point
// forget what it's required for, not sure NES needs it.
/*
void CPU_6502::setDecimalMode( )
{
}
*/

// this function is probably way too much overhead for a flag assignment
void CPU_6502::setCarry(bool value)
{
    this->m_carry = value;
}


// setCarry takes uint16 because it does num > 0xFF to check for carry. 
void CPU_6502::setCarry(uint16_t sum)
{
    this->m_carry = (sum > 0xFF) ? 1 : 0;
}

void CPU_6502::setOverflow(uint8_t valForBothXOR, uint8_t val2, uint8_t result)
{
    // overflow can only occur between two bytes if the operands are the same sign and the result is the opposite sign
    // & 0x80 makes sure we are only checking the 7th bit (the sign bit)
    // the first ^ will set or keep the 7th bit zero if both 7th bits are the same. The NOT ~ will inverse the byte that results so the 7th bit WILL be set if signs are the same.
    // the second ^ checks if valForBothXOR has a different sign than result. Truthy if different signs, falsy if same signs. If falsy, there was no overflow since the result shares a sign with one of the operands, which means both operands were not the same sign (which, as stated before, is required for overflow to occur.)
    this->m_overflow = (~(valForBothXOR ^ val2) & (valForBothXOR ^ result)) & 0x80 ? 1 : 0;
}

// for adc, set if accumulator is zero at the end (we only care if 8 bits of accumulator = 0. We don't care if the carry is set and the full value when considering accumulator and carry is really above 0xFF. We are checking if accumulator is zero, even in cases of 8bit wrap around.)
void CPU_6502::setZero(uint8_t sum)
{
    this->m_zero = (sum == 0) ? 1 : 0;
}

void CPU_6502::setNegative(uint8_t sum)
{
    this->m_negative = (sum & 0x80) ? 1 : 0;
}


// copy memory from file or array to set memoryMap data
void CPU_6502::assignMemory(uint8_t* rom, size_t size) 
{
    memcpy(this->m_memoryMap.get(), rom, size);
}

// ADDRESS MODE FUNCTIONS. !!! NEEDS HANDLING FOR CROSSING PAGES ON SOME OF THESE!

// IMPLICIT and ACCUMULATOR address modes will likely not have functions since the instructions with those modes are not uniform
// Immediate does not require a function since it simply grabs the value at the location indexed by the programCounter

// I'm calling it get...Value() for my own clarity to specify that this is getting/returning the value at the address and not the address itself. 
// this could be simple enough that I don't need it. 
// don't really need this since I actually need to return just the address and the address
// is created just by casting this to 16bit. 
/*
uint8_t CPU_6502::getZeroPageValue(uint8_t zeroPageLowByte)
{
    uint16_t zeroPageAddress = static_cast<uint16_t>(zeroPageLowByte);
    return this->m_memoryMap[zeroPageAddress];
}
*/
// Works for Zero Page, X and Zero Page, Y address modes (Zero Page, Y is only used for LDX and STX instructions)
// Note: the address calculation wraps around if the sum of the base address and register exceed $FF
uint16_t CPU_6502::getZeroPageOffsetAddress(uint8_t address, uint8_t offset)
{
    // the result is uint8_t because zero page addresses wrapAround instead of crossing pages. 
    uint8_t addressAfterOffset = address + offset;
    return static_cast<uint16_t>(addressAfterOffset);
}

// Works for Absolute, X and Absolute Y
// needs to check for page cross because 4 cycles without cross and 5 with
uint8_t CPU_6502::getAbsoluteOffsetAddress(uint16_t absoluteAddress, uint8_t offset)
{
    uint16_t addressAfterOffset = absoluteAddress + offset;
    return addressAfterOffset;
}

// this is only for JMP. JMP opcode 0x6C, specifically. This (correctly) returns an address, not a value from an address. 
uint16_t CPU_6502::getIndirectAddress(uint16_t addressOfLowByte)
{ // I NEED TO CHECK IF PAGES ARE CROSSED...maybe make a function for that? idk <- did I write this because of counting cycles?
    uint16_t addressOfHighByte = 0;

    // this condition recreates the page wrap around bug of the 6502
    // & 0xFF means only set bits of the bottom 8 will remain
    // if bottom 8 bits are equal to 0xFF then we wrap around to start of that page
    if ((addressOfLowByte & 0xFF) == 0xFF )
    {
        // wrap around to first address of the same page addressOfLowByte is on
        addressOfHighByte = addressOfLowByte & 0xFF00;
    }
    else
    {
        // else egrab the address after LowByte
        addressOfHighByte = addressOfLowByte + 1;
    }
    uint16_t fullIndirectTargetAddress = create16Bit(this->m_memoryMap[addressOfLowByte], this->m_memoryMap[addressOfHighByte]);
    return fullIndirectTargetAddress;
}

// offset for this function is X register
// Note: tableAddress is 8-bit because it is held on zero page
uint8_t CPU_6502::getIndexedIndirectAddress(uint8_t tableAddress, uint8_t offset)
{
    // address of target low byte. uint8_t this wraps around. 
    uint8_t addressAfterOffset = tableAddress + offset;
    // need cast for addressAfteroffset + 1 to make sure wraparound occurs, otherwise 
    // it will be promoted to int. 
    // (Note: if you're assigning it to a uint8_t var, it will wraparound on its own.
    // but in this we are directly using it for an index, so we static_cast
    // to get the wraparound immediately
    uint16_t targetAddress = create16Bit(this->m_memoryMap[addressAfterOffset], this->m_memoryMap[static_cast<uint8_t>(addressAfterOffset + 1)]);
    return targetAddress;
}

// offset for this function is Y register
uint8_t CPU_6502::getIndirectIndexedAddress(uint8_t zeroPageLowByte, uint8_t offset)
{
    uint16_t addressAfterOffset = (create16Bit(this->m_memoryMap[zeroPageLowByte], this->m_memoryMap[static_cast<uint8_t>(zeroPageLowByte + 1)])) + static_cast<uint16_t>(offset);
    return addressAfterOffset;
}

// Instruction functions...what's your functiiiiooon

void CPU_6502::addWithCarry(uint8_t valueFromMemory)
{
    // use uint16_t to check if sum > 0xFF
    uint16_t sum = valueFromMemory + this->m_accumulator + this->m_carry;
    setCarry(sum);
    // checks if sign flipped (for when considering signed values, I think)
    // only want bottom 8 bits. Carry takes care of anything above 8 bits. 
    uint8_t result = sum & 0xFF;
    setOverflow(valueFromMemory, this->m_accumulator, result);
    this->m_accumulator = result;

    setZero(this->m_accumulator);
    // negative if bit 7 set from last operation..which operation? the sum assigning the accumulator the result? - if accumulator result is 0 (from the manual)
    setNegative(this->m_accumulator);

    // set carry if overflow for multiple byte addition...set overflow if sign is wrong...how do I know if sign is wrong? check signs of original values? adding two positive numbers will never be negative, if both are negative never positive, if negative bigger than positive result is negative, otherwise positive. But positive and a negative can never overflow. 

}

// does AND return anything? probably - it sets the accumulator (from the manual)
void CPU_6502::logicalAnd(uint8_t valueFromMemory)
{
    uint8_t result = valueFromMemory & this->m_accumulator;
    this->m_accumulator = result;
    // maybe directly setZero with accumulator since it's based on accumulator value. 
    setZero(this->m_accumulator);
    setNegative(this->m_accumulator);

}

// ASL - arithmetic shift left - occurs on accumulator or "the address memory location" (<- which means the value at the address)
// pass by ref because we want to affect the value itself we are shifting. 
// used to multiply memory contents by 2 (ignoring 2's complement considerations) - obelisk
// coming back to this, what 2's complement considerations? like negative values? 
void CPU_6502::arithmeticShiftLeft(uint8_t &valueToShift)
{
    // how do i get the 7th bit if it moves? 0th bit is always zero btw
    bool carryBit = valueToShift & 0x80;
    setCarry(carryBit);

    uint8_t result = valueToShift << 1;
    setNegative(result);
    setZero(result);
}

// BCC - $90
// idk of the offset is uint8 or 16. 
// only relative address mode. cycles change if new page. 
void CPU_6502::branchIfCarryClear(uint16_t& pc, uint8_t offset)
{
    if (!this->m_carry)
    {
        pc += static_cast<int8_t>(offset);
    }
}

// BCS - $B0
void CPU_6502::branchIfCarrySet(uint16_t& pc, uint8_t offset)
{
    if (this->m_carry)
    {
        pc += static_cast<int8_t>(offset);
    }
}

// BEQ - $F0
// "takes a conditional branch whenever the Z flag is on or the previous result is equal to 0" - manual
void CPU_6502::branchIfEqual(uint16_t& pc, uint8_t offset)
{
    if (this->m_zero)
    {
        pc += static_cast<int8_t>(offset);
    }
}

// BMI - $30
void CPU_6502::branchIfMinus(uint16_t& pc, uint8_t offset)
{
    if (this->m_negative)
    {
        pc += static_cast<int8_t>(offset);
    }
}

// BNE - $D0
void CPU_6502::branchIfNotEqual(uint16_t& pc, uint8_t offset)
{
    if (!this->m_zero)
    {
        pc += static_cast<int8_t>(offset);
    }
}

void CPU_6502::branchIfPositive(uint16_t& pc, uint8_t offset)
{
    if (!this->m_negative)
    {
        pc += static_cast<int8_t>(offset);
    }
}

// NEED TO WRITE THIS. 
void CPU_6502::brkForceInterrupt()
{

}

// Loads passed value into accumulator. Final step for all LDA instructions. 
// works for immediate addressing, need to find value at address before running this. 
void CPU_6502::loadAccumulator(uint8_t byte)
{
    // loads a byte of emmory into the accumulator setting the zero and neg flags as appropriate.
    // you can load constant values and values at addresses I think? So, should I have a separate function for getting values from addresses to pass here?
    // maybe not, just dereference those values mayber? idk yet. 
    // actually, seems like the value doesn't matter whether it's a memory addres or constant, just add it. 
    this->m_accumulator = byte;
    if (byte == 0)
    {
        this->m_zero = 1;
    }
    // bitwise and byte with 1000 0000, which is non-zero if the 7th bit is set on byte. 
    else if (byte & 128)
    {
        this->m_negative = 1;
    }
}

// pass pointer because we need multiple bytes? make it by reference so it isn't a copy of pointer and points to something? Don't think copy of pointer is an issue.
// use for most addressing: zero page, 

// does this actually work? because the memory map in the actual cpu stores the 16 bit address 
// yes, I think so. Confused myself. It's an array of bytes (8-bits) but the size of the address space goes to the max value of 16 bits ~65k
// probably don't need this
uint8_t CPU_6502::getAddressValue(uint16_t address)
{
    return this->m_memoryMap[address];
}

// might make 2 parameters to keep program counter tracked outside of functions
uint16_t CPU_6502::create16Bit(uint8_t lowByte, uint8_t highByte)
{
    uint16_t result = (static_cast<uint16_t>(highByte) << 8) | lowByte;
    return  result;
}

// I need to add with carry too probably...so maybe I'm ahead of myself here? Actually, LDA with X and Y  . Maybe just make a function for adding the carry flag? seems messy and a lot but idk maybe it's better? 
uint16_t CPU_6502::add8To16Bit(uint8_t eightBit, uint16_t sixteenBit) 
{
    uint16_t result = (static_cast<uint16_t>(eightBit) + sixteenBit);
    return result;
}

// this will take the ASCII char used for base64 and make it the numerical value it represents
// do we need to add + 0 to make sure this evaluates to a numerical value? idk if it matters
uint8_t CPU_6502::decodeBase64(const uint8_t charB64)
{
    //if value is >= 'A' and <= 'Z' then subtract 'A'
    return (charB64 >= 'A' && charB64 <= 'Z') ? (charB64 - 'A' + 0)
        : (charB64 >= 'a' && charB64 <= 'z') ? (charB64 - 'a' + 26)
        : (charB64 >= '0' && charB64 <= '9') ? (charB64 - '0' + 52)
        : (charB64 == '+') ? 62
        : (charB64 == '/') ? 63
        : 0;

        // if value is >= 'a' and <= 'z' then subtract 'a' and add 26

        // if value is >= '0' and <= '9' then subtract '0' and add 52

        // if + num is 62 else num is 63
}

// functions made on 9-14-26
// maybe change memory name to memoryVal, for a better
// distinction
// result not kept, accumulator and memoryVal not affected, so passbyval is fine
void CPU_6502::bitTest(uint8_t memoryVal)
{
    uint8_t result = this->m_accumulator & memoryVal;
    
    this->m_zero = result;
    this->m_overflow = memoryVal & 0x40;
    this->m_negative = memoryVal & 0x80;
}

// 9-15
// could change this so I just pass a parameter for registers since i need cpx and cpy as well
// because these all work the same
// yeah, that's better. Just pass proper arg in relevant executeInstruct branch
// only sets flags which are accessed directly with this, does not need byref
void CPU_6502::compare(uint8_t registerVal, uint8_t memoryVal)
{
    uint8_t result = registerVal & memoryVal;

    // proper syntax for a bool?
    this->m_carry = (registerVal >= memoryVal);
    this->m_zero = (registerVal == memoryVal);
    this->m_negative = result & 0x80;
}

// decrement memory, x, and y are  too simple for a function
// something like m_memoryMap[pc]-- (think this decrements value at memory directly)


// EOR (exclusive or) too simple, just do inline
// increment memory, x, y too simple.


// jmp too simple, just assigns program counter to address specified at operand
// !!! HOWEVER, strange behavior on page boundary fetch. if LSB is $xxFF then MSB is 
// on $xx00. So, need to handle that. 
// this odd behavior might make jump long enough to justify a function

// JSR - jump to subroutine
// pushes old PC onto stack (how do i add things to stack? Oh, I have a stackptr. So, use that, and I probably just initialize it to oa specific spot in the memory space with m_memorymap[stackptr] to access it. Might need to make sure it stays in bounds or at least check when it's out of bounds
//^ correct
// stack hardcoded to page 1 $0100 to $01FF. 
// stack pointer itself is 8 bit. The high byte is always 0x01 (similar to zero page implied address mode omits the high byte. But here we just need to remember to always set the high byte to 0x01 when setting or reading stack pointer memory locations)
// real stack hardware wraps-around but does not stop or have any warning. We could make warnings for debugging but, to be accurate, we can just let the program continue
// m_memoryMap[stackptr] = pc (pc needs to point to the operand/3rd byte. I think the 3rd byte itself is the memory location?...Actually, if it's jsut one byte we would need another byte for the 16 bit memory address, unless all subroutine are on a dedicated page. Or the higher byte is always 1 byte after...but im not sure if this 3rd byte is 
// stackptr-- (decrement stackptr [expands downward] to point to new empty memory])
// still confused on "pushes the address (minus one) of the return point on to the stack
// 
// JSR just puts address on the stack and then sets program counter...we could just split these into a couple functions...whatever

// page 104 in manual
void CPU_6502::jumpToSubroutine()
{
    // need to make sure where stackPtr is incremented here
    // checked, it's on the low byte when this is called since executeInstruction increments pc right after getting opcode. 
    
    uint8_t adl = this->m_memoryMap[this->m_programCounter];
    // sp pre-incremented before assignment
    uint8_t adh = this->m_memoryMap[++this->m_programCounter];
    // push hi byte of programcounter to stack FIRST (PCH = program counter high in manual)
    this->m_memoryMap[this->m_stackPtr--] = this->m_programCounter >> 8;
    // push low byte of pc, PCL
    this->m_memoryMap[this->m_stackPtr--] = this->m_programCounter & 0xFF;
    // stackptr now pointing to empty memory due to post-decrement of last instruction
    // Note from manual: At this point, the program counter low 
    // (which is the byte stored in the last instruction) is pointing to the 
    // last address of the JSR instruction

    // im confusing myself again, the real address for the subroutine is contained
    // within the address when you combine the ADL and ADH operands? Does that mean ...
    // okay, PC is 16 bit and that's the memory address, the ADL and ADH are on the data bus
    // the ADL and ADH combine to make the 16 bit address that PC must swap to. 
    
    // stored PCH and PCL, not jump to subroutine by setting pc to full 16
    // bit address of adh and adl
    this->m_programCounter = static_cast<uint16_t>(adh) << 8 | adl;

    // in the real processor, the ADL is stored in the microprocessor while 
    // the ADH waits to be pointed at by the program counter. 
    // "the advantage of delaying the accessing of the address high until after the 
    // current program counter can be written in the stack is that only the address low
    // has to be stored in the microprocessor. This has the effect ofo shortening the
    // JSR instruction by 1 byte and also minimizing internal storage requirements."

    

}

// RTS - Return to subroutine
// single-byte instruction, implied address mode
// I'm guessing data in the stack is just overwritten and kept the same until that point?
void CPU_6502::returnToSubroutine()
{
    // pre-increment stackPtr before assignment since stackPtr points to empty memory
    uint8_t adl = this->m_memoryMap[++this->m_stackPtr];
    uint8_t adh = this->m_memoryMap[++this->m_stackPtr];

    this->m_programCounter = static_cast<uint16_t>(adh) << 8 | adl;
    // increment pc so that it points to the instruction after the JSR instruction
    this->m_programCounter++;
}
// "the value located at the next program address after the RTS is read but not used in this operation" -
// ^ I think this means because the pc is always incremented we go past the RTS opcode (which is one byte)
// the two bytes past the opdocde are on the data bus? but we never actually use those two bytes since they aren't relevant
// to our RTS and we are resetting the program counter anyway
// correction: just one dummy read, not two bytes. 


// don't think we need functions for clearing flags. Too simple to justify a call stack.
// state of decimal flag is unccertain on CPU power up, not reset when an interrupt is generated. Should include an explicit CLD in both cases to ensure flag is cleared before performing addition or subtraction

// loadAccumulator and other load functions should be "loadRegister" instead
// pass the register as an arg

// why is this called logical?
void CPU_6502::logicalShiftRight(uint8_t &byte)
{
    this->m_carry = 0x01 & byte;

    byte = byte >> 1;

    this->m_zero = (byte == 0) ? 1: 0;
    // logical shift right brings always makes 7th a 0
    this->m_negative = 0;
}

// has a lot of address modes. probably just do the main operation 
// here and address modes are done inline or in a separate function
// ORA, always accumulator, but memoryVal can be most address modes -
// this means ORA is a "Group One" instruction. 
void CPU_6502::logicalInclusiveOr(uint8_t &registerVal, uint8_t memoryVal)
{
    registerVal = registerVal | memoryVal;
    this->m_zero = (registerVal == 0) ? 1 : 0;
    this->m_negative = (0x80 & registerVal) ? 1 : 0;
}

// NOP is just PC increment, implied, which might mean internal operation


// EOR - exclusive or
// a use is complementing bytes (bytes where 1s in original bytes are 0s and vice versa)
void CPU_6502::logicalExclusiveOr(uint8_t& registerVal, uint8_t memoryVal)
{
    uint8_t registerVal = registerVal ^ memoryVal;
    this->zero = (registerVal == 0) ? 1 : 0;
    // kept writing this as just 0x80 & registerVal, 
    // but this would be 128 not 1 if true. Flags are bytes, 
    // not bools
    this->m_negative = (0x80 & registerVal) ? 1 : 0;
}





// load functions seem too simple. idk if I wrote that already

// PHA - Push Accumulator. Pushes a copy of the accumulator on to the stack.
// just access directly since this is only accumulator
void CPU_6502::pushAccumulator()
{
    // assign copy of accumulator to stack and decrement stackptr after
    this->m_memoryMap[this->m_stackPtr--] = this->accumulator;
}

// PHP - Push Processor Status
void CPU_6502::pushProcessorStatus()
{
    // might need to do this in a particular order or way
    // I suppose, all that matters is probably that you pop them accordingly
}


// pass memory map to this indexed by program counter
// depending on the operation, can access next byte with this->m_memoryMap[programCounter]
// does this even need to be a parameter? Can't I just access it with this->?
// I think this parameter should be uint16_t since the program counter is 16 bits...and the memory addresses in the memoryMap are 16 bits too. 
void CPU_6502::executeInstruction()
{
    uint8_t opcode = this->m_memoryMap[this->m_programCounter];
    
    // increment counter to next instruction
    this->m_programCounter++;
    // divide opcode by 6 to find which base64 character holds the bit to represent that opcode's flag
    uint8_t index = opcode / 6;
    // remainder determines which bit of the 6 is the exact bit in that base64 character
    uint8_t bit = opcode % 6;
    // shift constant bit times to get the proper bitmask
    uint8_t bitmask = 1 << bit;

    // instruction is a temporary variable for testing the macro
    uint8_t instruction = 66;
    // tmpAddress is being used as the final address currently
    uint16_t tmpAddress = 0;

   // uint8_t memOperand = 0;
    // will use tmpAddress instead of memOperand
    uint16_t tmpAddress = 0;

    int cycles = 0;
#define t(pattern) if (decodeBase64(pattern[index]) & bitmask)
    
    // "address mode conditional branch(es)" for getting instruction address ... for later processing CHANGE STRING
    // any operation that requires getting an address will pass this condition. 
    // the following conditions are separated by address modes.
    // need to update this STRING!

    // idk that these above 4 lines of comment, besides the last, are accurrate at the moment. 
    // we want to do address mode functions first to get the operand that's needed. 
    // cycle counts vary between functions with the same address mode -true
    // should maybe leave adding the final cycles to the cycle count to whatever function is last for the instruction ASSUMING the last function is specific to that instruction. 
    t("///////////////////////////////")
    {

        // Immediate address mode - Immediate addressing allows the programmer to directly specify an 8 bit constant within the instruction. 
        t("=I====g=====C====I========QBC===BI===Eg====")
        {
            // second byte of Immediate mode instructions is the user entered value we want.
            // post-increment counter after getting operand from memory location
            // use tmpAddress instead
            tmpAddress = this->m_programCounter;
            this->m_programCounter++;
           
            /*
            
            if (LDA opcode)
            {
                // loads second byte of instruction, which is the immediate value. (The first byte is the opcode.)
               loadAccumulator(this->m_memoryMap[this->m_programCounter])

            }
            // ADC Immediate 
            if (opcode == 0x69)
            {
                // need to check for overflow. Set carry if overflow occurs - "this enables multiple byte addition to be performed.

                // immediate uses the value stored at programCounter's memory location as a literal, as opposed to the value stored being a low or high byte for a 16 bit address.
                uint8_t valueAtAddress = this->m_memoryMap[this->m_programCounter];
                uint16_t result16Bit = this->m_accumulator + valueAtAddress + this->m_carry;
                uint8_t result8Bit = this->m_accumulator + this->m_memoryMap[this->m_programCounter] + this->m_carry;
                this->m_overflow = (result16Bit > 0xFF) ? 1 : 0;
                this->m_zero = (result16Bit == 0) ? 1 : 0;
                this->m_negative = (result8Bit & 0x80) ? 1 : 0;
                cycles += 2;
            }
            // NEED TO check for page cross..for other addres modes  

            // ADC Zero Page
            if (opcode == 0x65)
            {
                // get value that pc is pointing to and make 16 bit because it's zero page. then get the value at the address
                // (the pc is pointing to the low byte of a zero page address. The high byte is all zeros, so casting the low bit to uint16_t gets the full 16 bit address.)
                uint8_t valueAtAddress = this->m_memoryMap[(static_cast<uint16_t>(this->m_memoryMap[this->m_programCounter]))];
                uint16_t result16Bit = this->m_accumulator + valueAtAddress + this->m_carry;
                uint8_t result8Bit = this->m_accumulator + this->m_memoryMap[this->m_programCounter] + this->m_carry;

                // function to check these flags instead? 
                this->m_overflow = (result16Bit > 0xFF) ? 1 : 0;
                this->m_zero = (result16Bit == 0) ? 1 : 0;
                this->m_negative = (result8Bit & 0x80) ? 1 : 0;
                cycles += 3;
            }

            // ADC Zero Page, X
            if (opcode == 0x65)
            {
                // get address of zeroPage byte and X address first as uint8_t. This is good because the address wrapsaround on the zero page. 
                uint8_t zeroPagePlusXAddress = this->m_memoryMap[this->m_programCounter] + this->m_indexRegX;
                uint8_t valueAtAddress = this->m_memoryMap[(static_cast<uint16_t>(zeroPagePlusXAddress))];
                uint16_t result16Bit = this->m_accumulator + valueAtAddress + this->m_carry;
                uint8_t result8Bit = this->m_accumulator + this->m_memoryMap[this->m_programCounter] + this->m_carry;
                this->m_overflow = (result16Bit > 0xFF) ? 1 : 0;
                this->m_zero = (result16Bit == 0) ? 1 : 0;
                this->m_negative = (result8Bit & 0x80) ? 1 : 0;
                cycles += 4;
            }
            */
        }
         
        //done
        // get zero page address mode - string updated
        t("gB====H====Y====gB====H====c====wB====H====")
        {
            tmpAddress = static_cast<uint16_t>(this->m_memoryMap[this->m_programCounter]);
            this->m_programCounter++;
        }

        // using uint8_t should naturally wrap-around. No need to check since cycles always 4 (wrap-around means stays on same page).
        // get ZERO PAGE, X mode - string updated
        t("===Y====gB====G====Y====w=====D====Y====gB=")
        {
            tmpAddress = this->getZeroPageOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegX);
            this->m_programCounter++;

        }

        // ZERO PAGE, Y mode
        t("=========================B====E============")
        {
            tmpAddress = this->getZeroPageOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegY);
            this->m_programCounter++;
        }


        //done
        // get ABSOLUTE address mode - string changed
        // *previously used getAddressValue here, but that function doesn't do what we need it to. 
        // Absolute combines bytes pointed by PC and PC+1 to get the proper address.
        t("==G==E=c====wB====G====c====wB====H====c===")
        {
            tmpAddress = this->create16Bit(this->m_memoryMap[this->m_programCounter], this->m_memoryMap[this->m_programCounter]);
            this->m_programCounter++;
 
        t("====gB====G====Y====gB====C====M====gB====G")
        {
            tmpAddress = getAbsoluteOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegX);
            this->m_programCounter++;
    
        }

        //done 
        // get ABSOLUTE, Y - string updated
        t("====C====I====g=====C====I====gQ====C====I=")
        {
            tmpAddress = getAbsoluteOffsetAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegY);
            this->m_programCounter += 2;
            /*
            // this->m_programCounter is + 1 and 2 if this->m_programCounter is still on opcode. 
            uint16_t instructionAddress = ((static_cast<uint16_t>(this->m_memoryMap[this->m_programCounter + 1]) << 8) | this->m_memoryMap[this->m_programCounter]);
            tmpAddress = instructionAddress + this->m_indexRegY;
            if ((instructionAddress / 0x100) != (tmpAddress / 0x100))
            {
                cycles += 5;
            }
            else {
                cycles += 4;
            }
            */
        }

        // INDIRECT (without x or y), used by 0x6c only - string updated
        t("==================B========================")
        {
            uint16_t addressOfIndirectLowByte = this->create16Bit(this->m_memoryMap[this->m_programCounter], this->m_memoryMap[this->m_programCounter + 1]);
            uint16_t tmpAddress = this->getIndirectAddress(addressOfIndirectLowByte);
            // increment pc again to point to next instruction
            //this->m_programCounter += 2;

            // set programCounter to realAddress for JUMP
            this->m_programCounter = tmpAddress;
        }

        //done
        // get INDIRECT, X. Uses Zero page. - string updated
        // aka "Indexed indirect."
        // Wraps around zero page. Does not add additional cycles. Always 6. Don't need to check if wrap-around happened. So, uses &0xFF to wrap-around (knocks off the high byte).
        t("C====I====g=====C====I====g=====C====I=====")
        {
            tmpAddress = this->getIndexedIndirectAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegX);
            this->m_programCounter++;
        }

        // done
        // get Indirect, Y address mode. Uses Zero page.- string updated
        // aka "Indirect Indexed." Get 16 bit using address in instruction as lower byte, add the next byte in memory as higher byte, then add Y. 
        // you check if page is crossed after adding Y. 
        t("==g=====C====I====g=====C====I====g=====C==")
        {
            tmpAddress = this->getIndirectIndexedAddress(this->m_memoryMap[this->m_programCounter], this->m_indexRegY);
            this->m_programCounter++;
        }
        // RELATIVE address mode. 
        // should refactor
        t("==Q=====B====E====Q=====B====E====Q=====B==")
        {
            // this just adds a signed byte to the program counter if the condition is true. 


            // flag to check for branch instruction indicated by opcode in format:
            // xxy10000
            // where xx indicates the flag: 00 = N , 01 = V, 10 = C, 11 = Z
            // y indicates what value the flag must be to branch
            // the 10000 are fixed for all branch opcodes

            // Get flag using flagShiftMap - which outputs the number of shifts required to get
            // the specified flag from the flag register byte.

            uint8_t valueToMatch = (opcode >> 5) & 1;

            // static const so not rebuilt on every call
            static const uint8_t flagShiftMap[4] = {7, 6, 0, 1};

            int shiftsForFlag = flagShiftMap[opcode >> 6];

            uint8_t flag = (this->m_flagRegister >> shiftsForFlag) & 1;
            int8_t offset = static_cast<int8_t>(this->m_memoryMap[this->m_programCounter]);
            
            this->m_programCounter++;

            if (flag == valueToMatch)
            {
                // need to check if programCounter crosses a page between before adding and after adding offset here
                this->m_programCounter += offset;
            }

        }

        // IMPLIED ADDRESS MODE - first character is A, which represents 0x00
        // don't think implied instructions need an address mode block,
        // so long as we carry out the instructions elsewhere. 
       /* t("BE=BQ=B==U=BQ=F==U=BQ=B==EB=Q=B=QE==Q=B==EB")
        {

        } */
    }
 //STRI <-- idk why this was here uncommented
    // add addresses (Zero page, X... etc.)  CHANGENG
    t("=========================g=SgiI")
    {

        // OPCodes that add X register CHANGE STRING
        t("=========================g===CI")
        {
            tmpAddress = this->m_memoryMap[this->m_programCounter + 1] + this->m_indexRegX;
        }
        //tmpAddress = this->m_memoryMap[this->m_programCounter + 1] + this->
    }
    // remove bottom condition and body?
    t("=========================g=SgiI")
    {
        // idk what this is for, but probably removing it
        getAddressValue(this->m_memoryMap[this->m_programCounter]);
    }

    // ADC - Add with Carry
    t("=========================gESgiI")
    {
       
        this->addWithCarry(this->m_memoryMap[tmpAddress]);
    }

    // ASL - Arithmetic Shift Left
    t("=========================gESgiI")
    {
        //if ( opcode $0A, then pass accumulator by reference)
        // don't think i added accumulator address modes. Need tmpAddress here to be a pointer to the accumulator
        this->arithmeticShiftLeft(this->m_memoryMap[tmpAddress]);
    }

    // BCC - Branch if Carry Clear
    t("=========================gESgiI")
    {
        this->branchIfCarryClear(this->m_programCounter, this->m_memoryMap[tmpAddress]);
            // do we increment again after this for program counter? 
    }

    // BCS - Branch if Carry Set
    t("=========================gESgiI")
    {
        this->branchIfCarrySet(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BEQ - Branch if Equal
    t("=========================gESgiI")
    {
        this->branchIfEqual(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BIT - Bit Test
    t("=========================gESgiI")
    {
        this->bitTest( this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BMI - Branch if Minus
    t("=========================gESgiI")
    {
        this->branchIfMinus(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BNE - Branch if Not Equal
    t("=========================gESgiI")
    {
        this->branchIfNotEqual(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BPL - Branch if Positive
    t("=========================gESgiI")
    {
        this->branchIfPositive(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }

    // BRK - Force Interrupt
    t("=========================gESgiI")
    {
        this->break(this->m_programCounter, this->m_memoryMap[tmpAddress]);
        // do we increment again after this for program counter? 
    }



    t("=========================gESgiI")
    {
    // uint8_t instruction = this->m_memoryMap[this->m_programCounter + 1] ||| I don't know yet if this is the value, will need to figure this out in other cases before loadAccumulator 
        loadAccumulator(instruction);
    }


}
