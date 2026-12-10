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

    // -----------------------------------------------------------------------
    // Mapper 4, MMC3 (TxROM boards).
    //   $6000-$7FFF  8 KB PRG RAM, which can be switched off or write protected
    //   $8000-$FFFF  four 8 KB PRG banks: two switchable, the last two of the ROM otherwise
    //   PPU $0000-$1FFF  two 2 KB and four 1 KB CHR banks
    // Registers, by address range and whether the address is even or odd:
    //   $8000 bank select   $8001 bank data      $A000 mirroring      $A001 PRG RAM protect
    //   $C000 IRQ latch     $C001 IRQ reload     $E000 IRQ off + ack  $E001 IRQ on
    //
    // The IRQ counter counts rising edges of PPU address line A12. With the background in one pattern
    // table and the sprites in the other that is once per scanline, so games can split the screen.
    // -----------------------------------------------------------------------
    class Mmc3Cartridge : public Cartridge
    {
    public:
        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address >= 0x8000)
                return m_prgRom[prgOffset(address) % m_prgRom.size()];
            if (address >= 0x6000 && m_ramEnabled)
                return m_prgRam[address - 0x6000];
            return openBus;
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address < 0x8000)
            {
                if (address >= 0x6000 && m_ramEnabled && !m_ramProtected)
                    m_prgRam[address - 0x6000] = value;
                return;
            }
            switch (address & 0xE001)
            {
            case 0x8000: m_bankSelect = value; break;
            case 0x8001: m_banks[m_bankSelect & 7] = value; break;
            case 0xA000:
                if (m_mirroring != Mirroring::FourScreen)   // those boards don't connect it
                    m_mirroring = (value & 1) ? Mirroring::Horizontal : Mirroring::Vertical;
                break;
            case 0xA001:
                m_ramEnabled = (value & 0x80) != 0;
                m_ramProtected = (value & 0x40) != 0;
                break;
            case 0xC000: m_irqLatch = value; break;
            case 0xC001: m_irqCounter = 0; m_irqReload = true; break;
            case 0xE000: m_irqEnabled = false; m_irq = false; break;
            case 0xE001: m_irqEnabled = true; break;
            }
        }

        uint8_t ppuRead(uint16_t address) override
        {
            return m_chr[chrOffset(address) % m_chr.size()];
        }

        void ppuWrite(uint16_t address, uint8_t value) override
        {
            if (m_chrIsRam)
                m_chr[chrOffset(address) % m_chr.size()] = value;
        }

        // A12 only counts as having risen if it was low for a while before (3 CPU cycles). That leaves
        // out the short dips for the nametable reads between two pattern reads.
        void ppuBusAddress(uint16_t address, uint64_t dot) override
        {
            const bool a12 = (address & 0x1000) != 0;
            if (a12 && !m_a12 && dot - m_a12LowSince >= 10)
                clockIrqCounter();
            else if (!a12 && m_a12)
                m_a12LowSince = dot;
            m_a12 = a12;
        }

        bool irq() const override { return m_irq; }

    private:
        size_t prgOffset(uint16_t address) const
        {
            const size_t bankCount = m_prgRom.size() / 0x2000;
            int slot = (address - 0x8000) / 0x2000;
            if ((m_bankSelect & 0x40) && !(slot & 1))   // PRG mode 1 swaps $8000 and $C000
                slot ^= 2;
            const size_t bank = slot == 0 ? m_banks[6] & 0x3F
                : slot == 1 ? m_banks[7] & 0x3F
                : bankCount - (slot == 2 ? 2 : 1);
            return bank * 0x2000 + (address & 0x1FFF);
        }

        size_t chrOffset(uint16_t address) const
        {
            if (m_bankSelect & 0x80)                    // CHR mode 1 swaps the two pattern tables
                address ^= 0x1000;
            const int slot = (address >> 10) & 7;
            const size_t bank = slot < 4 ? (m_banks[slot / 2] & 0xFE) + (slot & 1) : m_banks[slot - 2];
            return bank * 0x400 + (address & 0x3FF);
        }

        void clockIrqCounter()
        {
            if (m_irqCounter == 0 || m_irqReload)
                m_irqCounter = m_irqLatch;
            else
                m_irqCounter--;
            m_irqReload = false;
            if (m_irqCounter == 0 && m_irqEnabled)
                m_irq = true;
        }

        uint8_t m_bankSelect = 0;
        uint8_t m_banks[8] = { 0, 2, 4, 5, 6, 7, 0, 1 };
        bool    m_ramEnabled = true, m_ramProtected = false;

        uint8_t  m_irqLatch = 0, m_irqCounter = 0;
        bool     m_irqReload = false, m_irqEnabled = false, m_irq = false;
        bool     m_a12 = false;
        uint64_t m_a12LowSince = 0;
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
    case 4:
        if (prgSize % 0x2000 != 0 || prgSize < 0x4000)
        {
            error = "mapper 4 needs PRG ROM in 8 KB banks";
            return nullptr;
        }
        cartridge = std::make_unique<Mmc3Cartridge>();
        break;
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
