#define _CRT_SECURE_NO_WARNINGS

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include "CPU_6502.h"
#include "Cartridge.h"
#include "NesBus.h"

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

    // ---- Load the cartridge and plug it into the NES bus ----
    std::string error;
    std::unique_ptr<Cartridge> cartridge = Cartridge::fromFile(romPath, error);
    if (!cartridge) {
        std::cerr << romPath << ": " << error << "\n";
        return 1;
    }
    NesBus bus;
    bus.insertCartridge(std::move(cartridge));

    // ---- CPU ----
    // Don't call reset(): it would load PC from the reset vector ($C004).
    // nestest's automated mode starts at $C000 instead.
    CPU_6502 cpu(bus);
    cpu.m_decimalModeEnabled = false;   // the NES's 2A03 has no BCD arithmetic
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
        bus.ram()[0x02], bus.ram()[0x03]);
    return 0;
}