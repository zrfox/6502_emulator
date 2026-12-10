#include "Apu.h"

namespace
{
    const uint8_t kLengths[32] = {
        10, 254, 20,  2, 40,  4, 80,  6, 160,  8, 60, 10, 14, 12, 26, 14,
        12,  16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30,
    };

    const uint8_t kDuty[4][8] = {
        { 0, 1, 0, 0, 0, 0, 0, 0 },   // 12.5%
        { 0, 1, 1, 0, 0, 0, 0, 0 },   // 25%
        { 0, 1, 1, 1, 1, 0, 0, 0 },   // 50%
        { 1, 0, 0, 1, 1, 1, 1, 1 },   // 25% inverted
    };

    // in CPU cycles
    const uint16_t kNoisePeriods[16] = {
        4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068,
    };
    const uint16_t kDmcPeriods[16] = {
        428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54,
    };

    // sets the low 8 / high 3 bits of an 11-bit timer period
    void setPeriodLow(uint16_t& period, uint8_t value)
    {
        period = static_cast<uint16_t>((period & 0x700) | value);
    }
    void setPeriodHigh(uint16_t& period, uint8_t value)
    {
        period = static_cast<uint16_t>((period & 0x0FF) | ((value & 7) << 8));
    }
}

// ---------------------------------------------------------------------------
// Shared units
// ---------------------------------------------------------------------------
void Apu::Envelope::write(uint8_t value)
{
    loop = (value & 0x20) != 0;
    constant = (value & 0x10) != 0;
    volume = value & 0x0F;
}

void Apu::Envelope::clock()
{
    if (start)
    {
        start = false;
        decay = 15;
        divider = volume;
    }
    else if (divider > 0)
    {
        divider--;
    }
    else
    {
        divider = volume;
        if (decay > 0)
            decay--;
        else if (loop)
            decay = 15;
    }
}

void Apu::LengthCounter::load(uint8_t value)
{
    if (enabled)
        count = kLengths[value >> 3];
}

// ---------------------------------------------------------------------------
// Pulse
// ---------------------------------------------------------------------------
void Apu::Pulse::write(int reg, uint8_t value)
{
    switch (reg)
    {
    case 0:
        duty = value >> 6;
        envelope.write(value);
        length.halt = envelope.loop;   // one bit, two jobs
        break;
    case 1:
        sweepEnabled = (value & 0x80) != 0;
        sweepPeriod = (value >> 4) & 7;
        sweepNegate = (value & 0x08) != 0;
        sweepShift = value & 7;
        sweepReload = true;
        break;
    case 2:
        setPeriodLow(period, value);
        break;
    case 3:
        setPeriodHigh(period, value);
        length.load(value);
        step = 0;
        envelope.start = true;
        break;
    }
}

int Apu::Pulse::sweepTarget() const
{
    const int change = period >> sweepShift;
    return sweepNegate ? period - change - (onesComplement ? 1 : 0) : period + change;
}

void Apu::Pulse::clockSweep()
{
    // a target above $7FF silences the channel even with the sweep off: see muted()
    if (sweepDivider == 0 && sweepEnabled && sweepShift > 0 && !muted())
    {
        const int target = sweepTarget();
        period = static_cast<uint16_t>(target < 0 ? 0 : target);
    }
    if (sweepDivider == 0 || sweepReload)
    {
        sweepDivider = sweepPeriod;
        sweepReload = false;
    }
    else
    {
        sweepDivider--;
    }
}

void Apu::Pulse::clockTimer()
{
    if (timer > 0)
    {
        timer--;
        return;
    }
    timer = period;
    step = (step + 1) & 7;
}

uint8_t Apu::Pulse::output() const
{
    return length.count && kDuty[duty][step] && !muted() ? envelope.output() : 0;
}

// ---------------------------------------------------------------------------
// Triangle
// ---------------------------------------------------------------------------
void Apu::Triangle::write(int reg, uint8_t value)
{
    switch (reg)
    {
    case 0:
        control = length.halt = (value & 0x80) != 0;
        linearReload = value & 0x7F;
        break;
    case 2:
        setPeriodLow(period, value);
        break;
    case 3:
        setPeriodHigh(period, value);
        length.load(value);
        reload = true;
        break;
    }
}

void Apu::Triangle::clockLinear()
{
    if (reload)
        linear = linearReload;
    else if (linear > 0)
        linear--;
    if (!control)
        reload = false;
}

