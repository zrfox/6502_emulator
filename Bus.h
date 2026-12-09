#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <memory>

// Everything the CPU can see. The CPU does every memory access through read() / write(), exactly
// once per access the real chip makes on its bus, so memory-mapped hardware (PPU registers,
// mappers, ...) sees the same reads and writes it would on the real machine.
class Bus
{
public:
    virtual ~Bus() = default;

    virtual uint8_t read(uint16_t address) = 0;
    virtual void    write(uint16_t address, uint8_t value) = 0;

    // Called by the CPU after every instruction with the CPU cycle count at the end of it.
    // Returns how many cycles the CPU is stalled for by DMA started during that instruction
    // (NES: OAM DMA via $4014). Most buses never stall the CPU.
    virtual int takeStallCycles(uint64_t cpuCycleCount) { (void)cpuCycleCount; return 0; }
};

// Plain 64 KB of RAM, no I/O. Used by the web demo and the unit tests.
class FlatBus : public Bus
{
public:
    FlatBus() : m_ram(std::make_unique<uint8_t[]>(0x10000)) {}

    uint8_t read(uint16_t address) override { return m_ram[address]; }
    void    write(uint16_t address, uint8_t value) override { m_ram[address] = value; }

    // direct access for loaders, tests and debuggers (no bus side effects)
    uint8_t& operator[](uint16_t address) { return m_ram[address]; }
    uint8_t* data() { return m_ram.get(); }

    // copies an image to $0000. Returns false (and copies only the first 64 KB) if it is too big.
    bool load(const uint8_t* image, size_t size)
    {
        bool fits = size <= 0x10000;
        std::memcpy(m_ram.get(), image, fits ? size : 0x10000);
        return fits;
    }

private:
    std::unique_ptr<uint8_t[]> m_ram;
};
