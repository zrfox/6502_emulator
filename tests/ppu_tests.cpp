// Tests for the PPU: registers, frame timing / NMI, background and sprite rendering, and NMI delivery
// to the CPU through the Nes console class.
//
// Standalone, like the other tests. From a "Developer Command Prompt" in the repository root:
//   cl /nologo /EHsc /std:c++17 /W4 /fsanitize=address tests\ppu_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:ppu_tests.exe
//   ppu_tests.exe

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../Nes.h"
#include "../Ppu.h"
#include "../Cartridge.h"

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond) do { ++s_checks; if (!(cond)) { ++s_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

// NROM image with CHR RAM (so tests can write patterns). flags6 bit 0 = vertical mirroring.
static std::vector<uint8_t> makeImage(uint8_t flags6 = 0)
{
    std::vector<uint8_t> image = { 'N', 'E', 'S', 0x1A, 1, 0, flags6, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    image.resize(16 + 16384, 0xEA);
    return image;
}

static std::unique_ptr<Cartridge> makeCartridge(uint8_t flags6 = 0)
{
    std::string error;
    auto image = makeImage(flags6);
    return Cartridge::fromINes(image.data(), image.size(), error);
}

// PPU register helpers (the way a program would use them)
static void setAddress(Ppu& ppu, uint16_t address)
{
    ppu.cpuRead(2);   // reset the write toggle
    ppu.cpuWrite(6, static_cast<uint8_t>(address >> 8));
    ppu.cpuWrite(6, static_cast<uint8_t>(address));
}

// $2006 shares the scroll registers, so like real games this puts the address back to $0000 (scroll
// 0,0, nametable 0) afterwards. Fine X is untouched.
static void poke(Ppu& ppu, uint16_t address, uint8_t value)
{
    setAddress(ppu, address);
    ppu.cpuWrite(7, value);
    setAddress(ppu, 0x0000);
}

static void runTo(Ppu& ppu, int scanline, int dot)
{
    while (!(ppu.scanline() == scanline && ppu.dot() == dot))
        ppu.clock();
}

static void runFrames(Ppu& ppu, int frames)
{
    for (int i = 0; i < frames; i++)
    {
        ppu.clock();
        while (!(ppu.scanline() == 0 && ppu.dot() == 0))
            ppu.clock();
    }
}

static uint8_t pixel(const Ppu& ppu, int x, int y)
{
    return ppu.frame()[y * Ppu::kWidth + x];
}

// ---------------------------------------------------------------------------
// Registers
// ---------------------------------------------------------------------------
static void testScrollRegisters()
{
    // the worked example from the nesdev wiki "PPU scrolling" page
    Ppu ppu;
    ppu.cpuWrite(0, 0x00);
    CHECK((ppu.tempAddress() & 0x0C00) == 0);
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 0x7D);
    CHECK(ppu.tempAddress() == 0x000F && ppu.fineX() == 5);
    ppu.cpuWrite(5, 0x5E);
    CHECK(ppu.tempAddress() == 0x616F);
    ppu.cpuWrite(6, 0x3D);
    CHECK(ppu.tempAddress() == 0x3D6F);
    ppu.cpuWrite(6, 0xF0);
    CHECK(ppu.tempAddress() == 0x3DF0 && ppu.vramAddress() == 0x3DF0);

    // $2000 writes the nametable bits of t
    ppu.cpuWrite(0, 0x03);
    CHECK((ppu.tempAddress() & 0x0C00) == 0x0C00);

    // reading $2002 resets the toggle: the next $2006 write is a high byte again
    ppu.cpuWrite(6, 0x21);
    ppu.cpuRead(2);
    ppu.cpuWrite(6, 0x22);
    ppu.cpuWrite(6, 0x33);
    CHECK(ppu.vramAddress() == 0x2233);
}

static void testDataPort()
{
    auto cart = makeCartridge();
    Ppu ppu;
    ppu.connectCartridge(cart.get());

    setAddress(ppu, 0x2000);
    ppu.cpuWrite(7, 0xAB);
    ppu.cpuWrite(7, 0xCD);
    CHECK(ppu.vramAddress() == 0x2002);

    // reads are delayed by one through the buffer
    setAddress(ppu, 0x2000);
    ppu.cpuRead(7);                       // stale buffer
    CHECK(ppu.cpuRead(7) == 0xAB);
    CHECK(ppu.cpuRead(7) == 0xCD);

    // increment 32 (down a column)
    ppu.cpuWrite(0, 0x04);
    setAddress(ppu, 0x2000);
    ppu.cpuWrite(7, 0x11);
    CHECK(ppu.vramAddress() == 0x2020);
    ppu.cpuWrite(0, 0x00);

    // palette: unbuffered, 6-bit, $3F10 mirrors $3F00
    poke(ppu, 0x3F00, 0xFF);
    setAddress(ppu, 0x3F10);
    CHECK((ppu.cpuRead(7) & 0x3F) == 0x3F);
    poke(ppu, 0x3F14, 0x2A);
    CHECK(ppu.peek(0x3F04) == 0x2A);
    poke(ppu, 0x3F11, 0x16);              // $3F11 is NOT mirrored
    CHECK(ppu.peek(0x3F01) != 0x16);

    // reading the palette refills the buffer from the nametable underneath ($2F00-$2FFF)
    poke(ppu, 0x2F00, 0x77);
    setAddress(ppu, 0x3F00);
    ppu.cpuRead(7);
    setAddress(ppu, 0x2000);              // any non-palette address: the next read returns the buffer
    CHECK(ppu.cpuRead(7) == 0x77);

    // pattern tables go to the cartridge (CHR RAM here)
    poke(ppu, 0x0010, 0x5A);
    CHECK(cart->ppuRead(0x0010) == 0x5A);
}

static void testMirroring()
{
    auto horizontal = makeCartridge(0x00);
    Ppu ppu;
    ppu.connectCartridge(horizontal.get());
    poke(ppu, 0x2001, 0x11);
    CHECK(ppu.peek(0x2401) == 0x11 && ppu.peek(0x2801) != 0x11);
    CHECK(ppu.peek(0x3001) == 0x11);      // $3000-$3EFF mirrors $2000

    auto vertical = makeCartridge(0x01);
    Ppu ppu2;
    ppu2.connectCartridge(vertical.get());
    poke(ppu2, 0x2001, 0x22);
    CHECK(ppu2.peek(0x2801) == 0x22 && ppu2.peek(0x2401) != 0x22);
}

static void testOam()
{
    Ppu ppu;
    ppu.cpuWrite(3, 0x10);
    ppu.cpuWrite(4, 0x01);
    ppu.cpuWrite(4, 0x02);
    ppu.cpuWrite(4, 0xFF);                // attribute byte: bits 2-4 do not exist
    CHECK(ppu.oam(0x10) == 0x01 && ppu.oam(0x11) == 0x02 && ppu.oam(0x12) == 0xE3);
    ppu.cpuWrite(3, 0x11);
    CHECK(ppu.cpuRead(4) == 0x02);        // reads do not increment
    CHECK(ppu.cpuRead(4) == 0x02);
}

// ---------------------------------------------------------------------------
// Timing and NMI
// ---------------------------------------------------------------------------
static void testVblankAndNmi()
{
    Ppu ppu;

    // vblank starts at scanline 241, dot 1
    for (int i = 0; i < 241 * 341 + 1; i++)
        ppu.clock();
    CHECK(ppu.scanline() == 241 && ppu.dot() == 1);
    CHECK((ppu.cpuRead(2) & 0x80) == 0);   // careful: reading clears it, but it is not set yet
    ppu.clock();
    CHECK(ppu.takeFrameComplete());
    CHECK(!ppu.takeNmi());                 // NMI disabled
    uint8_t status = ppu.cpuRead(2);
    CHECK((status & 0x80) != 0);
    CHECK((ppu.cpuRead(2) & 0x80) == 0);   // cleared by the read

    // enabling NMI while the flag is set fires at once
    runFrames(ppu, 1);
    runTo(ppu, 245, 0);
    ppu.cpuWrite(0, 0x80);
    CHECK(ppu.takeNmi());
    CHECK(!ppu.takeNmi());                 // once per edge
    ppu.cpuWrite(0, 0x80);                 // writing again with it already on: no new edge
    CHECK(!ppu.takeNmi());

    // with NMI on, the next frame's vblank fires one
    runTo(ppu, 241, 2);
    CHECK(ppu.takeNmi());

    // flags are cleared on the pre-render line
    runTo(ppu, 261, 2);
    CHECK((ppu.cpuRead(2) & 0xE0) == 0);
}

static void testFrameLength()
{
    auto countDots = [](Ppu& ppu) {
        int dots = 0;
        do { ppu.clock(); dots++; } while (!(ppu.scanline() == 0 && ppu.dot() == 0));
        return dots;
    };

    Ppu off;
    CHECK(countDots(off) == 341 * 262);
    CHECK(countDots(off) == 341 * 262);    // rendering off: no short frames

    auto cart = makeCartridge();
    Ppu on;
    on.connectCartridge(cart.get());
    on.cpuWrite(1, 0x08);
    int a = countDots(on), b = countDots(on), c = countDots(on);
    CHECK(a == 341 * 262 && b == 341 * 262 - 1 && c == 341 * 262);   // every other frame is a dot short
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
// Sets up a PPU with a solid tile 1 (colour 1 everywhere) and a tile 2 that has only its left
// column opaque. Backdrop $0F, background colour 1 = $30, sprite palette 0 colour 1 = $16.
static void setUpScene(Ppu& ppu)
{
    for (int row = 0; row < 8; row++)
    {
        poke(ppu, static_cast<uint16_t>(0x0010 + row), 0xFF);   // tile 1, low plane
        poke(ppu, static_cast<uint16_t>(0x0020 + row), 0x80);   // tile 2, low plane, left column
    }
    poke(ppu, 0x3F00, 0x0F);
    poke(ppu, 0x3F01, 0x30);
    poke(ppu, 0x3F11, 0x16);
    poke(ppu, 0x2000, 0x01);                  // tile 1 at the top-left corner
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 0);
    ppu.cpuWrite(5, 0);
    ppu.cpuWrite(0, 0x00);
}

static void setSprite(Ppu& ppu, int index, uint8_t y, uint8_t tile, uint8_t attribute, uint8_t x)
{
    ppu.cpuWrite(3, static_cast<uint8_t>(index * 4));
    ppu.cpuWrite(4, y);
    ppu.cpuWrite(4, tile);
    ppu.cpuWrite(4, attribute);
    ppu.cpuWrite(4, x);
}

static void testBackground()
{
    auto cart = makeCartridge();
    Ppu ppu;
    ppu.connectCartridge(cart.get());
    setUpScene(ppu);

    ppu.cpuWrite(1, 0x0A);                    // background on, including the left 8 pixels
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 0, 0) == 0x30 && pixel(ppu, 7, 7) == 0x30);
    CHECK(pixel(ppu, 8, 0) == 0x0F && pixel(ppu, 0, 8) == 0x0F);

    // left-column mask
    ppu.cpuWrite(1, 0x08);
    runFrames(ppu, 1);
    CHECK(pixel(ppu, 0, 0) == 0x0F && pixel(ppu, 7, 0) == 0x0F);

    // fine X scroll of 3: the tile moves 3 pixels left
    ppu.cpuWrite(1, 0x0A);
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 3);
    ppu.cpuWrite(5, 0);
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 4, 0) == 0x30 && pixel(ppu, 5, 0) == 0x0F);

    // Y scroll of 2: the tile moves 2 pixels up
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 0);
    ppu.cpuWrite(5, 2);
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 0, 5) == 0x30 && pixel(ppu, 0, 6) == 0x0F);

    // scrolling 8 right brings in the next nametable column: tile 1 is gone, (0,0) shows backdrop
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 8);
    ppu.cpuWrite(5, 0);
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 0, 0) == 0x0F);

    // attribute: palette 1 for the top-left 2x2 tiles
    poke(ppu, 0x3F05, 0x2A);
    poke(ppu, 0x23C0, 0x01);
    ppu.cpuRead(2);
    ppu.cpuWrite(5, 0);
    ppu.cpuWrite(5, 0);
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 0, 0) == 0x2A);

    // greyscale
    ppu.cpuWrite(1, 0x0B);
    runFrames(ppu, 1);
    CHECK(pixel(ppu, 0, 0) == 0x20);
}

