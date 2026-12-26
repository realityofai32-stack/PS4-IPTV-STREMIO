// How long the players wait for data, instead of player/stability.h's own limits.
//
// UI2C on the console: a film that needs 20-32 Mbit/s over a connection that brought 5-6. mpv waits until 30 s are in
// hand; after 20 s without progress the recovery called it "stalled" and opened the film again although data kept
// coming: what had arrived was thrown away, and the next wait ended the same way. And a first picture that came after
// 22.4 s of the 25 s allowed. So:
//   - data that arrives is never interrupted, however slowly it comes;
//   - a connection is opened again only once nothing at all has come for QUIET s and the wait has lasted a while;
//   - Live TV gives up sooner than a film (a channel that stopped is best opened again), but not while data comes.
// Whether data arrives is judged by what mpv holds (the cache's end and its bytes moving), not by mpv's rate: that one
// keeps its last value while a read is held up (buffer_policy.cpp). Host-tested.

#ifndef PS4IPTV_UI2_PATIENCE_H
#define PS4IPTV_UI2_PATIENCE_H


#include <algorithm>
#include <cstdint>

#include "../player/stability.h"

namespace patience {

    constexpr double QUIET = 20;            // s without a byte: nothing arrives
    constexpr double OPEN_MOST = 240;       // s for a first picture, even while data comes
    constexpr double NEVER = 1e9;

    // when data last came
    class Flow {
    public:
        void begin(double now) {
            end = -1;
            bytes = -1;
            moved = now;
        }

        void sample(double cacheEnd, int64_t totalBytes, double now) {
            if (cacheEnd != end || totalBytes != bytes) {
                end = cacheEnd;
                bytes = totalBytes;
                moved = now;
            }
        }

        double quiet(double now) const { return std::max(0.0, now - moved); }

        bool arriving(double now) const { return quiet(now) < QUIET; }

    private:
        double end = -1, moved = 0;
        int64_t bytes = -1;
    };

    inline stability::Policy policy(StabilityPreset p, bool live) {
        stability::Policy pol = stability::policy(p);
        const bool fast = p == StabilityPreset::Fast, most = p == StabilityPreset::MaxStability;
        if (live) {
            pol.stallReconnect = fast ? 12 : most ? 30 : 20;
            pol.stallHardLimit = fast ? 45 : most ? 120 : 75;
            pol.openTimeout = fast ? 20 : most ? 45 : 30;
        } else {
            pol.stallReconnect = fast ? 30 : most ? 60 : 45;
            pol.stallHardLimit = NEVER;
            pol.openTimeout = fast ? 30 : most ? 60 : 45;
        }
        return pol;
    }

    // the seconds an opening counts for: past the limit it goes on while data comes (a film's first seconds over a slow
    // connection), up to OPEN_MOST
    inline double opening(double sinceOpen, const Flow &flow, const stability::Policy &pol, double now) {
        return sinceOpen >= OPEN_MOST || !flow.arriving(now) ? sinceOpen : std::min(sinceOpen, pol.openTimeout);
    }
}

#endif // PS4IPTV_UI2_PATIENCE_H
