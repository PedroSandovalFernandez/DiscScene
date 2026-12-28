#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace miau {

struct DiscPrintMask {
    std::vector<uint8_t> holes;
    std::vector<uint8_t> broadBlack;
};

// A sparse print screen in smooth gradients and large black ink fields.
// Small black lettering and high-contrast edges keep their opaque ink.
inline DiscPrintMask BuildDiscPrintMask(const std::vector<uint32_t>& pixels,
    const std::vector<uint8_t>& silver,int width,int height) {
    const size_t count=width>0 && height>0?static_cast<size_t>(width)*height:0;
    if(pixels.size()!=count || silver.size()!=count) return {};
    DiscPrintMask result;
    result.holes.assign(count,0);
    result.broadBlack.assign(count,0);
    std::vector<uint8_t> dark(count,0),seen(count,0);
    for(size_t i=0;i<count;++i) {
        const uint32_t color=pixels[i];
        if((color>>24)>=230 && silver[i]<24 &&
           std::max({(color>>16)&255,(color>>8)&255,color&255})<=42) dark[i]=1;
    }
    std::vector<size_t> region;
    const size_t broadArea=std::max<size_t>(64,count/100);
    for(size_t start=0;start<count;++start) {
        if(!dark[start] || seen[start]) continue;
        region.clear();region.push_back(start);seen[start]=1;
        size_t minX=width,maxX=0,minY=height,maxY=0;
        for(size_t head=0;head<region.size();++head) {
            const size_t index=region[head];
            const int x=int(index%width),y=int(index/width);
            minX=std::min(minX,size_t(x));maxX=std::max(maxX,size_t(x));
            minY=std::min(minY,size_t(y));maxY=std::max(maxY,size_t(y));
            const size_t neighbors[]={x>0?index-1:index,x+1<width?index+1:index,
                y>0?index-width:index,y+1<height?index+width:index};
            for(const size_t next:neighbors) if(next!=index && dark[next] && !seen[next]) {
                seen[next]=1;region.push_back(next);
            }
        }
        if(region.size()<broadArea ||
           (maxX-minX<size_t(width)/5 && maxY-minY<size_t(height)/5)) continue;
        for(const size_t index:region) result.broadBlack[index]=255;
    }
    auto difference=[](uint32_t a,uint32_t b) {
        return (std::abs(int((a>>16)&255)-int((b>>16)&255))+
            std::abs(int((a>>8)&255)-int((b>>8)&255))+
            std::abs(int(a&255)-int(b&255)))/3;
    };
    for(int y=4;y<height-4;++y) for(int x=4;x<width-4;++x) {
        const size_t index=static_cast<size_t>(y)*width+x;
        if(silver[index]>=24 || (pixels[index]>>24)<230) continue;
        if(result.broadBlack[index]) {
            const uint32_t cellX=uint32_t(x/7),cellY=uint32_t(y/7);
            uint32_t hash=(cellX*73856093u)^(cellY*19349663u);
            hash^=hash>>15;hash*=2246822519u;hash^=hash>>13;
            const int pointX=int(cellX*7+1+(hash%5));
            const int pointY=int(cellY*7+1+((hash>>8)%5));
            if(x!=pointX || y!=pointY) continue;
            bool interior=true;
            for(const int offset:{-3,3})
                if(!dark[index+offset] || !dark[index+offset*width]) interior=false;
            if(interior) result.holes[index]=150;
            continue;
        }
        const int dotX=x%7-3,dotY=y%7-3;
        if(dotX*dotX+dotY*dotY>1) continue;
        const uint32_t center=pixels[index];
        const int a=difference(center,pixels[index-3]);
        const int b=difference(center,pixels[index+3]);
        const int c=difference(center,pixels[index-3*width]);
        const int d=difference(center,pixels[index+3*width]);
        const int average=(a+b+c+d)/4;
        const int strongest=std::max({a,b,c,d});
        if(average<=5 || strongest>=80) continue;
        const float gradient=std::clamp((average-5)/16.0f,0.0f,1.0f);
        const float edge=std::clamp((80-strongest)/35.0f,0.0f,1.0f);
        result.holes[index]=static_cast<uint8_t>(255.0f*gradient*edge);
    }
    return result;
}

} // namespace miau