static void testSprites()
{
    auto cart = makeCartridge();
    Ppu ppu;
    ppu.connectCartridge(cart.get());
    setUpScene(ppu);

    // sprite at Y=50 appears on scanlines 51-58
    setSprite(ppu, 0, 50, 0x01, 0x00, 100);
    ppu.cpuWrite(1, 0x1E);
    runFrames(ppu, 2);
    CHECK(pixel(ppu, 100, 51) == 0x16 && pixel(ppu, 107, 58) == 0x16);
    CHECK(pixel(ppu, 100, 50) == 0x0F && pixel(ppu, 100, 59) == 0x0F && pixel(ppu, 108, 51) == 0x0F);

    // horizontal flip: tile 2 has only its left column, flipped it is the right column
    setSprite(ppu, 0, 50, 0x02, 0x40, 100);
    runFrames(ppu, 1);
    CHECK(pixel(ppu, 100, 51) == 0x0F && pixel(ppu, 107, 51) == 0x16);

    // lower OAM index wins
    setSprite(ppu, 0, 50, 0x01, 0x00, 100);
    setSprite(ppu, 1, 50, 0x01, 0x01, 100);   // palette 1, colour 1 = $3F15 (0 = black $0F after poke)
    poke(ppu, 0x3F15, 0x21);
    runFrames(ppu, 1);
    CHECK(pixel(ppu, 100, 51) == 0x16);
    setSprite(ppu, 1, 0xFF, 0, 0, 0);         // hide it

    // behind-background priority: hidden where the background is opaque, visible elsewhere
    setSprite(ppu, 0, 0, 0x01, 0x20, 4);      // rows 1-8, x 4-11 overlapping tile 1 at x 0-7
    runFrames(ppu, 1);
    CHECK(pixel(ppu, 4, 1) == 0x30 && pixel(ppu, 9, 1) == 0x16);
}

