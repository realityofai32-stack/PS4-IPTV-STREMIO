// SPDX-License-Identifier: GPL-3.0-only
// UI10: a video shown at its own rate keeps its rhythm on the screen (host-testable, no system calls).
//
// A picture is handed over at its time and appears at the screen's next refresh. Matroska rounds a picture's time to a
// millisecond (33, 67, 100, ...), so when a film happens to begin close to the moment of a refresh, some of its pictures
// come just before it and others just after: held for one or three refreshes instead of two, for as long as the video
// lasts. Where a film begins is chance: fix1-water-native had 0 such pictures in the runs before and 13 % in the UI9A
// console run.
//
// So a picture whose time lies within BAND of a refresh goes to the one its predecessors' rhythm asks for. Only for a
// video whose pictures stay for a whole number of refreshes, or two of them together (30 and 24 pictures a second at
// 59.94 Hz, 25 at 50 Hz), and only from 1.5 refreshes a picture on: what motion smoothing makes (a picture for every
// refresh) is never touched. A picture moves by at most BAND + BEFORE.
#ifndef V7_NATIVE_STEADY_H
#define V7_NATIVE_STEADY_H

#include <cmath>
#include <cstdint>

namespace native {

    class SteadyRhythm {
    public:
        static constexpr double BAND = 0.003;       // s on either side of a refresh
        static constexpr double BEFORE = 0.0015;    // s before a refresh a picture is handed over to be on it
        static constexpr double AFTER = 0.001;      // s after one, to be on the next
        static constexpr double WHOLE = 0.15;       // refreshes: this close to a whole number
        static constexpr double LEAST = 1.5;        // refreshes a picture
        static constexpr double MOST = 12;          // a longer time between two pictures is a pause or a seek

        // until: when the picture is to be handed over; blank: when refresh number `count` was; period: s between two
        // refreshes. The time to hand it over instead
        double adjust(double until, double blank, uint64_t count, double period) {
            asked = until;
            if (!(until > 0) || !(blank > 0) || !(period > 0.004) || !(period < 0.05) || std::fabs(until - blank) > 1) {
                return until;
            }
            const double place = (until - blank) / period, whole = std::floor(place), part = place - whole;
            const int64_t next = (int64_t) count + (int64_t) whole + 1;   // the refresh it would appear at
            for (int m = 1; m <= 2; m++) {
                const Shown &h = before[m - 1];
                if (h.count == 0) {
                    break;
                }
                const double step = (until - h.until) / period, n = std::round(step);
                if (step < LEAST * m || step > MOST) {
                    break;
                }
                if (std::fabs(step - n) > WHOLE) {
                    continue;
                }
                const int64_t wanted = (int64_t) h.count + (int64_t) n;
                if (wanted == next - 1 && part * period < BAND) {
                    moved++;
                    return blank + whole * period - BEFORE;
                }
                if (wanted == next + 1 && (1 - part) * period < BAND) {
                    moved++;
                    return blank + (whole + 1) * period + AFTER;
                }
                break;
            }
            return until;
        }

        // the picture adjust() was asked for last appeared at refresh `count`
        void shown(uint64_t count) {
            if (!(asked > 0)) {
                before[0] = before[1] = Shown();
                return;
            }
            before[1] = before[0];
            before[0] = {asked, count};
        }

        // nothing is known about the picture before (none, left out, failed)
        void reset() { before[0] = before[1] = Shown(); }

        uint64_t count() const { return moved; }

    private:
        struct Shown {
            double until = 0;
            uint64_t count = 0;
        };

        Shown before[2];
        double asked = 0;
        uint64_t moved = 0;
    };
}

#endif
