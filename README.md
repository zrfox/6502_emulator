# 6502 / NES emulator

A MOS 6502 CPU emulator in C++17, growing into a Nintendo Entertainment System emulator.

**Status:** the CPU is complete and passes the full `nestest` log, including the undocumented
opcodes and cycle counts. The NES side has a memory bus, a mapper-0 cartridge loader and a PPU that
renders background and sprites. There are no controllers, sound or display window yet.

![nestest menu rendered by the PPU](docs/nestest.png)

## Architecture

```
                 +---------------------------------------------+
                 |  Nes  (Nes.h)  console: steps CPU, catches  |
                 |  the PPU up, delivers NMI                   |
                 +---------------------------------------------+
                        |                 |                |
                        v                 v                v
  +--------------+   read/write   +--------------+   +-----------+
  |  CPU_6502    |--------------->|   NesBus     |-->|    Ppu    |
  |  (CPU_6502.h)|    Bus&        |  (NesBus.h)  |   |  (Ppu.h)  |
  +--------------+                +--------------+   +-----------+
                                         |                 |
                                         v                 v  CHR $0000-$1FFF
                                  +-------------------------------+
                                  |  Cartridge (Cartridge.h)      |
                                  |  PRG on the CPU bus, CHR on   |
                                  |  the PPU bus, one subclass    |
                                  |  per mapper                   |
                                  +-------------------------------+
```

### CPU: `CPU_6502`

- **Full NMOS 6502 instruction set:** all 151 documented opcodes plus the undocumented ones (SLO,
  RLA, SRE, RRA, SAX, LAX, DCP, ISC, ANC, ALR, ARR, SBX, LAS, ANE, LXA, SHA, SHX, SHY, TAS, the
  multi-byte NOPs). The JAM opcodes freeze the CPU until `reset()`.
- **Instruction-level timing:** `executeInstruction()` runs one whole instruction and returns its
  cycles, including the page-crossing and taken-branch penalties. `reset()`, `nmi()` and `irq()`
  return their 7 cycles too.
- **Decimal mode:** NMOS BCD arithmetic, with the real chip's odd N/V/Z flags.
  `m_decimalModeEnabled = false` gives the NES's 2A03 behaviour, where the D flag exists but the
  arithmetic stays binary.
- **Interrupts:** NMI, IRQ and BRK. IRQs see a change to the I flag by CLI, SEI or PLP one
  instruction late, as on hardware.
