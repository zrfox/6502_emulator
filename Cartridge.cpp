#include "Cartridge.h"
#include "Mappers.h"
#include "State.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace
{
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

    if (prgSize % 0x2000 != 0 || prgSize < 0x4000 || chrSize % 0x400 != 0)
    {
        error = "PRG or CHR ROM size doesn't fit the NES's banks";
        return nullptr;
    }

    std::unique_ptr<Cartridge> cartridge = createMapper(mapper, chrSize);
    if (!cartridge)
    {
        error = "mapper " + std::to_string(mapper) + " is not supported";
        return nullptr;
    }

    cartridge->m_mapperNumber = mapper;
    cartridge->m_hasBattery = (flags6 & 0x02) != 0;
    cartridge->m_mirroring = (flags6 & 0x08) ? Mirroring::FourScreen
        : (flags6 & 0x01) ? Mirroring::Vertical
        : Mirroring::Horizontal;

    cartridge->m_prgRom.assign(data + prgOffset, data + prgOffset + prgSize);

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

    cartridge->m_prgRam.assign(cartridge->prgRamSize(), 0);
    if (hasTrainer)   // the 512-byte trainer belongs at $7000
        std::memcpy(&cartridge->m_prgRam[0x1000], data + 16, 512);

    cartridge->m_romChecksum = fnv1a(data + prgOffset, prgSize + chrSize) + static_cast<uint32_t>(mapper);

    return cartridge;
}

// $2000-$2FFF: four 1 KB nametables, folded onto the console's 2 KB
uint16_t Cartridge::mirroredIndex(Mirroring mirroring, uint16_t address)
{
    const int table = (address >> 10) & 3;
    int bank = 0;
    switch (mirroring)
    {
    case Mirroring::Horizontal:       bank = table >> 1; break;
    case Mirroring::Vertical:         bank = table & 1;  break;
    case Mirroring::SingleScreenLow:  bank = 0;          break;
    case Mirroring::SingleScreenHigh: bank = 1;          break;
    case Mirroring::FourScreen:       bank = table;      break;
    }
    return static_cast<uint16_t>(bank * 0x400 + (address & 0x3FF));
}

void Cartridge::serialize(StateStream& state)
{
    state(m_mirroring, m_prgRam);
    if (m_chrIsRam)
        state(m_chr);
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
