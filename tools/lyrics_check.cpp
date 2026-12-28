// Self-check for src/Lyrics.h. Link with src/HttpClient.cpp and src/Logger.cpp.
#include "Lyrics.h"
HINSTANCE g_hInstance = nullptr;
int main() {
    using namespace miau;
    const auto l = ParseLrc("[ar:Someone]\n[01:02.50]two\r\n[00:10.00][02:00.00] one\nno stamp\n[00:20.00]\n[bad\n");
    if (l.size() != 4) return 1;
    if (l[0].time != 10.0 || l[0].text != L"one") return 2;
    if (l[1].time != 20.0 || !l[1].text.empty()) return 3;
    if (l[2].time != 62.5 || l[2].text != L"two" || l[3].time != 120.0) return 4;
    if (PlainTitle(L"Sickman (2022 Remaster)") != L"Sickman" || PlainTitle(L"A-ha") != L"A-ha") return 5;
    return 0;
}
