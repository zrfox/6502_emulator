#include "Nes.h"

Nes::Nes(std::unique_ptr<Cartridge> cartridge)
    : m_cpu(m_bus)
{
    m_bus.insertCartridge(std::move(cartridge));
    m_bus.connectPpu(&m_ppu);
    m_ppu.connectCartridge(m_bus.cartridge());
    m_cpu.m_decimalModeEnabled = false;   // the 2A03 has no BCD arithmetic
}

void Nes::reset()
{
    m_ppu.reset();
    clockPpu(m_cpu.reset());
}

void Nes::clockPpu(int cpuCycles)
{
    for (int i = 0; i < cpuCycles * 3; i++)
        m_ppu.clock();
}

int Nes::step()
{
    int cycles = m_cpu.executeInstruction();
    clockPpu(cycles);

    // NMI is edge triggered and taken between instructions
    if (m_ppu.takeNmi())
    {
        int nmiCycles = m_cpu.nmi();
        clockPpu(nmiCycles);
        cycles += nmiCycles;
    }
    return cycles;
}

void Nes::runFrame()
{
    // a jammed CPU still lets time pass (1 cycle per step), so this always ends
    while (!m_ppu.takeFrameComplete())
        step();
}
