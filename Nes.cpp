#include "Nes.h"

#include <cstring>

namespace
{
    // Raise the version whenever any serialize() changes
    struct StateHeader
    {
        char     magic[8] = { 'N', 'E', 'S', 'S', 'T', 'A', 'T', 'E' };
        uint32_t version = 1;
        uint32_t romChecksum = 0;
        uint32_t size = 0;
        uint32_t checksum = 0;   // of the data after the header
    };
}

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
    if (Cartridge* cartridge = m_bus.cartridge())
        cartridge->cpuClock();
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

void Nes::serialize(StateStream& state)
{
    m_cpu.serialize(state);
    m_ppu.serialize(state);
    m_apu.serialize(state);
    m_bus.serialize(state);
    if (Cartridge* cartridge = m_bus.cartridge())
        cartridge->serialize(state);
}

std::vector<uint8_t> Nes::saveState()
{
    std::vector<uint8_t> data(sizeof(StateHeader));
    StateStream stream(data);
    serialize(stream);

    StateHeader header;
    header.romChecksum = m_bus.cartridge() ? m_bus.cartridge()->romChecksum() : 0;
    header.size = static_cast<uint32_t>(data.size() - sizeof(header));
    header.checksum = fnv1a(data.data() + sizeof(header), header.size);
    std::memcpy(data.data(), &header, sizeof(header));
    return data;
}

bool Nes::loadState(const std::vector<uint8_t>& data, std::string& error)
{
    StateHeader header;
    const StateHeader expected;
    if (data.size() < sizeof(header))
    {
        error = "not a save state";
        return false;
    }
    std::memcpy(&header, data.data(), sizeof(header));
    if (std::memcmp(header.magic, expected.magic, sizeof(header.magic)) != 0)
        error = "not a save state";
    else if (m_bus.cartridge() && header.romChecksum != m_bus.cartridge()->romChecksum())
        error = "this save state is from another game";
    else if (header.version != expected.version || header.size != saveState().size() - sizeof(header))
        error = "this save state is from another version of the emulator";
    else if (header.size != data.size() - sizeof(header)
        || header.checksum != fnv1a(data.data() + sizeof(header), header.size))
        error = "this save state is damaged";
    else
    {
        StateStream stream(data.data() + sizeof(header), header.size);
        serialize(stream);
        return true;
    }
    return false;
}
