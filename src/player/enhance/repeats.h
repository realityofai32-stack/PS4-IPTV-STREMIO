// UI7: film in a faster stream. IPTV services often send 24 or 25 pictures a second of film as 25, 30, 50 or 60: some
// source pictures are the one before once more (encoded again, so never equal to the byte). Smoothing made of them
// "stands still, then twice as fast": a halt once a second (24 in 25), five times a second (24 in 30), or nothing at all
// (50 and 60 count as smooth already). Before anything is made between pictures the repeated ones are left out and the
// others get their film's own even times back.
//
//   likeness()  how different two source pictures are: the most different block of 16x16, and the mean
//   Repeats     follows the film's clock from it. A film rate (24000/1001, 24, 25, 30000/1001, 30) below the stream's is
//               believed when the pictures that differ and those that repeat fall where that rate has them, for a while
//               and at least REPEATS times; it is dropped as soon as pictures differ where they should repeat (true 50
//               or 60 pictures a second, an advertisement). Until then, and without one, nothing is changed.
//
// Host-testable, no state shared. mpv's thread only (session.cpp).

#ifndef PS4IPTV_PLAYER_ENHANCE_REPEATS_H
#define PS4IPTV_PLAYER_ENHANCE_REPEATS_H

#include <array>
#include <cstdint>

#include "image.h"

namespace enhance {

    struct Likeness {
        double worst = 0;   // the most different 16x16 block: mean difference of its pixels (0..255)
        double mean = 0;    // of all pixels looked at
    };

    // Reads every 4th row (larger than 1080p: every 8th): enough for a block to be seen, a fraction of a millisecond
    Likeness likeness(const Plane &a, const Plane &b);

    class Repeats {
    public:
        struct Verdict {
            bool repeat = false;   // the picture before once more: leave it out
            double time = 0;       // else: when it is shown (the stream's own time while no film is known)
        };

        // a picture of the stream; like: how it differs from the last one that was NOT left out. first: there is none
        // (the start, a seek, a gap)
        Verdict add(double time, const Likeness &like, bool first);

        void reset();

        bool known() const { return rate >= 0; }

        // the film's pictures a second; 0: not known
        double fps() const { return known() ? 1 / RATES[(size_t) rate] : 0; }

        uint64_t leftOut() const { return dropped; }   // since it was made

        uint64_t found() const { return locks; }       // times a film was believed

        // how a picture compares with those before it
        enum class Look { Same, Other, Unsure };

        Look lastLook() const { return look; }

    private:
        static constexpr std::array<double, 5> RATES = {1001.0 / 24000, 1.0 / 24, 1.0 / 25, 1001.0 / 30000, 1.0 / 30};
        static constexpr int PHASES = 48;
        static constexpr double HALF_LIFE = 6;      // seconds an observation counts half
        static constexpr double HALF_LIFE_FAST = 1.5;   // ... of a stream of 40 or more a second (it repeats all the time)
        static constexpr double REPEATS = 2.6;      // of them seen where the rate has them (they fade with HALF_LIFE)
        static constexpr double AGREE = 0.9;        // share of what was seen that must fit
        static constexpr double STREAM_MOST = 62;   // pictures a second of the stream

        // what a rate with its film pictures beginning at one phase explains (fading sums)
        struct Score {
            float same = 0, sameWrong = 0, other = 0, otherWrong = 0;   // "same"/"other" as predicted, right or wrong
            double since = 0;           // pictures judged together (learn()): from here,
            int looked = 0, others = 0, clear = 0;   // so many, so many that differ, so many that say anything
        };

        // a film picture begins in (from, to]
        static bool begins(double from, double to, double phase, double length);

        Look judge(const Likeness &like);

        void learn(double from, double to, Look seen);

        void choose(double stream);

        void forget();

        std::array<std::array<Score, PHASES>, RATES.size()> scores{};
        std::array<double, 16> worsts{};
        int worstCount = 0, worstNext = 0;
        Look look = Look::Unsure;
        double base = 0;            // phases count from here
        double last = 0;            // the stream's last picture
        double lastShown = 0;       // the time given to the last one kept
        double interval = 0;        // the stream's own, smoothed
        double phase = 0;           // of the believed film, seconds from base
        long index = 0;             // of the film's picture shown last
        int rate = -1;
        int wrong = 0;              // pictures that differed where they should repeat, since the last one that did repeat
        bool started = false;
        uint64_t dropped = 0, locks = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_REPEATS_H
