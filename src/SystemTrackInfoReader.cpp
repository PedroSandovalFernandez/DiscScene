// Standalone replacement for src/TrackInfoReader.cpp: same interface, but the
// track comes from Windows media sessions (GSMTC) or, when AIMP is playing,
// from AIMP's Remote API so the real album folder (local scans) is kept.
#include "TrackInfoReader.h"
#include "apiRemote.h"
#include "HttpClient.h"
#include "MiniJson.h"

#include <set>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

namespace miau {
namespace {
using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;

// shortcut: one reader per process (the header's members are AIMP-specific), fine for this app.
std::mutex g_mutex;
std::optional<TrackMetadata> g_track;
int g_state = 0;
double g_remaining = -1.0;
PlaybackPosition g_position;
std::chrono::steady_clock::time_point g_positionAt{};
std::atomic<bool> g_stop{false};
std::thread g_worker;

std::wstring SafeName(std::wstring value) {
    for (auto& c : value)
        if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) c = L'_';
    value = Trim(value);
    while (!value.empty() && (value.back() == L'.' || value.back() == L' ')) value.pop_back();
    if (value.size() > 80) value.resize(80);
    return value.empty() ? L"Desconocido" : value;
}

std::filesystem::path AlbumCacheRoot() {
    return ModuleDirectory() / L"Albums";
}

// AIMP: state 0/1/2 plus the playing file from its shared memory block.
std::optional<TrackMetadata> ReadAimp(int& state, double& remaining, PlaybackPosition& where) {
    HWND remote = FindWindowA(AIMPRemoteAccessClass, nullptr);
    if (!remote) return std::nullopt;
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(remote, WM_AIMP_PROPERTY, AIMP_RA_PROPERTY_PLAYER_STATE | AIMP_RA_PROPVALUE_GET, 0,
            SMTO_ABORTIFHUNG, 200, &result) || result == 0) return std::nullopt;
    HANDLE map = OpenFileMappingA(FILE_MAP_READ, FALSE, AIMPRemoteAccessClass);
    if (!map) return std::nullopt;
    std::optional<TrackMetadata> out;
    if (auto* view = static_cast<const BYTE*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, AIMPRemoteAccessMapFileSize))) {
        const auto* info = reinterpret_cast<const TAIMPRemoteFileInfo*>(view);
        const size_t chars = size_t(info->AlbumLength) + info->ArtistLength + info->DateLength +
            info->FileNameLength + info->GenreLength + info->TitleLength;
        if (sizeof(*info) + chars * sizeof(wchar_t) <= size_t(AIMPRemoteAccessMapFileSize) && info->FileNameLength) {
            const auto* s = reinterpret_cast<const wchar_t*>(view + sizeof(*info));
            auto take = [&s](DWORD len) { std::wstring v(s, len); s += len; return v; };
            TrackMetadata t;
            t.album = take(info->AlbumLength);
            t.artist = take(info->ArtistLength);
            t.date = take(info->DateLength);
            t.libraryFile = take(info->FileNameLength);
            t.genre = take(info->GenreLength);
            t.title = take(info->TitleLength);
            const auto folder = AlbumCacheRoot() / SafeName(t.artist) /
                SafeName(t.album.empty() ? t.libraryFile.parent_path().filename().wstring() : t.album);
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            t.file = folder / (SafeName(t.libraryFile.stem().wstring()) + L".track");
            out = std::move(t);
        }
        UnmapViewOfFile(view);
    }
    CloseHandle(map);
    if (out) {
        state = int(result);
        // Position/duration in ms; the remaining time tells a natural track end from a skip.
        DWORD_PTR position = 0, duration = 0;
        if (SendMessageTimeoutW(remote, WM_AIMP_PROPERTY, AIMP_RA_PROPERTY_PLAYER_POSITION | AIMP_RA_PROPVALUE_GET, 0,
                SMTO_ABORTIFHUNG, 200, &position) &&
            SendMessageTimeoutW(remote, WM_AIMP_PROPERTY, AIMP_RA_PROPERTY_PLAYER_DURATION | AIMP_RA_PROPVALUE_GET, 0,
                SMTO_ABORTIFHUNG, 200, &duration) && duration > 0) {
            remaining = (double(duration) - double(position)) / 1000.0;
            where.seconds = double(position) / 1000.0;
            where.duration = double(duration) / 1000.0;
        }
    }
    return out;
}

