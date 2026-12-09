#pragma once
#include <cstdint>
#include <memory>

#include "Bus.h"
#include "Cartridge.h"

// The NES CPU address space:
//   $0000-$07FF  2 KB internal RAM, mirrored up to $1FFF
//   $2000-$2007  PPU registers, mirrored every 8 bytes up to $3FFF   (no PPU yet: open bus)
//   $4000-$4013  APU                                                 (not yet: open bus)
//   $4014        OAM DMA: copies a 256-byte page to PPU $2004, stalls the CPU 513/514 cycles
//   $4015        APU status, $4016/$4017 controllers                  (not yet: open bus)
//   $4018-$401F  CPU test mode, unused on retail units (open bus)
//   $4020-$FFFF  cartridge
//
// "Open bus": reading an address nothing answers returns the last value seen on the data bus.
class NesBus : public Bus
{
public:
    void insertCartridge(std::unique_ptr<Cartridge> cartridge) { m_cartridge = std::move(cartridge); }
    Cartridge* cartridge() { return m_cartridge.get(); }

    uint8_t read(uint16_t address) override;
    void    write(uint16_t address, uint8_t value) override;
    int     takeStallCycles(uint64_t cpuCycleCount) override;

    // direct access to the 2 KB of internal RAM (no bus side effects), for debuggers and test runners
    uint8_t* ram() { return m_ram; }

private:
    void oamDma(uint8_t page);

    uint8_t m_ram[0x800] = {};
    std::unique_ptr<Cartridge> m_cartridge;
    uint8_t m_openBus = 0;
    bool    m_dmaPending = false;
};
