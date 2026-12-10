#include "Mappers.h"

#include "State.h"

namespace
{
    // -----------------------------------------------------------------------
    // Mapper 0, NROM: no bank switching. Also the base of the boards that only switch whole banks.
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
                return readRom(address);
            if (address >= 0x6000)
                return m_prgRam[address - 0x6000];
            return openBus;   // $4020-$5FFF: nothing there
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address >= 0x8000)
                writeRegister(address, value);
            else if (address >= 0x6000)
                m_prgRam[address - 0x6000] = value;
        }

        uint8_t ppuRead(uint16_t address) override { return chr(m_chrBank, 0x2000, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(m_chrBank, 0x2000, address, value); }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_prgBank, m_chrBank);
        }

    protected:
        virtual uint8_t readRom(uint16_t address) { return prg(m_prgBank, 0x8000, address); }
        virtual void    writeRegister(uint16_t, uint8_t) {}   // ROM ignores writes

        uint8_t m_prgBank = 0, m_chrBank = 0;
    };

    // Mapper 2, UxROM: 16 KB at $8000, the last 16 KB fixed at $C000
    class UxromCartridge : public NromCartridge
    {
    protected:
        uint8_t readRom(uint16_t address) override
        {
            return prg(address < 0xC000 ? m_prgBank : lastPrg(0x4000), 0x4000, address);
        }
        void writeRegister(uint16_t, uint8_t value) override { m_prgBank = value; }
    };

    // Mapper 71, Camerica: like UxROM, but the register is at $C000. Fire Hawk also picks a nametable.
    class CamericaCartridge : public UxromCartridge
    {
    protected:
        void writeRegister(uint16_t address, uint8_t value) override
        {
            if (address >= 0xC000)
                m_prgBank = value;
            else if (address >= 0x9000 && address < 0xA000)
                m_mirroring = (value & 0x10) ? Mirroring::SingleScreenHigh : Mirroring::SingleScreenLow;
        }
    };

    // Mapper 3, CNROM: 8 KB CHR banks
    class CnromCartridge : public NromCartridge
    {
    protected:
        void writeRegister(uint16_t, uint8_t value) override { m_chrBank = value; }
    };

    // Mapper 7, AxROM: 32 KB PRG banks and a choice of nametable
    class AxromCartridge : public NromCartridge
    {
    protected:
        void writeRegister(uint16_t, uint8_t value) override
        {
            m_prgBank = value & 0x0F;
            m_mirroring = (value & 0x10) ? Mirroring::SingleScreenHigh : Mirroring::SingleScreenLow;
        }
    };

    // Mapper 11, Color Dreams: 32 KB PRG and 8 KB CHR banks in one register
    class ColorDreamsCartridge : public NromCartridge
    {
    protected:
        void writeRegister(uint16_t, uint8_t value) override { m_prgBank = value & 0x03; m_chrBank = value >> 4; }
    };

    // Mapper 66, GxROM: the same with the fields the other way round
    class GxromCartridge : public NromCartridge
    {
    protected:
        void writeRegister(uint16_t, uint8_t value) override { m_prgBank = (value >> 4) & 0x03; m_chrBank = value & 0x03; }
    };

    // Mapper 34, BNROM: 32 KB PRG banks
    class BnromCartridge : public NromCartridge
    {
    protected:
        void writeRegister(uint16_t, uint8_t value) override { m_prgBank = value; }
    };

    // Mapper 34 again, NINA-001: 32 KB PRG and two 4 KB CHR banks, with registers on top of PRG RAM
    class NinaCartridge : public NromCartridge
    {
    public:
        void cpuWrite(uint16_t address, uint8_t value) override
        {
            NromCartridge::cpuWrite(address, value);
            if (address == 0x7FFD)
                m_prgBank = value & 0x01;
            else if (address == 0x7FFE || address == 0x7FFF)
                m_chrBanks[address - 0x7FFE] = value & 0x0F;
        }
        uint8_t ppuRead(uint16_t address) override { return chr(m_chrBanks[address >> 12], 0x1000, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(m_chrBanks[address >> 12], 0x1000, address, value); }
        void    serialize(StateStream& state) override { NromCartridge::serialize(state); state(m_chrBanks); }

    private:
        uint8_t m_chrBanks[2] = { 0, 1 };
    };

    // -----------------------------------------------------------------------
    // Mapper 1, MMC1 (SxROM boards). Registers are written one bit at a time through a shift register;
    // the 5th write goes to the register its address picks:
    //   $8000 control (mirroring, PRG and CHR mode)   $A000, $C000 CHR banks   $E000 PRG bank, RAM off
    // Boards with CHR RAM use the spare CHR bits for more PRG ROM (512 KB) and PRG RAM (32 KB).
    // -----------------------------------------------------------------------
    class Mmc1Cartridge : public Cartridge
    {
    public:
        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address >= 0x8000)
                return prg(prgBank(address), 0x4000, address);
            if (address >= 0x6000 && !(m_prg & 0x10))
                return m_prgRam[ramOffset(address)];
            return openBus;
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address < 0x8000)
            {
                if (address >= 0x6000 && !(m_prg & 0x10))
                    m_prgRam[ramOffset(address)] = value;
                return;
            }

            // Read-modify-write instructions write twice in a row; the chip ignores the second write
            const bool tooSoon = m_cyclesSinceWrite < 2;
            m_cyclesSinceWrite = 0;
            if (tooSoon)
                return;

            if (value & 0x80)
            {
                m_shift = 0;
                m_shiftCount = 0;
                m_control |= 0x0C;
                return;
            }
            m_shift |= (value & 1) << m_shiftCount;
            if (++m_shiftCount < 5)
                return;
            switch ((address >> 13) & 3)
            {
            case 0: m_control = m_shift; break;
            case 1: m_chrBanks[0] = m_shift; break;
            case 2: m_chrBanks[1] = m_shift; break;
            case 3: m_prg = m_shift; break;
            }
            m_shift = 0;
            m_shiftCount = 0;
        }

        void cpuClock() override
        {
            if (m_cyclesSinceWrite < 2)
                m_cyclesSinceWrite++;
        }

        uint8_t ppuRead(uint16_t address) override { return chr(chrBank(address), 0x1000, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(chrBank(address), 0x1000, address, value); }

        Mirroring mirroring() const override
        {
            static const Mirroring modes[4] = { Mirroring::SingleScreenLow, Mirroring::SingleScreenHigh,
                Mirroring::Vertical, Mirroring::Horizontal };
            return modes[m_control & 3];
        }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_shift, m_shiftCount, m_control, m_chrBanks, m_prg, m_cyclesSinceWrite);
        }

    protected:
        size_t prgRamSize() const override { return m_chrIsRam ? 0x8000 : 0x2000; }

    private:
        size_t prgBank(uint16_t address) const
        {
            const size_t outer = m_prgRom.size() > 0x40000 ? m_chrBanks[0] & 0x10 : 0;   // which 256 KB
            const size_t bank = m_prg & 0x0F;
            const bool high = address >= 0xC000;
            switch ((m_control >> 2) & 3)
            {
            case 2:  return outer | (high ? bank : 0);
            case 3:  return outer | (high ? 0x0F : bank);
            default: return outer | (bank & 0x0E) | (high ? 1 : 0);
            }
        }

        size_t chrBank(uint16_t address) const
        {
            const int table = (address >> 12) & 1;
            return (m_control & 0x10) ? m_chrBanks[table] : (m_chrBanks[0] & 0x1E) | table;
        }

        size_t ramOffset(uint16_t address) const
        {
            const size_t bank = m_chrIsRam ? (m_chrBanks[0] >> 2) & 3 : 0;
            return (bank * 0x2000 + (address & 0x1FFF)) % m_prgRam.size();
        }

        uint8_t m_shift = 0, m_shiftCount = 0;
        uint8_t m_control = 0x0C;   // last bank fixed at $C000
        uint8_t m_chrBanks[2] = {};
        uint8_t m_prg = 0;
        uint8_t m_cyclesSinceWrite = 2;
    };

    // -----------------------------------------------------------------------
    // Mappers 9 and 10, MMC2 and MMC4: each pattern table has two 4 KB banks, and the PPU itself switches
    // between them by fetching tile $FD or $FE.
    // -----------------------------------------------------------------------
    class Mmc2Cartridge : public Cartridge
    {
    public:
        explicit Mmc2Cartridge(bool mmc4) : m_mmc4(mmc4) {}

        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address < 0x6000)
                return openBus;
            if (address < 0x8000)
                return m_prgRam[address - 0x6000];
            if (m_mmc4)   // 16 KB + last 16 KB
                return prg(address < 0xC000 ? m_prgBank : lastPrg(0x4000), 0x4000, address);
            // 8 KB + last 24 KB
            return prg(address < 0xA000 ? m_prgBank : lastPrg(0x2000) - (0xFFFF - address) / 0x2000, 0x2000, address);
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address < 0x6000)
                return;
            switch (address >> 12)
            {
            case 0x6: case 0x7: m_prgRam[address - 0x6000] = value; break;
            case 0xA: m_prgBank = value & 0x0F; break;
            case 0xB: case 0xC: case 0xD: case 0xE: m_chrBanks[(address >> 12) - 0xB] = value & 0x1F; break;
            case 0xF: m_mirroring = (value & 1) ? Mirroring::Horizontal : Mirroring::Vertical; break;
            default: break;
            }
        }

        uint8_t ppuRead(uint16_t address) override
        {
            const int table = (address >> 12) & 1;
            const uint8_t value = chr(chrBank(address), 0x1000, address);
            // The switch takes effect after this fetch. MMC2's left table only reacts to the tile's first row.
            const int tile = address & (table == 0 && !m_mmc4 ? 0x0FFF : 0x0FF8);
            if (tile == 0x0FD8)
                m_latch[table] = 0;
            else if (tile == 0x0FE8)
                m_latch[table] = 1;
            return value;
        }
        void ppuWrite(uint16_t address, uint8_t value) override { writeChr(chrBank(address), 0x1000, address, value); }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_prgBank, m_chrBanks, m_latch);
        }

    private:
        size_t chrBank(uint16_t address) const
        {
            const int table = (address >> 12) & 1;
            return m_chrBanks[table * 2 + m_latch[table]];
        }

        const bool m_mmc4;
        uint8_t m_prgBank = 0;
        uint8_t m_chrBanks[4] = {};        // left $FD, left $FE, right $FD, right $FE
        uint8_t m_latch[2] = { 1, 1 };     // 0 = $FD, 1 = $FE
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
                return prg(prgBank(address), 0x2000, address);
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

        uint8_t ppuRead(uint16_t address) override { return chr(chrBank(address), 0x400, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(chrBank(address), 0x400, address, value); }

        // A12 only counts as having risen if it was low for a while before (3 CPU cycles). That leaves
        // out the short dips for the nametable reads between two pattern reads.
        void ppuBusAddress(uint16_t address, uint64_t dot, PpuFetch) override
        {
            const bool a12 = (address & 0x1000) != 0;
            if (a12 && !m_a12 && dot - m_a12LowSince >= 10)
                clockIrqCounter();
            else if (!a12 && m_a12)
                m_a12LowSince = dot;
            m_a12 = a12;
        }

        bool irq() const override { return m_irq; }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_bankSelect, m_banks, m_ramEnabled, m_ramProtected);
            state(m_irqLatch, m_irqCounter, m_irqReload, m_irqEnabled, m_irq, m_a12, m_a12LowSince);
        }

    protected:
        size_t prgBank(uint16_t address) const
        {
            int slot = (address - 0x8000) / 0x2000;
            if ((m_bankSelect & 0x40) && !(slot & 1))   // PRG mode 1 swaps $8000 and $C000
                slot ^= 2;
            return slot == 0 ? m_banks[6] & 0x3F
                : slot == 1 ? m_banks[7] & 0x3F
                : lastPrg(0x2000) - (slot == 2 ? 1 : 0);
        }

        size_t chrBank(uint16_t address) const
        {
            if (m_bankSelect & 0x80)                    // CHR mode 1 swaps the two pattern tables
                address ^= 0x1000;
            const int slot = (address >> 10) & 7;
            return slot < 4 ? (m_banks[slot / 2] & 0xFE) + (slot & 1) : m_banks[slot - 2];
        }

    private:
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

    // Mapper 118, TxSROM: MMC3 where the top CHR bank bit picks the nametable instead
    class TxsromCartridge : public Mmc3Cartridge
    {
    public:
        uint8_t ppuRead(uint16_t address) override { return chr(chrBank(address) & 0x7F, 0x400, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(chrBank(address) & 0x7F, 0x400, address, value); }

    protected:
        uint16_t nametableIndex(uint16_t address) const override
        {
            const size_t bank = chrBank(address & 0x0FFF);   // the nametables follow the left pattern table
            return static_cast<uint16_t>(((bank & 0x80) ? 0x400 : 0) | (address & 0x3FF));
        }
    };

    // Mapper 119, TQROM: MMC3 with both CHR ROM and 8 KB of CHR RAM, chosen by bank bit 6
    class TqromCartridge : public Mmc3Cartridge
    {
    public:
        uint8_t ppuRead(uint16_t address) override
        {
            const size_t bank = chrBank(address);
            return (bank & 0x40) ? m_chrRam[ramOffset(bank, address)] : chr(bank & 0x3F, 0x400, address);
        }
        void ppuWrite(uint16_t address, uint8_t value) override
        {
            const size_t bank = chrBank(address);
            if (bank & 0x40)
                m_chrRam[ramOffset(bank, address)] = value;
        }
        void serialize(StateStream& state) override { Mmc3Cartridge::serialize(state); state(m_chrRam); }

    private:
        static size_t ramOffset(size_t bank, uint16_t address) { return (bank & 7) * 0x400 + (address & 0x3FF); }
        uint8_t m_chrRam[0x2000] = {};
    };

    // Mapper 206, DxROM: MMC3's predecessor, with only the bank registers and no modes or IRQ
    class DxromCartridge : public Mmc3Cartridge
    {
    public:
        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address >= 0x8000 && address < 0xA000)
                Mmc3Cartridge::cpuWrite(address, (address & 1) ? value & 0x3F : value & 0x07);
        }
    };

    // -----------------------------------------------------------------------
    // Mapper 5, MMC5 (ExROM boards). Not modelled: the extra sound channels and the vertical split mode.
    //   $5100-$5107  PRG and CHR bank sizes, RAM protection, extra RAM mode, nametable layout, fill tile
    //   $5113-$5117  PRG banks (RAM or ROM)   $5120-$5130  CHR banks, one set for sprites, one for background
    //   $5203-$5204  scanline IRQ             $5205-$5206  multiplier      $5C00-$5FFF  1 KB extra RAM
    // -----------------------------------------------------------------------
    class Mmc5Cartridge : public Cartridge
    {
    public:
        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address >= 0x6000)
            {
                const PrgSlot slot = prgSlot(address);
                return slot.ram ? m_prgRam[ramOffset(slot.bank, address)] : prg(slot.bank, 0x2000, address);
            }
            if (address >= 0x5C00)
                return m_extraMode >= 2 ? m_extraRam[address - 0x5C00] : openBus;
            switch (address)
            {
            case 0x5204:
            {
                const uint8_t status = static_cast<uint8_t>((m_irqPending ? 0x80 : 0) | (m_inFrame ? 0x40 : 0));
                m_irqPending = false;
                return status;
            }
            case 0x5205: return static_cast<uint8_t>(m_factors[0] * m_factors[1]);
            case 0x5206: return static_cast<uint8_t>((m_factors[0] * m_factors[1]) >> 8);
            default:     return openBus;
            }
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address >= 0x6000)
            {
                const PrgSlot slot = prgSlot(address);
                if (slot.ram && m_protect[0] == 2 && m_protect[1] == 1)
                    m_prgRam[ramOffset(slot.bank, address)] = value;
            }
            else if (address >= 0x5C00)
            {
                if (m_extraMode != 3)
                    m_extraRam[address - 0x5C00] = value;
            }
            else if (address >= 0x5113 && address <= 0x5117)
            {
                m_prgBanks[address - 0x5113] = value;
            }
            else if (address >= 0x5120 && address <= 0x512B)
            {
                m_chrBanks[address - 0x5120] = static_cast<uint16_t>(value | (m_chrHigh << 8));
                m_backgroundSetLast = address >= 0x5128;
            }
            else switch (address)
            {
            case 0x5100: m_prgMode = value & 3; break;
            case 0x5101: m_chrMode = value & 3; break;
            case 0x5102: case 0x5103: m_protect[address - 0x5102] = value & 3; break;
            case 0x5104: m_extraMode = value & 3; break;
            case 0x5105: m_nametables = value; break;
            case 0x5106: m_fillTile = value; break;
            case 0x5107: m_fillAttribute = static_cast<uint8_t>((value & 3) * 0x55); break;
            case 0x5130: m_chrHigh = value & 3; break;
            case 0x5203: m_irqLine = value; break;
            case 0x5204: m_irqEnabled = (value & 0x80) != 0; break;
            case 0x5205: case 0x5206: m_factors[address - 0x5205] = value; break;
            default: break;
            }
        }

        // The chip finds the scanlines by itself: the PPU reads the same nametable byte three times in a
        // row only around the start of a line. It knows the frame is over when the PPU stops reading.
        void ppuBusAddress(uint16_t address, uint64_t, PpuFetch fetch) override
        {
            m_fetch = fetch;
            if (fetch == PpuFetch::None)
                return;
            m_idleCycles = 0;
            if (address >= 0x2000 && address == m_lastAddress)
            {
                if (++m_repeats == 2)
                    startScanline();
            }
            else
            {
                m_repeats = 0;
            }
            m_lastAddress = address;
        }

        void cpuClock() override
        {
            if (m_idleCycles < 4 && ++m_idleCycles == 4)
            {
                m_inFrame = false;
                m_lastAddress = 0;
                m_repeats = 0;
            }
        }

        void ppuControlWrite(uint8_t value) override { m_tallSprites = (value & 0x20) != 0; }

        bool irq() const override { return m_irqPending && m_irqEnabled; }

        uint8_t ppuRead(uint16_t address) override
        {
            if (extendedAttributes())
                return chr((m_extraByte & 0x3F) | (m_chrHigh << 6), 0x1000, address);
            return chr(chrBank(address), 0x400, address);
        }
        void ppuWrite(uint16_t address, uint8_t value) override { writeChr(chrBank(address), 0x400, address, value); }

        uint8_t nametableRead(uint16_t address, const uint8_t* vram) override
        {
            const uint16_t offset = address & 0x3FF;
            const bool attribute = offset >= 0x3C0;
            if (extendedAttributes())   // every tile has its own palette and CHR bank, from the extra RAM
            {
                if (attribute)
                    return static_cast<uint8_t>((m_extraByte >> 6) * 0x55);
                m_extraByte = m_extraRam[offset];
            }
            const int from = source(address);
            if (from == 2)
                return m_extraMode < 2 ? m_extraRam[offset] : 0;
            if (from == 3)
                return attribute ? m_fillAttribute : m_fillTile;
            return vram[from * 0x400 + offset];
        }
        void nametableWrite(uint16_t address, uint8_t value, uint8_t* vram) override
        {
            const int from = source(address);
            if (from < 2)
                vram[from * 0x400 + (address & 0x3FF)] = value;
            else if (from == 2 && m_extraMode < 2)
                m_extraRam[address & 0x3FF] = value;
        }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_prgMode, m_chrMode, m_protect, m_extraMode, m_nametables, m_fillTile, m_fillAttribute);
            state(m_prgBanks, m_chrBanks, m_chrHigh, m_backgroundSetLast, m_tallSprites, m_extraRam, m_extraByte);
            state(m_irqLine, m_scanline, m_irqEnabled, m_irqPending, m_inFrame);
            state(m_fetch, m_lastAddress, m_repeats, m_idleCycles, m_factors);
        }

    protected:
        size_t prgRamSize() const override { return 0x10000; }

    private:
        struct PrgSlot { bool ram; size_t bank; };   // bank in 8 KB units

        PrgSlot prgSlot(uint16_t address) const
        {
            if (address < 0x8000)
                return { true, static_cast<size_t>(m_prgBanks[0] & 0x07) };
            const int slot = (address - 0x8000) / 0x2000;
            int reg = 4, size = 4;   // the register is $5113 + reg, and covers `size` 8 KB slots
            if (m_prgMode == 1)
            {
                reg = slot < 2 ? 2 : 4;
                size = 2;
            }
            else if (m_prgMode == 2)
            {
                reg = slot < 2 ? 2 : slot + 1;
                size = slot < 2 ? 2 : 1;
            }
            else if (m_prgMode == 3)
            {
                reg = slot + 1;
                size = 1;
            }
            const uint8_t value = m_prgBanks[reg];
            const int bank = (value & 0x7F & ~(size - 1)) | (slot & (size - 1));
            return { reg != 4 && !(value & 0x80), static_cast<size_t>(bank) };   // $5117 is always ROM
        }

        size_t ramOffset(size_t bank, uint16_t address) const
        {
            return (bank & 0x07) * 0x2000 + (address & 0x1FFF);
        }

        // in 1 KB units
        size_t chrBank(uint16_t address) const
        {
            const int slot = (address >> 10) & 7;
            const int size = 8 >> m_chrMode;   // KB per bank
            // with 8x16 sprites the background has its own banks, 4 KB used for both pattern tables
            const bool background = m_tallSprites
                && (m_fetch == PpuFetch::Background || (m_fetch == PpuFetch::None && m_backgroundSetLast));
            const int reg = background ? 8 + ((slot | (size - 1)) & 3) : slot | (size - 1);
            return static_cast<size_t>(m_chrBanks[reg] * size + (slot & (size - 1)));
        }

        void startScanline()
        {
            if (!m_inFrame)
            {
                m_inFrame = true;
                m_scanline = 0;
                m_irqPending = false;
            }
            else if (++m_scanline == m_irqLine)
            {
                m_irqPending = true;
            }
        }

        bool extendedAttributes() const { return m_extraMode == 1 && m_fetch == PpuFetch::Background; }
        // where a nametable comes from: 0, 1 = console memory, 2 = extra RAM, 3 = one tile everywhere
        int  source(uint16_t address) const { return (m_nametables >> (((address >> 10) & 3) * 2)) & 3; }

        uint8_t  m_prgMode = 3, m_chrMode = 3, m_protect[2] = {}, m_extraMode = 0;
        uint8_t  m_nametables = 0, m_fillTile = 0, m_fillAttribute = 0;
        uint8_t  m_prgBanks[5] = { 0, 0, 0, 0, 0xFF };
        uint16_t m_chrBanks[12] = {};
        uint8_t  m_chrHigh = 0;
        bool     m_backgroundSetLast = false, m_tallSprites = false;
        uint8_t  m_extraRam[0x400] = {}, m_extraByte = 0;

        uint8_t  m_irqLine = 0, m_scanline = 0;
        bool     m_irqEnabled = false, m_irqPending = false, m_inFrame = false;
        PpuFetch m_fetch = PpuFetch::None;
        uint16_t m_lastAddress = 0;
        uint8_t  m_repeats = 0, m_idleCycles = 4;
        uint8_t  m_factors[2] = { 0xFF, 0xFF };
    };

    // -----------------------------------------------------------------------
    // Mapper 69, Sunsoft FME-7: 8 KB PRG and 1 KB CHR banks, and an IRQ counter that counts CPU cycles.
    // Not modelled: the sound channels of the 5B version of the chip (Gimmick!).
    // -----------------------------------------------------------------------
    class Fme7Cartridge : public Cartridge
    {
    public:
        uint8_t cpuRead(uint16_t address, uint8_t openBus) override
        {
            if (address >= 0xE000)
                return prg(lastPrg(0x2000), 0x2000, address);
            if (address >= 0x8000)
                return prg(m_prgBanks[(address - 0x6000) / 0x2000] & 0x3F, 0x2000, address);
            if (address < 0x6000)
                return openBus;
            if (!(m_prgBanks[0] & 0x40))
                return prg(m_prgBanks[0] & 0x3F, 0x2000, address);
            return (m_prgBanks[0] & 0x80) ? m_prgRam[address - 0x6000] : openBus;
        }

        void cpuWrite(uint16_t address, uint8_t value) override
        {
            if (address >= 0xC000 || address < 0x6000)
                return;
            if (address < 0x8000)
            {
                if ((m_prgBanks[0] & 0xC0) == 0xC0)
                    m_prgRam[address - 0x6000] = value;
                return;
            }
            if (address < 0xA000)
            {
                m_command = value & 0x0F;
                return;
            }
            static const Mirroring modes[4] = { Mirroring::Vertical, Mirroring::Horizontal,
                Mirroring::SingleScreenLow, Mirroring::SingleScreenHigh };
            switch (m_command)
            {
            case 0x8: case 0x9: case 0xA: case 0xB: m_prgBanks[m_command - 8] = value; break;
            case 0xC: m_mirroring = modes[value & 3]; break;
            case 0xD: m_irqControl = value; m_irq = false; break;
            case 0xE: m_irqCounter = static_cast<uint16_t>((m_irqCounter & 0xFF00) | value); break;
            case 0xF: m_irqCounter = static_cast<uint16_t>((m_irqCounter & 0x00FF) | (value << 8)); break;
            default:  m_chrBanks[m_command] = value; break;
            }
        }

        void cpuClock() override
        {
            if ((m_irqControl & 0x80) && m_irqCounter-- == 0 && (m_irqControl & 0x01))
                m_irq = true;
        }

        bool irq() const override { return m_irq; }

        uint8_t ppuRead(uint16_t address) override { return chr(m_chrBanks[address >> 10], 0x400, address); }
        void    ppuWrite(uint16_t address, uint8_t value) override { writeChr(m_chrBanks[address >> 10], 0x400, address, value); }

        void serialize(StateStream& state) override
        {
            Cartridge::serialize(state);
            state(m_command, m_prgBanks, m_chrBanks, m_irqControl, m_irqCounter, m_irq);
        }

    private:
        uint8_t  m_command = 0;
        uint8_t  m_prgBanks[4] = {};   // at $6000 (with RAM bits), $8000, $A000, $C000
        uint8_t  m_chrBanks[8] = {};
        uint8_t  m_irqControl = 0;
        uint16_t m_irqCounter = 0;
        bool     m_irq = false;
    };
}

