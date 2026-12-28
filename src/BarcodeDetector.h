#pragma once
#include <gdiplus.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>

namespace miau {
namespace barcode_detail {

struct ScaledGreyImage {
    std::vector<unsigned char> grey;
    int width=0;
    int height=0;
    Gdiplus::RectF roi{}; // normalized in original image space
};

struct DetectionResult {
    bool found=false;
    int maxRun=0;
    Gdiplus::RectF rect{}; // normalized in the scaled image space
};

inline Gdiplus::RectF IntersectRectF(const Gdiplus::RectF& a,const Gdiplus::RectF& b) {
    const float x0=std::max(a.X,b.X);
    const float y0=std::max(a.Y,b.Y);
    const float x1=std::min(a.X+a.Width,b.X+b.Width);
    const float y1=std::min(a.Y+a.Height,b.Y+b.Height);
    if(x1<=x0 || y1<=y0) return {};
    return Gdiplus::RectF(x0,y0,x1-x0,y1-y0);
}

inline bool BuildScaledGrey(Gdiplus::Bitmap& source,const Gdiplus::RectF& roiNorm,int maxDimension,ScaledGreyImage& out) {
    out={};
    if(source.GetLastStatus()!=Gdiplus::Ok || !source.GetWidth() || !source.GetHeight()) return false;
    const Gdiplus::RectF full(0.0f,0.0f,1.0f,1.0f);
    out.roi=IntersectRectF(roiNorm,full);
    if(out.roi.Width<=0.0f || out.roi.Height<=0.0f) return false;

    const float srcW=float(source.GetWidth());
    const float srcH=float(source.GetHeight());
    const float roiPxW=std::max(1.0f,srcW*out.roi.Width);
    const float roiPxH=std::max(1.0f,srcH*out.roi.Height);
    const float scale=float(maxDimension)/std::max(roiPxW,roiPxH);
    out.width=std::max(96,int(std::lround(roiPxW*scale)));
    out.height=std::max(96,int(std::lround(roiPxH*scale)));

    Gdiplus::Bitmap scaled(out.width,out.height,PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&scaled);
    graphics.Clear(Gdiplus::Color(255,255,255,255));
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.DrawImage(&source,
        Gdiplus::Rect(0,0,out.width,out.height),
        out.roi.X*srcW,out.roi.Y*srcH,out.roi.Width*srcW,out.roi.Height*srcH,
        Gdiplus::UnitPixel);

    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0,0,out.width,out.height);
    if(scaled.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) return false;
    out.grey.resize(size_t(out.width)*size_t(out.height));
    for(int y=0;y<out.height;++y) {
        const auto* row=static_cast<const unsigned char*>(data.Scan0)+y*data.Stride;
        for(int x=0;x<out.width;++x) {
            const auto* p=row+x*4;
            out.grey[size_t(y)*size_t(out.width)+size_t(x)]=static_cast<unsigned char>((29*p[0]+150*p[1]+77*p[2])>>8);
        }
    }
    scaled.UnlockBits(&data);
    return true;
}

inline DetectionResult DetectBarcodeRuns(const ScaledGreyImage& image) {
    DetectionResult result{};
    if(image.width<32 || image.height<32 || image.grey.empty()) return result;
    const int width=image.width;
    const int height=image.height;
    auto at=[&](int x,int y,bool transposed) -> int {
        return transposed
            ? image.grey[size_t(x)*size_t(width)+size_t(y)]
            : image.grey[size_t(y)*size_t(width)+size_t(x)];
    };
    // Curved artwork can mimic short bars. Check that the edge stays in
    // the same column beyond the initial 20-pixel strip.
    const auto persists=[&](int x,int y,bool transposed,int sign) {
        return sign*(at(x+1,y+30,transposed)-at(x-1,y+30,transposed))>=30;
    };

    for(bool transposed:{false,true}) {
        const int scanWidth=transposed?height:width;
        const int scanHeight=transposed?width:height;
        if(scanWidth<28 || scanHeight<40) continue;
        for(int y=12;y<scanHeight-34;y+=5) {
            int chain=0,firstX=0,lastX=-10,lastSign=0;
            for(int x=2;x<scanWidth-2;++x) {
                int positive=0,negative=0;
                for(int dy=0;dy<=20;dy+=4) {
                    const int difference=at(x+1,y+dy,transposed)-at(x-1,y+dy,transposed);
                    positive+=difference>45;
                    negative+=difference< -45;
                }
                const int sign=positive>=5?1:negative>=5?-1:0;
                if(!sign || !persists(x,y,transposed,sign)) continue;
                if(x-lastX<=2) continue;
                if(lastX>=0 && x-lastX<=11 && sign!=lastSign) {
                    ++chain;
                } else {
                    chain=1;
                    firstX=x;
                }
                lastX=x; lastSign=sign;
                result.maxRun=std::max(result.maxRun,chain);
                const int runWidth=x-firstX;
                if(chain>=8 && runWidth>=24 && runWidth<=std::min(240,scanWidth-4)) {
                    int bright=0,dark=0;
                    for(int sx=firstX;sx<=x;++sx) {
                        const int value=at(sx,y+10,transposed);
                        bright+=value>=170;
                        dark+=value<=85;
                    }
                    if(bright>=runWidth/5 && dark>=runWidth/8) {
                        if(!transposed) {
                            const int rx0=std::max(0,firstX-2), ry0=std::max(0,y-2);
                            const int rx1=std::min(scanWidth,x+3), ry1=std::min(scanHeight,y+23);
                            result.rect=Gdiplus::RectF(float(rx0)/scanWidth,float(ry0)/scanHeight,
                                float(rx1-rx0)/scanWidth,float(ry1-ry0)/scanHeight);
                        } else {
                            const int rx0=std::max(0,y-2), ry0=std::max(0,firstX-2);
                            const int rx1=std::min(scanHeight,y+23), ry1=std::min(scanWidth,x+3);
                            result.rect=Gdiplus::RectF(float(rx0)/width,float(ry0)/height,
                                float(rx1-rx0)/width,float(ry1-ry0)/height);
                        }
                        result.found=true;
                        return result;
                    }
                }
            }
        }
    }

    struct RelaxedHit { bool transposed=false; int y=0,x0=0,x1=0; };
    std::vector<RelaxedHit> relaxed;
    relaxed.reserve(128);
    for(bool transposed:{false,true}) {
        const int scanWidth=transposed?height:width;
        const int scanHeight=transposed?width:height;
        if(scanWidth<20 || scanHeight<36) continue;
        for(int y=8;y<scanHeight-34;y+=5) {
            int chain=0,firstX=0,lastX=-10,lastSign=0;
            for(int x=2;x<scanWidth-2;++x) {
                int positive=0,negative=0;
                for(int dy=0;dy<=20;dy+=4) {
                    const int difference=at(x+1,y+dy,transposed)-at(x-1,y+dy,transposed);
                    positive+=difference>42;
                    negative+=difference< -42;
                }
                const int sign=positive>=5?1:negative>=5?-1:0;
                if(!sign || !persists(x,y,transposed,sign)) continue;
                if(x-lastX<=2) continue;
                if(lastX>=0 && x-lastX<=12 && sign!=lastSign) ++chain;
                else { chain=1; firstX=x; }
                lastX=x; lastSign=sign;
                result.maxRun=std::max(result.maxRun,chain);
                const int runWidth=x-firstX;
                if(chain<6 || runWidth<12 || runWidth>std::min(240,scanWidth-4)) continue;
                int bright=0,dark=0;
                for(int sx=firstX;sx<=x;++sx) {
                    const int value=at(sx,y+10,transposed);
                    bright+=value>=165;
                    dark+=value<=90;
                }
                if(bright>=std::max(3,runWidth/5) && dark>=std::max(2,runWidth/10)) {
                    relaxed.push_back({transposed,y,firstX,x});
                    break;
                }
            }
        }
    }

    for(size_t i=0;i<relaxed.size();++i) {
        const auto orientation=relaxed[i].transposed;
        int hits=1,lastY=relaxed[i].y;
        int minX=relaxed[i].x0,maxX=relaxed[i].x1;
        int minY=relaxed[i].y,maxY=relaxed[i].y;
        const int scanWidth=orientation?height:width;
        const int scanHeight=orientation?width:height;
        for(size_t j=i+1;j<relaxed.size();++j) {
            if(relaxed[j].transposed!=orientation) continue;
            if(relaxed[j].y-lastY>10) break;
            const int center=(relaxed[j].x0+relaxed[j].x1)/2;
            const int groupCenter=(minX+maxX)/2;
            if(std::abs(center-groupCenter)>18) continue;
            ++hits;
            lastY=relaxed[j].y;
            minX=std::min(minX,relaxed[j].x0); maxX=std::max(maxX,relaxed[j].x1);
            minY=std::min(minY,relaxed[j].y);  maxY=std::max(maxY,relaxed[j].y);
            if(hits>=4 && maxY-minY>=15) {
                const int runWidth=std::max(1,maxX-minX);
                const int padX=std::clamp(runWidth*2,18,72);
                if(!orientation) {
                    const int rx0=std::max(0,minX-padX), ry0=std::max(0,minY-3);
                    const int rx1=std::min(scanWidth,maxX+padX+1), ry1=std::min(scanHeight,maxY+24);
                    result.rect=Gdiplus::RectF(float(rx0)/scanWidth,float(ry0)/scanHeight,
                        float(rx1-rx0)/scanWidth,float(ry1-ry0)/scanHeight);
                } else {
                    const int rx0=std::max(0,minY-3), ry0=std::max(0,minX-padX);
                    const int rx1=std::min(scanHeight,maxY+24), ry1=std::min(scanWidth,maxX+padX+1);
                    result.rect=Gdiplus::RectF(float(rx0)/width,float(ry0)/height,
                        float(rx1-rx0)/width,float(ry1-ry0)/height);
                }
                result.found=true;
                return result;
            }
        }
    }
    return result;
}

inline Gdiplus::RectF MapRectToSource(const Gdiplus::RectF& roi,const Gdiplus::RectF& local) {
    return Gdiplus::RectF(
        roi.X+local.X*roi.Width,
        roi.Y+local.Y*roi.Height,
        local.Width*roi.Width,
        local.Height*roi.Height);
}

inline std::vector<Gdiplus::RectF> DefaultSearchRegions() {
    return {
        {0.0f,0.0f,1.0f,1.0f},
        {0.66f,0.0f,0.34f,1.0f},
        {0.0f,0.0f,0.34f,1.0f},
        {0.0f,0.62f,1.0f,0.38f},
        {0.0f,0.0f,0.58f,0.58f},
        {0.42f,0.0f,0.58f,0.58f},
        {0.0f,0.42f,0.58f,0.58f},
        {0.42f,0.42f,0.58f,0.58f}
    };
}

inline bool SearchBarcode(Gdiplus::Bitmap& source,int maxDimension,int* maxRun,Gdiplus::RectF* normalizedRect) {
    if(maxRun) *maxRun=0;
    if(normalizedRect) *normalizedRect=Gdiplus::RectF{};
    const auto regions=DefaultSearchRegions();
    for(const auto& region:regions) {
        ScaledGreyImage scaled;
        if(!BuildScaledGrey(source,region,maxDimension,scaled)) continue;
        const auto result=DetectBarcodeRuns(scaled);
        if(maxRun) *maxRun=std::max(*maxRun,result.maxRun);
        if(!result.found) continue;
        if(normalizedRect) *normalizedRect=MapRectToSource(scaled.roi,result.rect);
        return true;
    }
    return false;
}

} // namespace barcode_detail

// A barcode has many alternating dark/light edges that remain at the same x
// position across a tall strip. Text and decorative lines rarely satisfy both
// the edge density and vertical persistence checks. Only positive detections
// are rejected; uncertain images remain available to the user.
inline bool ContainsBarcode(Gdiplus::Bitmap& source,int* maxRun=nullptr,Gdiplus::RectF* normalizedRect=nullptr) {
    if(source.GetLastStatus()!=Gdiplus::Ok || !source.GetWidth() || !source.GetHeight()) return false;
    return barcode_detail::SearchBarcode(source,960,maxRun,normalizedRect);
}

} // namespace miau
