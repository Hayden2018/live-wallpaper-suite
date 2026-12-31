#pragma once

// core/wasapi_audio.h
// Reusable procedural stereo WASAPI audio engine for LiveWallpaperSuite.
// Features:
//   - Low-overhead event-driven stereo float WASAPI stream
//   - Automatic ducking/muting via IAudioSessionManager2 when another app plays audio
//   - True 0% CPU/audio-client idle sleep when disabled, paused, occluded, locked, or 0% volume
//   - Simple FillCallback(float* stereoOut, uint32_t frames, uint32_t sampleRate) for any scene!

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace suite {

class WasapiAudioEngine {
public:
    using FillCallback = std::function<void(float* stereoInterleaved, uint32_t frames, uint32_t sampleRate)>;

    WasapiAudioEngine() = default;
    ~WasapiAudioEngine() { Shutdown(); }

    WasapiAudioEngine(const WasapiAudioEngine&) = delete;
    WasapiAudioEngine& operator=(const WasapiAudioEngine&) = delete;

    // Starts the background WASAPI audio thread with the provided synth callback.
    void Start(FillCallback fillCb);
    void Shutdown();

    void SetEnabled(bool enabled);
    void SetVolume(float volume01);
    void SetSystemPaused(bool paused);

    bool IsEnabled() const { return m_enabled.load(std::memory_order_relaxed); }
    bool IsAutoMuted() const { return m_autoMuted.load(std::memory_order_relaxed); }

private:
    void AudioThreadProc();

    FillCallback m_fillCb;
    void* m_stopEvent = nullptr;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_enabled{false};
    std::atomic<bool> m_systemPaused{false};
    std::atomic<bool> m_autoMuted{false};
    std::atomic<float> m_volume{0.55f};
    std::thread m_thread;
};

} // namespace suite