// Many players leave AlbumTitle empty in GSMTC: ask MusicBrainz which album the song is from.
// Prefers official studio albums (no compilation/live) and the earliest release date.
struct AlbumGuess { std::wstring album, date; };
AlbumGuess LookupAlbum(const std::wstring& artist, const std::wstring& title) {
    static std::map<std::wstring, AlbumGuess> cache; // worker thread only
    const auto key = Lower(artist + L"\n" + title);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    static std::map<std::wstring, ULONGLONG> failedAt; // MusicBrainz allows ~1 req/s: back off 30 s after a failure
    if (const auto it = failedAt.find(key); it != failedAt.end() && GetTickCount64() - it->second < 30000) return {};
    failedAt[key] = GetTickCount64();
    AlbumGuess best;
    const auto quote = [](std::wstring v) { std::erase(v, L'"'); return L"\"" + v + L"\""; };
    const HttpClient http(L"DiscScene/0.22 (standalone)");
    const auto response = http.GetText(L"https://musicbrainz.org/ws/2/recording/?fmt=json&limit=25&query=" +
        HttpClient::UrlEncode(L"recording:" + quote(title) + L" AND artist:" + quote(artist) +
            L" AND status:official AND primarytype:album"), 8000);
    if (!response || response->status != 200) return best; // not cached: retried on the next poll of a new track
    try {
        const auto root = json::Parser(response->body).Parse();
        std::string bestDate = "9999";
        if (const auto* recordings = root.Get("recordings")) for (const auto& rec : recordings->AsArray()) {
            if (const auto* score = rec.Get("score"); score && score->Number() < 90) continue;
            if (const auto* releases = rec.Get("releases")) for (const auto& rel : releases->AsArray()) {
                const auto* group = rel.Get("release-group");
                if (!group) continue;
                const auto* primary = group->Get("primary-type");
                const auto* secondary = group->Get("secondary-types");
                if (!primary || primary->String() != "Album" || (secondary && !secondary->AsArray().empty())) continue;
                auto date = rel.Get("date") ? rel.Get("date")->String() : std::string{};
                if (date.empty()) date = "9998";
                if (date >= bestDate) continue;
                bestDate = date;
                best.album = HttpClient::Utf8ToWide(group->Get("title") ? group->Get("title")->String() : std::string{});
                best.date = date.starts_with("999") ? L"" : HttpClient::Utf8ToWide(date.substr(0, 4));
            }
        }
    } catch (...) {}
    cache[key] = best;
    return best;
}

// Tideway (a TIDAL client) leaves the GSMTC timeline at zero, but its local API has it.
void ReadTideway(PlaybackPosition& where) {
    const HttpClient http(L"DiscScene/0.22 (standalone)");
    const auto response = http.GetText(L"http://127.0.0.1:47823/api/player/state", 400);
    if (!response) return;
    const auto root = json::Parser(response->body).Parse();
    const auto* position = root.Get("position_ms");
    const auto* duration = root.Get("duration_ms");
    const auto* id = root.Get("track_id");
    if (!position || !duration || duration->Number() <= 0) return;
    where.seconds = position->Number() / 1000.0;
    where.duration = duration->Number() / 1000.0;
    const auto text = id ? id->String() : std::string{};
    if (!text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }))
        where.tidalId = HttpClient::Utf8ToWide(text);
}

void SaveThumbnail(const IRandomAccessStreamReference& ref, const std::filesystem::path& file) {
    if (!ref) return;
    auto stream = ref.OpenReadAsync().get();
    const auto size = stream.Size();
    if (!size || size > 32u * 1024 * 1024) return;
    const auto count = static_cast<uint32_t>(size);
    const auto buffer = stream.ReadAsync(Buffer(count), count, InputStreamOptions::None).get();
    if (buffer.Length() != count) return;
    const auto tmp = file.wstring() + L".tmp";
    if (FILE* f = _wfopen(tmp.c_str(), L"wb")) {
        const bool ok = fwrite(buffer.data(), 1, buffer.Length(), f) == buffer.Length();
        fclose(f);
        std::error_code ec;
        if (ok) std::filesystem::rename(tmp, file, ec);
        if (!ok || ec) std::filesystem::remove(tmp, ec);
    }
}

// Players hand GSMTC a ~300 px thumbnail; iTunes has the same cover at 1400 px, no key needed.
std::wstring Squash(const std::wstring& v) {
    std::wstring out;
    for (wchar_t c : Lower(v)) if (iswalnum(c)) out += c;
    return out;
}

// Album title without "(Deluxe Edition)", "[2024 Remaster]" and the like.
std::wstring BaseTitle(const std::wstring& v) {
    std::wstring out;
    int depth = 0;
    for (wchar_t c : v) {
        if (c == L'(' || c == L'[') ++depth;
        else if ((c == L')' || c == L']') && depth) --depth;
        else if (!depth) out += c;
    }
    return Squash(out);
}

