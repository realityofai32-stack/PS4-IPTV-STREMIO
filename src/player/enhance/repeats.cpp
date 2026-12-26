#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <emmintrin.h>

#include "repeats.h"

namespace enhance {

    Likeness likeness(const Plane &a, const Plane &b) {
        Likeness l;
        if (a.data == nullptr || b.data == nullptr || a.width != b.width || a.height != b.height || a.width < 16 || a.height < 16) {
            l.worst = l.mean = 255;
            return l;
        }
        const int step = a.height > 1088 ? 8 : 4, columns = a.width / 16, bands = a.height / 16;
        static thread_local uint32_t sums[512];
        const int n = std::min(columns, 512);
        uint64_t all = 0;
        uint32_t worst = 0;
        for (int band = 0; band < bands; band++) {
            std::fill(sums, sums + n, 0);
            for (int y = 0; y < 16; y += step) {
                const uint8_t *ra = a.row(band * 16 + y), *rb = b.row(band * 16 + y);
                for (int x = 0; x < n; x++) {
                    const __m128i s = _mm_sad_epu8(_mm_loadu_si128((const __m128i *) (ra + x * 16)),
                                                   _mm_loadu_si128((const __m128i *) (rb + x * 16)));
                    sums[x] += (uint32_t) (_mm_cvtsi128_si32(s) + _mm_extract_epi16(s, 4));
                }
            }
            for (int x = 0; x < n; x++) {
                all += sums[x];
                worst = std::max(worst, sums[x]);
            }
        }
        const double block = 16.0 * (16 / step);
        l.worst = worst / block;
        l.mean = (double) all / (block * n * std::max(1, bands));
        return l;
    }

    void Repeats::forget() {
        for (auto &r: scores) {
            r.fill(Score());
        }
        rate = -1;
        wrong = 0;
    }

    void Repeats::reset() {
        forget();
        worstCount = worstNext = 0;
        look = Look::Unsure;
        interval = 0;
        started = false;
    }

    bool Repeats::begins(double from, double to, double phase, double length) {
        return std::floor((to - phase) / length) > std::floor((from - phase) / length);
    }

    // A repeated picture differs by what the encoder did to it (seen on H.264 of 4.5 Mbit/s: worst block 1.8 to 7.3, mean
    // at most 0.21), a film's next one by far more wherever anything moves (worst block 33 and more). What counts is how
    // it compares with the livelier of the pictures before it; where little moves nothing is said.
    Repeats::Look Repeats::judge(const Likeness &like) {
        std::array<double, 16> s = worsts;
        const int n = worstCount;
        double lively = 0;
        if (n >= 4) {
            std::nth_element(s.begin(), s.begin() + n * 3 / 4, s.begin() + n);
            lively = s[(size_t) (n * 3 / 4)];
        }
        worsts[(size_t) worstNext] = like.worst;
        worstNext = (worstNext + 1) % (int) worsts.size();
        worstCount = std::min(worstCount + 1, (int) worsts.size());
        if (lively >= 12 && like.worst < 0.15 * lively && like.mean < 0.8) {
            return Look::Same;
        }
        return like.worst >= 12 && like.worst >= 0.3 * lively ? Look::Other : Look::Unsure;
    }

    void Repeats::learn(double from, double to, Look seen) {
        const float fade = (float) std::exp2(-(to - from) / (to - from < 0.027 ? HALF_LIFE_FAST : HALF_LIFE));
        const double edge = 0.08 * (to - from);
        for (size_t r = 0; r < RATES.size(); r++) {
            for (int p = 0; p < PHASES; p++) {
                Score &s = scores[r][(size_t) p];
                s.same *= fade;
                s.sameWrong *= fade;
                s.other *= fade;
                s.otherWrong *= fade;
                // A film picture that begins right at an edge between two stream pictures may be in either (times rounded
                // to milliseconds, before the conversion or after it). Such pictures are judged together, up to the
                // next edge that is clear: as many of them must differ as film pictures begin
                const double at = RATES[r] * p / PHASES;
                if (s.looked == 0) {
                    s.since = from;
                    s.others = s.clear = 0;
                }
                s.looked++;
                s.others += seen == Look::Other;
                s.clear += seen != Look::Unsure;
                if (s.looked < 8 && begins(to - base - edge, to - base + edge, at, RATES[r])) {
                    continue;
                }
                const int due = (int) (std::floor((to - base - at) / RATES[r]) - std::floor((s.since - base - at) / RATES[r]));
                if (s.clear == s.looked) {
                    const int same = s.looked - s.others;
                    s.other += (float) std::min(s.others, due);
                    s.same += (float) std::min(same, s.looked - due);
                    s.sameWrong += (float) std::max(0, s.others - due);
                    s.otherWrong += (float) std::max(0, due - s.others);
                }
                s.looked = 0;
            }
        }
    }

