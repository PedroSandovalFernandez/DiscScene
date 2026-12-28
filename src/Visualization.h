#pragma once
#include "Common.h"
#include "ArtworkResolver.h"
#include "Config.h"
#include "OnlineArtworkDownloader.h"
#include "Renderer.h"
#include "D3D11PrototypeRenderer.h"
#include "ArtworkDialog.h"
#include "TrackTransition.h"
#include "TrackInfoReader.h"
#include "Lyrics.h"
#include "apiRemote.h"
#include <future>

namespace miau {

class JewelVisualization final : public IAIMPExtensionEmbeddedVisualization {
public:
    JewelVisualization(IAIMPCore* core, std::shared_ptr<ConfigStore> config);

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppv) override;
    ULONG WINAPI AddRef() override;
    ULONG WINAPI Release() override;

    int WINAPI GetFlags() override;
    HRESULT WINAPI GetMaxDisplaySize(int* width, int* height) override;
    HRESULT WINAPI GetName(IAIMPString** value) override;
    HRESULT WINAPI Initialize(int width, int height) override;
    void WINAPI Finalize() override;
    void WINAPI Click(int x, int y, int button) override;
    void WINAPI Draw(HCANVAS dc, PAIMPVisualData data) override;
    void WINAPI Resize(int newWidth, int newHeight) override;
    // Direct manipulation (standalone window). Click the case: open/close.
    // Hold the CD to pause rotation. Drag around its centre to rotate the label.
    void Pointer(int x, int y);
    void PointerDown(int x, int y);
    void PointerUp(int x, int y);
    void CancelPointer();
    enum class Hit { None, Toolbar, Case, Disc };
    Hit HitTest(int x, int y) const;
    void SetLyricsEnabled(bool on) {
        auto config=config_->Snapshot();
        config.scene.showLyrics=on;
        config_->SaveSettings(config);
    }
    bool LyricsEnabled() const { return config_->Snapshot().scene.showLyrics; }

private:
    ~JewelVisualization();

    void ApplyExecutionState(bool keepAwake);
    void EnforceWindowedVisualization(bool blockFullscreen);
    void UpdateDoubleClickBlocker(HDC dc,bool enabled);
    void RemoveDoubleClickBlocker();
    static LRESULT CALLBACK VisualizationSubclassProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam,UINT_PTR subclassId,DWORD_PTR refData);
    void RefreshArtworkIfNeeded(const ConfigSnapshot& config, bool allowTransition);
    double DeltaSeconds();
    void UpdateView(double dt);


    std::atomic<ULONG> refs_{1};
    IAIMPCore* core_ = nullptr;
    std::shared_ptr<ConfigStore> config_;
    TrackInfoReader trackReader_;
    ArtworkResolver resolver_;
    OnlineArtworkDownloader onlineDownloader_;
    std::unique_ptr<ArtworkDialog> artworkDialog_;
    Renderer renderer_;
    Renderer outgoingRenderer_;
    Renderer frozenRenderer_;
    D3D11PrototypeRenderer d3dRenderer_;
    bool d3dErrorLogged_ = false;
    Logger logger_{ModuleDirectory() / L"DiscScene-render.log"};
    int lastPlayerState_ = -1;
    bool drawErrorLogged_ = false;
    bool executionStateActive_ = false;
    std::chrono::steady_clock::time_point nextFullscreenCheck_{};
    HWND visualizationWindow_ = nullptr;
    bool doubleClickBlockerInstalled_ = false;
    HWND settingsWindow_ = nullptr;
    DWORD lastLeftClickTick_ = 0;
    POINT lastLeftClickPoint_{LONG_MIN,LONG_MIN};
    bool suppressLeftButtonUp_ = false;

    int width_ = 1;
    int height_ = 1;
    double caseAngle_ = 180.0;
    double discAngle_ = 0.0;
    LARGE_INTEGER qpcFrequency_{};
    LARGE_INTEGER lastQpc_{};
    std::chrono::steady_clock::time_point lastTrackPoll_{};
    std::chrono::steady_clock::time_point lastAutomaticArtworkCheck_{};
    std::chrono::steady_clock::time_point pendingSwitchSignalAt_{};
    bool pendingManualSwitch_ = false;
    bool pendingNaturalSwitch_ = false;
    TrackMetadata currentMetadata_{};
    TrackMetadata outgoingMetadata_{};
    std::filesystem::path currentTrack_;
    std::filesystem::path currentFolder_;
    std::chrono::steady_clock::time_point transitionStart_{};
    double transitionStartAngle_ = 0.0;
    bool transitioning_ = false;
    bool lastTickMinimized_ = false;
    bool manualTransition_ = false;
    bool outgoingUsesCurrent_ = true;
    bool transitionArtworkSwapped_ = true;
    bool transitionNeedsArtworkSwap_ = false;
    ArtworkPaths prefetchedTransitionArtwork_;
    uint64_t observedDownloadRevision_ = 0;
    std::chrono::steady_clock::time_point artworkBatchStarted_{}, artworkBatchChanged_{};
    ViewState view_{};
    double openViewElapsed_ = 0.0;
    double openViewStartAngle_ = 0.0;
    float openViewStartLid_ = 0.0f;
    std::chrono::steady_clock::time_point viewTouched_{};
    std::chrono::steady_clock::time_point artworkStatusTouched_{};
    uint64_t artworkCheckTicket_ = 0;
    int artworkMissingBeforeCheck_ = 0;
    bool checkingArtwork_ = false;
    bool refreshingArtwork_ = false;
    bool automaticArtworkActive_ = false;
    uint64_t loadedConfigRevision_ = 0;
    uint64_t loadedDownloadRevision_ = 0;
    uint64_t musicBrainzTicket_ = 0;
    std::filesystem::path musicBrainzFolder_;
    // Back colour correction decodes the whole scan: run it off the render thread.
    std::future<bool> backCorrection_;
    void UpdateLyrics(bool visible,double dt);
    bool lyricsEnabled_ = true;
    std::wstring albumDate_;
    std::filesystem::path lyricsTrack_;   // track seen last
    std::chrono::steady_clock::time_point lyricsTrackSince_{};
    bool lyricsRequested_ = false;
    std::filesystem::path lyricsFetching_; // track the running fetch belongs to
    std::future<LyricLines> lyricsFetch_;
    LyricLines lyrics_;
    void ToggleCaseOpen();
    bool pointerDown_ = false, dragging_ = false, manualPose_ = false;
    Hit dragTarget_ = Hit::None;
    POINT downPoint_{}, lastPoint_{};
    std::chrono::steady_clock::time_point lastTrackChange_{};
    std::set<std::filesystem::path> backCorrectionTried_;
};

} // namespace miau
