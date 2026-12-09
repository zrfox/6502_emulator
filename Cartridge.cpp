#include "Cartridge.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace
{
    // -----------------------------------------------------------------------
    // Mapper 0, NROM: no bank switching.
    //   $6000-$7FFF  8 KB PRG RAM (only some boards have it; harmless to always provide)
    //   $8000-$FFFF  16 KB PRG ROM mirrored twice (NROM-128) or 32 KB (NROM-256)
    //   PPU $0000-$1FFF  8 KB CHR ROM, or CHR RAM if the image has none
    // -----------------------------------------------------------------------
    class NromCartridge : public Cartridge
    {
    public:
        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address >= 0x8000)
                return m_prgRom[(address - 0x8000) % m_prgRom.size()];
            if (address >= 0x6000)
                return m_prgRam[(address - 0x6000) % m_prgRam.size()];
            return openBus;   // $4020-$5FFF: nothing there
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address >= 0x6000 && address < 0x8000)
                m_prgRam[(address - 0x6000) % m_prgRam.size()] = value;
            // writes to ROM are ignored
        }

        uint8_t ppuRead(uint16_t address) override
        {
            return m_chr[address % m_chr.size()];
        }

        void ppuWrite(uint16_t address, uint8_t value) override
        {
            if (m_chrIsRam)
                m_chr[address % m_chr.size()] = value;
        }
    };

    // NES 2.0 sizes: a 12-bit unit count, or (when the top nibble is $F) the exponent-multiplier form
    // 2^E * (2M + 1) bytes.
    size_t nes2RomSize(uint8_t lsb, uint8_t msbNibble, size_t unit)
    {
        if (msbNibble == 0x0F)
        {
            unsigned exponent = lsb >> 2;
            unsigned multiplier = (lsb & 0x03) * 2 + 1;
            return exponent >= 40 ? SIZE_MAX : (static_cast<size_t>(1) << exponent) * multiplier;
        }
        return ((static_cast<size_t>(msbNibble) << 8) | lsb) * unit;
    }
}

std::unique_ptr<Cartridge> Cartridge::fromINes(const uint8_t* data, size_t size, std::string& error)
{
    if (size < 16 || std::memcmp(data, "NES\x1A", 4) != 0)
    {
        error = "not an iNES file (missing \"NES<EOF>\" header)";
        return nullptr;
    }

    const uint8_t flags6 = data[6];
    const uint8_t flags7 = data[7];
    const bool isNes2 = (flags7 & 0x0C) == 0x08;

    size_t prgSize, chrSize;
    int mapper = flags6 >> 4;
    if (isNes2)
    {
        prgSize = nes2RomSize(data[4], data[9] & 0x0F, 16384);
        chrSize = nes2RomSize(data[5], data[9] >> 4, 8192);
        mapper |= (flags7 & 0xF0) | ((data[8] & 0x0F) << 8);
    }
    else
    {
        prgSize = static_cast<size_t>(data[4]) * 16384;
        chrSize = static_cast<size_t>(data[5]) * 8192;
        // Old dumping tools wrote junk (e.g. "DiskDude!") into bytes 7-15. If bytes 12-15 are not all
        // zero, the high mapper nibble in byte 7 cannot be trusted.
        bool tailIsClean = data[12] == 0 && data[13] == 0 && data[14] == 0 && data[15] == 0;
        if (tailIsClean)
            mapper |= flags7 & 0xF0;
    }

    const bool hasTrainer = (flags6 & 0x04) != 0;
    const size_t prgOffset = 16 + (hasTrainer ? 512 : 0);
    if (prgSize == 0)
    {
        error = "image has no PRG ROM";
        return nullptr;
    }
    if (prgSize > size || chrSize > size || prgOffset + prgSize + chrSize > size)
    {
        error = "image is truncated: header promises more PRG/CHR data than the file holds";
        return nullptr;
    }

    std::unique_ptr<Cartridge> cartridge;
    switch (mapper)
    {
    case 0: cartridge = std::make_unique<NromCartridge>(); break;
    default:
        error = "mapper " + std::to_string(mapper) + " is not supported yet";
        return nullptr;
    }

    cartridge->m_mapperNumber = mapper;
    cartridge->m_hasBattery = (flags6 & 0x02) != 0;
    cartridge->m_mirroring = (flags6 & 0x08) ? Mirroring::FourScreen
        : (flags6 & 0x01) ? Mirroring::Vertical
        : Mirroring::Horizontal;

    cartridge->m_prgRom.assign(data + prgOffset, data + prgOffset + prgSize);

    cartridge->m_prgRam.assign(8192, 0);
    if (hasTrainer)   // the 512-byte trainer belongs at $7000
        std::memcpy(&cartridge->m_prgRam[0x1000], data + 16, 512);

    if (chrSize > 0)
    {
        cartridge->m_chr.assign(data + prgOffset + prgSize, data + prgOffset + prgSize + chrSize);
    }
    else
    {
        size_t chrRamSize = 8192;
        if (isNes2 && (data[11] & 0x0F) != 0)
            chrRamSize = static_cast<size_t>(64) << (data[11] & 0x0F);
        cartridge->m_chr.assign(chrRamSize, 0);
        cartridge->m_chrIsRam = true;
    }

    return cartridge;
}

std::unique_ptr<Cartridge> Cartridge::fromFile(const std::string& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "could not open " + path;
        return nullptr;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return fromINes(bytes.data(), bytes.size(), error);
}
