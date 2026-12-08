# Browser demo

The C++ CPU core (`CPU_6502.cpp`), compiled to WebAssembly and driven by a small
static page: pick a sample program, run or step it, and watch the registers,
flags, memory and source.

| file | job |
| --- | --- |
| `bridge.cpp` | C functions the page calls (`cpu_step`, `cpu_run`, registers, a pointer to the 64 KB memory), plus the demo machine's random byte at `$FE` |
| `build.sh` | compiles `CPU_6502.cpp` + `bridge.cpp` to `cpu6502.js` / `cpu6502.wasm` with Emscripten |
| `cpu6502.js`, `cpu6502.wasm` | build output, committed so the host needs no build step |
| `assembler.js` | two-pass assembler for the samples, and the disassembler behind "Next:" |
| `programs.js` | the sample programs |
| `app.js`, `index.html`, `style.css` | the page |

## The demo machine

- Programs are assembled to `$0600`; the reset vector points there.
- Screen: 32×32 pixels at `$0200`–`$05FF`, one byte per pixel, low 4 bits pick a color.
- `$FE`: a new random byte before every instruction.
- `$FF`: the last key pressed on the focused screen, as lowercase ASCII (arrow keys arrive as `w a s d`).
- `BRK` stops the program.

## Building

Install the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html), then:

```
EMSDK=/path/to/emsdk sh web/build.sh
```

Serve the folder over HTTP (WebAssembly and modules don't load from `file://`):

```
python -m http.server 4175 --directory web
```

## Accuracy

Compiling `main.cpp` with Emscripten and running it in Node matches the first
5,004 lines of `nestest.log` (registers, flags and cycle counts), which covers
all of the official instruction set. It stops at the first unofficial opcode,
which the core doesn't implement.
