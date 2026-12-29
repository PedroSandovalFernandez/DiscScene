#pragma once
#include "Common.h"
#include "UiText.h"

namespace miau {

struct SceneOptions {
    bool showCase=true, showDisc=true, showPanel=true;
    bool showLyrics=true, showInfo=true, showProgress=true, autoRotate=true;
    int barCount=32, barHeight=100, barGap=34, sensitivity=100, smoothing=50;
    bool fixedColor=false;
    COLORREF barColor=RGB(96,172,238);
};

struct ConfigSnapshot {
    Language language = Language::Spanish;
    SceneOptions scene;
    bool useLibrary=false;
    bool saveBesideMusic=false;
    std::wstring frontName = L"cover";
    std::wstring backName = L"back";
    std::wstring discName = L"cd";
    std::wstring bookletName = L"booklet";
    std::wstring trayName = L"tray";
    std::vector<std::wstring> extensions{L"png", L"jpg", L"jpeg", L"bmp"};
    double spineFraction = 0.0433333;

    // Manual artwork calibration. X is a percentage of each target area width;
    // scale is a uniform percentage so source artwork never changes aspect ratio.
    double frontOffsetXPercent = 0.0;
    double frontScalePercent = 100.0;
    double bookletOffsetXPercent = 0.0;
    double bookletScalePercent = 100.0;
    double backOffsetXPercent = 0.0;
    double backScalePercent = 100.0;
    double trayOffsetXPercent = 0.0;
    double trayScalePercent = 100.0;
    double discOffsetXPercent = 0.0;
    double discScalePercent = 100.0;
    int calibrationView = 0; // runtime-only: 0 normal, 1 front, 2 back, 3 inside
    double plasticBorderMm = 2.0;
    double plasticPlateMm = 1.1;
    double plasticOverhangMm = 0.35;
    double caseOutlineScale = 4.0;
    double plasticSweepPower = 1.0; // 0..2, broad front-lid reflection sweep.
    double plasticEdgePower = 1.0; // 0..2, molded edge/side highlights.
    bool keepAwakeWhileActive = true; // Prevent sleep/display-off while visualization is active.
    bool blockVisualizationFullscreen = true; // Force AIMP visualization fullscreen mode back off.
    int renderQualityMode = 1; // 0 = rendimiento, 1 = balanceado, 2 = alta calidad.
    int backgroundVisualizerMode = 0; // 0 = barras, 1 = espejo, 2 = osciloscopio, 3 = apagado.
    bool plasticPresenceEnabled = true;
    int plasticPresence = 65; // 0..100, visible clear-plastic tint over artwork.
    bool caseReflectionsEnabled = true;
    int caseReflections = 75; // 0..100, studio/point reflections on the case.
    bool caseLightEnabled = true;
    int caseLight = 75; // 0..100, local point-light contribution.
    bool backColorCorrectionEnabled = true;
    bool backPlasticFilmEnabled = true;
    bool backReflectionsEnabled = true;
    bool backShellEnabled = true;
    double caseDegreesPerSecond = 10.0;
    double discDegreesPerSecond = 16.0;
    double discLightPower = 1.0; // 0..2, adjusted from the settings slider.
    double discLightSize = 1.0; // 0.25..2, radius of the reflected spotlight.
    bool discRainbowEnabled = true;
    double discRainbowPower = 1.0; // 0..2.
    double discRainbowSize = 1.0; // 0.25..2, scales the band spacing and width.
    double discHalftonePower = 0.15; // 0..1, subtle metal bleed-through under printed ink.
    double discSilverDarkness = 0.75; // 0..1, darkness of unlit metal environment.
    double discNeutralReflection = 1.0; // 0..2, extra reflection on low-chroma artwork.
    double discInkSheenPower = 1.0; // 0..2, satin clearcoat sheen on printed ink.
    double discInkReliefPower = 1.0; // 0..2, subtle raised-ink edge relief.
    double discInkTexturePower = 1.0; // 0..2, microtexture / orange-peel feel for full-coverage ink.
    double discInkLumaReliefPower = 1.0; // 0..2, darker-vs-lighter ink height separation.
    double discInkRoughnessContrastPower = 1.0; // 0..2, roughness contrast between dark/light printed areas.
    double discAnisotropyPower = 1.0; // 0..2, elongated metallic highlight strength.
    double discMetalZonePower = 1.0; // 0..2, inner/outer metallic ring separation.

    bool onlineEnabled = true;
    bool useMusicBrainz = true;
    bool useCoveralia = true;
    std::wstring musicBrainzContact;
    std::wstring artworkRegion; // MusicBrainz release country; empty = every region.
    std::wstring excludedArtworkRegion; // Empty = no exclusion.
    DWORD networkTimeoutMs = 8000;

    uint64_t revision = 0;
};

class ConfigStore {
public:
    explicit ConfigStore(std::filesystem::path iniPath);

    void Load();
    bool SaveSettings(const ConfigSnapshot& values);
    void UpdateArtworkLayoutPreview(const ConfigSnapshot& values);
    void UpdateAppearancePreview(const ConfigSnapshot& values);
    void SetCalibrationView(int view);

    ConfigSnapshot Snapshot() const;
    const std::filesystem::path& Path() const { return iniPath_; }

private:
    static std::vector<std::wstring> ParseExtensions(const std::wstring& text);
    static std::wstring JoinExtensions(const std::vector<std::wstring>& values);
    static std::wstring ReadIniString(const std::filesystem::path& path,
                                      const wchar_t* section,
                                      const wchar_t* key,
                                      const wchar_t* fallback);
    static bool ReadIniBool(const std::filesystem::path& path,
                            const wchar_t* section,
                            const wchar_t* key,
                            bool fallback);

    mutable std::mutex mutex_;
    std::filesystem::path iniPath_;
    ConfigSnapshot config_;
    std::atomic<uint64_t> revision_{1};
};

} // namespace miau