void Apu::Triangle::clockTimer()
{
    if (timer > 0)
    {
        timer--;
        return;
    }
    timer = period;
    // When stopped it holds its level, so there is no click. Games also "silence" it with a period of
    // 0 or 1, which is far above hearing; holding the level then avoids a needless 56 kHz+ wave.
    if (length.count && linear && period >= 2)
        step = (step + 1) & 31;
}

// ---------------------------------------------------------------------------
// Noise
// ---------------------------------------------------------------------------
void Apu::Noise::write(int reg, uint8_t value)
{
    switch (reg)
    {
    case 0:
        envelope.write(value);
        length.halt = envelope.loop;
        break;
    case 2:
        shortMode = (value & 0x80) != 0;
        period = kNoisePeriods[value & 0x0F];
        break;
    case 3:
        length.load(value);
        envelope.start = true;
        break;
    }
}

void Apu::Noise::clockTimer()
{
    if (timer > 0)
    {
        timer--;
        return;
    }
    timer = static_cast<uint16_t>(period - 1);
    const int feedback = (shift ^ (shift >> (shortMode ? 6 : 1))) & 1;
    shift = static_cast<uint16_t>((shift >> 1) | (feedback << 14));
}

// ---------------------------------------------------------------------------
// DMC
// ---------------------------------------------------------------------------
void Apu::Dmc::write(int reg, uint8_t value)
{
    switch (reg)
    {
    case 0:
        irqEnabled = (value & 0x80) != 0;
        loop = (value & 0x40) != 0;
        period = kDmcPeriods[value & 0x0F];
        if (!irqEnabled)
            irq = false;
        break;
    case 1:
        level = value & 0x7F;
        break;
    case 2:
        sampleAddress = static_cast<uint16_t>(0xC000 + value * 64);
        break;
    case 3:
        sampleLength = static_cast<uint16_t>(value * 16 + 1);
        break;
    }
}

void Apu::Dmc::clockTimer()
{
    if (timer > 0)
    {
        timer--;
        return;
    }
    timer = static_cast<uint16_t>(period - 1);

    if (!silent)
    {
        if (shift & 1)
        {
            if (level <= 125)
                level += 2;
        }
        else if (level >= 2)
        {
            level -= 2;
        }
    }
    shift >>= 1;

    if (--bitsLeft == 0)
    {
        bitsLeft = 8;
        silent = !bufferFull;
        shift = buffer;
        bufferFull = false;
    }
}

// Refills the DMC's one-byte buffer. The CPU is stopped while the byte is read: 4 cycles usually
// (2-3 if it lands on certain CPU writes or another DMA, which isn't modelled).
void Apu::fetchDmcSample()
{
    m_dmc.buffer = m_cartridge ? m_cartridge->cpuRead(m_dmc.address, 0) : 0;
    m_dmc.bufferFull = true;
    m_stallCycles += 4;

    m_dmc.address = m_dmc.address == 0xFFFF ? 0x8000 : static_cast<uint16_t>(m_dmc.address + 1);
    if (--m_dmc.bytesLeft == 0)
    {
        if (m_dmc.loop)
            m_dmc.restart();
        else if (m_dmc.irqEnabled)
            m_dmc.irq = true;
    }
}

// ---------------------------------------------------------------------------
// The APU as a whole
// ---------------------------------------------------------------------------
Apu::Apu()
{
    m_pulse[0].onesComplement = true;

    // The DACs aren't linear, so loud channels push each other down.
    m_pulseTable[0] = m_tndTable[0] = 0;
    for (int i = 1; i < 31; i++)
        m_pulseTable[i] = static_cast<float>(95.52 / (8128.0 / i + 100));
    for (int i = 1; i < 203; i++)
        m_tndTable[i] = static_cast<float>(163.67 / (24329.0 / i + 100));
}

// RESET: silences every channel and restarts the frame counter in its current mode. The other
// registers keep their values.
void Apu::reset()
{
    cpuWrite(0x4015, 0);
    m_triangle.step = 0;
    m_frameIrq = false;
    m_frameCycle = 0;
    m_frameResetDelay = 0;
    m_stallCycles = 0;
}

