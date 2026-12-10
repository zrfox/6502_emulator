#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

// Turns the APU's output, which can change on any CPU cycle (1.79 MHz), into audio samples.
//
// The output is a staircase. Just picking its value 48,000 times a second would fold everything above
// 24 kHz back into the audible range as harsh, out-of-tune tones. Instead every step is added as a
// band-limited step: a windowed-sinc pulse, placed with sub-sample accuracy, which is summed up
// (integrated) when the samples are read.
//
// After that come the filters on the NES's audio output: high-pass at 90 Hz and 440 Hz, low-pass at 14 kHz.
class AudioSynth
{
public:
    // sampleRate 0 turns the output off
    void setRates(double clockRate, double sampleRate)
    {
        m_baseStep = m_step = sampleRate / clockRate;
        m_time = 0;
        m_level = 0;
        m_highPass90 = m_highPass440 = {};
        m_lowPass = 0;
        m_buffer.assign(sampleRate > 0 ? kCapacity + kTaps + 1 : 0, 0.0f);
        if (!enabled())
            return;

        m_highPass90.factor = highPassFactor(90, sampleRate);
        m_highPass440.factor = highPassFactor(440, sampleRate);
        m_lowPassFactor = static_cast<float>(1 - std::exp(-2 * kPi * 14000 / sampleRate));
        buildKernel();
    }

    // makes slightly more (> 1) or fewer (< 1) samples, to follow the sound card's real speed
    void setAdjustment(double factor) { m_step = m_baseStep * factor; }

    bool enabled() const { return !m_buffer.empty(); }

    // the output changed by `delta` at the current time
    void addStep(float delta)
    {
        const size_t sample = static_cast<size_t>(m_time);
        const size_t phase = static_cast<size_t>((m_time - static_cast<double>(sample)) * kPhases);
        const float* kernel = &m_kernel[phase * kTaps];
        float* out = &m_buffer[sample];
        for (size_t i = 0; i < kTaps; i++)
            out[i] += delta * kernel[i];
    }

    // one clock passes
    void advance()
    {
        m_time += m_step;
        if (m_time >= kCapacity)   // nobody is reading: drop the oldest half
            read(nullptr, kCapacity / 2);
    }

    // samples that are finished: later steps can't change them any more
    size_t available() const { return static_cast<size_t>(m_time); }

    // Moves up to `count` samples to `out` (nullptr discards them). Returns how many there were.
    size_t read(float* out, size_t count)
    {
        count = std::min(count, available());
        if (count == 0)
            return 0;
        for (size_t i = 0; i < count; i++)
        {
            m_level += m_buffer[i];
            float value = m_highPass440.apply(m_highPass90.apply(static_cast<float>(m_level)));
            m_lowPass += m_lowPassFactor * (value - m_lowPass);
            if (out)
                out[i] = m_lowPass;
        }
        std::memmove(m_buffer.data(), m_buffer.data() + count, (m_buffer.size() - count) * sizeof(float));
        std::fill(m_buffer.end() - static_cast<std::ptrdiff_t>(count), m_buffer.end(), 0.0f);
        m_time -= static_cast<double>(count);
        return count;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr size_t kTaps = 32;        // length of one step's pulse, in samples
    static constexpr size_t kPhases = 256;     // positions between two samples
    static constexpr size_t kCapacity = 8192;  // samples

    struct HighPass
    {
        float factor = 0, previousIn = 0, previousOut = 0;
        float apply(float in)
        {
            previousOut = factor * (previousOut + in - previousIn);
            previousIn = in;
            return previousOut;
        }
    };

    static float highPassFactor(double frequency, double sampleRate)
    {
        return static_cast<float>(1 / (1 + 2 * kPi * frequency / sampleRate));
    }

    void buildKernel()
    {
        constexpr double cutoff = 0.42;   // of the sample rate: 20 kHz at 48 kHz
        m_kernel.resize(kPhases * kTaps);
        for (size_t phase = 0; phase < kPhases; phase++)
        {
            double values[kTaps], sum = 0;
            for (size_t i = 0; i < kTaps; i++)
            {
                const double x = static_cast<double>(i) - (kTaps / 2 - 1) - static_cast<double>(phase) / kPhases;
                const double angle = 2 * kPi * cutoff * x;
                const double sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(angle) / angle;
                const double w = 2 * kPi * x / kTaps;
                values[i] = sinc * (0.42 + 0.5 * std::cos(w) + 0.08 * std::cos(2 * w));   // Blackman window
                sum += values[i];
            }
            for (size_t i = 0; i < kTaps; i++)   // sums to 1, so a step ends at exactly its height
                m_kernel[phase * kTaps + i] = static_cast<float>(values[i] / sum);
        }
    }

    double m_baseStep = 0, m_step = 0;   // samples per clock
    double m_time = 0;                   // now, in samples from the start of m_buffer
    double m_level = 0;
    std::vector<float> m_buffer;         // how much the output changes at each sample
    std::vector<float> m_kernel;
    HighPass m_highPass90, m_highPass440;
    float m_lowPass = 0, m_lowPassFactor = 0;
};
