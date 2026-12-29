#include "Config.h"
#include <cwchar>
#include <sstream>
#include <cmath>

namespace miau {

namespace {
std::wstring NormalizeRegion(std::wstring value) {
    value=Trim(value);
    std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c){return wchar_t(towupper(c));});
    if(value.size()!=2 || !std::all_of(value.begin(),value.end(),
        [](wchar_t c){return c>=L'A' && c<=L'Z';})) return {};
    return value;
}
double ReadClampedNumber(std::wstring value,double fallback,double minimum,double maximum) {
    std::replace(value.begin(),value.end(),L',',L'.');
    wchar_t* end=nullptr;
    const double parsed=wcstod(value.c_str(),&end);
    if(end==value.c_str() || *end || !std::isfinite(parsed)) return fallback;
    return Clamp(parsed,minimum,maximum);
}
}

ConfigStore::ConfigStore(std::filesystem::path iniPath)
    : iniPath_(std::move(iniPath)) {
    Load();
}

std::wstring ConfigStore::ReadIniString(const std::filesystem::path& path,
                                        const wchar_t* section,
                                        const wchar_t* key,
                                        const wchar_t* fallback) {
    wchar_t buffer[4096]{};
    GetPrivateProfileStringW(section, key, fallback, buffer,
                             static_cast<DWORD>(std::size(buffer)), path.c_str());
    return Trim(buffer);
}

bool ConfigStore::ReadIniBool(const std::filesystem::path& path,
                              const wchar_t* section,
                              const wchar_t* key,
                              bool fallback) {
    const auto value = Lower(ReadIniString(path, section, key, fallback ? L"1" : L"0"));
    return value == L"1" || value == L"true" || value == L"yes" || value == L"on";
}

std::vector<std::wstring> ConfigStore::ParseExtensions(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wstring token;
    std::wstringstream stream(text);
    while (std::getline(stream, token, L';')) {
        token = Lower(Trim(token));
        if (!token.empty() && token.front() == L'.') token.erase(token.begin());
        if (!token.empty() && std::find(out.begin(), out.end(), token) == out.end()) out.push_back(token);
    }
    if (out.empty()) out = {L"png", L"jpg", L"jpeg", L"bmp"};
    return out;
}

std::wstring ConfigStore::JoinExtensions(const std::vector<std::wstring>& values) {
    std::wstring result;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) result += L';';
        result += values[i];
    }
    return result;
}

