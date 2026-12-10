#include "Nes.h"

Nes::Nes(std::unique_ptr<Cartridge> cartridge)
    : m_cpu(m_bus)
{
    m_bus.insertCartridge(std::move(cartridge));
    m_bus.connectPpu(&m_ppu);
    m_bus.connectApu(&m_apu);
    m_ppu.connectCartridge(m_bus.cartridge());
    m_apu.connectCartridge(m_bus.cartridge());
    m_cpu.m_decimalModeEnabled = false;   // the 2A03 has no BCD arithmetic
}

void Nes::reset()
{
    m_ppu.reset();
    m_apu.reset();
    catchUp(m_cpu.reset());
}

int Nes::catchUp(int cpuCycles)
{
    int total = 0;
    while (cpuCycles > 0)
    {
        for (int i = 0; i < cpuCycles * 3; i++)
            m_ppu.clock();
        for (int i = 0; i < cpuCycles; i++)
            m_apu.clock();
        total += cpuCycles;

        cpuCycles = m_apu.takeStallCycles();
        m_cpu.m_totalCycles += cpuCycles;
    }
    return total;
}

int Nes::step()
{
    int cycles = catchUp(m_cpu.executeInstruction());

    // Interrupts are taken between instructions. NMI is edge triggered and wins over IRQ, which stays
    // pending for as long as the APU holds the line.
    if (m_ppu.takeNmi())
        cycles += catchUp(m_cpu.nmi());
    else if (m_apu.irq())
        cycles += catchUp(m_cpu.irq());
    return cycles;
}

void Nes::runFrame()
{
    // a jammed CPU still lets time pass (1 cycle per step), so this always ends
    while (!m_ppu.takeFrameComplete())
        step();
}
