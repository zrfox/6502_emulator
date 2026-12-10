#include "Ppu.h"

#include <algorithm>

namespace
{
    // The commonly used 2C02 palette (RGB approximations of the NTSC PPU output).
    const uint32_t kMasterPalette[64] = {
        0x545454, 0x001E74, 0x081090, 0x300088, 0x440064, 0x5C0030, 0x540400, 0x3C1800,
        0x202A00, 0x083A00, 0x004000, 0x003C00, 0x00323C, 0x000000, 0x000000, 0x000000,
        0x989698, 0x084CC4, 0x3032EC, 0x5C1EE4, 0x8814B0, 0xA01464, 0x982220, 0x783C00,
        0x545A00, 0x287200, 0x087C00, 0x007628, 0x006678, 0x000000, 0x000000, 0x000000,
        0xECEEEC, 0x4C9AEC, 0x787CEC, 0xB062EC, 0xE454EC, 0xEC58B4, 0xEC6A64, 0xD48820,
        0xA0AA00, 0x74C400, 0x4CD020, 0x38CC6C, 0x38B4CC, 0x3C3C3C, 0x000000, 0x000000,
        0xECEEEC, 0xA8CCEC, 0xBCBCEC, 0xD4B2EC, 0xECAEEC, 0xECAED4, 0xECB4B0, 0xE4C490,
        0xCCD278, 0xB4DE78, 0xA8E290, 0x98E2B4, 0xA0D6E4, 0xA0A2A0, 0x000000, 0x000000,
    };

    uint8_t reverseBits(uint8_t b)
    {
        b = static_cast<uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
        b = static_cast<uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
        b = static_cast<uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
        return b;
    }
}

const uint32_t* Ppu::masterPalette()
{
    return kMasterPalette;
}

// RESET: registers and timing go back to the top of a frame. VRAM, palette and OAM keep their contents.
void Ppu::reset()
{
    m_ctrl = m_mask = m_status = 0;
    m_oamAddress = 0;
    m_readBuffer = 0;
    m_ioLatch = 0;
    m_v = m_t = 0;
    m_fineX = 0;
    m_writeToggle = false;
    m_nmiLine = m_nmiPending = m_frameComplete = false;
    m_scanline = 0;
    m_dot = 0;
    m_oddFrame = false;
    m_spriteCount = 0;
    m_sprite0OnLine = false;
}

// ---------------------------------------------------------------------------
// PPU address space
// ---------------------------------------------------------------------------
// $3F00-$3FFF: 32 bytes mirrored. $3F10/$3F14/$3F18/$3F1C are the same bytes as $3F00/$3F04/$3F08/$3F0C.
uint8_t Ppu::paletteIndex(uint16_t address)
{
    uint8_t index = address & 0x1F;
    if ((index & 0x13) == 0x10)
        index &= 0x0F;
    return index;
}

uint8_t Ppu::ppuRead(uint16_t address)
{
    address &= 0x3FFF;
    if (address < 0x2000)
        return m_cartridge ? m_cartridge->ppuRead(address) : 0;
    if (address < 0x3F00)
        return m_cartridge ? m_cartridge->nametableRead(address & 0x2FFF, m_nametables)   // $3000 mirrors $2000
            : m_nametables[Cartridge::mirroredIndex(Mirroring::Horizontal, address)];
    return m_palette[paletteIndex(address)];
}

void Ppu::ppuWrite(uint16_t address, uint8_t value)
{
    address &= 0x3FFF;
    if (address < 0x2000)
    {
        if (m_cartridge)
            m_cartridge->ppuWrite(address, value);
    }
    else if (address < 0x3F00)
    {
        if (m_cartridge)
            m_cartridge->nametableWrite(address & 0x2FFF, value, m_nametables);
        else
            m_nametables[Cartridge::mirroredIndex(Mirroring::Horizontal, address)] = value;
    }
    else
    {
        m_palette[paletteIndex(address)] = value & 0x3F;   // palette entries are 6 bits
    }
}

