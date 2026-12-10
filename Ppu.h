#pragma once
#include <cstdint>

#include "Cartridge.h"
#include "State.h"

// The NES picture processing unit (Ricoh 2C02, NTSC).
//
// clock() advances one PPU dot. A frame is 262 scanlines of 341 dots:
//   0-239   visible        240 post-render (idle)
//   241-260 vertical blank (vblank flag + NMI at scanline 241, dot 1)
//   261     pre-render     (flags cleared at dot 1; on odd frames with rendering on, dot 340 is skipped)
// There are 3 PPU dots per CPU cycle.
//
// Background uses the usual internal scroll registers ("loopy" v / t / x / w):
//   v, t = 0yyy NNYY YYYX XXXX  (fine Y, nametable, coarse Y, coarse X)
//
// Not modelled yet: the power-up warm-up period where register writes are ignored, $2002 / NMI
// race conditions on the exact dot vblank starts, the sprite-overflow hardware bug, $2004 reads
// during rendering, $2007 access during rendering, colour emphasis in the RGB output, and
// open-bus decay.
class Ppu
{
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 240;

    void connectCartridge(Cartridge* cartridge) { m_cartridge = cartridge; }
    void reset();

    // CPU side: registers $2000-$2007 (`reg` = address & 7)
    uint8_t cpuRead(uint8_t reg);
    void    cpuWrite(uint8_t reg, uint8_t value);

    // one PPU dot
    void clock();

    // true once per NMI (rising edge of "vblank AND NMI enabled"), then cleared
    bool takeNmi();
    // true once each time a frame has been completed (at the start of vblank), then cleared
    bool takeFrameComplete();

    // 256x240 colour indices into the NES master palette (0-63), row by row
    const uint8_t* frame() const { return m_frame; }
    // the NES master palette as 0xRRGGBB
    static const uint32_t* masterPalette();

    int      scanline() const { return m_scanline; }
    int      dot() const { return m_dot; }
    uint64_t frameCount() const { return m_frameCount; }

    // Light gun: is there a bright spot around this pixel that the beam has only just drawn?
    bool lightAt(int x, int y) const;

    void serialize(StateStream& state);

    // debugging / tests: PPU address space and OAM without register side effects
    uint8_t peek(uint16_t address) { return ppuRead(address); }
    uint8_t oam(uint8_t index) const { return m_oam[index]; }
    uint16_t vramAddress() const { return m_v; }
    uint16_t tempAddress() const { return m_t; }
    uint8_t  fineX() const { return m_fineX; }

private:
    // PPU address space: $0000-$1FFF cartridge CHR, $2000-$3EFF nametables, $3F00-$3FFF palette
    uint8_t  ppuRead(uint16_t address);
    void     ppuWrite(uint16_t address, uint8_t value);
    static uint8_t paletteIndex(uint16_t address);

    // Rendering fetches. The cartridge sees the address go by, which is how MMC3 counts scanlines.
    uint8_t fetch(uint16_t address, PpuFetch kind = PpuFetch::Background)
    {
        setBusAddress(address, kind);
        return ppuRead(address);
    }
    void    setBusAddress(uint16_t address, PpuFetch kind)
    {
        if (m_cartridge)
            m_cartridge->ppuBusAddress(address & 0x3FFF, m_clockCount, kind);
    }
    // outside rendering the address on the bus is simply v
    void    idleBus()
    {
        if (!renderingEnabled() || (m_scanline >= 240 && m_scanline != 261))
            setBusAddress(m_v, PpuFetch::None);
    }

    bool renderingEnabled() const { return (m_mask & 0x18) != 0; }
    void updateNmi();

    // background
    void incrementCoarseX();
    void incrementY();
    void copyHorizontal() { m_v = (m_v & ~0x041F) | (m_t & 0x041F); }
    void copyVertical()   { m_v = (m_v & ~0x7BE0) | (m_t & 0x7BE0); }
    void backgroundFetch();
    void loadBackgroundShifters();
    void shiftBackground();

    // sprites
    void evaluateSprites();
    void spriteFetch();
    void renderPixel();

    Cartridge* m_cartridge = nullptr;

    // memory
    uint8_t m_nametables[4096] = {};   // 2 KB on the console; 4 KB so four-screen carts work too
    uint8_t m_palette[32] = {};
    uint8_t m_oam[256] = {};

    // registers
    uint8_t  m_ctrl = 0;        // $2000
    uint8_t  m_mask = 0;        // $2001
    uint8_t  m_status = 0;      // $2002 (top 3 bits)
    uint8_t  m_oamAddress = 0;  // $2003
    uint8_t  m_readBuffer = 0;  // $2007 read buffer
    uint8_t  m_ioLatch = 0;     // PPU open bus: the last value written to / read from any register
    uint16_t m_v = 0, m_t = 0;
    uint8_t  m_fineX = 0;
    bool     m_writeToggle = false;   // w

    // NMI
    bool m_nmiLine = false;     // vblank && NMI enabled
    bool m_nmiPending = false;
    bool m_frameComplete = false;

    // timing
    int      m_scanline = 0;
    int      m_dot = 0;
    uint64_t m_frameCount = 0;
    uint64_t m_clockCount = 0;   // dots since power-on
    bool     m_oddFrame = false;

    // background pipeline
    uint8_t  m_nextTileId = 0, m_nextAttribute = 0, m_nextPatternLow = 0, m_nextPatternHigh = 0;
    uint16_t m_patternShiftLow = 0, m_patternShiftHigh = 0;
    uint16_t m_attributeShiftLow = 0, m_attributeShiftHigh = 0;

    // sprites on the current scanline (evaluated at dot 257 of the line before, fetched in dots 257-320)
    int     m_spriteCount = 0;
    bool    m_sprite0OnLine = false;
    uint8_t m_spritePatternLow[8] = {}, m_spritePatternHigh[8] = {};
    uint8_t m_spriteAttribute[8] = {}, m_spriteX[8] = {};
    uint8_t m_spriteTile[8] = {}, m_spriteRow[8] = {};   // what to fetch

    uint8_t m_frame[kWidth * kHeight] = {};
};
