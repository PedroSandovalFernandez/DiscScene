#pragma once
#include "Common.h"
#include "ViewControls.h"
#include "ArtworkResolver.h"
#include "Config.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <array>
#include <future>
#include <d2d1.h>
#include <dwrite.h>

namespace miau {
struct TrackMetadata;

class D3D11PrototypeRenderer {
public:
    bool Render(HDC dc,int width,int height,double caseAngleDegrees,double discAngleDegrees,float lidOpen,ViewAction activeAction,bool active,bool canInspectInside,bool diagnosticLabels=true,float transitionDiscDock=-1.0f,float sceneOpacity=1.0f,const std::wstring& artworkStatus=L"",const TrackMetadata* track=nullptr);
    void SetArtworkTuning(const ConfigSnapshot& config);
    void SetSpectrum(const TAIMPVisualData* data,double dt);
    void LoadArtwork(const ArtworkPaths& artwork,const TrackMetadata* track=nullptr,bool crossfade=false);
    void PrefetchArtwork(const ArtworkPaths& artwork,const TrackMetadata* track=nullptr);
    void UpdateArtworkPreparation() { PumpArtwork(); }
    bool ArtworkReady() const { return committedArtworkGeneration_ == artworkGeneration_; }
    bool PrefetchedArtworkReady() const { return readyArtwork_ || ArtworkReady() || failedArtworkGeneration_==artworkGeneration_; }
    void ClearArtwork();
    bool ReloadBackArtwork();
    void ReloadTrayFallbackColor();
    void FreezeOutgoingScene(bool freeze) { if(!freeze) frozenSceneValid_=false; freezeOutgoingScene_=freeze; }
    void Reset();
    void SetPointer(int x,int y); // window pixels; x<0 = pointer left the window
    // Lyric lines around now; current empty = none to show.
    void SetProgress(double seconds,double duration) { progressSeconds_=seconds; progressDuration_=duration; }
    void SetLyrics(std::wstring previous,std::wstring current,std::wstring next,float fadeIn) {
        lyricPrevious_=std::move(previous); lyricCurrent_=std::move(current); lyricNext_=std::move(next); lyricFade_=fadeIn;
    }
    // Screen rectangles of the last frame, for direct manipulation hit tests.
    const RECT& CaseScreenRect() const { return lastCaseRect_; }
    const RECT& DiscScreenRect() const { return lastDiscRect_; } // empty while the CD is hidden
    bool ToolbarVisible() const { return toolbarAlpha_>0.05f; }
    bool Ready() const { return device_ && target_ && staging_ && vertexBuffer_ && indexBuffer_; }
    const std::wstring& LastError() const { return lastError_; }

private:
    struct Vertex {
        float x,y,z;
        float nx,ny,nz;
        float u,v;
        float r,g,b,a;
    };
    struct Constants {
        float mvp[16];
        float model[16];
        float light[4];
        float camera[4];
        float tint[4];
        float params[4]; // x=material, y=alpha, z=texture slot, w=scene opacity
        float details[4]; // xy=disc centre, z=previous artwork weight, w=case surface
        float finish[4]; // x=plastic presence, y=case reflections, z=point light
        float trayBounds[4]; // min x/y, max x/y
        float backFinish[4]; // x=film, y=rear reflections, z=disc centre depth, w=light time
    };
    struct DrawRange {
        UINT indexStart=0;
        UINT indexCount=0;
        UINT textureSlot=0;
        float alpha=1.0f;
        float material=0.0f;
        float tint[4]{1,1,1,1};
        UINT partId=0;
        float center[3]{0,0,0};
    };

