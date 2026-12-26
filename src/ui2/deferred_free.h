// Pictures that are no longer shown, given back together (host-testable, no GL).
//
// Giving back one texture makes the main thread wait until the graphics processor has finished every picture sent
// (native::glshim release -> TextureMemory::settle); the ones after it in the same pass wait for nothing. While the
// viewer scrolls, the image cache drops a few textures in many passes: a wait in each. Here they are kept and given back
// in one batch when nothing moves. The memory stays bounded: a batch goes at once when MAX_BYTES wait, when the oldest
// waited MAX_AGE, before a film opens and at the end of the app.

#ifndef PS4IPTV_UI2_DEFERRED_FREE_H
#define PS4IPTV_UI2_DEFERRED_FREE_H

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace ui2 {

    class DeferredFree {
    public:
        static constexpr int64_t MAX_BYTES = 16ll * 1024 * 1024;
        static constexpr double MAX_AGE = 3.0;     // seconds
        static constexpr double QUIET = 0.15;      // seconds without movement

        struct Stats {
            uint64_t batches = 0, freed = 0;
            int64_t pendingBytes = 0, worstBytes = 0;
        };

        void add(int64_t bytes, std::function<void()> free) {
            waiting.push_back(std::move(free));
            s.pendingBytes += bytes;
            s.worstBytes = std::max(s.worstBytes, s.pendingBytes);
        }

        // once a pass; moving: something on screen moves (or a button is held). true: a batch went
        bool tick(double now, bool moving) {
            if (moving) {
                lastMoving = now;
            }
            if (waiting.empty()) {
                since = -1;
                return false;
            }
            if (since < 0) {
                since = now;
            }
            if (s.pendingBytes < MAX_BYTES && now - since < MAX_AGE && now - lastMoving < QUIET) {
                return false;
            }
            flush();
            return true;
        }

        void flush() {
            std::vector<std::function<void()>> all;
            all.swap(waiting);   // a release may drop more: they wait for the next batch
            s.pendingBytes = 0;
            since = -1;
            for (auto &f: all) {
                f();
            }
            s.freed += all.size();
            s.batches += all.empty() ? 0 : 1;
        }

        size_t count() const { return waiting.size(); }

        const Stats &stats() const { return s; }

    private:
        std::vector<std::function<void()>> waiting;
        Stats s;
        double since = -1, lastMoving = -1e9;
    };
}

#endif // PS4IPTV_UI2_DEFERRED_FREE_H