// ---------------------------------------------------------------------------
// CPU-facing registers
// ---------------------------------------------------------------------------
uint8_t Ppu::cpuRead(uint8_t reg)
{
    uint8_t value = m_ioLatch;   // write-only registers return the PPU's open bus

    switch (reg & 7)
    {
    case 2:   // PPUSTATUS: V S O + open bus in the low 5 bits. Reading clears V and the write toggle.
        value = (m_status & 0xE0) | (m_ioLatch & 0x1F);
        m_status &= ~0x80;
        m_writeToggle = false;
        updateNmi();
        break;

    case 4:   // OAMDATA
        value = m_oam[m_oamAddress];
        break;

    case 7:   // PPUDATA: buffered, except palette reads, which return at once (and still refill the
              // buffer with the nametable byte "under" the palette)
        if ((m_v & 0x3FFF) >= 0x3F00)
        {
            value = (ppuRead(m_v) & 0x3F) | (m_ioLatch & 0xC0);
            m_readBuffer = ppuRead(m_v - 0x1000);
        }
        else
        {
            value = m_readBuffer;
            m_readBuffer = ppuRead(m_v);
        }
        m_v = (m_v + ((m_ctrl & 0x04) ? 32 : 1)) & 0x7FFF;
        idleBus();
        break;

    default:
        break;
    }

    m_ioLatch = value;
    return value;
}

void Ppu::cpuWrite(uint8_t reg, uint8_t value)
{
    m_ioLatch = value;

    switch (reg & 7)
    {
    case 0:   // PPUCTRL: NMI enable, sprite size, pattern tables, increment, base nametable (into t)
        m_ctrl = value;
        m_t = (m_t & ~0x0C00) | ((value & 0x03) << 10);
        if (m_cartridge)
            m_cartridge->ppuControlWrite(value);
        updateNmi();   // enabling NMI during vblank fires one straight away
        break;

    case 1:   // PPUMASK
        m_mask = value;
        idleBus();
        break;

    case 3:   // OAMADDR
        m_oamAddress = value;
        break;

    case 4:   // OAMDATA. Bits 2-4 of the attribute byte do not exist in hardware.
        m_oam[m_oamAddress] = ((m_oamAddress & 3) == 2) ? (value & 0xE3) : value;
        m_oamAddress++;
        break;

    case 5:   // PPUSCROLL: first write X (coarse into t, fine into x), second write Y
        if (!m_writeToggle)
        {
            m_t = (m_t & ~0x001F) | (value >> 3);
            m_fineX = value & 0x07;
        }
        else
        {
            m_t = (m_t & ~0x73E0) | ((value & 0x07) << 12) | ((value & 0xF8) << 2);
        }
        m_writeToggle = !m_writeToggle;
        break;

    case 6:   // PPUADDR: high byte (6 bits, clears bit 14 of t), then low byte, which also copies t to v
        if (!m_writeToggle)
        {
            m_t = (m_t & 0x00FF) | ((value & 0x3F) << 8);
        }
        else
        {
            m_t = (m_t & 0xFF00) | value;
            m_v = m_t;
            idleBus();
        }
        m_writeToggle = !m_writeToggle;
        break;

    case 7:   // PPUDATA
        ppuWrite(m_v, value);
        m_v = (m_v + ((m_ctrl & 0x04) ? 32 : 1)) & 0x7FFF;
        idleBus();
        break;

    default:  // PPUSTATUS is read-only
        break;
    }
}

// The NMI output is (vblank flag AND NMI enable); the CPU reacts to its rising edge.
void Ppu::updateNmi()
{
    bool line = (m_ctrl & 0x80) && (m_status & 0x80);
    if (line && !m_nmiLine)
        m_nmiPending = true;
    m_nmiLine = line;
}

bool Ppu::takeNmi()
{
    bool pending = m_nmiPending;
    m_nmiPending = false;
    return pending;
}

bool Ppu::takeFrameComplete()
{
    bool complete = m_frameComplete;
    m_frameComplete = false;
    return complete;
}

// ---------------------------------------------------------------------------
// Background
// ---------------------------------------------------------------------------
// coarse X wraps from 31 into the horizontally adjacent nametable
void Ppu::incrementCoarseX()
{
    if ((m_v & 0x001F) == 31)
    {
        m_v &= ~0x001F;
        m_v ^= 0x0400;
    }
    else
    {
        m_v++;
    }
}

