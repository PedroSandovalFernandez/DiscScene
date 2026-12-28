#pragma once
#include "CoverArtSelection.h"
#include <array>
#include <bit>
#include <numeric>

namespace miau {
enum class ArtworkSimilarity { Different, Similar, Same };
struct ArtworkFingerprint {
    std::array<float,64*64> luminance{};
    uint64_t phash=0;
    bool valid=false;
};
inline ArtworkFingerprint FingerprintArtwork(Gdiplus::Bitmap& source,bool booklet,
    bool rightPage=false) {
    ArtworkFingerprint result;
    const int width=int(source.GetWidth()),height=int(source.GetHeight());
    if(source.GetLastStatus()!=Gdiplus::Ok || width<=0 || height<=0) return result;
    const int cropWidth=booklet?BookletCropWidth(width,height):width;
    const int cropHeight=booklet && height>width?width:height;
    const int cropLeft=booklet && rightPage?std::max(0,width-cropWidth):0;
    const int cropTop=(height-cropHeight)/2;
    // Ignore a thin scanner border without changing the actual saved crop.
    const int inset=std::max(0,int(std::min(cropWidth,cropHeight)*0.02));
    Gdiplus::Bitmap scaled(64,64,PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&scaled);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.Clear(Gdiplus::Color(255,255,255,255));
    graphics.DrawImage(&source,Gdiplus::Rect(0,0,64,64),
        cropLeft+inset,cropTop+inset,cropWidth-2*inset,cropHeight-2*inset,Gdiplus::UnitPixel);
    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0,0,64,64);
    if(scaled.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) return result;
    for(int y=0;y<64;++y) {
        const auto* row=reinterpret_cast<const unsigned char*>(data.Scan0)+y*data.Stride;
        for(int x=0;x<64;++x) {
            const auto* pixel=row+x*4;
            result.luminance[size_t(y)*64+x]=float(0.0722*pixel[0]+0.7152*pixel[1]+0.2126*pixel[2]);
        }
    }
    scaled.UnlockBits(&data);
    std::array<double,32*32> samples{};
    for(int y=0;y<32;++y) for(int x=0;x<32;++x)
        samples[size_t(y)*32+x]=(result.luminance[size_t(y*2)*64+x*2]+
            result.luminance[size_t(y*2)*64+x*2+1]+
            result.luminance[size_t(y*2+1)*64+x*2]+
            result.luminance[size_t(y*2+1)*64+x*2+1])*0.25;
    std::array<double,64> coefficients{};
    for(int v=0;v<8;++v) for(int u=0;u<8;++u) {
        double sum=0;
        for(int y=0;y<32;++y) for(int x=0;x<32;++x)
            sum+=samples[size_t(y)*32+x]*
                std::cos((2*x+1)*u*3.141592653589793/(2*32))*
                std::cos((2*y+1)*v*3.141592653589793/(2*32));
        coefficients[size_t(v)*8+u]=sum;
    }
    std::array<double,63> frequencies{};
    std::copy(coefficients.begin()+1,coefficients.end(),frequencies.begin());
    std::nth_element(frequencies.begin(),frequencies.begin()+31,frequencies.end());
    const double median=frequencies[31];
    for(int i=1;i<64;++i) if(coefficients[i]>median) result.phash|=uint64_t(1)<<i;
    result.valid=true;
    return result;
}
struct ArtworkComparison {
    ArtworkSimilarity initial=ArtworkSimilarity::Similar;
    ArtworkSimilarity final=ArtworkSimilarity::Similar;
    int hashDistance=64;
    double normalizedError=1;
};
inline ArtworkComparison CompareArtwork(const ArtworkFingerprint& front,const ArtworkFingerprint& booklet) {
    ArtworkComparison result;
    if(!front.valid || !booklet.valid) return result;
    result.hashDistance=std::popcount(front.phash^booklet.phash);
    if(result.hashDistance<=ArtworkSearchConfig::phashSameThreshold)
        result.initial=result.final=ArtworkSimilarity::Same;
    else if(result.hashDistance>=ArtworkSearchConfig::phashUncertainThreshold)
        result.initial=result.final=ArtworkSimilarity::Different;
    else {
        const auto standardized=[](const ArtworkFingerprint& f) {
            std::array<double,64*64> values{};
            const double mean=std::accumulate(f.luminance.begin(),f.luminance.end(),0.0)/values.size();
            double variance=0;
            for(float pixel:f.luminance) variance+=(pixel-mean)*(pixel-mean);
            const double deviation=std::sqrt(variance/values.size())+1.0;
            for(size_t i=0;i<values.size();++i) values[i]=(f.luminance[i]-mean)/deviation;
            return values;
        };
        const auto a=standardized(front),b=standardized(booklet);
        double error=0;
        for(size_t i=0;i<a.size();++i) error+=std::abs(a[i]-b[i]);
        result.normalizedError=error/a.size();
        result.final=result.normalizedError<=0.28?ArtworkSimilarity::Same:ArtworkSimilarity::Different;
    }
    return result;
}
inline bool ResemblesArtwork(const ArtworkComparison& comparison) {
    // Scans of the same cover can differ in contrast and paper colour. Keep the
    // uncertain pHash band only when its normalized image error is also modest.
    return comparison.final==ArtworkSimilarity::Same ||
        (comparison.initial==ArtworkSimilarity::Similar &&
         comparison.hashDistance<=14 && comparison.normalizedError<=0.48);
}
inline bool AcceptBookletArt(bool taggedAsFront,bool wide,
    const ArtworkComparison& left,const ArtworkComparison& right) {
    // Always save the left page. A Booklet+Front scan is usable only when
    // its cover is on the right and the page we keep is different.
    if(ResemblesArtwork(left)) return false;
    return !taggedAsFront || (wide && ResemblesArtwork(right));
}
inline int BookletSelectionRank(bool taggedAsFront,bool wide,
    const ArtworkComparison& left,const ArtworkComparison& right) {
    if(!AcceptBookletArt(taggedAsFront,wide,left,right)) return 0;
    // A two-page scan whose right page is the cover gives us an identifiable
    // inside page on the left, so it wins over an ordinary booklet candidate.
    if(wide && right.final==ArtworkSimilarity::Same) return 3;
    return wide && ResemblesArtwork(right) ? 2 : 1;
}
}
