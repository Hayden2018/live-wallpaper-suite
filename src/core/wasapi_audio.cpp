// core/wasapi_audio.cpp
// Reusable procedural stereo WASAPI audio engine with IAudioSessionManager2
// auto-ducking and 0-CPU idle Stop()/Reset() sleep.

#include "core/wasapi_audio.h"

#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

bool IsOtherAppPlayingAudio(IMMDevice* device, DWORD myPid) {
    if (!device) return false;
    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(mgr.GetAddressOf())))) {
        return false;
    }
    ComPtr<IAudioSessionEnumerator> enumerator;
    if (FAILED(mgr->GetSessionEnumerator(&enumerator)) || !enumerator) return false;

    int count = 0;
    if (FAILED(enumerator->GetCount(&count))) return false;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) continue;
        AudioSessionState state = AudioSessionStateInactive;
        if (FAILED(ctrl->GetState(&state)) || state != AudioSessionStateActive) continue;

        ComPtr<IAudioSessionControl2> ctrl2;
        if (SUCCEEDED(ctrl.As(&ctrl2)) && ctrl2) {
            if (ctrl2->IsSystemSoundsSession() == S_OK) continue;
            DWORD pid = 0;
            if (SUCCEEDED(ctrl2->GetProcessId(&pid)) && pid == myPid) continue;
        }
        ComPtr<IAudioMeterInformation> meter;
        if (SUCCEEDED(ctrl.As(&meter)) && meter) {
            float peak = 0.0f;
            if (SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.002f) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

void WasapiAudioEngine::Start(FillCallback fillCb) {
    if (m_running.load()) return;
    m_fillCb = std::move(fillCb);
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_running.store(true);
    m_thread = std::thread(&WasapiAudioEngine::AudioThreadProc, this);
}

void WasapiAudioEngine::Shutdown() {
    m_running.store(false);
    if (m_stopEvent) SetEvent(static_cast<HANDLE>(m_stopEvent));
    if (m_thread.joinable()) m_thread.join();
    if (m_stopEvent) {
        CloseHandle(static_cast<HANDLE>(m_stopEvent));
        m_stopEvent = nullptr;
    }
    m_fillCb = nullptr;
    m_autoMuted.store(false);
}

void WasapiAudioEngine::SetEnabled(bool enabled) {
    m_enabled.store(enabled, std::memory_order_relaxed);
}

void WasapiAudioEngine::SetVolume(float volume01) {
    m_volume.store(std::clamp(volume01, 0.0f, 1.0f), std::memory_order_relaxed);
}

void WasapiAudioEngine::SetSystemPaused(bool paused) {
    m_systemPaused.store(paused, std::memory_order_relaxed);
}

void WasapiAudioEngine::AudioThreadProc() {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didComInit = SUCCEEDED(coHr);
    const DWORD myPid = GetCurrentProcessId();

    DWORD taskIdx = 0;
    HANDLE avrtHandle = AvSetMmThreadCharacteristicsW(L"Audio", &taskIdx);

    ComPtr<IMMDeviceEnumerator> devEnum;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> audioClient;
    ComPtr<IAudioRenderClient> renderClient;
    HANDLE hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    UINT32 bufferFrames = 0;
    UINT32 sampleRate = 48000;
    UINT32 channels = 2;
    bool isFloat = true;
    bool clientInitialized = false;
    bool clientRunning = false;

    auto releaseClient = [&]() {
        if (audioClient && clientRunning) {
            audioClient->Stop();
            audioClient->Reset();
        }
        clientRunning = false;
        clientInitialized = false;
        renderClient.Reset();
        audioClient.Reset();
        device.Reset();
    };

    auto initClient = [&]() -> bool {
        releaseClient();
        if (!devEnum) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devEnum)))) {
                return false;
            }
        }
        if (FAILED(devEnum->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) return false;
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(audioClient.GetAddressOf())))) {
            return false;
        }
        WAVEFORMATEX* mixFmt = nullptr;
        if (FAILED(audioClient->GetMixFormat(&mixFmt)) || !mixFmt) return false;

        sampleRate = mixFmt->nSamplesPerSec;
        channels   = std::max<UINT32>(1, mixFmt->nChannels);
        isFloat    = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->cbSize >= 22) {
            auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mixFmt);
            isFloat = IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
        }

        REFERENCE_TIME hnsDur = 400000; // 40ms low-latency buffer
        HRESULT hr = audioClient->Initialize(
            AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hnsDur, 0, mixFmt, nullptr);
        CoTaskMemFree(mixFmt);
        if (FAILED(hr)) return false;

        if (FAILED(audioClient->SetEventHandle(hEvent))) return false;
        if (FAILED(audioClient->GetBufferSize(&bufferFrames))) return false;
        if (FAILED(audioClient->GetService(IID_PPV_ARGS(&renderClient)))) return false;

        clientInitialized = true;
        return true;
    };

    ULONGLONG lastOtherCheckMs = 0;
    bool otherPlaying = false;
    float smoothGain = 0.0f;
    std::vector<float> stereoBuf;

    auto idleWait = [&](DWORD ms) {
        if (m_stopEvent) WaitForSingleObject(static_cast<HANDLE>(m_stopEvent), ms);
        else Sleep(ms);
    };

    while (m_running.load(std::memory_order_relaxed)) {
        const bool enabled = m_enabled.load(std::memory_order_relaxed);
        const bool paused  = m_systemPaused.load(std::memory_order_relaxed);
        const float vol    = m_volume.load(std::memory_order_relaxed);

        // True 0-CPU idle sleep when disabled, paused, or 0% volume (wakes instantaneously on Shutdown!)
        if (!enabled || paused || vol <= 0.001f) {
            if (clientRunning && audioClient) {
                audioClient->Stop();
                audioClient->Reset();
                clientRunning = false;
            }
            smoothGain = 0.0f;
            m_autoMuted.store(false, std::memory_order_relaxed);
            idleWait(180);
            continue;
        }

        if (!clientInitialized) {
            if (!initClient()) {
                idleWait(400);
                continue;
            }
        }

        ULONGLONG nowMs = GetTickCount64();
        if (nowMs - lastOtherCheckMs >= 350) {
            lastOtherCheckMs = nowMs;
            otherPlaying = IsOtherAppPlayingAudio(device.Get(), myPid);
            m_autoMuted.store(otherPlaying, std::memory_order_relaxed);
        }

        if (otherPlaying && smoothGain <= 0.0005f) {
            if (clientRunning && audioClient) {
                audioClient->Stop();
                audioClient->Reset();
                clientRunning = false;
            }
            idleWait(200);
            continue;
        }

        if (!clientRunning) {
            if (FAILED(audioClient->Start())) {
                releaseClient();
                idleWait(250);
                continue;
            }
            clientRunning = true;
        }

        HANDLE waitHandles[2] = { hEvent, static_cast<HANDLE>(m_stopEvent) };
        DWORD waitRes = m_stopEvent
            ? WaitForMultipleObjects(2, waitHandles, FALSE, 120)
            : WaitForSingleObject(hEvent, 120);
        if (waitRes != WAIT_OBJECT_0) continue;

        UINT32 padding = 0;
        HRESULT hr = audioClient->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            releaseClient();
            continue;
        }
        UINT32 framesToWrite = (bufferFrames > padding) ? (bufferFrames - padding) : 0;
        if (framesToWrite == 0) continue;

        BYTE* rawOut = nullptr;
        hr = renderClient->GetBuffer(framesToWrite, &rawOut);
        if (FAILED(hr) || !rawOut) {
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) releaseClient();
            continue;
        }

        stereoBuf.resize(static_cast<size_t>(framesToWrite) * 2);
        std::memset(stereoBuf.data(), 0, stereoBuf.size() * sizeof(float));
        if (m_fillCb) {
            m_fillCb(stereoBuf.data(), framesToWrite, sampleRate);
        }

        const float targetGain = otherPlaying ? 0.0f : (vol * vol); // perceptual volume curve
        const float gainStep = 1.0f / std::max(1.0f, static_cast<float>(sampleRate) * 0.08f);

        if (isFloat) {
            auto* outF = reinterpret_cast<float*>(rawOut);
            for (UINT32 f = 0; f < framesToWrite; ++f) {
                if (smoothGain < targetGain) smoothGain = std::min(targetGain, smoothGain + gainStep);
                else if (smoothGain > targetGain) smoothGain = std::max(targetGain, smoothGain - gainStep);

                float l = std::clamp(stereoBuf[f * 2 + 0] * smoothGain, -0.98f, 0.98f);
                float r = std::clamp(stereoBuf[f * 2 + 1] * smoothGain, -0.98f, 0.98f);
                if (channels == 1) {
                    outF[f] = 0.5f * (l + r);
                } else {
                    outF[f * channels + 0] = l;
                    outF[f * channels + 1] = r;
                    for (UINT32 c = 2; c < channels; ++c) outF[f * channels + c] = 0.0f;
                }
            }
        } else {
            auto* outI = reinterpret_cast<int16_t*>(rawOut);
            for (UINT32 f = 0; f < framesToWrite; ++f) {
                if (smoothGain < targetGain) smoothGain = std::min(targetGain, smoothGain + gainStep);
                else if (smoothGain > targetGain) smoothGain = std::max(targetGain, smoothGain - gainStep);

                float l = std::clamp(stereoBuf[f * 2 + 0] * smoothGain, -0.98f, 0.98f);
                float r = std::clamp(stereoBuf[f * 2 + 1] * smoothGain, -0.98f, 0.98f);
                if (channels == 1) {
                    outI[f] = static_cast<int16_t>(0.5f * (l + r) * 32767.0f);
                } else {
                    outI[f * channels + 0] = static_cast<int16_t>(l * 32767.0f);
                    outI[f * channels + 1] = static_cast<int16_t>(r * 32767.0f);
                    for (UINT32 c = 2; c < channels; ++c) outI[f * channels + c] = 0;
                }
            }
        }

        renderClient->ReleaseBuffer(framesToWrite, 0);
    }

    releaseClient();
    if (hEvent) CloseHandle(hEvent);
    if (avrtHandle) AvRevertMmThreadCharacteristics(avrtHandle);
    if (didComInit) CoUninitialize();
}

} // namespace suite
