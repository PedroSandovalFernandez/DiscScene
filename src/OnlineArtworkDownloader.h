#pragma once
#include "ArtworkResolver.h"
#include "Config.h"
#include "HttpClient.h"
#include "Logger.h"
#include "MiniJson.h"
#include "TrackInfoReader.h"
#include "ArtworkSimilarity.h"
#include "ViewControls.h"
#include <wrl/client.h>

namespace miau {

struct DiscCrop {
    bool enabled=false;
    float centerX=0.5f,centerY=0.5f,radius=0.48f;
};

struct ArtworkSearchTerms {
    std::wstring album;
    std::wstring artist;
};

class OnlineArtworkDownloader {
public:
    explicit OnlineArtworkDownloader(IAIMPCore* core);
    ~OnlineArtworkDownloader();

    OnlineArtworkDownloader(const OnlineArtworkDownloader&) = delete;
    OnlineArtworkDownloader& operator=(const OnlineArtworkDownloader&) = delete;

    uint64_t RequestIfMissing(const TrackMetadata& track,
                          const std::filesystem::path& albumFolder,
                          const ArtworkPaths& local,
                          const ConfigSnapshot& config,
                          bool force = false, ArtworkSearchTerms searchTerms = {});

    uint64_t Revision() const { return revision_.load(); }
    uint64_t CompletedRequest() const { return completedRequest_.load(); }
    std::wstring Result(const std::filesystem::path& folder) const;
    std::wstring Status(const std::filesystem::path& folder) const;
    ArtworkPaths ResolveLocal(const std::filesystem::path& folder, const ConfigSnapshot& config,
        const std::filesystem::path& systemFront={}) const;

    struct BookletOption {
        std::wstring url;
        std::filesystem::path thumbnail;
        std::wstring previewUrl;
        std::wstring label;
    };
    std::vector<BookletOption> Booklets(const std::filesystem::path& folder,const std::wstring& region=L"",const std::wstring& excluded=L"");
    std::vector<BookletOption> Trays(const std::filesystem::path& folder,const std::wstring& region=L"",const std::wstring& excluded=L"");
    std::vector<BookletOption> Options(ArtworkPart,const std::filesystem::path&,const std::wstring& region=L"",const std::wstring& excluded=L"");
    uint64_t RequestArtwork(ArtworkPart,const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&);
    uint64_t RequestMusicBrainzArtwork(ArtworkPart,const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&,
                                      ArtworkSearchTerms searchTerms = {});
    uint64_t SelectArtwork(ArtworkPart,const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&,size_t index);
    uint64_t SelectArtworkBatch(const TrackMetadata&,const std::filesystem::path&,
        const ConfigSnapshot&,const std::array<std::wstring,5>& urls,DiscCrop discCrop={});
    void CancelArtworkSearch(const std::filesystem::path& folder);
    void CancelArtworkSearch(const std::filesystem::path& folder,ArtworkPart part);
    bool SetManualDeletion(const std::filesystem::path&,ArtworkPart,bool deleted);
    uint64_t RequestGalleryPage(ArtworkPart,const std::filesystem::path&,const ConfigSnapshot&,size_t page);
    uint64_t RequestBooklets(const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&);
    uint64_t RequestTrays(const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&);
    uint64_t SelectBooklet(const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&,size_t index);
    uint64_t SelectTray(const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&,size_t index);
    uint64_t RequestGalleryPage(const std::filesystem::path&,const ConfigSnapshot&,bool tray,size_t page);
    std::wstring MusicBrainzPage(const std::filesystem::path& folder,const TrackMetadata* track=nullptr) const;
    bool SetMusicBrainzOverride(const std::filesystem::path& folder,std::wstring url);
    uint64_t RequestMusicBrainzPage(const TrackMetadata&,const std::filesystem::path&,const ConfigSnapshot&);
private:
    struct Request {
        TrackMetadata track;
        std::filesystem::path folder;
        bool needFront = false;
        bool needBack = false;
        bool needDisc = false;
        bool needBooklet = false;
        bool needTray = false;
        bool deepSearch = false;
        ConfigSnapshot config;
        std::wstring key;
        uint64_t ticket = 0;
        bool automaticSearch = false;
        ArtworkSearchTerms searchTerms;
        bool galleryOnly=false;
        bool musicBrainzPage=false;
        ArtworkPart galleryPart=ArtworkPart::Booklet;
        std::wstring selectedArtwork;
        std::array<std::wstring,5> selectedArtworks{};
        DiscCrop discCrop{};
        bool previewOnly=false;
        size_t previewPage=0;
        bool refreshArtwork=false;
        int extensionLevel=0;
        bool appendGallery=false;
    };

    struct MbRelease {
        std::wstring releaseId;
        std::wstring releaseGroupId;
        std::wstring artistId;
        std::wstring title;
        std::wstring country;
        bool hasCoverArt=true;
        bool cd=false;
        std::wstring albumDate;
    };