bool SaveHiResFront(const std::wstring& artist, const std::wstring& album, const std::wstring& title,
    const std::filesystem::path& file) {
    if (artist.empty() || album.empty() || title.empty()) return false;
    const HttpClient http(L"DiscScene/0.22 (standalone)");
    const auto response = http.GetText(L"https://itunes.apple.com/search?media=music&entity=song&limit=25&term=" +
        HttpClient::UrlEncode(artist + L" " + title.substr(0, title.find_first_of(L"([") > 0 ? title.find_first_of(L"([") : title.size())), 6000);
    if (!response || response->status != 200) return false;
    std::string url,releaseDate;
    try {
        const auto root = json::Parser(response->body).Parse();
        const auto wantArtist = Squash(artist), wantAlbum = Squash(album), wantBase = BaseTitle(album);
        if (const auto* results = root.Get("results")) for (const auto& r : results->AsArray()) {
            const auto* a = r.Get("artistName");
            const auto* c = r.Get("collectionName");
            const auto* art = r.Get("artworkUrl100");
            if (!a || !c || !art) continue;
            const auto gotName = HttpClient::Utf8ToWide(c->String());
            const auto gotAlbum = Squash(gotName);
            // Same artist, and the same album once "(Deluxe Edition)"-style suffixes are ignored.
            if (Squash(HttpClient::Utf8ToWide(a->String())) != wantArtist || gotAlbum.empty() ||
                (gotAlbum != wantAlbum && (wantBase.empty() || BaseTitle(gotName) != wantBase))) continue;
            url = art->String();
            if(const auto* date=r.Get("releaseDate");date && date->IsString()) releaseDate=date->String();
            break;
        }
    } catch (...) { return false; }
    const auto at = url.rfind("100x100bb");
    if(releaseDate.size()>=4 && std::all_of(releaseDate.begin(),releaseDate.begin()+4,
        [](char c){return c>='0' && c<='9';})) {
        const auto cache=file.parent_path()/L".miau-artwork";
        std::error_code ec;
        std::filesystem::create_directories(cache,ec);
        if(!ec) WritePrivateProfileStringW(L"Album",L"Year",HttpClient::Utf8ToWide(releaseDate.substr(0,4)).c_str(),
            (cache/L"metadata.ini").c_str());
    }
    if (at == std::string::npos) return false;
    url.replace(at, 9, "1400x1400bb");
    const auto image = http.GetResponse(HttpClient::Utf8ToWide(url), 10000, 16u * 1024 * 1024);
    if (!image || image->status != 200 || image->body.size() < 1024) return false;
    const auto tmp = file.wstring() + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    const bool ok = fwrite(image->body.data(), 1, image->body.size(), f) == image->body.size();
    fclose(f);
    std::error_code ec;
    if (ok) std::filesystem::rename(tmp, file, ec);
    if (!ok || ec) { std::filesystem::remove(tmp, ec); return false; }
    return true;
}

std::optional<TrackMetadata> ReadSystem(GlobalSystemMediaTransportControlsSessionManager const& manager,
    int& state, double& remaining, PlaybackPosition& where, const std::filesystem::path& previousFile) {
    const auto session = manager.GetCurrentSession();
    if (!session) return std::nullopt;
    switch (session.GetPlaybackInfo().PlaybackStatus()) {
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing: state = 2; break;
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused: state = 1; break;
    default: state = 0; break;
    }
    const auto timeline = session.GetTimelineProperties();
    const auto end = std::chrono::duration<double>(timeline.EndTime()).count();
    // Players report Position only at their last update (Spotify: seconds old); extrapolate while playing.
    double position = std::chrono::duration<double>(timeline.Position()).count();
    if (state == 2)
        position += std::max(0.0, std::chrono::duration<double>(winrt::clock::now() - timeline.LastUpdatedTime()).count());
    remaining = end > 0 ? end - position : -1.0;
    if (end > 0) { where.seconds = position; where.duration = end; }
    else if (Lower(session.SourceAppUserModelId().c_str()).find(L"tideway") != std::wstring::npos) {
        try { ReadTideway(where); } catch (...) {}
    }
    const auto measured = std::chrono::steady_clock::now(); // the calls below can take a while

    const auto props = session.TryGetMediaPropertiesAsync().get();
    TrackMetadata t;
    t.title = props.Title().c_str();
    t.artist = props.Artist().c_str();
    if (t.artist.empty()) t.artist = props.AlbumArtist().c_str();
    t.album = props.AlbumTitle().c_str();
    if (props.Genres().Size()) t.genre = props.Genres().GetAt(0).c_str();
    if (t.title.empty() && t.album.empty()) return std::nullopt;
    if (t.album.empty() && !t.title.empty() && !t.artist.empty()) {
        const auto guess = LookupAlbum(t.artist, t.title);
        t.album = guess.album;
        t.date = guess.date;
    }

    // The renderer and downloader work per folder: give each album its own cache folder.
    const auto folder = AlbumCacheRoot() / SafeName(t.artist) / SafeName(t.album.empty() ? t.title : t.album);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    t.file = folder / (SafeName(t.title) + L".track");
    const auto front = folder / L".miau-windows-front.jpg";
    // Players update the thumbnail a moment after the title: only trust it once the
    // same track was already seen on the previous poll, or the old cover is saved.
    const auto hires = folder / L".miau-hires-front.jpg";
    static std::set<std::wstring> hiresTried; // worker thread only; one try per album and run
    // shortcut: the download blocks this poll (~1-2 s once per album), fine for a background worker.
    if (!std::filesystem::is_regular_file(hires, ec) && hiresTried.insert(folder.wstring()).second && !t.album.empty())
        SaveHiResFront(t.artist, t.album, t.title, hires);
    if (std::filesystem::is_regular_file(hires, ec)) t.systemFront = hires;
    else if (std::filesystem::is_regular_file(front, ec)) t.systemFront = front;
    else if (const auto legacy = folder / L"front.jpg"; std::filesystem::is_regular_file(legacy, ec)) {
        t.systemFront = legacy;
    } else if (t.file == previousFile) {
        try { SaveThumbnail(props.Thumbnail(), front); } catch (...) {}
        if (std::filesystem::is_regular_file(front, ec)) t.systemFront = front;
    }
    if (where.seconds >= 0 && state == 2)
        where.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - measured).count();
    return t;
}

