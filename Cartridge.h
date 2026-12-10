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
    virtual void ppuBusAddress(uint16_t address, uint64_t dot) { (void)address; (void)dot; }

    // true for as long as the cartridge holds the CPU's IRQ line
    virtual bool irq() const { return false; }

    // mappers that switch mirroring at run time override this
    virtual Mirroring mirroring() const { return m_mirroring; }

    int  mapperNumber() const { return m_mapperNumber; }
    bool hasBattery() const { return m_hasBattery; }
    size_t prgRomSize() const { return m_prgRom.size(); }
    size_t chrSize() const { return m_chr.size(); }
    bool chrIsRam() const { return m_chrIsRam; }

protected:
    std::vector<uint8_t> m_prgRom;
    std::vector<uint8_t> m_prgRam;    // $6000-$7FFF work / save RAM
    std::vector<uint8_t> m_chr;       // CHR ROM, or CHR RAM when the image has none
    bool      m_chrIsRam = false;
    bool      m_hasBattery = false;
    Mirroring m_mirroring = Mirroring::Horizontal;
    int       m_mapperNumber = 0;
};
