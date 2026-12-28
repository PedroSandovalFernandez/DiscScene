#pragma once
#include <algorithm>
#include <array>
#include <string>
#include <vector>
#include <filesystem>
#include <cstdint>

namespace miau {
enum class ViewAction { Front, Back, Side, Open, Inside, Disc, CheckArtwork, ChooseArtwork, RemoveBooklet, RemoveTray, OpenMusicBrainz, StopArtworkSearch, RemoveArtworkPart, RemoveAllArtwork, PreviousGallery, NextGallery, SaveGallery, CloseGallery, SearchMissingArtwork, CorrectBackColor, Settings, PinMusicBrainz };
enum class ArtworkPart { Front, Back, Disc, Tray, Booklet };
inline constexpr std::array<const wchar_t*,5> ArtworkPartNames{L"Portada",L"Contraportada",L"CD",L"Bandeja",L"Libreto"};
struct ViewButton {
    ViewAction action;
    int x,y,w,h;
    bool Contains(int px,int py) const { return px>=x && px<x+w && py>=y && py<y+h; }
};
// 0..1: how far the footer has grown to make room for the lyrics (UI thread only).
inline float lyricsRoom=0.0f;
// Height of the strip below the 3D scene: track info, plus the lyrics above it.
inline int FooterHeight(int height) {
    const int plain=std::clamp(height/6,72,220);
    const int lyrics=std::clamp(int(height*0.26f),112,400);
    return plain+int((lyrics-plain)*lyricsRoom);
}
// One floating icon toolbar above the track footer, in three groups:
// views (0-5) | artwork (6-7) | settings (8). Labels show when buttons are >= 50 px.
inline constexpr int ToolbarLabelMinWidth=50;
inline std::array<ViewButton,9> ViewButtons(int width,int height) {
    constexpr int buttonCount=9;
    const int footer=FooterHeight(height);
    const int stage=height-footer;
    int bw=std::clamp(width/13,36,62);
    auto total=[&](int w){ return buttonCount*w+2*(w/3); };
    while(bw>28 && total(bw)>width-32) --bw;
    const int gap=bw/3;
    const int bh=bw>=ToolbarLabelMinWidth ? int(bw*0.92f) : bw-4;
    const int left=(width-total(bw))/2;
    const int top=std::max(8,stage-bh-14);
    constexpr std::array<ViewAction,buttonCount> actions{ViewAction::Front,ViewAction::Back,
        ViewAction::Side,ViewAction::Open,ViewAction::Inside,ViewAction::Disc,
        ViewAction::ChooseArtwork,ViewAction::SearchMissingArtwork,ViewAction::Settings};
    std::array<ViewButton,buttonCount> result{};
    for(int i=0;i<buttonCount;++i) {
        const int x=left+i*bw+(i>=6?gap:0)+(i>=8?gap:0);
        result[i]={actions[i],x+2,top,bw-4,bh};
    }
    return result;
}
inline std::array<ViewButton,5> ArtworkSections(int width,int /*height*/) {
    const int w=std::max(45,std::min(150,(width-32)/5));
    const int left=(width-5*w)/2;
    std::array<ViewButton,5> sections{};
    for(int i=0;i<5;++i) sections[i]={ViewAction::ChooseArtwork,left+i*w,54,w-4,34};
    return sections;
}
inline std::array<ViewButton,6> BookletTiles(int width,int height) {
    const int size=std::max(24,std::min((width-40)/3,(height-330)/2));
    const int left=(width-size*3)/2,top=218;
    std::array<ViewButton,6> tiles{};
    for(int i=0;i<6;++i) tiles[i]={ViewAction::ChooseArtwork,left+(i%3)*size,top+(i/3)*size,size-8,size-8};
    return tiles;
}
inline std::array<ViewButton,4> ArtworkGalleryActions(int width,int height) {
    const int w=std::max(54,std::min(184,(width-24)/4));
    const int left=(width-4*w)/2;
    constexpr std::array<ViewAction,4> actions{ViewAction::ChooseArtwork,ViewAction::PinMusicBrainz,
        ViewAction::RemoveArtworkPart,ViewAction::CorrectBackColor};
    std::array<ViewButton,4> result{};
    for(int i=0;i<4;++i) result[i]={actions[i],left+i*w,height-98,w-6,34};
    return result;
}
inline std::array<ViewButton,4> BookletNavigation(int width,int height) {
    const auto tiles=BookletTiles(width,height);
    const int arrowWidth=42,arrowHeight=56;
    const int arrowY=tiles[0].y+(tiles[3].y+tiles[3].h-tiles[0].y-arrowHeight)/2;
    const int saveWidth=180,saveLeft=(width-2*saveWidth)/2;
    return {{{ViewAction::PreviousGallery,tiles[0].x-arrowWidth-12,arrowY,arrowWidth,arrowHeight},
             {ViewAction::NextGallery,tiles[2].x+tiles[2].w+12,arrowY,arrowWidth,arrowHeight},
             {ViewAction::SaveGallery,saveLeft,height-48,saveWidth-4,32},
             {ViewAction::CloseGallery,saveLeft+saveWidth,height-48,saveWidth-4,32}}};
}
struct ViewState {
    bool bookletGallery=false;
    ArtworkPart artworkPart=ArtworkPart::Booklet;
    int bookletPage=0;
    int galleryRequestedPage=-1;
    std::vector<std::filesystem::path> bookletThumbnails;
    std::vector<std::wstring> bookletLabels;
    // -1 = sin analizar/no disponible, 0 = no detectado, 1 = barcode detectado.
    // Solo se usa en la galería de Back/Tray para diagnosticar el detector.
    std::vector<int8_t> bookletBarcodes;
    uint64_t galleryRevision=0;
    std::filesystem::path currentArtwork;
    std::array<std::wstring,5> stagedArtworkUrls{};
    std::array<std::filesystem::path,5> stagedArtworkThumbnails{};
    std::array<bool,5> stagedArtworkDeletions{};
    std::array<bool,5> hasArtwork{};
    bool searchingArtwork=false;
    bool backColorCorrected=false;
    bool active=false;
    ViewAction action=ViewAction::Front;
    float lid=0;
    bool canInspectInside=false;
    bool hasBooklet=false;
    bool hasTray=false;
    std::wstring artworkStatus;
};
}
