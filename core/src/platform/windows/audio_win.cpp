// EUM Emulator - WASAPI low-latency sink (reference implementation used by the
// patched `audiodev wasapi` inside our QEMU fork).
// The guest writes 48 kHz/S16 stereo into a shared ring; the audio engine pulls
// it and, critically, *drives the clock*: video pacing follows vsync while the
// audio clock is the master for the timer so the two never drift apart.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>

#include "eum/win.hpp"

#include "eum/ring.hpp"

using Microsoft::WRL::ComPtr;

namespace eum::win {

struct WasapiConfig {
    int sample_rate = 48'000;
    int channels = 2;
    int bits = 16;
    // 10 ms is the sweet spot on Windows: below it, shared-mode scheduling
    // noise appears as crackles; above it, audio lags behind the crosshair.
    int period_ms = 10;
    bool exclusive = false;
};

class WasapiSink {
public:
    // The guest -> host ring: 8 periods of slack, no allocations afterwards.
    using Ring = SpscRing<std::int16_t, 1 << 15>;

    explicit WasapiSink(Ring* ring) : ring_(ring) {}
    ~WasapiSink() { stop(); }

    bool start(const WasapiConfig& cfg) {
        cfg_ = cfg;
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&enumerator)))) {
            return false;
        }
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device_))) return false;
        if (FAILED(device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(client_.GetAddressOf())))) {
            return false;
        }

        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = static_cast<WORD>(cfg_.channels);
        fmt.nSamplesPerSec = static_cast<DWORD>(cfg_.sample_rate);
        fmt.wBitsPerSample = static_cast<WORD>(cfg_.bits);
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * fmt.wBitsPerSample / 8);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        format_ = fmt;

        const REFERENCE_TIME dur = static_cast<REFERENCE_TIME>(cfg_.period_ms) * 10'000;
        const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        // Exclusive mode is selected through the share mode, not a stream flag.
        const AUDCLNT_SHAREMODE share_mode =
            cfg_.exclusive ? AUDCLNT_SHAREMODE_EXCLUSIVE : AUDCLNT_SHAREMODE_SHARED;

        // IAudioClient3 gives a real low-latency shared stream on Win10 1703+;
        // fall back to the classic path when the driver refuses the period.
        ComPtr<IAudioClient3> client3;
        if (SUCCEEDED(client_.As(&client3)) && !cfg_.exclusive) {
            UINT32 default_period = 0, fundamental = 0, min_period = 0, max_period = 0;
            if (SUCCEEDED(client3->GetSharedModeEnginePeriod(&format_, &default_period, &fundamental,
                                                             &min_period, &max_period))) {
                const UINT32 frames = static_cast<UINT32>(cfg_.sample_rate / 1000 * cfg_.period_ms);
                const UINT32 requested = (frames < min_period) ? min_period
                                         : (frames > max_period) ? max_period
                                                                 : frames;
                if (SUCCEEDED(client3->InitializeSharedAudioStream(
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK, requested, &format_, nullptr))) {
                    low_latency_ = true;
                }
            }
        }
        if (!low_latency_) {
            if (FAILED(client_->Initialize(share_mode, flags, dur, dur, &format_, nullptr))) {
                return false;
            }
        }

        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event_ == nullptr) return false;
        if (FAILED(client_->SetEventHandle(event_))) return false;

        // Audio clock: the number of frames the engine has consumed is the
        // only trustworthy reference for A/V sync.
        if (FAILED(client_->GetService(IID_PPV_ARGS(render_.GetAddressOf())))) return false;
        client_->GetBufferSize(&buffer_frames_);
        running_.store(true, std::memory_order_release);
        thread_ = std::thread(&WasapiSink::loop, this);
        return true;
    }

    void stop() {
        running_.store(false, std::memory_order_release);
        if (thread_.joinable()) thread_.join();
        if (client_) client_->Stop();
        if (event_ != nullptr) {
            CloseHandle(event_);
            event_ = nullptr;
        }
    }

    std::uint64_t frames_presented() const { return frames_; }
    bool low_latency() const { return low_latency_; }

private:
    void loop() {
        if (FAILED(client_->Start())) return;
        while (running_.load(std::memory_order_acquire)) {
            if (WaitForSingleObject(event_, 50) != WAIT_OBJECT_0) continue;

            BYTE* data = nullptr;
            const UINT32 frames = buffer_frames_ > 0 ? buffer_frames_
                                                     : static_cast<UINT32>(cfg_.sample_rate / 100);
            if (FAILED(render_->GetBuffer(frames, &data)) || data == nullptr) {
                ++underruns_;
                continue;
            }

            const std::size_t samples =
                static_cast<std::size_t>(frames) * static_cast<std::size_t>(cfg_.channels);
            auto* out = reinterpret_cast<std::int16_t*>(data);
            for (std::size_t i = 0; i < samples; ++i) {
                std::int16_t s = 0;
                if (!ring_->pop(s)) {
                    // Underrun: emit silence rather than stalling the engine.
                    ++underruns_;
                    s = 0;
                }
                out[i] = s;
            }
            render_->ReleaseBuffer(frames, 0);
            frames_ += frames;
        }
        client_->Stop();
    }

    Ring* ring_;
    WasapiConfig cfg_{};
    WAVEFORMATEX format_{};
    ComPtr<IMMDevice> device_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    HANDLE event_ = nullptr;
    UINT32 buffer_frames_ = 0;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool low_latency_ = false;
    std::uint64_t frames_ = 0;
    std::uint64_t underruns_ = 0;
};

}  // namespace eum::win
#endif  // _WIN32
