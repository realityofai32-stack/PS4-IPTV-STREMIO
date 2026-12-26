// UI7: which pictures of a stream are the one before once more, and the film's own times (player/enhance/repeats.h)
#include <cmath>
#include <cstdint>
#include <vector>

#include "check.h"
#include "player/enhance/repeats.h"

using namespace enhance;

namespace {
    struct Heard {
        int kept = 0, left = 0, unknownKept = 0;
        double least = 9, most = 0, moved = 0;     // steps between kept pictures while a film is known, and the times moved
        double fps = 0;
        uint64_t found = 0;
    };

    struct Noise {
        uint32_t v = 7;

        double next() {
            v = v * 1664525u + 1013904223u;
            return (double) (v >> 8) / (1 << 24);
        }
    };

    // `seconds` of film pictures at `film` a second in a stream of `stream`; lively: how much they differ (worst block)
    void run(Repeats &r, Heard &h, double film, double stream, double seconds, double lively, double &from, bool rounded = true) {
        static Noise noise;
        long shown = from == 0 ? -1 : (long) std::floor((from - 1 / stream) * film + 0.13);
        double last = -1;
        const int count = (int) (seconds * stream);
        for (int i = 0; i < count; i++) {
            const double exact = from + i / stream, t = rounded ? std::round(exact * 1000) / 1000 : exact;
            const long now = (long) std::floor(exact * film + 0.13);
            Likeness l;
            const bool first = i == 0 && from == 0;
            if (now == shown && film < stream) {
                l.worst = 1.5 + noise.next() * lively * 0.08;
                l.mean = 0.02 + 0.2 * noise.next();
            } else {
                l.worst = lively * (0.6 + 0.8 * noise.next());
                l.mean = l.worst / 15;
            }
            shown = now;
            const bool was = r.known();
            const Repeats::Verdict v = r.add(t, l, first);
            if (v.repeat) {
                h.left++;
                continue;
            }
            h.kept++;
            if (was && r.known() && last >= 0) {
                h.least = std::min(h.least, v.time - last);
                h.most = std::max(h.most, v.time - last);
                h.moved = std::max(h.moved, std::fabs(v.time - t));
            }
            last = v.time;
        }
        from += count / stream;
        h.fps = r.fps();
        h.found = r.found();
    }
}

TEST(repeats_likeness_reads_blocks) {
    Buffer a, b;
    CHECK(a.resize(320, 180) && b.resize(320, 180));
    for (int y = 0; y < 180; y++) {
        for (int x = 0; x < 320; x++) {
            a.image().p[0].row(y)[x] = b.image().p[0].row(y)[x] = (uint8_t) (x * 3 + y);
        }
    }
    CHECK(likeness(a.image().p[0], b.image().p[0]).worst == 0);
    for (int y = 32; y < 48; y++) {
        for (int x = 64; x < 80; x++) {
            b.image().p[0].row(y)[x] ^= 16;
        }
    }
    const Likeness l = likeness(a.image().p[0], b.image().p[0]);
    CHECK(l.worst == 16 && std::fabs(l.mean - 16.0 / (20 * 11)) < 1e-9);
    CHECK(likeness(Plane(), a.image().p[0]).worst == 255);
}

TEST(repeats_film_gets_its_own_times_back) {
    struct Case {
        double film, stream, after;     // seconds until it is known
    };
    for (const Case &c: std::vector<Case>{{24000 / 1001.0, 25, 4}, {24, 25, 4}, {24000 / 1001.0, 30000 / 1001.0, 1}, {24, 30, 1},
                                          {25, 30, 1.2}, {25, 30000 / 1001.0, 1.2}, {24000 / 1001.0, 50, 0.5}, {25, 50, 0.5},
                                          {24000 / 1001.0, 60000 / 1001.0, 0.5}, {24, 60, 0.5}, {25, 60, 0.5},
                                          {30000 / 1001.0, 60000 / 1001.0, 0.5}, {30, 60, 0.5}}) {
        for (const bool rounded: {true, false}) {
            Repeats r;
            Heard learning, h;
            double at = 0;
            run(r, learning, c.film, c.stream, c.after, 60, at, rounded);
            CHECK(r.known());
            run(r, learning, c.film, c.stream, 2, 60, at, rounded);     // 24 or 25: both fit at first
            run(r, h, c.film, c.stream, 20, 60, at, rounded);
            const double step = 1 / c.film;
            if (!(std::fabs(h.fps / c.film - 1) < 0.002 && h.least > step * 0.93 && h.most < step * 1.07)) {
                printf("    %.3f in %.3f: %.3f, steps %.4f to %.4f, found %d\n", c.film, c.stream, h.fps, h.least, h.most, (int) h.found);
            }
            CHECK(std::fabs(h.fps / c.film - 1) < 0.002);
            CHECK(h.least > step * 0.93 && h.most < step * 1.07);
            CHECK(std::abs(h.kept - (int) std::lround(20 * c.film)) <= 1);
            CHECK(h.moved < 0.8 / c.stream);     // sound and picture stay together
        }
    }
}

TEST(repeats_true_streams_are_left_alone) {
    for (const double fps: {24000 / 1001.0, 24.0, 25.0, 30000 / 1001.0, 30.0, 50.0, 60000 / 1001.0, 60.0}) {
        for (const double lively: {3.0, 9.0, 15.0, 60.0, 120.0}) {
            Repeats r;
            Heard h;
            double at = 0;
            run(r, h, fps, fps, 20, lively, at);
            CHECK(!r.known() && h.left == 0 && h.found == 0);
        }
    }
    // animation drawn on twos keeps its times: no film rate explains 12 a second
    Repeats r;
    Heard h;
    double at = 0;
    run(r, h, 12, 24, 20, 60, at);
    CHECK(h.left == 0 && !r.known());
}

TEST(repeats_film_ends_and_begins_again) {
    Repeats r;
    double at = 0;
    Heard film, advert, again;
    run(r, film, 25, 50, 5, 60, at);
    CHECK(r.known() && film.left > 110);
    run(r, advert, 50, 50, 5, 60, at);          // true 50 pictures a second
    CHECK(!r.known() && advert.left <= 3);
    run(r, again, 25, 50, 12, 60, at);
    CHECK(r.known() && again.left > 180);
    // little moves: the film's clock goes on
    Heard quiet;
    run(r, quiet, 25, 50, 5, 4, at);
    CHECK(r.known() && std::abs(quiet.kept - 125) <= 2 && quiet.most < 0.045);
    // a seek
    const Repeats::Verdict v = r.add(900, Likeness(), true);
    CHECK(!v.repeat && v.time == 900 && !r.known() && r.fps() == 0);
}
