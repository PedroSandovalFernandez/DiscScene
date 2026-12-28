#pragma once
#include "MiniJson.h"
#include "HttpClient.h"
#include "ArtworkSearchText.h"

namespace miau {
struct ArtworkSearchConfig {
    static constexpr double bookletSquareMinRatio=0.85;
    static constexpr double bookletSquareMaxRatio=1.15;
    static constexpr double trayMinRatio=1.12;
    static constexpr double trayMaxRatio=1.55;
    static constexpr int phashSameThreshold=8;
    static constexpr int phashUncertainThreshold=18;
    static constexpr size_t maxReleasesToInspect=100;
    static constexpr size_t maxParallelMetadataRequests=3;
    static constexpr size_t maxGalleryCandidates=120;
    static constexpr size_t thumbnailMaxBytes=1024*1024;
};
inline bool ValidTrayAspect(unsigned width,unsigned height) {
    return width && height && double(width)/height>=ArtworkSearchConfig::trayMinRatio &&
        double(width)/height<=ArtworkSearchConfig::trayMaxRatio;
}
inline int AutomaticBackRank(bool validAspect,bool hasBarcode) {
    // Aspect is more important than barcode: a square/front-like image with a
    // barcode should not beat a correctly shaped Back. Within the same shape,
    // barcode wins because it is the strongest cue for the exterior insert.
    return (validAspect?4:0)+(hasBarcode?2:0);
}
inline bool AutomaticTrayEligible(unsigned width,unsigned height,bool hasBarcode) {
    return ValidTrayAspect(width,height) && !hasBarcode;
}
inline bool NearSquareBooklet(unsigned width,unsigned height) {
    return width && height && double(width)/height>=ArtworkSearchConfig::bookletSquareMinRatio &&
        double(width)/height<=ArtworkSearchConfig::bookletSquareMaxRatio;
}
inline bool ValidBookletShape(unsigned width,unsigned height) {
    return NearSquareBooklet(width,height) || (height && width>height &&
        double(width)/height<=2.5);
}
struct CoverArtCandidate {
    std::wstring url;
    std::wstring preview;
    std::wstring imageId;
    std::wstring label;
    bool alsoFront=false;
    bool first=false;
    bool linerBack=false;
    bool hasSpine=false;
    bool insidePage=false;
};
inline bool CoverArtHasType(const json::Value& image,std::string_view type) {
    const auto* tags=image.Get("types");
    if(!tags || !tags->IsArray()) return false;
    for(const auto& tag:tags->AsArray())
        if(tag.IsString() && tag.String()==type) return true;
    return false;
}
inline std::wstring OtherArtworkComment(const json::Value& image) {
    const auto* tags=image.Get("types");
    const auto* comment=image.Get("comment");
    if(!tags || !tags->IsArray() || tags->AsArray().size()!=1 || !CoverArtHasType(image,"Other") ||
       !comment || !comment->IsString() || (image.Get("front") && image.Get("front")->Bool(false)) ||
       (image.Get("back") && image.Get("back")->Bool(false))) return {};
    return ArtworkSearchKey(HttpClient::Utf8ToWide(comment->String()));
}
inline std::wstring CoverArtUrl(const json::Value& image,std::string_view field) {
    const auto* value=image.Get(field);
    if(!value || !value->IsString()) return {};
    auto url=HttpClient::Utf8ToWide(value->String());
    if(url.starts_with(L"http://coverartarchive.org/")) url.insert(4,L"s");
    return url;
}
inline std::wstring CoverArtPreview(const json::Value& image,bool large=false) {
    const auto* thumbs=image.Get("thumbnails");
    if(thumbs) {
        auto smallPreview=CoverArtUrl(*thumbs,"250");
        if(smallPreview.empty()) smallPreview=CoverArtUrl(*thumbs,"small");
        auto big=CoverArtUrl(*thumbs,"500");
        if(big.empty()) big=CoverArtUrl(*thumbs,"large");
        if(large && !big.empty()) return big;
        if(!smallPreview.empty()) return smallPreview;
        if(!big.empty()) return big;
    }
    return CoverArtUrl(image,"image");
}
inline bool IsTrayArtwork(const json::Value& image) {
    // MusicBrainz Back describes the outside insert; Tray is its inside face.
    const auto comment=OtherArtworkComment(image);
    return CoverArtHasType(image,"Tray") || comment==L"inlay" || comment==L"tray" ||
        comment==L"interior trasera";
}
inline bool MatchesArtworkRegion(const std::wstring& country,const std::wstring& requested,
                                 const std::wstring& excluded=L"") {
    return (requested.empty() || Lower(country)==Lower(requested)) &&
        (excluded.empty() || Lower(country)!=Lower(excluded));
}
inline std::vector<CoverArtCandidate> CoverArtEndBooklets(const json::Value& images) {
    std::vector<CoverArtCandidate> all;
    if(!images.IsArray()) return all;
    for(const auto& image:images.AsArray()) {
        const auto comment=OtherArtworkComment(image);
        const bool inside=comment==L"inside" || comment==L"interior frontal" || comment==L"booklet";
        if(!CoverArtHasType(image,"Booklet") && !inside) continue;
        CoverArtCandidate candidate;
        candidate.url=CoverArtUrl(image,"image");
        if(candidate.url.empty()) continue;
        candidate.preview=CoverArtPreview(image);
        candidate.insidePage=inside;
        if(const auto* id=image.Get("id");id && id->IsNumber()) candidate.imageId=std::to_wstring(static_cast<long long>(id->Number()));
        candidate.alsoFront=CoverArtHasType(image,"Front") || (image.Get("front") && image.Get("front")->Bool(false));
        all.push_back(std::move(candidate));
    }
    std::vector<CoverArtCandidate> ends;
    if(!all.empty()) { all.front().first=true; ends.push_back(all.front()); }
    if(all.size()>1 && all.back().url!=all.front().url) ends.push_back(all.back());
    return ends;
}
inline int EditionCoverageScore(bool needFront,bool needBack,bool needDisc,
                               bool needBooklet,bool needTray,
                               bool hasFront,bool hasBack,bool hasDisc,
                               bool hasBooklet,bool hasTray) {
    return int(needFront && hasFront)+int(needBack && hasBack)+int(needDisc && hasDisc)+
        int(needBooklet && hasBooklet)+int(needTray && hasTray);
}
inline int BookletCropWidth(int width,int height) {
    // A wide scan contains multiple pages: decode only the left square.
    // Keep near-square scans intact rather than discarding a narrow edge.
    return width>height && !NearSquareBooklet(width,height)?height:width;
}
// Preserve the provider's ordering; comments and page numbers are not ranked.
inline std::string FirstCoverArtUrl(const json::Value& images,std::string_view type) {
    if(!images.IsArray()) return {};
    for(const auto& image:images.AsArray()) {
        const auto* types=image.Get("types");
        const auto* url=image.Get("image");
        if(!types || !types->IsArray() || !url || !url->IsString() || url->String().empty()) continue;
        for(const auto& tag:types->AsArray())
            if(tag.IsString() && tag.String()==type) return url->String();
    }
    return {};
}
}
