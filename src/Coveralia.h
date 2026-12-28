#pragma once
#include "ArtworkSearchText.h"
#include "HttpClient.h"
#include "ViewControls.h"

namespace miau {
inline bool IsCoveraliaImage(std::wstring_view url) {
    constexpr std::wstring_view prefix=L"https://images.coveralia.com/audio/";
    if(!url.starts_with(prefix)) return false;
    const auto path=url.substr(prefix.size());
    return !path.starts_with(L"thumbs/") && path.ends_with(L".jpg") &&
        path.find_first_of(L"\\?#\r\n") == std::wstring_view::npos &&
        path.find(L"..")==std::wstring_view::npos;
}

inline std::array<std::wstring,5> FindCoveraliaArtwork(const HttpClient& http,DWORD timeout,
    std::wstring artist,std::wstring album,const std::array<bool,5>& needed) {
    std::array<std::wstring,5> results;
    const auto artistKey=ArtworkSearchKey(artist);
    const auto albumKey=ArtworkSearchKey(album);
    const auto baseKey=ArtworkSearchKey(BaseArtworkAlbumTitle(Trim(album)));
    if(artistKey.empty() || albumKey.empty() || baseKey.empty()) return results;
    const auto slug=[](std::wstring key,wchar_t separator) {
        std::replace(key.begin(),key.end(),L' ',separator);
        return HttpClient::UrlEncode(key);
    };
    const auto fetch=[&](const std::wstring& path) {
        const auto response=http.GetText(L"https://www.coveralia.com"+path,timeout,1024*1024);
        return response?response->body:std::string{};
    };
    const auto matches=[&](const std::string& html,const std::wstring& titleKey) {
        const auto start=html.find("<title>");
        if(start==std::string::npos) return false;
        const auto end=html.find("</title>",start+7);
        if(end==std::string::npos || end-start>1024) return false;
        const auto raw=html.substr(start+7,end-start-7);
        auto title=HttpClient::Utf8ToWide(raw);
        if(title.empty()) title.assign(raw.begin(),raw.end());
        for(size_t at=0;(at=title.find(L"&amp;",at))!=std::wstring::npos;)
            title.replace(at,5,L"&");
        const auto separator=title.rfind(L" - ");
        return separator!=std::wstring::npos && ArtworkSearchKey(title.substr(0,separator))==titleKey &&
            ArtworkSearchKey(title.substr(separator+3))==artistKey;
    };
    const auto artistSlug=slug(artistKey,L'_');
    std::string page;
    std::wstring albumPath;
    std::wstring matchedTitle;
    for(const auto& titleKey:{albumKey,baseKey}) {
        albumPath=L"/discos/"+artistSlug+L"-"+slug(titleKey,L'_')+L".php";
        page=fetch(albumPath);
        if(matches(page,titleKey)) {
            matchedTitle=titleKey;
            break;
        }
        page.clear();
        if(albumKey==baseKey) break;
    }
    if(page.find("href=\"/caratulas/")==std::string::npos) {
        // The artist index retains the site's exact spelling of the album URL
        // and its scan links even when the album page is incomplete.
        const auto index=fetch(L"/caratulas-de/"+slug(artistKey,L'-')+L".php");
        const auto prefix="href=\"/discos/"+HttpClient::WideToUtf8(artistSlug)+"-";
        for(size_t pos=0;(pos=index.find(prefix,pos))!=std::string::npos;) {
            pos+=6;
            const auto end=index.find('"',pos);
            if(end==std::string::npos) break;
            const auto path=index.substr(pos,end-pos);
            pos=end+1;
            if(!path.ends_with(".php") || path.find_first_of("?#\\\r\n")!=std::string::npos ||
               path.find("..")!=std::string::npos) continue;
            const auto title=ArtworkSearchKey(HttpClient::Utf8ToWide(
                path.substr(prefix.size()-6,path.size()-(prefix.size()-6)-4)));
            if(title!=baseKey && title!=albumKey) continue;
            const auto listEnd=index.find("</ul>",end);
            const auto nextAlbum=index.find("href=\"/discos/",end);
            if(listEnd==std::string::npos || nextAlbum<listEnd) continue;
            albumPath=HttpClient::Utf8ToWide(path);
            matchedTitle=title;
            page=index.substr(end,listEnd-end);
            break;
        }
    }
    if(page.empty()) return results;

    // Each album links to the individual scans. Use only the original image
    // from the corresponding page, never a thumbnail or an unrelated advert.
    constexpr std::array<std::string_view,5> suffixes{
        "-Frontal.php","-Trasera.php","-CD.php","-Interior-Trasera.php","-Interior-Frontal.php"};
    constexpr std::string_view link="href=\"/caratulas/";
    for(size_t at=0;(at=page.find(link,at))!=std::string::npos;) {
        at+=6;
        const auto end=page.find('"',at);
        if(end==std::string::npos) break;
        const auto path=page.substr(at,end-at);
        at=end+1;
        if(path.find_first_of("?#\\\r\n")!=std::string::npos || path.find("..")!=std::string::npos) continue;
        // Interior-Frontal and Interior-Trasera also end in the exterior suffixes.
        for(size_t i=suffixes.size();i-- > 0;) {
            if(!path.ends_with(suffixes[i])) continue;
            if(!needed[i] || !results[i].empty()) break;
            const auto scan=fetch(HttpClient::Utf8ToWide(path));
            if(scan.find("href=\""+HttpClient::WideToUtf8(albumPath)+"\"")==std::string::npos) {
                // Some scan pages fail before rendering the image. Only derive
                // the CDN path from a link on the verified album page.
                constexpr std::string_view directory="/caratulas/";
                if(path.size()<=directory.size()+suffixes[i].size()) break;
                const auto name=path.substr(directory.size(),path.size()-directory.size()-suffixes[i].size());
                const auto split=artistKey.size();
                if(name.size()<=split || name[split]!='-' ||
                   ArtworkSearchKey(HttpClient::Utf8ToWide(name.substr(0,split)))!=artistKey ||
                   ArtworkSearchKey(HttpClient::Utf8ToWide(name.substr(split+1)))!=matchedTitle ||
                   name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::string::npos) break;
                auto file=name+std::string(suffixes[i].substr(0,suffixes[i].size()-4));
                std::replace(file.begin(),file.end(),'-','_');
                file[split]='-';
                file[name.size()]='-';
                results[i]=L"https://images.coveralia.com/audio/"+artistKey.substr(0,1)+L"/"+
                    HttpClient::Utf8ToWide(file)+L".jpg";
                break;
            }
            constexpr std::string_view src="<img src=\"https://images.coveralia.com/audio/";
            for(size_t image=0;(image=scan.find(src,image))!=std::string::npos;) {
                image+=10;
                const auto urlEnd=scan.find('"',image);
                if(urlEnd==std::string::npos) break;
                auto url=HttpClient::Utf8ToWide(scan.substr(image,urlEnd-image));
                if(IsCoveraliaImage(url)) {
                    results[i]=std::move(url);
                    break;
                }
            }
            break;
        }
    }
    return results;
}
}
