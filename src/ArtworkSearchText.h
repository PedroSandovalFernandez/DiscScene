#pragma once
#include "Common.h"

namespace miau {
// Canonical comparison only; keep the original spelling for display and queries.
inline std::wstring FoldArtworkAccents(const std::wstring& text) {
    if(text.empty()) return {};
    const int size=FoldStringW(MAP_COMPOSITE,text.data(),int(text.size()),nullptr,0);
    std::wstring decomposed(size>0?size:text.size(),L'\0');
    if(size>0) FoldStringW(MAP_COMPOSITE,text.data(),int(text.size()),decomposed.data(),size);
    else decomposed=text;
    std::wstring plain;
    for(const wchar_t c:decomposed) {
        WORD type=0;
        GetStringTypeW(CT_CTYPE3,&c,1,&type);
        if(!(type&(C3_NONSPACING|C3_DIACRITIC|C3_VOWELMARK))) plain.push_back(c);
    }
    if(plain.empty()) return {};
    std::wstring folded(plain.size(),L'\0');
    if(!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,plain.data(),int(plain.size()),
        folded.data(),int(folded.size()),nullptr,nullptr,0)) return plain;
    return folded;
}
inline std::wstring ArtworkSearchKey(std::wstring text) {
    text=Trim(FoldArtworkAccents(text));
    if(text.size()>=6 && text.back()==L')' && text[text.size()-6]==L'(' &&
       std::all_of(text.end()-5,text.end()-1,[](wchar_t c){return c>=L'0' && c<=L'9';}))
        text=Trim(text.substr(0,text.size()-6));
    std::wstring out;
    bool space=true;
    for(const wchar_t c:text) {
        WORD type=0; GetStringTypeW(CT_CTYPE1,&c,1,&type);
        if(type&(C1_ALPHA|C1_DIGIT)) {out.push_back(c);space=false;}
        else if(!space) {out.push_back(L' ');space=true;}
    }
    return Trim(out);
}

inline std::wstring BaseArtworkAlbumTitle(std::wstring title) {
    while(true) {
        const auto dash=title.rfind(L" - ");
        auto separator=title.find_last_of(L"([:\u2013\u2014");
        if(dash!=std::wstring::npos && (separator==std::wstring::npos || dash>separator))
            separator=dash;
        if(separator==std::wstring::npos || separator==0) break;
        const auto suffix=ArtworkSearchKey(title.substr(separator+1));
        if(suffix!=L"deluxe" && suffix!=L"expanded" && suffix!=L"edition" &&
           !suffix.ends_with(L" edition") && !suffix.ends_with(L" version") &&
           !suffix.ends_with(L" anniversary") && !suffix.ends_with(L" remaster") &&
           !suffix.ends_with(L" remastered") && suffix!=L"remaster" && suffix!=L"remastered" &&
           !suffix.ends_with(L" remasterizado") && suffix!=L"remasterizado" &&
           !suffix.starts_with(L"remasterizado ") &&
           !suffix.starts_with(L"remaster ") && !suffix.starts_with(L"remastered ")) break;
        title=Trim(title.substr(0,separator));
    }
    return title;
}
}
