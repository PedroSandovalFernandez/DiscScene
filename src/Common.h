#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <set>
#include <thread>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// AIMP 5.40 C++ SDK headers.
#include "apiCore.h"
#include "apiObjects.h"
#include "apiPlugin.h"
#include "apiVisuals.h"

extern HINSTANCE g_hInstance;

namespace miau {

inline std::filesystem::path ModuleDirectory() {
    wchar_t buffer[32768]{};
    const DWORD size = GetModuleFileNameW(g_hInstance, buffer, static_cast<DWORD>(std::size(buffer)));
    if (size == 0 || size >= std::size(buffer)) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buffer).parent_path();
}

inline std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t c) { return !iswspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

inline double Clamp(double v, double lo, double hi) {
    return std::max(lo, std::min(v, hi));
}

inline float Clamp(float v, float lo, float hi) {
    return std::max(lo, std::min(v, hi));
}

inline std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    return s;
}

} // namespace miau