static void testSpriteZeroHitAndOverflow()
{
    auto cart = makeCartridge();
    Ppu ppu;
    ppu.connectCartridge(cart.get());
    setUpScene(ppu);
    ppu.cpuWrite(1, 0x1E);

    // sprite 0 over the opaque tile at the top-left
    setSprite(ppu, 0, 2, 0x01, 0x00, 2);
    runFrames(ppu, 1);
    runTo(ppu, 2, 0);
    CHECK((ppu.cpuRead(2) & 0x40) == 0);      // not yet: the sprite starts on scanline 3
    runTo(ppu, 3, 10);
    CHECK((ppu.cpuRead(2) & 0x40) != 0);
    runTo(ppu, 261, 2);
    CHECK((ppu.cpuRead(2) & 0x40) == 0);      // cleared on the pre-render line

    // no hit over transparent background
    setSprite(ppu, 0, 100, 0x01, 0x00, 100);
    runFrames(ppu, 1);
    runTo(ppu, 200, 0);
    CHECK((ppu.cpuRead(2) & 0x40) == 0);

    // no hit when the overlap is only in a masked left column
    setSprite(ppu, 0, 2, 0x01, 0x00, 0);
    ppu.cpuWrite(1, 0x18);                    // both on, both left columns hidden
    poke(ppu, 0x2000, 0x02);                  // background tile 2: only x = 0 opaque
    runFrames(ppu, 1);
    runTo(ppu, 200, 0);
    CHECK((ppu.cpuRead(2) & 0x40) == 0);
    ppu.cpuWrite(1, 0x1E);                    // same scene with the left columns shown: hit
    runFrames(ppu, 1);
    runTo(ppu, 200, 0);
    CHECK((ppu.cpuRead(2) & 0x40) != 0);
    poke(ppu, 0x2000, 0x01);

    // 9 sprites on one line set the overflow flag, 8 do not
    ppu.cpuWrite(1, 0x1E);
    for (int i = 0; i < 64; i++)
        setSprite(ppu, i, 0xFF, 0, 0, 0);
    for (int i = 0; i < 8; i++)
        setSprite(ppu, i, 120, 0x01, 0x00, static_cast<uint8_t>(i * 16));
    runFrames(ppu, 1);
    runTo(ppu, 200, 0);
    CHECK((ppu.cpuRead(2) & 0x20) == 0);
    setSprite(ppu, 8, 120, 0x01, 0x00, 200);
    runFrames(ppu, 1);
    runTo(ppu, 200, 0);
    CHECK((ppu.cpuRead(2) & 0x20) != 0);
    // ...and the 9th is not drawn
    CHECK(pixel(ppu, 200, 121) == 0x0F && pixel(ppu, 112, 121) == 0x16);
}