// fine Y, then coarse Y. Row 29 is the last of a nametable (rows 30/31 are attribute data), so it
// wraps into the vertically adjacent nametable; 31 wraps to 0 without switching.
void Ppu::incrementY()
{
    if ((m_v & 0x7000) != 0x7000)
    {
        m_v += 0x1000;
        return;
    }
    m_v &= ~0x7000;
    int coarseY = (m_v & 0x03E0) >> 5;
    if (coarseY == 29)
    {
        coarseY = 0;
        m_v ^= 0x0800;
    }
    else if (coarseY == 31)
    {
        coarseY = 0;
    }
    else
    {
        coarseY++;
    }
    m_v = static_cast<uint16_t>((m_v & ~0x03E0) | (coarseY << 5));
}

// One step of the 8-dot tile fetch: nametable, attribute, pattern low, pattern high (2 dots each).
void Ppu::backgroundFetch()
{
    switch ((m_dot - 1) % 8)
    {
    case 0:
        m_nextTileId = fetch(0x2000 | (m_v & 0x0FFF));
        break;
    case 2:
    {
        uint8_t attributeByte = fetch(0x23C0 | (m_v & 0x0C00) | ((m_v >> 4) & 0x38) | ((m_v >> 2) & 0x07));
        int shift = ((m_v >> 4) & 0x04) | (m_v & 0x02);   // which 2x2-tile quadrant
        m_nextAttribute = (attributeByte >> shift) & 0x03;
        break;
    }
    case 4:
    case 6:
    {
        uint16_t table = (m_ctrl & 0x10) ? 0x1000 : 0x0000;
        uint16_t address = static_cast<uint16_t>(table + m_nextTileId * 16 + ((m_v >> 12) & 0x07));
        if ((m_dot - 1) % 8 == 4)
            m_nextPatternLow = fetch(address);
        else
            m_nextPatternHigh = fetch(address + 8);
        break;
    }
    case 7:
        incrementCoarseX();
        break;
    default:
        break;
    }
}

void Ppu::loadBackgroundShifters()
{
    m_patternShiftLow = (m_patternShiftLow & 0xFF00) | m_nextPatternLow;
    m_patternShiftHigh = (m_patternShiftHigh & 0xFF00) | m_nextPatternHigh;
    m_attributeShiftLow = (m_attributeShiftLow & 0xFF00) | ((m_nextAttribute & 1) ? 0xFF : 0x00);
    m_attributeShiftHigh = (m_attributeShiftHigh & 0xFF00) | ((m_nextAttribute & 2) ? 0xFF : 0x00);
}

void Ppu::shiftBackground()
{
    m_patternShiftLow <<= 1;
    m_patternShiftHigh <<= 1;
    m_attributeShiftLow <<= 1;
    m_attributeShiftHigh <<= 1;
}

// ---------------------------------------------------------------------------
// Sprites
// ---------------------------------------------------------------------------
// Runs at dot 257: finds the (up to 8) sprites on the NEXT scanline. spriteFetch() gets their patterns.
// OAM Y is one less than the first scanline the sprite appears on, so "row within the sprite" for the
// next line is (current scanline - Y).
void Ppu::evaluateSprites()
{
    const int height = (m_ctrl & 0x20) ? 16 : 8;
    m_spriteCount = 0;
    m_sprite0OnLine = false;

    for (int i = 0; i < 64; i++)
    {
        int row = m_scanline - m_oam[i * 4];
        if (row < 0 || row >= height)
            continue;
        if (m_spriteCount == 8)
        {
            m_status |= 0x20;   // sprite overflow (the real chip's buggy search is not modelled)
            break;
        }

        const uint8_t attribute = m_oam[i * 4 + 2];
        if (attribute & 0x80)                 // vertical flip
            row = height - 1 - row;

        m_spriteTile[m_spriteCount] = m_oam[i * 4 + 1];
        m_spriteRow[m_spriteCount] = static_cast<uint8_t>(row);
        m_spritePatternLow[m_spriteCount] = m_spritePatternHigh[m_spriteCount] = 0;   // until fetched
        m_spriteAttribute[m_spriteCount] = attribute;
        m_spriteX[m_spriteCount] = m_oam[i * 4 + 3];
        if (i == 0)
            m_sprite0OnLine = true;
        m_spriteCount++;
    }
}