    struct RemoteCandidates {
        std::wstring diagnostic;
        std::wstring front;
        std::wstring frontPreview;
        std::wstring back;
        std::wstring backPreview;
        std::wstring disc;
        std::wstring booklet;
        std::wstring tray;
        std::vector<CoverArtCandidate> bookletCandidates;
        std::vector<CoverArtCandidate> trayCandidates;
        std::vector<CoverArtCandidate> frontCandidates;
        std::vector<CoverArtCandidate> backCandidates;
        std::vector<CoverArtCandidate> discCandidates;
    };

    void Worker();
    std::array<std::map<std::filesystem::path,std::vector<BookletOption>>,5> galleries_;
    void Process(const Request& request);
    void FillGalleryPage(const Request& request,const HttpClient& http);
    void SetResult(const std::filesystem::path& folder,const std::wstring& text);
    void SetStatus(const std::filesystem::path& folder,const std::wstring& text);
    void SaveMusicBrainzReference(const std::filesystem::path& folder,const MbRelease& release,const Request& request);
    std::pair<unsigned,unsigned> ProbeSize(const std::wstring& url,const Request& request,const HttpClient& http);
    std::shared_ptr<Gdiplus::Bitmap> Thumbnail(const std::wstring& url,const Request&,const HttpClient&);
    ArtworkFingerprint Fingerprint(const std::wstring& url,bool booklet,const Request&,
        const HttpClient&,bool rightPage=false);
    static bool SaveImage(Gdiplus::Bitmap&,const std::filesystem::path&,const std::filesystem::path& formatPath);
    static bool CropLeftBooklet(const std::filesystem::path& staged,const std::filesystem::path& destination);
    static bool CropDiscScan(const std::filesystem::path& staged,const std::filesystem::path& destination,DiscCrop crop);
    bool ExtractEmbeddedFront(const Request& request);

    std::vector<MbRelease> FindMusicBrainzReleases(const Request& request, const HttpClient& http);
    RemoteCandidates QueryCoverArtArchive(const MbRelease& release, const Request& request, const HttpClient& http);

    bool DownloadCandidate(const std::wstring& url,
                           const std::filesystem::path& folder,
                           const std::wstring& configuredName,
                           const ConfigSnapshot& config,
                           const HttpClient& http,
                           const wchar_t* kind,
                           const wchar_t* provider,
                           bool replaceExisting=false,
                           bool cropBooklet=false,
                           const std::filesystem::path& provisionalFront={});

    static std::filesystem::path DestinationForUrl(const std::filesystem::path& folder,
                                                    const std::wstring& configuredName,
                                                    const std::wstring& url);
    static bool HasType(const json::Value& image, std::string_view type);
    static std::string JString(const json::Value* value);
    static bool EqualsFold(const std::wstring& a, const std::wstring& b);

    mutable std::mutex mutex_;
    std::filesystem::path statusFolder_;
    std::wstring statusText_;
    std::chrono::steady_clock::time_point statusStarted_{};
    std::map<std::filesystem::path,std::wstring> results_;
    std::map<std::wstring,std::vector<MbRelease>> releaseCache_;
    std::map<std::wstring,RemoteCandidates> caaCache_;
    std::mutex caaCacheMutex_;
    std::map<std::wstring,std::shared_ptr<Gdiplus::Bitmap>> thumbnailCache_;
    std::map<std::wstring,ArtworkFingerprint> fingerprintCache_;
    Microsoft::WRL::ComPtr<IAIMPCore> core_;
    Microsoft::WRL::ComPtr<IAIMPServiceFileInfo> fileInfo_;
    std::condition_variable cv_;
    std::optional<Request> pending_;
    std::filesystem::path activeFolder_;
    ArtworkPart activeGalleryPart_=ArtworkPart::Front;
    bool activePartSearch_=false;
    bool activeAutomaticSearch_=false;
    uint64_t activeTicket_=0;
    std::set<std::wstring> attempted_;
    std::set<std::wstring> attemptedParts_; // per-session automatic attempt guard
    std::set<std::filesystem::path> manualSelectionFolders_; // do not restart automatic search after Guardar
    std::map<std::wstring,unsigned> automaticAttempts_;
    std::map<std::wstring,std::chrono::steady_clock::time_point> automaticRetryAt_;
    std::atomic<bool> networkFailure_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> interrupt_{false};
    std::thread worker_;
    std::atomic<uint64_t> revision_{1};
    uint64_t nextRequest_ = 0;
    std::atomic<uint64_t> completedRequest_{0};
    Logger logger_{ModuleDirectory() / L"DiscScene.log"};

    std::mutex mbRateMutex_;
    std::chrono::steady_clock::time_point lastMusicBrainzRequest_{};
};

} // namespace miau
