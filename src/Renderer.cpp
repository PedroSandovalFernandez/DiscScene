#include "Renderer.h"
#include "Logger.h"
#include "SceneLayout.h"
#include "CoverArtSelection.h"
#include "JewelCaseDetails.h"
#include "DiscMetalMask.h"
#include "DiscHalftone.h"

namespace miau {
using namespace Gdiplus;

namespace {
constexpr auto kJewel=JEWEL_CASE_CONFIG;
constexpr float kCaseWidth = mmToWorld(kJewel.width);
constexpr float kCaseHeight = mmToWorld(kJewel.height);
constexpr float kCaseDepth = mmToWorld(kJewel.depth);
constexpr float kHalfW=kCaseWidth/2,kHalfH=kCaseHeight/2,kHalfD=kCaseDepth/2;
constexpr float kLidLeft=-kHalfW+kJewel.hingeWidth;
constexpr float kLidPivot=kJewel.pivotX();
constexpr float kFrontArtSize=kJewel.frontSize;
constexpr float kFrontArtLeft=kJewel.frontCenterX-kFrontArtSize/2;
constexpr float kFrontArtTop=-kFrontArtSize/2;
// The lid establishes the outside silhouette. The rear shell nests beneath
// its top and bottom skirts when the case closes.

const Color kBackground(255, 15, 16, 19);
const Color kGlassEdge(155, 220, 235, 245);
const Color kGlassEdgeStrong(205, 238, 246, 252);

float DegToRad(double degrees) {
    return static_cast<float>(degrees * 3.14159265358979323846 / 180.0);
}

// One model for the bare hub and the hub visible through a seated disc.
// Projection keeps the tray teeth attached to the case during its rotation.
template<class Project>
void DrawHub(Graphics& g,Project project,float radius,float scale,bool tray,
             float angle=0,float opacity=1) {
    const auto color=[&](int alpha,int r,int green,int b) {
        return Color(BYTE(alpha*opacity),BYTE(r),BYTE(green),BYTE(b));
    };
    const auto point=[&](float r,float a) {
        return project(radius*r*std::cos(a+angle),radius*r*std::sin(a+angle));
    };
    const auto ring=[&](float r) {
        std::vector<PointF> points(64);
        for(int i=0;i<64;++i) points[i]=point(r,i*6.2831853f/64);
        return points;
    };
    const auto base=ring(1.0f),inner=ring(tray?0.30f:0.71f);
    SolidBrush plastic(color(255,tray?34:22,tray?37:24,tray?42:28));
    g.FillPolygon(&plastic,base.data(),int(base.size()));
    Pen rim(color(210,111,119,130),std::max(0.65f,scale*0.27f));
    g.DrawPolygon(&rim,base.data(),int(base.size()));
    const int count=tray?12:3;
    for(int i=0;i<count;++i) {
        const float a=i*6.2831853f/count;
        const float half=tray?0.17f:0.23f;
        PointF tooth[]={point(tray?0.35f:0.60f,a-half),
            point(0.96f,a-half*0.65f),point(1.03f,a),
            point(0.96f,a+half*0.65f),point(tray?0.35f:0.60f,a+half)};
        SolidBrush raised(color(255,tray?91:65,tray?99:69,tray?108:76));
        g.FillPolygon(&raised,tooth,5);
        Pen shine(color(205,179,189,200),std::max(0.6f,scale*0.20f));
        g.DrawLine(&shine,tooth[0],tooth[1]);
        g.DrawLine(&shine,tooth[1],tooth[2]);
    }
    g.FillPolygon(&plastic,inner.data(),int(inner.size()));
    g.DrawPolygon(&rim,inner.data(),int(inner.size()));
    // Molded slots make the black motor cap visibly rotate with the label.
    if(!tray) for(int i=0;i<6;++i) {
        const float a=i*6.2831853f/6;
        PointF slot[]={point(0.32f,a-0.13f),point(0.54f,a-0.10f),
                       point(0.54f,a+0.10f),point(0.32f,a+0.13f)};
        SolidBrush dark(color(255,5,6,8));
        g.FillPolygon(&dark,slot,4);
    }
}

SceneLayout LayoutForPose(int width,int height,float lidOpen) {
    auto layout=SceneLayout::Fit(width,height);
    const float open=std::clamp(lidOpen,0.0f,1.0f);
    if(open<0.001f) return layout;
    // Reserve the entire opened lid, including its left edge and molded lip.
    const float compact=std::min({layout.scale,width/540.0f,height/175.0f});
    if(width>=height*1.15f) {
        layout.caseX+=(width*0.45f-layout.caseX)*open;
        layout.discX+=(width*0.81f-layout.discX)*open;
    } else {
        layout.caseX+=(width*0.55f-layout.caseX)*open;
        layout.discX+=(width*0.50f-layout.discX)*open;
    }
    layout.scale+=(compact-layout.scale)*open;
    return layout;
}

void DrawPlasticFrame(Graphics& g, const Perspective& camera, Vec3 origin,
                      Vec3 across, Vec3 down, float along, float vertical, float scale) {
    const auto add=[](Vec3 a,Vec3 b){return Vec3{a.x+b.x,a.y+b.y,a.z+b.z};};
    const auto mul=[](Vec3 a,float factor){return Vec3{a.x*factor,a.y*factor,a.z*factor};};
    const auto projected=[&](Vec3 p){const auto point=camera.Project(p);return PointF{point.x,point.y};};
    const Vec3 farPoint=add(origin,across);
    const Vec3 lower=add(origin,down);
    const Vec3 corner=add(farPoint,down);
    const Vec3 inset=add(origin,add(mul(across,along),mul(down,vertical)));
    const Vec3 insetFar=add(origin,add(mul(across,1-along),mul(down,vertical)));
    const Vec3 insetCorner=add(origin,add(mul(across,1-along),mul(down,1-vertical)));
    const Vec3 insetLower=add(origin,add(mul(across,along),mul(down,1-vertical)));
    const PointF outer[]={projected(origin),projected(farPoint),projected(corner),projected(lower)};
    const PointF inner[]={projected(inset),projected(insetFar),projected(insetCorner),projected(insetLower)};
    const Color tint[]={Color(42,227,239,248),Color(32,120,147,171),
                        Color(38,153,179,200),Color(48,202,222,238)};
    for(int i=0;i<4;++i) {
        const int next=(i+1)%4;
        PointF strip[]={outer[i],outer[next],inner[next],inner[i]};
        SolidBrush plastic(tint[i]);
        g.FillPolygon(&plastic,strip,4);
    }
    Pen outerLight(Color(190,226,240,251),std::max(0.8f,scale*0.24f));
    Pen innerShade(Color(130,98,120,141),std::max(0.6f,scale*0.15f));
    g.DrawPolygon(&outerLight,outer,4);
    g.DrawPolygon(&innerShade,inner,4);
}

// The smaller base shell has top and bottom walls under the closing lid skirts.
void DrawShellCap(Graphics& g, const Perspective& camera, float y, float scale, float edgeScale) {
    const auto point=[&](float x,float z) {
        const auto p=camera.Project({x,y,z});
        return PointF{p.x,p.y};
    };
    const float halfBaseW=kHalfW-kJewel.baseSideInset;
    const PointF frontLeft=point(-halfBaseW,kJewel.baseWallTopZ),frontRight=point(halfBaseW,kJewel.baseWallTopZ);
    const PointF backRight=point(halfBaseW,-kHalfD),backLeft=point(-halfBaseW,-kHalfD);
    PointF surface[]={frontLeft,frontRight,backRight,backLeft};
    const PointF frontMid{(frontLeft.X+frontRight.X)*0.5f,(frontLeft.Y+frontRight.Y)*0.5f};
    const PointF backMid{(backLeft.X+backRight.X)*0.5f,(backLeft.Y+backRight.Y)*0.5f};
    // Translucent plastic lets the printed spine remain visible at an angle.
    LinearGradientBrush plastic(frontMid,backMid,
                                Color(48,192,210,225),Color(30,72,88,104));
    g.FillPolygon(&plastic,surface,4);
    Pen rim(Color(205,218,234,246),std::max(0.85f,scale*0.25f)*edgeScale);
    rim.SetLineJoin(LineJoinRound);
    g.DrawPolygon(&rim,surface,4);
    Pen frontCatch(Color(205,243,249,254),std::max(0.85f,scale*0.26f)*edgeScale);
    g.DrawLine(&frontCatch,frontLeft,frontRight);
    Pen backCatch(Color(125,166,190,210),std::max(0.65f,scale*0.16f)*edgeScale);
    g.DrawLine(&backCatch,backLeft,backRight);
}

} // namespace

Renderer::ImageAsset Renderer::LoadImage(const std::optional<std::filesystem::path>& path,
                                          int maxDimension,bool cropBookletLeft) {
    ImageAsset out;
    if (!path) return out;
    out.path = *path;
    Bitmap source(path->c_str(), FALSE);
    if (source.GetLastStatus() != Ok || !source.GetWidth() || !source.GetHeight() ||
        static_cast<uint64_t>(source.GetWidth()) * source.GetHeight() > 64000000) {
        Logger(ModuleDirectory() / L"DiscScene.log").Line(L"Invalid image: " + path->wstring());
        return out;
    }
    // Decode once, resize large scans once, and release the source file handle.
    const int sourceWidth=static_cast<int>(source.GetWidth());
    const int sourceHeight=static_cast<int>(source.GetHeight());
    const int cropWidth=cropBookletLeft?BookletCropWidth(sourceWidth,sourceHeight):sourceWidth;
    const int cropHeight=cropBookletLeft && sourceHeight>sourceWidth?sourceWidth:sourceHeight;
    const int cropTop=(sourceHeight-cropHeight)/2;
    const float ratio = std::min(1.0f, float(maxDimension) / std::max(cropWidth,cropHeight));
    out.width = std::max(1, static_cast<int>(cropWidth * ratio));
    out.height = std::max(1, static_cast<int>(cropHeight * ratio));
    out.bitmap = std::make_unique<Bitmap>(out.width, out.height, PixelFormat32bppPARGB);
    {
        Graphics decoded(out.bitmap.get());
        decoded.SetCompositingMode(CompositingModeSourceCopy);
        decoded.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        decoded.DrawImage(&source, Rect(0, 0, out.width, out.height),
                          0,cropTop,cropWidth,cropHeight,UnitPixel);
    }
    out.pixels.resize(static_cast<size_t>(out.width) * out.height);
    BitmapData data{};
    Rect area(0, 0, out.width, out.height);
    if (out.bitmap->LockBits(&area, ImageLockModeRead, PixelFormat32bppPARGB, &data) == Ok) {
        for (int y = 0; y < out.height; ++y)
            memcpy(out.pixels.data() + static_cast<size_t>(y) * out.width,
                   static_cast<const BYTE*>(data.Scan0) + y * data.Stride, out.width * 4);
        out.bitmap->UnlockBits(&data);
    } else {
        out.bitmap.reset();
        out.pixels.clear();
    }
    // Box-filter successive halves once. A bilinear lookup directly into a
    // high-resolution printed scan aliases its halftone dots at case size.
    const std::vector<uint32_t>* previous=&out.pixels;
    int previousWidth=out.width,previousHeight=out.height;
    while(!previous->empty() && (previousWidth>256 || previousHeight>256)) {
        ImageAsset::MipLevel level;
        level.width=(previousWidth+1)/2;
        level.height=(previousHeight+1)/2;
        level.pixels.resize(static_cast<size_t>(level.width)*level.height);
        for(int y=0;y<level.height;++y) for(int x=0;x<level.width;++x) {
            unsigned sums[4]={},count=0;
            for(int dy=0;dy<2;++dy) for(int dx=0;dx<2;++dx) {
                const int sx=x*2+dx,sy=y*2+dy;
                if(sx>=previousWidth || sy>=previousHeight) continue;
                const uint32_t color=(*previous)[static_cast<size_t>(sy)*previousWidth+sx];
                for(int channel=0;channel<4;++channel) sums[channel]+=(color>>(channel*8))&255;
                ++count;
            }
            uint32_t averaged=0;
            for(int channel=0;channel<4;++channel)
                averaged|=((sums[channel]+count/2)/count)<<(channel*8);
            level.pixels[static_cast<size_t>(y)*level.width+x]=averaged;
        }
        out.mipmaps.push_back(std::move(level));
        previous=&out.mipmaps.back().pixels;
        previousWidth=out.mipmaps.back().width;
        previousHeight=out.mipmaps.back().height;
    }
    return out;
}

Renderer::ImageAsset Renderer::MakeFallbackBack() {
    ImageAsset out;
    out.width=1024;
    out.height=768;
    out.bitmap=std::make_unique<Bitmap>(out.width,out.height,PixelFormat32bppPARGB);
    if(out.bitmap->GetLastStatus()!=Ok) return {};
    {
        Graphics g(out.bitmap.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        SolidBrush shell(Color(255,31,37,45));
        g.FillRectangle(&shell,0,0,out.width,out.height);
        LinearGradientBrush insert(Rect(44,0,936,768),
                                   Color(255,54,63,72),Color(255,28,34,42),
                                   LinearGradientModeHorizontal);
        g.FillRectangle(&insert,44,0,936,768);
        Pen separator(Color(170,170,190,204),2.0f);
        g.DrawLine(&separator,44,0,44,768);
        g.DrawLine(&separator,979,0,979,768);
        Pen rule(Color(85,175,198,215),2.0f);
        g.DrawLine(&rule,128,218,896,218);
        g.DrawLine(&rule,128,557,896,557);
        FontFamily family(L"Segoe UI");
        Font title(&family,66.0f,FontStyleBold,UnitPixel);
        Font subtitle(&family,26.0f,FontStyleRegular,UnitPixel);
        Font captionFont(&family,19.0f,FontStyleRegular,UnitPixel);
        SolidBrush bright(Color(230,225,237,245));
        SolidBrush quiet(Color(195,160,180,195));
        StringFormat centered;
        centered.SetAlignment(StringAlignmentCenter);
        g.DrawString(L"COMPACT DISC",-1,&title,RectF(110,266,804,95),&centered,&bright);
        g.DrawString(L"DIGITAL AUDIO",-1,&subtitle,RectF(110,372,804,48),&centered,&quiet);
        g.DrawString(L"MIAU CD  |  STANDARD BACK INLAY",-1,&captionFont,
                     RectF(110,610,804,38),&centered,&quiet);
        g.Flush(FlushIntentionSync);
    }
    out.pixels.resize(static_cast<size_t>(out.width)*out.height);
    BitmapData data{};
    Rect area(0,0,out.width,out.height);
    if(out.bitmap->LockBits(&area,ImageLockModeRead,PixelFormat32bppPARGB,&data)!=Ok)
        return {};
    for(int y=0;y<out.height;++y)
        memcpy(out.pixels.data()+static_cast<size_t>(y)*out.width,
               static_cast<const BYTE*>(data.Scan0)+y*data.Stride,out.width*4);
    out.bitmap->UnlockBits(&data);
    return out;
}

void Renderer::LoadArtwork(const ArtworkPaths& paths) {
    front_ = LoadImage(paths.front,1600);
    back_ = LoadImage(paths.back,1600);
    if(!back_.Valid()) back_ = MakeFallbackBack();
    disc_ = LoadImage(paths.disc,1400);
    if(!disc_.pixels.empty()) {
        disc_.silverMask=BuildDiscMetalMask(disc_.pixels,disc_.width,disc_.height);
        auto printMask=BuildDiscPrintMask(disc_.pixels,disc_.silverMask,disc_.width,disc_.height);
        disc_.halftoneMask=std::move(printMask.holes);
        disc_.broadBlackMask=std::move(printMask.broadBlack);
        const std::vector<uint8_t>* previous=&disc_.silverMask;
        const std::vector<uint8_t>* previousHalftone=&disc_.halftoneMask;
        const std::vector<uint8_t>* previousBlack=&disc_.broadBlackMask;
        int previousWidth=disc_.width,previousHeight=disc_.height;
        for(auto& mip:disc_.mipmaps) {
            mip.silverMask.resize(static_cast<size_t>(mip.width)*mip.height);
            mip.halftoneMask.resize(static_cast<size_t>(mip.width)*mip.height);
            mip.broadBlackMask.resize(static_cast<size_t>(mip.width)*mip.height);
            for(int y=0;y<mip.height;++y) for(int x=0;x<mip.width;++x) {
                unsigned total=0,halftoneTotal=0,blackTotal=0,count=0;
                for(int dy=0;dy<2;++dy) for(int dx=0;dx<2;++dx) {
                    const int sx=2*x+dx,sy=2*y+dy;
                    if(sx<previousWidth && sy<previousHeight) {
                        total+=(*previous)[static_cast<size_t>(sy)*previousWidth+sx];
                        halftoneTotal+=(*previousHalftone)[static_cast<size_t>(sy)*previousWidth+sx];
                        blackTotal+=(*previousBlack)[static_cast<size_t>(sy)*previousWidth+sx];
                        ++count;
                    }
                }
                mip.silverMask[static_cast<size_t>(y)*mip.width+x]=
                    static_cast<uint8_t>((total+count/2)/count);
                mip.halftoneMask[static_cast<size_t>(y)*mip.width+x]=
                    static_cast<uint8_t>((halftoneTotal+count/2)/count);
                mip.broadBlackMask[static_cast<size_t>(y)*mip.width+x]=
                    static_cast<uint8_t>((blackTotal+count/2)/count);
            }
            previous=&mip.silverMask;
            previousHalftone=&mip.halftoneMask;
            previousBlack=&mip.broadBlackMask;
            previousWidth=mip.width;previousHeight=mip.height;
        }
    }
    booklet_ = LoadImage(paths.booklet,1600,true);
    tray_ = LoadImage(paths.tray,1600);
}

void Renderer::ClearArtwork() {
    front_ = {};
    back_ = {};
    disc_ = {};
    booklet_ = {};
    tray_ = {};
}

void Renderer::SwapArtwork(Renderer& other) {
    std::swap(front_,other.front_);
    std::swap(back_,other.back_);
    std::swap(disc_,other.disc_);
    std::swap(booklet_,other.booklet_);
    std::swap(tray_,other.tray_);
}

void Renderer::DrawFace(Graphics& g, const Perspective& camera,
                         Vec3 origin, Vec3 across, Vec3 down, const ImageAsset* image,
                         float u0, float u1, uint32_t fill, float v0, float v1,
                         BYTE glassAlpha) {
    auto add = [](Vec3 a, Vec3 b) { return Vec3{a.x+b.x,a.y+b.y,a.z+b.z}; };
    auto dot = [](Vec3 a, Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
    const Vec3 o = camera.Rotate(origin), a = camera.Rotate(across), b = camera.Rotate(down);
    const Vec3 n{a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
    const float aa = dot(a,a), bb = dot(b,b);
    const float numerator = dot(n,o) - n.z * Perspective::distance;
    const bool textured=image && image->Valid() && !image->pixels.empty();
    auto lerpPixel=[](uint32_t a,uint32_t b,unsigned weight) {
        const unsigned inverse=256-weight;
        const uint32_t rb=(((a&0x00ff00ff)*inverse+(b&0x00ff00ff)*weight)>>8)&0x00ff00ff;
        const uint32_t ag=(((a>>8)&0x00ff00ff)*inverse+((b>>8)&0x00ff00ff)*weight)&0xff00ff00;
        return rb|ag;
    };
    const auto p0=camera.Project(origin), p1=camera.Project(add(origin,across));
    const auto p2=camera.Project(add(add(origin,across),down)), p3=camera.Project(add(origin,down));
    PointF corners[]={{p0.x,p0.y},{p1.x,p1.y},{p2.x,p2.y},{p3.x,p3.y}};
    const std::vector<uint32_t>* sampled=textured?&image->pixels:nullptr;
    int sampleWidth=textured?image->width:0,sampleHeight=textured?image->height:0;
    if(textured) {
        const float edgeHeight=std::max(1.0f,std::hypot(p3.x-p0.x,p3.y-p0.y));
        // A face seen edge-on becomes narrow without losing vertical detail.
        // Using its projected width for an isotropic mip blurred the entire
        // spine/back image as the case rotated. Choose detail by its height.
        for(const auto& mip:image->mipmaps) {
            const float texelsPerPixel=std::abs(v1-v0)*sampleHeight/edgeHeight;
            if(texelsPerPixel<=1.5f) break;
            sampled=&mip.pixels;
            sampleWidth=mip.width;
            sampleHeight=mip.height;
        }
    }
    const int left=std::max(0,static_cast<int>(std::floor(std::min({p0.x,p1.x,p2.x,p3.x}))));
    const int right=std::min(frameWidth_-1,static_cast<int>(std::ceil(std::max({p0.x,p1.x,p2.x,p3.x}))));
    const int top=std::max(0,static_cast<int>(std::floor(std::min({p0.y,p1.y,p2.y,p3.y}))));
    const int bottom=std::min(frameHeight_-1,static_cast<int>(std::ceil(std::max({p0.y,p1.y,p2.y,p3.y}))));
    g.Flush(FlushIntentionSync);
    if (!textured) {
        SolidBrush background{Color(fill)};
        g.FillPolygon(&background,corners,4);
    } else if(std::abs(camera.pitch)>0.00001f || std::abs(camera.roll)>0.00001f) {
        // General ray/plane intersection for oblique face projection.
        // The normal animation keeps its faster column-based Y-only path.
        for(int y=top;y<=bottom;++y) for(int x=left;x<=right;++x) {
            const Vec3 ray{(x+0.5f-camera.centerX)/camera.scale,
                           (y+0.5f-camera.centerY)/camera.scale,-Perspective::distance};
            const float denominator=dot(n,ray);
            if(std::abs(denominator)<0.00001f) continue;
            const float t=numerator/denominator;
            const Vec3 relative{t*ray.x-o.x,t*ray.y-o.y,Perspective::distance+t*ray.z-o.z};
            const float u=dot(relative,a)/aa,v=dot(relative,b)/bb;
            if(t<=0 || u<0 || u>1 || v<0 || v>1) continue;
            const float sx=std::clamp((u0+u*(u1-u0))*(sampleWidth-1),0.0f,float(sampleWidth-1));
            const float sy=std::clamp((v0+v*(v1-v0))*(sampleHeight-1),0.0f,float(sampleHeight-1));
            const int ix=int(sx),iy=int(sy),nx=std::min(ix+1,sampleWidth-1),ny=std::min(iy+1,sampleHeight-1);
            const unsigned fx=unsigned((sx-ix)*256),fy=unsigned((sy-iy)*256);
            const uint32_t color=lerpPixel(lerpPixel((*sampled)[iy*sampleWidth+ix],(*sampled)[iy*sampleWidth+nx],fx),
                lerpPixel((*sampled)[ny*sampleWidth+ix],(*sampled)[ny*sampleWidth+nx],fx),fy);
            uint32_t result=0xff000000;
            for(int shift=0;shift<24;shift+=8)
                result|=std::min(255u,((color>>shift)&255)+(((fill>>shift)&255)*(255-(color>>24))+127)/255)<<shift;
            framePixels_[size_t(y)*frameWidth_+x]=result;
        }
    } else for (int x=left;x<=right;++x) {
        // All faces rotate only around Y: depth and horizontal texture coordinate
        // are constant down a column. Do the division once, not for every pixel.
            const float rx=(x+0.5f-camera.centerX)/camera.scale;
            const float denominator=n.x*rx-n.z*Perspective::distance;
            if (std::abs(denominator)<0.0001f) continue;
            const float t=numerator/denominator;
            const Vec3 relative{t*rx-o.x,0,Perspective::distance*(1-t)-o.z};
            const float u=dot(relative,a)/aa;
            if (t<=0 || u<0 || u>1) continue;
            const float sx=std::clamp((u0+u*(u1-u0))*(sampleWidth-1),0.0f,float(sampleWidth-1));
            const int ix=int(sx), nx=std::min(ix+1,sampleWidth-1);
            const unsigned fx=unsigned((sx-ix)*256);
        for (int y=top;y<=bottom;++y) {
            const float v=(t*(y+0.5f-camera.centerY)/camera.scale-o.y)*b.y/bb;
            if (v<0 || v>1) continue;
            uint32_t color=fill;
            if (textured) {
                const float sy=std::clamp((v0+v*(v1-v0))*(sampleHeight-1),0.0f,float(sampleHeight-1));
                const int iy=int(sy), ny=std::min(iy+1,sampleHeight-1);
                const unsigned fy=unsigned((sy-iy)*256);
                const uint32_t c00=(*sampled)[static_cast<size_t>(iy)*sampleWidth+ix], c10=(*sampled)[static_cast<size_t>(iy)*sampleWidth+nx];
                const uint32_t c01=(*sampled)[static_cast<size_t>(ny)*sampleWidth+ix], c11=(*sampled)[static_cast<size_t>(ny)*sampleWidth+nx];
                color=lerpPixel(lerpPixel(c00,c10,fx),lerpPixel(c01,c11,fx),fy);
            }
            auto& destination=framePixels_[static_cast<size_t>(y)*frameWidth_+x];
            const unsigned alpha=color>>24;
            if (alpha==255) destination=color;
            else {
                // Artwork is printed against an opaque tray. Transparent PNG
                // pixels must not reveal the opposite face or the backdrop.
                uint32_t blended=0xff000000;
                for(int shift=0;shift<24;shift+=8)
                    blended|=std::min(255u,((color>>shift)&255)+(((fill>>shift)&255)*(255-alpha)+127)/255)<<shift;
                destination=blended;
            }
        }
    }
    SolidBrush glass(Color(glassAlpha,245,250,255));
    g.FillPolygon(&glass,corners,4);
    // A face viewed edge-on collapses to a narrow line. Its thick perimeter
    // must yield to the shell's side wall instead of becoming a tall spike.
    const Vec3 normal{across.y*down.z-across.z*down.y,
                      across.z*down.x-across.x*down.z,
                      across.x*down.y-across.y*down.x};
    const float normalLength=std::hypot(normal.x,normal.y,normal.z);
    const float facing=normalLength>0?std::abs(camera.Rotate(normal).z)/normalLength:0;
    const float edgeVisibility=std::clamp((facing-0.04f)/0.12f,0.0f,1.0f);
    if(edgeVisibility>0) {
        Pen edge(Color(BYTE(kGlassEdge.GetA()*edgeVisibility),220,235,245),1.05f*caseEdgeScale_);
        edge.SetLineJoin(LineJoinRound);
        g.DrawPolygon(&edge,corners,4);
    }
}

void Renderer::DrawTextCentered(Graphics& g, const std::wstring& text,
                                const RectF& rect, float emSize,
                                Color color) const {
    FontFamily family(L"Segoe UI");
    Font font(&family, emSize, FontStyleRegular, UnitPixel);
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    g.DrawString(text.c_str(), static_cast<INT>(text.size()), &font, rect, &format, &brush);
}

void Renderer::DrawCase(Graphics& g, int width, int height,
                        double angleDegrees, double discAngleDegrees, int playerState,
                        const ConfigSnapshot& config, const ScenePose& pose) {
    caseEdgeScale_=float(Clamp(config.caseOutlineScale,0.5,4.0));
    const float theta=DegToRad(angleDegrees);
    const float lidOpen=pose.lidOpen;
    const float plasticBorder=float(Clamp(config.plasticBorderMm,0.5,6.0));
    const float plasticPlate=float(Clamp(config.plasticPlateMm,0.5,3.0));
    const float plasticOverhang=float(Clamp(config.plasticOverhangMm,0.0,1.5));
    const float frontPaperZ=kHalfD-plasticPlate-kJewel.frontOffset;
    auto layout=LayoutForPose(width,height,lidOpen);
    layout.scale*=pose.sceneScale;
    layout.caseX+=pose.caseOffsetX;
    layout.caseY+=pose.caseOffsetY;
    Perspective camera{std::cos(theta),std::sin(theta),layout.caseX,layout.caseY,layout.scale};
    if(pose.view.lid>0.001f) {
        const Perspective original=camera;
        camera.scale=1; camera.centerX=0; camera.centerY=0;
        float left=10000,right=-10000,top=10000,bottom=-10000;
        const auto include=[&](Vec3 vertex) {
            const auto p=camera.Project(vertex);
            left=std::min(left,p.x); right=std::max(right,p.x);
            top=std::min(top,p.y); bottom=std::max(bottom,p.y);
        };
        for(float x:{-kHalfW,kHalfW}) for(float y:{-kHalfH,kHalfH})
            for(float z:{-kHalfD,kHalfD}) include({x,y,z});
        const float angle=DegToRad(180.0*lidOpen);
        for(float x:{-kHalfW,kHalfW}) for(float y:{-kHalfH,kHalfH})
            include({kLidPivot+(x-kLidPivot)*std::cos(angle),y,
                     kHalfD+(x-kLidPivot)*std::sin(angle)});
        const float topMargin=14,bottomMargin=76;
        camera.scale=std::max(0.05f,std::min((width-48)/std::max(1.0f,right-left),
            (height-topMargin-bottomMargin)/std::max(1.0f,bottom-top)))*0.88f;
        camera.centerX=width*0.5f-(left+right)*0.5f*camera.scale;
        camera.centerY=topMargin+(height-topMargin-bottomMargin)*0.5f-(top+bottom)*0.5f*camera.scale;
        const float focus=pose.view.lid;
        camera.scale=original.scale+(camera.scale-original.scale)*focus;
        camera.centerX=original.centerX+(camera.centerX-original.centerX)*focus;
        camera.centerY=original.centerY+(camera.centerY-original.centerY)*focus;
        layout.scale=camera.scale;
    }
    const float fraction=kJewel.spineFraction();
    const float baseFaceVisibility=std::clamp((std::abs(std::cos(theta))-0.04f)/0.12f,0.0f,1.0f);
    const bool trayHasSpines=tray_.Valid() && HasPrintedSpines(tray_.width,tray_.height);
    const bool backHasPrintedSpines=back_.Valid() && (back_.path.empty() || HasPrintedSpines(back_.width,back_.height));
    const bool backHasArtwork=back_.Valid();
    const float trayFraction=trayHasSpines?fraction:0.0f;
    const float backFraction=backHasPrintedSpines?fraction:0.0f;
    constexpr float paperWidth=kJewel.backCenter, paperHeight=kJewel.backHeight;
    // If the back image does not include dedicated spine panels, still build the
    // two spines from the outermost artwork columns so the inlay behaves like a
    // single folded sheet instead of turning into blank plastic.
    const float foldedBackFraction=std::clamp(kJewel.spine/paperWidth,0.01f,0.12f);
    const float backPanelU0=backHasPrintedSpines?backFraction:0.0f;
    const float backPanelU1=backHasPrintedSpines?(1.0f-backFraction):1.0f;
    const float backLeftSpineU0=backHasPrintedSpines?(1.0f-backFraction):std::max(0.0f,1.0f-foldedBackFraction);
    const float backLeftSpineU1=1.0f;
    const float backRightSpineU0=0.0f;
    const float backRightSpineU1=backHasPrintedSpines?backFraction:std::min(1.0f,foldedBackFraction);
    // The printed 6.5 mm spine strip is UV artwork width, not the physical Z
    // distance of the molded case. Stretch that strip to the actual shell wall
    // so both spines meet the plastic instead of floating short of it.
    constexpr float rightFlapDepth=kJewel.baseWallTopZ-kJewel.backPaperZ();
    constexpr float leftFlapDepth=(kHalfD-0.35f)-kJewel.backPaperZ();
    constexpr float paperLeft=-paperWidth/2,paperTop=-paperHeight/2;
    constexpr float paperZ=kJewel.backPaperZ();
    // The outward-facing print is visible through the rear plate, close to
    // its outside surface. Keeping it at the tray floor produced obvious
    // parallax between the back picture and its folded spine.
    constexpr float backPrintZ=-kHalfD+0.24f;
    constexpr float leftBackFlapDepth=(kHalfD-0.35f)-backPrintZ;
    constexpr float rightBackFlapDepth=kJewel.baseWallTopZ-backPrintZ;
    const auto drawPlasticReflection=[&](const PointF (&quad)[4],float grazing,float strength=1.0f,bool drawBroadSurface=true) {
        const auto segmentLength=[](const PointF& a,const PointF& b) {
            const float dx=a.X-b.X, dy=a.Y-b.Y;
            return std::sqrt(dx*dx+dy*dy);
        };
        const float quadWidth=0.5f*(segmentLength(quad[0],quad[1])+segmentLength(quad[3],quad[2]));
        const float quadHeight=0.5f*(segmentLength(quad[0],quad[3])+segmentLength(quad[1],quad[2]));
        const float minorSpan=std::max(1.0f,std::min(quadWidth,quadHeight));
        const float detailLod=std::clamp((minorSpan-10.0f)/26.0f,0.0f,1.0f);
        const float visibility=std::clamp(0.28f+0.72f*std::clamp(grazing,0.0f,1.0f),0.0f,1.0f);
        const float broadAlpha=std::clamp((16.0f+70.0f*visibility)*plasticSweepPower_*strength*(0.65f+0.35f*detailLod),0.0f,255.0f);
        const float edgeAlpha=std::clamp((12.0f+56.0f*visibility)*plasticEdgePower_*strength*(0.45f+0.55f*detailLod),0.0f,255.0f);

        // One broad environmental reflection shared by back/spines.
        // The front may disable this pass so no white haze can cross the printed cover.
        if(drawBroadSurface) {
            const PointF upper{(quad[0].X+quad[1].X)*0.5f,(quad[0].Y+quad[1].Y)*0.5f};
            const PointF lower{(quad[3].X+quad[2].X)*0.5f,(quad[3].Y+quad[2].Y)*0.5f};
            LinearGradientBrush sweep(upper,lower,Color(0,246,251,255),Color(0,246,251,255));
            Color sweepStops[]={Color(0,246,251,255),
                Color(BYTE(std::clamp(broadAlpha*0.24f,0.0f,255.0f)),240,247,253),
                Color(BYTE(std::clamp(broadAlpha*0.72f,0.0f,255.0f)),255,255,255),
                Color(BYTE(std::clamp(broadAlpha*0.10f,0.0f,255.0f)),232,242,250),
                Color(0,246,251,255)};
            REAL sweepPos[]={0.00f,0.10f,0.23f,0.46f,1.00f};
            sweep.SetInterpolationColors(sweepStops,sweepPos,5);
            g.FillPolygon(&sweep,quad,4);
        }

        // Simple edge highlight only, to avoid repeated reflection bands.
        const float edgeWidth=std::max(0.70f,layout.scale*0.18f)*caseEdgeScale_;
        Pen bright(Color(BYTE(std::clamp(edgeAlpha,0.0f,255.0f)),242,249,255),edgeWidth);
        Pen soft(Color(BYTE(std::clamp(edgeAlpha*0.38f,0.0f,255.0f)),214,229,241),edgeWidth*0.90f);
        g.DrawLine(&bright,quad[0],quad[1]);
        g.DrawLine(&bright,quad[1],quad[2]);
        g.DrawLine(&soft,quad[3],quad[0]);
        if(detailLod>0.30f) g.DrawLine(&soft,quad[2],quad[3]);
    };
    // The back shell is a flat plate with perpendicular walls, not a funnel
    // from the printed sheet to the front lid. Keep all rim corners coplanar.
    const auto paperRim=[&](bool inside) {
        const float z=inside?paperZ+0.02f:backPrintZ;
        const float baseW=kHalfW-kJewel.baseSideInset;
        const float baseH=kHalfH-kJewel.baseTopInset;
        const Vec3 outer[]={{-baseW,-baseH,z},{baseW,-baseH,z},
                            {baseW,baseH,z},{-baseW,baseH,z}};
        const Vec3 inner[]={{paperLeft,paperTop,z},{-paperLeft,paperTop,z},
                            {-paperLeft,-paperTop,z},{paperLeft,-paperTop,z}};
        auto project=[&](Vec3 v) { const auto p=camera.Project(v); return PointF(p.x,p.y); };
        SolidBrush glass(Color(20,176,200,216));
        const BYTE rimAlpha=BYTE(std::clamp((30.0f+82.0f*(0.28f+0.72f*baseFaceVisibility))*plasticEdgePower_,0.0f,255.0f));
        Pen edge(Color(rimAlpha,220,235,245),std::max(0.70f,layout.scale*0.20f)*caseEdgeScale_);
        for(int i=0;i<4;++i) {
            const int j=(i+1)%4;
            PointF quad[]={project(outer[i]),project(outer[j]),project(inner[j]),project(inner[i])};
            g.FillPolygon(&glass,quad,4);
            g.DrawLine(&edge,project(outer[i]),project(outer[j]));
        }
    };
    // A continuous side joins the back and front planes. A standalone seam
    // beyond a shorter side makes the lid look detached when viewed edge-on.
    const auto spineGlass=[&](bool right) {
        // The left outer wall is shared with the fixed hinge bay; the smaller
        // rear body still nests under the lid on the opposite side.
        const float x=right?kHalfW-kJewel.baseSideInset:-kHalfW+kJewel.baseSideInset;
        // The spine and fixed ribbed bay share a continuous side wall.
        const float z0=-kHalfD,z1=right?kJewel.baseWallTopZ:kHalfD-0.35f;
        // Keep the base side rectangular. The lid's raised lip is a separate
        // molded layer; tapering this wall made the printed spine look crooked.
        const float rearH=kHalfH-kJewel.baseTopInset;
        const float frontH=rearH;
        auto point=[&](float y,float z) { const auto p=camera.Project({x,y,z}); return PointF(p.x,p.y); };
        PointF face[]={point(-rearH,z0),point(-frontH,z1),point(frontH,z1),point(rearH,z0)};
        SolidBrush glass(Color(right?5:24,155,176,192)); g.FillPolygon(&glass,face,4);
        const float sideFace=std::abs(std::sin(theta));
        const float sideGrazing=1.0f-sideFace;
        drawPlasticReflection(face,sideGrazing,1.08f);
        Pen edge(Color(BYTE(std::clamp(48.0f*plasticEdgePower_,0.0f,255.0f)),160,180,196),std::max(0.65f,layout.scale*0.18f)*caseEdgeScale_);
        edge.SetLineJoin(LineJoinRound);
        g.DrawPolygon(&edge,face,4);
        if(!right) {
            const float lipZ=kHalfD+plasticOverhang;
            PointF lip[]={point(-kHalfH-plasticOverhang,z1),
                          point(-kHalfH-plasticOverhang,lipZ),
                          point(kHalfH+plasticOverhang,lipZ),
                          point(kHalfH+plasticOverhang,z1)};
            SolidBrush raised(Color(24,196,218,233));
            g.FillPolygon(&raised,lip,4);
            Pen catchLight(Color(170,230,241,249),std::max(0.7f,layout.scale*0.20f)*caseEdgeScale_);
            g.DrawLine(&catchLight,lip[1],lip[2]);
        }
    };
    // Shell caps are behind the printed faces. Painting them later lets their
    // far edges show through the cover as diagonal ghost lines during rotation.
    const float baseH=kHalfH-kJewel.baseTopInset;
    if(camera.Visible({0,-1,0},baseH)) DrawShellCap(g,camera,-baseH,layout.scale,caseEdgeScale_);
    if(camera.Visible({0,1,0},baseH)) DrawShellCap(g,camera,baseH,layout.scale,caseEdgeScale_);
    // Back-face culling uses the finite camera position, including case thickness.
    const bool baseFrontVisible=camera.Visible({0,0,1},kHalfD);
    // The lid shell is a physical part even when its printed front is facing
    // away. Its walls must not pop out when the case crosses a side view.
    {

        if (baseFrontVisible) {
            // One continuous sheet: the central panel includes the hinge art.
            // Side flaps share its exact fold edges, without filling shell thickness.
            DrawFace(g,camera,{paperLeft,paperTop,paperZ},
                     {paperWidth,0,0},{0,paperHeight,0},&tray_,trayFraction,1-trayFraction,
                     0xff08090b,0,1,0);
            if(camera.Visible({1,0,0},paperLeft))
                DrawFace(g,camera,{paperLeft,paperTop,paperZ+leftFlapDepth},
                    {0,0,-leftFlapDepth},{0,paperHeight,0},trayHasSpines?&tray_:nullptr,0,trayFraction,0xff08090b,0,1,5);
            if(camera.Visible({-1,0,0},paperLeft))
                DrawFace(g,camera,{-paperLeft,paperTop,paperZ},
                    {0,0,rightFlapDepth},{0,paperHeight,0},trayHasSpines?&tray_:nullptr,1-trayFraction,1,0xff08090b,0,1,5);
            paperRim(true);
            jewel::createTray(g,camera,kJewel,tray_.Valid());

        }
        // The ribbed hinge space belongs to the stationary base. The lid only
        // carries its small pivot tabs, leaving this strip in place when open.
        {
            const float hingeZ=kHalfD-0.36f;
            auto hp=[&](float x,float y) {
                const auto projected=camera.Project({x,y,hingeZ});
                return PointF{projected.x,projected.y};
            };
            PointF hingeArea[]={hp(-kHalfW,-kHalfH),hp(kLidLeft,-kHalfH),
                                hp(kLidLeft,kHalfH),hp(-kHalfW,kHalfH)};
            LinearGradientBrush hingeSheen(hingeArea[0],hingeArea[1],
                                           Color(24,181,202,216),Color(10,115,138,158));
            if(!tray_.Valid() && baseFrontVisible) {
                SolidBrush opaqueBay(Color(255,25,28,30));
                g.FillPolygon(&opaqueBay,hingeArea,4);
            } else if(tray_.Valid()) g.FillPolygon(&hingeSheen,hingeArea,4);
            Pen hingeEdge(Color(BYTE(52*baseFaceVisibility),150,170,184),0.65f*caseEdgeScale_);
            g.DrawPolygon(&hingeEdge,hingeArea,4);
            if(baseFrontVisible) jewel::createHingeSpace(g,camera,kJewel,tray_.Valid());
        }
        // A docked disc lives on the tray, behind the printed cover. It stays
        // present while the lid closes and is revealed as soon as it opens.
        if (pose.discDock>=0.999f && camera.Visible({0,0,1},kHalfD))
            DrawDisc(g,width,height,discAngleDegrees,playerState,1.0f,pose.discOpacity,
                     pose.caseOffsetX,pose.caseOffsetY,lidOpen,pose.sceneScale);
        const float openAngle=DegToRad(180.0*std::clamp(lidOpen,0.0f,1.0f));
        const float lidCos=std::cos(openAngle),lidSin=std::sin(openAngle);
        const float lidFaceVisibility=std::clamp((std::abs(std::cos(theta+openAngle))-0.04f)/0.12f,0.0f,1.0f);
        const auto lidPoint=[&](float x,float y,float depth) {
            return kJewel.frontPoint(x,-y,kHalfD+depth,openAngle);
        };
        // The print belongs only to the outside of the hinged lid.
        const Vec3 normal{-lidSin,0,lidCos};
        const float plane=-kLidPivot*lidSin+kHalfD*lidCos;
        const bool outside=camera.Visible(normal,plane);
        // The front insert is physical paper, not transparent plastic. Always
        // draw an opaque backing so the spine/tray can never show through it
        // while the case rotates. The visible artwork is then drawn on top.
        DrawFace(g,camera,lidPoint(kFrontArtLeft,kFrontArtTop,frontPaperZ-kHalfD-0.006f),
                 {kFrontArtSize*lidCos,0,kFrontArtSize*lidSin},{0,kFrontArtSize,0},
                 nullptr,0.0f,1.0f,0xffe7e4dc,0,1,0);
        if(outside || lidOpen>0.02f)
            DrawFace(g,camera,lidPoint(kFrontArtLeft,kFrontArtTop,frontPaperZ-kHalfD),
                     {kFrontArtSize*lidCos,0,kFrontArtSize*lidSin},{0,kFrontArtSize,0},
                     outside?&front_:&booklet_,outside?0.0f:1.0f,
                     outside?1.0f:0.0f,0xff08090b,0,1,0);
        auto point=[&](float x,float y) {
            const auto p=camera.Project(lidPoint(x,y,0.0f));
            return PointF{p.x,p.y};
        };
        PointF cover[]={point(kLidLeft,-kHalfH-plasticOverhang),
                        point(kHalfW+plasticOverhang,-kHalfH-plasticOverhang),
                        point(kHalfW+plasticOverhang,kHalfH+plasticOverhang),
                        point(kLidLeft,kHalfH+plasticOverhang)};
        // Unified plastic reflection system: one broad sweep + edge catches.
        const float grazing=1.0f-std::abs(std::cos(theta+openAngle));
        if(outside || lidOpen>0.02f) {
            drawPlasticReflection(cover,grazing,0.82f,false);
        }
        // Front plastic now follows the same visual model as the back: one
        // surface reflection and a restrained outer contour. Do not fill the
        // transparent margins/strips individually; those overlapping pieces
        // were the source of the white/translucent bands during rotation.
        const auto lip=[&](float x,float y){ const auto p=camera.Project(lidPoint(x,y,0.0f)); return PointF{p.x,p.y}; };
        const float l=kLidLeft,r=kHalfW+plasticOverhang,
                    t=-kHalfH-plasticOverhang,b=kHalfH+plasticOverhang;
        const PointF outer[]={lip(l,t),lip(r,t),lip(r,b),lip(l,b)};
        const PointF paperOutline[]={lip(kFrontArtLeft,kFrontArtTop),
            lip(kFrontArtLeft+kFrontArtSize,kFrontArtTop),
            lip(kFrontArtLeft+kFrontArtSize,-kFrontArtTop),lip(kFrontArtLeft,-kFrontArtTop)};
        const float faceOn=std::abs(std::cos(theta+openAngle));
        const float frontLineWidth=std::max(0.55f,layout.scale*0.12f)*std::min(caseEdgeScale_,2.0f);
        Pen frontOuter(Color(BYTE(std::clamp((26.0f+42.0f*faceOn)*plasticEdgePower_,0.0f,255.0f)),214,228,239),frontLineWidth);
        g.DrawPolygon(&frontOuter,outer,4);
        Pen paperShadow(Color(95,0,0,0),std::max(0.8f,layout.scale*0.30f));
        g.DrawPolygon(&paperShadow,paperOutline,4);
        for(float y:{t,b}) {
            jewel::polygon(g,camera,{lidPoint(l,y,0),lidPoint(r,y,0),
                lidPoint(r,y,kJewel.lidSkirtBottomZ-kHalfD),
                lidPoint(l,y,kJewel.lidSkirtBottomZ-kHalfD)},
                Color(8,180,198,212));
        }
        // The left molded rail also has depth and follows the opening lid.
        PointF leftWall[]={lip(l,t),lip(l,b),
            PointF{camera.Project(lidPoint(l,b,kJewel.lidSkirtBottomZ-kHalfD)).x,camera.Project(lidPoint(l,b,kJewel.lidSkirtBottomZ-kHalfD)).y},
            PointF{camera.Project(lidPoint(l,t,kJewel.lidSkirtBottomZ-kHalfD)).x,camera.Project(lidPoint(l,t,kJewel.lidSkirtBottomZ-kHalfD)).y}};
        SolidBrush leftGlass(Color(3,170,188,202));
        g.FillPolygon(&leftGlass,leftWall,4);
        // Raised transparent right edge of the lid.
        PointF rightWall[]={lip(r,t),lip(r,b),
            PointF{camera.Project(lidPoint(r,b,kJewel.lidSkirtBottomZ-kHalfD)).x,camera.Project(lidPoint(r,b,kJewel.lidSkirtBottomZ-kHalfD)).y},
            PointF{camera.Project(lidPoint(r,t,kJewel.lidSkirtBottomZ-kHalfD)).x,camera.Project(lidPoint(r,t,kJewel.lidSkirtBottomZ-kHalfD)).y}};
        SolidBrush wall(Color(3,170,190,206));
        g.FillPolygon(&wall,rightWall,4);

        jewel::createFrontDetails(g,camera,kJewel,openAngle,frontPaperZ);
    }
    if (camera.Visible({0,0,-1},-backPrintZ)) {
        DrawFace(g,camera,{-paperLeft,paperTop,backPrintZ},{-paperWidth,0,0},{0,paperHeight,0},
                 &back_,backPanelU0,backPanelU1,0xff333a42,0,1,0);
        const auto bp=[&](float x,float y) { const auto projected=camera.Project({x,y,backPrintZ-0.015f}); return PointF{projected.x,projected.y}; };
        PointF backCover[]={bp(-kHalfW+kJewel.baseSideInset,-kHalfH+kJewel.baseTopInset),
                           bp(kHalfW-kJewel.baseSideInset,-kHalfH+kJewel.baseTopInset),
                           bp(kHalfW-kJewel.baseSideInset,kHalfH-kJewel.baseTopInset),
                           bp(-kHalfW+kJewel.baseSideInset,kHalfH-kJewel.baseTopInset)};
        const float backGrazing=1.0f-std::abs(std::cos(theta));
        drawPlasticReflection(backCover,backGrazing,1.12f);
        paperRim(false);
    }
    if (camera.Visible({-1,0,0},kHalfW-kJewel.baseSideInset)) {
        DrawFace(g,camera,{paperLeft,paperTop,backPrintZ},{0,0,leftBackFlapDepth},{0,paperHeight,0},
                 backHasArtwork?&back_:nullptr,backLeftSpineU0,backLeftSpineU1,0xff343b44,0,1,0);
        spineGlass(false);
    }
    if (camera.Visible({1,0,0},kHalfW-kJewel.baseSideInset)) {
        DrawFace(g,camera,{-paperLeft,paperTop,backPrintZ+rightBackFlapDepth},{0,0,-rightBackFlapDepth},{0,paperHeight,0},
                 backHasArtwork?&back_:nullptr,backRightSpineU0,backRightSpineU1,0xff343b44,0,1,0);
        spineGlass(true);
    }
    if(pose.debugJewelCase) jewel::debugCase(g,camera,kJewel,DegToRad(180*lidOpen));
}


void Renderer::DrawPlayer(Graphics& g,int width,int height) {
    const auto layout=SceneLayout::Fit(width,height);
    const float side=137.0f*layout.scale;
    const float x=layout.discX-side*0.5f,y=layout.discY-side*0.5f;
    const float radius=8.0f*layout.scale;
    GraphicsPath outline;
    outline.AddArc(x,y,2*radius,2*radius,180,90);
    outline.AddArc(x+side-2*radius,y,2*radius,2*radius,270,90);
    outline.AddArc(x+side-2*radius,y+side-2*radius,2*radius,2*radius,0,90);
    outline.AddArc(x,y+side-2*radius,2*radius,2*radius,90,90);
    outline.CloseFigure();
    SolidBrush shadow(Color(100,0,0,0));
    g.TranslateTransform(0,2.5f*layout.scale);
    g.FillPath(&shadow,&outline);
    g.ResetTransform();
    LinearGradientBrush base(RectF(x,y,side,side),Color(255,61,66,72),
                             Color(255,25,28,33),LinearGradientModeForwardDiagonal);
    g.FillPath(&base,&outline);
    Pen rim(Color(185,120,131,143),std::max(1.0f,layout.scale*0.45f));
    g.DrawPath(&rim,&outline);
    // Perforated top surface stays behind the CD, like a compact player.
    SolidBrush hole(Color(190,12,15,20));
    const float pitch=5.6f*layout.scale,dot=0.58f*layout.scale;
    for(int row=-11;row<=11;++row) for(int col=-11;col<=11;++col) {
        const float px=layout.discX+col*pitch,py=layout.discY+row*pitch;
        if(std::hypot(float(col),float(row))<9.9f) continue;
        if(px<x+5*layout.scale || px>x+side-5*layout.scale ||
           py<y+5*layout.scale || py>y+side-5*layout.scale) continue;
        g.FillEllipse(&hole,px-dot,py-dot,2*dot,2*dot);
    }
    SolidBrush well(Color(255,13,17,23));
    const float wellRadius=58.5f*layout.scale;
    g.FillEllipse(&well,layout.discX-wellRadius,layout.discY-wellRadius,
                  2*wellRadius,2*wellRadius);
    Pen wellEdge(Color(125,117,139,155),std::max(0.9f,layout.scale*0.24f));
    g.DrawEllipse(&wellEdge,layout.discX-wellRadius,layout.discY-wellRadius,
                  2*wellRadius,2*wellRadius);
    DrawHub(g,[&](float dx,float dy) {
        return PointF{layout.discX+dx*layout.scale,layout.discY+dy*layout.scale};
    },kJewel.holeDiameter/2,layout.scale,false);

}

void Renderer::DrawDisc(Graphics& g, int width, int height,
                        double angleDegrees, int /*playerState*/, float dock, float opacity,
                        float offsetX, float offsetY,float lidOpen,float sceneScale) {
    if (opacity<=0.001f) return;
    const auto playerLayout=SceneLayout::Fit(width,height);
    auto caseLayout=LayoutForPose(width,height,lidOpen);
    caseLayout.scale*=sceneScale;
    dock=std::clamp(dock,0.0f,1.0f);
    opacity=std::clamp(opacity,0.0f,1.0f);
    const float discScale=playerLayout.scale*(1.0f-dock)+caseLayout.scale*(Perspective::distance/(Perspective::distance-(kJewel.discZ()+kJewel.discThickness/2)))*dock;
    const float centerX=playerLayout.discX+(caseLayout.caseX+kJewel.discCenterX*caseLayout.scale+
                         offsetX-playerLayout.discX)*dock;
    const float centerY=playerLayout.discY+(caseLayout.caseY-kJewel.discCenterY*caseLayout.scale+offsetY-playerLayout.discY)*dock-
                        18.0f*discScale*std::sin(dock*3.14159265f);
    const float diameter=mmToWorld(kJewel.discDiameter)*discScale;
    const float radius = diameter * 0.5f;
    const float printRadius=radius-1.5f*discScale;
    const RectF discRect(centerX - radius, centerY - radius, diameter, diameter);
    const float hole = mmToWorld(kJewel.holeDiameter/2)*discScale;
    const float innerSilverRadius=hole*1.48f;
    // One fixed overhead source produces a circular, concentrated reflection.
    const float lightX=centerX;
    const float lightY=centerY-radius*0.64f;
    const float lightReach=std::max(radius*1.10f*discLightSize_,1.0f);
    const float inverseLightReachSquared=1.0f/(lightReach*lightReach);
    const float lightDirectionX=lightX-centerX;
    const float lightDirectionY=lightY-centerY;
    const float lightDirectionLength=std::hypot(lightDirectionX,lightDirectionY);
    const float axisX=lightDirectionLength>1.0f ? lightDirectionX/lightDirectionLength : 0.0f;
    const float axisY=lightDirectionLength>1.0f ? lightDirectionY/lightDirectionLength : -1.0f;

    // Sample the rotating label directly into the frame. GDI+ rotated images
    // through a path clip become disproportionately expensive at large sizes.
    // The lower polycarbonate edge gives the disc visible thickness.
    SolidBrush discSide(Color(BYTE(210*opacity),93,101,113));
    g.FillEllipse(&discSide,RectF(centerX-radius,centerY-radius+kJewel.discThickness*discScale,diameter,diameter));
    g.Flush(FlushIntentionSync);
    const float theta=DegToRad(angleDegrees), cosine=std::cos(theta), sine=std::sin(theta);
    const bool textured=disc_.Valid() && !disc_.pixels.empty();
    const std::vector<uint32_t>* discPixels=&disc_.pixels;
    const std::vector<uint8_t>* silverPixels=&disc_.silverMask;
    const std::vector<uint8_t>* halftonePixels=&disc_.halftoneMask;
    const std::vector<uint8_t>* blackPixels=&disc_.broadBlackMask;
    int discWidth=disc_.width,discHeight=disc_.height;
    if(textured) {
        for(const auto& mip:disc_.mipmaps) {
            if(std::max(float(discWidth),float(discHeight))/std::max(1.0f,diameter)<=1.5f) break;
            discPixels=&mip.pixels;
            silverPixels=&mip.silverMask;
            halftonePixels=&mip.halftoneMask;
            blackPixels=&mip.broadBlackMask;
            discWidth=mip.width; discHeight=mip.height;
        }
    }
    auto lerp=[](uint32_t a,uint32_t b,unsigned weight) {
        const unsigned inverse=256-weight;
        return ((((a&0x00ff00ff)*inverse+(b&0x00ff00ff)*weight)>>8)&0x00ff00ff) |
               ((((a>>8)&0x00ff00ff)*inverse+((b>>8)&0x00ff00ff)*weight)&0xff00ff00);
    };
    auto sampleColor=[&](int px,int py)->uint32_t {
        if(!textured || discWidth<=0 || discHeight<=0) return 0xffffffff;
        px=std::clamp(px,0,discWidth-1); py=std::clamp(py,0,discHeight-1);
        return (*discPixels)[static_cast<size_t>(py)*discWidth+px];
    };
    auto lumaOf=[](uint32_t pixel)->float {
        const float r=float((pixel>>16)&255), g=float((pixel>>8)&255), b=float(pixel&255);
        return 0.2126f*r + 0.7152f*g + 0.0722f*b;
    };
    auto sampleSilver=[&](int px,int py)->float {
        if(silverPixels->empty() || discWidth<=0 || discHeight<=0) return 0.0f;
        px=std::clamp(px,0,discWidth-1); py=std::clamp(py,0,discHeight-1);
        return float((*silverPixels)[static_cast<size_t>(py)*discWidth+px])/255.0f;
    };
    const int top=std::max(0,int(centerY-radius)), bottom=std::min(frameHeight_-1,int(centerY+radius));
    for(int y=top;y<=bottom;++y) {
        const float dy=y+0.5f-centerY;
        const float reach=std::sqrt(std::max(0.0f,radius*radius-dy*dy));
        const int left=std::max(0,int(std::ceil(centerX-reach-0.5f)));
        const int right=std::min(frameWidth_-1,int(centerX+reach-0.5f));
        for(int x=left;x<=right;++x) {
            const float dx=x+0.5f-centerX;
            const float radiusSquared=dx*dx+dy*dy;
            if(radiusSquared<hole*hole) continue;
            // These two unprinted bands belong to the disc, not to the scan.
            const bool silverRing=radiusSquared>=printRadius*printRadius ||
                                  radiusSquared<innerSilverRadius*innerSilverRadius;
            const bool printed=!silverRing;
            uint32_t color=0xffa0a5ad;
            float exposedSilver=1.0f;
            float inkMetalBleed=0.0f;
            float inkEdge=0.0f;
            float inkEmboss=0.0f;
            float inkMicroTexture=0.0f;
            float inkLumaRelief=0.0f;
            float inkRoughnessBias=0.0f;
            float sourceLuma=196.0f;
            float sourceChroma=0.0f;
            if(textured && printed) {
                const float sx=std::clamp(((cosine*dx+sine*dy)/(2*printRadius)+0.5f)*(discWidth-1),0.0f,float(discWidth-1));
                const float sy=std::clamp(((-sine*dx+cosine*dy)/(2*printRadius)+0.5f)*(discHeight-1),0.0f,float(discHeight-1));
                const int ix=int(sx), iy=int(sy), nx=std::min(ix+1,discWidth-1), ny=std::min(iy+1,discHeight-1);
                const unsigned fx=unsigned((sx-ix)*256), fy=unsigned((sy-iy)*256);
                color=lerp(lerp((*discPixels)[iy*discWidth+ix],(*discPixels)[iy*discWidth+nx],fx),
                           lerp((*discPixels)[ny*discWidth+ix],(*discPixels)[ny*discWidth+nx],fx),fy);
                const float cr=float((color>>16)&255), cg=float((color>>8)&255), cb=float(color&255);
                sourceLuma=0.2126f*cr+0.7152f*cg+0.0722f*cb;
                const float maxC=std::max({cr,cg,cb}), minC=std::min({cr,cg,cb});
                sourceChroma=(maxC-minC)/255.0f;
                if(!silverPixels->empty()) {
                    const unsigned topMask=((*silverPixels)[iy*discWidth+ix]*(256-fx)+
                        (*silverPixels)[iy*discWidth+nx]*fx)>>8;
                    const unsigned bottomMask=((*silverPixels)[ny*discWidth+ix]*(256-fx)+
                        (*silverPixels)[ny*discWidth+nx]*fx)>>8;
                    exposedSilver=float((topMask*(256-fy)+bottomMask*fy)>>8)/255.0f;
                } else exposedSilver=0.0f;
                const float inkCoverage=std::clamp(1.0f-exposedSilver,0.0f,1.0f);
                const float sourceLumaNorm=sourceLuma/255.0f;
                const float microA=std::sin(sx*0.33f+sy*0.21f+0.6f);
                const float microB=std::sin(sx*1.07f-sy*0.73f+2.1f);
                const float microC=std::sin((sx+sy)*0.61f+1.3f);
                const float microField=std::clamp(0.5f+0.22f*microA+0.18f*microB+0.10f*microC,0.0f,1.0f);
                inkMicroTexture=inkCoverage*discInkTexturePower_*((microField-0.5f)*2.0f);
                inkLumaRelief=inkCoverage*discInkLumaReliefPower_*(0.62f-sourceLumaNorm);
                inkRoughnessBias=inkCoverage*discInkRoughnessContrastPower_*(0.5f-sourceLumaNorm);
                if(discHalftonePower_>0.0f) {
                    const float smoothNoise=0.5f+0.5f*std::sin(sx*0.083f+sy*0.047f)*
                        std::sin(sx*0.031f-sy*0.071f+1.7f);
                    const float luminanceBias=0.45f+0.55f*sourceLumaNorm;
                    inkMetalBleed=inkCoverage*discHalftonePower_*
                        (0.055f+0.085f*luminanceBias+0.035f*smoothNoise);
                }
                const int cix=std::clamp(int(std::lround(sx)),0,discWidth-1);
                const int ciy=std::clamp(int(std::lround(sy)),0,discHeight-1);
                const float leftLum=lumaOf(sampleColor(cix-1,ciy));
                const float rightLum=lumaOf(sampleColor(cix+1,ciy));
                const float upLum=lumaOf(sampleColor(cix,ciy-1));
                const float downLum=lumaOf(sampleColor(cix,ciy+1));
                const float silverGradX=sampleSilver(cix+1,ciy)-sampleSilver(cix-1,ciy);
                const float silverGradY=sampleSilver(cix,ciy+1)-sampleSilver(cix,ciy-1);
                const float gradX=(rightLum-leftLum)/255.0f + silverGradX*1.8f;
                const float gradY=(downLum-upLum)/255.0f + silverGradY*1.8f;
                const float gradLen=std::sqrt(gradX*gradX+gradY*gradY);
                inkEdge=std::clamp((0.85f*gradLen+1.15f*std::sqrt(silverGradX*silverGradX+silverGradY*silverGradY))
                    *inkCoverage,0.0f,1.0f);
                if(gradLen>0.0001f) {
                    const float pseudoLightX=-0.58f, pseudoLightY=-0.81f;
                    inkEmboss=((gradX*pseudoLightX)+(gradY*pseudoLightY))/gradLen;
                    inkEmboss*=inkEdge;
                }
            }
            const float lightDeltaX=(x+0.5f-lightX);
            const float lightDeltaY=(y+0.5f-lightY);
            const float lightFalloff=std::max(0.0f,1.0f-
                (lightDeltaX*lightDeltaX+lightDeltaY*lightDeltaY)*inverseLightReachSquared);
            const float beam=lightFalloff*lightFalloff;
            const float core=beam*beam*lightFalloff;
            // Two faint reflections of the surroundings, curved around the
            // round surface. They stay in scene space while the label rotates.
            const float surfaceX=dx/radius,surfaceY=dy/radius;
            const float along=(dx*axisX+dy*axisY)/radius;
            const float across=(dx*axisY-dy*axisX)/radius;
            auto softArc=[](float x,float y,float centerX,float span,
                            float curveY,float bend,float width) {
                const float along=(x-centerX)/span;
                const float envelope=std::max(0.0f,1.0f-along*along);
                const float distance=std::abs(y-(curveY+bend*along*along))/width;
                const float cross=std::max(0.0f,1.0f-distance);
                return envelope*envelope*cross*cross*(3.0f-2.0f*cross);
            };
            float ambientArcs=0.0f;
            if(exposedSilver>0.02f) {
                ambientArcs=0.13f*softArc(surfaceX,surfaceY,-0.26f,0.69f,
                    -0.32f,0.14f,0.22f)+
                    0.07f*softArc(surfaceX,surfaceY,0.50f,0.36f,0.13f,0.16f,0.13f);
            }
            const float streakCurve=across+0.19f*(along-0.12f)*(along-0.12f)-0.03f;
            const float streakWidth=0.10f+0.05f/std::max(0.35f,discLightSize_);
            const float streakCross=std::clamp(1.0f-std::abs(streakCurve)/streakWidth,0.0f,1.0f);
            const float streakAlong=std::clamp(1.0f-std::abs(along-0.06f)/0.92f,0.0f,1.0f);
            const float anisotropicMetal=discAnisotropyPower_*streakCross*streakCross*streakCross*streakCross*
                streakAlong*streakAlong*(0.65f+0.35f*std::clamp(std::abs(across)*1.8f,0.0f,1.0f));
            // At maximum power, exposed metal reaches true white at the
            // source; the default remains reflective without clipping it.
            const float mirrorReflection=std::clamp(0.035f+discLightPower_*
                (0.48f*beam+0.32f*core+ambientArcs+0.28f*anisotropicMetal),0.0f,1.0f);
            // Printed artwork has a glossy coating too. A tight highlight
            // becomes nearly white at maximum power without washing out the
            // rest of the label or treating black ink as silver.
            const float varnish=core*core*core;
            const float inkCoverage=printed?std::clamp(1.0f-exposedSilver,0.0f,1.0f):0.0f;
            const float lowChroma=1.0f-sourceChroma;
            const float roughnessResponse=1.0f+
                0.14f*std::max(0.0f,inkRoughnessBias)-0.22f*std::max(0.0f,-inkRoughnessBias);
            const float textureResponse=1.0f+0.10f*inkMicroTexture;
            const float satinLobe=(0.16f*beam+0.08f*core+0.06f*ambientArcs+0.18f*varnish+0.05f*anisotropicMetal)*
                (0.80f+0.20f*lowChroma)*roughnessResponse*textureResponse;
            const float inkReflection=std::clamp(0.008f+discLightPower_*discInkSheenPower_*satinLobe+
                std::max(0.0f,discLightPower_-1.0f)*0.34f*core*core+
                0.018f*std::max(0.0f,inkMicroTexture),0.0f,1.0f);
            const float reflection=std::clamp(inkReflection+
                (mirrorReflection-inkReflection)*exposedSilver*
                (printed?discNeutralReflection_:1.0f),0.0f,1.0f);
            // The data tracks behave like a diffraction grating. Instead of three
            // discrete painted stripes, use a broad angle-dependent spectral field
            // with curved phase variation. This reads as pearlescent CD diffraction.
            float redBand=0.0f,greenBand=0.0f,blueBand=0.0f,rainbow=0.0f;
            if(discRainbowEnabled_ && discRainbowPower_>0.0f &&
               printed && exposedSilver>0.02f) {
                const float radial=std::sqrt(radiusSquared)/radius;
                const float azimuth=std::atan2(surfaceY,surfaceX);
                const float footprint=0.78f+0.34f*discRainbowSize_;
                const float lightLobe=std::max(0.0f,1.0f-
                    std::pow((along-0.38f)/(0.78f*footprint),2.0f)-
                    std::pow(across/(0.92f*footprint),2.0f));
                if(lightLobe>0.0f) {
                    const float curved=across+0.18f*(along-0.24f)*(along-0.24f)+
                        0.045f*std::sin(azimuth*3.0f+radial*7.0f);
                    const float phase=(curved*(8.5f/std::max(0.35f,discRainbowSize_)))+
                        radial*3.2f+along*1.35f+0.28f*std::sin(azimuth*5.0f);
                    const float twoPi=6.2831853071795864769f;
                    redBand  =0.5f+0.5f*std::cos(phase);
                    greenBand=0.5f+0.5f*std::cos(phase-twoPi/3.0f);
                    blueBand =0.5f+0.5f*std::cos(phase-2.0f*twoPi/3.0f);
                    // Keep the spectrum pastel/metallic rather than RGB neon.
                    redBand  =0.30f+0.70f*redBand;
                    greenBand=0.30f+0.70f*greenBand;
                    blueBand =0.30f+0.70f*blueBand;
                    const float pearlescent=lightLobe*lightLobe*(0.38f+0.62f*beam)+
                        0.18f*anisotropicMetal*lightLobe;
                    const float grooveVariation=0.88f+0.12f*std::sin(radial*92.0f+azimuth*2.0f);
                    rainbow=std::clamp(0.33f*discLightPower_*discRainbowPower_*
                        exposedSilver*pearlescent*grooveVariation*(1.0f-0.82f*core),0.0f,0.72f);
                }
            }
            // A radial bevel catches the overhead source only on its upper arc.
            // Keep this in scene space, independently of the rotating label.
            const float radialDistance=std::sqrt(radiusSquared);
            const float upward=std::clamp(-dy/radialDistance,0.0f,1.0f);
            const float up2=upward*upward,up4=up2*up2,up8=up4*up4;
            const float edgeCatch=up8*up8*up2;
            const float bevel=std::clamp((radialDistance-printRadius)/
                std::max(0.1f,radius-printRadius),0.0f,1.0f);
            const float hubBevel=std::clamp(1.0f-std::abs(radialDistance-innerSilverRadius)/
                std::max(0.75f,discScale*0.7f),0.0f,1.0f);
            const float bevelWeight=std::max(bevel,hubBevel);
            const unsigned alpha=color>>24;
            // A muted aluminum substrate remains visible beneath exposed
            // areas even outside the spotlight; ink retains its scan colour.
            const float substrateShade=4.0f*(0.5f-radiusSquared/(radius*radius))+
                2.0f*surfaceX;
            uint32_t result=0xff000000;
            for(int shift=0;shift<24;shift+=8) {
                const float source=float(((color>>shift)&255)+(0xa0*(255-alpha)+127)/255);
                const float silverBase=float(shift==16?176:shift==8?181:190)-
                    105.0f*discSilverDarkness_;
                const float zoneLift=discMetalZonePower_*(hubBevel*(shift==16?15.0f:shift==8?17.0f:20.0f)+
                    bevel*(shift==16?5.0f:shift==8?6.0f:8.0f));
                const float metalBase=silverBase*0.94f+source*0.06f+substrateShade+zoneLift;
                // Reflectivity does not replace the printed colours; instead a little
                // aluminum can softly show through the ink layer without visible dots.
                const float substrate=printed?inkMetalBleed:1.0f;
                const float base=source*(1.0f-substrate)+metalBase*substrate;
                const float reflected=base+(255.0f-base)*reflection;
                const float tintedSpecMix=printed?std::clamp((0.06f+0.015f*std::max(0.0f,inkMicroTexture))*discInkSheenPower_*inkCoverage*(0.7f+0.3f*lowChroma),0.0f,0.24f):0.0f;
                const float tintedSpecTarget=std::min(255.0f,source*1.03f+10.0f);
                const float satinColor=reflected+(tintedSpecTarget-reflected)*tintedSpecMix;
                const float spectral=78.0f+177.0f*(shift==16?redBand:shift==8?greenBand:blueBand);
                const float faceColor=satinColor+(spectral-satinColor)*rainbow;
                const float bevelBase=(shift==16?68.0f:shift==8?74.0f:82.0f)+
                    42.0f*upward;
                const float bevelReflection=std::clamp(discLightPower_*
                    (0.20f*upward*upward+0.88f*edgeCatch),0.0f,1.0f);
                const float bevelColor=bevelBase+(255.0f-bevelBase)*bevelReflection;
                const float edgeRelief=printed?discInkReliefPower_*inkEmboss*(7.0f+11.0f*inkEdge):0.0f;
                const float lumaRelief=printed?inkLumaRelief*(3.5f+2.0f*lowChroma):0.0f;
                const float textureShade=printed?inkMicroTexture*(2.2f+1.4f*inkCoverage):0.0f;
                const float reliefOffset=edgeRelief+lumaRelief+textureShade;
                const float finalColor=faceColor+(bevelColor-faceColor)*bevelWeight+reliefOffset;
                result|=unsigned(std::clamp(finalColor,0.0f,255.0f))<<shift;
            }
            auto& destination=framePixels_[static_cast<size_t>(y)*frameWidth_+x];
            if (opacity>=0.999f) destination=result;
            else {
                uint32_t blended=0xff000000;
                for(int shift=0;shift<24;shift+=8) {
                    const unsigned foreground=(result>>shift)&255,background=(destination>>shift)&255;
                    blended|=unsigned(foreground*opacity+background*(1-opacity))<<shift;
                }
                destination=blended;
            }
        }
    }

    if(!textured) {
        // A readable, neutral pressed-CD label replaces a missing cdART scan.
        const GraphicsState saved=g.Save();
        g.TranslateTransform(centerX,centerY);
        g.RotateTransform(float(angleDegrees));
        FontFamily family(L"Segoe UI");
        Font title(&family,std::max(10.0f,radius*0.14f),FontStyleBold,UnitPixel);
        Font detail(&family,std::max(8.0f,radius*0.065f),FontStyleRegular,UnitPixel);
        SolidBrush ink(Color(BYTE(205*opacity),47,55,65));
        StringFormat centered;
        centered.SetAlignment(StringAlignmentCenter);
        g.DrawString(L"COMPACT DISC",-1,&title,
                     RectF(-radius*0.78f,-radius*0.57f,radius*1.56f,radius*0.25f),
                     &centered,&ink);
        g.DrawString(L"DIGITAL AUDIO",-1,&detail,
                     RectF(-radius*0.58f,-radius*0.29f,radius*1.16f,radius*0.15f),
                     &centered,&ink);
        Pen labelRule(Color(BYTE(110*opacity),75,85,96),std::max(0.8f,discScale*0.22f));
        g.DrawLine(&labelRule,-radius*0.62f,-radius*0.10f,radius*0.62f,-radius*0.10f);
        g.Restore(saved);
    }

    // Thin translucent polycarbonate lip: restrained on the sides, with a
    // concentrated upper catch. No uniform white outline over the metal.
    for(int segment=0;segment<120;++segment) {
        const float degrees=segment*3.0f;
        const float up=std::max(0.0f,-std::sin(DegToRad(degrees+1.5f)));
        const float catchLight=std::clamp(discLightPower_*
            (0.16f*up+0.84f*std::pow(up,22.0f)),0.0f,1.0f);
        const BYTE intensity=BYTE(120.0f+135.0f*catchLight);
        Pen lip(Color(BYTE((65.0f+155.0f*catchLight)*opacity),intensity,
            BYTE(std::min(255,int(intensity)+5)),BYTE(std::min(255,int(intensity)+10))),
            std::max(0.65f,discScale*0.40f));
        g.DrawArc(&lip,discRect,degrees,3.05f);
    }
    Pen printEdge(Color(BYTE(130*opacity),115,125,137),std::max(0.8f,discScale*0.28f));
    g.DrawEllipse(&printEdge,RectF(centerX-printRadius,centerY-printRadius,2*printRadius,2*printRadius));

    SolidBrush holeBrush(Color(BYTE(255*opacity),15,16,19));
    g.FillEllipse(&holeBrush, RectF(centerX - hole, centerY - hole, hole * 2.0f, hole * 2.0f));
    Pen holeEdge(Color(BYTE(150*opacity), 240, 245, 250), std::max(1.0f, diameter * 0.006f));
    g.DrawEllipse(&holeEdge, RectF(centerX - hole, centerY - hole, hole * 2.0f, hole * 2.0f));
    if(dock>0.999f) {
        Perspective seated{1,0,caseLayout.caseX+offsetX,caseLayout.caseY+offsetY,caseLayout.scale};
        jewel::createHub(g,seated,kJewel,tray_.Valid(),true);
    } else if(dock<0.025f) {
        DrawHub(g,[&](float dx,float dy) {
            return PointF{centerX+dx*discScale,centerY+dy*discScale};
        },kJewel.holeDiameter/2,discScale,false,theta,opacity);
    }

}

void Renderer::DrawViewControls(Graphics& g,int width,int height,const ViewState& view) {
    if(view.bookletGallery) {
        SolidBrush background(Color(255,18,21,26)); g.FillRectangle(&background,0,0,width,height);
        const int left=std::max(12,(width-740)/2);
        const int field=std::max(90,(std::min(width-24,740)-238)/2);
        DrawTextCentered(g,Tr(L"Álbum"),RectF(float(left),10,50,30),13,Color(255,226,231,238));
        DrawTextCentered(g,Tr(L"Artista"),RectF(float(left+field+66),10,54,30),13,Color(255,226,231,238));
        const auto sections=ArtworkSections(width,height);
        for(size_t i=0;i<sections.size();++i) {
            const auto& b=sections[i];
            const bool selected=i==static_cast<size_t>(view.artworkPart);
            SolidBrush fill(selected?Color(255,64,91,111):Color(255,39,55,69));
            g.FillRectangle(&fill,b.x,b.y,b.w,b.h);
            const bool pending=view.stagedArtworkDeletions[i] || !view.stagedArtworkUrls[i].empty();
            const std::wstring label=std::wstring(Tr(ArtworkPartNames[i]))+(pending?L" *":view.hasArtwork[i]?L"  ✓":L"");
            DrawTextCentered(g,label,RectF(float(b.x),float(b.y),float(b.w),float(b.h)),12,
                Color(255,235,240,245));
        }
        const auto part=static_cast<size_t>(view.artworkPart);
        const auto& selectedPath=view.stagedArtworkThumbnails[part];
        if(galleryCurrentPath_!=view.currentArtwork) {
            galleryCurrentPath_=view.currentArtwork;
            galleryCurrentRevision_=view.galleryRevision;
            galleryCurrentImage_=galleryCurrentPath_.empty()?ImageAsset{}:LoadImage(galleryCurrentPath_,400);
        }
        if(gallerySelectedPath_!=selectedPath) {
            gallerySelectedPath_=selectedPath;
            gallerySelectedRevision_=view.galleryRevision;
            gallerySelectedImage_=gallerySelectedPath_.empty()?ImageAsset{}:LoadImage(gallerySelectedPath_,400);
        }
        const int previewWidth=std::max(45,std::min(150,(width-90)/2));
        const int previewHeight=95;
        const int previewLeft=(width-2*previewWidth-42)/2;
        auto drawPreview=[&](const ImageAsset& img,int left,const std::wstring& empty) {
            SolidBrush panel(Color(255,29,35,42));
            g.FillRectangle(&panel,left,107,previewWidth,previewHeight);
            Pen border(Color(200,95,115,131),1);
            g.DrawRectangle(&border,left,107,previewWidth,previewHeight);
            if(img.Valid()) {
                const float fit=std::min(float(previewWidth-8)/img.width,float(previewHeight-8)/img.height);
                const float w=img.width*fit,h=img.height*fit;
                g.DrawImage(img.bitmap.get(),RectF(left+(previewWidth-w)*0.5f,107+(previewHeight-h)*0.5f,w,h));
            } else DrawTextCentered(g,empty,RectF(float(left),107,float(previewWidth),previewHeight),13,
                Color(255,195,207,217));
        };
        DrawTextCentered(g,Tr(L"Actual"),RectF(float(previewLeft),89,float(previewWidth),18),12,Color(255,220,230,239));
        DrawTextCentered(g,Tr(L"Al guardar"),RectF(float(previewLeft+previewWidth+42),89,float(previewWidth),18),12,Color(255,220,230,239));
        drawPreview(galleryCurrentImage_,previewLeft,Tr(L"Vacío"));
        drawPreview(gallerySelectedImage_,previewLeft+previewWidth+42,
            view.stagedArtworkDeletions[part]?Tr(L"Quitar"):Tr(L"Sin cambio"));
        std::vector<std::filesystem::path> pagePaths;
        const size_t first=size_t(view.bookletPage)*6;
        for(size_t i=first;i<std::min(view.bookletThumbnails.size(),first+6);++i)
            pagePaths.push_back(view.bookletThumbnails[i]);
        if(galleryPaths_!=pagePaths || galleryLoadedRevision_!=view.galleryRevision) {
            std::vector<ImageAsset> updatedImages;
            updatedImages.reserve(pagePaths.size());
            for(const auto& path:pagePaths) {
                auto found=std::find(galleryPaths_.begin(),galleryPaths_.end(),path);
                if(found!=galleryPaths_.end()) {
                    const size_t oldIndex=size_t(std::distance(galleryPaths_.begin(),found));
                    if(oldIndex<galleryImages_.size() && galleryImages_[oldIndex].Valid()) {
                        updatedImages.push_back(std::move(galleryImages_[oldIndex]));
                        continue;
                    }
                }
                updatedImages.push_back(std::filesystem::exists(path)?LoadImage(path,300):ImageAsset{});
            }
            galleryPaths_=std::move(pagePaths);
            galleryImages_=std::move(updatedImages);
            galleryLoadedRevision_=view.galleryRevision;
        }
        const auto tiles=BookletTiles(width,height);
        for(size_t i=0;i<tiles.size();++i) {
            const size_t index=first+i;
            if(i>=galleryImages_.size()) break;
            const auto& b=tiles[i]; auto& img=galleryImages_[i];
            if(!img.Valid()) continue;
            const bool chosen=index<view.bookletThumbnails.size() &&
                view.stagedArtworkThumbnails[part]==view.bookletThumbnails[index] &&
                !view.stagedArtworkUrls[part].empty();
            if(chosen) {
                SolidBrush highlight(Color(255,64,91,111));
                g.FillRectangle(&highlight,b.x-3,b.y-3,b.w+6,b.h+6);
            }
            if(img.Valid()) {
                const int side=std::max(1,std::min(b.w,b.h-62));
                const float fit=std::min(float(side)/img.width,float(side)/img.height);
                const float w=img.width*fit,h=img.height*fit;
                g.DrawImage(img.bitmap.get(),RectF(b.x+(b.w-w)*0.5f,b.y+(side-h)*0.5f,w,h));
            }
            SolidBrush caption(Color(255,24,29,35));
            g.FillRectangle(&caption,b.x,b.y+b.h-60,b.w,60);
            DrawTextCentered(g,chosen?Tr(L"Elegido"):Tr(L"Elegir"),
                RectF(float(b.x),float(b.y+b.h-23),float(b.w),23),12,Color(255,235,240,245));
            if(index<view.bookletLabels.size() && !view.bookletLabels[index].empty()) {
                const auto& label=view.bookletLabels[index];
                const auto split=label.find(L" · ");
                const auto source=label.substr(0,split);
                std::wstring detail=split==std::wstring::npos?L"":label.substr(split+3);
                if(detail.starts_with(L"Release ")) {
                    detail.replace(0,8,Tr(L"Release "));
                    for(const auto* suffix:{L" - FIRST",L" - LAST",L" - Tray",L" - Similar a portada",L" - portada a la derecha, usar izquierda"}) {
                        const auto pos=detail.find(suffix);
                        if(pos!=std::wstring::npos) detail.replace(pos,wcslen(suffix),Tr(suffix));
                    }
                }
                DrawTextCentered(g,source,
                    RectF(float(b.x+3),float(b.y+b.h-59),float(b.w-6),18),12,
                    Color(255,238,243,250));
                DrawTextCentered(g,detail,
                    RectF(float(b.x+3),float(b.y+b.h-41),float(b.w-6),17),10,
                    Color(255,215,225,238));
            }
        }
        if(!view.artworkStatus.empty())
            DrawTextCentered(g,view.artworkStatus,RectF(8,203,float(width-16),18),12,Color(255,215,225,238));
        if(view.bookletThumbnails.empty() && !view.searchingArtwork) {
            const auto title=std::wstring(Tr(L"Sin resultados para "))+Tr(ArtworkPartNames[part]);
            DrawTextCentered(g,title,RectF(12,float(height/2-20),float(width-24),32),20,Color(255,231,238,245));
            DrawTextCentered(g,Tr(L"Edita el álbum o el artista y pulsa Buscar, o elige un archivo de tu equipo."),
                RectF(12,float(height/2+18),float(width-24),30),14,Color(255,164,182,197));
        }
        const auto actions=ArtworkGalleryActions(width,height);
        for(const auto& b:actions) {
            const bool colorBack=b.action==ViewAction::CorrectBackColor && view.artworkPart==ArtworkPart::Back;
            const bool colorTray=b.action==ViewAction::CorrectBackColor && view.artworkPart==ArtworkPart::Tray && !view.hasTray;
            const bool cropDisc=b.action==ViewAction::CorrectBackColor && view.artworkPart==ArtworkPart::Disc;
            if(b.action==ViewAction::CorrectBackColor && !colorBack && !colorTray && !cropDisc) continue;
            bool enabled=true;
            std::wstring label;
            switch(b.action) {
            case ViewAction::ChooseArtwork: label=Tr(L"Elegir archivo…"); break;
            case ViewAction::PinMusicBrainz: label=Tr(L"Edición ▾"); break;
            case ViewAction::RemoveArtworkPart: label=Tr(L"Más opciones ▾"); break;
            case ViewAction::CorrectBackColor:
                if(cropDisc) {
                    enabled=!selectedPath.empty();
                    label=Tr(L"Recortar CD");
                } else if(colorBack) {
                    enabled=!view.currentArtwork.empty();
                    label=view.backColorCorrected?
                        Tr(L"Desactivar corrección de color"):
                        Tr(L"Activar corrección de color");
                }
                else label=Tr(L"Color de bandeja");
                break;
            default: break;
            }
            SolidBrush fill(enabled?Color(255,39,55,69):Color(255,27,34,41));
            g.FillRectangle(&fill,b.x,b.y,b.w,b.h);
            DrawTextCentered(g,label,RectF(float(b.x),float(b.y),float(b.w),float(b.h)),12,
                enabled?Color(255,235,240,245):Color(110,180,188,196));
        }
        const auto nav=BookletNavigation(width,height);
        const wchar_t* names[]={L"",L"",Tr(L"Guardar cambios"),Tr(L"Cancelar")};
        for(size_t i=0;i<nav.size();++i) {
            const auto& b=nav[i];
            const bool enabled=i>=2 || (i==0?view.bookletPage>0:
                size_t(view.bookletPage+1)*6<view.bookletThumbnails.size());
            if(i<2 && view.bookletThumbnails.size()<=6) continue;
            SolidBrush fill(i==2?Color(255,43,110,168):enabled?Color(255,39,55,69):Color(255,27,34,41));
            g.FillRectangle(&fill,b.x,b.y,b.w,b.h);
            Pen border(enabled?Color(210,102,132,152):Color(90,77,88,97),1);
            g.DrawRectangle(&border,b.x,b.y,b.w,b.h);
            if(i<2) {
                Pen arrow(enabled?Color(255,235,240,245):Color(255,95,106,115),3);
                const int cx=b.x+b.w/2,cy=b.y+b.h/2;
                const int direction=i==0?-1:1;
                g.DrawLine(&arrow,cx-direction*8,cy,cx+direction*7,cy);
                g.DrawLine(&arrow,cx+direction*7,cy,cx+direction*1,cy-6);
                g.DrawLine(&arrow,cx+direction*7,cy,cx+direction*1,cy+6);
            } else DrawTextCentered(g,names[i],RectF(float(b.x),float(b.y),float(b.w),float(b.h)),13,Color(255,235,240,245));
        }
        return;
    }
    const auto buttons=ViewButtons(width,height);
    const wchar_t* labels[]={Tr(L"Frente"),Tr(L"Trasera"),Tr(L"Lomo"),Tr(L"Abrir"),Tr(L"Dentro"),Tr(L"CD recto"),Tr(L"Elegir arte"),Tr(L"Buscar faltantes"),Tr(L"Configuración")};
    for(size_t i=0;i<buttons.size();++i) {
        const auto& b=buttons[i];
        const bool enabled=(b.action!=ViewAction::Inside || view.canInspectInside) &&
            (b.action!=ViewAction::RemoveBooklet || view.hasBooklet) &&
            (b.action!=ViewAction::RemoveTray || view.hasTray);
        const bool selected=view.active && view.action==b.action;
        SolidBrush fill(Color(235,selected?49:29,selected?76:34,selected?97:42));
        g.FillRectangle(&fill,b.x,b.y,b.w,b.h);
        Pen edge(Color(enabled?180:70,109,135,155),1);
        g.DrawRectangle(&edge,b.x,b.y,b.w,b.h);
        DrawTextCentered(g,labels[i],RectF(float(b.x),float(b.y+3),float(b.w),float(b.h-3)),12.0f,
            enabled?Color(255,237,242,246):Color(110,180,188,196));
    }
    if(!view.artworkStatus.empty()) {
        const auto& first=buttons.front();
        DrawTextCentered(g,view.artworkStatus,
            RectF(8,float(std::max(0,first.y-69)),float(width-16),42),11.5f,
            Color(240,205,224,238));
    }
    if(view.active) {
        const auto& first=buttons.front();
        DrawTextCentered(g,Tr(L"Giro en pausa · vuelve en 10 segundos"),
            RectF(8,float(std::max(0,first.y-25)),float(width-16),22),12,Color(230,187,201,213));
    }
}

void Renderer::CaptureFrame(const Renderer& source) {
    capturedPixels_=source.framePixels_;
    framePixels_=capturedPixels_;
    frameWidth_=source.frameWidth_; frameHeight_=source.frameHeight_;
}
void Renderer::FadeCapturedFrame(float opacity) {
    const float alpha=std::clamp(opacity,0.0f,1.0f);
    for(size_t i=0;i<capturedPixels_.size();++i) {
        uint32_t pixel=0xff000000;
        for(int shift=0;shift<24;shift+=8) {
            const unsigned base=(0xff0f1013>>shift)&255;
            pixel|=unsigned(((capturedPixels_[i]>>shift)&255)*alpha+base*(1-alpha))<<shift;
        }
        framePixels_[i]=pixel;
    }
}

void Renderer::Render(HDC dc, int width, int height, double caseAngleDegrees,
                      double discAngleDegrees, int playerState, const ConfigSnapshot& config,
                      const TrackMetadata& track, const ScenePose& pose,const Renderer* backdrop) {
    if (!dc || width<=0 || height<=0) return;
    discLightPower_=std::clamp(float(config.discLightPower),0.0f,2.0f);
    discLightSize_=std::clamp(float(config.discLightSize),0.25f,2.0f);
    discRainbowEnabled_=config.discRainbowEnabled;
    discRainbowPower_=std::clamp(float(config.discRainbowPower),0.0f,2.0f);
    discRainbowSize_=std::clamp(float(config.discRainbowSize),0.25f,2.0f);
    discHalftonePower_=std::clamp(float(config.discHalftonePower),0.0f,1.0f);
    discSilverDarkness_=std::clamp(float(config.discSilverDarkness),0.0f,1.0f);
    discNeutralReflection_=std::clamp(float(config.discNeutralReflection),0.0f,2.0f);
    discInkSheenPower_=std::clamp(float(config.discInkSheenPower),0.0f,2.0f);
    discInkReliefPower_=std::clamp(float(config.discInkReliefPower),0.0f,2.0f);
    discInkTexturePower_=std::clamp(float(config.discInkTexturePower),0.0f,2.0f);
    discInkLumaReliefPower_=std::clamp(float(config.discInkLumaReliefPower),0.0f,2.0f);
    discInkRoughnessContrastPower_=std::clamp(float(config.discInkRoughnessContrastPower),0.0f,2.0f);
    discAnisotropyPower_=std::clamp(float(config.discAnisotropyPower),0.0f,2.0f);
    discMetalZonePower_=std::clamp(float(config.discMetalZonePower),0.0f,2.0f);
    plasticSweepPower_=std::clamp(float(config.plasticSweepPower),0.0f,2.0f);
    plasticEdgePower_=std::clamp(float(config.plasticEdgePower),0.0f,2.0f);
    if(pose.view.bookletGallery) {
        Graphics gallery(dc);
        gallery.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        gallery.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        DrawViewControls(gallery,width,height,pose.view);
        return;
    }
    // Use a stable internal render resolution for each quality mode.
    // The previous adaptive scale changed a little on every rotation frame,
    // which caused pixel-grid resampling shimmer that looked like the whole
    // scene was trembling. LOD for reflections still reacts to angle, but the
    // framebuffer size now remains constant until the window/quality changes.
    const int renderQualityMode=std::clamp(config.renderQualityMode,0,2);
    const float maxInternalWidth = renderQualityMode==0 ? 1280.0f :
                                   renderQualityMode==1 ? 1600.0f : 1920.0f;
    const float maxInternalHeight = renderQualityMode==0 ? 720.0f :
                                    renderQualityMode==1 ? 900.0f : 1080.0f;
    const float factor=std::min({1.0f,maxInternalWidth/float(width),maxInternalHeight/float(height)});
    const int w=std::max(1,int(std::lround(width*factor)));
    const int h=std::max(1,int(std::lround(height*factor)));
    if (!frame_ || frameWidth_!=w || frameHeight_!=h) {
        frame_.reset();
        frameWidth_=w; frameHeight_=h;
        framePixels_.resize(static_cast<size_t>(w)*h);
        frame_=std::make_unique<Bitmap>(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(framePixels_.data()));
    }
    if(backdrop && backdrop!=this && backdrop->frameWidth_==w && backdrop->frameHeight_==h)
        std::copy(backdrop->framePixels_.begin(),backdrop->framePixels_.end(),framePixels_.begin());
    else if(backdrop!=this)
        std::fill(framePixels_.begin(),framePixels_.end(),0xff0f1013);
    std::vector<uint32_t> stableBackground;
    {
        Graphics g(frame_.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeBilinear);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const int footer=std::clamp(height/6,72,220);
        const int stage=std::max(1,int((height-footer)*factor));
        ScenePose scaled=pose;
        scaled.caseOffsetX*=factor; scaled.caseOffsetY*=factor;
        scaled.discOffsetX*=factor; scaled.discOffsetY*=factor;
        double caseAngle=caseAngleDegrees,cdAngle=discAngleDegrees;
        scaled.discOpacity*=1.0f-pose.view.lid;
        // A track transition owns its lid position; a fixed view may only
        // contribute its own opening while returning to normal playback.
        scaled.lidOpen=std::max(scaled.lidOpen,pose.view.lid);
        if(pose.fadePlayer && pose.sceneOpacity<0.999f) stableBackground=framePixels_;
        if(!pose.skipPlayer && pose.view.lid<0.999f) {
            DrawPlayer(g,w,stage);
            if(pose.view.lid>0.001f) {
                g.Flush(FlushIntentionSync);
                for(auto& pixel:framePixels_) {
                    uint32_t mixed=0xff000000;
                    for(int shift=0;shift<24;shift+=8)
                        mixed|=unsigned(((pixel>>shift)&255)*(1-pose.view.lid)+
                            ((0xff0f1013>>shift)&255)*pose.view.lid)<<shift;
                    pixel=mixed;
                }
            }
        }
        if(pose.sceneOpacity<0.999f && !pose.fadePlayer) {
            g.Flush(FlushIntentionSync);
            stableBackground=framePixels_;
        }
        if(!pose.skipCase) {
            DrawCase(g,w,stage,caseAngle,cdAngle,playerState,config,scaled);
            if (pose.discDock<0.999f)
                DrawDisc(g,w,stage,cdAngle,playerState,pose.discDock,scaled.discOpacity,
                         scaled.discOffsetX,scaled.discOffsetY,scaled.lidOpen,pose.sceneScale);
        }
        g.Flush(FlushIntentionSync);
    }
    if(pose.sceneOpacity<0.999f) {
        const float alpha=std::clamp(pose.sceneOpacity,0.0f,1.0f);
        for(auto& pixel:framePixels_) {
            uint32_t mixed=0xff000000;
            for(int shift=0;shift<24;shift+=8) {
                const unsigned base=(stableBackground[&pixel-framePixels_.data()]>>shift)&255;
                mixed|=static_cast<unsigned>(((pixel>>shift)&255)*alpha+base*(1-alpha))<<shift;
            }
            pixel=mixed;
        }
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=w; info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    info.bmiHeader.biCompression=BI_RGB;
    const int saved=SaveDC(dc);
    SetStretchBltMode(dc,renderQualityMode==0?COLORONCOLOR:HALFTONE);
    if(renderQualityMode!=0) SetBrushOrgEx(dc,0,0,nullptr);
    StretchDIBits(dc,0,0,width,height,0,0,w,h,framePixels_.data(),&info,DIB_RGB_COLORS,SRCCOPY);
    if(saved) RestoreDC(dc,saved);
    // Text is rasterized on the destination so it stays sharp even at 4K.
    Graphics output(dc);
    output.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    DrawViewControls(output,width,height,pose.view);
    if(pose.view.bookletGallery) return;
    const int footer=std::clamp(height/6,72,220);
    const int stage=height-footer;
    const float titleSize=std::clamp(width/55.0f,13.0f,36.0f);
    const float detailSize=titleSize*0.72f;
    if (!track.file.empty()) {
        const std::wstring title=track.title.empty()?track.file.stem().wstring():track.title;
        std::wstring year;
        for(size_t i=0;i+4<=track.date.size();++i) {
            const auto candidate=track.date.substr(i,4);
            if (std::all_of(candidate.begin(),candidate.end(),[](wchar_t c){return c>=L'0' && c<=L'9';})) { year=candidate; break; }
        }
        std::wstring albumYear=track.album;
        if (!year.empty()) { if (!albumYear.empty()) albumYear+=L"  ·  "; albumYear+=year; }
        DrawTextCentered(output,title,RectF(16.0f,float(stage),float(std::max(1,width-32)),footer*0.36f),titleSize,Color(245,238,240,244));
        DrawTextCentered(output,albumYear,RectF(16.0f,stage+footer*0.36f,float(std::max(1,width-32)),footer*0.28f),detailSize,Color(220,167,175,190));
        DrawTextCentered(output,track.artist,RectF(16.0f,stage+footer*0.64f,float(std::max(1,width-32)),footer*0.28f),detailSize,Color(220,167,175,190));
    } else {
        DrawTextCentered(output,Tr(L"Reproduce un archivo local para cargar FRONT / BACK / CD"),
                         RectF(8.0f,float(stage),float(std::max(1,width-16)),float(footer)),13.0f,Color(180,195,200,210));
    }
    if (pose.fade>0.001f) {
        SolidBrush curtain(Color(BYTE(255*std::clamp(pose.fade,0.0f,1.0f)),15,16,19));
        output.FillRectangle(&curtain,0,0,width,height);
    }
}

} // namespace miau
