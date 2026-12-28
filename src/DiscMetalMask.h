#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace miau {

// Reflectivity mask only: tinted neutral colours reflect without being replaced.
inline std::vector<uint8_t> BuildDiscMetalMask(const std::vector<uint32_t>& pixels,
                                                int width,int height) {
    const size_t count=width>0 && height>0?static_cast<size_t>(width)*height:0;
    if(pixels.size()!=count) return {};
    std::vector<uint8_t> mask(count,0);
    auto neutral=[](uint32_t color) {
        const int r=(color>>16)&255,g=(color>>8)&255,b=color&255;
        return std::max({r,g,b})-std::min({r,g,b});
    };
    auto luminance=[](uint32_t color) {
        return (54*int((color>>16)&255)+183*int((color>>8)&255)+19*int(color&255))/256;
    };
    for(size_t i=0;i<count;++i) {
        const uint32_t color=pixels[i];
        if((color>>24)<170) continue;
        const int light=luminance(color),chroma=neutral(color);
        if(light>=58 && light<245 && chroma<110) {
            const float chromaWeight=std::clamp((110.0f-chroma)/82.0f,0.0f,1.0f);
            const float lightWeight=std::clamp((light-42.0f)/105.0f,0.0f,1.0f);
            const float whiteProtection=std::clamp((245.0f-light)/35.0f,0.0f,1.0f);
            mask[i]=static_cast<uint8_t>(255.0f*chromaWeight*lightWeight*whiteProtection);
        }
    }
    return mask;
}

} // namespace miau
