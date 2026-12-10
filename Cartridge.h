#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// How the PPU's 2 KB of nametable RAM is arranged into its four logical nametables.
enum class Mirroring
{
    Horizontal,        // $2000 = $2400, $2800 = $2C00 (vertical scrolling games)
    Vertical,          // $2000 = $2800, $2400 = $2C00 (horizontal scrolling games)
    FourScreen,        // cartridge provides the extra 2 KB
    SingleScreenLow,   // all four map to the first 1 KB (set by some mappers)
    SingleScreenHigh,  // all four map to the second 1 KB
};

class StateStream;

// What the PPU is fetching for when it puts an address on its bus. None: the CPU moved the address, or
// rendering is off.
enum class PpuFetch : uint8_t { None, Background, Sprite };

// A game cartridge: PRG (program) ROM/RAM on the CPU bus and CHR (graphics) ROM/RAM on the PPU bus,
// plus the mapper hardware that decides which bank appears where. One subclass per mapper.
class Cartridge
{
public:
    virtual ~Cartridge() = default;

    // Parses an iNES / NES 2.0 image. Returns nullptr and explains why in `error` if the image is
    // malformed or uses a mapper that is not implemented yet.
    static std::unique_ptr<Cartridge> fromINes(const uint8_t* data, size_t size, std::string& error);
    static std::unique_ptr<Cartridge> fromFile(const std::string& path, std::string& error);

    // CPU side, $4020-$FFFF. `openBus` is what the data bus last held: returned for unmapped addresses.
    virtual uint8_t cpuRead(uint16_t address, uint8_t openBus) = 0;
    virtual void    cpuWrite(uint16_t address, uint8_t value) = 0;

    // PPU side, $0000-$1FFF (the pattern tables)
    virtual uint8_t ppuRead(uint16_t address) = 0;
    virtual void    ppuWrite(uint16_t address, uint8_t value) = 0;

    // The PPU put `address` ($0000-$3FFF) on its bus at time `dot` (PPU dots since power-on). Called for
    // every rendering fetch, for mappers that watch the bus.
    virtual void ppuBusAddress(uint16_t address, uint64_t dot, PpuFetch fetch = PpuFetch::None)
    {
        (void)address; (void)dot; (void)fetch;
    }

    // Nametables, $2000-$2FFF. `vram` is the console's nametable memory (4 KB, of which four-screen
    // boards use all). Mappers that bring their own nametables override these.
    virtual uint8_t nametableRead(uint16_t address, const uint8_t* vram) { return vram[nametableIndex(address)]; }
    virtual void    nametableWrite(uint16_t address, uint8_t value, uint8_t* vram) { vram[nametableIndex(address)] = value; }
    static uint16_t mirroredIndex(Mirroring mirroring, uint16_t address);

    // one CPU cycle passes, for mappers that count them
    virtual void cpuClock() {}

    // the CPU wrote PPUCTRL ($2000): MMC5 listens in for the sprite size
    virtual void ppuControlWrite(uint8_t value) { (void)value; }

    // true for as long as the cartridge holds the CPU's IRQ line
    virtual bool irq() const { return false; }

    // mappers that switch mirroring at run time override this
    virtual Mirroring mirroring() const { return m_mirroring; }

    // save states: everything that can change (not the ROMs)
    virtual void serialize(StateStream& state);

    // PRG RAM, which a battery keeps alive if hasBattery()
    std::vector<uint8_t>& prgRam() { return m_prgRam; }
    uint32_t romChecksum() const { return m_romChecksum; }

    int  mapperNumber() const { return m_mapperNumber; }
    bool hasBattery() const { return m_hasBattery; }
    size_t prgRomSize() const { return m_prgRom.size(); }
    size_t chrSize() const { return m_chr.size(); }
    bool chrIsRam() const { return m_chrIsRam; }

protected:
    // a byte of bank number `bank`, counted in banks of `bankSize` bytes (a power of two). Banks beyond
    // the end of the memory wrap around.
    uint8_t prg(size_t bank, size_t bankSize, uint16_t address) const
    {
        return m_prgRom[(bank * bankSize + (address & (bankSize - 1))) % m_prgRom.size()];
    }
    size_t  lastPrg(size_t bankSize) const { return m_prgRom.size() / bankSize - 1; }
    uint8_t chr(size_t bank, size_t bankSize, uint16_t address) const
    {
        return m_chr[(bank * bankSize + (address & (bankSize - 1))) % m_chr.size()];
    }
    void    writeChr(size_t bank, size_t bankSize, uint16_t address, uint8_t value)
    {
        if (m_chrIsRam)
            m_chr[(bank * bankSize + (address & (bankSize - 1))) % m_chr.size()] = value;
    }

    virtual uint16_t nametableIndex(uint16_t address) const { return mirroredIndex(mirroring(), address); }
    virtual size_t   prgRamSize() const { return 0x2000; }   // at least 8 KB

    std::vector<uint8_t> m_prgRom;
    std::vector<uint8_t> m_prgRam;    // $6000-$7FFF work / save RAM
    std::vector<uint8_t> m_chr;       // CHR ROM, or CHR RAM when the image has none
    bool      m_chrIsRam = false;
    bool      m_hasBattery = false;
    Mirroring m_mirroring = Mirroring::Horizontal;
    int       m_mapperNumber = 0;
    uint32_t  m_romChecksum = 0;
};
