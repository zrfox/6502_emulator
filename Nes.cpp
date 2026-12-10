#include "Nes.h"

Nes::Nes(std::unique_ptr<Cartridge> cartridge)
    : m_clockedBus(*this), m_cpu(m_clockedBus)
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

void Nes::clock()
{
    m_ppu.clock();
    m_ppu.clock();
    m_ppu.clock();
    m_apu.clock();
}

int Nes::catchUp(int cpuCycles)
{
    int total = cpuCycles;
    for (int i = m_cyclesDone; i < cpuCycles; i++)
        clock();
    m_cyclesDone = 0;

    while (int stolen = m_apu.takeStallCycles())
    {
        for (int i = 0; i < stolen; i++)
            clock();
        m_cpu.m_totalCycles += stolen;
        total += stolen;
    }
    return total;
}

int Nes::step()
{
    int cycles = catchUp(m_cpu.executeInstruction());

    // Interrupts are taken between instructions. NMI is edge triggered and wins over IRQ, which stays
    // pending for as long as the APU or the cartridge holds the line.
    if (m_ppu.takeNmi())
        cycles += catchUp(m_cpu.nmi());
    else if (m_apu.irq() || (m_bus.cartridge() && m_bus.cartridge()->irq()))
        cycles += catchUp(m_cpu.irq());
    return cycles;
}

void Nes::runFrame()
{
    // a jammed CPU still lets time pass (1 cycle per step), so this always ends
    while (!m_ppu.takeFrameComplete())
        step();
}
