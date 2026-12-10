#pragma once
#include <cstdint>
#include <memory>

#include "Apu.h"
#include "CPU_6502.h"
#include "Cartridge.h"
#include "NesBus.h"
#include "Ppu.h"

// The console: CPU, PPU, APU and bus wired together around a cartridge.
//
// Timing is "catch-up" per instruction: the CPU runs one whole instruction, then the PPU runs the
// 3 dots per CPU cycle that instruction took, and the APU runs the same number of CPU cycles. A PPU register access therefore sees the PPU as it was
// at the START of the instruction (up to ~21 dots early). That is fine for most NROM games but not
// for tests that check vblank / NMI timing to the exact cycle.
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

    CPU_6502& cpu() { return m_cpu; }
    Ppu&      ppu() { return m_ppu; }
    Apu&      apu() { return m_apu; }
    NesBus&   bus() { return m_bus; }

private:
    // runs the PPU and APU for `cpuCycles`, plus any cycles the DMC steals from the CPU meanwhile.
    // Returns the total.
    int catchUp(int cpuCycles);

    NesBus   m_bus;
    Ppu      m_ppu;
    Apu      m_apu;
    CPU_6502 m_cpu;
};