std::unique_ptr<Cartridge> createMapper(int number, size_t chrRomSize)
{
    switch (number)
    {
    case 0:   return std::make_unique<NromCartridge>();
    case 1:   return std::make_unique<Mmc1Cartridge>();
    case 2:   return std::make_unique<UxromCartridge>();
    case 3:   return std::make_unique<CnromCartridge>();
    case 4:   return std::make_unique<Mmc3Cartridge>();
    case 5:   return std::make_unique<Mmc5Cartridge>();
    case 7:   return std::make_unique<AxromCartridge>();
    case 9:   return std::make_unique<Mmc2Cartridge>(false);
    case 10:  return std::make_unique<Mmc2Cartridge>(true);
    case 11:  return std::make_unique<ColorDreamsCartridge>();
    case 34:
        if (chrRomSize > 0x2000)
            return std::make_unique<NinaCartridge>();
        return std::make_unique<BnromCartridge>();
    case 66:  return std::make_unique<GxromCartridge>();
    case 69:  return std::make_unique<Fme7Cartridge>();
    case 71:  return std::make_unique<CamericaCartridge>();
    case 118: return std::make_unique<TxsromCartridge>();
    case 119: return std::make_unique<TqromCartridge>();
    case 206: return std::make_unique<DxromCartridge>();
    default:  return nullptr;
    }
}