void Apu::cpuWrite(uint16_t address, uint8_t value)
{
    const int reg = address & 3;
    if (address < 0x4000)
        return;
    if (address < 0x4008)
        m_pulse[(address >> 2) & 1].write(reg, value);
    else if (address < 0x400C)
        m_triangle.write(reg, value);
    else if (address < 0x4010)
        m_noise.write(reg, value);
    else if (address < 0x4014)
        m_dmc.write(reg, value);
    else if (address == 0x4015)
    {
        m_pulse[0].length.setEnabled((value & 0x01) != 0);
        m_pulse[1].length.setEnabled((value & 0x02) != 0);
        m_triangle.length.setEnabled((value & 0x04) != 0);
        m_noise.length.setEnabled((value & 0x08) != 0);
        m_dmc.irq = false;
        if (!(value & 0x10))
            m_dmc.bytesLeft = 0;
        else if (m_dmc.bytesLeft == 0)
            m_dmc.restart();
    }
    else if (address == 0x4017)
    {
        m_fiveStep = (value & 0x80) != 0;
        m_irqInhibit = (value & 0x40) != 0;
        if (m_irqInhibit)
            m_frameIrq = false;
        m_frameResetDelay = m_oddCycle ? 4 : 3;
    }
}

uint8_t Apu::readStatus(uint8_t openBus)
{
    const uint8_t status = static_cast<uint8_t>(
        (m_pulse[0].length.count ? 0x01 : 0) |
        (m_pulse[1].length.count ? 0x02 : 0) |
        (m_triangle.length.count ? 0x04 : 0) |
        (m_noise.length.count ? 0x08 : 0) |
        (m_dmc.bytesLeft ? 0x10 : 0) |
        (openBus & 0x20) |
        (m_frameIrq ? 0x40 : 0) |
        (m_dmc.irq ? 0x80 : 0));
    m_frameIrq = false;
    return status;
}

void Apu::clock()
{
    clockFrameCounter();

    if (m_oddCycle)
    {
        m_pulse[0].clockTimer();
        m_pulse[1].clockTimer();
    }
    m_oddCycle = !m_oddCycle;
    m_triangle.clockTimer();
    m_noise.clockTimer();
    m_dmc.clockTimer();
    if (!m_dmc.bufferFull && m_dmc.bytesLeft)
        fetchDmcSample();

    if (m_synth.enabled())
        mix();
}

// 4-step mode: quarter frames at 7457, 14913, 22371 and 29829 cycles, with an IRQ at the end.
// 5-step mode: the last one comes at 37281 instead, and there is no IRQ.
// Every second quarter frame is also a half frame.
void Apu::clockFrameCounter()
{
    if (m_frameResetDelay && --m_frameResetDelay == 0)
    {
        m_frameCycle = 0;
        if (m_fiveStep)
        {
            clockQuarterFrame();
            clockHalfFrame();
        }
        return;
    }

    m_frameCycle++;
    if (m_frameCycle == 7457 || m_frameCycle == 22371)
    {
        clockQuarterFrame();
    }
    else if (m_frameCycle == 14913 || m_frameCycle == (m_fiveStep ? 37281 : 29829))
    {
        clockQuarterFrame();
        clockHalfFrame();
    }

    if (m_fiveStep)
    {
        if (m_frameCycle >= 37282)
            m_frameCycle = 0;
    }
    else if (m_frameCycle >= 29828)
    {
        if (!m_irqInhibit)
            m_frameIrq = true;   // set on three cycles in a row
        if (m_frameCycle >= 29830)
            m_frameCycle = 0;
    }
}

void Apu::clockQuarterFrame()
{
    m_pulse[0].envelope.clock();
    m_pulse[1].envelope.clock();
    m_noise.envelope.clock();
    m_triangle.clockLinear();
}

void Apu::clockHalfFrame()
{
    for (Pulse& pulse : m_pulse)
    {
        pulse.length.clock();
        pulse.clockSweep();
    }
    m_triangle.length.clock();
    m_noise.length.clock();
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------
void Apu::setSampleRate(double samplesPerSecond)
{
    m_synth.setRates(kClockRate, samplesPerSecond);
    // start from the current level (the triangle rests at 15), so there is no thump
    m_lastPulse = pulseSum();
    m_lastTnd = tndSum();
    m_lastMix = m_pulseTable[m_lastPulse] + m_tndTable[m_lastTnd];
}

void Apu::mix()
{
    const int pulse = pulseSum();
    const int tnd = tndSum();
    if (pulse != m_lastPulse || tnd != m_lastTnd)
    {
        const float level = m_pulseTable[pulse] + m_tndTable[tnd];
        m_synth.addStep(level - m_lastMix);
        m_lastMix = level;
        m_lastPulse = pulse;
        m_lastTnd = tnd;
    }
    m_synth.advance();
}

uint8_t Apu::channelOutput(Channel channel) const
{
    switch (channel)
    {
    case Pulse1:          return m_pulse[0].output();
    case Pulse2:          return m_pulse[1].output();
    case TriangleChannel: return m_triangle.output();
    case NoiseChannel:    return m_noise.output();
    default:              return m_dmc.level;
    }
}
