// Self-check for Fft in src/AudioCapture.h: a pure tone lands in its bin.
#include "AudioCapture.h"
HINSTANCE g_hInstance = nullptr;
int main() {
    std::vector<std::complex<float>> a(512);
    for (int i = 0; i < 512; ++i) a[i] = std::sin(6.28318530718f * 20 * i / 512);
    miau::Fft(a);
    if (std::abs(std::abs(a[20]) - 256.0f) > 0.5f || std::abs(a[21]) > 0.01f || std::abs(a[5]) > 0.01f) return 1;
    return 0;
}
