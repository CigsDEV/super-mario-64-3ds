#pragma once
// BUILD167: level entry cover. A level's first updates are its slowest (the
// stage spawns, the package warm uploads its banks on the game thread, the
// first draws of what the warm did not cover). The game's own fade-in from
// white (star select, "Let's go") or its iris from black (castle doors) runs
// on those updates, so it showed as a long still screen and then the level
// appearing at once. From the level's scene change both screens stay the
// colour the game was fading through until the warm is done and the updates
// arrive on time, and then the cover lifts over a short fade of its own. The
// game runs underneath; only the picture waits. The cover never lightens or
// darkens past what the game itself shows (combined per screen tone).
#include <cstdint>
namespace entry_cover {
struct Cover {
    static constexpr unsigned stable_needed=10;   // consecutive on-time updates after the warm
    static constexpr unsigned release_updates=10; // lift from solid to nothing
    static constexpr unsigned max_hold=150;       // never hold longer (5 s at 30 updates/s)
    enum Phase:unsigned char{idle,holding,releasing};
    Phase phase=idle;int sign=-1;unsigned stable=0,held=0,release=0;bool warm=false;
    void begin(int fade_sign,bool already_warm){
        phase=holding;sign=fade_sign>0?1:-1;stable=held=release=0;warm=already_warm;
    }
    void warmed(){warm=true;stable=0;} // only updates after the warm count
    void cancel(){phase=idle;}
    // Once per presented update. on_time: it followed the previous one
    // within the frame budget (no load or warm stall in between).
    void update(bool on_time){
        if(phase==holding){
            ++held;stable=on_time?stable+1:0;
            if((warm&&stable>=stable_needed)||held>=max_hold){phase=releasing;release=0;}
        }else if(phase==releasing&&++release>=release_updates)phase=idle;
    }
    // 0 (none) .. 16 (solid)
    int amount() const {
        if(phase==holding)return 16;
        if(phase==releasing)return 16-int(release*16/release_updates);
        return 0;
    }
    // A master brightness tone (-16 black .. +16 white) with the cover on top.
    int apply(int tone) const {
        const int a=amount();if(!a)return tone;
        return sign>0?(tone<a?a:tone):(tone>-a?-a:tone);
    }
};
}