// Dots 257-320: 8 dots per sprite, with the same rhythm as a background tile (two nametable reads that
// are thrown away, then the two pattern bytes). Unused slots fetch tile $FF, so the PPU's address bus
// looks the same on every line, sprites or not.
void Ppu::spriteFetch()
{
    const int slot = (m_dot - 257) / 8;
    const int step = (m_dot - 257) % 8;
    if (step == 0 || step == 2)
        fetch(0x2000 | (m_v & 0x0FFF), PpuFetch::Sprite);
    if (step != 4 && step != 6)
        return;

    const bool used = slot < m_spriteCount;
    const int tile = used ? m_spriteTile[slot] : 0xFF;
    const int row = used ? m_spriteRow[slot] : 0;
    int address;
    if (m_ctrl & 0x20)                        // 8x16: bit 0 of the tile picks the pattern table
        address = ((tile & 1) ? 0x1000 : 0) + (tile & 0xFE) * 16 + (row >= 8 ? 16 : 0) + (row & 7);
    else
        address = ((m_ctrl & 0x08) ? 0x1000 : 0) + tile * 16 + (row & 7);

    uint8_t pattern = fetch(static_cast<uint16_t>(address + (step == 6 ? 8 : 0)), PpuFetch::Sprite);
    if (!used)
        return;
    if (m_spriteAttribute[slot] & 0x40)       // horizontal flip
        pattern = reverseBits(pattern);
    (step == 4 ? m_spritePatternLow : m_spritePatternHigh)[slot] = pattern;
}

// ---------------------------------------------------------------------------
// Output one pixel (visible scanlines, dots 1-256)
// ---------------------------------------------------------------------------
void Ppu::renderPixel()
{
    const int x = m_dot - 1;

    uint8_t bgPixel = 0, bgPalette = 0;
    if ((m_mask & 0x08) && (x >= 8 || (m_mask & 0x02)))
    {
        uint16_t bit = static_cast<uint16_t>(0x8000 >> m_fineX);
        bgPixel = ((m_patternShiftHigh & bit) ? 2 : 0) | ((m_patternShiftLow & bit) ? 1 : 0);
        bgPalette = ((m_attributeShiftHigh & bit) ? 2 : 0) | ((m_attributeShiftLow & bit) ? 1 : 0);
    }

    uint8_t spritePixel = 0, spritePalette = 0;
    bool spriteBehind = false, spriteIsZero = false;
    if ((m_mask & 0x10) && (x >= 8 || (m_mask & 0x04)))
    {
        for (int i = 0; i < m_spriteCount; i++)   // lower OAM index wins
        {
            int offset = x - m_spriteX[i];
            if (offset < 0 || offset > 7)
                continue;
            int bitIndex = 7 - offset;
            uint8_t pixel = static_cast<uint8_t>((((m_spritePatternHigh[i] >> bitIndex) & 1) << 1)
                | ((m_spritePatternLow[i] >> bitIndex) & 1));
            if (pixel == 0)
                continue;
            spritePixel = pixel;
            spritePalette = (m_spriteAttribute[i] & 0x03) + 4;
            spriteBehind = (m_spriteAttribute[i] & 0x20) != 0;
            spriteIsZero = (i == 0) && m_sprite0OnLine;
            break;
        }
    }

    // sprite 0 hit: an opaque sprite-0 pixel over an opaque background pixel, never at x = 255
    if (bgPixel && spritePixel && spriteIsZero && x != 255)
        m_status |= 0x40;

    uint8_t paletteAddress;
    if (!bgPixel && !spritePixel)
        paletteAddress = 0;
    else if (!bgPixel || (spritePixel && !spriteBehind))
        paletteAddress = static_cast<uint8_t>(spritePalette * 4 + spritePixel);
    else
        paletteAddress = static_cast<uint8_t>(bgPalette * 4 + bgPixel);

    // with rendering off, the screen shows the backdrop colour, or the palette entry v points at
    if (!renderingEnabled() && (m_v & 0x3F00) == 0x3F00)
        paletteAddress = m_v & 0x1F;

    uint8_t colour = m_palette[paletteIndex(paletteAddress)];
    if (m_mask & 0x01)   // greyscale
        colour &= 0x30;
    m_frame[m_scanline * kWidth + x] = colour;
}

