// UI5: which engine drew each made picture that reached the player, noted for the Validation's playing steps
// (console_test_screen.cpp): where the missed ones were. The film steps play reels of real film scenes; with the reel's
// table (bench/film_table.h) the notes say what a viewer saw, scene by scene, without reading back or comparing a picture
// while it plays.
//
// Armed only by such steps. Unarmed, note() is one atomic load; armed, it writes 16 bytes into memory reserved before.
#ifndef PS4IPTV_PLAYER_ENHANCE_PAIR_TRACE_H
#define PS4IPTV_PLAYER_ENHANCE_PAIR_TRACE_H

#include <atomic>
#include <cstddef>
#include <mutex>
#include <vector>

namespace enhance {
    namespace pairtrace {

        enum class Shown : int {
            Native4,      // made by NATIVE4's engine
            Selection,    // made by the Selection engine
            Repeated,     // not made in time: the nearer source instead (a missed picture)
            Kept          // a cut, or too little in common: the nearer source on purpose
        };

        struct Note {
            double pairTime = 0;   // the media time of the pair's first source
            Shown shown = Shown::Native4;
        };

        struct Trace {
            std::atomic<bool> armed{false};
            std::mutex mutex;
            std::vector<Note> notes;
        };

        inline Trace &trace() {
            static Trace t;
            return t;
        }

        inline void arm(size_t most) {
            Trace &t = trace();
            std::lock_guard<std::mutex> l(t.mutex);
            t.notes.clear();
            t.notes.reserve(most);
            t.armed.store(true);
        }

        inline void note(double pairTime, Shown shown) {
            Trace &t = trace();
            if (!t.armed.load(std::memory_order_relaxed)) {
                return;
            }
            std::lock_guard<std::mutex> l(t.mutex);
            if (t.notes.size() < t.notes.capacity()) {
                t.notes.push_back({pairTime, shown});
            }
        }

        // the notes (and disarms)
        inline std::vector<Note> take() {
            Trace &t = trace();
            std::lock_guard<std::mutex> l(t.mutex);
            t.armed.store(false);
            return std::move(t.notes);
        }
    }
}

#endif // PS4IPTV_PLAYER_ENHANCE_PAIR_TRACE_H
