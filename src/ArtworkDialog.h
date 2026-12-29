#pragma once
#include "Common.h"
#include <functional>
#include "Config.h"
#include "OnlineArtworkDownloader.h"
#include "Renderer.h"
#include "TrackInfoReader.h"

namespace miau {

class ArtworkDialog {
public:
    ArtworkDialog(OnlineArtworkDownloader& downloader,
                  std::shared_ptr<ConfigStore> config,
                  Logger& logger,
                  std::function<void(const std::wstring&, ArtworkPart)> onArtworkChanged);
    ~ArtworkDialog();

    ArtworkDialog(const ArtworkDialog&) = delete;
    ArtworkDialog& operator=(const ArtworkDialog&) = delete;

    static std::optional<ArtworkSearchTerms> PromptSearch(HWND owner,const TrackMetadata& metadata,
                                                        const std::filesystem::path& folder);
    void Show(const TrackMetadata& metadata,const std::filesystem::path& folder);
    void Close();
    bool IsOpen() const { return hwnd_ != nullptr; }
    static LRESULT CALLBACK WndProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam);

private:
    LRESULT HandleMessage(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam);
    void RefreshView(bool requestPage=true);
    void HandleClick(int x,int y);
    void SwitchPart(ArtworkPart part);
    void SaveChanges();
    void UpdateTitle();
    void LayoutSearch();
    void Search();
    void EnsureBackBuffer(HDC reference,int width,int height);
    void DestroyBackBuffer();
    void InvalidateGalleryArea(bool previews,bool tiles,bool status);
    RECT CropImageRect() const;
    void DrawCropEditor(HDC dc);
    void MoveCropCenter(int x,int y);
    void ScaleCrop(float factor);

    OnlineArtworkDownloader& downloader_;
    std::shared_ptr<ConfigStore> config_;
    Logger& logger_;
    std::function<void(const std::wstring&, ArtworkPart)> onArtworkChanged_;
    Renderer renderer_;
    HWND hwnd_=nullptr;
    HWND albumEdit_=nullptr,artistEdit_=nullptr,searchButton_=nullptr;
    std::array<bool,5> recycle_{};
    TrackMetadata metadata_{};
    std::filesystem::path folder_;
    ViewState view_{};
    ConfigSnapshot configSnapshot_{};
    uint64_t lastRevision_=0;
    uint64_t saveTicket_=0;
    bool waitingForSave_=false;
    bool hadLiveStatus_=false;
    HDC backDc_=nullptr;
    HBITMAP backBitmap_=nullptr;
    HBITMAP backOldBitmap_=nullptr;
    int backWidth_=0;
    int backHeight_=0;
    ULONGLONG lastVisualCommit_=0;
    struct BarcodeCacheEntry {
        std::filesystem::file_time_type writeTime{};
        uintmax_t fileSize=0;
        int8_t detected=-1;
    };
    std::map<std::filesystem::path,BarcodeCacheEntry> barcodeCache_;
    DiscCrop discCrop_{},cropDraft_{};
    bool cropMode_=false,cropDragging_=false;
    std::unique_ptr<Gdiplus::Bitmap> cropImage_;
    int width_=920;
    int height_=760;
};

} // namespace miau
