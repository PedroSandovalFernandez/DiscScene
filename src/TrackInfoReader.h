#pragma once
#include "Common.h"
#include "apiPlayer.h"

namespace miau {
class PlaybackChangeHook;

struct TrackMetadata {
    std::filesystem::path file;
    std::wstring album;
    std::wstring artist;
    std::wstring date;
    std::wstring genre;
    std::wstring title;
    std::filesystem::path systemFront;
    std::filesystem::path libraryFile;
};

// Where playback is now. seconds < 0: the player does not report it.
struct PlaybackPosition {
    std::filesystem::path file; // the track these numbers belong to
    double seconds = -1.0, duration = -1.0;
    std::wstring tidalId;       // only with Tideway
};

class TrackInfoReader {
public:
    explicit TrackInfoReader(IAIMPCore* core);
    ~TrackInfoReader();
    TrackInfoReader(const TrackInfoReader&) = delete;
    TrackInfoReader& operator=(const TrackInfoReader&) = delete;
    std::optional<TrackMetadata> CurrentTrack() const;
    std::optional<std::filesystem::path> CurrentFile() const;

    // AIMP Remote Access states: 0=stopped, 1=paused, 2=playing.
    int PlayerState() const;
    PlaybackPosition Position() const; // extrapolated to this instant
    bool ConsumeManualSwitch();
    bool ConsumeNaturalSwitch();
    double LastRemainingSeconds() const;
    double AutomaticMarginSeconds() const;

private:
    IAIMPServicePlayer* player_ = nullptr;
    PlaybackChangeHook* changeHook_ = nullptr;
    IUnknown* dispatcher_ = nullptr;
};

} // namespace miau