    bool EnsureDevice(int width,int height);
    bool CreateDevice(int width,int height);
    bool ResizeTargets(int width,int height);
    bool CreatePipeline();
    bool LoadCaseMesh();
    bool LoadPackedTextureResource(int resourceId,const wchar_t* label,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    bool LoadTextureFromFile(const std::filesystem::path& path,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    bool LoadTextureCoverFit(const std::filesystem::path& path,float targetAspect,double offsetXPercent,double scalePercent,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    bool LoadBackFoldTextures(const std::filesystem::path& path);
    bool LoadTrayFoldTextures(const std::filesystem::path& path);
    bool CreateTextureFromBitmap(Gdiplus::Bitmap& bitmap,const wchar_t* label,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    bool LoadTrayCompositeTexture(const std::filesystem::path& path,float targetAspect,double offsetXPercent,double scalePercent,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    bool ReloadAlbumTextures();
    bool LoadFallbackTextures();
    void RefreshTrayFallbackColor();
    void QueueArtwork(const ArtworkPaths& artwork,const TrackMetadata* track,bool commit,bool crossfade=false);
    void PumpArtwork();
    bool CreateSolidWhiteTexture();
    bool UploadArtworkTexture(const uint8_t* rgba,UINT width,UINT height,
        const wchar_t* label,Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);
    void ExtractCoverPalette(Gdiplus::Bitmap& cover);
    void PaintSpectrumBackground();
    bool UploadGeometry(const std::vector<Vertex>& vertices,const std::vector<uint32_t>& indices,
        std::vector<DrawRange> draws,float radius);
    bool CopyToHdc(HDC dc,int width,int height);
    void DrawPartLabels(HDC dc,int width,int height,double caseAngleDegrees,double discAngleDegrees,float lidOpen,
        const DirectX::XMMATRIX& view,const DirectX::XMMATRIX& proj);
    bool BeginOverlay(HDC dc,int width,int height);
    void EndOverlay();
    void DrawPlayerOverlay(const RECT& rect,const RECT* protectedDisc,float opacity);
    void DrawPlayerHub(const RECT& rect,double discAngleDegrees,float opacity,const RECT* movingDisc);
    void DrawControls(int width,int height,ViewAction activeAction,bool active,bool canInspectInside,const std::wstring& artworkStatus);
    void DrawToolbarIcon(int index,const D2D1_RECT_F& box,const D2D1_COLOR_F& color);
    void DrawTrackFooter(HDC dc,int width,int height,const TrackMetadata* track);
    DirectX::XMMATRIX PartLocalTransform(UINT partId,double discAngleDegrees,float lidOpen) const;
    DirectX::XMMATRIX SceneModel(double caseAngleDegrees,float lidOpen) const;
    DirectX::XMMATRIX WorldTransformForDraw(const DrawRange& draw,double caseAngleDegrees,double discAngleDegrees,float lidOpen) const;
    ID3D11ShaderResourceView* TextureForSlot(UINT slot) const;
    static const wchar_t* PartName(UINT partId);
    static COLORREF PartColor(UINT partId);
    void SetError(const wchar_t* where,HRESULT hr);
    void SetErrorText(const std::wstring& text) { lastError_=text; }

    int width_=0;
    int height_=0;
    std::wstring lastError_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> renderTexture_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frozenSceneTexture_;
    std::wstring lyricPrevious_,lyricCurrent_,lyricNext_;
    float lyricFade_=0.0f;
    double progressSeconds_=-1.0,progressDuration_=0.0;
    bool freezeOutgoingScene_=false, frozenSceneValid_=false;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthTexture_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> fadeVertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> fadePixelShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> backdropPixelShader_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> msaaTexture_; // null = no MSAA
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> msaaTarget_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> fadeBlendState_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> indexBuffer_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthOpaque_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthTransparent_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendState_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> whiteSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> frontSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> bookletSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> backSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> backLeftSpineSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> backRightSpineSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> discSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> traySrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> trayLeftSpineSrv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> trayRightSpineSrv_;
    UINT indexCount_=0;
    std::vector<DrawRange> draws_;
    std::vector<uint8_t> bgra_;
    float sceneRadius_=1.25f;
    float partMin_[7][3]{};
    float partMax_[7][3]{};
    float partCenter_[7][3]{};
    bool partValid_[7]{};
    ArtworkPaths artworkPaths_;
    std::array<std::filesystem::file_time_type,5> artworkTimes_{};
    bool artworkTexturesReady_=false;
    uint64_t artworkGeneration_=0,committedArtworkGeneration_=0,futureArtworkGeneration_=0,failedArtworkGeneration_=0;
    bool artworkCommitRequested_=false;
    bool artworkCrossfadeRequested_=false;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>,10> previousArtwork_{};
    std::chrono::steady_clock::time_point artworkFadeStart_{};
    std::future<std::unique_ptr<D3D11PrototypeRenderer>> artworkFuture_;
    std::unique_ptr<D3D11PrototypeRenderer> readyArtwork_;
    std::filesystem::path loadedFrontPath_;
    std::filesystem::path loadedBookletPath_;
    std::filesystem::path loadedBackPath_;
    std::filesystem::path loadedDiscPath_;
    std::filesystem::path loadedTrayPath_;
    double frontOffsetXPercent_=5.0, frontScalePercent_=100.0;
    double bookletOffsetXPercent_=5.0, bookletScalePercent_=100.0;
    double backOffsetXPercent_=0.0, backScalePercent_=100.0;
    double spineFraction_=0.0433333;
    double trayOffsetXPercent_=0.0, trayScalePercent_=100.0;
    double discOffsetXPercent_=0.0, discScalePercent_=100.0;
    int renderQualityMode_=1;
    int backgroundVisualizerMode_=0;
    int plasticPresence_=65,caseReflections_=75,caseLight_=75;
    bool backColorCorrectionEnabled_=true,backPlasticFilmEnabled_=true;
    bool backReflectionsEnabled_=true,backShellEnabled_=true;
    std::vector<float> spectrumBars_=std::vector<float>(32);
    std::array<float,128> waveformSamples_{};
    float spectrumReference_=0.15f;
    float waveformEnvelope_=0.0f;
    float waveformDisplayGain_=1.0f;
    std::array<RECT,3> spectrumMasks_{}; // Case bounds, player exclusion, moving-disc exclusion in render pixels.
    std::array<float,6> spectrumPaletteTarget_{0.16f,0.34f,0.48f,0.28f,0.52f,0.68f};
    std::array<float,3> trayFallbackColor_{10.0f/255.0f,11.0f/255.0f,12.0f/255.0f};
    std::wstring fallbackArtist_,fallbackAlbum_;
    float discClearOuterRadius_=0.112f;
    std::array<float,6> spectrumPaletteCurrent_{0.16f,0.34f,0.48f,0.28f,0.52f,0.68f};
    float spectrumMonochromeTarget_=0.0f,spectrumMonochromeCurrent_=0.0f;
    // Direct2D overlay state (render thread only).
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> d2d_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> labelFormat_,hintFormat_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> panelBitmap_;
    int panelBitmapW_=0,panelBitmapH_=0,panelBitmapStep_=0;
    POINT pointer_{-1,-1};
    std::chrono::steady_clock::time_point pointerMoved_{},overlayTick_{};
    float toolbarAlpha_=0.0f;
    float artworkBadgeAlpha_=0.0f;
    int artworkBadgeIcon_=0;
    SceneOptions scene_;
    bool discRainbowEnabled_=true;
    RECT lastCaseRect_{},lastDiscRect_{};
    ViewAction currentAction_=ViewAction::Front;
};

} // namespace miau
