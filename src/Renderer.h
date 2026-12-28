#pragma once
#include "Common.h"
#include "ArtworkResolver.h"
#include "Config.h"
#include "TrackInfoReader.h"
#include "Perspective.h"
#include "ViewControls.h"

namespace miau {

struct ScenePose {
    float lidOpen = 0.0f;
    float discDock = 0.0f;
    float discOpacity = 1.0f;
    float fade = 0.0f;
    float caseOffsetX = 0.0f;
    float caseOffsetY = 0.0f;
    float discOffsetX = 0.0f;
    float discOffsetY = 0.0f;
    ViewState view{};
    float sceneScale=1.0f;
    float sceneOpacity=1.0f;
    bool skipPlayer=false;
    bool fadePlayer=false;
    bool skipCase=false;
    bool debugJewelCase=false;
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer() = default;

    void LoadArtwork(const ArtworkPaths& paths);
    void ClearArtwork();
    void SwapArtwork(Renderer& other);
    void CaptureFrame(const Renderer& source);
    void FadeCapturedFrame(float opacity);

    void Render(HDC dc,
                int width,
                int height,
                double caseAngleDegrees,
                double discAngleDegrees,
                int playerState,
                const ConfigSnapshot& config,
                const TrackMetadata& track,
                const ScenePose& pose = {},const Renderer* backdrop=nullptr);

private:
    std::vector<uint32_t> capturedPixels_;
    struct ImageAsset {
        struct MipLevel {
            int width = 0, height = 0;
            std::vector<uint32_t> pixels;
            std::vector<uint8_t> silverMask;
            std::vector<uint8_t> halftoneMask;
            std::vector<uint8_t> broadBlackMask;
        };
        std::unique_ptr<Gdiplus::Bitmap> bitmap;
        std::filesystem::path path;
        std::vector<uint32_t> pixels;
        std::vector<uint8_t> silverMask;
        std::vector<uint8_t> halftoneMask;
        std::vector<uint8_t> broadBlackMask;
        std::vector<MipLevel> mipmaps;
        int width = 0, height = 0;
        bool Valid() const {
            return bitmap && bitmap->GetLastStatus() == Gdiplus::Ok &&
                   bitmap->GetWidth() > 0 && bitmap->GetHeight() > 0;
        }
    };

    static ImageAsset LoadImage(const std::optional<std::filesystem::path>& path,
                                int maxDimension,bool cropBookletLeft=false);
    static ImageAsset MakeFallbackBack();
    void DrawFace(Gdiplus::Graphics& g, const Perspective& camera,
                  Vec3 origin, Vec3 across, Vec3 down, const ImageAsset* image,
                  float u0 = 0, float u1 = 1, uint32_t fill = 0xff22242a,
                  float v0 = 0, float v1 = 1, BYTE glassAlpha = 14);

    void DrawTextCentered(Gdiplus::Graphics& g, const std::wstring& text,
                          const Gdiplus::RectF& rect, float emSize,
                          Gdiplus::Color color) const;

    void DrawCase(Gdiplus::Graphics& g, int width, int height,
                  double angleDegrees, double discAngleDegrees, int playerState,
                  const ConfigSnapshot& config, const ScenePose& pose);
    void DrawDisc(Gdiplus::Graphics& g, int width, int height,
                  double angleDegrees, int playerState, float dock, float opacity,
                  float offsetX = 0.0f, float offsetY = 0.0f,
                  float lidOpen = 0.0f,float sceneScale=1.0f);
    void DrawPlayer(Gdiplus::Graphics& g, int width, int height);
    void DrawViewControls(Gdiplus::Graphics& g,int width,int height,const ViewState& view);

    std::vector<ImageAsset> galleryImages_;
    std::vector<std::filesystem::path> galleryPaths_;
    uint64_t galleryLoadedRevision_=0;
    ImageAsset galleryCurrentImage_;
    std::filesystem::path galleryCurrentPath_;
    uint64_t galleryCurrentRevision_=0;
    ImageAsset gallerySelectedImage_;
    std::filesystem::path gallerySelectedPath_;
    uint64_t gallerySelectedRevision_=0;
    ImageAsset front_;
    ImageAsset back_;
    ImageAsset disc_;
    ImageAsset booklet_;
    ImageAsset tray_;
    std::vector<uint32_t> framePixels_;
    std::unique_ptr<Gdiplus::Bitmap> frame_;
    int frameWidth_ = 0, frameHeight_ = 0;
    float caseEdgeScale_ = 1.0f;
    float plasticSweepPower_ = 1.0f;
    float plasticEdgePower_ = 1.0f;
    float discLightPower_ = 1.0f;
    float discLightSize_ = 1.0f;
    bool discRainbowEnabled_ = true;
    float discRainbowPower_ = 1.0f;
    float discRainbowSize_ = 1.0f;
    float discHalftonePower_ = 0.5f;
    float discSilverDarkness_ = 0.75f;
    float discNeutralReflection_ = 1.0f;
    float discInkSheenPower_ = 1.0f;
    float discInkReliefPower_ = 1.0f;
    float discInkTexturePower_ = 1.0f;
    float discInkLumaReliefPower_ = 1.0f;
    float discInkRoughnessContrastPower_ = 1.0f;
    float discAnisotropyPower_ = 1.0f;
    float discMetalZonePower_ = 1.0f;
};

} // namespace miau
