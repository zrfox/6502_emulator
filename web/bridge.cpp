// WebAssembly bridge for the browser demo (web/).
//
// Exposes one CPU_6502 to JavaScript through plain C functions. The page reads
// and writes the CPU's own 64 KB memory directly (cpu_memory() is a pointer into
// the WebAssembly heap), so the screen, keyboard and memory viewer need no
// copying. Build with web/build.sh; the CPU core itself is unchanged.

#include <emscripten/emscripten.h>
#include <cstdint>

#include "../CPU_6502.h"

// The demo machine is plain 64 KB of RAM, no NES hardware.
static FlatBus memory;
static CPU_6502 cpu(memory);

// The demo machine around the CPU: before every instruction a fresh random
// byte appears at $FE (xorshift32), so programs can read randomness.
// The page writes the last key pressed to $FF and draws $0200-$05FF.
static uint32_t rngState = 0x6502C0DE;

static void tickMachine() {
    rngState ^= rngState << 13;
    rngState ^= rngState >> 17;
    rngState ^= rngState << 5;
    memory[0xFE] = static_cast<uint8_t>(rngState);
}

extern "C" {

EMSCRIPTEN_KEEPALIVE void cpu_seed(int seed) { rngState = seed ? static_cast<uint32_t>(seed) : 0x6502C0DE; }

// The CPU's 64 KB address space, $0000-$FFFF.
EMSCRIPTEN_KEEPALIVE uint8_t* cpu_memory() { return memory.data(); }

// RESET: registers cleared, PC loaded from the vector at $FFFC/$FFFD.
EMSCRIPTEN_KEEPALIVE void cpu_reset() { cpu.reset(); }

// Run one instruction; returns the cycles it took (the CPU adds them to
// m_totalCycles itself).
EMSCRIPTEN_KEEPALIVE int cpu_step() {
    tickMachine();
    return cpu.executeInstruction();
}

// The demo treats BRK ($00) as "program finished". A JAM opcode freezes the
// CPU until reset, so it counts as halted too.
EMSCRIPTEN_KEEPALIVE int cpu_halted() {
    return cpu.isJammed() || memory[cpu.m_programCounter] == 0x00;
}

// Run instructions until at least `budget` cycles have passed or the CPU halts.
// Returns the cycles used; the caller checks cpu_halted().
EMSCRIPTEN_KEEPALIVE int cpu_run(int budget) {
    int used = 0;
    while (used < budget && !cpu_halted()) {
        used += cpu_step();
    }
    return used;
}

EMSCRIPTEN_KEEPALIVE void cpu_irq() { cpu.irq(); }
EMSCRIPTEN_KEEPALIVE void cpu_nmi() { cpu.nmi(); }

// Registers
EMSCRIPTEN_KEEPALIVE int cpu_pc() { return cpu.m_programCounter; }
EMSCRIPTEN_KEEPALIVE int cpu_a()  { return cpu.m_accumulator; }
EMSCRIPTEN_KEEPALIVE int cpu_x()  { return cpu.m_indexRegX; }
EMSCRIPTEN_KEEPALIVE int cpu_y()  { return cpu.m_indexRegY; }
EMSCRIPTEN_KEEPALIVE int cpu_sp() { return cpu.m_stackPtr; }
EMSCRIPTEN_KEEPALIVE double cpu_cycles() { return static_cast<double>(cpu.m_totalCycles); }
EMSCRIPTEN_KEEPALIVE void cpu_set_pc(int pc) { cpu.m_programCounter = static_cast<uint16_t>(pc); }
EMSCRIPTEN_KEEPALIVE void cpu_clear_cycles() { cpu.m_totalCycles = 0; }

// Status register as NV-BDIZC, with bit 5 set and B clear (as the CPU stores it).
EMSCRIPTEN_KEEPALIVE int cpu_status() {
    return (cpu.m_carry ? 0x01 : 0) | (cpu.m_zero ? 0x02 : 0) |
           (cpu.m_interruptDisable ? 0x04 : 0) | (cpu.m_decimal ? 0x08 : 0) |
           0x20 | (cpu.m_overflow ? 0x40 : 0) | (cpu.m_negative ? 0x80 : 0);
}

}
