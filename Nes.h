#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Apu.h"
#include "CPU_6502.h"
#include "Cartridge.h"
#include "NesBus.h"
#include "Ppu.h"

// The console: CPU, PPU, APU and bus wired together around a cartridge.
//
// Timing: every memory access the CPU makes first runs the PPU (3 dots) and the APU for one cycle, and
// the cycles an instruction spends without an access are made up at its end. The real chip accesses
// memory on every cycle, but CPU_6502 leaves out the dummy reads. So LDA / STA with a plain absolute
// address land on exactly the right cycle, and indexed stores and the like 1-2 cycles early.
class Nes
{
public:
    explicit Nes(std::unique_ptr<Cartridge> cartridge);

    // RESET button (also the power-on sequence): CPU, PPU and APU reset, CPU starts at the reset vector
    void reset();

    // one CPU instruction (plus an NMI or IRQ if one is due), with the PPU and APU caught up.
    // Returns the CPU cycles that passed.
    int step();

    // runs until the PPU finishes the current frame (start of the next vblank)
    void runFrame();

    // buttons held on controller `port` (0 or 1): OR of Controller::Button values
    void setButtons(int port, uint8_t buttons) { m_bus.controller(port).setButtons(buttons); }

    // Save states. loadState() changes nothing and explains why in `error` if the data is damaged, from
    // another game, or from another version of the emulator.
    std::vector<uint8_t> saveState();
    bool loadState(const std::vector<uint8_t>& data, std::string& error);

    CPU_6502& cpu() { return m_cpu; }
    Ppu&      ppu() { return m_ppu; }
    Apu&      apu() { return m_apu; }
    NesBus&   bus() { return m_bus; }

private:
    // What the CPU is connected to: NesBus, with time passing on every access.
    class ClockedBus : public Bus
    {
    public:
        explicit ClockedBus(Nes& nes) : m_nes(nes) {}
        uint8_t read(uint16_t address) override { m_nes.accessCycle(); return m_nes.m_bus.read(address); }
        void    write(uint16_t address, uint8_t value) override { m_nes.accessCycle(); m_nes.m_bus.write(address, value); }
        int     takeStallCycles(uint64_t cpuCycleCount) override { return m_nes.m_bus.takeStallCycles(cpuCycleCount); }
    private:
        Nes& m_nes;
    };

    void serialize(StateStream& state);

    // one CPU cycle for the PPU, the APU and the cartridge
    void clock();
    void accessCycle() { clock(); m_cyclesDone++; }

    // Finishes what the CPU just did, which took `cpuCycles`: runs the cycles that had no memory access,
    // plus any the DMC stole from the CPU. Returns the total.
    int catchUp(int cpuCycles);

    NesBus   m_bus;
    Ppu      m_ppu;
    Apu      m_apu;
    ClockedBus m_clockedBus;
    CPU_6502 m_cpu;
    int      m_cyclesDone = 0;   // of the current instruction or interrupt
};
