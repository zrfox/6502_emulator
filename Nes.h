#pragma once
#include <cstdint>
#include <memory>

#include "CPU_6502.h"
#include "Cartridge.h"
#include "NesBus.h"
#include "Ppu.h"

// The console: CPU, PPU and bus wired together around a cartridge.
//
// Timing is "catch-up" per instruction: the CPU runs one whole instruction, then the PPU runs the
// 3 dots per CPU cycle that instruction took. A PPU register access therefore sees the PPU as it was
// at the START of the instruction (up to ~21 dots early). That is fine for most NROM games but not
// for tests that check vblank / NMI timing to the exact cycle.
class Nes
{
public:
    explicit Nes(std::unique_ptr<Cartridge> cartridge);

    // RESET button (also the power-on sequence): CPU and PPU reset, CPU starts at the reset vector
    void reset();

    // one CPU instruction (plus an NMI if the PPU raised one), with the PPU caught up.
    // Returns the CPU cycles that passed.
    int step();

    // runs until the PPU finishes the current frame (start of the next vblank)
    void runFrame();

    // buttons held on controller `port` (0 or 1): OR of Controller::Button values
    void setButtons(int port, uint8_t buttons) { m_bus.controller(port).setButtons(buttons); }

    CPU_6502& cpu() { return m_cpu; }
    Ppu&      ppu() { return m_ppu; }
    NesBus&   bus() { return m_bus; }

private:
    void clockPpu(int cpuCycles);

    NesBus   m_bus;
    Ppu      m_ppu;
    CPU_6502 m_cpu;
};
