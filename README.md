# 6502 / NES emulator

A MOS 6502 CPU emulator in C++17, growing into a Nintendo Entertainment System emulator.

**Status:** the CPU is complete and passes the full `nestest` log, including the undocumented
opcodes and cycle counts. The NES side has a memory bus, a cartridge loader for 17 mappers, a PPU that
renders background and sprites, an APU with all five sound channels, standard controllers, and a
window that plays ROMs in real time with sound, keyboard, gamepads, a light gun, battery saves and save
states.

![nestest's on-screen test menu after pressing Start: every test reports OK](docs/nestest.png)

*nestest's own on-screen test menu, run with a simulated Start press. Every test reports OK.*

## Branches

- **`main`:** solo, hand-written work.
- **`vibe-main`:** the main line for vibe-coded work, written with Claude. It starts from the
  hand-written CPU core (up to commit `8ef6213`). New vibe-coded branches start here and merge back
  here, never into `main`.

## Architecture

```
                 +---------------------------------------------+
                 |  Nes  (Nes.h)  console: steps CPU, catches  |
                 |  the PPU and APU up, delivers NMI and IRQ   |
                 +---------------------------------------------+
                        |                 |                |
                        v                 v                v
  +--------------+   read/write   +--------------+   +-----------+
  |  CPU_6502    |--------------->|   NesBus     |-->|    Ppu    |
  |  (CPU_6502.h)|    Bus&        | + Apu (Apu.h)|   |  (Ppu.h)  |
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
  | `$4016`       | write: strobe both controllers; read: controller 1           |
  | `$4017`       | read: controller 2                                           |
  | `$4000-$4013`, `$4017` writes | APU channels and frame counter (write only)  |
  | `$4015`       | APU channel enables / status                                 |
  | `$4020-$FFFF` | cartridge                                                    |

  Addresses that nothing answers return the last value seen on the data bus ("open bus").

### Cartridge: `Cartridge`

- **Formats:** reads iNES and NES 2.0 images, including trainers, CHR RAM when the image has no CHR
  ROM, the mirroring flags, and headers with junk in bytes 12-15 written by old dumping tools.
- **Mappers:** one subclass of `Cartridge` per board, all in `Mappers.cpp`. An unsupported mapper or a
  malformed file gives a clear error message.

  | Mapper | Board | Example |
  |--------|-------|---------|
  | 0 | NROM | Super Mario Bros. |
  | 1 | MMC1 | The Legend of Zelda |
  | 2 | UxROM | Mega Man |
  | 3 | CNROM | Gradius |
  | 4 | MMC3 | Super Mario Bros. 3 |
  | 5 | MMC5, without its extra sound and vertical split | Castlevania III |
  | 7 | AxROM | Battletoads |
  | 9, 10 | MMC2, MMC4 | Punch-Out!!, Fire Emblem |
  | 11, 34, 66, 71 | Color Dreams, BNROM / NINA-001, GxROM, Camerica | Crystal Mines, Deadly Towers, Gumshoe, Micro Machines |
  | 69 | Sunsoft FME-7, without the 5B's extra sound | Batman: Return of the Joker |
  | 118, 119, 206 | MMC3 relatives | NES Play Action Football, Pin-Bot, Gauntlet |

  The examples say which board a game uses, not that the game was tested. The Legend of Zelda (with its
  battery save), Castlevania III and Duck Hunt (with the light gun) have been tried and work. Most other
  boards have only been checked with unit tests so far.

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
  overflow flag, and sprite-0 hit. Patterns are fetched in dots 257-320 as on hardware, including
  the dummy fetches for unused slots, because MMC3 counts scanlines from them.
- **Output:** `frame()` gives 256×240 colour indices into the 64-colour master palette, and
  `Ppu::masterPalette()` converts them to RGB. Greyscale and the left-column masks are applied.

### APU: `Apu`, `AudioSynth`

- **Channels:** two pulse (duty, envelope, sweep), triangle, noise, and the DMC, which plays delta
  samples from cartridge memory and stalls the CPU 4 cycles for every byte it fetches.
- **Frame counter:** 4-step and 5-step modes, with the frame IRQ. The frame and DMC IRQs reach the
  CPU.
- **Samples:** `setSampleRate()` turns the output on and `readSamples()` collects it. The channels are
  mixed with the hardware's non-linear formula. `AudioSynth` then turns every change of level into a
  band-limited step, so high notes don't alias, and applies the console's output filters (high-pass
  at 90 Hz and 440 Hz, low-pass at 14 kHz).

### Controllers: `Controller`

- **Model:** the standard controller's 8-bit shift register. Writing 1 to `$4016` keeps reloading
  it with the current buttons. Writing 0 freezes it, and each read then returns the next button,
  in the order A, B, Select, Start, Up, Down, Left, Right. After those 8, every read returns 1.
- **Read value:** bit 0 is the button. Bits 5-7 come from open bus (usually `$40`), as on hardware.

### Console: `Nes`

`Nes` owns the bus, the PPU, the APU and the CPU. `step()` runs one CPU instruction and takes an NMI
or IRQ if one is due.
`runFrame()` keeps stepping until the next vblank. `setButtons(port, buttons)` sets the buttons
held on a controller.

Every memory access the CPU makes first advances the PPU 3 dots and the APU 1 cycle, and cycles without
an access are made up at the end of the instruction. `LDA`/`STA` with an absolute address therefore
land on exactly the right cycle. The CPU leaves out the real chip's dummy reads, so indexed stores and
the like land 1-2 cycles early (see the plans below).

`saveState()` and `loadState()` copy the whole console, except the ROMs, to and from a block of bytes.
Each class lists its members once in `serialize()` (`State.h`). States are checked for damage, for
belonging to the same game, and for the emulator version (`StateHeader` in `Nes.cpp`).

### Light gun

`NesBus::zapper()` replaces controller 2. `Ppu::lightAt()` reports light when a bright pixel near the
aim point was drawn within the last 20 scanlines.

### Window: `app/nes_window.cpp`

A plain Win32 program that uses only what comes with Windows. It runs one frame every 1/60.0988 s, paced by a
high-resolution timer, and draws it at the largest whole-number scale that fits the window. Keys are
read from window messages, and a press shorter than one frame still counts for that frame. Left+Right
and Up+Down cancel out, because a real D-pad can't press both.

Sound goes through XAudio2 (`app/AudioPlayer.h`) with about 45 ms queued. The sound card's clock never
quite matches the video timer, so the sample rate is nudged by up to 0.5% to keep that amount steady.

## Playing a ROM

Build the `nes_window` project in `6502_emulator.sln` (right-click it and choose *Set as Startup
Project* to run it with F5). Then drop a `.nes` file on the window, press Ctrl+O, or run
`nes_window <rom.nes>`. See the mapper table above for what can be loaded.

| Button | Player 1    | Player 2 |   | Key    | Action                                  |
|--------|-------------|----------|---|--------|-----------------------------------------|
| D-pad  | Arrows      | W A S D  |   | Ctrl+O | Open a ROM                              |
| A / B  | X / Z       | G / F    |   | Ctrl+R | Reset                                   |
| Start  | Enter       | T        |   | P      | Pause / resume                          |
| Select | Right Shift | R        |   | N      | Pause, then advance one frame per press |
|        |             |          |   | M      | Mute                                    |
|        |             |          |   | Tab    | Fast forward (4x) while held            |
|        |             |          |   | F5 / F8 | Save / load state                      |
|        |             |          |   | L      | Light gun as controller 2: aim and shoot with the mouse |
|        |             |          |   | F11    | Full screen (Esc leaves it)             |

Xbox-compatible gamepads work as well: the first is player 1, the second player 2. A is A, X is B.

Games with a battery save to `<rom name>.sav` next to the ROM, every few seconds and on exit. The save
state goes to `<rom name>.state`; there is one per game.

Emulation stops while the window is being dragged or a menu is open, and carries on afterwards.

## Building and running the tests and tools

The `6502_emulator` project in the same solution builds the nestest runner (`main.cpp`). The ROM and log
paths are set at the top of `main()`. It compares every line of `nestest.log` against the CPU state
and stops at the first mismatch.

The tests and tools are standalone. Build them from a *Developer Command Prompt* in the repository
root:

```
cl /nologo /EHsc /std:c++17 /W4 tests\cpu_tests.cpp CPU_6502.cpp /Fe:cpu_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\bus_tests.cpp CPU_6502.cpp NesBus.cpp Ppu.cpp Apu.cpp Cartridge.cpp Mappers.cpp /Fe:bus_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\ppu_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:ppu_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\apu_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:apu_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\mapper_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:mapper_tests.exe
cl /nologo /EHsc /std:c++17 /W4 tests\board_tests.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:board_tests.exe
cl /nologo /EHsc /O2 /std:c++17 /W4 tools\render_frame.cpp Nes.cpp Ppu.cpp NesBus.cpp Apu.cpp Cartridge.cpp Mappers.cpp CPU_6502.cpp /Fe:render_frame.exe
```

Adding `/fsanitize=address` to the test builds turns any out-of-bounds memory access into a hard
failure.

- **`render_frame`:** `render_frame <rom.nes> [frames = 60] [out.png = frame.png] [button@frame ...] [sound.wav]`
  runs a ROM and saves the screen as a PNG, and optionally the sound as a WAV file.
  - Each `button@frame` holds a controller-1 button (`a b select start up down left right`) for 4
    frames, starting at that frame.
  - For example, `render_frame nestest.nes 240 out.png start@30` runs nestest's whole test suite
    from its menu.

### Tests

| Test                         | What it covers                                                         |
|------------------------------|------------------------------------------------------------------------|
| `nestest` (`main.cpp`)       | Every documented and undocumented opcode: registers, flags, cycle counts (8,991 log lines) |
| `tests/cpu_tests.cpp`        | Decimal mode (all 262,144 ADC/SBC inputs compared with Bruce Clark's reference), JAM, IRQ timing, PC wrap-around, unstable opcodes |
| `tests/bus_tests.cpp`        | Exactly which bus accesses each kind of instruction makes, the iNES loader, NES memory map, controller protocol (including a CPU polling loop), OAM DMA stall |
| `tests/ppu_tests.cpp`        | PPU registers, vblank/NMI timing, frame length, scrolling, sprites, sprite-0 hit, overflow, NMI reaching the CPU |
| `tests/apu_tests.cpp`        | Every channel's units, frame counter and IRQ timing, DMC fetches and stalls, pitch, level and aliasing of the samples |
| `tests/mapper_tests.cpp`     | MMC3 banking, RAM protection, the exact dot of the scanline IRQ, a split-screen program, the cycle CPU accesses land on |
| `tests/board_tests.cpp`      | Banking and IRQs of the other boards, save states with every mapper, the light gun |

## Plans

In rough order:

1. **Accuracy test ROMs:** blargg's `ppu_vbl_nmi`, `sprite_hit_tests`, `sprite_overflow_tests`,
   `sprdma_and_dmc_dma`, `apu_test`, `mmc3_test_2` and `instr_test-v5`, run automatically like nestest.
2. **Cycle-exact CPU accesses:** add the CPU's dummy reads, which some test ROMs check against
   `$2007`. Then every access lands on its real cycle.
3. **Less common cartridges and consoles:** the Japanese VRC and Namco boards, extra sound chips, PAL
   timing, and the Famicom Disk System.
4. **Remaining APU details:** frame counter and register races on the exact cycle, and DMC fetches corrupting controller reads, which some games work around.
5. **Remaining PPU details:** the sprite-overflow hardware bug, the warm-up period after power-on,
   colour emphasis, and `$2007` access during rendering.

## Files

| File | Purpose |
|------|---------|
| `CPU_6502.h/.cpp` | 6502 CPU core |
| `Bus.h` | `Bus` interface and `FlatBus` |
| `NesBus.h/.cpp` | NES CPU memory map, OAM DMA |
| `Cartridge.h/.cpp` | iNES loader, what all cartridges share |
| `Mappers.h/.cpp` | The cartridge boards |
| `State.h` | Save state reader / writer |
| `Ppu.h/.cpp` | Picture processing unit |
| `Apu.h/.cpp` | Audio processing unit |
| `AudioSynth.h` | Band-limited sample generation and output filters |
| `Controller.h` | Standard controller |
| `Nes.h/.cpp` | Console: wires everything together |
| `main.cpp` | nestest runner |
| `app/nes_window.cpp` | Plays a ROM in a window with the keyboard |
| `app/AudioPlayer.h` | Sound output through XAudio2 |
| `tools/render_frame.cpp` | Runs a ROM and saves a frame as PNG and the sound as WAV |
| `tests/` | Unit tests |
| `Disassembler_6502.cpp` | Opcode descriptions (standalone helper, not built) |
| `web/` | Old browser demo of the CPU core (not maintained) |
