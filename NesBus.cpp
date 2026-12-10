#include "NesBus.h"

uint8_t NesBus::read(uint16_t address)
{
    uint8_t value = m_openBus;

    if (address < 0x2000)
    {
        value = m_ram[address & 0x07FF];
    }
    else if (address < 0x4000)
    {
        if (m_ppu)
            value = m_ppu->cpuRead(address & 0x07);
    }
    else if (address == 0x4017 && m_zapper.connected)
    {
        // bit 3: 0 = sees light, bit 4: 1 = trigger pulled
        const bool light = m_ppu && m_ppu->lightAt(m_zapper.x, m_zapper.y);
        value = static_cast<uint8_t>((m_openBus & 0xE0) | (light ? 0 : 0x08) | (m_zapper.trigger ? 0x10 : 0));
    }
    else if (address == 0x4016 || address == 0x4017)
    {
        // controller bit in bit 0; bits 5-7 are open bus (usually $40, the high byte of the address),
        // bits 1-4 are expansion-port lines that read 0 on a stock console
        value = static_cast<uint8_t>((m_openBus & 0xE0) | m_controllers[address - 0x4016].read());
    }
    else if (address == 0x4015)
    {
        // inside the CPU chip, so the value never appears on the external data bus
        return m_apu ? m_apu->readStatus(m_openBus) : m_openBus;
    }
    else if (address < 0x4020)
    {
        // write-only APU registers and CPU test mode: open bus
    }
    else if (m_cartridge)
    {
        value = m_cartridge->cpuRead(address, m_openBus);
    }

    m_openBus = value;
    return value;
}

void NesBus::write(uint16_t address, uint8_t value)
{
    m_openBus = value;

    if (address < 0x2000)
    {
        m_ram[address & 0x07FF] = value;
    }
    else if (address < 0x4000)
    {
        if (m_ppu)
            m_ppu->cpuWrite(address & 0x07, value);
    }
    else if (address == 0x4014)
    {
        oamDma(value);
    }
    else if (address == 0x4016)
    {
        // one strobe line for both controller ports ($4017 writes go to the APU frame counter)
        m_controllers[0].writeStrobe(value);
        m_controllers[1].writeStrobe(value);
    }
    else if (address < 0x4020)
    {
        if (m_apu && address < 0x4018)
            m_apu->cpuWrite(address, value);
    }
    else if (m_cartridge)
    {
        m_cartridge->cpuWrite(address, value);
    }
}

// Copies $XX00-$XXFF to OAMDATA ($2004), one byte at a time, through the bus like the real DMA unit.
// The copy happens all at once here; the CPU pays for it through takeStallCycles() afterwards.
void NesBus::oamDma(uint8_t page)
{
    uint16_t source = static_cast<uint16_t>(page) << 8;
    for (int i = 0; i < 256; i++)
        write(0x2004, read(static_cast<uint16_t>(source + i)));
    m_dmaPending = true;
}

// OAM DMA takes 1 wait cycle + 256 read/write pairs = 513 cycles, plus 1 alignment cycle when it
// starts on the wrong half of the CPU's get/put cycle pair. Which parity that is depends on how
// cycles are counted from power-on; this uses the common convention (cycle count right after the
// writing instruction is odd -> 514). Not yet confirmed against blargg's sprdma_and_dmc_dma test,
// which needs a PPU.
int NesBus::takeStallCycles(uint64_t cpuCycleCount)
{
    if (!m_dmaPending)
        return 0;
    m_dmaPending = false;
    return 513 + static_cast<int>(cpuCycleCount & 1);
}
