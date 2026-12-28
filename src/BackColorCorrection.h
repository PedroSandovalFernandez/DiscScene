#pragma once
#include "Common.h"
#include <array>

namespace miau {

struct BackColorCorrection {
    std::array<float,3> black{0.0f,0.0f,0.0f}; // RGB reference sampled from barcode bars.
    std::array<float,3> white{255.0f,255.0f,255.0f}; // RGB reference sampled from barcode background.
    float confidence=0.0f;
};

struct BackColorAnalysis {
    bool success=false;
    BackColorCorrection correction{};
    std::wstring message;
};

// Barcode-based calibration. Automatic artwork downloads may call this once
// after a new Back is published. If no reliable barcode is found, no correction
// is created.
BackColorAnalysis AnalyzeBackColor(const std::filesystem::path& backPath);

// The saved sidecar is intentionally non-destructive: the source scan is never
// modified. The sidecar also stores source size/write-time, so replacing back.jpg
// automatically invalidates an old calibration.
bool LoadSavedBackColorCorrection(const std::filesystem::path& backPath,BackColorCorrection& out);
bool SaveBackColorCorrection(const std::filesystem::path& backPath,const BackColorCorrection& correction);
bool RemoveBackColorCorrection(const std::filesystem::path& backPath);
std::filesystem::path BackColorCorrectionPath(const std::filesystem::path& backPath);

// Reverting an automatic correction must persist for the current source file;
// otherwise the next texture/artwork reload would immediately recreate it.
// The opt-out stores the Back size/write-time, so replacing the Back naturally
// enables automatic correction again for the new file.
bool IsAutomaticBackColorCorrectionDisabled(const std::filesystem::path& backPath);
bool DisableAutomaticBackColorCorrection(const std::filesystem::path& backPath);
bool ClearAutomaticBackColorCorrectionDisabled(const std::filesystem::path& backPath);

// Idempotent helper used after a new Back has been saved. Existing valid
// calibration is kept, an explicit user opt-out is respected, and a new
// calibration is saved only when barcode analysis succeeds.
BackColorAnalysis EnsureAutomaticBackColorCorrection(const std::filesystem::path& backPath);

// Creates an ARGB copy with the saved correction baked into the pixels that will
// become the D3D texture. Targets deliberately keep a little headroom (6..249),
// instead of forcing 0/255 and clipping scan detail.
std::unique_ptr<Gdiplus::Bitmap> CorrectBackBitmap(Gdiplus::Bitmap& source,const BackColorCorrection& correction);

} // namespace miau