    // the rate and phase that explain the most; the middle of the phases that do equally well
    void Repeats::choose(double stream) {
        int best = -1;
        double bestShare = 0, bestPhase = 0, mine = 0, myPhase = 0;
        for (size_t r = 0; r < RATES.size(); r++) {
            if (RATES[r] < stream * 1.02) {
                continue;   // the stream is no faster than it
            }
            float top = -1;
            for (const Score &s: scores[r]) {
                top = std::max(top, s.same + s.other - s.sameWrong - s.otherWrong);
            }
            // phases near the best one, as a direction on the circle
            double x = 0, y = 0;
            float same = 0, sameWrong = 0, right = 0, otherWrong = 0;
            int n = 0;
            for (int p = 0; p < PHASES; p++) {
                const Score &s = scores[r][(size_t) p];
                if (s.same + s.other - s.sameWrong - s.otherWrong < top - 0.5f) {
                    continue;
                }
                x += std::cos(2 * M_PI * p / PHASES);
                y += std::sin(2 * M_PI * p / PHASES);
                same += s.same;
                sameWrong += s.sameWrong;
                otherWrong += s.otherWrong;
                right += s.same + s.other;
                n++;
            }
            if (n == 0 || right <= 0) {
                continue;
            }
            double angle = std::atan2(y, x);
            const double at = (angle < 0 ? angle + 2 * M_PI : angle) / (2 * M_PI) * RATES[r];
            // a rate the stream repeats evenly (25 in 50, 30 in 60) comes first while others explain as much
            const double even = std::fabs(RATES[r] / stream - std::round(RATES[r] / stream)) < 0.02 ? 0.004 : 0;
            const double share = right / (right + sameWrong + otherWrong) + even;
            if ((int) r == rate) {
                mine = share;
                myPhase = at;
            }
            // the repeats themselves must be where the rate has them, not only the many pictures that differ
            if (same / n < REPEATS || share < AGREE || same < 0.8 * (same + sameWrong + otherWrong) || share <= bestShare) {
                continue;
            }
            best = (int) r;
            bestShare = share;
            bestPhase = at;
        }
        if (best >= 0 && (rate < 0 || (best != rate && bestShare > mine + 0.008))) {
            locks += rate < 0;
            rate = best;
            phase = bestPhase;
            wrong = 0;
            index = (long) std::floor((lastShown - base - phase) / RATES[(size_t) rate] + 0.25);
        } else if (rate >= 0 && mine > 0) {
            // 24 and 23.976 (and 30 and 29.97) are told apart by nothing but a slow drift: the phase follows it
            phase += std::remainder(myPhase - phase, RATES[(size_t) rate]) * 0.06;
        }
    }

    Repeats::Verdict Repeats::add(double time, const Likeness &like, bool first) {
        Verdict v;
        v.time = time;
        if (first || !started) {
            reset();
            started = true;
            base = last = lastShown = time;
            return v;
        }
        const double gone = time - last, before = last;
        interval = interval > 0 ? interval + (gone - interval) * 0.1 : gone;
        look = judge(like);
        last = time;
        if (interval <= 0 || 1 / interval > STREAM_MOST) {
            return v;
        }
        learn(before, time, look);
        const bool was = known();
        if (known()) {
            const double length = RATES[(size_t) rate];
            const bool next = begins(before - base, time - base, phase, length);
            if (look == Look::Same) {
                wrong = 0;      // it still repeats, if not to the picture where expected
            } else if (look == Look::Other && !next) {
                wrong++;
            }
            if (wrong >= 3) {
                forget();   // true pictures where the film would repeat
            }
        }
        choose(interval);
        if (!known()) {
            v.time = was ? std::max(time, lastShown + interval * 0.5) : time;
            lastShown = v.time;
            return v;
        }
        const double length = RATES[(size_t) rate];
        const double at = time - base - phase;
        long now = (long) std::floor(at / length);
        if (!was) {
            index = look == Look::Same ? now : now - 1;     // this one repeats already, or is shown
        }
        if (look == Look::Other && now <= index) {
            // it differs although its film picture should be on already: the phase is a little early (or the film ended,
            // see `wrong`). It is that film's next one
            const double early = (double) (index + 1) * length - at;
            if (early <= interval * 0.75) {
                now = index + 1;
                phase -= early * 0.5;
            }
        }
        // it looks repeated (or little moves) and the next film picture is only just due: the stream's next one is it. A
        // film picture that is due and looks like the one before is a still moment: it is shown, on the film's clock
        const bool wait = look != Look::Other && now > index && at - (double) now * length < std::min(0.3 * interval, 0.9 * (length - interval));
        if (now <= index || wait) {
            if (look != Look::Other) {
                dropped++;
                v.repeat = true;
                return v;
            }
            v.time = std::max(time, lastShown + interval * 0.5);
            lastShown = v.time;
            return v;
        }
        // a film picture appears in the stream up to one interval after its own time: half of one on average. What the
        // phase learns is given back little by little, never as a step
        const double due = base + phase + (double) now * length + interval * 0.5;
        const double even = lastShown + (double) (now - index) * length, off = due - even;
        index = now;
        v.time = std::fabs(off) < interval ? even + std::clamp(off * 0.2, -0.0025, 0.0025)
                                           : std::max(due, lastShown + length * 0.3);
        lastShown = v.time;
        return v;
    }
}