void ConfigStore::Load() {
    ConfigSnapshot next;
    const auto code = ReadIniString(iniPath_, L"General", L"Language", L"es");
    for (size_t i = 0; i < languageCodes.size(); ++i) {
        if (_wcsicmp(code.c_str(), languageCodes[i]) == 0) next.language = static_cast<Language>(i);
    }
    next.frontName = ReadIniString(iniPath_, L"Artwork", L"Front", L"cover");
    next.backName  = ReadIniString(iniPath_, L"Artwork", L"Back",  L"back");
    next.discName  = ReadIniString(iniPath_, L"Artwork", L"Disc",  L"cd");
    next.bookletName = ReadIniString(iniPath_, L"Artwork", L"Booklet", L"booklet");
    next.trayName = ReadIniString(iniPath_, L"Artwork", L"Tray", L"tray");
    next.extensions = ParseExtensions(ReadIniString(iniPath_, L"Artwork", L"Extensions", L"png;jpg;jpeg;bmp"));
    next.spineFraction = Clamp(_wtof(ReadIniString(iniPath_, L"Artwork", L"SpineFraction", L"0.0433333").c_str()), 0.01, 0.12);
    next.plasticBorderMm = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"BorderMm",L"2.0"),2.0,0.5,6.0);
    next.plasticPlateMm = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"PlateMm",L"1.1"),1.1,0.5,3.0);
    next.plasticOverhangMm = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"OverhangMm",L"0.35"),0.35,0.0,1.5);
    next.caseOutlineScale = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"OutlineScale",L"4.0"),4.0,0.5,4.0);
    next.plasticSweepPower = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"SweepPower",L"1.0"),1.0,0.0,2.0);
    next.plasticEdgePower = ReadClampedNumber(ReadIniString(iniPath_,L"JewelCase",L"EdgeReflectionPower",L"1.0"),1.0,0.0,2.0);
    next.discLightPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"LightPower",L"1.0"),1.0,0.0,2.0);
    next.discLightSize = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"LightSize",L"1.0"),1.0,0.25,2.0);
    next.discRainbowEnabled = ReadIniBool(iniPath_,L"Disc",L"RainbowEnabled",true);
    next.discRainbowPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"RainbowPower",L"1.0"),1.0,0.0,2.0);
    next.discRainbowSize = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"RainbowSize",L"1.0"),1.0,0.25,2.0);
    next.discHalftonePower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"HalftonePower",L"0.15"),0.15,0.0,1.0);
    next.discSilverDarkness = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"SilverDarkness",L"0.75"),0.75,0.0,1.0);
    next.discNeutralReflection = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"NeutralReflection",L"1"),1.0,0.0,2.0);
    next.discInkSheenPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"InkSheenPower",L"1"),1.0,0.0,2.0);
    next.discInkReliefPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"InkReliefPower",L"1"),1.0,0.0,2.0);
    next.discInkTexturePower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"InkTexturePower",L"1"),1.0,0.0,2.0);
    next.discInkLumaReliefPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"InkLumaReliefPower",L"1"),1.0,0.0,2.0);
    next.discInkRoughnessContrastPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"InkRoughnessContrastPower",L"1"),1.0,0.0,2.0);
    next.discAnisotropyPower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"AnisotropyPower",L"1"),1.0,0.0,2.0);
    next.discMetalZonePower = ReadClampedNumber(ReadIniString(iniPath_,L"Disc",L"MetalZonePower",L"1"),1.0,0.0,2.0);

    next.keepAwakeWhileActive = ReadIniBool(iniPath_, L"Behavior", L"KeepAwakeWhileActive", true);
    next.blockVisualizationFullscreen = ReadIniBool(iniPath_, L"Behavior", L"BlockVisualizationFullscreen", true);
    next.renderQualityMode = std::clamp<int>(_wtoi(ReadIniString(iniPath_, L"Behavior", L"RenderQualityMode", L"1").c_str()), 0, 2);
    next.backgroundVisualizerMode = std::clamp<int>(_wtoi(ReadIniString(iniPath_, L"Behavior", L"BackgroundVisualizerMode", L"0").c_str()), 0, 3);
    next.plasticPresenceEnabled = ReadIniBool(iniPath_, L"D3D11Finish", L"PlasticPresenceEnabled", true);
    next.plasticPresence = std::clamp<int>(_wtoi(ReadIniString(iniPath_, L"D3D11Finish", L"PlasticPresence", L"65").c_str()), 0, 100);
    next.caseReflectionsEnabled = ReadIniBool(iniPath_, L"D3D11Finish", L"CaseReflectionsEnabled", true);
    next.caseReflections = std::clamp<int>(_wtoi(ReadIniString(iniPath_, L"D3D11Finish", L"CaseReflections", L"75").c_str()), 0, 100);
    next.caseLightEnabled = ReadIniBool(iniPath_, L"D3D11Finish", L"CaseLightEnabled", true);
    next.caseLight = std::clamp<int>(_wtoi(ReadIniString(iniPath_, L"D3D11Finish", L"CaseLight", L"75").c_str()), 0, 100);
    next.backColorCorrectionEnabled = ReadIniBool(iniPath_, L"D3D11Back", L"ColorCorrection", true);
    next.backPlasticFilmEnabled = ReadIniBool(iniPath_, L"D3D11Back", L"PlasticFilm", true);
    next.backReflectionsEnabled = ReadIniBool(iniPath_, L"D3D11Back", L"Reflections", true);
    next.backShellEnabled = ReadIniBool(iniPath_, L"D3D11Back", L"Shell", true);
    next.caseDegreesPerSecond = Clamp(_wtof(ReadIniString(iniPath_, L"Animation", L"CaseDegPerSec", L"10.0").c_str()), 0.0, 90.0);
    next.discDegreesPerSecond = Clamp(_wtof(ReadIniString(iniPath_, L"Animation", L"DiscDegPerSec", L"16.0").c_str()), 0.0, 180.0);

    next.onlineEnabled = ReadIniBool(iniPath_, L"OnlineArtwork", L"Enabled", true);
    next.useMusicBrainz = ReadIniBool(iniPath_, L"OnlineArtwork", L"MusicBrainz", true);
    next.useCoveralia = ReadIniBool(iniPath_, L"OnlineArtwork", L"Coveralia", true);
    next.useLibrary = ReadIniBool(iniPath_, L"Artwork", L"UseLibrary", false);
    next.saveBesideMusic = next.useLibrary && ReadIniBool(iniPath_, L"Artwork", L"SaveBesideMusic", false);
    auto& scene=next.scene;
    scene.showCase=ReadIniBool(iniPath_,L"Scene",L"Case",true);
    scene.showDisc=ReadIniBool(iniPath_,L"Scene",L"Disc",true);
    scene.showPanel=ReadIniBool(iniPath_,L"Scene",L"Panel",true);
    scene.showLyrics=ReadIniBool(iniPath_,L"Player",L"Lyrics",true);
    scene.showInfo=ReadIniBool(iniPath_,L"Scene",L"Info",true);
    scene.showProgress=ReadIniBool(iniPath_,L"Scene",L"Progress",true);
    scene.autoRotate=ReadIniBool(iniPath_,L"Scene",L"AutoRotate",true);
    scene.fixedColor=ReadIniBool(iniPath_,L"Bars",L"FixedColor",false);
    scene.barColor=GetPrivateProfileIntW(L"Bars",L"Color",scene.barColor,iniPath_.c_str()) & 0xffffff;
    const auto readBar=[&](const wchar_t* key,int value,int low,int high) {
        return std::clamp(int(GetPrivateProfileIntW(L"Bars",key,value,iniPath_.c_str())),low,high);
    };
    scene.barCount=readBar(L"Count",32,8,64);
    scene.barHeight=readBar(L"Height",100,10,130);
    scene.barGap=readBar(L"Gap",34,0,90);
    scene.sensitivity=readBar(L"Sensitivity",100,10,200);
    scene.smoothing=readBar(L"Smoothing",50,0,100);
    next.musicBrainzContact = ReadIniString(iniPath_, L"OnlineArtwork", L"MusicBrainzContact", L"");
    next.artworkRegion = NormalizeRegion(ReadIniString(iniPath_, L"OnlineArtwork", L"Region", L""));
    next.excludedArtworkRegion = NormalizeRegion(ReadIniString(iniPath_, L"OnlineArtwork", L"ExcludeRegion", L""));
    next.networkTimeoutMs = static_cast<DWORD>(Clamp(
        _wtof(ReadIniString(iniPath_, L"OnlineArtwork", L"TimeoutMs", L"8000").c_str()), 2000.0, 30000.0));

    std::scoped_lock lock(mutex_);
    next.revision = ++revision_;
    config_ = std::move(next);
}