// ---------------------------------------------------------------------------
// Console: the PPU's NMI reaches the CPU
// ---------------------------------------------------------------------------
static void testNmiReachesCpu()
{
    auto image = makeImage();
    auto at = [&](uint16_t cpuAddress) -> uint8_t& { return image[16 + ((cpuAddress - 0x8000) & 0x3FFF)]; };

    // $8000: LDA #$80 / STA $2000 / JMP $8005      (enable NMI, spin)
    const uint8_t main[] = { 0xA9, 0x80, 0x8D, 0x00, 0x20, 0x4C, 0x05, 0x80 };
    for (size_t i = 0; i < sizeof(main); i++)
        at(static_cast<uint16_t>(0x8000 + i)) = main[i];
    // $9000: INC $00 / RTI
    const uint8_t handler[] = { 0xE6, 0x00, 0x40 };
    for (size_t i = 0; i < sizeof(handler); i++)
        at(static_cast<uint16_t>(0x9000 + i)) = handler[i];
    at(0xFFFA) = 0x00; at(0xFFFB) = 0x90;     // NMI
    at(0xFFFC) = 0x00; at(0xFFFD) = 0x80;     // RESET

    std::string error;
    Nes nes(Cartridge::fromINes(image.data(), image.size(), error));
    nes.reset();
    for (int i = 0; i < 5; i++)
        nes.runFrame();
    // 5 vblanks reached. The 5th NMI is taken in the step that completed the frame, so the CPU is now
    // at the start of the handler: let it run INC and RTI.
    CHECK(nes.cpu().m_programCounter == 0x9000);
    CHECK(nes.bus().ram()[0x00] == 4);
    nes.step();
    nes.step();
    CHECK(nes.bus().ram()[0x00] == 5);
    CHECK(nes.cpu().m_programCounter >= 0x8005 && nes.cpu().m_programCounter <= 0x8007);
}

int main()
{
    testScrollRegisters();
    testDataPort();
    testMirroring();
    testOam();
    testVblankAndNmi();
    testFrameLength();
    testBackground();
    testSprites();
    testSpriteZeroHitAndOverflow();
    testNmiReachesCpu();

    std::printf("%d checks, %d failed\n", s_checks, s_failures);
    return s_failures ? 1 : 0;
}
