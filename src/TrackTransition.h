#pragma once
#include <algorithm>
#include <cmath>
#include <cwctype>
#include "TrackInfoReader.h"

namespace miau {
struct TransitionFrame {
    float oldLid=0,oldDock=0,oldPresence=1;
    float newLid=0,newDock=1,newPresence=0;
    float turnToFront=1;
};

struct TrackTransition {
    // Manual skip: fade the current scene quickly, then reveal the next jewel case,
    // open it, pull the CD out to the side player and close it again.
    static constexpr double manualDuration=4.2;
    static constexpr double manualSwapTime=0.52;

    // Natural end: first return the current CD to its tray and close/fade the old
    // jewel case. Only after that do we swap artwork, reveal the new case, open it,
    // pull the new CD out and close the case again.
    static constexpr double duration=6.35;
    static constexpr double automaticSwapTime=3.32;

    static double SwapTime(bool manual) {
        return manual ? manualSwapTime : automaticSwapTime;
    }

    static TransitionFrame ManualAt(double time) {
        TransitionFrame f;
        // Current scene: just fade away. A manual skip should feel immediate rather
        // than pretending the old CD was physically put away first.
        f.oldPresence=1.0f-Ease(time,0.00,manualSwapTime);
        f.oldLid=0.0f;
        f.oldDock=0.0f;
        f.turnToFront=1.0f;

        // New scene appears after the old one has faded, then performs the normal
        // open -> CD out -> close presentation.
        f.newPresence=Ease(time,manualSwapTime,0.94);
        f.newLid=Ease(time,0.84,1.66)*(1.0f-Ease(time,2.84,3.70));
        f.newDock=1.0f-Ease(time,1.56,2.68);
        return f;
    }

    static bool SameAlbum(const TrackMetadata& current,const TrackMetadata& next) {
        if(current.file.empty() || next.file.empty() || current.album.empty() || next.album.empty()) return false;
        const auto folded=[](std::wstring value) {
            std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c){return wchar_t(std::towlower(c));});
            return value;
        };
        if(folded(current.album)!=folded(next.album)) return false;
        return current.file.parent_path()==next.file.parent_path();
    }

    static float Ease(double time,double start,double end) {
        if(end<=start) return time>=end?1.0f:0.0f;
        const float t=std::clamp(float((time-start)/(end-start)),0.0f,1.0f);
        // smootherstep: softer acceleration/deceleration than smoothstep,
        // reducing the slightly mechanical feel at the start/end of each phase.
        return t*t*t*(t*(t*6.0f-15.0f)+10.0f);
    }

    static TransitionFrame At(double time) {
        TransitionFrame f;
        // OLD ALBUM: rotate to front, open, bring the side CD back into its tray,
        // close the lid, then fade the whole jewel case away.
        f.turnToFront=Ease(time,0.00,0.52);
        f.oldLid=Ease(time,0.46,1.34)*(1.0f-Ease(time,2.22,3.05));
        f.oldDock=Ease(time,1.24,2.22); // 0 = side player, 1 = docked in tray
        f.oldPresence=1.0f-Ease(time,3.00,automaticSwapTime);

        // NEW ALBUM: after the artwork swap, fade in a closed front-facing case,
        // open it, move its CD from tray to the side player, then close it.
        f.newPresence=Ease(time,automaticSwapTime,3.70);
        f.newLid=Ease(time,3.62,4.40)*(1.0f-Ease(time,5.18,5.98));
        f.newDock=1.0f-Ease(time,4.36,5.20);
        return f;
    }
};
}
