#define _CRT_SECURE_NO_WARNINGS

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "CPU_6502.h"   // match your header's filename

struct State {
    uint16_t pc;
    uint8_t a, x, y, p, sp;
    unsigned long long cyc;
};

// Pull PC, A, X, Y, P, SP, CYC out of one nestest.log line
static bool parseLogLine(const std::string& line, State& s) {
    unsigned pc, a, x, y, p, sp;
    unsigned long long cyc;

    if (std::sscanf(line.c_str(), "%4x", &pc) != 1) return false;

    size_t ai = line.find("A:");
    size_t ci = line.find("CYC:");
    if (ai == std::string::npos || ci == std::string::npos) return false;

    if (std::sscanf(line.c_str() + ai, "A:%2x X:%2x Y:%2x P:%2x SP:%2x",
        &a, &x, &y, &p, &sp) != 5) return false;
    if (std::sscanf(line.c_str() + ci, "CYC:%llu", &cyc) != 1) return false;

    s = { (uint16_t)pc, (uint8_t)a, (uint8_t)x, (uint8_t)y,
          (uint8_t)p, (uint8_t)sp, cyc };
    return true;
}

// Pack the flags the way PHP/nestest show them: bit 5 set, B (bit 4) clear
static uint8_t packStatus(const CPU_6502& cpu) {
    return (uint8_t)(
        (cpu.m_carry ? 0x01 : 0) |
        (cpu.m_zero ? 0x02 : 0) |
        (cpu.m_interruptDisable ? 0x04 : 0) |
        (cpu.m_decimal ? 0x08 : 0) |
        0x20 |
        (cpu.m_overflow ? 0x40 : 0) |
        (cpu.m_negative ? 0x80 : 0));
}

static State captureState(const CPU_6502& cpu, unsigned long long cycles) {
    return { cpu.m_programCounter, cpu.m_accumulator, cpu.m_indexRegX,
             cpu.m_indexRegY, packStatus(cpu), cpu.m_stackPtr, cycles };
}

static void printState(const char* label, const State& s) {
    std::printf("%sPC:%04X A:%02X X:%02X Y:%02X P:%02X SP:%02X CYC:%llu\n",
        label, s.pc, s.a, s.x, s.y, s.p, s.sp, s.cyc);
}

int main() {
    const char* romPath = R"(C:\Users\zrfox\Downloads\nestest.nes)";
    const char* logPath = R"(C:\Users\zrfox\Downloads\nestest.log)";
    const bool checkCycles = true;   // set false to ignore cycle counts

    // ---- Load ROM ----
    std::ifstream romFile(romPath, std::ios::binary);
    if (!romFile) {
        std::cerr << "Couldn't open " << romPath << "\n";
        return 1;
    }
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(romFile)),
        std::istreambuf_iterator<char>());

    if (rom.size() < 16 || std::memcmp(rom.data(), "NES\x1A", 4) != 0) {
        std::cerr << "Not a valid iNES file\n";
        return 1;
    }

    size_t prgSize = rom[4] * 16384;
    if (prgSize == 0 || rom.size() < 16 + prgSize) {
        std::cerr << "PRG data missing or truncated\n";
        return 1;
    }

    // ---- Build a 64KB memory image with PRG at $8000, mirrored to fill $8000-$FFFF ----
    std::vector<uint8_t> memory(0x10000, 0);
    for (size_t addr = 0x8000; addr < 0x10000; addr += prgSize)
        std::memcpy(&memory[addr], &rom[16], prgSize);

    // ---- CPU ----
    // Don't call reset(): it would load PC from the reset vector ($C004).
    CPU_6502 cpu;
    cpu.m_decimalModeEnabled = false;   // nestest.log comes from an NES (2A03): no BCD arithmetic
    cpu.assignMemory(memory.data(), memory.size());
    cpu.m_programCounter = 0xC000;
    cpu.m_stackPtr = 0xFD;
    cpu.m_interruptDisable = 1;

    unsigned long long cycles = 7;   // nestest.log starts at CYC:7 (reset sequence)

    // ---- Compare against nestest.log ----
    std::ifstream logFile(logPath);
    if (!logFile) {
        std::cerr << "Couldn't open " << logPath << "\n";
        return 1;
    }

    std::string line, prevLine;
    size_t lineNum = 0;

    while (std::getline(logFile, line)) {
        ++lineNum;
        State expected;
        if (!parseLogLine(line, expected)) continue;

        State actual = captureState(cpu, cycles);

        bool match = expected.pc == actual.pc && expected.a == actual.a &&
            expected.x == actual.x && expected.y == actual.y &&
            expected.p == actual.p && expected.sp == actual.sp &&
            (!checkCycles || expected.cyc == actual.cyc);

        if (!match) {
            std::printf("\nMISMATCH at log line %zu\n\n", lineNum);
            if (!prevLine.empty())
                std::printf("Last instruction executed (likely culprit):\n  %s\n\n",
                    prevLine.c_str());
            std::printf("Expected state:\n  %s\n\n", line.c_str());
            printState("Got:      ", actual);
            printState("Expected: ", expected);
            return 1;
        }

        prevLine = line;
        cycles += cpu.executeInstruction();
    }

    std::printf("All %zu log lines matched.\n", lineNum);
    std::printf("Result bytes: $02 = %02X, $03 = %02X (00 00 = pass)\n",
        cpu.m_memoryMap[0x02], cpu.m_memoryMap[0x03]);
    return 0;
}