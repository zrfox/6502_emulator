#!/usr/bin/env sh
# Compile the C++ CPU core + bridge to WebAssembly for the browser demo.
#
# Needs the Emscripten SDK (https://emscripten.org). Set EMSDK to its folder, or
# have em++ on PATH. Writes web/cpu6502.js and web/cpu6502.wasm, which are
# committed so the static host (Cloudflare Pages) needs no build step.
#
#   sh web/build.sh

set -e
cd "$(dirname "$0")/.."

EMXX="em++"
if [ -n "$EMSDK" ]; then
  for candidate in "$EMSDK/upstream/emscripten/em++.exe" "$EMSDK/upstream/emscripten/em++"; do
    [ -f "$candidate" ] && EMXX="$candidate" && break
  done
fi

FUNCS='_cpu_seed,_cpu_memory,_cpu_reset,_cpu_step,_cpu_run,_cpu_halted,_cpu_irq,_cpu_nmi,_cpu_pc,_cpu_a,_cpu_x,_cpu_y,_cpu_sp,_cpu_cycles,_cpu_set_pc,_cpu_clear_cycles,_cpu_status'

"$EMXX" -O2 -std=c++17 CPU_6502.cpp web/bridge.cpp \
  -o web/cpu6502.js \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createCpu6502 \
  -sENVIRONMENT=web \
  -sALLOW_MEMORY_GROWTH=0 \
  -sEXPORTED_FUNCTIONS="$FUNCS" \
  -sEXPORTED_RUNTIME_METHODS=HEAPU8

echo "built web/cpu6502.js and web/cpu6502.wasm"
