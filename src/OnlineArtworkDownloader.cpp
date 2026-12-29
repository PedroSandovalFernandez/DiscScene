#include "OnlineArtworkDownloader.h"
#include "CoverArtSelection.h"
#include "Coveralia.h"
#include "ArtworkSearchText.h"
#include "BarcodeDetector.h"
#include "BackColorCorrection.h"
#include <fstream>
#include <future>
#include <set>
#include <cwctype>
#include <array>
#include <utility>
#include <numeric>

namespace miau {
namespace {

std::wstring BuildUserAgent(const ConfigSnapshot& cfg) {
    std::wstring ua = L"DiscScene/0.2";
    const auto contact = Trim(cfg.musicBrainzContact);
    if (!contact.empty()) ua += L" (" + contact + L")";
    return ua;
}
std::wstring DisplayProvider(const wchar_t* provider) {
    const std::wstring name(provider);
    return name.starts_with(L"Cover Art Archive")?
        L"Cover Art Archive (MusicBrainz)":name;
}

const json::Value* FirstArrayItem(const json::Value* value) {
    if (!value || !value->IsArray() || value->AsArray().empty()) return nullptr;
    return &value->AsArray().front();
}

std::wstring W(const std::string& s) { return HttpClient::Utf8ToWide(s); }

std::wstring UrlExtension(std::wstring url) {
    const auto q = url.find_first_of(L"?#");
    if (q != std::wstring::npos) url.resize(q);
    const auto slash = url.find_last_of(L'/');
    const auto dot = url.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return {};
    std::wstring ext = Lower(url.substr(dot));
    if (ext == L".jpeg" || ext == L".jpg" || ext == L".png" || ext == L".bmp") return ext;
    return {};
}

std::wstring GetFieldW(const json::Value& object, std::string_view key) {
    const auto* v = object.Get(key);
    return v && v->IsString() ? W(v->String()) : std::wstring{};
}

bool ContainsCdFormat(const json::Value& release) {
    const auto* media = release.Get("media");
    if (!media || !media->IsArray()) return false;
    for (const auto& item : media->AsArray()) {
        const auto f = Lower(GetFieldW(item, "format"));
        if (f.find(L"cd") != std::wstring::npos) return true;
    }
    return false;
}

bool IsMusicBrainzId(const std::wstring& id) {
    if(id.size()!=36) return false;
    for(size_t i=0;i<id.size();++i) {
        if(i==8 || i==13 || i==18 || i==23) { if(id[i]!=L'-') return false; }
        else if(!((id[i]>=L'0' && id[i]<=L'9') ||
                  (id[i]>=L'a' && id[i]<=L'f') || (id[i]>=L'A' && id[i]<=L'F'))) return false;
    }
    return true;
}

std::wstring PinnedMusicBrainzPage(const std::filesystem::path& folder) {
    wchar_t url[128]{};
    GetPrivateProfileStringW(L"MusicBrainz",L"Pinned",L"",url,128,
        (folder/L".miau-artwork"/L"musicbrainz.ini").c_str());
    return url;
}

size_t PartIndex(ArtworkPart part) { return static_cast<size_t>(part); }
const wchar_t* ManualDeletionKey(ArtworkPart part) {
    constexpr const wchar_t* keys[]{L"Front",L"Back",L"Disc",L"Tray",L"Booklet"};
    return keys[PartIndex(part)];
}
std::filesystem::path ManualDeletionFile(const std::filesystem::path& folder) {
    return folder/L".miau-artwork"/L"manual-deletions.ini";
}
bool ManuallyDeleted(const std::filesystem::path& folder,ArtworkPart part) {
    return !folder.empty() && GetPrivateProfileIntW(L"Deleted",ManualDeletionKey(part),0,
        ManualDeletionFile(folder).c_str())!=0;
}
std::filesystem::path AutomaticSearchFile(const std::filesystem::path& folder) {
    return folder/L".miau-artwork"/L"automatic-search.ini";
}
bool AutomaticallySearched(const std::filesystem::path& folder,ArtworkPart part) {
    return GetPrivateProfileIntW(L"Attempted",ManualDeletionKey(part),0,
        AutomaticSearchFile(folder).c_str())!=0;
}
const wchar_t* GalleryFile(ArtworkPart part) {
    switch(part) {
    case ArtworkPart::Front: return L"fronts-v2.ini";
    case ArtworkPart::Back: return L"backs.ini";
    case ArtworkPart::Disc: return L"discs-v2.ini";
    case ArtworkPart::Tray: return L"trays.ini";
    case ArtworkPart::Booklet: return L"booklets.ini";
    }
    return L"booklets.ini";
}
bool GalleryRegionMatches(const std::filesystem::path& ini,const std::wstring& region,const std::wstring& excluded) {
    wchar_t savedRegion[16]{},savedExcluded[16]{};
    GetPrivateProfileStringW(L"Gallery",L"Region",L"",savedRegion,16,ini.c_str());
    GetPrivateProfileStringW(L"Gallery",L"ExcludeRegion",L"",savedExcluded,16,ini.c_str());
    return Lower(Trim(savedRegion))==Lower(Trim(region)) && Lower(Trim(savedExcluded))==Lower(Trim(excluded));
}
const wchar_t* GalleryPrefix(ArtworkPart part) {
    switch(part) {
    case ArtworkPart::Front: return L"front-";
    case ArtworkPart::Back: return L"back-";
    case ArtworkPart::Disc: return L"disc-";
    case ArtworkPart::Tray: return L"tray-";
    case ArtworkPart::Booklet: return L"";
    }
    return L"";
}
const std::wstring& ConfiguredName(const ConfigSnapshot& config,ArtworkPart part) {
    switch(part) {
    case ArtworkPart::Front: return config.frontName;
    case ArtworkPart::Back: return config.backName;
    case ArtworkPart::Disc: return config.discName;
    case ArtworkPart::Tray: return config.trayName;
    case ArtworkPart::Booklet: return config.bookletName;
    }
    return config.bookletName;
}
std::filesystem::path EmbeddedFrontPath(const std::filesystem::path& folder,const ConfigSnapshot& config) {
    std::filesystem::path name(config.frontName.empty()?L"front":config.frontName);
    if(name.has_extension()) name.replace_extension(L".jpg");
    else name+=L".jpg";
    return folder/name;
}
template<class Paths>
auto& ExistingArt(Paths& paths,ArtworkPart part) {
    switch(part) {
    case ArtworkPart::Front: return paths.front;
    case ArtworkPart::Back: return paths.back;
    case ArtworkPart::Disc: return paths.disc;
    case ArtworkPart::Tray: return paths.tray;
    case ArtworkPart::Booklet: return paths.booklet;
    }
    return paths.booklet;
}

std::wstring SearchKey(std::wstring text) {
    return ArtworkSearchKey(std::move(text));
}

std::wstring StripLeadingTheForSearch(std::wstring value) {
    value=Trim(value);
    if(value.size()>=4 && _wcsnicmp(value.c_str(),L"The ",4)==0) value.erase(0,4);
    return Trim(value);
}

std::wstring ArtistSearchKey(std::wstring text) {
    auto key=SearchKey(StripLeadingTheForSearch(std::move(text)));
    if(key.size()>=4 && key.starts_with(L"the ")) key.erase(0,4);
    return key;
}

bool SameAlbumTitle(const std::wstring& candidate,const std::wstring& requested) {
    const auto want=SearchKey(requested),got=SearchKey(candidate);
    if(want.empty()) return false;
    if(got==want) return true;
    auto raw=FoldArtworkAccents(Trim(candidate));
    auto expected=FoldArtworkAccents(Trim(requested));
    if(expected.size()>=6 && expected.back()==L')' && expected[expected.size()-6]==L'(')
        expected=Trim(expected.substr(0,expected.size()-6));
    if(!raw.starts_with(expected)) return false;
    const auto suffix=Trim(raw.substr(expected.size()));
    return !suffix.empty() && (suffix.front()==L'(' || suffix.front()==L'[');
}
bool ArtistMatches(const std::wstring& candidate,const std::wstring& requested) {
    const auto want=ArtistSearchKey(requested),got=ArtistSearchKey(candidate);
    if(want.empty() || got.empty()) return false;
    if(want==got) return true;
    size_t start=0;
    while(start<want.size()) {
        const auto end=want.find(L' ',start);
        const auto token=want.substr(start,end==std::wstring::npos?end:end-start);
        if(token.size()>2 && (L" "+got+L" ").find(L" "+token+L" ")==std::wstring::npos) return false;
        if(end==std::wstring::npos) break;
        start=end+1;
    }
    return true;
}

} // namespace

OnlineArtworkDownloader::OnlineArtworkDownloader(IAIMPCore* core) : core_(core) {
    if(core_) core_->QueryInterface(IID_IAIMPServiceFileInfo, reinterpret_cast<void**>(fileInfo_.GetAddressOf()));
    worker_ = std::thread([this] { Worker(); });
}

OnlineArtworkDownloader::~OnlineArtworkDownloader() {
    {
        std::scoped_lock lock(mutex_);
        stop_ = true;
        pending_.reset();
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

ArtworkPaths OnlineArtworkDownloader::ResolveLocal(const std::filesystem::path& folder,
    const ConfigSnapshot& config,const std::filesystem::path& systemFront) const {
    auto local=ArtworkResolver().Resolve(folder,config);
    if(folder.empty()) return local;
    const auto imported=config.useLibrary?ArtworkResolver().Resolve(folder/L".miau-artwork"/L"library",config):ArtworkPaths{};
    for(const auto part:{ArtworkPart::Front,ArtworkPart::Back,ArtworkPart::Disc,ArtworkPart::Tray,ArtworkPart::Booklet}) {
        auto& slot=ExistingArt(local,part);
        const auto& file=ExistingArt(imported,part);
        if(ManuallyDeleted(folder,part)) slot.reset();
        else if(file && (!slot || !GetPrivateProfileIntW(L"Manual",ManualDeletionKey(part),0,ManualDeletionFile(folder).c_str())))
            slot=file;
    }
    if(!local.front && !ManuallyDeleted(folder,ArtworkPart::Front)) {
        const auto cached=EmbeddedFrontPath(folder,config);
        std::error_code ec;
        if(std::filesystem::is_regular_file(cached,ec) && !ec) local.front=cached;
        else if(!systemFront.empty() && std::filesystem::is_regular_file(systemFront,ec)) local.front=systemFront;
    }
    return local;
}

bool OnlineArtworkDownloader::SetManualDeletion(const std::filesystem::path& folder,
    ArtworkPart part,bool deleted) {
    if(folder.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(folder/L".miau-artwork",ec);
    if(ec) return false;
    return WritePrivateProfileStringW(L"Deleted",ManualDeletionKey(part),deleted?L"1":L"0",
        ManualDeletionFile(folder).c_str())!=FALSE;
}

bool OnlineArtworkDownloader::ExtractEmbeddedFront(const Request& request) {
    using Microsoft::WRL::ComPtr;
    if(!core_ || !fileInfo_ || request.folder.empty()) return false;
    logger_.Line(L"Embedded FRONT: scanning tags in " + request.folder.wstring());
    std::error_code ec;
    std::vector<std::filesystem::path> candidates{request.track.file};
    // One folder only. Current track first; deterministic order for the others.
    std::vector<std::filesystem::path> others;
    const std::set<std::wstring> audio={L".flac",L".mp3",L".m4a",L".mp4",L".ogg",L".opus",L".wma",L".wav",L".aif",L".aiff",L".ape",L".wv",L".tta"};
    for(std::filesystem::directory_iterator it(request.folder,ec),end; !ec && it!=end && !stop_; it.increment(ec)) {
        if(it->is_regular_file(ec) && it->path()!=request.track.file && audio.contains(Lower(it->path().extension().wstring())))
            others.push_back(it->path());
    }
    std::sort(others.begin(),others.end());
    candidates.insert(candidates.end(),others.begin(),others.end());
    for(const auto& path:candidates) {
        if(stop_) return false;
        ComPtr<IAIMPString> uri;
        ComPtr<IAIMPFileInfo> info;
        if(FAILED(core_->CreateObject(IID_IAIMPString,reinterpret_cast<void**>(uri.GetAddressOf()))) ||
           FAILED(core_->CreateObject(IID_IAIMPFileInfo,reinterpret_cast<void**>(info.GetAddressOf())))) return false;
        auto name=path.wstring();
        if(FAILED(uri->SetData(name.data(),static_cast<int>(name.size())))) continue;
        // FileInfo reads tags, without the AlbumArt service's folder/Internet providers.
        if(FAILED(fileInfo_->GetFileInfoFromFileURI(uri.Get(),AIMP_SERVICE_FILEINFO_FLAG_DONTUSEAUDIODECODERS,info.Get()))) continue;
        ComPtr<IAIMPImageContainer> container;
        ComPtr<IAIMPImage> image;
        if(SUCCEEDED(info->GetValueAsObject(AIMP_FILEINFO_PROPID_ALBUMART,IID_IAIMPImageContainer,reinterpret_cast<void**>(container.GetAddressOf()))) && container) {
            SIZE size{}; int format=0;
            if(FAILED(container->GetInfo(&size,&format)) || size.cx<=0 || size.cy<=0 ||
               static_cast<uint64_t>(size.cx)*size.cy>64000000 || container->GetDataSize()>32*1024*1024) continue;
            container->CreateImage(image.GetAddressOf());
        }
        if(!image) info->GetValueAsObject(AIMP_FILEINFO_PROPID_ALBUMART,IID_IAIMPImage,reinterpret_cast<void**>(image.GetAddressOf()));
        if(!image) continue;
        SIZE size{};
        if(FAILED(image->GetSize(&size)) || size.cx<=0 || size.cy<=0 || static_cast<uint64_t>(size.cx)*size.cy>64000000) continue;
        const double ratio=double(size.cx)/double(size.cy);
        if(ratio<ArtworkSearchConfig::bookletSquareMinRatio || ratio>ArtworkSearchConfig::bookletSquareMaxRatio ||
           std::min(size.cx,size.cy)<600) {
            logger_.Line(L"Embedded FRONT rejected: insufficient size/aspect in "+path.wstring()+
                L" ("+std::to_wstring(size.cx)+L"x"+std::to_wstring(size.cy)+L")");
            continue;
        }
        const auto destination=EmbeddedFrontPath(request.folder,request.config);
        const auto staged=request.folder/(destination.filename().wstring()+L".embedded-"+
            std::to_wstring(GetTickCount64())+L".tmp.jpg");
        auto output=staged.wstring();
        uri->SetData(output.data(),static_cast<int>(output.size()));
        if(FAILED(image->SaveToFile(uri.Get(),AIMP_IMAGE_FORMAT_JPG))) {
            std::filesystem::remove(staged,ec); continue;
        }
        bool valid=false;
        { Gdiplus::Bitmap check(staged.c_str()); valid=check.GetLastStatus()==Gdiplus::Ok &&
            check.GetWidth()>0 && check.GetHeight()>0; }
        if(!valid) { std::filesystem::remove(staged,ec); continue; }
        // Publish once and never replace a cover that appeared while extraction ran.
        if(!MoveFileExW(staged.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(staged,ec);
            ec.clear();
            if(!std::filesystem::is_regular_file(destination,ec) || ec) continue;
        }
        logger_.Line(L"Embedded FRONT: saved JPEG " + destination.wstring()+L" from "+path.wstring());
        revision_.fetch_add(1);
        return true;
    }
    logger_.Line(L"Embedded FRONT: no usable image in folder tags");
    return false;
}

bool OnlineArtworkDownloader::EqualsFold(const std::wstring& a, const std::wstring& b) {
    return Lower(Trim(a)) == Lower(Trim(b));
}

std::string OnlineArtworkDownloader::JString(const json::Value* value) {
    return value && value->IsString() ? value->String() : std::string{};
}

bool OnlineArtworkDownloader::HasType(const json::Value& image, std::string_view type) {
    const auto* types = image.Get("types");
    if (!types || !types->IsArray()) return false;
    for (const auto& item : types->AsArray()) {
        if (item.IsString() && item.String() == type) return true;
    }
    return false;
}

uint64_t OnlineArtworkDownloader::RequestIfMissing(const TrackMetadata& track,
                                                const std::filesystem::path& albumFolder,
                                                const ArtworkPaths& local,
                                                const ConfigSnapshot& config,
                                                bool force, ArtworkSearchTerms searchTerms) {
    if (albumFolder.empty() || !config.onlineEnabled) return 0;

    // Retry missing pieces after a cooldown. Deliberate deletions remain excluded.
    bool needFront = !local.front && (force || !ManuallyDeleted(albumFolder,ArtworkPart::Front));
    bool needBack = !local.back && (force || !ManuallyDeleted(albumFolder,ArtworkPart::Back));
    bool needDisc = !local.disc && (force || !ManuallyDeleted(albumFolder,ArtworkPart::Disc));
    bool needBooklet = !local.booklet && (force || !ManuallyDeleted(albumFolder,ArtworkPart::Booklet));
    bool needTray = !local.tray && (force || !ManuallyDeleted(albumFolder,ArtworkPart::Tray));

    const auto folderKey=Lower(albumFolder.wstring());
    auto partKey=[&](ArtworkPart part) {
        return folderKey+L"|part="+std::to_wstring(static_cast<unsigned>(part));
    };

    std::scoped_lock lock(mutex_);
    if(!force && (manualSelectionFolders_.contains(albumFolder) || activeFolder_==albumFolder ||
        (pending_ && pending_->folder==albumFolder))) return 0;
    const auto now=std::chrono::steady_clock::now();
    auto eligible=[&](ArtworkPart part,bool needed) {
        if(!needed || force) return needed;
        const auto partId=partKey(part);
        if(!attemptedParts_.contains(partId)) return true;
        const auto tries=automaticAttempts_[partId];
        const auto retry=automaticRetryAt_.find(partId);
        return tries<3 && retry!=automaticRetryAt_.end() && now>=retry->second;
    };
    if(!force) {
        needFront=eligible(ArtworkPart::Front,needFront);
        needBack=eligible(ArtworkPart::Back,needBack);
        needDisc=eligible(ArtworkPart::Disc,needDisc);
        needBooklet=eligible(ArtworkPart::Booklet,needBooklet);
        needTray=eligible(ArtworkPart::Tray,needTray);
    }
    if (!needFront && !needBack && !needDisc && !needBooklet && !needTray) return 0;

    if(!force) {
        auto claim=[&](ArtworkPart part,bool needed) {
            if(!needed) return;
            const auto partId=partKey(part);
            ++automaticAttempts_[partId];
            attemptedParts_.insert(partId);
            automaticRetryAt_[partId]=now+std::chrono::minutes(5);
        };
        claim(ArtworkPart::Front,needFront);
        claim(ArtworkPart::Back,needBack);
        claim(ArtworkPart::Disc,needDisc);
        claim(ArtworkPart::Booklet,needBooklet);
        claim(ArtworkPart::Tray,needTray);
    }

    const unsigned missingParts=unsigned(needFront) | (unsigned(needBack)<<1) |
        (unsigned(needDisc)<<2) | (unsigned(needTray)<<3) | (unsigned(needBooklet)<<4);
    std::wstring key = folderKey+L"|parts="+std::to_wstring(missingParts);
    if (pending_) {
        // If a queued automatic album search is replaced before the worker even
        // starts it (rapid skipping), release its per-part session guards so a
        // later return to that album can try again.
        attempted_.erase(pending_->key);
        if(pending_->automaticSearch) {
            const auto oldFolder=Lower(pending_->folder.wstring());
            auto releasePart=[&](ArtworkPart part,bool needed) {
                if(needed) {
                    const auto id=oldFolder+L"|part="+std::to_wstring(static_cast<unsigned>(part));
                    if(automaticAttempts_[id]>0 && --automaticAttempts_[id]==0) {
                        automaticAttempts_.erase(id);
                        attemptedParts_.erase(id);
                        automaticRetryAt_.erase(id);
                    }
                }
            };
            releasePart(ArtworkPart::Front,pending_->needFront);
            releasePart(ArtworkPart::Back,pending_->needBack);
            releasePart(ArtworkPart::Disc,pending_->needDisc);
            releasePart(ArtworkPart::Booklet,pending_->needBooklet);
            releasePart(ArtworkPart::Tray,pending_->needTray);
        }
    }
    attempted_.insert(key);
    const uint64_t ticket=++nextRequest_;
    // Try the first batch for the cover, then widen the search if it did not suffice.
    const bool deepSearch=force || !needFront || automaticAttempts_[partKey(ArtworkPart::Front)]>1;
    pending_ = Request{track, albumFolder, needFront, needBack, needDisc, needBooklet, needTray,
        deepSearch, config, key,ticket};
    pending_->automaticSearch = !force;
    pending_->searchTerms = std::move(searchTerms);
    if(activeAutomaticSearch_ && (activeFolder_!=albumFolder || !pending_->searchTerms.album.empty()))
        interrupt_.store(true);
    cv_.notify_one();
    return ticket;
}

std::vector<OnlineArtworkDownloader::BookletOption> OnlineArtworkDownloader::Options(ArtworkPart part,const std::filesystem::path& folder,const std::wstring& region,const std::wstring& excluded) {
    std::scoped_lock lock(mutex_);
    std::vector<BookletOption> list;
    const auto cache=folder/L".miau-artwork";
    const auto ini=cache/GalleryFile(part);
    const bool sameRegion=GalleryRegionMatches(ini,region,excluded);
    auto& saved=galleries_[PartIndex(part)];
    if(auto it=saved.find(folder);it!=saved.end()) {
        if(sameRegion) return it->second;
        for(const auto& option:it->second)
            if(IsCoveraliaImage(option.url)) list.push_back(option);
        return list;
    }
    const int count=std::clamp(int(GetPrivateProfileIntW(L"Gallery",L"Count",0,ini.c_str())),0,500);
    for(int i=0;i<count;++i) {
        const auto invalidKey=L"Invalid"+std::to_wstring(i);
        if(GetPrivateProfileIntW(L"Gallery",invalidKey.c_str(),0,ini.c_str())) continue;
        wchar_t url[4096]{},preview[4096]{},label[160]{};
        const auto key=L"Url"+std::to_wstring(i);
        GetPrivateProfileStringW(L"Gallery",key.c_str(),L"",url,4096,ini.c_str());
        const std::wstring_view source(url);
        if(!sameRegion && !IsCoveraliaImage(source)) continue;
        if(!source.starts_with(L"https://coverartarchive.org/") && !source.starts_with(L"http://coverartarchive.org/") &&
           !IsCoveraliaImage(source)) continue;
        const auto previewKey=L"Preview"+std::to_wstring(i);
        GetPrivateProfileStringW(L"Gallery",previewKey.c_str(),L"",preview,4096,ini.c_str());
        if(IsCoveraliaImage(source) && !IsCoveraliaImage(preview)) continue;
        GetPrivateProfileStringW(L"Gallery",(L"Label"+std::to_wstring(i)).c_str(),L"",label,160,ini.c_str());
        const auto thumb=cache/(std::wstring(GalleryPrefix(part))+std::to_wstring(i)+L".jpg");
        if(part==ArtworkPart::Tray && std::filesystem::exists(thumb)) {
            Gdiplus::Bitmap image(thumb.c_str());
            if(ContainsBarcode(image)) {
                WritePrivateProfileStringW(L"Gallery",invalidKey.c_str(),L"2",ini.c_str());
                logger_.Line(L"[Tray] Cached option rejected: barcode in "+thumb.wstring());
                continue;
            }
        }
        if(*url) list.push_back({url,thumb,preview,label});
    }
    if(part==ArtworkPart::Back) std::stable_partition(list.begin(),list.end(),[](const BookletOption& option) {
        if(!std::filesystem::exists(option.thumbnail)) return false;
        Gdiplus::Bitmap image(option.thumbnail.c_str());
        return ContainsBarcode(image);
    });
    if(sameRegion) saved[folder]=list;
    return list;
}
std::vector<OnlineArtworkDownloader::BookletOption> OnlineArtworkDownloader::Booklets(const std::filesystem::path& folder,const std::wstring& region,const std::wstring& excluded) {
    return Options(ArtworkPart::Booklet,folder,region,excluded);
}
std::vector<OnlineArtworkDownloader::BookletOption> OnlineArtworkDownloader::Trays(const std::filesystem::path& folder,const std::wstring& region,const std::wstring& excluded) {
    return Options(ArtworkPart::Tray,folder,region,excluded);
}
uint64_t OnlineArtworkDownloader::RequestBooklets(const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config) {
    return RequestArtwork(ArtworkPart::Booklet,track,folder,config);
}
uint64_t OnlineArtworkDownloader::RequestTrays(const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config) {
    return RequestArtwork(ArtworkPart::Tray,track,folder,config);
}
uint64_t OnlineArtworkDownloader::RequestArtwork(ArtworkPart part,const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config) {
    if(folder.empty() || !config.onlineEnabled) return 0;
    const auto ini=folder/L".miau-artwork"/GalleryFile(part);
    std::error_code ec;
    std::filesystem::create_directories(ini.parent_path(),ec);
    if(!ec) WritePrivateProfileStringW(L"Gallery",L"ExtensionLevel",L"0",ini.c_str());
    std::scoped_lock lock(mutex_);
    Request r; r.track=track; r.folder=folder; r.config=config; r.galleryOnly=true; r.deepSearch=true; r.galleryPart=part;
    interrupt_.store(true);
    r.ticket=++nextRequest_; pending_=r; cv_.notify_one(); return r.ticket;
}
uint64_t OnlineArtworkDownloader::RequestMusicBrainzArtwork(ArtworkPart part,const TrackMetadata& track,
    const std::filesystem::path& folder,const ConfigSnapshot& config,ArtworkSearchTerms searchTerms) {
    if(folder.empty() || !config.onlineEnabled) return 0;
    const auto ini=folder/L".miau-artwork"/GalleryFile(part);
    const int previous=std::clamp(int(GetPrivateProfileIntW(L"Gallery",L"MusicBrainzLevel",0,ini.c_str())),0,3);
    std::scoped_lock lock(mutex_);
    Request request;
    request.track=track;request.folder=folder;request.config=config;
    request.galleryOnly=true;request.deepSearch=true;request.galleryPart=part;
    request.extensionLevel=searchTerms.album.empty()?std::min(previous+1,3):0;
    request.searchTerms=std::move(searchTerms);
    request.ticket=++nextRequest_;
    interrupt_.store(true);pending_=request;cv_.notify_one();return request.ticket;
}
uint64_t OnlineArtworkDownloader::SelectBooklet(const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config,size_t index) {
    return SelectArtwork(ArtworkPart::Booklet,track,folder,config,index);
}
uint64_t OnlineArtworkDownloader::SelectTray(const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config,size_t index) {
    return SelectArtwork(ArtworkPart::Tray,track,folder,config,index);
}
uint64_t OnlineArtworkDownloader::SelectArtwork(ArtworkPart part,const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config,size_t index) {
    const auto list=Options(part,folder,config.artworkRegion,config.excludedArtworkRegion);
    if(index>=list.size() || !config.onlineEnabled || !std::filesystem::exists(list[index].thumbnail)) return 0;
    interrupt_.store(true);
    std::scoped_lock lock(mutex_);
    Request r; r.track=track; r.folder=folder; r.config=config; r.galleryPart=part; r.selectedArtwork=list[index].url;
    manualSelectionFolders_.insert(folder);
    r.ticket=++nextRequest_; pending_=r; cv_.notify_one(); return r.ticket;
}
uint64_t OnlineArtworkDownloader::SelectArtworkBatch(const TrackMetadata& track,
    const std::filesystem::path& folder,const ConfigSnapshot& config,
    const std::array<std::wstring,5>& urls,DiscCrop discCrop) {
    if(folder.empty()) return 0;
    bool any=false;
    for(size_t i=0;i<urls.size();++i) {
        if(urls[i].empty()) continue;
        const std::filesystem::path file(urls[i]);
        if(file.is_absolute()) {
            std::error_code ec;
            if(!std::filesystem::is_regular_file(file,ec)) return 0;
            any=true;
            continue;
        }
        if(!config.onlineEnabled) return 0;
        const auto options=Options(static_cast<ArtworkPart>(i),folder,
            config.artworkRegion,config.excludedArtworkRegion);
        if(std::none_of(options.begin(),options.end(),[&](const BookletOption& option) {
            return option.url==urls[i] && std::filesystem::is_regular_file(option.thumbnail);
        })) return 0;
        any=true;
    }
    if(!any) return 0;
    interrupt_.store(true);
    std::scoped_lock lock(mutex_);
    Request request; request.track=track; request.folder=folder; request.config=config;
    request.selectedArtworks=urls; request.discCrop=discCrop; request.ticket=++nextRequest_;
    manualSelectionFolders_.insert(folder);
    pending_=request; cv_.notify_one(); return request.ticket;
}
void OnlineArtworkDownloader::CancelArtworkSearch(const std::filesystem::path& folder) {
    if(folder.empty()) return;
    interrupt_.store(true);
    {
        std::scoped_lock lock(mutex_);
        if(pending_ && pending_->folder==folder) {
            if(pending_->automaticSearch) {
                attempted_.erase(pending_->key);
                const auto prefix=Lower(folder.wstring())+L"|part=";
                const bool needed[]{pending_->needFront,pending_->needBack,pending_->needDisc,
                    pending_->needTray,pending_->needBooklet};
                for(size_t i=0;i<std::size(needed);++i) if(needed[i]) {
                    const auto id=prefix+std::to_wstring(i);
                    if(automaticAttempts_[id]>0 && --automaticAttempts_[id]==0) {
                        automaticAttempts_.erase(id);
                        attemptedParts_.erase(id);
                        automaticRetryAt_.erase(id);
                    }
                }
            }
            pending_.reset();
        }
        if(statusFolder_==folder) statusText_.clear();
        results_[folder]=Tr(L"Búsqueda de arte cancelada");
    }
    revision_.fetch_add(1);
    cv_.notify_one();
    logger_.Line(L"[Artwork] Search cancelled by user for "+folder.wstring());
}

void OnlineArtworkDownloader::CancelArtworkSearch(const std::filesystem::path& folder,ArtworkPart part) {
    if(folder.empty()) return;
    bool cancelled=false;
    bool interruptActive=false;
    {
        std::scoped_lock lock(mutex_);
        if(pending_ && pending_->folder==folder &&
           (pending_->galleryOnly || pending_->previewOnly) && pending_->galleryPart==part) {
            pending_.reset();
            cancelled=true;
        }
        if(activePartSearch_ && activeFolder_==folder && activeGalleryPart_==part) {
            interruptActive=true;
            cancelled=true;
        }
        if(cancelled) {
            if(statusFolder_==folder) statusText_.clear();
            results_[folder]=std::wstring(Tr(L"Búsqueda de "))+
                Tr(ArtworkPartNames[PartIndex(part)])+Tr(L" cancelada");
        }
    }
    if(interruptActive) interrupt_.store(true);
    if(cancelled) {
        revision_.fetch_add(1);
        cv_.notify_one();
        logger_.Line(std::wstring(L"[Artwork] Part search cancelled: ")+
            ArtworkPartNames[PartIndex(part)]+L" in "+folder.wstring());
    }
}

uint64_t OnlineArtworkDownloader::RequestGalleryPage(const std::filesystem::path& folder,
    const ConfigSnapshot& config,bool tray,size_t page) {
    return RequestGalleryPage(tray?ArtworkPart::Tray:ArtworkPart::Booklet,folder,config,page);
}
uint64_t OnlineArtworkDownloader::RequestGalleryPage(ArtworkPart part,const std::filesystem::path& folder,
    const ConfigSnapshot& config,size_t page) {
    if(folder.empty() || !config.onlineEnabled) return 0;
    const auto choices=Options(part,folder,config.artworkRegion,config.excludedArtworkRegion);
    if(page*6>=choices.size()) return 0;
    bool missing=false;
    const auto ini=folder/L".miau-artwork"/GalleryFile(part);
    for(size_t i=page*6;i<std::min(choices.size(),page*6+6);++i) {
        const auto stem=choices[i].thumbnail.stem().wstring();
        const auto prefix=std::wstring(GalleryPrefix(part));
        const auto storedIndex=stem.starts_with(prefix)?stem.substr(prefix.size()):std::to_wstring(i);
        const auto invalidKey=L"Invalid"+storedIndex;
        missing |= !std::filesystem::exists(choices[i].thumbnail) &&
            GetPrivateProfileIntW(L"Gallery",invalidKey.c_str(),0,ini.c_str())==0;
    }
    if(!missing) return 0;
    std::scoped_lock lock(mutex_);
    Request r; r.folder=folder; r.config=config; r.previewOnly=true;
    r.galleryPart=part; r.previewPage=page; r.ticket=++nextRequest_;
    pending_=r; cv_.notify_one(); return r.ticket;
}
std::wstring OnlineArtworkDownloader::MusicBrainzPage(const std::filesystem::path& folder,const TrackMetadata* track) const {
    if(folder.empty()) return {};
    if(auto pinned=PinnedMusicBrainzPage(folder);!pinned.empty()) return pinned;
    const auto ini=folder/L".miau-artwork"/L"musicbrainz.ini";
    wchar_t group[64]{},release[64]{};
    if(track) {
        wchar_t title[512]{},artist[512]{},version[16]{};
        GetPrivateProfileStringW(L"MusicBrainz",L"Title",L"",title,512,ini.c_str());
        GetPrivateProfileStringW(L"MusicBrainz",L"RequestedArtist",L"",artist,512,ini.c_str());
        GetPrivateProfileStringW(L"MusicBrainz",L"SelectionVersion",L"",version,16,ini.c_str());
        const auto album=track->album.empty()?folder.filename().wstring():track->album;
        if((!SameAlbumTitle(title,album) && !SameAlbumTitle(title,BaseArtworkAlbumTitle(album))) ||
           std::wstring_view(version)!=L"2" ||
           (!track->artist.empty() && !ArtistMatches(artist,track->artist))) return {};
    }
    GetPrivateProfileStringW(L"MusicBrainz",L"ReleaseGroup",L"",group,64,ini.c_str());
    GetPrivateProfileStringW(L"MusicBrainz",L"Release",L"",release,64,ini.c_str());
    if(IsMusicBrainzId(group)) return L"https://musicbrainz.org/release-group/"+std::wstring(group);
    if(IsMusicBrainzId(release)) return L"https://musicbrainz.org/release/"+std::wstring(release);
    return {};
}
bool OnlineArtworkDownloader::SetMusicBrainzOverride(const std::filesystem::path& folder,std::wstring url) {
    if(folder.empty()) return false;
    url=Trim(std::move(url));
    if(!url.empty()) {
        if(const auto end=url.find_first_of(L"?#");end!=std::wstring::npos) url.resize(end);
        if(url.ends_with(L"/cover-art")) url.resize(url.size()-10);
        else if(url.ends_with(L"/")) url.pop_back();
        const auto slash=url.rfind(L'/');
        if(slash==std::wstring::npos || !IsMusicBrainzId(url.substr(slash+1))) return false;
        const auto prefix=url.substr(0,slash+1);
        if(prefix!=L"https://musicbrainz.org/release/" && prefix!=L"https://musicbrainz.org/release-group/") return false;
    }
    const auto cache=folder/L".miau-artwork";
    std::error_code ec;
    std::filesystem::create_directories(cache,ec);
    return !ec && WritePrivateProfileStringW(L"MusicBrainz",L"Pinned",url.empty()?nullptr:url.c_str(),
        (cache/L"musicbrainz.ini").c_str());
}
uint64_t OnlineArtworkDownloader::RequestMusicBrainzPage(
    const TrackMetadata& track,const std::filesystem::path& folder,const ConfigSnapshot& config) {
    if(folder.empty()) return 0;
    std::scoped_lock lock(mutex_);
    Request r; r.track=track; r.folder=folder; r.config=config; r.musicBrainzPage=true;
    r.ticket=++nextRequest_; pending_=r; cv_.notify_one(); return r.ticket;
}
void OnlineArtworkDownloader::SaveMusicBrainzReference(
    const std::filesystem::path& folder,const MbRelease& release,const Request& request) {
    if(folder.empty() || !request.searchTerms.album.empty() || !IsMusicBrainzId(release.releaseId) ||
        !PinnedMusicBrainzPage(folder).empty()) return;
    const auto cache=folder/L".miau-artwork";
    std::error_code ec; std::filesystem::create_directories(cache,ec);
    if(ec) return;
    const auto ini=cache/L"musicbrainz.ini";
    WritePrivateProfileStringW(L"MusicBrainz",L"Release",release.releaseId.c_str(),ini.c_str());
    WritePrivateProfileStringW(L"MusicBrainz",L"ReleaseGroup",
        IsMusicBrainzId(release.releaseGroupId)?release.releaseGroupId.c_str():nullptr,ini.c_str());
    WritePrivateProfileStringW(L"MusicBrainz",L"Title",release.title.c_str(),ini.c_str());
    if(!release.albumDate.empty())
        WritePrivateProfileStringW(L"MusicBrainz",L"AlbumDate",release.albumDate.c_str(),ini.c_str());
    WritePrivateProfileStringW(L"MusicBrainz",L"RequestedArtist",request.track.artist.c_str(),ini.c_str());
    WritePrivateProfileStringW(L"MusicBrainz",L"SelectionVersion",L"2",ini.c_str());
}
void OnlineArtworkDownloader::FillGalleryPage(const Request& request,const HttpClient& http) {
    const auto choices=Options(request.galleryPart,request.folder,request.config.artworkRegion,request.config.excludedArtworkRegion);
    const auto cache=request.folder/L".miau-artwork";
    const auto ini=cache/GalleryFile(request.galleryPart);
    SetStatus(request.folder,Tr(L"Cargando miniaturas desde MusicBrainz / Cover Art Archive..."));
    for(size_t i=request.previewPage*6;i<std::min(choices.size(),request.previewPage*6+6) && !stop_;++i) {
        if(std::filesystem::exists(choices[i].thumbnail)) continue;
        SetStatus(request.folder,std::wstring(Tr(L"Cargando miniatura "))+std::to_wstring(i+1)+
            L"/"+std::to_wstring(choices.size())+Tr(L" de ")+
            Tr(ArtworkPartNames[PartIndex(request.galleryPart)]));
        const auto stem=choices[i].thumbnail.stem().wstring();
        const auto prefix=std::wstring(GalleryPrefix(request.galleryPart));
        const auto storedIndex=stem.starts_with(prefix)?stem.substr(prefix.size()):std::to_wstring(i);
        const auto invalidKey=L"Invalid"+storedIndex;
        if(GetPrivateProfileIntW(L"Gallery",invalidKey.c_str(),0,ini.c_str())) continue;
        const auto staged=cache/(L"preview-"+std::to_wstring(request.ticket)+L"-"+std::to_wstring(i)+L".tmp");
        const auto image=Thumbnail(choices[i].previewUrl,request,http);
        if(request.galleryPart==ArtworkPart::Tray && image && ContainsBarcode(*image)) {
            WritePrivateProfileStringW(L"Gallery",invalidKey.c_str(),L"2",ini.c_str());
            { std::scoped_lock lock(mutex_); galleries_[PartIndex(ArtworkPart::Tray)].erase(request.folder); }
            revision_.fetch_add(1);
            logger_.Line(L"[Tray] Preview rejected: barcode");
            continue;
        }
        const bool valid=image && SaveImage(*image,staged,choices[i].thumbnail);
        if(valid && MoveFileExW(staged.c_str(),choices[i].thumbnail.c_str(),
                               MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) revision_.fetch_add(1);
        else {
            DeleteFileW(staged.c_str());
            if(!valid) WritePrivateProfileStringW(L"Gallery",invalidKey.c_str(),L"1",ini.c_str());
        }
    }
    SetResult(request.folder,Tr(L"Miniaturas de arte listas"));
}

std::wstring OnlineArtworkDownloader::Result(const std::filesystem::path& folder) const {
    std::scoped_lock lock(mutex_);
    const auto it=results_.find(folder);
    return it==results_.end()?Tr(L"Búsqueda de arte terminada"):it->second;
}
void OnlineArtworkDownloader::SetResult(const std::filesystem::path& folder,const std::wstring& text) {
    std::scoped_lock lock(mutex_); results_[folder]=text;
}
std::wstring OnlineArtworkDownloader::Status(const std::filesystem::path& folder) const {
    std::scoped_lock lock(mutex_);
    if(folder!=statusFolder_ || statusText_.empty()) return {};
    const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now()-statusStarted_).count();
    return elapsed>=2 ? statusText_+L" · "+std::to_wstring(elapsed)+L" s" : statusText_;
}
void OnlineArtworkDownloader::SetStatus(const std::filesystem::path& folder,const std::wstring& text) {
    std::scoped_lock lock(mutex_);
    statusFolder_=folder; statusText_=text;
}
std::pair<unsigned,unsigned> OnlineArtworkDownloader::ProbeSize(
    const std::wstring& url,const Request& request,const HttpClient& http) {
    const auto image=Thumbnail(url,request,http);
    return image?std::pair<unsigned,unsigned>{image->GetWidth(),image->GetHeight()}:std::pair<unsigned,unsigned>{};
}
std::shared_ptr<Gdiplus::Bitmap> OnlineArtworkDownloader::Thumbnail(
    const std::wstring& url,const Request& request,const HttpClient& http) {
    if(stop_ || url.empty()) return {};
    if(const auto found=thumbnailCache_.find(url);found!=thumbnailCache_.end()) return found->second;
    const auto maxBytes=IsCoveraliaImage(url)?8*1024*1024:ArtworkSearchConfig::thumbnailMaxBytes;
    const auto response=http.GetText(url,request.config.networkTimeoutMs,maxBytes);
    if(!response) return {};
    Microsoft::WRL::ComPtr<IStream> stream;
    if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,stream.GetAddressOf()))) return {};
    ULONG written=0;
    if(FAILED(stream->Write(response->body.data(),static_cast<ULONG>(response->body.size()),&written)) ||
        written!=response->body.size()) return {};
    LARGE_INTEGER start{};
    if(FAILED(stream->Seek(start,STREAM_SEEK_SET,nullptr))) return {};
    Gdiplus::Bitmap image(stream.Get());
    if(image.GetLastStatus()!=Gdiplus::Ok || !image.GetWidth() || !image.GetHeight()) return {};
    // A clone can retain the decoder's stream after this function returns.
    // Render into an independent bitmap before caching it across requests.
    auto copy=std::make_shared<Gdiplus::Bitmap>(image.GetWidth(),image.GetHeight(),PixelFormat32bppARGB);
    if(copy->GetLastStatus()!=Gdiplus::Ok) return {};
    Gdiplus::Graphics graphics(copy.get());
    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    if(graphics.DrawImage(&image,0,0,int(image.GetWidth()),int(image.GetHeight()))!=Gdiplus::Ok) return {};
    if(thumbnailCache_.size()>=96) thumbnailCache_.erase(thumbnailCache_.begin());
    thumbnailCache_[url]=copy;
    return copy;
}
ArtworkFingerprint OnlineArtworkDownloader::Fingerprint(
    const std::wstring& url,bool booklet,const Request& request,const HttpClient& http,
    bool rightPage) {
    const auto key=url+(booklet?(rightPage?L"|right":L"|left"):L"|full");
    if(const auto found=fingerprintCache_.find(key);found!=fingerprintCache_.end()) return found->second;
    const auto image=Thumbnail(url,request,http);
    if(!image) return {};
    const auto fingerprint=FingerprintArtwork(*image,booklet,rightPage);
    if(fingerprintCache_.size()>=128) fingerprintCache_.erase(fingerprintCache_.begin());
    fingerprintCache_[key]=fingerprint;
    return fingerprint;
}
bool OnlineArtworkDownloader::SaveImage(Gdiplus::Bitmap& image,
    const std::filesystem::path& path,const std::filesystem::path& formatPath) {
    const auto ext=Lower(formatPath.extension().wstring());
    const wchar_t* mime=ext==L".png"?L"image/png":ext==L".bmp"?L"image/bmp":L"image/jpeg";
    UINT count=0,bytes=0;
    if(Gdiplus::GetImageEncodersSize(&count,&bytes)!=Gdiplus::Ok || !bytes) return false;
    std::vector<BYTE> storage(bytes);
    auto* encoders=reinterpret_cast<Gdiplus::ImageCodecInfo*>(storage.data());
    if(Gdiplus::GetImageEncoders(count,bytes,encoders)!=Gdiplus::Ok) return false;
    for(UINT i=0;i<count;++i) if(wcscmp(encoders[i].MimeType,mime)==0) {
        if(ext==L".jpg" || ext==L".jpeg") {
            ULONG quality=95;
            Gdiplus::EncoderParameters parameters{};
            parameters.Count=1;
            parameters.Parameter[0].Guid=Gdiplus::EncoderQuality;
            parameters.Parameter[0].Type=Gdiplus::EncoderParameterValueTypeLong;
            parameters.Parameter[0].NumberOfValues=1;
            parameters.Parameter[0].Value=&quality;
            return image.Save(path.c_str(),&encoders[i].Clsid,&parameters)==Gdiplus::Ok;
        }
        return image.Save(path.c_str(),&encoders[i].Clsid,nullptr)==Gdiplus::Ok;
    }
    return false;
}
bool OnlineArtworkDownloader::CropDiscScan(const std::filesystem::path& staged,
    const std::filesystem::path& destination,DiscCrop crop) {
    if(!crop.enabled) return true;
    const auto croppedPath=staged.wstring()+L".crop";
    {
        Gdiplus::Bitmap source(staged.c_str());
        if(source.GetLastStatus()!=Gdiplus::Ok || !source.GetWidth() || !source.GetHeight()) return false;
        const float width=float(source.GetWidth()),height=float(source.GetHeight());
        const float radius=std::clamp(crop.radius,0.08f,0.5f)*std::min(width,height);
        const float cx=std::clamp(crop.centerX,0.0f,1.0f)*width;
        const float cy=std::clamp(crop.centerY,0.0f,1.0f)*height;
        if(cx-radius<0 || cy-radius<0 || cx+radius>width || cy+radius>height) return false;
        const int side=std::max(2,int(std::lround(radius*2)));
        Gdiplus::Bitmap result(side,side,PixelFormat32bppARGB);
        Gdiplus::Graphics graphics(&result);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.DrawImage(&source,Gdiplus::RectF(0,0,float(side),float(side)),
            cx-radius,cy-radius,radius*2,radius*2,Gdiplus::UnitPixel);
        graphics.Flush(Gdiplus::FlushIntentionSync);
        if(!SaveImage(result,croppedPath,destination)) return false;
    }
    if(!MoveFileExW(croppedPath.c_str(),staged.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(croppedPath.c_str()); return false;
    }
    return true;
}
bool OnlineArtworkDownloader::CropLeftBooklet(
    const std::filesystem::path& staged,const std::filesystem::path& destination) {
    const auto croppedPath=staged.wstring()+L".crop";
    {
        Gdiplus::Bitmap source(staged.c_str());
        if(source.GetLastStatus()!=Gdiplus::Ok || !source.GetWidth() || !source.GetHeight()) return false;
        if(!ValidBookletShape(source.GetWidth(),source.GetHeight())) return true;
        if(NearSquareBooklet(source.GetWidth(),source.GetHeight())) return true;
        const int side=BookletCropWidth(int(source.GetWidth()),int(source.GetHeight()));
        const int top=(int(source.GetHeight())-side)/2;
        Gdiplus::Bitmap cropped(side,side,PixelFormat32bppARGB);
        Gdiplus::Graphics graphics(&cropped);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.DrawImage(&source,Gdiplus::Rect(0,0,side,side),0,top,side,side,Gdiplus::UnitPixel);
        graphics.Flush(Gdiplus::FlushIntentionSync);
        if(!SaveImage(cropped,croppedPath,destination)) return false;
    }
    if(!MoveFileExW(croppedPath.c_str(),staged.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(croppedPath.c_str());return false;
    }
    return true;
}

void OnlineArtworkDownloader::Worker() {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct ComScope { HRESULT result; ~ComScope(){ if(SUCCEEDED(result)) CoUninitialize(); } } comScope{com};
    while (true) {
        Request request;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&] { return stop_ || pending_.has_value(); });
            if (stop_) return;
            request = std::move(*pending_);
            pending_.reset();
            interrupt_.store(false);
            activeFolder_=request.folder;
            activeGalleryPart_=request.galleryPart;
            activePartSearch_=request.galleryOnly || request.previewOnly;
            activeAutomaticSearch_=request.automaticSearch;
            activeTicket_=request.ticket;
        }
        networkFailure_.store(false);
        {
            std::scoped_lock lock(mutex_);
            statusStarted_=std::chrono::steady_clock::now();
        }
        SetResult(request.folder,Tr(L"Búsqueda de arte terminada"));
        SetStatus(request.folder,request.musicBrainzPage?Tr(L"Buscando álbum en MusicBrainz..."):Tr(L"Buscando arte del álbum..."));
        try { Process(request); }
        catch (...) { logger_.Line(L"Online artwork: excepción no controlada evitada."); }
        {
            std::scoped_lock lock(mutex_);
            if(activeTicket_==request.ticket) {
                activeFolder_.clear();
                activePartSearch_=false;
                activeAutomaticSearch_=false;
                activeTicket_=0;
            }
        }
        if(interrupt_.load() && request.automaticSearch) {
            std::scoped_lock lock(mutex_);
            attempted_.erase(request.key);
            const auto prefix=Lower(request.folder.wstring())+L"|part=";
            const bool needed[]{request.needFront,request.needBack,request.needDisc,
                request.needTray,request.needBooklet};
            for(size_t i=0;i<std::size(needed);++i) if(needed[i]) {
                const auto id=prefix+std::to_wstring(i);
                if(automaticAttempts_[id]>0 && --automaticAttempts_[id]==0) {
                    automaticAttempts_.erase(id);
                    attemptedParts_.erase(id);
                    automaticRetryAt_.erase(id);
                }
            }
        }
        if(!stop_ && !interrupt_.load() && request.automaticSearch && !request.galleryOnly &&
           !request.refreshArtwork && !request.previewOnly && !request.musicBrainzPage) {
            const auto local=ResolveLocal(request.folder,request.config);
            const bool needed[]{request.needFront,request.needBack,request.needDisc,
                request.needTray,request.needBooklet};
            const bool found[]{bool(local.front),bool(local.back),bool(local.disc),
                bool(local.tray),bool(local.booklet)};
            const auto prefix=Lower(request.folder.wstring())+L"|part=";
            const auto now=std::chrono::steady_clock::now();
            const auto retryDelay=networkFailure_.load()?std::chrono::seconds(2):
                request.deepSearch?std::chrono::seconds(180):std::chrono::seconds(1);
            std::scoped_lock lock(mutex_);
            for(size_t i=0;i<std::size(needed);++i) if(needed[i]) {
                const auto id=prefix+std::to_wstring(i);
                if(found[i]) {
                    attemptedParts_.erase(id);
                    automaticAttempts_.erase(id);
                    automaticRetryAt_.erase(id);
                } else if(automaticAttempts_[id]<3) automaticRetryAt_[id]=now+retryDelay*automaticAttempts_[id];
            }
        }
        completedRequest_.store(request.ticket);
        SetStatus(request.folder,L"");
    }
}

std::vector<OnlineArtworkDownloader::MbRelease> OnlineArtworkDownloader::FindMusicBrainzReleases(
    const Request& request, const HttpClient& http) {
    const bool customSearch=!request.searchTerms.album.empty();
    std::wstring artist = customSearch?request.searchTerms.artist:Trim(request.track.artist);
    std::wstring album = customSearch?request.searchTerms.album:Trim(request.track.album);
    if (album.empty()) album = request.folder.filename().wstring();
    if (artist.empty()) artist = request.folder.parent_path().filename().wstring();
    // Track artist can include a featured performer; the release is filed
    // under the album artist (the first artist, or the parent folder).
    if (const auto separator=artist.find(L';'); !customSearch && separator!=std::wstring::npos) {
        artist=Trim(artist.substr(0,separator));
        if(artist.empty()) artist=Trim(request.folder.parent_path().filename().wstring());
    }
    if (artist.empty() || album.empty()) {
        logger_.Line(L"MusicBrainz: faltan artista/álbum para buscar.");
        return {};
    }
    std::wstring searchAlbum=album;
    if(searchAlbum.size()>=6 && searchAlbum.back()==L')' && searchAlbum[searchAlbum.size()-6]==L'(' &&
       std::all_of(searchAlbum.end()-5,searchAlbum.end()-1,[](wchar_t c){return std::iswdigit(c)!=0;}))
        searchAlbum=Trim(searchAlbum.substr(0,searchAlbum.size()-6));
    const auto baseAlbum=BaseArtworkAlbumTitle(searchAlbum);
    const bool namedEdition=baseAlbum!=searchAlbum;
    const auto editionKey=SearchKey(searchAlbum),baseKey=SearchKey(baseAlbum);
    const auto& normalizedAlbum=editionKey.empty()?searchAlbum:editionKey;
    const auto& normalizedBase=baseKey.empty()?baseAlbum:baseKey;
    const bool soundtrack=!customSearch && baseKey.ends_with(L" soundtrack");
    auto songTitle=Trim(request.track.title);
    if(const auto guests=Lower(songTitle).rfind(L" (with "); guests!=std::wstring::npos && songTitle.back()==L')')
        songTitle=Trim(songTitle.substr(0,guests));
    songTitle=BaseArtworkAlbumTitle(std::move(songTitle));
    const auto songKey=SearchKey(songTitle);
    constexpr auto variousArtistsId=L"89ad4ac3-39f7-470e-963a-56509c546377";
    const auto soundtrackCredit=[&](const json::Value& credit,const std::wstring& title) {
        return soundtrack && SearchKey(title)==baseKey && GetFieldW(credit,"id")==variousArtistsId;
    };
    const auto quote=[](std::wstring_view text) {
        std::wstring literal=L"\"";
        for(const wchar_t c:text) {
            if(c==L'\\' || c==L'"') literal.push_back(L'\\');
            literal.push_back(c);
        }
        literal.push_back(L'"');
        return literal;
    };
    const auto quotedArtist=quote(artist);
    const auto artistQuery=L"(artist:"+quotedArtist+L" OR artistname:"+quotedArtist+L")";
    const auto albumCreditQuery=soundtrack ? L"("+artistQuery+L" OR arid:"+variousArtistsId+L")" : artistQuery;
    const auto folderArtist=request.folder.parent_path().filename().wstring();
    auto matchingCredit=[&](const json::Value& entry,const std::wstring& title)->const json::Value* {
        const auto* credits=entry.Get("artist-credit");
        if(!credits || !credits->IsArray()) return nullptr;
        const json::Value* fallback=nullptr;
        for(const auto& credit:credits->AsArray()) {
            const auto* credited=credit.Get("artist");
            if(!credited) continue;
            const auto name=GetFieldW(*credited,"name");
            if(ArtistSearchKey(name)==ArtistSearchKey(artist)) return credited;
            if(!fallback && (ArtistMatches(name,artist) || (!customSearch && ArtistMatches(name,folderArtist)) ||
               soundtrackCredit(*credited,title))) fallback=credited;
        }
        return fallback;
    };
    const auto albumCacheKey=Lower(artist)+L"|"+Lower(album)+L"|"+
        Lower(request.folder.filename().wstring())+L"|region="+request.config.artworkRegion+
        L"|exclude="+request.config.excludedArtworkRegion+(soundtrack?L"|song="+songKey:L"")+
        (customSearch?L"|manual":L"");
    const auto quickKey=albumCacheKey+L"|quick";
    const auto cacheKey=request.deepSearch?albumCacheKey+L"|deep":quickKey;
    const auto pinned=customSearch?std::wstring{}:PinnedMusicBrainzPage(request.folder);
    if(const auto found=releaseCache_.find(cacheKey);pinned.empty() && found!=releaseCache_.end()) {
        SetStatus(request.folder,Tr(L"MusicBrainz: usando ediciones ya consultadas"));
        logger_.Line(L"MusicBrainz: usando releases guardados para este álbum.");
        return found->second;
    }

    const auto regionFilter=(request.config.artworkRegion.empty()?L"":L" AND country:"+request.config.artworkRegion)+
        (request.config.excludedArtworkRegion.empty()?L"":L" AND NOT country:"+request.config.excludedArtworkRegion);
    auto fetchUrl=[&](const std::wstring& url)->std::optional<json::Value> {
        {
            std::unique_lock rateLock(mbRateMutex_);
            if(lastMusicBrainzRequest_.time_since_epoch().count()!=0) {
                const auto elapsed=std::chrono::steady_clock::now()-lastMusicBrainzRequest_;
                const auto minimum=std::chrono::milliseconds(1100);
                if(elapsed<minimum) {
                    std::unique_lock lock(mutex_);
                    if(cv_.wait_for(lock,minimum-elapsed,[&]{return stop_.load();})) return {};
                }
            }
            lastMusicBrainzRequest_=std::chrono::steady_clock::now();
        }
        const auto response=http.GetText(url,request.config.networkTimeoutMs);
        if(!response) networkFailure_.store(true);
        return response?json::Parse(response->body):std::nullopt;
    };
    if(!pinned.empty()) {
        const auto slash=pinned.rfind(L'/');
        const auto id=slash==std::wstring::npos?std::wstring{}:pinned.substr(slash+1);
        if(!IsMusicBrainzId(id)) return {};
        if(pinned.starts_with(L"https://musicbrainz.org/release/")) {
            MbRelease release;
            release.releaseId=id;
            return {release};
        }
        if(!pinned.starts_with(L"https://musicbrainz.org/release-group/")) return {};
        const auto response=fetchUrl(L"https://musicbrainz.org/ws/2/release/?release-group="+id+L"&inc=media&fmt=json&limit=100");
        std::vector<MbRelease> releases;
        const auto* entries=response?response->Get("releases"):nullptr;
        if(entries && entries->IsArray()) for(const auto& entry:entries->AsArray()) {
            const auto releaseId=GetFieldW(entry,"id");
            const auto country=GetFieldW(entry,"country");
            if(!IsMusicBrainzId(releaseId) || !MatchesArtworkRegion(country,request.config.artworkRegion,
                request.config.excludedArtworkRegion)) continue;
            MbRelease release{releaseId,id,{},GetFieldW(entry,"title"),country};
            if(ContainsCdFormat(entry)) releases.insert(releases.begin(),std::move(release));
            else releases.push_back(std::move(release));
        }
        return releases;
    }
    auto fetch=[&](const std::wstring& query) {
        return fetchUrl(L"https://musicbrainz.org/ws/2/release/?query="+
            HttpClient::UrlEncode(query)+L"&fmt=json&limit=100");
    };
    logger_.Line(L"MusicBrainz: buscando " + artist + L" — " + album);

    std::vector<std::pair<double,MbRelease>> ranked;
    const auto quick=releaseCache_.find(quickKey);
    const bool reuseQuick=request.deepSearch && !soundtrack && quick!=releaseCache_.end() &&
        !quick->second.empty() && IsMusicBrainzId(quick->second.front().releaseGroupId);
    if(reuseQuick) {
        logger_.Line(L"MusicBrainz: ampliando las ediciones ya identificadas en la búsqueda rápida.");
        for(const auto& release:quick->second) ranked.emplace_back(0.0,release);
    }
    std::wstring year;
    const auto folderName=request.folder.filename().wstring();
    for(size_t i=0;i+4<=folderName.size();++i)
        if(folderName[i]>=L'0' && folderName[i]<=L'9' &&
           std::all_of(folderName.begin()+i,folderName.begin()+i+4,
               [](wchar_t c){return c>=L'0' && c<=L'9';})) {
            year=folderName.substr(i,4); break;
        }
    auto collect=[&](const json::Value* releases,bool singleFallback=false) {
    if(!releases || !releases->IsArray()) return;
    for (const auto& r : releases->AsArray()) {
        const auto country=GetFieldW(r,"country");
        if(!MatchesArtworkRegion(country,request.config.artworkRegion,request.config.excludedArtworkRegion)) continue;
        const auto title=GetFieldW(r,"title");
        const auto* group=r.Get("release-group");
        if(singleFallback) {
            if(SearchKey(title)!=songKey || !group || !ContainsCdFormat(r) ||
               !EqualsFold(GetFieldW(*group,"primary-type"),L"Single")) continue;
            const auto* types=group->Get("secondary-types");
            if(!types || !types->IsArray() || std::none_of(types->AsArray().begin(),types->AsArray().end(),
                [](const json::Value& type){return type.IsString() && type.String()=="Soundtrack";})) continue;
        } else if(!SameAlbumTitle(title,album) && !(namedEdition && SearchKey(title)==baseKey)) continue;
        const auto* artistObj=matchingCredit(r,title);
        if(!artistObj) continue;
        double score = _wtof(GetFieldW(r,"score").c_str());
        if(SearchKey(title)==editionKey) score+=namedEdition?100:20;
        if (ContainsCdFormat(r)) score += 12;
        if (!year.empty() && GetFieldW(r,"date").starts_with(year)) score += 16;

        if(ArtistSearchKey(GetFieldW(*artistObj,"name"))==ArtistSearchKey(artist)) score+=20;
        MbRelease candidate;
        candidate.releaseId=GetFieldW(r,"id");
        candidate.title=title;
        candidate.country=country;
        candidate.cd=ContainsCdFormat(r);
        if(const auto* art=r.Get("cover-art-archive"))
            if(const auto* available=art->Get("artwork")) candidate.hasCoverArt=available->Bool(true);
        if(group) {
            candidate.releaseGroupId=GetFieldW(*group,"id");
            candidate.albumDate=GetFieldW(*group,"first-release-date");
        }
        candidate.artistId=GetFieldW(*artistObj,"id");
        if (!candidate.releaseId.empty() && std::none_of(ranked.begin(),ranked.end(),
            [&](const auto& item){return item.second.releaseId==candidate.releaseId;}))
            ranked.emplace_back(score,std::move(candidate));
    }
    };
    if(!reuseQuick) {
        SetStatus(request.folder,Tr(L"MusicBrainz: buscando coincidencia exacta de artista y álbum"));
        const auto strict=fetch(L"release:"+quote(searchAlbum)+L" AND "+albumCreditQuery+regionFilter);
        if(strict) collect(strict->Get("releases"));
    }
    if(!reuseQuick && namedEdition && !stop_ && !interrupt_.load()) {
        SetStatus(request.folder,Tr(L"MusicBrainz: buscando también el álbum base"));
        logger_.Line(L"MusicBrainz: buscando álbum base "+baseAlbum);
        const auto original=fetch(L"release:"+quote(baseAlbum)+L" AND "+albumCreditQuery+regionFilter);
        if(original) collect(original->Get("releases"));
    }
    if(ranked.empty() && !stop_ && !interrupt_.load() && baseAlbum.find_first_of(L"'\u2019")!=std::wstring::npos) {
        auto alternate=baseAlbum;
        const bool straight=alternate.find(L'\'')!=std::wstring::npos;
        std::replace(alternate.begin(),alternate.end(),straight?L'\'':L'\u2019',straight?L'\u2019':L'\'');
        const auto variant=fetch(L"release:"+quote(alternate)+L" AND artist:"+quotedArtist+regionFilter);
        if(variant) collect(variant->Get("releases"));
    }
    if(ranked.empty() && normalizedAlbum!=FoldArtworkAccents(searchAlbum) && !stop_ && !interrupt_.load()) {
        logger_.Line(L"MusicBrainz: probando el título sin diferencias de puntuación: "+normalizedAlbum);
        const auto normalized=fetch(L"release:\""+normalizedAlbum+L"\" AND "+albumCreditQuery+regionFilter);
        if(normalized) collect(normalized->Get("releases"));
    }
    if(ranked.empty() && !stop_ && !interrupt_.load()) {
        SetStatus(request.folder,Tr(L"MusicBrainz: ampliando por título y comprobando el artista"));
        logger_.Line(L"MusicBrainz: probando título sin filtro de artista; se verificará el crédito.");
        const auto broad=fetch(L"release:\""+normalizedBase+L"\""+regionFilter);
        if(broad) collect(broad->Get("releases"));
    }
    std::wstring fallbackGroupId,fallbackArtistId,fallbackAlbumDate;
    if(!reuseQuick && !stop_ && (request.deepSearch || std::none_of(ranked.begin(),ranked.end(),
        [](const auto& item){return item.second.hasCoverArt;}))) {
        SetStatus(request.folder,Tr(L"MusicBrainz: identificando el grupo principal del álbum"));
        logger_.Line(L"MusicBrainz: comprobando el grupo principal del álbum.");
        const auto query=L"releasegroup:\""+normalizedBase+L"\" AND "+albumCreditQuery;
        const auto groups=fetchUrl(L"https://musicbrainz.org/ws/2/release-group/?query="+
            HttpClient::UrlEncode(query)+L"&fmt=json&limit=100");
        if(groups) if(const auto* matches=groups->Get("release-groups");
            matches && matches->IsArray()) {
            double best=-1;
            for(const auto& group:matches->AsArray()) {
                const auto title=GetFieldW(group,"title");
                if(namedEdition ? SearchKey(title)!=baseKey : !SameAlbumTitle(title,album)) continue;
                const auto* credited=matchingCredit(group,title);
                if(!credited) continue;
                const auto id=GetFieldW(group,"id");
                if(!IsMusicBrainzId(id)) continue;
                double score=_wtof(GetFieldW(group,"score").c_str());
                if(EqualsFold(title,baseAlbum)) score+=20;
                if(EqualsFold(GetFieldW(group,"primary-type"),L"Album")) score+=20;
                if(const auto* count=group.Get("count");count && count->IsNumber())
                    score+=std::min(60.0,count->Number(0)*3.0);
                const auto firstDate=GetFieldW(group,"first-release-date");
                if(!year.empty() && firstDate.starts_with(year)) score+=25;
                // The original album group usually predates duplicate reissue groups.
                if(firstDate.size()>=4 && std::all_of(firstDate.begin(),firstDate.begin()+4,
                    [](wchar_t c){return c>=L'0' && c<=L'9';})) {
                    SYSTEMTIME now{}; GetSystemTime(&now);
                    score+=std::min(15.0,std::max(0.0,double(now.wYear-_wtoi(firstDate.substr(0,4).c_str()))*0.3));
                }
                if(score>best) {
                    best=score; fallbackGroupId=id;
                    fallbackAlbumDate=firstDate;
                    fallbackArtistId=GetFieldW(*credited,"id");
                }
            }
        }
    }
    const bool ambiguous=ranked.size()>1 && std::any_of(ranked.begin()+1,ranked.end(),[&](const auto& item){
        return item.second.releaseGroupId!=ranked.front().second.releaseGroupId;
    });
    if(!customSearch && ((ranked.empty() && fallbackGroupId.empty()) || ambiguous) && !songKey.empty() && !baseKey.empty() &&
       !stop_ && !interrupt_.load()) {
        SetStatus(request.folder,Tr(L"MusicBrainz: buscando el álbum a partir de la canción"));
        const auto query=L"recording:\""+songKey+L"\" AND artistname:\""+SearchKey(artist)+L"\"";
        const auto response=fetchUrl(L"https://musicbrainz.org/ws/2/recording/?query="+
            HttpClient::UrlEncode(query)+L"&fmt=json&limit=25");
        const auto* recordings=response?response->Get("recordings"):nullptr;
        auto compact=[](std::wstring key) {
            std::erase(key,L' ');
            return key;
        };
        const auto compactAlbum=compact(baseKey);
        std::wstring shortTitle;
        if(baseAlbum.back()==L')' || baseAlbum.back()==L']') {
            const auto separator=baseAlbum.find_last_of(baseAlbum.back()==L')'?L'(':L'[');
            if(separator!=std::wstring::npos && separator>0)
                shortTitle=SearchKey(baseAlbum.substr(0,separator));
        }
        std::set<std::wstring> verifiedGroups, shortenedGroups;
        std::vector<std::pair<double,MbRelease>> shortened;
        if(recordings && recordings->IsArray()) for(const auto& recording:recordings->AsArray()) {
            if(SearchKey(GetFieldW(recording,"title"))!=songKey) continue;
            const auto* credits=recording.Get("artist-credit");
            if(!credits || !credits->IsArray()) continue;
            std::wstring artistId;
            for(const auto& credit:credits->AsArray()) {
                const auto* credited=credit.Get("artist");
                if(credited && ArtistSearchKey(GetFieldW(*credited,"name"))==ArtistSearchKey(artist)) {
                    artistId=GetFieldW(*credited,"id");
                    break;
                }
            }
            if(!IsMusicBrainzId(artistId)) continue;
            const auto* editions=recording.Get("releases");
            if(!editions || !editions->IsArray()) continue;
            for(const auto& edition:editions->AsArray()) {
                const auto id=GetFieldW(edition,"id"),title=GetFieldW(edition,"title"),country=GetFieldW(edition,"country");
                if(!IsMusicBrainzId(id) || !MatchesArtworkRegion(country,request.config.artworkRegion,
                    request.config.excludedArtworkRegion)) continue;
                const auto* group=edition.Get("release-group");
                const auto groupTitle=group?GetFieldW(*group,"title"):std::wstring{};
                const auto groupType=group?GetFieldW(*group,"primary-type"):std::wstring{};
                if(!groupType.empty() && !EqualsFold(groupType,L"Album")) continue;
                const auto titleKey=SearchKey(title),groupKey=SearchKey(groupTitle);
                const bool exact=titleKey==editionKey || groupKey==baseKey;
                const bool agrees=exact || compact(titleKey)==compactAlbum || compact(groupKey)==compactAlbum;
                if(!agrees && (shortTitle.empty() || (titleKey!=shortTitle && groupKey!=shortTitle))) continue;
                MbRelease candidate{id,group?GetFieldW(*group,"id"):std::wstring{},artistId,title,country};
                if(group) candidate.albumDate=GetFieldW(*group,"first-release-date");
                candidate.cd=ContainsCdFormat(edition);
                if(IsMusicBrainzId(candidate.releaseGroupId))
                    (agrees?verifiedGroups:shortenedGroups).insert(candidate.releaseGroupId);
                else if(!agrees) continue;
                if(std::any_of(ranked.begin(),ranked.end(),[&](const auto& item){return item.second.releaseId==id;})) continue;
                if(const auto* art=edition.Get("cover-art-archive"))
                    if(const auto* available=art->Get("artwork")) candidate.hasCoverArt=available->Bool(true);
                (agrees?ranked:shortened).emplace_back((exact?40:0)+(candidate.cd?12:0)+
                    (EqualsFold(GetFieldW(edition,"status"),L"Official")?8:0),std::move(candidate));
            }
        }
        if(ranked.empty() && shortenedGroups.size()==1) {
            ranked=std::move(shortened);
            verifiedGroups=std::move(shortenedGroups);
        }
        if(verifiedGroups.size()==1) {
            fallbackGroupId=*verifiedGroups.begin();
            std::erase_if(ranked,[&](const auto& item){return item.second.releaseGroupId!=fallbackGroupId;});
            if(!ranked.empty()) fallbackArtistId=ranked.front().second.artistId;
        }
        logger_.Line(L"MusicBrainz: ediciones verificadas a partir de la canción="+std::to_wstring(ranked.size()));
    }
    std::stable_sort(ranked.begin(),ranked.end(),
        [](const auto& a,const auto& b){return a.first>b.first;});
    std::vector<MbRelease> result;
    for(auto& item:ranked) result.push_back(std::move(item.second));
    const bool switchedGroup=!fallbackGroupId.empty() &&
        (result.empty() || result.front().releaseGroupId!=fallbackGroupId);
    if(switchedGroup && !namedEdition) {
        result.erase(std::remove_if(result.begin(),result.end(),[&](const MbRelease& item){
            return item.releaseGroupId!=fallbackGroupId;
        }),result.end());
        logger_.Line(L"MusicBrainz: se eligió el grupo principal con más ediciones.");
    }
    // Search ranking may omit a release with rich scans. Browse every edition
    // in the best matching release group before deciding artwork coverage.
    const auto groupId=!fallbackGroupId.empty()?fallbackGroupId:
        (result.empty()?std::wstring{}:result.front().releaseGroupId);
    const auto groupArtistId=!fallbackArtistId.empty()?fallbackArtistId:
        (result.empty()?std::wstring{}:result.front().artistId);
    if((request.deepSearch || result.empty() || switchedGroup) && !groupId.empty()) {
        if(!stop_) {
            SetStatus(request.folder,Tr(L"MusicBrainz: consultando las ediciones del grupo principal"));
            const auto groupUrl=L"https://musicbrainz.org/ws/2/release/?release-group="+groupId+
                L"&inc=media&fmt=json&limit=100";
            if(const auto group=fetchUrl(groupUrl)) {
                    if(const auto* editions=group->Get("releases"); editions && editions->IsArray()) {
                        for(const auto& edition:editions->AsArray()) {
                            const auto id=GetFieldW(edition,"id");
                            const auto country=GetFieldW(edition,"country");
                            if(!MatchesArtworkRegion(country,request.config.artworkRegion,request.config.excludedArtworkRegion)) continue;
                            if(id.empty() || std::any_of(result.begin(),result.end(),
                                [&](const MbRelease& item){return item.releaseId==id;})) continue;
                            MbRelease candidate;
                            candidate.releaseId=id; candidate.releaseGroupId=groupId;
                            candidate.artistId=groupArtistId;
                            candidate.title=GetFieldW(edition,"title");
                            if(const auto* groupInfo=edition.Get("release-group"))
                                candidate.albumDate=GetFieldW(*groupInfo,"first-release-date");
                            candidate.country=country;
                            candidate.cd=ContainsCdFormat(edition);
                            if(const auto* art=edition.Get("cover-art-archive"))
                                if(const auto* available=art->Get("artwork")) candidate.hasCoverArt=available->Bool(true);
                            if(candidate.cd) result.insert(result.begin()+std::min<size_t>(12,result.size()),candidate);
                            else result.push_back(std::move(candidate));
                        }
                    }
            }
        }
    }
    if(request.needDisc || request.needBack || request.needTray || request.needBooklet)
        std::stable_partition(result.begin(),result.end(),[](const MbRelease& release){return release.cd;});
    if(namedEdition && result.size()>12) {
        // Keep an original edition with artwork within the quick search budget.
        const auto original=std::find_if(result.begin(),result.end(),[&](const MbRelease& item){
            return item.hasCoverArt && SearchKey(item.title)==baseKey;
        });
        if(original!=result.end() && original>=result.begin()+12)
            std::rotate(result.begin()+11,original,original+1);
    }
    if(soundtrack && !songKey.empty() && !stop_ && !interrupt_.load() &&
       (request.needFront || request.needBack || request.needDisc || request.galleryOnly)) {
        ranked.clear();
        const auto singles=fetch(L"release:\""+songTitle+L"\" AND "+artistQuery+L" AND format:CD"+regionFilter);
        if(singles) collect(singles->Get("releases"),true);
        for(auto& item:ranked) result.push_back(std::move(item.second));
    }
    for(auto& item:result) if(item.releaseGroupId==fallbackGroupId && item.albumDate.empty())
        item.albumDate=fallbackAlbumDate;
    logger_.Line(L"MusicBrainz: " + std::to_wstring(result.size()) + L" releases candidatos.");
    SetStatus(request.folder,L"MusicBrainz: "+std::to_wstring(result.size())+
        Tr(L" ediciones candidatas; revisando sus imágenes"));
    if(!result.empty() && (!reuseQuick || !networkFailure_.load())) {
        if(releaseCache_.size()>=48) releaseCache_.erase(releaseCache_.begin());
        releaseCache_[cacheKey]=result;
    }
    return result;
}

OnlineArtworkDownloader::RemoteCandidates OnlineArtworkDownloader::QueryCoverArtArchive(
    const MbRelease& release, const Request& request, const HttpClient& http) {
    RemoteCandidates out;
    if (release.releaseId.empty()) return out;
    {
        std::scoped_lock lock(caaCacheMutex_);
        if(const auto found=caaCache_.find(release.releaseId);found!=caaCache_.end()) return found->second;
    }
    const auto response = http.GetResponse(L"https://coverartarchive.org/release/" + release.releaseId,
                                           request.config.networkTimeoutMs,4*1024*1024);
    if(!response || response->status==429 || response->status>=500) networkFailure_.store(true);
    if(!response || response->status<200 || response->status>=300) return out;
    const auto parsed = json::Parse(response->body);
    if (!parsed) return out;
    const auto* images = parsed->Get("images");
    if (!images || !images->IsArray()) return out;

    out.bookletCandidates=CoverArtEndBooklets(*images);

    std::wstring backPlain,backPlainPreview;
    for (const auto& image : images->AsArray()) {
        const std::wstring url = CoverArtUrl(image,"image");
        if (url.empty()) continue;
        const bool frontFlag = image.Get("front") && image.Get("front")->Bool(false);
        const bool backFlag = image.Get("back") && image.Get("back")->Bool(false);
        const bool isFront=frontFlag || HasType(image,"Front");
        const bool isBack=backFlag || HasType(image,"Back");
        const bool linerBack=!isFront && !isBack && HasType(image,"Liner") &&
            !HasType(image,"Medium");
        const auto comment=OtherArtworkComment(image);
        const bool isDisc=HasType(image,"Medium") || comment==L"cd" || comment==L"disc" || comment==L"disco";
        const bool isTray=IsTrayArtwork(image);
        const auto preview=CoverArtPreview(image,isBack || linerBack || isTray);
        CoverArtCandidate option;
        option.url=url; option.preview=preview;
        if(const auto* id=image.Get("id");id && id->IsNumber())
            option.imageId=std::to_wstring(static_cast<long long>(id->Number()));
        option.linerBack=linerBack;
        option.hasSpine=HasType(image,"Spine");
        if(isFront) out.frontCandidates.push_back(option);
        if(isBack || linerBack) out.backCandidates.push_back(option);
        if(isDisc) out.discCandidates.push_back(option);
        if (out.front.empty() && isFront) {
            out.front = url;
            out.frontPreview=preview;
        }
        if (HasType(image, "Back") && HasType(image, "Spine")) {
            out.back=url;out.backPreview=preview;
        } else if (backPlain.empty() && (backFlag || HasType(image, "Back"))) {
            backPlain=url;backPlainPreview=preview;
        }
        if (out.disc.empty() && isDisc) out.disc = url;
        if (isTray) {
            if(out.tray.empty()) out.tray=url;
            out.trayCandidates.push_back(option);
        }
    }
    if (out.back.empty()) {out.back=backPlain;out.backPreview=backPlainPreview;}
    {
        std::scoped_lock lock(caaCacheMutex_);
        if(caaCache_.size()>=240) caaCache_.erase(caaCache_.begin());
        caaCache_[release.releaseId]=out;
    }
    return out;
}

std::filesystem::path OnlineArtworkDownloader::DestinationForUrl(const std::filesystem::path& folder,
                                                                  const std::wstring& configuredName,
                                                                  const std::wstring& url) {
    std::filesystem::path configured(configuredName);
    if (configured.has_extension()) return folder / configured;
    std::wstring ext = UrlExtension(url);
    if (ext.empty()) ext = L".jpg";
    return folder / (configuredName + ext);
}

bool OnlineArtworkDownloader::DownloadCandidate(const std::wstring& url,
                                                 const std::filesystem::path& folder,
                                                 const std::wstring& configuredName,
                                                 const ConfigSnapshot& config,
                                                 const HttpClient& http,
                                                 const wchar_t* kind,
                                                 const wchar_t* provider,
                                                 bool replaceExisting,
                                                 bool cropBooklet,
                                                 const std::filesystem::path& provisionalFront) {
    if (stop_ || url.empty()) return false;
    const auto local = ArtworkResolver().Resolve(folder, config);
    const std::wstring_view role(kind);
    const auto existing=role==L"FRONT"?local.front:role==L"BACK"?local.back:
        role==L"CD"?local.disc:role==L"BOOKLET"?local.booklet:local.tray;
    if(existing && !replaceExisting) return true;
    const auto destination=replaceExisting && existing?*existing:DestinationForUrl(folder,configuredName,url);
    std::error_code ec;
    if (!replaceExisting && std::filesystem::is_regular_file(destination, ec)) return true;
    SetStatus(folder,std::wstring(Tr(L"Descargando "))+Tr(kind)+Tr(L" desde ")+DisplayProvider(provider)+L"...");
    logger_.Line(std::wstring(L"Descargando ") + kind + L" desde " + provider + L" -> " + destination.filename().wstring());
    const auto cache=folder/L".miau-artwork";
    std::filesystem::create_directories(cache,ec);
    if(ec) return false;
    const auto staged=cache/(L"download-"+std::wstring(kind)+L".tmp");
    std::filesystem::remove(staged,ec);
    if(!http.Download(url,staged,config.networkTimeoutMs)) {
        logger_.Line(std::wstring(L"Falló descarga ") + kind + L" desde " + provider);
        return false;
    }
    const bool valid=[&] {
        Gdiplus::Bitmap image(staged.c_str());
        if(image.GetLastStatus()!=Gdiplus::Ok || !image.GetWidth() || !image.GetHeight()) return false;
        if(role==L"TRAY" && ContainsBarcode(image)) return false;
        if(cropBooklet && !ValidBookletShape(image.GetWidth(),image.GetHeight())) return false;
        if(role==L"FRONT" && !provisionalFront.empty()) {
            Gdiplus::Bitmap current(provisionalFront.c_str());
            if(current.GetLastStatus()==Gdiplus::Ok && current.GetWidth() && current.GetHeight()) {
                if(std::min(image.GetWidth(),image.GetHeight())<=std::min(current.GetWidth(),current.GetHeight()))
                    return false;
                const auto reference=FingerprintArtwork(current,false);
                return !reference.valid || ResemblesArtwork(CompareArtwork(reference,FingerprintArtwork(image,false)));
            }
        }
        return true;
    }();
    if(!valid) {
        DeleteFileW(staged.c_str());
        logger_.Line(std::wstring(L"Original rechazado para ")+kind+L": "+url);
        return false;
    }
    bool encodedByCrop=false;
    if(cropBooklet) {
        {
            Gdiplus::Bitmap source(staged.c_str());
            if(source.GetLastStatus()!=Gdiplus::Ok) {DeleteFileW(staged.c_str());return false;}
            encodedByCrop=ValidBookletShape(source.GetWidth(),source.GetHeight()) &&
                !NearSquareBooklet(source.GetWidth(),source.GetHeight());
        }
        if(!CropLeftBooklet(staged,destination)) {DeleteFileW(staged.c_str());return false;}
    }
    const auto sourceExtension=UrlExtension(url);
    if(!encodedByCrop && !sourceExtension.empty() &&
        Lower(destination.extension().wstring())!=sourceExtension) {
        const auto converted=staged.wstring()+L".converted";
        DeleteFileW(converted.c_str());
        bool saved=false;
        {
            Gdiplus::Bitmap bitmap(staged.c_str());
            if(bitmap.GetLastStatus()==Gdiplus::Ok) saved=SaveImage(bitmap,converted,destination);
        }
        if(!saved || !MoveFileExW(converted.c_str(),staged.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(converted.c_str());DeleteFileW(staged.c_str());return false;
        }
    }
    if(replaceExisting && existing) {
        const auto backup=cache/(L"previous-"+Lower(std::wstring(kind))+L".bak");
        if(!CopyFileW(existing->c_str(),backup.c_str(),FALSE) &&
            (GetLastError()!=ERROR_FILE_EXISTS || !CopyFileW(existing->c_str(),backup.c_str(),TRUE))) {
            DeleteFileW(staged.c_str());return false;
        }
    }
    SetStatus(folder,std::wstring(Tr(L"Guardando "))+Tr(kind)+L"...");
    const DWORD moveFlags=MOVEFILE_WRITE_THROUGH | (replaceExisting?MOVEFILE_REPLACE_EXISTING:0);
    bool published=false;
    for(int attempt=0;attempt<5 && !stop_;++attempt) {
        if(MoveFileExW(staged.c_str(),destination.c_str(),moveFlags)) {
            published=true;break;
        }
        const DWORD error=GetLastError();
        if(error!=ERROR_SHARING_VIOLATION && error!=ERROR_ACCESS_DENIED) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if(!published) { DeleteFileW(staged.c_str());return false; }
    if(role==L"BACK") {
        const auto color=EnsureAutomaticBackColorCorrection(destination);
        logger_.Line(color.success?L"[Back color] "+color.message:
            L"[Back color] Sin corrección: "+color.message);
    }
    SetResult(folder,std::wstring(Tr(L"Guardado "))+Tr(kind)+Tr(L" desde ")+DisplayProvider(provider));
    logger_.Line(std::wstring(L"Guardado ") + kind + L": " + destination.wstring());
    revision_.fetch_add(1);
    return true;
}

void OnlineArtworkDownloader::Process(const Request& input) {
    Request request=input;
    if(stop_) return;
    HttpClient selectionHttp(BuildUserAgent(request.config), &stop_, &interrupt_);
    if(request.musicBrainzPage) {
        const auto releases=FindMusicBrainzReleases(request,selectionHttp);
        if(!releases.empty()) {
            SaveMusicBrainzReference(request.folder,releases.front(),request);
            SetResult(request.folder,Tr(L"Álbum encontrado en MusicBrainz"));
        } else SetResult(request.folder,Tr(L"No se encontró la edición; abriendo búsqueda en MusicBrainz"));
        return;
    }
    if(request.previewOnly) {
        if(interrupt_.load()) return;
        FillGalleryPage(request,selectionHttp);
        return;
    }
    auto selections=request.selectedArtworks;
    if(!request.selectedArtwork.empty()) selections[PartIndex(request.galleryPart)]=request.selectedArtwork;
    if(std::any_of(selections.begin(),selections.end(),[](const auto& url){return !url.empty();})) {
        interrupt_.store(false);
        int saved=0,failed=0;
        bool selectedBackColorApplied=false;
        for(size_t partIndex=0;partIndex<selections.size() && !stop_ && !interrupt_.load();++partIndex) {
        if(selections[partIndex].empty()) continue;
        const auto part=static_cast<ArtworkPart>(partIndex);
        const auto& selected=selections[partIndex];
        const wchar_t* kind=ArtworkPartNames[PartIndex(part)];
        const bool fromFile=std::filesystem::path(selected).is_absolute();
        SetStatus(request.folder,std::wstring(fromFile?Tr(L"Importando "):Tr(L"Descargando "))+Tr(kind)+Tr(L" desde ")+
            (fromFile?Tr(L"archivo local"):IsCoveraliaImage(selected)?L"Coveralia":L"MusicBrainz / Cover Art Archive")+L"...");
        const auto cache=request.folder/L".miau-artwork";
        const auto staged=cache/(L"chosen-"+std::to_wstring(request.ticket)+L"-"+
            std::to_wstring(partIndex)+L".tmp");
        std::error_code ec;
        std::filesystem::create_directories(cache,ec);
        if(ec || !(fromFile?CopyFileW(selected.c_str(),staged.c_str(),FALSE)!=FALSE:
            selectionHttp.Download(selected,staged,request.config.networkTimeoutMs))) {
            logger_.Line(L"Artwork selection download failed; previous file preserved");
            ++failed; continue;
        }
        {
            Gdiplus::Bitmap check(staged.c_str());
            if(check.GetLastStatus()!=Gdiplus::Ok || !check.GetWidth() || !check.GetHeight()) {
                DeleteFileW(staged.c_str());
                logger_.Line(L"Artwork selection decode failed; previous file preserved");
                ++failed; continue;
            }
            if(part==ArtworkPart::Tray && ContainsBarcode(check)) {
                DeleteFileW(staged.c_str());
                logger_.Line(L"[Tray] Selected original rejected: barcode");
                ++failed; continue;
            }
        }
        const auto localSelected=ResolveLocal(request.folder,request.config);
        auto existing=ExistingArt(localSelected,part);
        // An embedded Front is extracted to a process cache; never replace it.
        if(existing && existing->parent_path()!=request.folder) existing.reset();
        const auto destination=existing?*existing:DestinationForUrl(request.folder,ConfiguredName(request.config,part),selected);
        if(part==ArtworkPart::Booklet && !CropLeftBooklet(staged,destination)) {
            DeleteFileW(staged.c_str());
            logger_.Line(L"[Booklet] Manual original could not be cropped");
            ++failed; continue;
        }
        if(part==ArtworkPart::Disc && request.discCrop.enabled &&
            !CropDiscScan(staged,destination,request.discCrop)) {
            DeleteFileW(staged.c_str());
            logger_.Line(L"[Disc] Manual crop failed");
            ++failed; continue;
        }
        // Only an explicit gallery selection may replace this one piece.
        if(existing) {
            const auto backup=cache/(L"previous-"+Lower(std::wstring(kind))+L".bak");
            if(!CopyFileW(existing->c_str(),backup.c_str(),FALSE) &&
                (GetLastError()!=ERROR_FILE_EXISTS || !CopyFileW(existing->c_str(),backup.c_str(),TRUE))) {
                DeleteFileW(staged.c_str()); logger_.Line(L"Artwork backup failed"); ++failed; continue;
            }
        }
        bool published=false;
        DWORD publishError=0;
        for(int attempt=0;attempt<5 && !stop_;++attempt) {
            if(MoveFileExW(staged.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
                published=true; break;
            }
            publishError=GetLastError();
            if(publishError!=ERROR_SHARING_VIOLATION && publishError!=ERROR_ACCESS_DENIED) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if(published) {
            WritePrivateProfileStringW(L"Gallery",L"Selected",selected.c_str(),(cache/GalleryFile(part)).c_str());
            SetManualDeletion(request.folder,part,false);
            // A hand-picked Front beats the automatic iTunes cover (see Visualization).
            WritePrivateProfileStringW(L"Manual",ManualDeletionKey(part),L"1",ManualDeletionFile(request.folder).c_str());
            if(part==ArtworkPart::Back) {
                const auto color=EnsureAutomaticBackColorCorrection(destination);
                selectedBackColorApplied=color.success;
                logger_.Line(color.success?L"[Back color] "+color.message:
                    L"[Back color] Sin corrección: "+color.message);
            }
            revision_.fetch_add(1);
            ++saved;
            logger_.Line(std::wstring(kind)+L" selected: "+destination.wstring());
        } else { DeleteFileW(staged.c_str()); ++failed; logger_.Line(L"Artwork publish failed error="+std::to_wstring(publishError)+L" destination="+destination.wstring()); }
        }
        if(selectedBackColorApplied) SetResult(request.folder,Tr(L"Corrección de color al Back aplicada"));
        else SetResult(request.folder,std::wstring(Tr(L"Arte seleccionado guardado: "))+
            std::to_wstring(saved)+(failed?std::wstring(Tr(L"; fallaron "))+std::to_wstring(failed):L""));
        return;
    }
    auto local=ResolveLocal(request.folder,request.config);
    if(!local.front && !request.refreshArtwork &&
        (request.needFront || request.galleryOnly) &&
        !ManuallyDeleted(request.folder,ArtworkPart::Front)) ExtractEmbeddedFront(request);
    local=ResolveLocal(request.folder,request.config);
    request.needFront=!request.refreshArtwork && !local.front && request.needFront;
    request.needBack=request.refreshArtwork || (!local.back && request.needBack);
    request.needDisc=request.refreshArtwork || (!local.disc && request.needDisc);
    request.needBooklet=request.refreshArtwork || request.galleryOnly ||
        (!local.booklet && request.needBooklet);
    request.needTray=request.refreshArtwork || (!local.tray && request.needTray);
    if(request.galleryOnly) {
        request.needFront=request.galleryPart==ArtworkPart::Front;
        request.needBack=request.galleryPart==ArtworkPart::Back;
        request.needDisc=request.galleryPart==ArtworkPart::Disc;
        request.needBooklet=request.galleryPart==ArtworkPart::Booklet;
        request.needTray=request.galleryPart==ArtworkPart::Tray;
    }
    if(!request.config.onlineEnabled || (!request.needFront && !request.needBack && !request.needDisc && !request.needBooklet && !request.needTray)) {
        logger_.Line(L"Artwork local/embedded complete or online disabled; no network");
        return;
    }
    logger_.Line(std::wstring(request.refreshArtwork?L"Artwork refresh: ":L"Artwork online: faltan imágenes en ")+
        request.folder.wstring()+L" region="+
        (request.config.artworkRegion.empty()?L"todas":request.config.artworkRegion)+
        L" excluir="+(request.config.excludedArtworkRegion.empty()?L"ninguna":request.config.excludedArtworkRegion));
    if (stop_) return;
    HttpClient http(BuildUserAgent(request.config), &stop_, &interrupt_);
    std::vector<MbRelease> releases;
    if(interrupt_.load()) return;
    if(request.galleryOnly) {
        request.needFront=request.galleryPart==ArtworkPart::Front;
        request.needBack=request.galleryPart==ArtworkPart::Back;
        request.needDisc=request.galleryPart==ArtworkPart::Disc;
        request.needBooklet=request.galleryPart==ArtworkPart::Booklet;
        request.needTray=request.galleryPart==ArtworkPart::Tray;
    }
    if(request.config.useMusicBrainz && releases.empty())
        releases=FindMusicBrainzReleases(request,http);
    const bool mbFound=!releases.empty();
    MbRelease mb;
    if (mbFound) {
        mb = releases.front();
        SaveMusicBrainzReference(request.folder,mb,request);
    }
    else logger_.Line(L"Artwork online: MusicBrainz no encontró una edición.");

    RemoteCandidates caa;
    std::vector<CoverArtCandidate> allBooklets;
    std::vector<CoverArtCandidate> allTrays;
    std::vector<CoverArtCandidate> allExterior;
    std::wstring selectedBooklet,selectedTray,mainFrontPreview;
    std::wstring preferredBack;
    int preferredBackRank=-1;
    const wchar_t* selectedBookletProvider=L"Cover Art Archive";
    int bookletRank=0,trayRank=0;
    ArtworkFingerprint localBackFingerprint;
    if(request.needTray && !request.galleryOnly && local.back) {
        Gdiplus::Bitmap localBack(local.back->c_str());
        localBackFingerprint=FingerprintArtwork(localBack,false);
    }
    std::vector<BookletOption> readyGallery;
    std::set<std::wstring> previewedUrls;
    const auto galleryCache=request.folder/L".miau-artwork";
    const auto galleryIni=galleryCache/GalleryFile(request.galleryPart);
    if(request.galleryOnly && (request.extensionLevel>0 || request.appendGallery) &&
       GalleryRegionMatches(galleryIni,request.config.artworkRegion,request.config.excludedArtworkRegion)) {
        const auto previous=Options(request.galleryPart,request.folder,
            request.config.artworkRegion,request.config.excludedArtworkRegion);
        for(const auto& option:previous) {
            const bool hasThumbnail=std::filesystem::is_regular_file(option.thumbnail);
            bool hasBarcode=false;
            if(hasThumbnail && request.galleryPart==ArtworkPart::Tray) {
                Gdiplus::Bitmap image(option.thumbnail.c_str());
                hasBarcode=ContainsBarcode(image);
            }
            if(hasThumbnail && !hasBarcode) {
                readyGallery.push_back(option);
                continue;
            }
            const auto stem=option.thumbnail.stem().wstring();
            const auto prefix=std::wstring(GalleryPrefix(request.galleryPart));
            const auto storedIndex=stem.starts_with(prefix)?stem.substr(prefix.size()):L"";
            if(!storedIndex.empty()) WritePrivateProfileStringW(L"Gallery",
                (L"Invalid"+storedIndex).c_str(),hasBarcode?L"2":L"1",galleryIni.c_str());
        }
        if(readyGallery.size()!=previous.size()) {
            std::scoped_lock lock(mutex_);
            galleries_[PartIndex(request.galleryPart)][request.folder]=readyGallery;
            revision_.fetch_add(1);
        }
        for(const auto& option:readyGallery) if(!option.url.empty()) previewedUrls.insert(option.url);
        logger_.Line(L"Artwork extend: preserving "+std::to_wstring(readyGallery.size())+L" existing candidates");
    }
    const size_t galleryStartCount=readyGallery.size();
    std::set<std::wstring> barcodeBackUrls;
    if(request.galleryPart==ArtworkPart::Back) for(const auto& option:readyGallery) {
        if(!std::filesystem::exists(option.thumbnail)) continue;
        Gdiplus::Bitmap image(option.thumbnail.c_str());
        if(ContainsBarcode(image)) barcodeBackUrls.insert(option.url);
    }
    size_t nextGalleryIndex=readyGallery.empty()?0:
        std::max(readyGallery.size(),size_t(GetPrivateProfileIntW(L"Gallery",L"Count",0,galleryIni.c_str())));
    std::map<std::wstring,bool> trayBarcodeCache;
    auto trayHasBarcode=[&](const CoverArtCandidate& candidate) {
        const auto& preview=candidate.preview.empty()?candidate.url:candidate.preview;
        if(auto it=trayBarcodeCache.find(preview);it!=trayBarcodeCache.end()) return it->second;
        const auto image=Thumbnail(preview,request,http);
        const bool found=image && ContainsBarcode(*image);
        trayBarcodeCache.emplace(preview,found);
        if(found) logger_.Line(L"[Tray] Candidate rejected: barcode in "+preview);
        return found;
    };
    auto publishReadyPreviews=[&](const std::vector<CoverArtCandidate>& candidates) {
        if(!request.galleryOnly) return;
        std::error_code ec;
        std::filesystem::create_directories(galleryCache,ec);
        if(ec) return;
        for(const auto& candidate:candidates) {
            if(stop_ || interrupt_.load() || readyGallery.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
            if(!previewedUrls.insert(candidate.url).second) continue;
            const auto index=nextGalleryIndex;
            SetStatus(request.folder,std::wstring(Tr(L"Preparando miniatura "))+std::to_wstring(readyGallery.size()+1)+
                std::wstring(Tr(L" de "))+Tr(ArtworkPartNames[PartIndex(request.galleryPart)])+
                L" ("+std::to_wstring(candidates.size())+Tr(L" candidatas)"));
            const auto thumb=galleryCache/(std::wstring(GalleryPrefix(request.galleryPart))+
                std::to_wstring(index)+L".jpg");
            const auto preview=candidate.preview.empty()?candidate.url:candidate.preview;
            const auto staged=galleryCache/(L"preview-stream-"+std::to_wstring(request.ticket)+
                L"-"+std::to_wstring(index)+L".tmp");
            const auto image=Thumbnail(preview,request,http);
            const bool preferredBack=request.galleryPart==ArtworkPart::Back && image && ContainsBarcode(*image);
            if(request.galleryPart==ArtworkPart::Tray && image && ContainsBarcode(*image)) {
                logger_.Line(L"[Tray] Gallery candidate rejected: barcode in "+preview);
                continue;
            }
            if(!image || !SaveImage(*image,staged,thumb) ||
               !MoveFileExW(staged.c_str(),thumb.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(staged.c_str());
                continue;
            }
            if(readyGallery.empty()) {
                WritePrivateProfileStringW(L"Gallery",L"Region",request.config.artworkRegion.c_str(),galleryIni.c_str());
                WritePrivateProfileStringW(L"Gallery",L"ExcludeRegion",request.config.excludedArtworkRegion.c_str(),galleryIni.c_str());
            }
            BookletOption option{candidate.url,thumb,preview,
                candidate.label+(candidate.alsoFront?L" - Similar a portada":L"")};
            const auto suffix=std::to_wstring(index);
            WritePrivateProfileStringW(L"Gallery",(L"Url"+suffix).c_str(),option.url.c_str(),galleryIni.c_str());
            WritePrivateProfileStringW(L"Gallery",(L"Preview"+suffix).c_str(),option.previewUrl.c_str(),galleryIni.c_str());
            WritePrivateProfileStringW(L"Gallery",(L"Label"+suffix).c_str(),option.label.c_str(),galleryIni.c_str());
            WritePrivateProfileStringW(L"Gallery",(L"Invalid"+suffix).c_str(),nullptr,galleryIni.c_str());
            if(preferredBack) barcodeBackUrls.insert(option.url);
            const auto insertAt=preferredBack?std::find_if(readyGallery.begin(),readyGallery.end(),
                [&](const BookletOption& saved){return !barcodeBackUrls.contains(saved.url);}):readyGallery.end();
            readyGallery.insert(insertAt,std::move(option));
            ++nextGalleryIndex;
            WritePrivateProfileStringW(L"Gallery",L"Count",std::to_wstring(nextGalleryIndex).c_str(),galleryIni.c_str());
            {
                std::scoped_lock lock(mutex_);
                galleries_[PartIndex(request.galleryPart)][request.folder]=readyGallery;
            }
            revision_.fetch_add(1);
        }
    };

    bool frontDone = !request.needFront;
    bool backDone = !request.needBack;
    bool discDone = !request.needDisc;
    bool bookletDone = !request.needBooklet;
    bool trayDone = !request.needTray;
    std::array<std::wstring,5> downloadedSources{};
    std::array<std::set<std::wstring>,5> attemptedUrls;
    std::array<std::multimap<int,std::wstring,std::greater<int>>,5> alternatives;
    auto downloadFrom=[&](ArtworkPart part,const std::wstring& url,const wchar_t* provider,
        bool replace=false,bool crop=false) {
        constexpr const wchar_t* kinds[]{L"FRONT",L"BACK",L"CD",L"TRAY",L"BOOKLET"};
        const auto index=PartIndex(part);
        if(url.empty() || stop_ || interrupt_.load() || !attemptedUrls[index].insert(url).second) return false;
        const bool saved=DownloadCandidate(url,request.folder,ConfiguredName(request.config,part),
            request.config,http,kinds[index],provider,replace,crop,
            part==ArtworkPart::Front?request.track.systemFront:std::filesystem::path{});
        if(saved) {
            downloadedSources[index]=DisplayProvider(provider);
            SetManualDeletion(request.folder,part,false);
        }
        return saved;
    };
    auto tryAlternatives=[&](ArtworkPart part,bool& done,const std::wstring& preferred,const wchar_t* provider) {
        if(done) return;
        const bool crop=part==ArtworkPart::Booklet;
        done=downloadFrom(part,preferred,provider,request.refreshArtwork,crop);
        for(const auto& option:alternatives[PartIndex(part)]) {
            if(done || stop_ || interrupt_.load()) break;
            done=downloadFrom(part,option.second,provider,request.refreshArtwork,crop);
        }
    };
    auto finishDownloads=[&] {
        tryAlternatives(ArtworkPart::Tray,trayDone,selectedTray,L"Cover Art Archive");
        tryAlternatives(ArtworkPart::Disc,discDone,caa.disc,L"Cover Art Archive (Medium)");
        tryAlternatives(ArtworkPart::Back,backDone,preferredBack.empty()?caa.back:preferredBack,L"Cover Art Archive");
        tryAlternatives(ArtworkPart::Booklet,bookletDone,selectedBooklet,selectedBookletProvider);
    };
    if(mbFound && (request.needFront || request.needBack || request.needDisc || request.needBooklet || request.needTray)) {
        int bestCoverage=-1;
        const size_t limit=std::min(releases.size(),request.deepSearch || request.galleryOnly?
            ArtworkSearchConfig::maxReleasesToInspect:size_t(12));
        std::atomic<bool> stopMetadata{false};
        HttpClient metadataHttp(BuildUserAgent(request.config),&stopMetadata,&interrupt_);
        std::vector<std::future<RemoteCandidates>> metadata(limit);
        size_t nextMetadata=0,activeMetadata=0;
        auto prefetchMetadata=[&] {
            while(nextMetadata<limit && activeMetadata<ArtworkSearchConfig::maxParallelMetadataRequests && !interrupt_.load()) {
                const size_t index=nextMetadata++;
                if(!releases[index].hasCoverArt) continue;
                metadata[index]=std::async(std::launch::async,[&,index] {
                    return QueryCoverArtArchive(releases[index],request,metadataHttp);
                });
                ++activeMetadata;
            }
        };
        prefetchMetadata();
        const size_t artEditions=std::count_if(releases.begin(),releases.begin()+limit,
            [](const MbRelease& release){return release.hasCoverArt;});
        size_t checkedEditions=0;
        for(size_t i=0;i<limit && !stop_ && !interrupt_.load();++i) {
            if(!releases[i].hasCoverArt) continue;
            SetStatus(request.folder,std::wstring(Tr(L"Cover Art Archive: edición "))+
                std::to_wstring(++checkedEditions)+L"/"+std::to_wstring(artEditions)+
                std::wstring(Tr(L"; buscando "))+(request.galleryOnly?
                    std::wstring(Tr(ArtworkPartNames[PartIndex(request.galleryPart)])):Tr(L"arte faltante")));
            auto candidate=metadata[i].get();
            --activeMetadata;
            prefetchMetadata();
            if(!request.galleryOnly && !frontDone) {
                for(const auto& item:candidate.frontCandidates) {
                    frontDone=downloadFrom(ArtworkPart::Front,item.url,L"Cover Art Archive");
                    if(frontDone || stop_ || interrupt_.load()) break;
                }
            }
            if(request.needDisc) {
                std::erase_if(candidate.discCandidates,[&](const CoverArtCandidate& item) {
                    const auto [w,h]=ProbeSize(item.preview,request,http);
                    return !NearSquareBooklet(w,h);
                });
                candidate.disc=candidate.discCandidates.empty()?L"":candidate.discCandidates.front().url;
            }
            if(!request.galleryOnly && !discDone) for(const auto& item:candidate.discCandidates)
                alternatives[PartIndex(ArtworkPart::Disc)].emplace(0,item.url);
            if(request.needBack) {
                std::erase_if(candidate.backCandidates,[&](const CoverArtCandidate& item) {
                    if(!item.linerBack) return false;
                    const auto image=Thumbnail(item.preview.empty()?item.url:item.preview,request,http);
                    if(!image || !ValidTrayAspect(image->GetWidth(),image->GetHeight())) return true;
                    const double ratio=double(image->GetWidth())/image->GetHeight();
                    // A jewel-case insert with both spines is about 150 x 118 mm.
                    return (ratio<1.22 || ratio>1.33) && !item.hasSpine && !ContainsBarcode(*image);
                });
                if(candidate.back.empty() && !candidate.backCandidates.empty()) {
                    const auto& back=candidate.backCandidates.front();
                    candidate.back=back.url;
                    candidate.backPreview=back.preview.empty()?back.url:back.preview;
                }
            }
            logger_.Line(L"[Artwork] Release: "+releases[i].releaseId+
                L" booklet="+std::to_wstring(candidate.bookletCandidates.size())+
                L" tray/back="+std::to_wstring(candidate.trayCandidates.size()));
        const auto releaseLabel=L"CAA / MusicBrainz · Release "+releases[i].releaseId.substr(0,8)+
                (releases[i].country.empty()?L"":L" ("+releases[i].country+L")");
            if(request.galleryOnly && request.galleryPart!=ArtworkPart::Tray &&
               request.galleryPart!=ArtworkPart::Booklet) {
                const auto& source=request.galleryPart==ArtworkPart::Front?candidate.frontCandidates:
                    request.galleryPart==ArtworkPart::Back?candidate.backCandidates:candidate.discCandidates;
                for(auto item:source) {
                    if(allExterior.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
                    item.label=releaseLabel;
                    if(std::none_of(allExterior.begin(),allExterior.end(),
                        [&](const auto& saved){return saved.url==item.url;})) allExterior.push_back(std::move(item));
                }
            }
            if(request.needBooklet) for(auto item:candidate.bookletCandidates) {
                if(allBooklets.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
                item.label=releaseLabel+(item.first?L" - FIRST":L" - LAST");
                if(std::none_of(allBooklets.begin(),allBooklets.end(),
                    [&](const auto& saved){return saved.url==item.url;})) allBooklets.push_back(std::move(item));
            }
            if(!trayDone) for(auto item:candidate.trayCandidates) {
                if(allTrays.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
                const bool barcode=trayHasBarcode(item);
                const auto [w,h]=ProbeSize(item.preview.empty()?item.url:item.preview,request,http);
                if(!AutomaticTrayEligible(w,h,barcode)) {
                    logger_.Line(L"[Tray] Candidate rejected: invalid aspect or barcode id="+item.imageId+
                        L" ratio="+(h?std::to_wstring(double(w)/h):L"unknown"));
                    continue;
                }
                item.label=releaseLabel+L" - Tray";
                if(std::none_of(allTrays.begin(),allTrays.end(),
                    [&](const auto& saved){return saved.url==item.url;})) {
                    if(!request.galleryOnly && !trayDone) alternatives[PartIndex(ArtworkPart::Tray)].emplace(0,item.url);
                    allTrays.push_back(std::move(item));
                }
            }
            if(mainFrontPreview.empty() && !candidate.frontPreview.empty()) mainFrontPreview=candidate.frontPreview;
            if(!backDone && !request.galleryOnly) for(const auto& item:candidate.backCandidates) {
                const auto& preview=item.preview.empty()?item.url:item.preview;
                const auto image=Thumbnail(preview,request,http);
                const bool barcode=image && ContainsBarcode(*image);
                const bool validAspect=image && ValidTrayAspect(image->GetWidth(),image->GetHeight());
                const int rank=AutomaticBackRank(validAspect,barcode || (item.linerBack && item.hasSpine));
                alternatives[PartIndex(ArtworkPart::Back)].emplace(rank,item.url);
                logger_.Line(L"[Back] id="+item.imageId+L" ratio="+
                    (image && image->GetHeight()?std::to_wstring(double(image->GetWidth())/image->GetHeight()):L"unknown")+
                    L" barcode="+(barcode?L"yes":L"no")+L" rank="+std::to_wstring(rank));
                if(preferredBack.empty() || rank>preferredBackRank) {
                    preferredBack=item.url;
                    preferredBackRank=rank;
                }
            }
            if(!trayDone && trayRank<3 && !request.galleryOnly) {
                ArtworkFingerprint backReference=localBackFingerprint;
                if(!backReference.valid && !candidate.backPreview.empty())
                    backReference=Fingerprint(candidate.backPreview,false,request,http);
                size_t comparedTrays=0;
                for(const auto& item:candidate.trayCandidates) {
                    SetStatus(request.folder,std::wstring(Tr(L"Comparando TRAY con la trasera: "))+
                        std::to_wstring(++comparedTrays)+L"/"+
                        std::to_wstring(candidate.trayCandidates.size()));
                    const auto [w,h]=ProbeSize(item.preview,request,http);
                    if(trayHasBarcode(item)) continue;
                    logger_.Line(L"[Tray] id="+item.imageId+L" ratio="+
                        (h?std::to_wstring(double(w)/h):L"unknown"));
                    if(!ValidTrayAspect(w,h)) continue;
                    const auto trayFingerprint=Fingerprint(item.preview,false,request,http);
                    const auto comparison=CompareArtwork(backReference,trayFingerprint);
                    const int rank=!backReference.valid || !trayFingerprint.valid?2:
                        ResemblesArtwork(comparison)?1:3;
                    logger_.Line(L"[Tray] back comparison id="+item.imageId+
                        L" rank="+std::to_wstring(rank)+L" pHash="+
                        std::to_wstring(comparison.hashDistance));
                    if(rank>trayRank) {
                        selectedTray=item.url;
                        trayRank=rank;
                        logger_.Line(L"[Tray] Preferred release="+releases[i].releaseId+L" id="+item.imageId);
                    }
                    if(trayRank==3) break;
                }
            }
            if(!bookletDone && !request.galleryOnly) {
                struct ShapeChoice { CoverArtCandidate item; bool square; };
                std::vector<ShapeChoice> choices;
                for(const auto& item:candidate.bookletCandidates) {
                    const auto [w,h]=ProbeSize(item.preview,request,http);
                    if(ValidBookletShape(w,h)) choices.push_back({item,NearSquareBooklet(w,h)});
                }
                std::stable_sort(choices.begin(),choices.end(),
                    [](const auto& a,const auto& b){return a.square>b.square;});
                ArtworkFingerprint front;
                const auto reference=!candidate.frontPreview.empty()?candidate.frontPreview:mainFrontPreview;
                if(!reference.empty()) front=Fingerprint(reference,false,request,http);
                if(!front.valid && local.front) {
                    Gdiplus::Bitmap localFront(local.front->c_str());
                    front=FingerprintArtwork(localFront,false);
                }
                size_t comparedBooklets=0;
                for(const auto& choice:choices) {
                    SetStatus(request.folder,std::wstring(Tr(L"Comprobando BOOKLET y portada: "))+
                        std::to_wstring(++comparedBooklets)+L"/"+
                        std::to_wstring(choices.size()));
                    const auto booklet=Fingerprint(choice.item.preview,true,request,http);
                    if(!booklet.valid) continue;
                    const auto comparison=CompareArtwork(front,booklet);
                    const bool wide=!choice.square;
                    ArtworkComparison rightComparison;
                    if(wide && front.valid)
                        rightComparison=CompareArtwork(front,
                            Fingerprint(choice.item.preview,true,request,http,true));
                    int rank=BookletSelectionRank(choice.item.alsoFront,wide,
                        comparison,rightComparison);
                    const bool coverOnRight=rank>=2;
                    if(rank && choice.item.insidePage && choice.square && front.valid &&
                       comparison.final==ArtworkSimilarity::Different) rank=3;
                    logger_.Line(L"[Booklet] "+choice.item.imageId+
                        (choice.square?L" square":L" double-page/crop-left")+
                        L" pHash="+std::to_wstring(comparison.hashDistance)+
                        L" normalized="+std::to_wstring(comparison.normalizedError)+
                        (wide?L" right-pHash="+std::to_wstring(rightComparison.hashDistance):L"")+
                        (comparison.final==ArtworkSimilarity::Same?L" SAME":
                         comparison.final==ArtworkSimilarity::Similar?L" SIMILAR/NO FRONT":L" DIFFERENT"));
                    if(!rank) {
                        for(auto& saved:allBooklets) if(saved.url==choice.item.url) {
                            saved.label+=L" - Similar a portada";
                            break;
                        }
                        continue;
                    }
                    alternatives[PartIndex(ArtworkPart::Booklet)].emplace(rank,choice.item.url);
                    if(coverOnRight) for(auto& saved:allBooklets) if(saved.url==choice.item.url) {
                        saved.alsoFront=false;
                        saved.label+=L" - portada a la derecha, usar izquierda";
                        break;
                    }
                    if(rank>bookletRank) {
                        selectedBooklet=choice.item.url;
                        bookletRank=rank;
                        logger_.Line(L"[Booklet] Selected release="+releases[i].releaseId+
                            L" id="+choice.item.imageId+
                            (coverOnRight?L" preferred right-cover spread":L" fallback"));
                    }
                }
            }
            const int coverage=EditionCoverageScore(
                false,request.needBack,request.needDisc,
                false,false,!candidate.front.empty(),!candidate.back.empty(),!candidate.disc.empty(),false,false);
            if(coverage>bestCoverage) {
                caa=candidate;
                mb=releases[i];
                bestCoverage=coverage;
            }
            if(request.galleryOnly) {
                publishReadyPreviews(request.galleryPart==ArtworkPart::Tray?allTrays:
                    request.galleryPart==ArtworkPart::Booklet?allBooklets:allExterior);
                if(readyGallery.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
            } else if(request.automaticSearch) {
                // Save strong matches now. Keep the weaker options for the end of the pass.
                if(trayRank==3) tryAlternatives(ArtworkPart::Tray,trayDone,selectedTray,L"Cover Art Archive");
                tryAlternatives(ArtworkPart::Disc,discDone,caa.disc,L"Cover Art Archive (Medium)");
                if(preferredBackRank>=6) tryAlternatives(ArtworkPart::Back,backDone,preferredBack,L"Cover Art Archive");
                if(bookletRank==3) tryAlternatives(ArtworkPart::Booklet,bookletDone,selectedBooklet,selectedBookletProvider);
                if(frontDone && backDone && discDone && trayDone && bookletDone) break;
            } else if(frontDone && (!request.needBooklet || bookletRank==3) &&
                      (!request.needTray || trayRank==3) &&
                      (!request.needBack || preferredBackRank>=6)) {
                const int exteriorWanted=int(request.needBack)+int(request.needDisc);
                if(bestCoverage>=exteriorWanted) {
                    finishDownloads();
                    if(backDone && discDone && trayDone && bookletDone) break;
                }
            }
        }
        if(request.needBack && !preferredBack.empty()) caa.back=preferredBack;
        stopMetadata=true; // Cancel prefetched requests after selection or user cancellation.
        if(interrupt_.load()) return;
        logger_.Line(L"[Artwork] Independent selection booklet="+
            std::wstring(selectedBooklet.empty()?L"none":L"found")+L" tray="+
            std::wstring(selectedTray.empty()?L"none":L"found"));
    }
    if(mbFound) SaveMusicBrainzReference(request.folder,mb,request);

    const auto cache=request.folder/L".miau-artwork";
    auto saveGallery=[&](ArtworkPart part,const auto& candidates) {
        std::vector<BookletOption> choices;
        std::error_code ec; std::filesystem::create_directories(cache,ec);
        const auto ini=cache/GalleryFile(part);
        for(const auto& candidate:candidates) {
            if(stop_ || choices.size()>=ArtworkSearchConfig::maxGalleryCandidates) break;
            const auto thumb=cache/(std::wstring(GalleryPrefix(part))+std::to_wstring(choices.size())+L".jpg");
            const auto index=choices.size();
            wchar_t oldUrl[4096]{};
            const auto urlKey=L"Url"+std::to_wstring(index);
            GetPrivateProfileStringW(L"Gallery",urlKey.c_str(),L"",oldUrl,4096,ini.c_str());
            if(candidate.url!=oldUrl) {
                DeleteFileW(thumb.c_str());
                WritePrivateProfileStringW(L"Gallery",(L"Invalid"+std::to_wstring(index)).c_str(),nullptr,ini.c_str());
            }
            choices.push_back({candidate.url,thumb,candidate.preview.empty()?candidate.url:candidate.preview,
                candidate.label+(candidate.alsoFront?L" - Similar a portada":L"")});
        }
        WritePrivateProfileStringW(L"Gallery",L"Count",std::to_wstring(choices.size()).c_str(),ini.c_str());
        WritePrivateProfileStringW(L"Gallery",L"Region",request.config.artworkRegion.c_str(),ini.c_str());
        WritePrivateProfileStringW(L"Gallery",L"ExcludeRegion",request.config.excludedArtworkRegion.c_str(),ini.c_str());
        for(size_t i=0;i<choices.size();++i) {
            WritePrivateProfileStringW(L"Gallery",(L"Url"+std::to_wstring(i)).c_str(),choices[i].url.c_str(),ini.c_str());
            WritePrivateProfileStringW(L"Gallery",(L"Preview"+std::to_wstring(i)).c_str(),choices[i].previewUrl.c_str(),ini.c_str());
            WritePrivateProfileStringW(L"Gallery",(L"Label"+std::to_wstring(i)).c_str(),choices[i].label.c_str(),ini.c_str());
        }
        { std::scoped_lock lock(mutex_); galleries_[PartIndex(part)][request.folder]=choices; }
        return choices;
    };
    const bool allowCoveralia=request.config.useCoveralia &&
        (!request.config.useMusicBrainz || !request.searchTerms.album.empty() || PinnedMusicBrainzPage(request.folder).empty());
    if(!request.galleryOnly) {
        // Try confident matches first. A failed download also needs a fallback.
        if(preferredBackRank>=6) tryAlternatives(ArtworkPart::Back,backDone,preferredBack,L"Cover Art Archive");
        if(trayRank==3) tryAlternatives(ArtworkPart::Tray,trayDone,selectedTray,L"Cover Art Archive");
        if(bookletRank==3) tryAlternatives(ArtworkPart::Booklet,bookletDone,selectedBooklet,selectedBookletProvider);
        tryAlternatives(ArtworkPart::Disc,discDone,caa.disc,L"Cover Art Archive");
    }
    std::array<bool,5> missing{!frontDone,!backDone,!discDone,!trayDone,!bookletDone};
    if(request.galleryOnly && readyGallery.size()>galleryStartCount) missing.fill(false);
    if(allowCoveralia && !stop_ && !interrupt_.load() &&
       std::any_of(missing.begin(),missing.end(),[](bool needed){return needed;})) {
        SetStatus(request.folder,Tr(L"Buscando arte en Coveralia..."));
        auto artist=Trim(request.searchTerms.artist.empty()?request.track.artist:request.searchTerms.artist);
        auto album=Trim(request.searchTerms.album.empty()?request.track.album:request.searchTerms.album);
        if(request.searchTerms.artist.empty()) artist=Trim(artist.substr(0,artist.find(L';')));
        if(artist.empty()) artist=request.folder.parent_path().filename().wstring();
        if(album.empty()) album=request.folder.filename().wstring();
        const auto scans=FindCoveraliaArtwork(http,request.config.networkTimeoutMs,artist,album,missing);
        bool* done[]{&frontDone,&backDone,&discDone,&trayDone,&bookletDone};
        for(size_t i=0;i<scans.size() && !stop_ && !interrupt_.load();++i) {
            if(scans[i].empty()) continue;
            const auto part=static_cast<ArtworkPart>(i);
            const auto image=Thumbnail(scans[i],request,http);
            if(!image) continue;
            const auto w=image->GetWidth(),h=image->GetHeight();
            if((part==ArtworkPart::Front || part==ArtworkPart::Disc) && !NearSquareBooklet(w,h)) continue;
            if(part==ArtworkPart::Back && !ValidTrayAspect(w,h)) continue;
            if(part==ArtworkPart::Tray && !AutomaticTrayEligible(w,h,ContainsBarcode(*image))) continue;
            if(part==ArtworkPart::Booklet && !ValidBookletShape(w,h)) continue;
            if(part==ArtworkPart::Tray || part==ArtworkPart::Booklet) {
                const bool booklet=part==ArtworkPart::Booklet;
                const auto current=ResolveLocal(request.folder,request.config);
                const auto& reference=booklet?current.front:current.back;
                if(reference) {
                    Gdiplus::Bitmap original(reference->c_str());
                    const auto comparison=CompareArtwork(FingerprintArtwork(original,false),
                        Fingerprint(scans[i],booklet,request,http));
                    if(ResemblesArtwork(comparison)) continue;
                }
            }
            if(request.galleryOnly) {
                CoverArtCandidate item;
                item.url=item.preview=scans[i];
                item.label=L"Coveralia";
                publishReadyPreviews({item});
            } else {
                *done[i]=downloadFrom(part,scans[i],L"Coveralia",false,part==ArtworkPart::Booklet);
            }
        }
    }
    std::vector<BookletOption> bookletChoices,trayChoices;
    if(request.galleryOnly) {
        if(interrupt_.load()) return;
        WritePrivateProfileStringW(L"Gallery",L"ExtensionLevel",
            std::to_wstring(request.extensionLevel).c_str(),galleryIni.c_str());
        const auto visibleOptions=Options(request.galleryPart,request.folder,
            request.config.artworkRegion,request.config.excludedArtworkRegion);
        const bool hasChoices=std::any_of(visibleOptions.begin(),visibleOptions.end(),
            [](const BookletOption& option){return std::filesystem::is_regular_file(option.thumbnail);});
        const auto provider=!request.config.useMusicBrainz?L"Coveralia":allowCoveralia?Tr(L"MusicBrainz o Coveralia"):L"MusicBrainz";
        const auto result=!hasChoices?std::wstring(Tr(L"No se encontraron opciones válidas en "))+provider:
            readyGallery.size()==galleryStartCount?std::wstring(Tr(L"Sin opciones nuevas en "))+provider+Tr(L"; se conservan las anteriores"):
            std::wstring(Tr(L"Opciones disponibles en la galería"));
        SetResult(request.folder,result);
        revision_.fetch_add(1); return;
    }
    if(request.needBooklet && request.deepSearch) bookletChoices=saveGallery(ArtworkPart::Booklet,allBooklets);
    if(request.needTray && request.deepSearch) trayChoices=saveGallery(ArtworkPart::Tray,allTrays);
    if(request.needTray && selectedTray.empty())
        SetResult(request.folder,Tr(L"Faltan imágenes interiores válidas; elige entre las ediciones disponibles"));
    finishDownloads();
    if(request.needFront && !frontDone && !request.deepSearch)
        SetResult(request.folder,Tr(L"Sin portada en las primeras ediciones; se ampliará la búsqueda"));
    if(request.needBooklet && !bookletDone)
        SetResult(request.folder,Tr(L"No se encontró un booklet verificable; se deja el papel en blanco"));

    logger_.Line(L"Artwork online terminado: front=" + std::wstring(frontDone ? L"OK" : L"NO") +
                 L" back=" + std::wstring(backDone ? L"OK" : L"NO") +
                 L" cd=" + std::wstring(discDone ? L"OK" : L"NO") +
                 L" booklet=" + std::wstring(bookletDone ? L"OK" : L"BLACK fallback") +
                 L" tray=" + std::wstring(trayDone ? L"OK" : L"BLACK fallback"));
    std::wstring sourceSummary;
    for(size_t i=0;i<downloadedSources.size();++i) if(!downloadedSources[i].empty()) {
        if(!sourceSummary.empty()) sourceSummary+=L" · ";
        sourceSummary+=std::wstring(Tr(ArtworkPartNames[i]))+L": "+downloadedSources[i];
    }
    bool automaticBackColorApplied=false;
    if(request.needBack && backDone) {
        const auto published=ResolveLocal(request.folder,request.config);
        BackColorCorrection correction{};
        automaticBackColorApplied=published.back && LoadSavedBackColorCorrection(*published.back,correction);
    }
    if(automaticBackColorApplied) SetResult(request.folder,Tr(L"Corrección de color al Back aplicada"));
    else if(!sourceSummary.empty()) SetResult(request.folder,std::wstring(Tr(L"Arte descargado — "))+sourceSummary);
    else if(request.automaticSearch && !mbFound && networkFailure_.load())
        SetResult(request.folder,Tr(L"MusicBrainz no respondió; se conserva el arte disponible"));
    else if(request.refreshArtwork) SetResult(request.folder,
        std::wstring(mbFound?Tr(L"Nueva búsqueda: sin arte nuevo"):Tr(L"MusicBrainz no respondió")));
    revision_.fetch_add(1);
}

} // namespace miau