void Worker() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    std::filesystem::path lastFile;
    double lastRemaining = -1.0;
    std::wstring lastKey, publishedKey;
    while (!g_stop) {
        int state = 0;
        double remaining = -1.0;
        PlaybackPosition where;
        std::optional<TrackMetadata> track;
        try {
            // AIMP wins while it plays (real album folder); otherwise any playing system player does.
            int aimpState = 0;
            double aimpRemaining = -1.0;
            PlaybackPosition aimpWhere;
            auto aimp = ReadAimp(aimpState, aimpRemaining, aimpWhere);
            if (aimp && aimpState == 2) { track = std::move(aimp); state = aimpState; remaining = aimpRemaining; where = aimpWhere; }
            else {
                if (!manager) manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
                track = ReadSystem(manager, state, remaining, where, lastFile);
                if (aimp && (!track || state != 2)) { track = std::move(aimp); state = aimpState; remaining = aimpRemaining; where = aimpWhere; }
            }
        } catch (...) { manager = nullptr; track.reset(); state = 0; }
        const auto file = track ? track->file : std::filesystem::path{};
        const std::wstring key = track ? file.wstring() + L"|" + track->artist + L"|" + track->album + L"|" + track->title : L"";
        lastFile = file;
        if (key != lastKey) {
            // Players publish the new title a moment before album/artwork: only announce a
            // track once it reads the same on two polls, or one change fires twice.
            lastKey = key;
            std::scoped_lock lock(g_mutex);
            g_state = state;
        } else {
            std::scoped_lock lock(g_mutex);
            // On a change, report the old track's remaining time: it decides natural vs manual animation.
            g_remaining = key != publishedKey ? lastRemaining : remaining;
            where.file = file;
            g_position = std::move(where);
            g_positionAt = std::chrono::steady_clock::now();
            g_track = std::move(track);
            g_state = state;
            publishedKey = key;
            lastRemaining = remaining;
        }
        for (int i = 0; i < 5 && !g_stop; ++i) Sleep(100);
    }
    winrt::uninit_apartment();
}
} // namespace

TrackInfoReader::TrackInfoReader(IAIMPCore*) {
    g_stop = false;
    g_worker = std::thread(Worker);
}

TrackInfoReader::~TrackInfoReader() {
    g_stop = true;
    if (g_worker.joinable()) g_worker.join();
}

std::optional<TrackMetadata> TrackInfoReader::CurrentTrack() const {
    std::scoped_lock lock(g_mutex);
    return g_track;
}

std::optional<std::filesystem::path> TrackInfoReader::CurrentFile() const {
    auto track = CurrentTrack();
    if (!track || track->file.empty()) return std::nullopt;
    return track->file;
}

int TrackInfoReader::PlayerState() const { std::scoped_lock lock(g_mutex); return g_state; }
PlaybackPosition TrackInfoReader::Position() const {
    std::scoped_lock lock(g_mutex);
    auto where = g_position;
    if (where.seconds >= 0 && g_state == 2)
        where.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - g_positionAt).count();
    return where;
}
bool TrackInfoReader::ConsumeManualSwitch() { return false; }
bool TrackInfoReader::ConsumeNaturalSwitch() { return false; }
double TrackInfoReader::LastRemainingSeconds() const { std::scoped_lock lock(g_mutex); return g_remaining; }
double TrackInfoReader::AutomaticMarginSeconds() const { return 3.0; } // poll is 500 ms, so wider than AIMP's 2 s

} // namespace miau
