#pragma once
#include "Common.h"
#include "Config.h"

namespace miau {

struct ArtworkPaths {
    std::optional<std::filesystem::path> front;
    std::optional<std::filesystem::path> back;
    std::optional<std::filesystem::path> disc;
    std::optional<std::filesystem::path> booklet;
    std::optional<std::filesystem::path> tray;
};

class ArtworkResolver {
public:
    ArtworkPaths Resolve(const std::filesystem::path& folder,
                         const ConfigSnapshot& config) const;

private:
    static std::optional<std::filesystem::path> ResolveOne(
        const std::filesystem::path& folder,
        const std::wstring& configuredName,
        const std::vector<std::wstring>& extensions);
};

} // namespace miau
