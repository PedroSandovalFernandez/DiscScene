#pragma once
#include "Perspective.h"
#include <cmath>

namespace miau {
// Logical millimetres; the existing perspective renderer uses one world unit/mm.
constexpr float mmToWorld(float mm) { return mm; }
struct JewelCaseConfig {
    float width=142, height=124, depth=10.4f;
    float hingeWidth=12, frontSize=120, frontMarginX=5, frontMarginY=2;
    float frontCenterX=6, frontOffset=0.4f;
    float backWidth=150, backCenter=137, backHeight=118, spine=6.5f;
    float trayWidth=140, trayHeight=118, trayDepth=4.5f;
    float discDiameter=120, discThickness=1.2f, holeDiameter=15;
    float wellDiameter=121.5f, wellDepth=2.2f, wellEdge=1;
    float supportDiameter=117, supportWidth=1, supportHeight=0.4f;
    float hubDiameter=15.3f, hubBaseDiameter=30, hubOpening=6;
    int teeth=12;
    float toothWidth=2, toothTip=1.2f, toothLength=4.5f, toothHeight=2.2f, toothLip=0.4f;
    float notchWidth=18, notchDepth=7, notchInnerRadius=54;
    float panel=1.1f, structural=1.6f, frame=2, bevel=0.4f, corner=0.7f;
    // The bottom shell nests inside the lid's top and bottom skirts.
    float baseSideInset=0.8f, baseTopInset=1.2f, baseWallTopZ=3.0f;
    // The lid's top/bottom walls nest around the base almost to its rear face.
    float lidSkirtBottomZ=-4.8f;
    // Corner hinge tabs leave a small plastic margin inside the outer edge.
    float pivotRadius=1.8f, pivotDepth=3, pivotY=59.5f;
    float ribWidth=0.6f, ribDepth=0.4f, ribSpacing=1.5f;
    float clipWidth=6, clipDepth=1.2f, clipOverlap=1, paper=0.2f;
    // The disc sits in the body panel, to the right of the fixed 12 mm hinge bay.
    float discCenterX=6, discCenterY=0;
    constexpr float backPaperZ() const { return -depth/2+panel+0.35f+paper/2; }
    constexpr float trayFloorZ() const { return backPaperZ()+paper/2+0.25f; }
    constexpr float trayTopZ() const { return trayFloorZ()+trayDepth; }
    constexpr float wellZ() const { return trayTopZ()-wellDepth; }
    constexpr float discZ() const { return wellZ()+supportHeight+discThickness/2; }
    constexpr float frontPaperZ() const { return depth/2-panel-frontOffset; }
    constexpr float pivotX() const { return -width/2+pivotRadius; }
    constexpr float spineFraction() const { return spine/backWidth; }
    // Model uses +Y up. Screen-space conversion is isolated here.
    Vec3 point(float x,float y,float z) const { return {mmToWorld(x),-mmToWorld(y),mmToWorld(z)}; }
    Vec3 frontPoint(float x,float y,float z,float radians) const {
        const float dx=x-pivotX(),dz=z-depth/2;
        return point(pivotX()+dx*std::cos(radians)-dz*std::sin(radians),y,
                     depth/2+dx*std::sin(radians)+dz*std::cos(radians));
    }
};
inline constexpr JewelCaseConfig JEWEL_CASE_CONFIG{};
// A complete rear inlay is 150 x 118 mm; its central panel is 137 x 118 mm.
// The midpoint separates scans with both printed spines from centre-only art.
inline bool HasPrintedSpines(int width,int height) {
    return width>0 && height>0 && double(width)/height>=
        ((137.0/118.0)+(150.0/118.0))*0.5;
}
static_assert(6.5f+137+6.5f==150);
static_assert(12+5+120+5==142 && 2+120+2==124);
static_assert(JEWEL_CASE_CONFIG.wellDiameter>JEWEL_CASE_CONFIG.discDiameter);
static_assert(JEWEL_CASE_CONFIG.hubDiameter>JEWEL_CASE_CONFIG.holeDiameter);
static_assert(JEWEL_CASE_CONFIG.discZ()+0.6f<JEWEL_CASE_CONFIG.frontPaperZ());
static_assert(JEWEL_CASE_CONFIG.backCenter+2*JEWEL_CASE_CONFIG.baseSideInset<JEWEL_CASE_CONFIG.width);
static_assert(JEWEL_CASE_CONFIG.backHeight/2<JEWEL_CASE_CONFIG.height/2-JEWEL_CASE_CONFIG.baseTopInset);
static_assert(JEWEL_CASE_CONFIG.lidSkirtBottomZ<JEWEL_CASE_CONFIG.baseWallTopZ);
static_assert(JEWEL_CASE_CONFIG.lidSkirtBottomZ>-JEWEL_CASE_CONFIG.depth/2);
static_assert(JEWEL_CASE_CONFIG.height/2-JEWEL_CASE_CONFIG.pivotY-JEWEL_CASE_CONFIG.pivotRadius>0);
static_assert(JEWEL_CASE_CONFIG.discCenterX-JEWEL_CASE_CONFIG.wellDiameter/2>
              -JEWEL_CASE_CONFIG.width/2+JEWEL_CASE_CONFIG.hingeWidth);
static_assert(JEWEL_CASE_CONFIG.discCenterX+JEWEL_CASE_CONFIG.wellDiameter/2<
              JEWEL_CASE_CONFIG.width/2-JEWEL_CASE_CONFIG.baseSideInset);
}
