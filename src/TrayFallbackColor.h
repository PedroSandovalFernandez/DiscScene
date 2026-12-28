#pragma once
#include "Common.h"
#include <array>

namespace miau {

struct TrayFallbackColor {
    std::array<uint8_t,3> rgb{10,11,12};
    bool manual=false;
    bool detected=false;
};

std::filesystem::path TrayFallbackColorPath(const std::filesystem::path& albumFolder);
bool LoadManualTrayFallbackColor(const std::filesystem::path& albumFolder,TrayFallbackColor& out);
bool SaveManualTrayFallbackColor(const std::filesystem::path& albumFolder,COLORREF color);
bool ClearManualTrayFallbackColor(const std::filesystem::path& albumFolder);
TrayFallbackColor ResolveTrayFallbackColor(const std::filesystem::path& albumFolder);

} // namespace miau