bool ConfigStore::SaveSettings(const ConfigSnapshot& v) {
    const std::wstring front = Trim(v.frontName);
    const std::wstring back = Trim(v.backName);
    const std::wstring disc = Trim(v.discName);
    if (front.empty() || back.empty() || disc.empty() || Trim(v.trayName).empty() ||
        Trim(v.bookletName).empty()) return false;
    for(const auto& name:{front,back,disc,Trim(v.trayName),Trim(v.bookletName)})
        if(name.find_first_of(L"\\/:*?\"<>|")!=std::wstring::npos || name==L"." || name==L"..") return false;
    if(!Trim(v.artworkRegion).empty() && NormalizeRegion(v.artworkRegion).empty()) return false;
    if(!Trim(v.excludedArtworkRegion).empty() && NormalizeRegion(v.excludedArtworkRegion).empty()) return false;
    if(!Trim(v.artworkRegion).empty() &&
        NormalizeRegion(v.artworkRegion)==NormalizeRegion(v.excludedArtworkRegion)) return false;

    auto write = [&](const wchar_t* section, const wchar_t* key, const std::wstring& value) {
        return WritePrivateProfileStringW(section, key, value.c_str(), iniPath_.c_str()) != FALSE;
    };
    bool ok = true;
    const auto& scene=v.scene;
    ok &= write(L"Artwork",L"UseLibrary",v.useLibrary?L"1":L"0");
    ok &= write(L"Artwork",L"SaveBesideMusic",v.useLibrary && v.saveBesideMusic?L"1":L"0");
    ok &= write(L"Scene",L"Case",scene.showCase?L"1":L"0");
    ok &= write(L"Scene",L"Disc",scene.showDisc?L"1":L"0");
    ok &= write(L"Scene",L"Panel",scene.showPanel?L"1":L"0");
    ok &= write(L"Player",L"Lyrics",scene.showLyrics?L"1":L"0");
    ok &= write(L"Scene",L"Info",scene.showInfo?L"1":L"0");
    ok &= write(L"Scene",L"Progress",scene.showProgress?L"1":L"0");
    ok &= write(L"Scene",L"AutoRotate",scene.autoRotate?L"1":L"0");
    ok &= write(L"Bars",L"Count",std::to_wstring(scene.barCount));
    ok &= write(L"Bars",L"Height",std::to_wstring(scene.barHeight));
    ok &= write(L"Bars",L"Gap",std::to_wstring(scene.barGap));
    ok &= write(L"Bars",L"Sensitivity",std::to_wstring(scene.sensitivity));
    ok &= write(L"Bars",L"Smoothing",std::to_wstring(scene.smoothing));
    ok &= write(L"Bars",L"FixedColor",scene.fixedColor?L"1":L"0");
    ok &= write(L"Bars",L"Color",std::to_wstring(scene.barColor));
    ok &= write(L"Animation",L"CaseDegPerSec",std::to_wstring(v.caseDegreesPerSecond));
    ok &= write(L"Animation",L"DiscDegPerSec",std::to_wstring(v.discDegreesPerSecond));
    ok &= write(L"Disc",L"RainbowEnabled",v.discRainbowEnabled?L"1":L"0");
    ok &= write(L"Artwork", L"Front", front);
    ok &= write(L"Artwork", L"Back", back);
    ok &= write(L"Artwork", L"Disc", disc);
    ok &= write(L"Artwork", L"Booklet", Trim(v.bookletName));
    ok &= write(L"Artwork", L"Tray", Trim(v.trayName));
    ok &= write(L"Artwork", L"Extensions", JoinExtensions(v.extensions));
    // Manual offsets belonged to the old calibration UI; the 3D model uses
    // neutral artwork placement. Drop persisted offsets when settings are saved.
    WritePrivateProfileStringW(L"ArtworkLayout", nullptr, nullptr, iniPath_.c_str());
    WritePrivateProfileStringW(L"JewelCase", nullptr, nullptr, iniPath_.c_str());
    ok &= write(L"Behavior", L"KeepAwakeWhileActive", v.keepAwakeWhileActive ? L"1" : L"0");
    ok &= write(L"Behavior", L"BlockVisualizationFullscreen", v.blockVisualizationFullscreen ? L"1" : L"0");
    ok &= write(L"Behavior", L"RenderQualityMode", std::to_wstring(std::clamp(v.renderQualityMode,0,2)));
    ok &= write(L"Behavior", L"BackgroundVisualizerMode", std::to_wstring(std::clamp(v.backgroundVisualizerMode,0,3)));
    ok &= write(L"D3D11Finish", L"PlasticPresenceEnabled", v.plasticPresenceEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Finish", L"PlasticPresence", std::to_wstring(std::clamp(v.plasticPresence,0,100)));
    // Front/back broad faces no longer use a configurable base-alpha film.
    // Remove the legacy value so old INIs cannot reintroduce it.
    WritePrivateProfileStringW(L"D3D11Finish", L"ShellOpacity", nullptr, iniPath_.c_str());
    ok &= write(L"D3D11Finish", L"CaseReflectionsEnabled", v.caseReflectionsEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Finish", L"CaseReflections", std::to_wstring(std::clamp(v.caseReflections,0,100)));
    ok &= write(L"D3D11Finish", L"CaseLightEnabled", v.caseLightEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Finish", L"CaseLight", std::to_wstring(std::clamp(v.caseLight,0,100)));
    ok &= write(L"D3D11Back", L"ColorCorrection", v.backColorCorrectionEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Back", L"PlasticFilm", v.backPlasticFilmEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Back", L"Reflections", v.backReflectionsEnabled ? L"1" : L"0");
    ok &= write(L"D3D11Back", L"Shell", v.backShellEnabled ? L"1" : L"0");
    ok &= write(L"OnlineArtwork", L"Enabled", v.onlineEnabled ? L"1" : L"0");
    ok &= write(L"OnlineArtwork", L"MusicBrainz", v.useMusicBrainz ? L"1" : L"0");
    ok &= write(L"OnlineArtwork", L"Coveralia", v.useCoveralia ? L"1" : L"0");
    ok &= write(L"OnlineArtwork", L"MusicBrainzContact", Trim(v.musicBrainzContact));
    ok &= write(L"OnlineArtwork", L"Region", NormalizeRegion(v.artworkRegion));
    ok &= write(L"OnlineArtwork", L"ExcludeRegion", NormalizeRegion(v.excludedArtworkRegion));
    ok &= write(L"OnlineArtwork", L"TimeoutMs", std::to_wstring(std::clamp<DWORD>(v.networkTimeoutMs, 2000, 30000)));
    ok &= write(L"General", L"Language", languageCodes.at(static_cast<size_t>(v.language)));
    if (ok) Load();
    return ok;
}

void ConfigStore::UpdateArtworkLayoutPreview(const ConfigSnapshot& v) {
    std::scoped_lock lock(mutex_);
    config_.frontOffsetXPercent = Clamp(v.frontOffsetXPercent,-40.0,40.0);
    config_.frontScalePercent = Clamp(v.frontScalePercent,50.0,180.0);
    config_.bookletOffsetXPercent = Clamp(v.bookletOffsetXPercent,-40.0,40.0);
    config_.bookletScalePercent = Clamp(v.bookletScalePercent,50.0,180.0);
    config_.backOffsetXPercent = Clamp(v.backOffsetXPercent,-40.0,40.0);
    config_.backScalePercent = Clamp(v.backScalePercent,50.0,180.0);
    config_.trayOffsetXPercent = Clamp(v.trayOffsetXPercent,-40.0,40.0);
    config_.trayScalePercent = Clamp(v.trayScalePercent,50.0,180.0);
    config_.discOffsetXPercent = Clamp(v.discOffsetXPercent,-40.0,40.0);
    config_.discScalePercent = Clamp(v.discScalePercent,50.0,180.0);
}

void ConfigStore::UpdateAppearancePreview(const ConfigSnapshot& v) {
    std::scoped_lock lock(mutex_);
    config_.scene=v.scene;
    config_.caseDegreesPerSecond=v.caseDegreesPerSecond;
    config_.discDegreesPerSecond=v.discDegreesPerSecond;
    config_.discRainbowEnabled=v.discRainbowEnabled;
    config_.renderQualityMode=v.renderQualityMode;
    config_.plasticPresenceEnabled = v.plasticPresenceEnabled;
    config_.plasticPresence = std::clamp(v.plasticPresence,0,100);
    config_.caseReflectionsEnabled = v.caseReflectionsEnabled;
    config_.caseReflections = std::clamp(v.caseReflections,0,100);
    config_.caseLightEnabled = v.caseLightEnabled;
    config_.caseLight = std::clamp(v.caseLight,0,100);
    config_.backColorCorrectionEnabled = v.backColorCorrectionEnabled;
    config_.backPlasticFilmEnabled = v.backPlasticFilmEnabled;
    config_.backReflectionsEnabled = v.backReflectionsEnabled;
    config_.backShellEnabled = v.backShellEnabled;
    config_.backgroundVisualizerMode = std::clamp(v.backgroundVisualizerMode,0,3);
}

void ConfigStore::SetCalibrationView(int view) {
    std::scoped_lock lock(mutex_);
    config_.calibrationView = std::clamp(view,0,3);
}

ConfigSnapshot ConfigStore::Snapshot() const {
    std::scoped_lock lock(mutex_);
    ConfigSnapshot copy = config_;
    copy.revision = revision_.load();
    return copy;
}

} // namespace miau
