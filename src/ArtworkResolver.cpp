#include "ArtworkResolver.h"

namespace miau {

std::optional<std::filesystem::path> ArtworkResolver::ResolveOne(
    const std::filesystem::path& folder,
    const std::wstring& configuredName,
    const std::vector<std::wstring>& extensions) {

    if (configuredName.empty() || folder.empty() || configuredName.find_first_of(L"\\/:")!=std::wstring::npos ||
        configuredName==L"." || configuredName==L"..") return std::nullopt;

    std::filesystem::path configured(configuredName);
    const auto candidate = folder / configured;

    std::error_code ec;
    if (configured.has_extension()) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        return std::nullopt;
    }

    for (const auto& ext : extensions) {
        std::filesystem::path withExt = candidate;
        withExt += L"." + ext;
        ec.clear();
        if (std::filesystem::is_regular_file(withExt, ec)) return withExt;
    }
    return std::nullopt;
}

ArtworkPaths ArtworkResolver::Resolve(const std::filesystem::path& folder,
                                      const ConfigSnapshot& config) const {
    ArtworkPaths out;
    out.front = ResolveOne(folder, config.frontName, config.extensions);
    out.back  = ResolveOne(folder, config.backName,  config.extensions);
    out.disc  = ResolveOne(folder, config.discName,  config.extensions);
    if(!out.disc && Lower(config.discName)==L"cd") out.disc=ResolveOne(folder,L"folder",config.extensions);
    if(!out.front && Lower(config.frontName)==L"cover") out.front=ResolveOne(folder,L"front",config.extensions);
    out.booklet = ResolveOne(folder, config.bookletName, config.extensions);
    out.tray = ResolveOne(folder, config.trayName, config.extensions);
    return out;
}

} // namespace miau
