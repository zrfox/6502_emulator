#pragma once
#include <cstdint>
#include <memory>

#include "Apu.h"
#include "Bus.h"
#include "Cartridge.h"
#include "Controller.h"
#include "Ppu.h"
#include "State.h"

// The NES CPU address space:
//   $0000-$07FF  2 KB internal RAM, mirrored up to $1FFF
//   $2000-$2007  PPU registers, mirrored every 8 bytes up to $3FFF
//   $4000-$4013  APU channels (write only)
//   $4014        OAM DMA: copies a 256-byte page to PPU $2004, stalls the CPU 513/514 cycles
//   $4015        APU channel enables / status
//   $4016        write: controller strobe; read: controller 1
//   $4017        read: controller 2 (writes are the APU frame counter)
//   $4018-$401F  CPU test mode, unused on retail units (open bus)
//   $4020-$FFFF  cartridge
//
// "Open bus": reading an address nothing answers returns the last value seen on the data bus.
class NesBus : public Bus
{
public:
    void insertCartridge(std::unique_ptr<Cartridge> cartridge) { m_cartridge = std::move(cartridge); }
    Cartridge* cartridge() { return m_cartridge.get(); }

    // the PPU behind $2000-$3FFF (not owned). Without one those addresses are open bus.
    void connectPpu(Ppu* ppu) { m_ppu = ppu; }

    // the APU behind $4000-$4013, $4015 and $4017 writes (not owned). Without one those are open bus.
    void connectApu(Apu* apu) { m_apu = apu; }

    // controller ports 0 and 1 ($4016 / $4017)
    Controller& controller(int port) { return m_controllers[port & 1]; }

    // A light gun (Zapper) in port 1 instead of the controller. (x, y) is the pixel it points at; anything
    // outside the picture sees no light.
    struct Zapper { bool connected = false, trigger = false; int x = -1, y = -1; };
    Zapper& zapper() { return m_zapper; }

    void serialize(StateStream& state) { state(m_ram, m_controllers, m_openBus, m_dmaPending); }

    uint8_t read(uint16_t address) override;
    void    write(uint16_t address, uint8_t value) override;
    int     takeStallCycles(uint64_t cpuCycleCount) override;

    // direct access to the 2 KB of internal RAM (no bus side effects), for debuggers and test runners
    uint8_t* ram() { return m_ram; }

private:
    void oamDma(uint8_t page);

    uint8_t m_ram[0x800] = {};
    std::unique_ptr<Cartridge> m_cartridge;
    Ppu*    m_ppu = nullptr;
    Apu*    m_apu = nullptr;
    Controller m_controllers[2];
    Zapper  m_zapper;
    uint8_t m_openBus = 0;
    bool    m_dmaPending = false;
};
