#pragma once
#include <cstddef>
#include <cstdint>

#include "AudioSynth.h"
#include "Cartridge.h"
#include "State.h"

// The NES audio processing unit (the sound half of the Ricoh 2A03, NTSC).
//
//   $4000-$4003  pulse 1      $4004-$4007  pulse 2      $4008-$400B  triangle
//   $400C-$400F  noise        $4010-$4013  DMC (plays 1-bit delta samples from cartridge memory)
//   $4015        write: channel enables; read: channel status and IRQ flags
//   $4017        write: frame counter mode and IRQ inhibit
//
// clock() advances one CPU cycle. The frame counter divides time into quarter frames (envelopes, the
// triangle's linear counter) and half frames (length counters, sweeps), about 240 and 120 times a second.
//
// Not modelled: the exact-cycle races between register writes and frame counter clocks, and DMC
// fetches corrupting controller reads.
class Apu
{
public:
    static constexpr double kClockRate = 39375000.0 / 22;   // NTSC CPU clock, 1.789773 MHz

    enum Channel { Pulse1, Pulse2, TriangleChannel, NoiseChannel, DmcChannel };

    Apu();

    // where the DMC channel reads its samples (not owned)
    void connectCartridge(Cartridge* cartridge) { m_cartridge = cartridge; }
    void reset();

    // CPU side: $4000-$4013, $4015 and $4017
    void    cpuWrite(uint16_t address, uint8_t value);
    uint8_t readStatus(uint8_t openBus);   // $4015. Clears the frame IRQ flag.

    // one CPU cycle
    void clock();

    // the IRQ line: held for as long as either flag is set
    bool irq() const { return m_frameIrq || m_dmc.irq; }

    // CPU cycles stolen by DMC sample fetches since the last call
    int takeStallCycles() { int cycles = m_stallCycles; m_stallCycles = 0; return cycles; }

    // Sound output: mono samples, roughly -1 to 1. Off (and free) until a sample rate is set.
    void   setSampleRate(double samplesPerSecond);
    void   setRateAdjustment(double factor) { m_synth.setAdjustment(factor); }
    size_t samplesAvailable() const { return m_synth.available(); }
    size_t readSamples(float* out, size_t count) { return m_synth.read(out, count); }

    void serialize(StateStream& state)
    {
        state(m_pulse, m_triangle, m_noise, m_dmc, m_oddCycle);
        state(m_frameCycle, m_frameResetDelay, m_fiveStep, m_irqInhibit, m_frameIrq, m_stallCycles);
    }

    // debugging / tests: what a channel is feeding its DAC right now (0-15, DMC 0-127)
    uint8_t channelOutput(Channel channel) const;

private:
    struct Envelope
    {
        bool    loop = false, constant = false, start = false;
        uint8_t volume = 0, divider = 0, decay = 0;

        void    write(uint8_t value);
        void    clock();
        uint8_t output() const { return constant ? volume : decay; }
    };

    struct LengthCounter
    {
        bool    enabled = false, halt = false;
        uint8_t count = 0;

        void setEnabled(bool on) { enabled = on; if (!on) count = 0; }
        void load(uint8_t value);   // value = the register write, index in bits 3-7
        void clock() { if (count && !halt) count--; }
    };

    struct Pulse
    {
        Envelope      envelope;
        LengthCounter length;
        uint8_t  duty = 0, step = 0;
        uint16_t period = 0, timer = 0;
        bool     sweepEnabled = false, sweepNegate = false, sweepReload = false;
        uint8_t  sweepPeriod = 0, sweepShift = 0, sweepDivider = 0;
        bool     onesComplement = false;   // pulse 1 subtracts one more than pulse 2 when sweeping up

        void    write(int reg, uint8_t value);
        int     sweepTarget() const;
        bool    muted() const { return period < 8 || sweepTarget() > 0x7FF; }
        void    clockSweep();
        void    clockTimer();
        uint8_t output() const;
    };

    struct Triangle
    {
        LengthCounter length;
        bool     control = false, reload = false;
        uint8_t  linearReload = 0, linear = 0, step = 0;
        uint16_t period = 0, timer = 0;

        void    write(int reg, uint8_t value);
        void    clockLinear();
        void    clockTimer();
        uint8_t output() const { return static_cast<uint8_t>(step < 16 ? 15 - step : step - 16); }
    };

    struct Noise
    {
        Envelope      envelope;
        LengthCounter length;
        bool     shortMode = false;
        uint16_t period = 4, timer = 0, shift = 1;

        void    write(int reg, uint8_t value);
        void    clockTimer();
        uint8_t output() const { return (shift & 1) || !length.count ? 0 : envelope.output(); }
    };

    struct Dmc
    {
        bool     irqEnabled = false, loop = false, irq = false;
        uint16_t period = 428, timer = 0;
        uint8_t  level = 0;
        uint16_t sampleAddress = 0xC000, sampleLength = 1;   // as set by the registers
        uint16_t address = 0xC000, bytesLeft = 0;            // where the current sample is
        uint8_t  buffer = 0, shift = 0, bitsLeft = 8;
        bool     bufferFull = false, silent = true;

        void write(int reg, uint8_t value);
        void restart() { address = sampleAddress; bytesLeft = sampleLength; }
        void clockTimer();
    };

    void clockFrameCounter();
    void clockQuarterFrame();
    void clockHalfFrame();
    void fetchDmcSample();
    // what goes into the two DACs, as indexes into their tables
    int  pulseSum() const { return m_pulse[0].output() + m_pulse[1].output(); }
    int  tndSum() const { return 3 * m_triangle.output() + 2 * m_noise.output() + m_dmc.level; }
    void mix();

    Cartridge* m_cartridge = nullptr;

    Pulse    m_pulse[2];
    Triangle m_triangle;
    Noise    m_noise;
    Dmc      m_dmc;

    bool m_oddCycle = false;   // the pulse timers run at half the CPU clock

    // frame counter
    int  m_frameCycle = 0;
    int  m_frameResetDelay = 0;   // a $4017 write restarts the sequence 3-4 cycles later
    bool m_fiveStep = false, m_irqInhibit = false, m_frameIrq = false;

    int m_stallCycles = 0;

    // output
    AudioSynth m_synth;
    float m_pulseTable[31], m_tndTable[203];
    int   m_lastPulse = 0, m_lastTnd = 0;
    float m_lastMix = 0;
};
