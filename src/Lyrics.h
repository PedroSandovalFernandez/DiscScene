#pragma once
// Time-synced lyrics: a saved .lrc, then TIDAL's own (through Tideway), then LRCLIB.
#include "Common.h"
#include "HttpClient.h"
#include "MiniJson.h"
#include "TrackInfoReader.h"
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace miau {

struct LyricLine { double time; std::wstring text; };
using LyricLines = std::vector<LyricLine>;

// "[mm:ss.xx]text"; a line may carry several stamps. Tags like [ar:...] are ignored.
inline LyricLines ParseLrc(const std::string& lrc) {
    LyricLines lines;
    std::istringstream in(lrc);
    for (std::string row; std::getline(in, row);) {
        std::vector<double> times;
        size_t at = 0;
        while (at < row.size() && row[at] == '[') {
            const size_t close = row.find(']', at), colon = row.find(':', at);
            if (close == std::string::npos) break;
            if (colon < close && colon > at + 1 &&
                std::all_of(row.begin() + at + 1, row.begin() + colon, [](unsigned char c) { return c >= '0' && c <= '9'; }))
                times.push_back(std::atof(row.c_str() + at + 1) * 60.0 + std::atof(row.c_str() + colon + 1));
            at = close + 1;
        }
        const auto text = Trim(HttpClient::Utf8ToWide(row.substr(at)));
        for (double t : times) lines.push_back({t, text});
    }
    std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    return lines;
}

// "Sickman (2022 Remaster)" / "Song - Live" are listed on LRCLIB under the plain title.
inline std::wstring PlainTitle(const std::wstring& title) {
    const auto cut = std::min({title.find(L" ("), title.find(L" ["), title.find(L" - ")});
    return cut == std::wstring::npos || cut == 0 ? title : title.substr(0, cut);
}

// Runs on a worker thread. Empty result = no synced lyrics found.
inline LyricLines FetchLyrics(const TrackMetadata& track, const PlaybackPosition& playback) {
    try {
        auto file = track.file;
        file.replace_extension(L".lrc"); // a real music file may have one beside it
        if (std::ifstream in(file, std::ios::binary); in) {
            const std::string saved((std::istreambuf_iterator<char>(in)), {});
            if (auto lines = ParseLrc(saved); !lines.empty()) return lines;
        }
        const HttpClient http(L"DiscScene/0.22 (standalone)");
        std::string lrc;
        if (!playback.tidalId.empty()) {
            const auto response = http.GetText(L"http://127.0.0.1:47823/api/track/" + playback.tidalId + L"/lyrics", 8000);
            if (response) {
                const auto root = json::Parser(response->body).Parse();
                if (const auto* synced = root.Get("synced")) for (const auto& line : synced->AsArray()) {
                    const auto* time = line.Get("time");
                    const auto* text = line.Get("text");
                    if (!time || !text) continue;
                    const double t = time->Number();
                    char stamp[32]{};
                    snprintf(stamp, sizeof(stamp), "[%02d:%05.2f]", int(t / 60.0), std::fmod(t, 60.0));
                    lrc += stamp + text->String() + "\n";
                }
            }
        }
        if (lrc.empty()) {
            auto search = [&](const std::wstring& artist) {
                const auto response = http.GetText(L"https://lrclib.net/api/search?artist_name=" + HttpClient::UrlEncode(artist) +
                    L"&track_name=" + HttpClient::UrlEncode(PlainTitle(track.title)), 10000);
                if (!response) return;
                double best = 4.0; // seconds: another length is another recording, with other timings
                const auto root = json::Parser(response->body).Parse();
                for (const auto& hit : root.AsArray()) {
                    const auto* synced = hit.Get("syncedLyrics");
                    const auto* duration = hit.Get("duration");
                    if (!synced || !duration || synced->String().empty()) continue;
                    const double off = std::abs(duration->Number() - playback.duration);
                    if (off < best) { best = off; lrc = synced->String(); }
                }
            };
            search(track.artist);
            if (const auto cut = track.artist.find_first_of(L",;"); lrc.empty() && cut != std::wstring::npos)
                search(Trim(track.artist.substr(0, cut)));
        }
        auto lines = ParseLrc(lrc);
        // Save only in our own album cache, never in the user's music folders.
        if (!lines.empty() && track.file.extension() == L".track") {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << lrc;
        }
        return lines;
    } catch (...) { return {}; }
}

} // namespace miau
