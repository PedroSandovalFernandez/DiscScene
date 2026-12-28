#pragma once
// What the PC is playing (WASAPI loopback of the default output), as AIMP-style
// spectrum + waveform for the background visualizer. Any player works.
#include "Common.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <array>
#include <complex>
#include <ksmedia.h>
#include <wrl/client.h>

namespace miau {

// In-place radix-2 FFT; size must be a power of two.
inline void Fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float angle = -6.28318530718f / float(len);
        const std::complex<float> step(std::cos(angle), std::sin(angle));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.0f);
            for (size_t k = 0; k < len / 2; ++k, w *= step) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

class AudioCapture {
    static constexpr int Ring = 2048; // FFT frames: at 44.1-48 kHz the first 256 bins span the musical range
public:
    AudioCapture() : worker_([this] { Run(); }) {}
    ~AudioCapture() { stop_ = true; worker_.join(); }

    // Fills spectrum (256 linear bins, 0 to ~11 kHz) and waveform (the last 512 frames).
    void Snapshot(TAIMPVisualData& out) {
        constexpr int N = Ring, W = AIMP_VISUAL_WAVEFORM_MAX;
        out = {};
        std::vector<float> frames(N * 2);
        {
            std::scoped_lock lock(mutex_);
            // Loopback sends nothing while the PC is silent: let the bars fall.
            if (GetTickCount64() - lastPacket_ > 150) return;
            for (int i = 0; i < N; ++i) {
                const size_t at = (head_ + i) % N;
                frames[i * 2] = ring_[at * 2];
                frames[i * 2 + 1] = ring_[at * 2 + 1];
            }
        }
        std::vector<std::complex<float>> bins(N);
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < N; ++i) {
                if (i >= N - W) out.WaveForm[ch][i - (N - W)] = frames[i * 2 + ch];
                const float hann = 0.5f - 0.5f * std::cos(6.28318530718f * i / (N - 1));
                bins[i] = frames[i * 2 + ch] * hann;
            }
            Fft(bins);
            for (int k = 0; k < AIMP_VISUAL_SPECTRUM_MAX; ++k) out.Spectrum[ch][k] = std::abs(bins[k]) * 4.0f / N *
                std::sqrt(float(k + 1)); // music has less energy up high: lift it so the treble bars move too
        }
    }

private:
    void Run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!stop_) {
            Capture(); // returns when the device goes away (unplugged, output changed in Windows)
            for (int i = 0; i < 20 && !stop_; ++i) Sleep(100);
        }
        CoUninitialize();
    }

    void Capture() {
        using Microsoft::WRL::ComPtr;
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        WAVEFORMATEX* format = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
            FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) ||
            FAILED(client->GetMixFormat(&format))) return;
        // The shared-mode mix format is 32-bit float on every current Windows.
        const bool isFloat = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
            reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        const int channels = format->nChannels;
        const bool ok = isFloat && format->wBitsPerSample == 32 && channels > 0 &&
            SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, format, nullptr)) &&
            SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) && SUCCEEDED(client->Start());
        CoTaskMemFree(format);
        if (!ok) return;
        ComPtr<IMMDevice> current;
        for (int tick = 0; !stop_; ++tick) {
            Sleep(10);
            UINT32 packet = 0;
            while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet) {
                BYTE* data = nullptr;
                UINT32 count = 0;
                DWORD flags = 0;
                if (FAILED(capture->GetBuffer(&data, &count, &flags, nullptr, nullptr))) return;
                const auto* samples = reinterpret_cast<const float*>(data);
                {
                    std::scoped_lock lock(mutex_);
                    for (UINT32 i = 0; i < count; ++i) {
                        const bool silent = flags & AUDCLNT_BUFFERFLAGS_SILENT;
                        ring_[head_ * 2] = silent ? 0.0f : samples[i * channels];
                        ring_[head_ * 2 + 1] = silent ? 0.0f : samples[i * channels + (channels > 1 ? 1 : 0)];
                        head_ = (head_ + 1) % Ring;
                    }
                    lastPacket_ = GetTickCount64();
                }
                capture->ReleaseBuffer(count);
            }
            if (FAILED(capture->GetNextPacketSize(&packet))) return; // device invalidated
            // Follow the output the user picks in Windows (headphones, speakers...).
            if (tick % 100 == 0 && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &current))) {
                LPWSTR a = nullptr, b = nullptr;
                const bool same = SUCCEEDED(device->GetId(&a)) && SUCCEEDED(current->GetId(&b)) && wcscmp(a, b) == 0;
                CoTaskMemFree(a); CoTaskMemFree(b);
                if (!same) return;
            }
        }
    }

    std::mutex mutex_;
    std::array<float, Ring * 2> ring_{};
    size_t head_ = 0;
    ULONGLONG lastPacket_ = 0;
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

} // namespace miau