- **Bus-accurate accesses:** memory is only read by instructions that really read it (stores, JMP,
  JSR and implied instructions don't touch their target). Read-modify-write instructions write the
  old value and then the new one. Both matter for memory-mapped hardware.
- **Dispatch:** each addressing mode and each instruction is a block guarded by a 43-character
  base64 bitmask over the 256 opcodes (`t("...")` in `executeInstruction`). Addressing-mode blocks
  run first and work out the effective address, then the instruction blocks run.
  `CPU_6502::dumpPattern()` prints the opcodes a pattern selects.

### Bus: `Bus`, `FlatBus`, `NesBus`

- **`Bus`:** the interface the CPU talks to. It has `read`, `write`, and `takeStallCycles`, which
  lets the bus hold the CPU while a DMA transfer runs.
- **`FlatBus`:** plain 64 KB of RAM, used by the unit tests.
- **`NesBus`:** the NES memory map:

  | Range         | Contents                                                     |
  |---------------|--------------------------------------------------------------|
  | `$0000-$1FFF` | 2 KB RAM, mirrored                                           |
  | `$2000-$3FFF` | PPU registers, mirrored every 8 bytes                        |
  | `$4014`       | OAM DMA: 256 bytes to `$2004`, stalls the CPU 513/514 cycles |
  | `$4000-$4017` | APU and controllers: *not yet, reads return open bus*        |
  | `$4020-$FFFF` | cartridge                                                    |

  Addresses that nothing answers return the last value seen on the data bus ("open bus").

### Cartridge: `Cartridge`

- **Formats:** reads iNES and NES 2.0 images, including trainers, CHR RAM when the image has no CHR
  ROM, the mirroring flags, and headers with junk in bytes 12-15 written by old dumping tools.
- **Mappers:** one subclass per mapper, created by `Cartridge::fromINes()` / `fromFile()`. Only
  mapper 0 (NROM) exists so far. An unsupported mapper or a malformed file gives a clear error
  message.

### PPU: `Ppu`

- **Registers `$2000-$2007`:** use the standard "loopy" scroll registers (`v`/`t`/`x`/`w`).
  `$2007` reads go through the read buffer, except palette reads, which return at once.
- **Memory:** nametables with horizontal, vertical, single-screen and four-screen mirroring; 32
  bytes of palette (`$3F10` mirrors `$3F00`, and so on); 256 bytes of OAM.
- **Frame timing:** 341 dots × 262 scanlines. vblank and an edge-triggered NMI start at scanline
  241, dot 1. On odd frames with rendering on, the pre-render line is one dot short.
- **Background:** the real 8-dot fetch pattern feeding 16-bit shift registers, with fine X/Y
  scrolling and attributes.
- **Sprites:** 8×8 and 8×16, flips, the behind-background flag, at most 8 per line with the
  overflow flag, and sprite-0 hit.
- **Output:** `frame()` gives 256×240 colour indices into the 64-colour master palette, and
  `Ppu::masterPalette()` converts them to RGB. Greyscale and the left-column masks are applied.

### Console: `Nes`

`Nes` owns the bus, the PPU and the CPU. `step()` runs one CPU instruction, then advances the PPU 3
dots for every CPU cycle that instruction took, and takes an NMI if the PPU raised one.
`runFrame()` keeps stepping until the next vblank.

The PPU is caught up only after each whole instruction, so a PPU register access sees the PPU up to
about 21 dots early. That's fine for most games. Cycle-exact vblank/NMI test ROMs will need the CPU
and PPU interleaved more finely (see the plans below).

## Building and running

Visual Studio 2022+ (`6502_emulator.sln`) builds the nestest runner (`main.cpp`). The ROM and log
paths are set at the top of `main()`. It compares every line of `nestest.log` against the CPU state
and stops at the first mismatch.

The tests and tools are standalone. Build them from a *Developer Command Prompt* in the repository
root:

```
cl /nologo /EHsc /std:c++17 /W4 tests\cpu_tests.cpp CPU_6502.cpp /Fe:cpu_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\bus_tests.cpp CPU_6502.cpp NesBus.cpp Ppu.cpp Cartridge.cpp /Fe:bus_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\ppu_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Cartridge.cpp CPU_6502.cpp /Fe:ppu_tests.exe
cl /nologo /EHsc /O2 /std:c++17 /W4 tools\render_frame.cpp Nes.cpp Ppu.cpp NesBus.cpp Cartridge.cpp CPU_6502.cpp /Fe:render_frame.exe
```

Adding `/fsanitize=address` to the test builds turns any out-of-bounds memory access into a hard
failure.

- **`render_frame`:** `render_frame <rom.nes> [frames = 60] [out.png = frame.png]` runs a ROM and
  saves the screen as a PNG.

### Tests

| Test                         | What it covers                                                         |
|------------------------------|------------------------------------------------------------------------|
| `nestest` (`main.cpp`)       | Every documented and undocumented opcode: registers, flags, cycle counts (8,991 log lines) |
| `tests/cpu_tests.cpp`        | Decimal mode (all 262,144 ADC/SBC inputs compared with Bruce Clark's reference), JAM, IRQ timing, PC wrap-around, unstable opcodes |
| `tests/bus_tests.cpp`        | Exactly which bus accesses each kind of instruction makes, the iNES loader, NES memory map, OAM DMA stall |
| `tests/ppu_tests.cpp`        | PPU registers, vblank/NMI timing, frame length, scrolling, sprites, sprite-0 hit, overflow, NMI reaching the CPU |

## Plans

In rough order:

1. **Controllers (`$4016`/`$4017`):** the standard controller's shift register. It's small, and
   it's needed before games (or nestest's own menu) can be played.
2. **Accuracy test ROMs:** blargg's `ppu_vbl_nmi`, `sprite_hit_tests`, `sprite_overflow_tests`,
   `sprdma_and_dmc_dma` and `instr_test-v5`, run automatically like nestest.
3. **Finer CPU/PPU timing:** replace whole-instruction catch-up with per-access timing, so the PPU
   is up to date when the CPU reads `$2002`/`$2007`. Add the CPU's dummy reads, which some test
   ROMs check against `$2007`.
4. **A window:** SDL2 or Win32 output at 60 Hz with keyboard input, so games run in real time.
5. **More mappers:** MMC1 (1), UxROM (2), CNROM (3) and MMC3 (4) together cover most of the
   library. MMC3 needs the PPU to make its sprite pattern fetches at the real dots, because it
   counts scanlines from them.
6. **APU (sound):** pulse, triangle, noise and DMC channels, the frame counter, and IRQs.
7. **Remaining PPU details:** the sprite-overflow hardware bug, the warm-up period after power-on,
   colour emphasis, and `$2007` access during rendering.

## Files

| File | Purpose |
|------|---------|
| `CPU_6502.h/.cpp` | 6502 CPU core |
| `Bus.h` | `Bus` interface and `FlatBus` |
| `NesBus.h/.cpp` | NES CPU memory map, OAM DMA |
| `Cartridge.h/.cpp` | iNES loader, mappers |
| `Ppu.h/.cpp` | Picture processing unit |
| `Nes.h/.cpp` | Console: wires everything together |
| `main.cpp` | nestest runner |
| `tools/render_frame.cpp` | Runs a ROM and saves a frame as PNG |
| `tests/` | Unit tests |
| `Disassembler_6502.cpp` | Opcode descriptions (standalone helper, not built) |
| `web/` | Old browser demo of the CPU core (not maintained) |