// The gun's sensor sees a small circle and reacts to light for about 20 scanlines after the beam has
// passed. It is dark in between, so games can tell which target it points at.
bool Ppu::lightAt(int x, int y) const
{
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight)
        return false;
    constexpr int radius = 4, afterglow = 20;
    for (int py = std::max(0, y - radius); py <= std::min(kHeight - 1, y + radius); py++)
    {
        for (int px = std::max(0, x - radius); px <= std::min(kWidth - 1, x + radius); px++)
        {
            const bool drawn = py < m_scanline || (py == m_scanline && px < m_dot);
            if (!drawn || m_scanline - py > afterglow)
                continue;
            const uint32_t c = kMasterPalette[m_frame[py * kWidth + px] & 0x3F];
            const uint32_t brightness = ((c >> 16) & 0xFF) * 3 + ((c >> 8) & 0xFF) * 6 + (c & 0xFF);
            if (brightness > 1700)   // of 2550
                return true;
        }
    }
    return false;
}

void Ppu::serialize(StateStream& state)
{
    state(m_nametables, m_palette, m_oam);
    state(m_ctrl, m_mask, m_status, m_oamAddress, m_readBuffer, m_ioLatch, m_v, m_t, m_fineX, m_writeToggle);
    state(m_nmiLine, m_nmiPending, m_frameComplete);
    state(m_scanline, m_dot, m_frameCount, m_clockCount, m_oddFrame);
    state(m_nextTileId, m_nextAttribute, m_nextPatternLow, m_nextPatternHigh);
    state(m_patternShiftLow, m_patternShiftHigh, m_attributeShiftLow, m_attributeShiftHigh);
    state(m_spriteCount, m_sprite0OnLine, m_spritePatternLow, m_spritePatternHigh);
    state(m_spriteAttribute, m_spriteX, m_spriteTile, m_spriteRow);
    state(m_frame);
}

// ---------------------------------------------------------------------------
// One dot
// ---------------------------------------------------------------------------
void Ppu::clock()
{
    const bool rendering = renderingEnabled();
    const bool visibleLine = m_scanline < 240;
    const bool preRenderLine = m_scanline == 261;

    if (preRenderLine && m_dot == 1)
    {
        m_status &= 0x1F;   // clear vblank, sprite 0 hit, sprite overflow
        updateNmi();
    }

    if ((visibleLine || preRenderLine) && rendering)
    {
        // background pipeline: shift, then reload every 8 dots, then this dot's fetch step.
        // Dots 321-336 prefetch the first two tiles of the next line.
        if ((m_dot >= 2 && m_dot <= 257) || (m_dot >= 322 && m_dot <= 337))
            shiftBackground();
        if ((m_dot >= 9 && m_dot <= 257 && (m_dot - 1) % 8 == 0) || m_dot == 329 || m_dot == 337)
            loadBackgroundShifters();
        if ((m_dot >= 1 && m_dot <= 256) || (m_dot >= 321 && m_dot <= 336))
            backgroundFetch();

        if (m_dot == 256)
            incrementY();
        if (m_dot == 257)
            copyHorizontal();
        if (preRenderLine && m_dot >= 280 && m_dot <= 304)
            copyVertical();

        if (m_dot >= 257 && m_dot <= 320)
            m_oamAddress = 0;
        if (m_dot == 257)
        {
            if (visibleLine)
            {
                evaluateSprites();
            }
            else
            {
                m_spriteCount = 0;   // sprites never appear on scanline 0
                m_sprite0OnLine = false;
            }
        }
        if (m_dot >= 257 && m_dot <= 320)
            spriteFetch();
        if (m_dot == 337 || m_dot == 339)
            fetch(0x2000 | (m_v & 0x0FFF));   // two more reads that are thrown away
    }
    if (m_scanline == 240 && m_dot == 0)
        idleBus();                            // rendering is over for this frame

    if (visibleLine && m_dot >= 1 && m_dot <= 256)
        renderPixel();

    if (m_scanline == 241 && m_dot == 1)
    {
        m_status |= 0x80;
        m_frameComplete = true;
        updateNmi();
    }

    m_clockCount++;

    // advance. Odd frames with rendering on are one dot shorter: pre-render dot 340 is skipped.
    if (preRenderLine && m_dot == 339 && m_oddFrame && rendering)
        m_dot = 340;
    if (++m_dot > 340)
    {
        m_dot = 0;
        if (++m_scanline > 261)
        {
            m_scanline = 0;
            m_frameCount++;
            m_oddFrame = !m_oddFrame;
        }
    }
}
