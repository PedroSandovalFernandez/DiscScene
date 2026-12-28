#pragma once
#include "Common.h"
#include "Config.h"

namespace miau {

class SettingsDialog {
public:
    static void Show(HWND parent, const std::shared_ptr<ConfigStore>& config);
    static HWND ShowModeless(const std::shared_ptr<ConfigStore>& config);
};

} // namespace miau
