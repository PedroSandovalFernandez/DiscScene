#include "TrayFallbackColor.h"

namespace miau {
namespace {

bool ValidAlbumFolder(const std::filesystem::path& folder) {
    std::error_code ec;
    return !folder.empty() && std::filesystem::is_directory(folder,ec) && !ec;
}

} // namespace

std::filesystem::path TrayFallbackColorPath(const std::filesystem::path& albumFolder) {
    return albumFolder / L".miau-tray-color.ini";
}

bool LoadManualTrayFallbackColor(const std::filesystem::path& albumFolder,TrayFallbackColor& out) {
    out={};
    if(!ValidAlbumFolder(albumFolder)) return false;
    const auto ini=TrayFallbackColorPath(albumFolder);
    std::error_code ec;
    if(!std::filesystem::is_regular_file(ini,ec) || ec) return false;
    if(GetPrivateProfileIntW(L"TrayColor",L"Version",0,ini.c_str())!=1) return false;
    if(GetPrivateProfileIntW(L"TrayColor",L"Manual",0,ini.c_str())!=1) return false;
    const int r=GetPrivateProfileIntW(L"TrayColor",L"R",-1,ini.c_str());
    const int g=GetPrivateProfileIntW(L"TrayColor",L"G",-1,ini.c_str());
    const int b=GetPrivateProfileIntW(L"TrayColor",L"B",-1,ini.c_str());
    if(r<0 || r>255 || g<0 || g>255 || b<0 || b>255) return false;
    out.rgb={static_cast<uint8_t>(r),static_cast<uint8_t>(g),static_cast<uint8_t>(b)};
    out.manual=true;
    out.detected=true;
    return true;
}

bool SaveManualTrayFallbackColor(const std::filesystem::path& albumFolder,COLORREF color) {
    if(!ValidAlbumFolder(albumFolder)) return false;
    const auto ini=TrayFallbackColorPath(albumFolder);
    auto write=[&](const wchar_t* key,int value) {
        return WritePrivateProfileStringW(L"TrayColor",key,std::to_wstring(value).c_str(),ini.c_str())!=FALSE;
    };
    bool ok=true;
    ok&=write(L"Version",1);
    ok&=write(L"Manual",1);
    ok&=write(L"R",GetRValue(color));
    ok&=write(L"G",GetGValue(color));
    ok&=write(L"B",GetBValue(color));
    return ok;
}

bool ClearManualTrayFallbackColor(const std::filesystem::path& albumFolder) {
    if(albumFolder.empty()) return false;
    std::error_code ec;
    const auto ini=TrayFallbackColorPath(albumFolder);
    if(!std::filesystem::exists(ini,ec)) return true;
    return std::filesystem::remove(ini,ec) && !ec;
}

TrayFallbackColor ResolveTrayFallbackColor(const std::filesystem::path& albumFolder) {
    TrayFallbackColor manual{};
    if(LoadManualTrayFallbackColor(albumFolder,manual)) return manual;
    return {};
}

} // namespace miau
