#pragma once
#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "ole32.lib")

// Plays mono float samples on the default sound device, through XAudio2 (part of Windows 10+).
//
// The video timer and the sound card run on different clocks, so without correction the queue would
// slowly run dry or grow. submit() returns how much faster or slower to make samples (at most 0.5%,
// too little to hear) to keep about kLatency of sound queued.
//
// Without a working sound device everything still runs, silently, and a device is looked for again
// every two seconds.
class AudioPlayer : private IXAudio2EngineCallback
{
public:
    static constexpr int kSampleRate = 48000;
    static constexpr size_t kMaxSamples = 2048;   // per submit()

    AudioPlayer() = default;
    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;
    ~AudioPlayer() { close(); }

    void setMuted(bool muted)
    {
        m_muted = muted;
        if (m_voice)
            m_voice->SetVolume(muted ? 0.0f : 1.0f);
    }

    // queues the samples and returns the rate adjustment to use for the next ones
    double submit(const float* samples, size_t count)
    {
        if (m_failed)
            close();
        if (!m_voice && !open())
            return 1;

        XAUDIO2_VOICE_STATE state;
        m_voice->GetState(&state);
        if (state.BuffersQueued == 0)   // just started, or ran dry (paused, window dragged)
        {
            queue(nullptr, kLatency);
            m_averageQueued = kLatency;
            m_draining = false;
        }
        else
        {
            // what is waiting right now jumps about by a 10 ms block, so use a running average
            const double queued = static_cast<double>(m_submitted - state.SamplesPlayed);
            m_averageQueued += (queued - m_averageQueued) * 0.05;

            // Far too much waiting, usually because the device took a while to start: drop sound until
            // it is back to normal. Adjusting the rate would take many seconds, with the sound lagging.
            if (queued > 1.5 * kLatency || state.BuffersQueued >= kBuffers)
                m_draining = true;
            if (m_draining)
            {
                if (queued > kLatency)
                    return 1;
                m_draining = false;
                m_averageQueued = queued;
            }
        }

        queue(samples, std::min(count, kMaxSamples));
        const double error = (kLatency - m_averageQueued) / kLatency;
        return 1 + 0.005 * std::clamp(error, -1.0, 1.0);
    }

    // samples waiting to be played, on average
    double averageQueued() const { return m_averageQueued; }
    bool   isOpen() const { return m_voice != nullptr; }

private:
    static constexpr size_t kLatency = kSampleRate * 45 / 1000;
    static constexpr size_t kBuffers = 8;         // most that can be queued; one is ~17 ms

    bool open()
    {
        const ULONGLONG now = GetTickCount64();
        if (m_lastAttempt && now - m_lastAttempt < 2000)
            return false;
        m_lastAttempt = now;

        WAVEFORMATEX format = {};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 1;
        format.nSamplesPerSec = kSampleRate;
        format.wBitsPerSample = 32;
        format.nBlockAlign = sizeof(float);
        format.nAvgBytesPerSec = kSampleRate * sizeof(float);

        IXAudio2MasteringVoice* master = nullptr;   // destroyed with the engine
        if (FAILED(XAudio2Create(&m_engine)) ||
            FAILED(m_engine->RegisterForCallbacks(this)) ||
            FAILED(m_engine->CreateMasteringVoice(&master)) ||
            FAILED(m_engine->CreateSourceVoice(&m_voice, &format)) ||
            FAILED(m_voice->Start()))
        {
            close();
            return false;
        }
        m_submitted = 0;
        m_next = 0;
        setMuted(m_muted);
        return true;
    }

    void close()
    {
        if (m_voice)
            m_voice->DestroyVoice();
        m_voice = nullptr;
        if (m_engine)
            m_engine->Release();
        m_engine = nullptr;
        m_failed = false;
    }

    // XAudio2 plays straight from the memory it is given. At most kBuffers + 1 are ever queued (the
    // silence counts as one), so with one more than that the buffer being filled is always free.
    void queue(const float* samples, size_t count)
    {
        if (count == 0)
            return;
        float* buffer = m_buffers[m_next];
        m_next = (m_next + 1) % (kBuffers + 2);
        if (samples)
            std::copy(samples, samples + count, buffer);
        else
            std::fill(buffer, buffer + count, 0.0f);

        XAUDIO2_BUFFER description = {};
        description.AudioBytes = static_cast<UINT32>(count * sizeof(float));
        description.pAudioData = reinterpret_cast<const BYTE*>(buffer);
        if (SUCCEEDED(m_voice->SubmitSourceBuffer(&description)))
            m_submitted += count;
    }

    // IXAudio2EngineCallback, called on the audio thread
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override { m_failed = true; }   // e.g. device unplugged

    IXAudio2*            m_engine = nullptr;
    IXAudio2SourceVoice* m_voice = nullptr;
    std::atomic<bool>    m_failed{ false };
    ULONGLONG            m_lastAttempt = 0;
    bool                 m_muted = false;

    uint64_t m_submitted = 0;       // samples, since the voice was created
    double   m_averageQueued = 0;
    bool     m_draining = false;
    size_t   m_next = 0;
    float    m_buffers[kBuffers + 2][std::max(kMaxSamples, kLatency)] = {};
};
