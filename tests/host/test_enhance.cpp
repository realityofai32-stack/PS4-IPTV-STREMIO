// Video processing (src/player/enhance): NG18 Picture Restoration's promises (through the processor's twin of its GPU
// program), and motion interpolation on scenes whose true middle picture is known. Correctness only: nothing here says how fast a PS4 is.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <vector>

#include "check.h"
#include "../../src/player/enhance/image.h"
#include "../../src/player/enhance/kernels.h"
#include "../../src/player/enhance/motion.h"
#include "../../src/player/enhance/presets.h"
#include "../../src/player/enhance/refresh.h"
#include "../../src/player/enhance/restoration.h"
#include "../../src/player/enhance/select_budget.h"
#include "../../src/player/enhance/session.h"
#include "../../src/storage/settings_store.h"

using namespace enhance;

namespace {

    struct Rng {
        uint32_t s = 12345;

        uint32_t next() {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            return s;
        }
    };

    // smooth noise that never repeats
    double lattice(int x, int y) {
        uint32_t k = (uint32_t) x * 374761393u + (uint32_t) y * 668265263u;
        k = (k ^ (k >> 13)) * 1274126177u;
        return (double) ((k ^ (k >> 16)) & 1023) / 1023.0;
    }

    double noise(double x, double y, double size) {
        x /= size;
        y /= size;
        int ix = (int) std::floor(x), iy = (int) std::floor(y);
        double fx = x - ix, fy = y - iy;
        fx = fx * fx * (3 - 2 * fx);
        fy = fy * fy * (3 - 2 * fy);
        double top = lattice(ix, iy) * (1 - fx) + lattice(ix + 1, iy) * fx;
        double bottom = lattice(ix, iy + 1) * (1 - fx) + lattice(ix + 1, iy + 1) * fx;
        return top * (1 - fy) + bottom * fy;
    }

    bool periodicWorld = false;

    // the same point has the same value in every picture
    int world(double x, double y) {
        if (!periodicWorld) {
            return 30 + (int) std::lround(90 * noise(x, y, 37) + 60 * noise(x + 500, y, 11) + 30 * noise(x, y + 900, 5));
        }
        // repeats (almost) every 103 pixels sideways, like a fence
        double v = 120 + 40 * std::sin(x * 0.061 + 0.3 * std::sin(y * 0.02)) + 35 * std::sin(y * 0.083 + x * 0.017)
                   + 15 * std::sin(x * 0.37) * std::cos(y * 0.29);
        return std::max(20, std::min(230, (int) std::lround(v)));
    }

    void paint(const Image &img, double offsetX, double offsetY) {
        for (int y = 0; y < img.height(); y++) {
            for (int x = 0; x < img.width(); x++) {
                img.p[0].row(y)[x] = (uint8_t) world(x + offsetX, y + offsetY);
            }
        }
        for (int c = 1; c < 3; c++) {
            for (int y = 0; y < img.p[c].height; y++) {
                for (int x = 0; x < img.p[c].width; x++) {
                    img.p[c].row(y)[x] = (uint8_t) (128 + (world((x * 2 + offsetX) * (c == 1 ? 1.0 : 0.7), y * 2 + offsetY) - 120) / 4);
                }
            }
        }
    }

    void disc(const Image &img, double cx, double cy, double r, int value) {
        for (int y = 0; y < img.height(); y++) {
            for (int x = 0; x < img.width(); x++) {
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) {
                    img.p[0].row(y)[x] = (uint8_t) value;
                }
            }
        }
    }

    double meanError(const Plane &a, const Plane &b, int border) {
        double sum = 0;
        long n = 0;
        for (int y = border; y < a.height - border; y++) {
            for (int x = border; x < a.width - border; x++) {
                sum += std::abs(a.row(y)[x] - b.row(y)[x]);
                n++;
            }
        }
        return sum / (double) n;
    }

    int countAbove(const Plane &p, int limit) {
        int n = 0;
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                n += p.row(y)[x] > limit;
            }
        }
        return n;
    }
}

TEST(enhance_image_limits) {
    Buffer b;
    CHECK(!b.resize(32, 720) && !b.image().valid());
    CHECK(!b.resize(3840, 2160) && !b.image().valid());
    CHECK(b.resize(1919, 1079) && b.image().valid() && b.image().p[1].width == 960 && b.image().p[2].height == 540);
    Image bad = b.image();
    bad.p[1].stride = 10;
    CHECK(!bad.valid());
    bad = b.image();
    bad.p[0].stride = -1920;
    CHECK(!bad.valid());
}

namespace {

    constexpr Quality ALL_QUALITIES[] = {Quality::Low, Quality::Medium, Quality::High};

    // a pair of pictures with what the pipeline keeps for them
    struct Pair {
        PairMotion motion;
        Pyramid small[2];

        bool resize(int w, int h) {
            return motion.resize(w, h) && small[0].resize(w, h) && small[1].resize(w, h);
        }

        bool analyse(const Image &a, const Image &b, Quality q, const Stop *stop = nullptr) {
            small[0].build(a.p[0]);
            small[1].build(b.p[0]);
            return motion.analyse(a, small[0], b, small[1], effortOf(q), stop);
        }
    };

    bool samePicture(const Image &a, const Image &b) {
        for (int c = 0; c < 3; c++) {
            for (int y = 0; y < a.p[c].height; y++) {
                if (!std::equal(a.p[c].row(y), a.p[c].row(y) + a.p[c].width, b.p[c].row(y))) {
                    return false;
                }
            }
        }
        return true;
    }
}

// NG18 Picture Restoration (restoration.h, restore.cl through its processor twin): what it promises
namespace {
    using restoration::Strength;

    Strength strongest(int w, int h) {
        restoration::Levels l;
        l.smooth = 3;
        l.block = 2;
        return restoration::strengthOf(l, w, h);
    }

    // NG18-FIX1: the whole restoration, its coarse colour stage too
    void restoreAll(const Image &in, const Image &out, const Strength &s) {
        restoration::Plane i[3], o[3];
        for (int c = 0; c < 3; c++) {
            i[c] = {in.p[c].data, in.p[c].stride};
            o[c] = {out.p[c].data, out.p[c].stride};
        }
        restoration::restorePicture(i, o, in.width(), in.height(), s);
    }

    void fill(const Image &img, const std::function<int(int, int)> &luma, int u = 128, int v = 128) {
        for (int y = 0; y < img.height(); y++) {
            for (int x = 0; x < img.width(); x++) {
                img.p[0].row(y)[x] = (uint8_t) std::max(0, std::min(255, luma(x, y)));
            }
        }
        for (int y = 0; y < img.p[1].height; y++) {
            memset(img.p[1].row(y), u, (size_t) img.p[1].width);
            memset(img.p[2].row(y), v, (size_t) img.p[2].width);
        }
    }

    double mean(const Plane &p) {
        double sum = 0;
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) sum += p.row(y)[x];
        }
        return sum / ((double) p.width * p.height);
    }

    // mean step across the 8-pixel grid beyond the mean step inside blocks (rows)
    double gridStep(const Plane &p) {
        double grid = 0, inside = 0;
        long g = 0, i = 0;
        for (int y = 0; y < p.height; y++) {
            for (int x = 8; x < p.width; x++) {
                const int d = std::abs(p.row(y)[x] - p.row(y)[x - 1]);
                if (x % 8 == 0) {
                    grid += d;
                    g++;
                } else {
                    inside += d;
                    i++;
                }
            }
        }
        return grid / g - inside / i;
    }
}

TEST(restoration_leaves_flat_areas_black_and_strong_edges_alone) {
    Buffer in, out;
    CHECK(in.resize(256, 128) && out.resize(256, 128));
    const Strength s = strongest(256, 128);
    for (int level: {16, 0, 128, 235}) {   // black, below black, grey, white: exactly as they are
        fill(in.image(), [level](int, int) { return level; });
        restoreAll(in.image(), out.image(), s);
        CHECK(meanError(in.image().p[0], out.image().p[0], 0) == 0 && meanError(in.image().p[1], out.image().p[1], 0) == 0);
    }
    // hard edges (captions, lines) between flat areas, at the strongest: not a pixel changes
    fill(in.image(), [](int x, int y) { return (x / 17 + y / 23) % 2 ? 200 : 30; });
    restoreAll(in.image(), out.image(), s);
    CHECK(meanError(in.image().p[0], out.image().p[0], 0) == 0);
    // grain (+-4 levels over a dark gradient): measured as grain, restored next to nothing
    Rng rng;
    fill(in.image(), [&rng](int x, int y) { return 30 + x / 37 + y / 51 + (int) (rng.next() % 9) - 4; });
    const restoration::Defects d = restoration::measure(in.image().p[0].data, in.image().p[0].stride, 256, 128);
    const restoration::Levels l = restoration::wanted(d, restoration::Levels());
    CHECK(d.grain >= 2.5 && l.smooth <= 1 && l.block == 0);
    restoreAll(in.image(), out.image(), restoration::strengthOf(l, 256, 128));
    CHECK(meanError(in.image().p[0], out.image().p[0], 0) < 0.05);
}

TEST(restoration_smooths_banding_without_moving_brightness) {
    // a dark gradient quantized to steps of one level every 24 pixels (what an encoder leaves of a sky in the dark), in a
    // 1080p picture (the radius follows the picture's width)
    Buffer in, out;
    CHECK(in.resize(1920, 64) && out.resize(1920, 64));
    fill(in.image(), [](int x, int) { return 20 + x / 24; });
    for (int smooth = 0; smooth <= 3; smooth++) {
        restoration::Levels l;
        l.smooth = smooth;
        restoreAll(in.image(), out.image(), restoration::strengthOf(l, 1920, 64));
        // a band's edge is seen as a line: a whole level within a few pixels. Averaged over the dither's 8x8 period
        // (what the eye does), the largest rise across 8 pixels: 1 for the bands, a third of a level for the ramp
        auto jump = [](const Plane &p) {
            std::vector<double> column((size_t) p.width);
            for (int x = 0; x < p.width; x++) {
                for (int y = 0; y < p.height; y++) column[x] += p.row(y)[x];
                column[x] /= p.height;
            }
            double most = 0;
            for (int x = 40; x + 16 < p.width - 40; x++) {
                double a = 0, b = 0;
                for (int i = 0; i < 8; i++) {
                    a += column[x + i];
                    b += column[x + 8 + i];
                }
                most = std::max(most, std::fabs(b - a) / 8);
            }
            return most;
        };
        const double before = jump(in.image().p[0]), after = jump(out.image().p[0]);
        CHECK(before > 0.9 && after < 0.6);                                            // no step left to see
        CHECK(std::fabs(mean(out.image().p[0]) - mean(in.image().p[0])) < 0.1);        // no brightness change
        CHECK(meanError(in.image().p[0], out.image().p[0], 0) < 0.8);                  // within a level
    }
}

TEST(restoration_removes_coding_blocks_where_they_are) {
    // 8x8 blocks, each a flat level near its neighbours (a starved encoder's dark wall)
    Buffer in, out;
    CHECK(in.resize(256, 128) && out.resize(256, 128));
    fill(in.image(), [](int x, int y) { return 40 + (int) std::lround(6 * noise(x / 8 * 8, y / 8 * 8, 40)); });
    restoration::Defects d = restoration::measure(in.image().p[0].data, in.image().p[0].stride, 256, 128);
    CHECK(d.valid && d.blocking > 0.14);
    const restoration::Levels l = restoration::wanted(d, restoration::Levels());
    CHECK(l.block == 2);
    restoreAll(in.image(), out.image(), restoration::strengthOf(l, 256, 128));
    CHECK(gridStep(out.image().p[0]) < gridStep(in.image().p[0]) / 3);
    CHECK(std::fabs(mean(out.image().p[0]) - mean(in.image().p[0])) < 0.1);
}

TEST(restoration_measures_clean_pictures_as_clean) {
    // detailed, noisy, unblocked pictures: no block level, no smoothing. NG18-FIX1: clean, nothing is done at all.
    Buffer in;
    CHECK(in.resize(320, 192));
    Rng rng;
    paint(in.image(), 3, 7);
    for (int y = 0; y < 192; y++) {
        for (int x = 0; x < 320; x++) {
            uint8_t &v = in.image().p[0].row(y)[x];
            v = (uint8_t) std::min(255, v + (int) (rng.next() % 7) - 3);   // camera noise
        }
    }
    const restoration::Defects d = restoration::measure(in.image().p[0].data, in.image().p[0].stride, 320, 192);
    CHECK(d.valid && d.blocking < 0.06 && d.flat < 0.2);
    const restoration::Levels l = restoration::wanted(d, restoration::Levels());
    CHECK(l.smooth == 0 && l.block == 0 && l.clean && !restoration::strengthOf(l, 320, 192).any());
    // and what the weakest strength (level 0 short of clean) changes in it is next to nothing
    restoration::Levels weakest = l;
    weakest.clean = false;
    Buffer out;
    CHECK(out.resize(320, 192));
    restoreAll(in.image(), out.image(), restoration::strengthOf(weakest, 320, 192));
    CHECK(meanError(in.image().p[0], out.image().p[0], 0) < 0.05);
}

TEST(restoration_strength_changes_slowly_and_one_step_at_a_time) {
    restoration::Defects clean, blocky;
    clean.valid = blocky.valid = true;
    clean.flat = 0.05;
    blocky.blocking = 0.3;
    blocky.flat = 0.7;
    restoration::Adaptive a;
    Strength s = a.next(blocky, 1920, 1080);   // the first picture sets it at once
    CHECK(a.levels().smooth == 3 && a.levels().block == 2 && s.block == 10 && s.radius == 20);
    // a picture or two of something else changes nothing
    for (int i = 0; i < 3; i++) a.next(clean, 1920, 1080);
    CHECK(a.levels().smooth == 3 && a.levels().block == 2);
    // a lasting change: down one step at a time, never two in fewer than STEP_PICTURES pictures
    int steps = 0, since = 4, last = a.levels().smooth + a.levels().block;   // 4 pictures so far
    for (int i = 0; i < 400; i++) {
        a.next(clean, 1920, 1080);
        const int now = a.levels().smooth + a.levels().block;
        since++;
        if (now != last) {
            CHECK(std::abs(now - last) <= 2 && since >= restoration::Adaptive::STEP_PICTURES);
            since = 0;
            steps++;
        }
        last = now;
    }
    CHECK(a.levels().smooth == 0 && a.levels().block == 0 && steps >= 2);
    // NG18-FIX1: down to clean footage: nothing to do (no work for the graphics processor), and from the start
    CHECK(a.levels().clean && !a.next(clean, 1920, 1080).any());
    restoration::Adaptive fresh;
    CHECK(!fresh.next(clean, 1920, 1080).any() && fresh.levels().clean);
    // ... left only after a lasting change, like any step
    restoration::Defects worse = clean;
    worse.flat = 0.3;
    int sinceClean = 0;
    while (fresh.levels().clean && sinceClean < 100) {
        fresh.next(worse, 1920, 1080);
        sinceClean++;
    }
    CHECK(sinceClean >= restoration::Adaptive::STEP_PICTURES - 1 && sinceClean < 100);   // the first counts
    // measurements on both sides of a threshold do not make it flip
    restoration::Adaptive b;
    restoration::Defects edge = clean;
    edge.blocking = 0.05;
    b.next(edge, 1920, 1080);
    int flips = 0, before = b.levels().block;
    for (int i = 0; i < 300; i++) {
        edge.blocking = i % 2 ? 0.045 : 0.065;   // around the way up (0.06), above the way back (0.04)
        b.next(edge, 1920, 1080);
        flips += b.levels().block != before;
        before = b.levels().block;
    }
    CHECK(flips <= 1);
    CHECK(!restoration::Strength().any() && strongest(1920, 1080).any());
    CHECK(restoration::strengthOf(restoration::Levels(), 704, 576).radius == 7);   // SD: the radius follows the size
}

// NG18-FIX1: the coarse colour stage: a colour blotch tens of pixels wide in a dark flat area is flattened, brightness,
// the mean colour and hard colour edges stay exactly as they are; faint real texture is not smoothed away
TEST(restoration_flattens_large_colour_blotches_only) {
    restoration::Levels most;
    most.smooth = 3;
    most.block = 2;
    for (int w: {1920, 960}) {
        Buffer in, out;
        CHECK(in.resize(w, 256) && out.resize(w, 256));
        fill(in.image(), [](int, int) { return 40; });
        const Plane &u = in.image().p[1];
        for (int y = 0; y < u.height; y++) {
            for (int x = 0; x < u.width; x++) {
                const double r2 = (x - w / 4.0) * (x - w / 4.0) + (y - 64.0) * (y - 64.0);
                u.row(y)[x] = (uint8_t) std::lround(128 + 4 * std::exp(-r2 / (2 * 12.0 * 12.0)));
            }
        }
        const Strength s = restoration::strengthOf(most, w, 256);
        CHECK(s.coarseOn());
        restoreAll(in.image(), out.image(), s);
        double before = 0, after = 0;
        for (int y = 60; y < 68; y++) {
            for (int x = w / 4 - 4; x < w / 4 + 4; x++) {
                before += u.row(y)[x];
                after += out.image().p[1].row(y)[x];
            }
        }
        CHECK(before / 64 - 128 > 3.9 && after / 64 - 128 < 3.0);   // the blotch's middle: 4 levels -> under 3
        CHECK(std::fabs(mean(out.image().p[1]) - mean(u)) < 0.01);  // the same colour on the whole
        CHECK(meanError(in.image().p[0], out.image().p[0], 0) == 0); // brightness untouched
    }
    // a hard colour edge over flat dark brightness: not a pixel changes
    Buffer in, out;
    CHECK(in.resize(512, 128) && out.resize(512, 128));
    fill(in.image(), [](int, int) { return 40; });
    for (int y = 0; y < in.image().p[1].height; y++) {
        for (int x = 0; x < in.image().p[1].width; x++) in.image().p[1].row(y)[x] = x < 100 ? 110 : 146;
    }
    restoreAll(in.image(), out.image(), restoration::strengthOf(most, 512, 128));
    CHECK(meanError(in.image().p[1], out.image().p[1], 0) == 0);
    // faint texture (+-1 level, as a stained wall in the dark) at the strongest smoothing: kept
    Rng rng;
    fill(in.image(), [&rng](int, int) { return 40 + (int) (rng.next() % 3) - 1; });
    restoration::Levels smooth;
    smooth.smooth = 3;
    Strength s = restoration::strengthOf(smooth, 512, 128);
    restoreAll(in.image(), out.image(), s);
    const double kept = meanError(in.image().p[0], out.image().p[0], 0);
    s.texture = s.colourTexture = 255;   // NG18: no texture gate
    restoreAll(in.image(), out.image(), s);
    CHECK(kept < 0.05 && meanError(in.image().p[0], out.image().p[0], 0) > 0.4);
}

TEST(enhance_motion_kernels_match_plain_code) {
    using namespace kernel;
    Rng rng;
    Buffer a, b;
    CHECK(a.resize(161, 139) && b.resize(161, 139));
    for (auto *q: {&a, &b}) {
        for (int y = 0; y < 139; y++) {
            for (int x = 0; x < 161; x++) {
                q->image().p[0].row(y)[x] = (uint8_t) (q == &a ? rng.next() >> 8 : (rng.next() >> 8) % 7 * 36);
            }
        }
    }
    auto pixel = [](const Plane &p, int x, int y) {
        return (int) p.row(clampi(y, 0, p.height - 1))[clampi(x, 0, p.width - 1)];
    };
    auto half = [&](const Plane &p, int x2, int y2) {
        const int x = x2 >> 1, y = y2 >> 1, hx = x2 & 1, hy = y2 & 1;
        return hx && hy ? (pixel(p, x, y) + pixel(p, x + 1, y) + pixel(p, x, y + 1) + pixel(p, x + 1, y + 1) + 2) / 4
                        : (pixel(p, x, y) + pixel(p, x + hx, y + hy) + 1) / 2;
    };
    int wrong = 0;
    for (int t = 0; t < 4000; t++) {   // also positions outside the picture
        const Plane &p = (t & 1 ? a : b).image().p[0];
        const int x2 = (int) (rng.next() % 380) - 30, y2 = (int) (rng.next() % 340) - 30, n = t & 2 ? 8 : 16;
        alignas(16) uint8_t block[16 * 16], tmp[AREA_BYTES], tmp2[AREA_BYTES];
        ptrdiff_t stride;
        if (n == 8) {
            fetch<8>(p, x2, y2, 16, block);
        } else {
            fetch<16>(p, x2, y2, 16, block);
        }
        {   // the sharper half pixels: across first, then down, rounded after each
            const int hx = x2 & 1, hy = y2 & 1;
            alignas(16) uint8_t sharp[16 * 16];
            if (n == 8) {
                fetchSharp<8>(p, x2, y2, 16, sharp);
            } else {
                fetchSharp<16>(p, x2, y2, 16, sharp);
            }
            auto mix = [](int a, int b, int c, int d) {
                const int x = (b + c + 1) / 2, y = (a + d + 1) / 2, v = x - y + 4;
                return clampi(x + (v >= 0 ? v / 8 : -((-v + 7) / 8)), 0, 255);
            };
            auto across = [&](int x, int y) {
                return hx ? mix(pixel(p, x - 1, y), pixel(p, x, y), pixel(p, x + 1, y), pixel(p, x + 2, y)) : pixel(p, x, y);
            };
            for (int j = 0; j < 16; j++) {
                for (int i = 0; i < n; i++) {
                    const int x = (x2 >> 1) + i, y = (y2 >> 1) + j;
                    wrong += sharp[16 * j + i] != (hy ? mix(across(x, y - 1), across(x, y), across(x, y + 1), across(x, y + 2))
                                                      : across(x, y));
                }
            }
        }
        const uint8_t *direct = n == 8 ? source<8>(p, x2, y2, 16, tmp2, stride) : source<16>(p, x2, y2, 16, tmp2, stride);
        for (int j = 0; j < 16; j++) {
            for (int i = 0; i < n; i++) {
                const int want = half(p, x2 + 2 * i, y2 + 2 * j);
                wrong += block[16 * j + i] != want || direct[j * stride + i] != want;
            }
        }
        const int ax = (int) (rng.next() % 140), ay = (int) (rng.next() % 120), limit = (int) (rng.next() % 30000);
        int want = 0;
        for (int j = 0; j < n; j++) {
            for (int i = 0; i < n; i++) {
                want += std::abs(pixel(a.image().p[0], ax + i, ay + j) - half(b.image().p[0], x2 + 2 * i, y2 + 2 * j));
            }
        }
        const uint8_t *q = area(a.image().p[0], ax, ay, n, n, tmp, stride);
        const Plane &other = b.image().p[0];
        const int got = n == 8 ? sadAt<8>(q, stride, other, x2, y2, 1 << 30) : sadAt<16>(q, stride, other, x2, y2, 1 << 30);
        const int part = n == 8 ? sadAt<8>(q, stride, other, x2, y2, limit) : sadAt<16>(q, stride, other, x2, y2, limit);
        wrong += got != want || (want < limit ? part != want : part < limit);   // stopped early: still above the limit
        {   // how much detail a block has, also blocks of one value and of the two extremes
            alignas(16) uint8_t own[20 * 16];
            const int kind = t % 5;
            for (int i = 0; i < 20 * 16; i++) {
                own[i] = (uint8_t) (kind == 0 ? rng.next() >> 8 : kind == 1 ? 255 : kind == 2 ? 0 : kind == 3 ? (i / 7 % 2 ? 255 : 0)
                                                                                                   : 100 + rng.next() % 3);
            }
            int sum = 0, off = 0;
            for (int j = 0; j < 16; j++) {
                for (int i = 0; i < 16; i++) {
                    sum += own[20 * j + i];
                }
            }
            for (int j = 0; j < 16; j++) {
                for (int i = 0; i < 16; i++) {
                    off += std::abs(own[20 * j + i] - (sum + 128) / 256);
                }
            }
            wrong += deviation16(own, 20) != off;
        }
    }
    CHECK(wrong == 0);
}

TEST(enhance_interpolation_follows_a_pan) {
    for (auto size: {std::pair<int, int>{640, 360}, {721, 403}}) {
        for (auto move: {std::pair<int, int>{6, 2}, {-38, 10}, {70, 0}, {-8, 4}, {115, -30}}) {
            if (move.first == 115 && size.first < 700) {
                continue;   // the widest search needs a picture that still overlaps
            }
            periodicWorld = move.first == -8;   // a repeated pattern: the short movement is the right one
            Buffer a, b, truth, out;
            CHECK(a.resize(size.first, size.second) && b.resize(size.first, size.second)
                  && truth.resize(size.first, size.second) && out.resize(size.first, size.second));
            Pair pair;
            CHECK(pair.resize(size.first, size.second));
            paint(a.image(), 0, 0);
            paint(b.image(), move.first, move.second);
            for (Quality q: ALL_QUALITIES) {
                CHECK(pair.analyse(a.image(), b.image(), q));
                for (double phase: {0.5, 0.2, 0.8}) {
                    paint(truth.image(), move.first * phase, move.second * phase);
                    CHECK(pair.motion.render(a.image(), b.image(), phase, out.image()));
                    const int border = std::max(80, std::abs(move.first) + 16);
                    double error = meanError(out.image().p[0], truth.image().p[0], border);
                    double repeat = meanError((phase <= 0.5 ? a : b).image().p[0], truth.image().p[0], border);
                    CHECK(error < 3.5 && error < repeat);
                    CHECK(meanError(out.image().p[1], truth.image().p[1], border / 2) < 2.0);
                }
            }
        }
    }
    periodicWorld = false;
}

// ---- patterns that repeat ---------------------------------------------------------------------------------------------
// In stripes, a fence or seats the place one repetition away matches as well as the right one. The right movement is
// the one that the rest of the picture follows, or else the shorter one; only where the match means something.

double lattice(int n) {
    uint32_t h = (uint32_t) n * 2654435761u;
    h = (h ^ h >> 15) * 2246822519u;
    return (double) (h >> 20) / 4095.0 - 0.5;
}

// smooth noise of +-1/2 without any repetition: details of about `size` pixels
double smoothNoise(double x, double y, double size) {
    const int ix = (int) std::floor(x / size), iy = (int) std::floor(y / size);
    double fx = x / size - ix, fy = y / size - iy;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto h = [](int a, int b) { return lattice(a * 7919 + b * 104729); };
    return (h(ix, iy) * (1 - fx) + h(ix + 1, iy) * fx) * (1 - fy)
           + (h(ix, iy + 1) * (1 - fx) + h(ix + 1, iy + 1) * fx) * fy;
}

// draws scene(x, y) as it looks after it has moved by `shift` (pixels of the full size); grey colours
template<typename Scene>
void paintScene(const Image &to, double shiftX, double shiftY, Scene scene, int noise = 0, uint32_t seed = 1) {
    for (int k = 0; k < 3; k++) {
        const Plane &p = to.p[k];
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                double v = 128;
                if (k == 0) {
                    v = scene(x - shiftX, y - shiftY, x, y);
                    if (noise > 0) {
                        seed = seed * 1103515245u + 12345u;
                        v += ((double) (seed >> 8 & 0xffff) / 65535.0 - 0.5) * 2 * noise;
                    }
                }
                p.row(y)[x] = (uint8_t) std::lround(std::min(255.0, std::max(0.0, v)));
            }
        }
    }
}

// the mean error of the picture between the two (best quality is checked last), inside [x0, x1) x [y0, y1)
template<typename Scene>
double patternError(int w, int h, double moveX, double moveY, Scene scene, Quality q, int noise, int x0, int y0, int x1,
                    int y1, double *repeat) {
    Buffer a, b, truth, out;
    for (Buffer *u: {&a, &b, &truth, &out}) {
        CHECK(u->resize(w, h));
    }
    paintScene(a.image(), 0, 0, scene, noise, 5);
    paintScene(b.image(), moveX, moveY, scene, noise, 99);
    paintScene(truth.image(), moveX / 2, moveY / 2, scene);
    Pair pair;
    CHECK(pair.resize(w, h) && pair.analyse(a.image(), b.image(), q)
          && pair.motion.render(a.image(), b.image(), 0.5, out.image()));
    auto error = [&](const Image &i) {
        double sum = 0;
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                sum += std::abs((int) i.p[0].row(y)[x] - (int) truth.image().p[0].row(y)[x]);
            }
        }
        return sum / ((double) (x1 - x0) * (y1 - y0));
    };
    *repeat = error(a.image());
    return error(out.image());
}

TEST(enhance_interpolation_takes_the_short_movement_of_a_pattern) {
    const double turn = 6.283185307179586;
    struct Case {
        int kind;                // 0 stripes, 1 seats
        double repeat, move, moveY;
    };
    // each of them once lost the pattern to a match one repetition away (error up to 57; repeating the picture: 2 to
    // 16). The movements across and down at once need the one that most blocks share.
    for (const Case &c: {Case{0, 43, 3, 0}, {0, 51, 3, 0}, {0, 37, 5, 0}, {0, 43, -3, 2}, {0, 33, -3, 2},
                         {1, 33, 1, 0}, {1, 43, 5, 0}, {1, 51, 3, 0}}) {
        auto scene = [&](double x, double y, double, double) {
            const double u = turn * x / c.repeat;
            return c.kind == 0 ? 128 + 45 * std::sin(u) + 30 * std::sin(2 * u + 1) + 20 * std::sin(turn * y / 97)
                               : 128 + 38 * std::sin(u) + 38 * std::sin(turn * y / (c.repeat * 0.86))
                                 + 18 * std::sin(u) * std::sin(turn * y / (c.repeat * 0.86) + 1) + 18 * std::sin(x / 190);
        };
        for (Quality q: ALL_QUALITIES) {
            double repeat = 0;
            const double error = patternError(1280, 720, c.move, c.moveY, scene, q, 0, 100, 60, 1180, 660,
                                                       &repeat);
            CHECK(error < 2.0 && error < repeat);
            if (!(error < 2.0 && error < repeat))
                fprintf(stderr, "  pattern %d repeat %.0f move %.0f,%.0f quality %d: error %.2f (repeating %.2f)\n", c.kind,
                        c.repeat, c.move, c.moveY, (int) q, error, repeat);
        }
    }
}

TEST(enhance_interpolation_follows_the_picture_in_a_pattern) {
    // A fast pan: the stripes (60 pixels apart) match a movement of 42 - 60 = -18 as well, which is shorter. The crowd
    // above them shows the right one.
    const double turn = 6.283185307179586;
    for (double move: {42.0, 52.0}) {
        auto scene = [&](double x, double y, double, double screenY) {
            return screenY < 250 ? 128 + 130 * smoothNoise(x, y, 12)
                                 : 110 + 12 * std::sin(turn * x / 60) + 5 * smoothNoise(x, y, 4);
        };
        for (Quality q: ALL_QUALITIES) {
            double repeat = 0;
            const double error = patternError(1280, 720, move, 0, scene, q, 2, 100, 300, 1180, 700, &repeat);
            CHECK(error < 2.5 && repeat > 5);   // without the crowd's vote: 15 (repeating the picture: 14)
        }
    }
}

TEST(enhance_interpolation_follows_a_pattern_that_moves_on_its_own) {
    // A large striped area moves differently from the rest: neither the rest nor the movement that most blocks share
    // shows how. Without its own candidate the first one fails (error 25), without the axes the second (14) and third.
    const double turn = 6.283185307179586;
    struct Case {
        double pan, repeat, move;
    };
    for (const Case &c: {Case{6, 37, -7}, {0, 37, 5}, {-10, 51, 5}, {0, 31, 3}}) {
        Buffer a, b, truth, out;
        for (Buffer *u: {&a, &b, &truth, &out}) {
            CHECK(u->resize(1280, 720));
        }
        auto paint = [&](const Image &to, double f) {
            for (int k = 0; k < 3; k++) {
                const Plane &p = to.p[k];
                for (int y = 0; y < p.height; y++) {
                    for (int x = 0; x < p.width; x++) {
                        double v = 128;
                        if (k == 0) {
                            const double u = turn * (x - c.move * f) / c.repeat;
                            v = x > 300 && x < 980 && y > 150 && y < 570
                                ? 128 + 45 * std::sin(u) + 30 * std::sin(2 * u + 1) + 18 * std::sin(turn * y / 97)
                                : 120 + 110 * smoothNoise(x - c.pan * f, y, 13);
                        }
                        p.row(y)[x] = (uint8_t) std::lround(std::min(255.0, std::max(0.0, v)));
                    }
                }
            }
        };
        paint(a.image(), 0);
        paint(b.image(), 1);
        paint(truth.image(), 0.5);
        for (Quality q: ALL_QUALITIES) {
            Pair pair;
            CHECK(pair.resize(1280, 720) && pair.analyse(a.image(), b.image(), q)
                  && pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            double error = 0;
            for (int y = 200; y < 520; y++) {
                for (int x = 360; x < 920; x++) {
                    error += std::abs((int) out.image().p[0].row(y)[x] - (int) truth.image().p[0].row(y)[x]);
                }
            }
            CHECK(error / (320 * 560) < 2.0);
        }
    }
}

// UI3: louvres in a window under film grain, moved by a part of a pixel: one repetition away matches as well or (between
// two half pixels) better, and noise decided block by block. They were drawn in pieces (13 pixels: error 59 in the worst area).
TEST(enhance_interpolation_keeps_shutters_whole) {
    struct Case {
        double repeat, moveX, moveY;
        bool upright;
    };
    for (const Case &c: {Case{34, 6.3, 1.7, true}, {27, 1.3, 2.7, false}, {13, -2.2, -3.1, false}, {26, 0, 0, false}}) {
        Buffer a, b, truth, out;
        for (Buffer *u: {&a, &b, &truth, &out}) {
            CHECK(u->resize(1280, 720));
        }
        uint32_t seed = 11;
        auto paint = [&](const Image &to, double f, int grain) {
            for (int k = 0; k < 3; k++) {
                const Plane &p = to.p[k];
                for (int y = 0; y < p.height; y++) {
                    for (int x = 0; x < p.width; x++) {
                        double v = 128;
                        if (k == 0) {
                            const double px = x - c.moveX * f, py = y - c.moveY * f;
                            v = 90 + 40 * smoothNoise(px, py, 40);
                            if (px > 200 && px < 1080 && py > 90 && py < 630) {
                                double t = 0;   // four samples a pixel across the lamellas
                                for (int i = 0; i < 4; i++) {
                                    const double u = ((c.upright ? px : py) + i / 4.0) / c.repeat, part = u - std::floor(u);
                                    t += part < 0.74 ? 130 + 50 * part : 50;
                                }
                                v = t / 4;
                            }
                            seed = seed * 1664525u + 1013904223u;
                            v += grain * ((int) (seed >> 24) - 128) / 128.0;
                        }
                        p.row(y)[x] = (uint8_t) std::lround(std::min(255.0, std::max(0.0, v)));
                    }
                }
            }
        };
        paint(a.image(), 0, 6);
        paint(b.image(), 1, 6);
        paint(truth.image(), 0.5, 0);
        for (Quality q: {Quality::High}) {
            Pair pair;
            CHECK(pair.resize(1280, 720) && pair.analyse(a.image(), b.image(), q)
                  && pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            double worst = 0;
            for (int y = 112; y + 32 <= 610; y += 32) {
                for (int x = 224; x + 32 <= 1056; x += 32) {
                    double error = 0;
                    for (int j = 0; j < 32; j++) {
                        for (int i = 0; i < 32; i++) {
                            error += std::abs((int) out.image().p[0].row(y + j)[x + i] - (int) truth.image().p[0].row(y + j)[x + i]);
                        }
                    }
                    worst = std::max(worst, error / 1024);
                }
            }
            CHECK(worst < 7.5);
            if (worst >= 7.5 || getenv("V7_SHOW")) {
                fprintf(stderr, "  louvres %.0f, moved %.1f, %.1f: worst area %.2f\n", c.repeat, c.moveX, c.moveY, worst);
            }
        }
    }
}

TEST(enhance_interpolation_keeps_the_movement_of_a_faint_area) {
    // An area of faint detail moves by 40 pixels in a still picture. Its blocks also match the still movement (there is
    // little to compare), but it is wrong.
    auto scene = [](double x, double y, double screenX, double screenY) {
        const bool inside = screenX >= 390 && screenX < 890 && screenY >= 210 && screenY < 510;
        return inside ? 128 + 12 * smoothNoise(x, y, 6) : 128 + 90 * smoothNoise(screenX + 77, screenY + 33, 14);
    };
    for (Quality q: ALL_QUALITIES) {
        double repeat = 0;
        const double error = patternError(1280, 720, 40, 0, scene, q, 2, 460, 250, 820, 470, &repeat);
        CHECK(error < 1.1 && repeat > 2.5);     // without the check of the block's own detail: about 1.5
    }
}

TEST(enhance_interpolation_is_exact_to_half_a_pixel) {
    // 3 pixels from picture to picture: the middle one lies between the pixels
    Buffer a, b, truth, out;
    CHECK(a.resize(640, 360) && b.resize(640, 360) && truth.resize(640, 360) && out.resize(640, 360));
    paint(a.image(), 0, 0);
    paint(b.image(), 3, 1);
    paint(truth.image(), 1.5, 0.5);
    double error[3];
    for (Quality q: ALL_QUALITIES) {
        Pair pair;
        CHECK(pair.resize(640, 360) && pair.analyse(a.image(), b.image(), q)
              && pair.motion.render(a.image(), b.image(), 0.5, out.image()));
        error[(int) q] = meanError(out.image().p[0], truth.image().p[0], 40);
    }
    for (double e: error) {
        CHECK(e < 1.2);   // whole pixels alone: about twice that
    }
}

TEST(enhance_interpolation_moving_object_is_neither_lost_nor_doubled) {
    // a large bright object crosses a still, textured background: about the same area, in the middle of its path
    Buffer a, b, out;
    CHECK(a.resize(960, 540) && b.resize(960, 540) && out.resize(960, 540));
    for (auto *buffer: {&a, &b}) {
        paint(buffer->image(), 0, 0);
        const Plane &p = buffer->image().p[0];
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                p.row(y)[x] = (uint8_t) (30 + p.row(y)[x] / 2);
            }
        }
    }
    for (int shift: {16, 40}) {
        Buffer a2, b2;
        CHECK(a2.resize(960, 540) && b2.resize(960, 540));
        a2.copyFrom(a.image());
        b2.copyFrom(b.image());
        for (int y = 0; y < 120; y++) {   // the object has its own texture (200 .. 250)
            for (int x = 0; x < 100; x++) {
                uint8_t v = (uint8_t) (200 + (int) (50 * noise(x, y, 9)));
                a2.image().p[0].row(200 + y)[400 + x] = v;
                b2.image().p[0].row(200 + y)[400 + x + shift] = v;
            }
        }
        int area = countAbove(a2.image().p[0], 190);
        for (Quality q: ALL_QUALITIES) {
            Pair pair;
            CHECK(pair.resize(960, 540));
            CHECK(pair.analyse(a2.image(), b2.image(), q));
            CHECK(pair.motion.render(a2.image(), b2.image(), 0.5, out.image()));
            int now = countAbove(out.image().p[0], 190);
            CHECK(now > area * 93 / 100 && now < area * 107 / 100);
            double centre = 0;
            const Plane &p = out.image().p[0];
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    centre += p.row(y)[x] > 190 ? x : 0;
                }
            }
            centre /= now;
            CHECK(std::fabs(centre - (400 + 49.5 + shift / 2.0)) < 4);
        }
    }
}

TEST(enhance_interpolation_small_fast_ball) {
    // a 10 pixel ball crosses a panning field by 44 pixels: one ball, at full brightness, never two faint ones
    Buffer a, b, out;
    CHECK(a.resize(1280, 720) && b.resize(1280, 720) && out.resize(1280, 720));
    paint(a.image(), 0, 0);
    paint(b.image(), 5, 0);
    for (auto *buffer: {&a, &b}) {   // a darker field, so that only the ball is bright
        const Plane &p = buffer->image().p[0];
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                p.row(y)[x] = (uint8_t) (40 + p.row(y)[x] / 4);
            }
        }
    }
    disc(a.image(), 500, 340, 5, 235);
    disc(b.image(), 544, 352, 5, 235);
    int one = countAbove(a.image().p[0], 180);
    for (Quality q: ALL_QUALITIES) {
        Pair pair;
        CHECK(pair.resize(1280, 720) && pair.analyse(a.image(), b.image(), q));
        CHECK(pair.motion.render(a.image(), b.image(), 0.5, out.image()));
        int bright = countAbove(out.image().p[0], 180);
        CHECK(bright >= one / 2 && bright <= one * 3 / 2);
    }
}

TEST(enhance_interpolation_keeps_still_overlays) {
    // a score bar with letters stays where it is while the field below it moves
    const int bx = 96, by = 64, bw = 160, bh = 48;
    for (int move: {6, 14, 34}) {
        Buffer a, b, truth, out;
        CHECK(a.resize(640, 360) && b.resize(640, 360) && truth.resize(640, 360) && out.resize(640, 360));
        paint(a.image(), 0, 0);
        paint(b.image(), move, 0);
        paint(truth.image(), move / 2.0, 0);
        for (auto *buffer: {&a, &b, &truth}) {
            for (int y = 0; y < bh; y++) {
                for (int x = 0; x < bw; x++) {   // 4 pixel strokes on a dark bar
                    const bool ink = ((x / 4) % 5 == 1 || (y / 4) % 6 == 2) && x > 8 && x < bw - 8 && y > 8 && y < bh - 8;
                    buffer->image().p[0].row(by + y)[bx + x] = ink ? 230 : 25;
                }
            }
        }
        for (Quality q: ALL_QUALITIES) {
            Pair pair;
            CHECK(pair.resize(640, 360) && pair.analyse(a.image(), b.image(), q));
            CHECK(pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            long sum = 0;
            int n = 0;
            for (int y = by + 16; y < by + bh - 16; y++) {   // its inner part (the edges of 16x16 blocks may differ)
                for (int x = bx + 16; x < bx + bw - 16; x++) {
                    sum += std::abs(out.image().p[0].row(y)[x] - truth.image().p[0].row(y)[x]);
                    n++;
                }
            }
            CHECK((double) sum / n < 2.0);
        }
    }
}

// UI4: while another processor draws, the pair's next picture is begun (PaintJob::ahead), all of it or a part, and the
// pictures are exactly those made one after the other
TEST(enhance_interpolation_works_ahead) {
    struct Ahead : PictureMaker {
        int parts = 0, stepped = 0, offered = 0;

        Made paint(const PaintJob &job, const Stop *, int &) override {
            offered += job.ahead != nullptr;
            for (int i = 0; i < parts && job.ahead != nullptr && job.ahead->more(); i++) {
                job.ahead->step();
                stepped++;
            }
            return Made::No;   // the processor draws it: its pixels are compared
        }
    };
    const double phases[] = {0.2, 0.6, 0.85, std::nan("")};
    Buffer a, b;
    CHECK(a.resize(640, 360) && b.resize(640, 360));
    paint(a.image(), 0, 0);
    paint(b.image(), 13, 4);
    disc(a.image(), 200, 140, 9, 235);
    disc(b.image(), 244, 152, 9, 235);
    for (const bool live: {false, true}) {
        Effort effort = effortOf(Quality::High);
        effort.select = false;
        effort.broadcast = live;
        auto analysed = [&](Pair &pair) {
            return pair.resize(640, 360) && (pair.small[0].build(a.image().p[0]), pair.small[1].build(b.image().p[0]), true)
                   && pair.motion.analyse(a.image(), pair.small[0], b.image(), pair.small[1], effort);
        };
        Pair plain;
        CHECK(analysed(plain));
        Buffer expected[3];
        for (int i = 0; i < 3; i++) {
            CHECK(expected[i].resize(640, 360)
                  && plain.motion.render(a.image(), b.image(), phases[i], expected[i].image()));
        }
        CHECK(plain.motion.aheadSeconds() == 0);
        for (const int parts: {0, 1, 11, 40, 100000}) {
            Pair pair;
            Ahead maker;
            maker.parts = parts;
            CHECK(analysed(pair));
            for (int i = 0; i < 3; i++) {
                Buffer out;
                CHECK(out.resize(640, 360)
                      && pair.motion.render(a.image(), b.image(), phases[i], out.image(), nullptr, &maker, phases[i + 1]));
                for (int k = 0; k < 3; k++) {
                    const Plane &p = out.image().p[k], &q = expected[i].image().p[k];
                    for (int y = 0; y < p.height; y++) CHECK(memcmp(p.row(y), q.row(y), (size_t) p.width) == 0);
                }
            }
            CHECK(maker.offered == 2 && (parts == 0 || maker.stepped > 0));   // none after the pair's last picture
            // what was begun is not taken for another phase, nor for another pair of pictures
            Buffer out;
            maker.parts = 60;
            CHECK(out.resize(640, 360)
                  && pair.motion.render(a.image(), b.image(), 0.2, out.image(), nullptr, &maker, 0.3)
                  && pair.motion.render(a.image(), b.image(), 0.85, out.image()));
            for (int y = 0; y < 360; y++) CHECK(memcmp(out.image().p[0].row(y), expected[2].image().p[0].row(y), 640) == 0);
            // a stop ends it
            Stop stop{true};
            CHECK(!pair.motion.render(a.image(), b.image(), 0.6, out.image(), &stop, &maker));
        }
    }
}

TEST(enhance_interpolation_refuses_cuts_and_bad_input) {
    Buffer a, b, out, other;
    CHECK(a.resize(640, 360) && b.resize(640, 360) && out.resize(640, 360) && other.resize(320, 180));
    Pair pair;
    CHECK(!pair.motion.resize(100, 100) && !pair.motion.resize(4000, 2000) && !pair.small[0].resize(127, 500));
    CHECK(!pair.motion.analyse(a.image(), pair.small[0], b.image(), pair.small[1], Effort()));   // nothing resized
    CHECK(pair.resize(640, 360));
    paint(a.image(), 0, 0);
    Rng rng;
    for (int y = 0; y < 360; y++) {
        for (int x = 0; x < 640; x++) {
            b.image().p[0].row(y)[x] = (uint8_t) ((x / 5 + y / 7) % 2 ? 235 : 16 + rng.next() % 30);
        }
    }
    for (Quality q: ALL_QUALITIES) {
        CHECK(!pair.analyse(a.image(), b.image(), q) && !pair.motion.sameScene());
        CHECK(!pair.motion.render(a.image(), b.image(), 0.5, out.image()));
        // after the cut the new scene works again
        CHECK(pair.analyse(b.image(), b.image(), q));
        CHECK(!pair.motion.render(b.image(), b.image(), 0.0, out.image()));
        CHECK(!pair.motion.render(b.image(), b.image(), 1.0, out.image()));
        CHECK(!pair.motion.render(b.image(), b.image(), std::nan(""), out.image()));
        CHECK(!pair.motion.render(b.image(), other.image(), 0.5, out.image()));
        CHECK(!pair.motion.render(other.image(), b.image(), 0.5, out.image()));
        CHECK(pair.motion.render(b.image(), b.image(), 0.5, out.image()));
        CHECK(samePicture(out.image(), b.image()));   // nothing moved: nothing changes
        Pyramid wrong;
        CHECK(wrong.resize(320, 180));
        CHECK(!pair.motion.analyse(a.image(), wrong, b.image(), pair.small[1], effortOf(q)));
        CHECK(!pair.motion.render(b.image(), b.image(), 0.5, out.image()));
    }
}

TEST(enhance_interpolation_refuses_cuts_from_and_to_a_flat_picture) {
    // Found in a film trailer: a black picture (no noise at all) before a bright, detailed one with dark parts. Every
    // black block finds one of them, so a search in one direction sees (almost) no difference. Nothing may be made
    // between the two, in either order.
    for (auto size: {std::pair<int, int>{640, 360}, {1280, 720}}) {
        Buffer flat, detailed, out;
        CHECK(flat.resize(size.first, size.second) && detailed.resize(size.first, size.second)
              && out.resize(size.first, size.second));
        paint(detailed.image(), 0, 0);
        for (int y = 0; y < size.second; y++) {
            for (int x = 0; x < size.first; x++) {
                flat.image().p[0].row(y)[x] = 16;
                if (x % 128 < 56 && y % 96 < 56) {   // a dark part within reach of every block
                    detailed.image().p[0].row(y)[x] = 16;
                }
            }
        }
        Pair pair;
        CHECK(pair.resize(size.first, size.second));
        for (Quality q: ALL_QUALITIES) {
            CHECK(!pair.analyse(flat.image(), detailed.image(), q) && !pair.motion.sameScene());
            CHECK(!pair.motion.render(flat.image(), detailed.image(), 0.5, out.image()));
            CHECK(!pair.analyse(detailed.image(), flat.image(), q));
            CHECK(!pair.motion.render(detailed.image(), flat.image(), 0.5, out.image()));
        }
        // the difference alone does not show it: that is what the coverage is for
        pair.analyse(flat.image(), detailed.image(), Quality::Low);
        CHECK(pair.motion.residual() < 20 && pair.motion.covered() < 0.42);
    }
}

namespace {

    // less contrast than paint() (1 / divisor of it), around `level`. The camera's noise is different in every picture.
    void paintSoft(const Image &img, double offsetX, double offsetY, int level, int divisor, Rng &rng) {
        paint(img, offsetX, offsetY);
        for (int y = 0; y < img.height(); y++) {
            for (int x = 0; x < img.width(); x++) {
                uint8_t &v = img.p[0].row(y)[x];
                v = (uint8_t) (level + (v - 120) / divisor + (int) (rng.next() % 3) - 1);
            }
        }
    }

    // a dark scene, as at night: about a quarter of its blocks has enough detail to say anything
    void paintDim(const Image &img, double offsetX, double offsetY, Rng &rng) {
        paintSoft(img, offsetX, offsetY, 40, 4, rng);
    }
}

TEST(enhance_interpolation_refuses_cuts_between_dark_pictures) {
    // Found in a film trailer (and nothing fixed finds it): two dark scenes differ by only a few levels on average, so
    // the average difference after the search looks like one scene. But no block finds its own detail again.
    for (auto size: {std::pair<int, int>{640, 360}, {1280, 720}}) {
        Buffer a, b, out;
        CHECK(a.resize(size.first, size.second) && b.resize(size.first, size.second)
              && out.resize(size.first, size.second));
        Rng rng;
        paintDim(a.image(), 0, 0, rng);
        paintDim(b.image(), 5000, 3000, rng);
        Pair pair;
        CHECK(pair.resize(size.first, size.second));
        for (Quality q: ALL_QUALITIES) {
            CHECK(!pair.analyse(a.image(), b.image(), q) && !pair.motion.sameScene());
            CHECK(pair.motion.residual() < 15 && pair.motion.covered() >= 0.42);   // the other limits do not see it
            CHECK(!pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            CHECK(!pair.analyse(b.image(), a.image(), q));
        }
    }
}

TEST(enhance_interpolation_accepts_movement_in_the_dark) {
    // the same dark scene, moved: no false alarm, and the picture between is right
    Buffer a, b, truth, out;
    for (Buffer *x: {&a, &b, &truth, &out}) {
        CHECK(x->resize(1280, 720));
    }
    Rng rng;
    for (auto move: {std::pair<int, int>{0, 0}, {9, 4}, {-36, 14}}) {
        paintDim(a.image(), 0, 0, rng);
        paintDim(b.image(), -move.first, -move.second, rng);
        paintDim(truth.image(), -move.first / 2.0, -move.second / 2.0, rng);
        Pair pair;
        CHECK(pair.resize(1280, 720));
        for (Quality q: ALL_QUALITIES) {
            CHECK(pair.analyse(a.image(), b.image(), q) && pair.motion.sameScene());
            CHECK(pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            CHECK(meanError(out.image().p[0], truth.image().p[0], 64) < 1.6);   // the noise of the three pictures
        }
    }
}

TEST(enhance_interpolation_judges_how_much_is_another_scene) {
    // A part of the picture is replaced by something else (an object passes close by, a banner comes up): that is still
    // one scene, until it is nearly all of it.
    Buffer a, b, other;
    for (Buffer *x: {&a, &b, &other}) {
        CHECK(x->resize(1280, 720));
    }
    Rng rng;
    paintDim(a.image(), 0, 0, rng);
    paintDim(other.image(), 5000, 3000, rng);
    for (int percent: {0, 55, 85, 100}) {
        paintDim(b.image(), -6, -3, rng);
        for (int y = 0; y < 720; y++) {
            for (int x = 0; x < 1280 * percent / 100; x++) {
                b.image().p[0].row(y)[x] = other.image().p[0].row(y)[x];
            }
        }
        Pair pair;
        CHECK(pair.resize(1280, 720));
        for (Quality q: ALL_QUALITIES) {
            CHECK(pair.analyse(a.image(), b.image(), q) == (percent <= 55));
            CHECK(pair.motion.residual() < 15);
        }
    }
}

TEST(enhance_interpolation_keeps_what_is_found_again) {
    // A detailed part of a plain picture is found again, and the rest of the later picture fills up with something new
    // (a title page, a picture in picture). What was there moves on: one scene. Of the earlier picture's blocks (nearly)
    // all are found, whatever the later picture's blocks say. Most of those have no match.
    Buffer a, b, other;
    for (Buffer *x: {&a, &b, &other}) {
        CHECK(x->resize(1280, 720));
    }
    Rng rng;
    paintSoft(a.image(), 0, 0, 90, 2, rng);
    paintSoft(b.image(), -6, -3, 90, 2, rng);
    paintSoft(other.image(), 5000, 3000, 90, 2, rng);
    for (int y = 0; y < 720; y++) {
        for (int x = 0; x < 1280; x++) {
            if (x >= 200) {   // five sixths of the picture: plain before, something new after
                a.image().p[0].row(y)[x] = 90;
                b.image().p[0].row(y)[x] = other.image().p[0].row(y)[x];
            }
        }
    }
    Pair pair;
    CHECK(pair.resize(1280, 720));
    for (Quality q: ALL_QUALITIES) {
        CHECK(pair.analyse(a.image(), b.image(), q));
    }
}

TEST(enhance_interpolation_refuses_dark_cuts_to_and_from_a_plain_picture) {
    // One picture has no detail at all (a plain card of the same brightness), so only the other one can tell. The
    // average difference is small again.
    Buffer plain, dim;
    CHECK(plain.resize(1280, 720) && dim.resize(1280, 720));
    Rng rng;
    paintDim(dim.image(), 0, 0, rng);
    for (int y = 0; y < 720; y++) {
        for (int x = 0; x < 1280; x++) {
            plain.image().p[0].row(y)[x] = 40;
        }
    }
    Pair pair;
    CHECK(pair.resize(1280, 720));
    CHECK(!pair.analyse(plain.image(), dim.image(), Quality::High) && pair.motion.residual() < 15);
    for (Quality q: ALL_QUALITIES) {   // a search in one direction starts in the earlier picture
        CHECK(!pair.analyse(dim.image(), plain.image(), q) && pair.motion.residual() < 15);
    }
}

TEST(enhance_interpolation_does_not_slide_in_a_fade) {
    // While a picture gets darker (a fade), a block of a smooth slope finds an equally dark place further along it: its
    // detail would slide there. Nothing but the size of the movement tells which match is right. (Film: up to 1.4 dB.)
    const int w = 1280, h = 720;
    Buffer a, b, truth, out;
    for (Buffer *x: {&a, &b, &truth, &out}) {
        CHECK(x->resize(w, h));
    }
    auto draw = [&](const Image &img, double moved, double gain) {
        for (const Plane &p: img.p) {
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    p.row(y)[x] = 128;
                }
            }
        }
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const double wx = x - moved, wy = y - moved / 2;
                const double v = 60 + 0.04 * wx + 0.016 * wy + 20 * (noise(wx, wy + 900, 12) - 0.5);
                img.p[0].row(y)[x] = (uint8_t) std::lround(v * gain);
            }
        }
    };
    for (double move: {0.0, 3.0}) {
        draw(a.image(), 0, 1);
        draw(b.image(), move, 0.96);
        draw(truth.image(), move / 2, std::sqrt(0.96));
        Pair pair;
        CHECK(pair.resize(w, h));
        for (Quality q: ALL_QUALITIES) {
            CHECK(pair.analyse(a.image(), b.image(), q));
            CHECK(pair.motion.render(a.image(), b.image(), 0.5, out.image()));
            CHECK(meanError(out.image().p[0], truth.image().p[0], 60) < 0.7);   // without the rule 1.05 to 1.35
        }
    }
}

TEST(enhance_interpolation_never_depends_on_earlier_pictures) {
    // pairs run side by side on any thread: the same two pictures must always give the same picture
    Buffer a, b, c, first, again;
    for (Buffer *x: {&a, &b, &c, &first, &again}) {
        CHECK(x->resize(640, 360));
    }
    paint(a.image(), 0, 0);
    paint(b.image(), 14, 5);
    paint(c.image(), -60, 22);
    for (Quality q: ALL_QUALITIES) {
        Pair fresh, used;
        CHECK(fresh.resize(640, 360) && used.resize(640, 360));
        CHECK(fresh.analyse(a.image(), b.image(), q));
        CHECK(fresh.motion.render(a.image(), b.image(), 0.4, first.image()));
        for (Quality before: ALL_QUALITIES) {   // another pair, at another quality, with a stop in between
            used.analyse(b.image(), c.image(), before);
            used.motion.render(b.image(), c.image(), 0.7, again.image());
            Stop stop{true};
            CHECK(!used.analyse(c.image(), a.image(), before, &stop));
        }
        CHECK(used.analyse(a.image(), b.image(), q));
        CHECK(used.motion.render(a.image(), b.image(), 0.7, again.image()));
        CHECK(used.motion.render(a.image(), b.image(), 0.4, again.image()));
        CHECK(samePicture(first.image(), again.image()));
    }
}

TEST(enhance_interpolation_stops_when_told) {
    Buffer a, b, out;
    CHECK(a.resize(1280, 720) && b.resize(1280, 720) && out.resize(1280, 720));
    paint(a.image(), 0, 0);
    paint(b.image(), 9, 3);
    Pair pair;
    CHECK(pair.resize(1280, 720));
    Stop stop{true};
    CHECK(!pair.analyse(a.image(), b.image(), Quality::High, &stop) && !pair.motion.sameScene());
    CHECK(!pair.motion.render(a.image(), b.image(), 0.5, out.image(), &stop));
    stop = false;
    CHECK(pair.analyse(a.image(), b.image(), Quality::High, &stop));
    stop = true;
    CHECK(!pair.motion.render(a.image(), b.image(), 0.5, out.image(), &stop));
    stop = false;
    CHECK(pair.motion.render(a.image(), b.image(), 0.5, out.image(), &stop));
    double spent = 0;
    for (int i = 0; i < STEPS; i++) {   // every step is timed
        CHECK(pair.motion.stepSeconds()[i] >= 0);
        spent += pair.motion.stepSeconds()[i];
    }
    CHECK(spent > 0);
}

TEST(enhance_interpolation_takes_every_allowed_size) {
    for (auto size: {std::pair<int, int>{128, 128}, {129, 131}, {145, 1088}, {1920, 130}, {722, 406}, {1278, 718},
                     {1920, 818}, {1920, 1088}}) {
        Buffer a, b, out;
        Pair pair;
        CHECK(a.resize(size.first, size.second) && b.resize(size.first, size.second)
              && out.resize(size.first, size.second) && pair.resize(size.first, size.second));
        paint(a.image(), 0, 0);
        paint(b.image(), 5, 2);
        for (Quality q: ALL_QUALITIES) {
            CHECK(pair.analyse(a.image(), b.image(), q));
            CHECK(pair.motion.render(a.image(), b.image(), 0.3, out.image()));
        }
    }
}

// NATIVE5 Picture Restoration Auto: not for a source it does not suit, and the first thing to give way when pictures
// are missed or late; Always (NATIVE4's On, and every Validation step) never gives way
TEST(enhance_restoration_auto_follows_source_and_capacity) {
    Control &c = Control::get();
    bool bypass = false;
    double hz = 0, t = 100;
    c.setSettings(make(Picture::Restoration, Smooth::Fixed60));
    c.setRestorableSource(true);
    c.newVideo();
    CHECK(c.active(bypass, hz, t).settings.restore);
    c.setRestorableSource(false);   // 4K, 10-bit, HDR
    CHECK(!c.active(bypass, hz, t).settings.restore && c.active(bypass, hz, t).settings.smooth == Smooth::Fixed60);
    CHECK(!c.stats().restoreSource && !c.stats().restoreYielded);
    c.setRestorableSource(true);
    CHECK(c.active(bypass, hz, t).settings.restore);
    // two misses: still on; the third within the window: it gives way (the smoothing stays)
    c.update([](Stats &st) { st.liveMisses += 2; });
    t += 0.5;
    CHECK(c.active(bypass, hz, t).settings.restore);
    c.update([](Stats &st) { st.lateReplaced += 1; });
    const Rung yielded = c.active(bypass, hz, t);
    CHECK(!yielded.settings.restore && yielded.settings.smooth == Smooth::Fixed60);
    CHECK(c.stats().restoreYielded && c.stats().restoreYields == 1 && c.stats().restoreSource);
    t += Control::YIELD_FIRST - 1;
    CHECK(!c.active(bypass, hz, t).settings.restore);   // for a while (Control::YIELD_FIRST s)
    t += 2;
    CHECK(c.active(bypass, hz, t).settings.restore && !c.stats().restoreYielded);   // then tried again
    // misses spread more thinly than YIELD_MISSES in YIELD_WINDOW s never make it give way
    for (int k = 0; k < 10; k++) {
        c.update([](Stats &st) { st.liveMisses += 1; });
        t += Control::YIELD_WINDOW + 0.1;
        CHECK(c.active(bypass, hz, t).settings.restore);
    }
    // the next time it gives way twice as long
    c.update([](Stats &st) { st.dropsAfterWait += 3; });
    t += 0.1;
    CHECK(!c.active(bypass, hz, t).settings.restore && c.stats().restoreYields == 2);
    t += Control::YIELD_FIRST * 2 - 1;
    CHECK(!c.active(bypass, hz, t).settings.restore);
    t += 1.5;
    CHECK(c.active(bypass, hz, t).settings.restore);
    // no time: no capacity rule
    c.update([](Stats &st) { st.liveMisses += 9; });
    CHECK(c.active(bypass, hz, -1).settings.restore && !c.stats().restoreYielded);
    c.update([](Stats &st) { st.liveMisses += 9; });
    t += 0.1;
    CHECK(!c.active(bypass, hz, t).settings.restore);
    // Always: restored all the same
    c.setSettings(make(Picture::Always, Smooth::Fixed60));
    CHECK(c.active(bypass, hz, t).settings.restore && !c.stats().restoreYielded);
    c.setRestorableSource(false);
    CHECK(c.active(bypass, hz, t).settings.restore);
    // a new video tries Auto again
    c.setSettings(make(Picture::Restoration, Smooth::Off));
    c.setRestorableSource(true);
    c.newVideo();
    CHECK(c.active(bypass, hz, t).settings.restore && c.stats().restoreYields == 0);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

TEST(enhance_presets_and_stored_values) {
    CHECK(!make(Picture::Original, Smooth::Off).any());
    CHECK(make(Picture::Original, Smooth::Fixed60).any() && !make(Picture::Original, Smooth::Fixed60).restore);
    CHECK(make(Picture::Restoration, Smooth::Off).restore && make(Picture::Restoration, Smooth::Off).any());
    CHECK(!make(Picture::Restoration, Smooth::Fixed60).sports);   // NG18: the broadcast rule is no choice of a user
    // NG26-FIX2: Off, 50 FPS, 60 FPS in the settings' order; Match Screen is gone
    CHECK(clampSmooth(0) == Smooth::Off && clampSmooth(1) == Smooth::Fixed50 && clampSmooth(2) == Smooth::Fixed60);
    CHECK(SMOOTHS == 3 && std::string(smoothKey(Smooth::Fixed50)) == "enhance.smooth.fixed50");
    for (Smooth m: {Smooth::Off, Smooth::Fixed50, Smooth::Fixed60}) {
        Smooth back = Smooth::Off;
        CHECK(smoothFromId(smoothId(m), back) && back == m);
    }
    {
        Smooth untouched = Smooth::Fixed50;
        CHECK(!smoothFromId("screen", untouched) && !smoothFromId("", untouched) && untouched == Smooth::Fixed50);
    }
    CHECK(smoothFromLegacy(0, Smooth::Fixed60) == Smooth::Off);
    CHECK(smoothFromLegacy(1, Smooth::Off) == Smooth::Fixed60);      // NG15-NG26's 60 FPS
    CHECK(smoothFromLegacy(2, Smooth::Off) == Smooth::Fixed60);      // Match Screen: the same pictures on the console
    CHECK(smoothFromLegacy(7, Smooth::Fixed50) == Smooth::Fixed50 && smoothFromLegacy(-1, Smooth::Off) == Smooth::Off);
    CHECK(smoothLegacy(Smooth::Off) == 0 && smoothLegacy(Smooth::Fixed60) == 1 && smoothLegacy(Smooth::Fixed50) == 1);
    // NATIVE5: Off, Auto, Always (1 was NATIVE4's On, measured and automatic: Auto)
    CHECK(clampPicture(1) == Picture::Restoration && clampPicture(2) == Picture::Always && PICTURES == 3);
    CHECK(!make(Picture::Restoration, Smooth::Off).restoreAlways);
    CHECK(make(Picture::Always, Smooth::Off).restore && make(Picture::Always, Smooth::Off).restoreAlways);
    CHECK(std::string(pictureKey(Picture::Restoration)) == "enhance.picture.auto"
          && std::string(pictureKey(Picture::Always)) == "enhance.picture.always"
          && std::string(pictureDescKey(Picture::Always)) == "enhance.picture.always_desc");
    for (Picture p: PICTURE_ORDER) {
        Picture back = Picture::Original;
        CHECK(pictureFromId(pictureId(p), back) && back == p);
    }
    {
        Picture untouched = Picture::Always;
        CHECK(!pictureFromId("on", untouched) && !pictureFromId("", untouched) && untouched == Picture::Always);
    }
    // Auto's sources: at most 1920x1088, 8 bits, SDR
    CHECK(restorable(1920, 1080, 8, false) && restorable(1920, 1088, 8, false) && restorable(720, 576, 8, false));
    CHECK(!restorable(3840, 2160, 8, false) && !restorable(2048, 858, 8, false) && !restorable(1920, 1080, 10, false));
    CHECK(!restorable(1920, 1080, 8, true) && !restorable(0, 0, 8, false));
    for (int bad: {-1, 3, 5, 99}) {
        CHECK(clampPicture(bad) == Picture::Original && clampSmooth(bad) == Smooth::Off);
    }
    // NG18: the setting is stored as "pictureRestoration"; NG7-NG17's "videoPicture" (Original, Cinema, TV clean-up,
    // Crisp, Sports) is taken over once: Original stays Off, any of the four filters becomes On
    {
        std::string error;
        for (int old = 0; old <= 6; old++) {
            SettingsStore older("");
            const std::string file = "{\"version\": 1, \"videoPicture\": " + std::to_string(old) + "}";
            CHECK(older.deserialize(file, &error));
            CHECK(older.get().pictureRestoration == (old >= 1 && old <= 4 ? 1 : 0));
            CHECK(older.serialize().find("videoPicture") == std::string::npos);   // never written again
        }
        SettingsStore chosen(""), back("");
        chosen.get().pictureRestoration = 1;
        CHECK(chosen.serialize().find("\"pictureRestoration\"") != std::string::npos);
        CHECK(back.deserialize(chosen.serialize(), &error) && back.get().pictureRestoration == 1);
        CHECK(back.deserialize("{\"version\": 1, \"pictureRestoration\": false, \"videoPicture\": 2}", &error)
              && back.get().pictureRestoration == 0);   // the new key wins
        // NATIVE5: "pictureMode" by name, and the true / false older builds read (Always is their On)
        for (int m = 0; m < PICTURES; m++) {
            SettingsStore mode(""), again("");
            mode.get().pictureRestoration = m;
            const std::string text = mode.serialize();
            CHECK(text.find(std::string("\"pictureMode\": \"") + pictureId((Picture) m) + "\"") != std::string::npos);
            CHECK(text.find(m == 0 ? "\"pictureRestoration\": false" : "\"pictureRestoration\": true") != std::string::npos);
            CHECK(again.deserialize(text, &error) && again.get().pictureRestoration == m);
        }
        CHECK(back.deserialize("{\"version\": 2, \"pictureRestoration\": true}", &error)
              && back.get().pictureRestoration == 1);   // NATIVE4's On -> Auto
        CHECK(back.deserialize("{\"version\": 2, \"pictureRestoration\": true, \"pictureMode\": \"always\"}", &error)
              && back.get().pictureRestoration == 2);
        CHECK(back.deserialize("{\"version\": 2, \"pictureRestoration\": true, \"pictureMode\": \"bright\"}", &error)
              && back.get().pictureRestoration == 1);   // an unknown name: the true / false
    }
    // NG26-FIX2: the target is stored by name ("motionTarget"); NG15-NG26's number is taken over (Match screen and
    // 60 FPS -> 60 FPS, 0 -> Off) and still written, so an older build reads 60 FPS / Off; everything else stays
    {
        std::string error;
        const std::pair<int, Smooth> legacy[] = {{0, Smooth::Off}, {1, Smooth::Fixed60}, {2, Smooth::Fixed60}};
        for (const auto &l: legacy) {
            SettingsStore older("");
            const std::string file = "{\"version\": 2, \"motionSmoothing\": " + std::to_string(l.first)
                                     + ", \"pictureRestoration\": true, \"retryOnStall\": false, \"language\": \"tr\"}";
            CHECK(older.deserialize(file, &error));
            CHECK(clampSmooth(older.get().motionSmoothing) == l.second);
            // unrelated settings kept (NATIVE6: retryOnStall is fixed on, an older "false" is not read)
            CHECK(older.get().pictureRestoration == 1 && older.get().retryOnStall && older.get().language == "tr");
            SettingsStore back("");
            CHECK(back.deserialize(older.serialize(), &error) && back.get().motionSmoothing == older.get().motionSmoothing);
        }
        SettingsStore none("");
        CHECK(none.deserialize("{\"version\": 2}", &error) && clampSmooth(none.get().motionSmoothing) == Smooth::Fixed60);
        CHECK(none.deserialize("{\"version\": 2, \"motionSmoothing\": 9}", &error)
              && clampSmooth(none.get().motionSmoothing) == Smooth::Fixed60);   // unknown: the default
        for (Smooth m: {Smooth::Off, Smooth::Fixed50, Smooth::Fixed60}) {
            SettingsStore chosen(""), back("");
            chosen.get().motionSmoothing = (int) m;
            const std::string text = chosen.serialize();
            CHECK(text.find(std::string("\"motionTarget\": \"") + smoothId(m) + "\"") != std::string::npos
                  || text.find(std::string("\"motionTarget\":\"") + smoothId(m) + "\"") != std::string::npos);
            CHECK(back.deserialize(text, &error) && clampSmooth(back.get().motionSmoothing) == m);
            // what an NG15-NG26 build reads from it: its own number (50 FPS, which it lacks, as its 60 FPS)
            SettingsStore old("");
            CHECK(old.deserialize("{\"version\": 2, \"motionSmoothing\": " + std::to_string(smoothLegacy(m)) + "}", &error));
            CHECK(clampSmooth(old.get().motionSmoothing) == (m == Smooth::Off ? Smooth::Off : Smooth::Fixed60));
        }
        // the name wins over the number; a name this build does not know falls back to the number
        CHECK(none.deserialize("{\"version\": 2, \"motionTarget\": \"50\", \"motionSmoothing\": 1}", &error)
              && clampSmooth(none.get().motionSmoothing) == Smooth::Fixed50);
        CHECK(none.deserialize("{\"version\": 2, \"motionTarget\": \"75\", \"motionSmoothing\": 0}", &error)
              && clampSmooth(none.get().motionSmoothing) == Smooth::Off);
    }
    // NG15: one configuration. 60 FPS (NG26-FIX2; NG15-NG26: Match screen), hardware decoding, its extended mode and GPU drawing by default; the
    // three switches have no setting any more, only the crash guards turn them off, and only for the build they saw
    ::Settings fresh;
    CHECK(fresh.pictureRestoration == 0 && fresh.motionSmoothing == 2 && fresh.hwDecode && fresh.hwDecodeExtended);
    CHECK(fresh.gpuDrawing && fresh.stability == ::Settings().stability);
    SettingsStore store(""), again("");
    store.setBuild("B1");
    again.setBuild("B1");
    std::string error;
    CHECK(store.serialize().find("\"gpuDrawing\"") != std::string::npos);
    CHECK(again.deserialize(store.serialize(), &error) && again.get().gpuDrawing && again.get().hwDecode);
    // NG16-FIX1: the switches are decided at every start from the guards' state (app/crash_guard.h), which is kept
    store.get().gpuDrawing = false;   // what a start of build B1 used
    store.get().hwDecodeExtended = false;
    store.get().gpuGuard.off = true;
    store.get().guardBuild = "B1";
    CHECK(again.deserialize(store.serialize(), &error) && again.get().gpuGuard.off && again.get().hwDecode);
    SettingsStore updated("");
    updated.setBuild("B2");           // the next build tries again
    CHECK(updated.deserialize(store.serialize(), &error) && updated.get().gpuDrawing && updated.get().hwDecodeExtended
          && !updated.get().gpuGuard.off);
    store.get().guardBuild.clear();   // an older settings file: the switches were the user's, now they are automatic
    CHECK(updated.deserialize(store.serialize(), &error) && updated.get().gpuDrawing);
}

TEST(enhance_knows_which_rates_a_screen_shows_evenly) {
    const double tv = 60000 / 1001.0;
    // Double: 30 fps is even on a 60 Hz screen, 24 and 25 are not; on a 50 Hz screen it is 25 only
    for (double hz: {tv, 60.0}) {
        CHECK(shownEvenly(60, hz) && shownEvenly(2 * 30000 / 1001.0, hz));
        CHECK(!shownEvenly(50, hz) && !shownEvenly(48, hz) && !shownEvenly(2 * 24000 / 1001.0, hz));
        CHECK(shownEvenly(30, hz) && !shownEvenly(24, hz) && !shownEvenly(25, hz));   // the videos themselves
    }
    CHECK(shownEvenly(50, 50) && shownEvenly(25, 50) && !shownEvenly(60, 50) && !shownEvenly(48, 50));
    CHECK(shownEvenly(60, 2 * tv) && shownEvenly(24, 2 * tv) && !shownEvenly(48, 2 * tv) && !shownEvenly(50, 2 * tv));
    CHECK(!shownEvenly(0, 60) && !shownEvenly(60, 0) && !shownEvenly(-1, 60) && !shownEvenly(61, 60));
}

TEST(enhance_refresh_rate_is_measured_or_unknown) {
    auto run = [](double hz, double jitter, int frames, bool gaps) {
        RefreshMeter m;
        Rng rng;
        double t = 10;
        for (int i = 0; i < frames; i++) {
            t += 1 / hz;
            if (gaps && i % 40 == 39) {
                t += 2 / hz;   // a missed refresh or an idle screen
            }
            m.swapped(t + jitter * ((double) (rng.next() % 1000) / 1000.0 - 0.5));
        }
        return m.hz();
    };
    CHECK(std::fabs(run(59.94, 0.002, 400, false) - 59.94) < 0.01);
    CHECK(std::fabs(run(60, 0.002, 400, false) - 59.94) < 0.01);
    CHECK(run(50, 0.002, 400, false) == 50);
    CHECK(std::fabs(run(59.94, 0.002, 400, true) - 59.94) < 0.01);
    CHECK(run(55, 0.001, 400, false) == 0);      // not a known rate
    CHECK(run(30, 0.001, 400, false) == 0);      // drawing too slowly says nothing about the screen
    CHECK(run(59.94, 0.002, 100, false) == 0);   // one run is not enough
    RefreshMeter meter;
    double t = 4;
    for (int i = 0; i < 210; ++i) {
        t += (i % 4 == 3 ? 2 : 1) / (60000.0 / 1001);   // 48-fps-like cadence on 59.94 Hz
        meter.swapped(t);
    }
    CHECK(std::fabs(meter.hz() - 59.94) < 0.01);
    RefreshMeter idle;   // NG12: idle moments between bursts of drawing are skipped, not a new start
    double u = 1;
    for (int i = 0; i < 400; ++i) {
        u += i % 30 == 29 ? 0.5 : 1 / (60000.0 / 1001);
        idle.swapped(u);
    }
    CHECK(std::fabs(idle.hz() - 59.94) < 0.01);
    RefreshMeter fifty;   // ... and still two whole windows of one rate
    u = 1;
    for (int i = 0; i < 400; ++i) {
        u += i % 30 == 29 ? 0.5 : i < 120 ? 1 / 50.0 : 1 / (60000.0 / 1001);
        fifty.swapped(u);
    }
    CHECK(std::fabs(fifty.hz() - 59.94) < 0.01);
}

// NG15: 60 FPS is fixed: the 59.94 Hz grid whatever the screen says, every picture one 1/59.94 s after the one before.
// NG26-FIX2: except below a known output's rate (a 50 Hz output would drop ten pictures a second): there 50
TEST(enhance_fixed_60_is_one_even_grid) {
    const double ntsc = 60000.0 / 1001, nan = std::nan("");
    for (double screen: {ntsc, 60.0, 119.88, 50.0, 0.0}) {
        const double rate = targetHz(Smooth::Fixed60, screen);
        CHECK(rate == (screen == 50.0 ? 50.0 : FIXED_60_HZ));   // never 120: the PS4 sends 59.94 Hz
        for (double source: {24000.0 / 1001, 24.0, 25.0, 30000.0 / 1001, 30.0}) {
            double grid = nan, last = -1;
            size_t emitted = 0;
            constexpr int pairs = 1200;
            for (int i = 0; i < pairs; ++i) {
                for (const auto &at: instants(i / source, (i + 1) / source, Smooth::Fixed60, screen, grid, source)) {
                    if (last >= 0) CHECK(std::fabs((at.time - last) * rate - 1) < 0.02);
                    CHECK(at.phase >= 0 && at.phase < 1);
                    last = at.time;
                    ++emitted;
                }
            }
            CHECK(std::fabs(double(emitted) - rate * pairs / source) <= 3);   // 59.94 a second
        }
    }
    double grid = nan;
    const auto ntsc30 = instants(1, 1 + 1001 / 30000.0, Smooth::Fixed60, ntsc, grid, 30000 / 1001.0);
    CHECK(ntsc30.size() == 2 && ntsc30[0].phase == 0 && ntsc30[1].phase == 0.5);   // 29.97: exactly one between
    grid = nan;
    CHECK(instants(1, 2, Smooth::Fixed60, ntsc, grid, 24).size() == 1);   // a gap: the picture itself
    grid = nan;
    CHECK(instants(1, 1.04, Smooth::Off, ntsc, grid, 24).size() == 1);
}

// NG26-FIX2: the targets' rates. 60 FPS and NG15-NG26's Match Screen made the same pictures on the console's 59.94 Hz
// output; 50 FPS is 50 whatever the output, except that no target goes above a known output's rate
TEST(enhance_targets_rates) {
    const double ntsc = 60000.0 / 1001;
    CHECK(targetHz(Smooth::Off, ntsc) == 0 && targetHz(Smooth::Off, 0) == 0);
    for (double screen: {ntsc, 60.0, 119.88, 0.0, 10.0, 500.0}) {
        CHECK(targetHz(Smooth::Fixed60, screen) == FIXED_60_HZ);
        CHECK(targetHz(Smooth::Fixed50, screen) == FIXED_50_HZ);
    }
    CHECK(targetHz(Smooth::Fixed60, 50.0) == 50.0 && targetHz(Smooth::Fixed50, 50.0) == 50.0);
    // the 59.94 Hz output: the old Match Screen (hz = the measured rate) and 60 FPS give identical instants
    for (double source: {24000.0 / 1001, 24.0, 25.0, 30000.0 / 1001}) {
        double a = std::nan(""), b = std::nan("");
        for (int i = 0; i < 600; ++i) {
            const auto x = instants(i / source, (i + 1) / source, Smooth::Fixed60, ntsc, a, source);
            const auto y = instants(i / source, (i + 1) / source, Smooth::Fixed60, 0, b, source);
            CHECK(x.size() == y.size());
            for (size_t k = 0; k < x.size() && k < y.size(); ++k) CHECK(x[k].time == y[k].time && x[k].phase == y[k].phase);
        }
    }
    // 25 -> 50: exactly one picture between two, at the middle; each source picture at its own time
    double grid = std::nan("");
    for (int i = 0; i < 250; ++i) {
        const auto pal = instants(i / 25.0, (i + 1) / 25.0, Smooth::Fixed50, ntsc, grid, 25.0);
        CHECK(pal.size() == 2 && pal[0].phase == 0 && pal[1].phase == 0.5);
        CHECK(pal.size() == 2 && std::fabs(pal[0].time - i / 25.0) < 1e-9 && std::fabs(pal[1].time - (i + 0.5) / 25.0) < 1e-9);
    }
}

TEST(enhance_targets_maintain_rate_and_distinct_timestamps) {
    const double ntsc = 60000.0 / 1001;
    struct Case { double source; Smooth mode; double screen; };
    // NG26-FIX2: what NG15-NG26 checked for Match Screen on 59.94 / 60 / 50 Hz, now for 60 FPS and 50 FPS on the
    // console's 59.94 Hz output (and on a measured 50 Hz one)
    for (const Case &c: std::vector<Case>{{ntsc * 0.4, Smooth::Fixed60, ntsc}, {24, Smooth::Fixed60, ntsc},
                                          {25, Smooth::Fixed60, ntsc}, {ntsc / 2, Smooth::Fixed60, ntsc},
                                          {30, Smooth::Fixed60, ntsc}, {ntsc * 0.4, Smooth::Fixed60, 0},
                                          {25, Smooth::Fixed60, 50}, {24000.0 / 1001, Smooth::Fixed50, ntsc},
                                          {24, Smooth::Fixed50, ntsc}, {25, Smooth::Fixed50, ntsc},
                                          {ntsc / 2, Smooth::Fixed50, ntsc}, {30, Smooth::Fixed50, ntsc},
                                          {25, Smooth::Fixed50, 50}, {24, Smooth::Fixed50, 0}}) {
        double grid = std::nan(""), last = -1;
        size_t emitted = 0, generated = 0;
        constexpr int pairs = 1500;
        for (int i = 0; i < pairs; ++i) {
            for (const auto &instant: instants(i / c.source, (i + 1) / c.source, c.mode, c.screen, grid, c.source)) {
                CHECK(instant.time > last && instant.phase >= 0 && instant.phase < 1);
                last = instant.time;
                ++emitted;
                generated += instant.phase > 0;
            }
        }
        const double target = targetHz(c.mode, c.screen), ratio = target / c.source;
        // an even cadence (30 -> 60, 29.97 -> 59.94, 25 -> 50) keeps every source picture at its own time: exactly
        // that many per source picture; otherwise the target's own grid
        const bool even = std::round(ratio) >= 2 && std::fabs(ratio - std::round(ratio)) < 0.03;
        CHECK(std::abs(double(emitted) - (even ? std::round(ratio) * pairs : target * pairs / c.source)) <= 2);
        CHECK(generated > 0);
        if (target >= 1.9 * c.source) CHECK(generated >= pairs - 1);   // at least one made picture in every pair
    }
    double grid = std::nan("");
    auto timestamp = [](int index) { return std::round(index * (1000.0 / 30)) / 1000; };
    for (int i = 0; i < 300; ++i) {
        const auto frames = instants(timestamp(i), timestamp(i + 1), Smooth::Fixed60, ntsc, grid, 30.02);
        CHECK(frames.size() == 2 && frames[0].phase == 0 && frames[1].phase == 0.5);
    }
}

// NATIVE5-FIX1: the motion engine steps down to NATIVE4's when pictures are missed or the graphics processor's drawing
// nears its own guard, and comes back to Selection when the load is normal again (later and later if it keeps
// stepping down); never with smoothing off, never without the time, and every video starts with Selection
TEST(enhance_motion_engine_steps_down_and_back) {
    struct Busy : PictureMaker {
        double load = 0;
        Made paint(const PaintJob &, const Stop *, int &) override { return Made::No; }
        double pressure() const override { return load; }
    } busy;
    Control &c = Control::get();
    const bool selectionWas = selectionEngine();
    setSelectionEngine(true);
    setFix3Budget(true);   // NATIVE5-FIX4: Selection on every film pair (as NATIVE5-FIX1 to FIX3): the step-down rule
    c.setMaker(&busy);
    bool bypass = false;
    double hz = 0, t = 500;
    EngineStep why = EngineStep::None;
    uint64_t steps = 0;
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    c.newVideo();
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 0);
    // two misses: Selection; the third within ENGINE_WINDOW s: NATIVE4's engine
    c.update([](Stats &st) { st.lateReplaced += 2; });
    t += 0.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    c.update([](Stats &st) { st.liveMisses += 1; });
    t += 0.5;
    const Rung r = c.active(bypass, hz, t, selectionEngine());
    CHECK(r.settings.smooth == Smooth::Fixed60);   // the smoothing itself goes on
    CHECK(c.lightMotion(why, steps) && why == EngineStep::Missed && steps == 1);
    CHECK(c.stats().motionLight && c.stats().motionLightLeft > Control::ENGINE_FIRST - 0.01);
    // for ENGINE_FIRST s, then back when nothing was missed for a window and the drawing is light
    t += Control::ENGINE_FIRST - 1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));
    t += 1.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 1);
    // the drawing nearing its guard (before the guard stops it for the whole video)
    busy.load = Control::ENGINE_PRESSURE - 0.01;
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    busy.load = Control::ENGINE_PRESSURE;
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps) && why == EngineStep::Drawing && steps == 2);
    // stepped down soon after coming back: twice as long; still busy then: it looks again every ENGINE_LOOK s
    t += 2 * Control::ENGINE_FIRST - 0.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));
    t += 1;
    busy.load = Control::ENGINE_CALM;   // not below ENGINE_CALM: stays
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));
    busy.load = Control::ENGINE_CALM - 0.01;
    t += Control::ENGINE_LOOK / 2;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));   // looks again only after ENGINE_LOOK s
    t += Control::ENGINE_LOOK;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    // a miss within the last window keeps it down although the drawing is calm
    busy.load = 0;
    c.update([](Stats &st) { st.dropsAfterWait += 3; });
    t += Control::ENGINE_SETTLE + 1;   // long after coming back: the first wait again
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps) && steps == 3 && c.stats().motionLightLeft > Control::ENGINE_FIRST - 0.01
          && c.stats().motionLightLeft < Control::ENGINE_FIRST + 0.01);
    t += Control::ENGINE_FIRST - 0.5;
    c.update([](Stats &st) { st.liveMisses += 1; });
    c.active(bypass, hz, t, selectionEngine());
    t += 1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));
    t += Control::ENGINE_WINDOW + Control::ENGINE_LOOK;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 3);
    // the longest wait is ENGINE_LONGEST s
    for (int k = 0; k < 8; k++) {
        busy.load = 1;
        t += 0.1;
        c.active(bypass, hz, t, selectionEngine());
        CHECK(c.lightMotion(why, steps));
        CHECK(c.stats().motionLightLeft <= Control::ENGINE_LONGEST + 0.01);
        busy.load = 0;
        t += c.stats().motionLightLeft + 0.1;
        c.active(bypass, hz, t, selectionEngine());
        CHECK(!c.lightMotion(why, steps));
    }
    // no time, smoothing off, the classic engine: never
    busy.load = 1;
    c.active(bypass, hz, -1, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    c.setSettings(make(Picture::Restoration, Smooth::Off));
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    setSelectionEngine(false);
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    setSelectionEngine(true);
    // a capture step holds Selection (its copies slow it): never down while held, as before when let go
    c.holdSelection(true);
    c.update([](Stats &st) { st.liveMisses += 5; });
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps));
    c.holdSelection(false);
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps));   // busy.load is still 1
    // a new video starts with Selection and counts again
    c.newVideo();
    busy.load = 0;
    t += 0.1;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 0);
    c.setMaker(nullptr);
    setFix3Budget(false);
    setSelectionEngine(selectionWas);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE5-FIX2: while the picture maker still makes its first checks, what is missed starts no step down (it is still
// counted); after them the rule is NATIVE5-FIX1's. Offline picture quality (capture steps) is a switch of its own.
TEST(enhance_motion_engine_ignores_the_first_checks) {
    struct Checking : PictureMaker {
        bool first = true;
        double load = 0;
        Made paint(const PaintJob &, const Stop *, int &) override { return Made::No; }
        double pressure() const override { return load; }
        bool checking() const override { return first; }
    } maker;
    Control &c = Control::get();
    const bool selectionWas = selectionEngine();
    setSelectionEngine(true);
    setFix3Budget(true);   // NATIVE5-FIX4: Selection on every film pair (as NATIVE5-FIX1 to FIX3): the step-down rule
    c.setMaker(&maker);
    bool bypass = false;
    double hz = 0, t = 900;
    EngineStep why = EngineStep::None;
    uint64_t steps = 0;
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    c.newVideo();
    c.active(bypass, hz, t, selectionEngine());
    // missed and the drawing loaded during the checks: Selection stays, and the misses stay counted
    c.update([](Stats &st) { st.lateReplaced += 10; });
    maker.load = 1;
    t += 0.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 0 && c.stats().lateReplaced == 10);
    // the checks end: those earlier misses start no window, new ones do (pressure too)
    maker.first = false;
    maker.load = 0;
    t += 0.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(!c.lightMotion(why, steps) && steps == 0);
    c.update([](Stats &st) { st.lateReplaced += 3; });
    t += 0.5;
    c.active(bypass, hz, t, selectionEngine());
    CHECK(c.lightMotion(why, steps) && why == EngineStep::Missed && steps == 1);
    // offline picture quality: off by default, kept until set again
    CHECK(!c.offline());
    c.setOfflineQuality(true);
    CHECK(c.offline());
    c.newVideo();
    CHECK(c.offline());
    c.setOfflineQuality(false);
    CHECK(!c.offline());
    c.setMaker(nullptr);
    setFix3Budget(false);
    setSelectionEngine(selectionWas);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE5-FIX3: the per-pair engine choice cannot lock Selection out. FIX2's console run: the first pairs ran cold
// (81 ms), every later pair looked too late and the estimate never came down (play-motion-real 0.5 % Selection).
TEST(enhance_select_budget_probes_out_of_a_stale_estimate) {
    using C = SelectBudget::Choice;
    SelectBudget b;
    CHECK(b.choose(0.060, 0) == C::Selection);   // nothing known yet
    for (int i = 0; i < 7; i++) b.done(0.081, 0.100, false, false);   // cold pairs
    CHECK(b.estimate() > 0.081);
    // a 60 ms lead: too short for the estimate; one probe, then NATIVE4 until the next probe's time
    CHECK(b.choose(0.060, 10.0) == C::Probe);
    CHECK(b.choose(0.060, 10.1) == C::Light);
    CHECK(b.probeCount() == 1);
    b.done(0.045, 0.060, true, false);   // the probe was quick: the stale mean is replaced at once
    CHECK(std::fabs(b.meanSeconds() - 0.045) < 1e-9 && b.failedProbes() == 0);
    // its deviation is still large, so more probes come (each in time) and the estimate settles below the lead
    double t = 11.0;
    int selection = 0;
    for (int i = 0; i < 200; i++, t += 0.25) {
        const C c = b.choose(0.060, t);
        if (c == C::Selection) selection++;
        if (c != C::Light) b.done(0.045, 0.060, c == C::Probe, false);
    }
    CHECK(b.estimate() < 0.060 && selection > 150);
}

TEST(enhance_select_budget_backs_off_and_ignores_the_warm_up) {
    using C = SelectBudget::Choice;
    SelectBudget b;
    for (int i = 0; i < 8; i++) b.done(0.200, 0.250, false, true);   // the warm-up: not counted
    CHECK(b.choose(0.050, 0) == C::Selection && b.estimate() == 0);
    for (int i = 0; i < 8; i++) b.done(0.090, 0.100, false, false);
    // a real overload: every probe is late, and the wait between probes doubles up to PROBE_LONGEST
    double t = 100;
    std::vector<double> at;
    for (int i = 0; i < 4000 && at.size() < 9; i++, t += 0.05) {
        const C c = b.choose(0.040, t);
        CHECK(c != C::Selection);
        if (c == C::Probe) {
            at.push_back(t);
            b.done(0.090, 0.040, true, false);
        }
    }
    CHECK(at.size() == 9 && b.failedProbes() == 9);
    CHECK(std::fabs(at[1] - at[0] - 1) < 0.06 && std::fabs(at[2] - at[1] - 2) < 0.06 && std::fabs(at[3] - at[2] - 4) < 0.06);
    CHECK(std::fabs(at[7] - at[6] - 32) < 0.06 && std::fabs(at[8] - at[7] - 32) < 0.06);
    // a mean that is under the lead but a spread that is not: the pair goes to NATIVE4 (on time first)
    SelectBudget s;
    for (int i = 0; i < 40; i++) s.done(i % 2 ? 0.030 : 0.070, 0.1, false, false);
    CHECK(s.meanSeconds() < 0.060 && s.estimate() > 0.060 && s.choose(0.060, 0) == C::Probe
          && s.choose(0.060, 0.1) == C::Light);
    s.probeAbandoned();   // a probe that made nothing frees the next one at its time
    CHECK(s.choose(0.060, 1.0) == C::Probe);
}

// NATIVE5-FIX3 / FIX4: a source larger than 1080p whose pictures are still missed with NATIVE4's engine plays at its
// own rate, since NATIVE5-FIX4 for the rest of the video (FIX3 came back after 20 s and missed again); smaller sources
// never give way; nothing counts in the grace after the first picture
TEST(enhance_large_source_smoothing_gives_way) {
    Control &c = Control::get();
    const bool selectionWas = selectionEngine();
    setSelectionEngine(true);
    bool bypass = false;
    double hz = 0, t = 500;
    uint64_t yields = 0;
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    c.setLargeSmoothing(true);
    c.newVideo();
    c.setLargeSource(false);
    c.firstPicture(t, 0, false);
    t += SelectGate::GRACE + 0.1;
    c.active(bypass, hz, t, true);
    for (int i = 0; i < 4; i++) {   // 1080p: steps down, never gives way
        c.update([](Stats &st) { st.lateReplaced += 3; });
        t += 0.5;
        CHECK(c.active(bypass, hz, t, true).settings.smooth == Smooth::Fixed60);
    }
    CHECK(!c.motionYielding(yields) && yields == 0);
    c.newVideo();
    c.setLargeSource(true);
    c.firstPicture(t, 0, false);
    // the grace: what is missed then changes nothing (and is counted apart)
    c.update([](Stats &st) { st.lateReplaced += 9; st.repeated += 9; });
    CHECK(c.active(bypass, hz, t += 1, true).settings.smooth == Smooth::Fixed60);
    EngineStep why = EngineStep::None;
    uint64_t steps = 0;
    CHECK(!c.lightMotion(why, steps) && !c.motionYielding(yields) && c.stats().graceMisses == 9);
    t += SelectGate::GRACE;
    c.active(bypass, hz, t, true);
    // NATIVE5-FIX4: the film gate never admits Selection for a source larger than 1080p, so NATIVE4's engine makes
    // the pairs: missed pictures after the grace make it give way at once
    CHECK(!c.selectGate().selecting() && c.selectGate().reason() == SelectGate::Why::Large);
    c.update([](Stats &st) { st.lateReplaced += 3; });
    CHECK(c.active(bypass, hz, t += 0.5, true).settings.smooth == Smooth::Off);   // missed: gives way
    CHECK(c.motionYielding(yields) && yields == 1 && c.stats().motionYields == 1 && c.stats().yieldsMissed == 1);
    CHECK(c.stats().largeFellBack && c.largeOriginalNow());
    // for the rest of the video: no coming back
    CHECK(c.active(bypass, hz, t += 500, true).settings.smooth == Smooth::Off && c.stats().motionYields == 1);
    c.newVideo();   // the next video starts with smoothing again
    CHECK(!c.stats().largeFellBack && !c.largeOriginalNow());
    // the classic engine (no Selection) gives way at the first misses after the grace; offline quality never
    c.firstPicture(t, 0, false);
    c.active(bypass, hz, t += SelectGate::GRACE + 0.1, false);
    c.update([](Stats &st) { st.lateReplaced += 3; });
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Off);
    c.newVideo();
    c.setOfflineQuality(true);
    c.firstPicture(t, 0, false);
    c.active(bypass, hz, t += SelectGate::GRACE + 0.1, false);
    c.update([](Stats &st) { st.lateReplaced += 3; });
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Fixed60);
    c.setOfflineQuality(false);
    c.setLargeSource(false);
    setSelectionEngine(selectionWas);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE5-FIX4: 4K's smoothing also goes back to Original when mpv keeps dropping pictures (FIX3's console run: 1698
// drops, 0 missed, the guard never fired) or the film plays slower than real time; not in the grace
TEST(enhance_large_source_gives_way_on_drops_and_slow_playback) {
    Control &c = Control::get();
    bool bypass = false;
    double hz = 0, t = 900;
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    c.setLargeSmoothing(true);
    c.newVideo();
    c.setLargeSource(true);
    c.firstPicture(t, 0, false);
    c.update([](Stats &st) { st.drops += 20; });   // the start's drops: in the grace
    c.noteRealtime(0.5, t + 1);
    CHECK(c.active(bypass, hz, t += 1, false).settings.smooth == Smooth::Fixed60);
    t += SelectGate::GRACE;
    c.active(bypass, hz, t, false);
    c.update([](Stats &st) { st.drops += 2; });   // two drops in the window: not yet
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Fixed60);
    c.update([](Stats &st) { st.drops += 1; });
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Off);
    CHECK(c.stats().yieldsDrops == 1 && c.stats().yieldsMissed == 0 && c.stats().largeFellBack);
    // slower than real time (a 5 s window under 0.97) after the grace
    c.newVideo();
    c.setLargeSource(true);
    c.firstPicture(t, 0, false);
    t += SelectGate::GRACE + 0.1;
    c.active(bypass, hz, t, false);
    c.noteRealtime(0.99, t);
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Fixed60);
    c.noteRealtime(0.90, t);
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Off && c.stats().yieldsSlow == 1);
    // a 1080p source never
    c.newVideo();
    c.setLargeSource(false);
    c.firstPicture(t, 0, false);
    t += SelectGate::GRACE + 0.1;
    c.active(bypass, hz, t, false);
    c.update([](Stats &st) { st.drops += 50; });
    c.noteRealtime(0.5, t);
    CHECK(c.active(bypass, hz, t += 0.5, false).settings.smooth == Smooth::Fixed60 && !c.stats().largeFellBack);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE5-FIX4: motion smoothing for 4K is off by default on the native path: a source larger than 1080p plays at its
// own rate (smoothing asked: Off, counted as largeOriginal); allowed, it smooths; 1080p is never affected
TEST(enhance_large_source_original_unless_allowed) {
    Control &c = Control::get();
    bool bypass = false;
    double hz = 0, t = 1300;
    c.setSettings(make(Picture::Original, Smooth::Fixed60));
    c.setLargeSmoothing(false);
    c.newVideo();
    c.setLargeSource(true);
    CHECK(c.largeOriginalNow() && c.stats().largeOriginal);
    CHECK(c.active(bypass, hz, t, true).settings.smooth == Smooth::Off && c.stats().largeOriginal);
    CHECK(c.stats().motionYields == 0);   // not a give-way: the setting
    c.setLargeSource(false);
    CHECK(!c.largeOriginalNow() && c.active(bypass, hz, t += 1, true).settings.smooth == Smooth::Fixed60);
    CHECK(!c.stats().largeOriginal);
    c.setLargeSource(true);
    c.setLargeSmoothing(true);
    CHECK(!c.largeOriginalNow() && c.active(bypass, hz, t += 1, true).settings.smooth == Smooth::Fixed60);
    // Off asked: nothing to report
    c.setLargeSmoothing(false);
    c.setSettings(make(Picture::Original, Smooth::Off));
    c.active(bypass, hz, t += 1, true);
    CHECK(!c.stats().largeOriginal);
    c.setLargeSmoothing(true);
    c.setLargeSource(false);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE6 (owner's 4K policy of 2026-12-19): a source larger than 1080p is neither smoothed nor restored in the
// product; Picture Restoration Always included (the player then asks for no filter: Playback::processing). Allowed
// (Validation's engineering steps only), it is smoothed and restored as before
TEST(enhance_large_source_never_restored_native6) {
    Control &c = Control::get();
    bool bypass = false;
    double hz = 0, t = 2300;
    c.setSettings(make(Picture::Always, Smooth::Off));   // restoration alone, Always
    c.setLargeSmoothing(false);
    c.newVideo();
    c.setLargeSource(true);
    CHECK(c.largeOriginalNow() && c.stats().largeOriginal);
    const enhance::Settings a = c.active(bypass, hz, t, true).settings;
    CHECK(!a.restore && a.smooth == Smooth::Off && c.stats().largeOriginal);
    // everything asked: nothing done
    c.setSettings(make(Picture::Always, Smooth::Fixed60));
    const enhance::Settings all = c.active(bypass, hz, t += 1, true).settings;
    CHECK(!all.restore && all.smooth == Smooth::Off);
    // a 1080p source keeps both
    c.setLargeSource(false);
    const enhance::Settings hd = c.active(bypass, hz, t += 1, true).settings;
    CHECK(hd.restore && hd.smooth == Smooth::Fixed60 && !c.largeOriginalNow());
    // engineering (allowed): restored and smoothed
    c.setLargeSource(true);
    c.setLargeSmoothing(true);
    const enhance::Settings eng = c.active(bypass, hz, t += 1, true).settings;
    CHECK(eng.restore && eng.smooth == Smooth::Fixed60 && !c.largeOriginalNow());
    // nothing asked: nothing to report
    c.setLargeSmoothing(false);
    c.setSettings(make(Picture::Original, Smooth::Off));
    c.active(bypass, hz, t += 1, true);
    CHECK(!c.stats().largeOriginal);
    c.setLargeSmoothing(true);
    c.setLargeSource(false);
    c.setSettings(enhance::Settings());
    c.newVideo();
}

// NATIVE6: a restored film's lookahead is four groups deeper than the pool's threads (restore-60's misses were inputs
// held back by the room: NATIVE5-FIX6's console), smoothing alone two; Validation's A/B gives back NATIVE5-FIX5's
// UI6: once the source's rate is known the room is half a second (UI5A's console: pairs up to 406 ms, 7 groups 292 ms)
TEST(enhance_film_room_native6) {
    CHECK(!fix5Lookahead());
    CHECK(filmRoom(5, true, 0) == 9 && filmRoom(5, false, 0) == 7 && filmRoom(1, true, 0) == 5);
    CHECK(filmRoom(5, false, 24000.0 / 1001) == 13 && filmRoom(5, true, 24) == 13 && filmRoom(5, false, 25) == 14);
    CHECK(filmRoom(5, false, 30) == 16 && filmRoom(5, false, 60) == FILM_ROOM_MOST);
    CHECK((filmRoom(5, false, 24000.0 / 1001) - 1) / 23.976 > 0.45);   // longer than the longest pair measured
    CHECK(filmRoom(5, false, 5) == 7 && filmRoom(5, true, 5) == 9);    // never less than before
    setFix5Lookahead(true);
    CHECK(filmRoom(5, true, 24) == 7 && filmRoom(5, false, 24) == 7);
    setFix5Lookahead(false);
    CHECK(filmRoom(5, true, 0) == 9);
}

// UI6: where NATIVE4's own pairs already take most of the time there is (ng17-neon 2.9 periods, play-restore-60 3.7 on
// UI5A's console run), Selection is not tried; film scenes (1.6-1.9) as before; one long pair changes nothing
TEST(enhance_select_gate_leaves_a_busy_source_alone) {
    using S = SelectGate::State;
    using W = SelectGate::Why;
    const double period = 1.0 / 24, rate = 1920.0 * 1080 * 24;
    auto run = [&](SelectGate &g, double &t, int pairs, double wholePeriods) {
        int selection = 0;
        for (int i = 0; i < pairs; i++, t += period) {
            const bool sel = g.choose(t, 11 * period, period);
            selection += sel;
            g.done(t, sel ? 0.15 : 0.05, 11 * period, period, sel, false);
            if (!sel) g.wholePair(wholePeriods * period, period);
        }
        return selection;
    };
    double t = 0;
    SelectGate busy;
    busy.restart(t, {rate, true, false});
    CHECK(run(busy, t, 24 * 60, 3.7) == 0 && busy.current() == S::Held && busy.reason() == W::Busy);
    CHECK(run(busy, t, 24 * 10, 1.6) > 0 && busy.selecting());   // the load ended: tried then
    SelectGate film;
    film.restart(t, {rate, false, false});
    CHECK(run(film, t, 24 * 10, 1.9) > 24 * 6 && film.selecting());
    SelectGate one;
    one.restart(t, {rate, false, false});
    run(one, t, 30, 1.6);
    one.wholePair(6 * period, period);   // 367 ms, once
    CHECK(run(one, t, 24 * 5, 1.6) > 24 * 2 && one.selecting());
}

namespace {
    // a film's pairs through the gate: `lead` and `took` in pair periods (one period = 1/24 s), Selection's time when
    // it makes them; returns how many pairs Selection made
    int gateRun(SelectGate &g, double &t, int pairs, double leadPeriods, double selectionTook, double native4Took) {
        const double period = 1.0 / 24;
        int selection = 0;
        for (int i = 0; i < pairs; i++, t += period) {
            const double lead = leadPeriods * period;
            const bool sel = g.choose(t, lead, period);
            selection += sel;
            g.done(t, sel ? selectionTook : native4Took, lead, period, sel, false);
        }
        return selection;
    }
}

// NATIVE5-FIX4: the film gate. NATIVE4's engine in the grace after the first picture, then Selection where the queue has
// room; early back to NATIVE4 on too little slack. No probes. UI5: up to 1080p30, with restoration up to 1080p25; back again after a hold that grows while it keeps giving way.
// UI9: a deep queue is DEEP periods in these tests, as the film queue is since UI7 (half a second: session.cpp's
// filmRoom); it was 6, NATIVE5's queue, with too little left beside DEMOTE_SLACK and Selection's time
constexpr double DEEP = 11;

TEST(enhance_select_gate_admits_by_prior_and_queue) {
    using S = SelectGate::State;
    using W = SelectGate::Why;
    const double rate800p24 = 1920.0 * 800 * 24, rate1080p30 = 1920.0 * 1080 * 30, rate1080p24 = 1920.0 * 1080 * 24;
    double t = 0;
    {   // 800p24, a deep queue: Selection after the grace
        SelectGate g;
        g.restart(t, {rate800p24, false, false});
        CHECK(gateRun(g, t, 24, DEEP, 0.030, 0.012) == 0 && g.current() == S::Grace);   // 1 s: all NATIVE4
        gateRun(g, t, 60, DEEP, 0.030, 0.012);
        CHECK(g.current() == S::Selection && g.reason() == W::Admitted && g.admissions() == 1);
        CHECK(gateRun(g, t, 240, DEEP, 0.030, 0.012) == 240 && g.demotions() == 0);
    }
    {   // UI5: 1080p30 where the queue has room; more pixels a second never
        SelectGate g;
        g.restart(t, {rate1080p30, false, false});
        CHECK(gateRun(g, t, 400, DEEP, 0.044, 0.012) > 300 && g.selecting() && g.reason() == W::Admitted);
        SelectGate k;
        k.restart(t, {1920.0 * 1080 * 50, false, false});
        CHECK(gateRun(k, t, 400, DEEP, 0.044, 0.012) == 0 && k.current() == S::Native4 && k.reason() == W::PixelRate);
    }
    {   // UI5: with restoration (play-film-all, play-restore-60) at 1080p24 with a deep queue, not at 1080p30; a 4K
        // source: never
        SelectGate g;
        g.restart(t, {rate1080p24, true, false});
        CHECK(gateRun(g, t, 400, DEEP, 0.030, 0.012) > 300 && g.selecting());
        SelectGate m;
        m.restart(t, {rate1080p24, true, false});
        CHECK(gateRun(m, t, 200, 2.0, 0.030, 0.012) == 0 && m.current() == S::Grace);   // no room
        SelectGate n;
        n.restart(t, {rate1080p30, true, false});
        CHECK(gateRun(n, t, 400, DEEP, 0.030, 0.012) == 0 && n.current() == S::Native4 && n.reason() == W::Restoration);
        SelectGate k;
        k.restart(t, {rate800p24, false, true});
        CHECK(gateRun(k, t, 400, DEEP, 0.030, 0.012) == 0 && k.reason() == W::Large);
    }
    {   // a shallow queue in the grace: not admitted; UI5: admitted once it has had room for a while
        SelectGate g;
        g.restart(t, {rate800p24, false, false});
        CHECK(gateRun(g, t, 400, 1.2, 0.030, 0.012) == 0 && g.reason() == W::Queue && g.current() == S::Held);
        CHECK(gateRun(g, t, 40, DEEP, 0.030, 0.012) == 0);
        gateRun(g, t, 20, DEEP, 0.030, 0.012);
        CHECK(g.selecting() && g.reason() == W::Promoted);
    }
    {   // a slow start (fewer than GRACE_PAIRS measured): still NATIVE4, still in its grace
        SelectGate g;
        g.restart(t, {rate800p24, false, false});
        g.choose(t + SelectGate::GRACE + 1, 0.2, 1.0 / 24);
        CHECK(g.current() == S::Grace && !g.selecting());
    }
    {   // the start's first pairs short of room (the pipeline filling), then a deep queue: admitted once the last
        // GRACE_PAIRS pairs in a row had room
        SelectGate g;
        g.restart(t, {rate800p24, false, false});
        gateRun(g, t, 80, 0.8, 0.030, 0.012);   // 3.3 s with little room
        CHECK(g.current() == S::Grace);
        gateRun(g, t, 7, DEEP, 0.030, 0.012);
        CHECK(g.current() == S::Grace);
        gateRun(g, t, 2, DEEP, 0.030, 0.012);
        CHECK(g.selecting() && g.reason() == W::Admitted);
    }
}

TEST(enhance_select_gate_demotes_early_and_holds_longer_each_time) {
    using S = SelectGate::State;
    using W = SelectGate::Why;
    const double period = 1.0 / 24, rate = 1920.0 * 800 * 24;
    double t = 0;
    SelectGate g;
    g.restart(t, {rate, false, false});
    gateRun(g, t, 100, DEEP, 0.030, 0.012);
    CHECK(g.selecting());
    // Selection's time grows (a heavy scene) until a pair finishes with less than DEMOTE_SLACK periods to spare:
    // NATIVE4 at once, before any picture is late
    g.done(t, DEEP * period - 0.4 * period, DEEP * period, period, true, false);
    CHECK(g.current() == S::Held && g.reason() == W::Slack && g.demotions() == 1);
    // held: NATIVE4's pairs with a deep queue for HOLD_FIRST s: Selection once more
    CHECK(gateRun(g, t, (int) (SelectGate::HOLD_FIRST * 24) - 5, DEEP, 0.030, 0.012) == 0);
    gateRun(g, t, 60, DEEP, 0.030, 0.012);
    CHECK(g.selecting() && g.reason() == W::Promoted && g.admissions() == 2);
    // the queue runs short (UI9: the first pair with less lead than Selection's time and DEMOTE_MARGIN periods; two in a
    // row and half a period were too late): NATIVE4 for that pair already, and UI5 for twice as long as the first time
    CHECK(g.choose(t, 0.031 + (SelectGate::DEMOTE_MARGIN + 0.5) * period, period));
    CHECK(!g.choose(t + period, 0.031 + (SelectGate::DEMOTE_MARGIN - 0.5) * period, period));
    CHECK(g.current() == S::Held && g.reason() == W::Lead && g.demotions() == 2);
    CHECK(gateRun(g, t, (int) (2 * SelectGate::HOLD_FIRST * 24) - 5, DEEP, 0.030, 0.012) == 0);
    gateRun(g, t, 60, DEEP, 0.030, 0.012);
    CHECK(g.selecting() && g.admissions() == 3);
    // it runs well for a minute: a moment's load after that costs the first hold again
    CHECK(gateRun(g, t, (int) (SelectGate::SETTLED * 24) + 24, DEEP, 0.030, 0.012) == (int) (SelectGate::SETTLED * 24) + 24);
    g.done(t, DEEP * period - 0.4 * period, DEEP * period, period, true, false);
    CHECK(g.current() == S::Held);
    gateRun(g, t, (int) (SelectGate::HOLD_FIRST * 24) + 60, DEEP, 0.030, 0.012);
    CHECK(g.selecting());
    // a load that lasts: the holds grow to HOLD_LONGEST, so few changes in an hour
    const unsigned long long before = g.demotions();
    for (int i = 0; i < 3600 * 24; i++, t += period) {
        const bool sel = g.choose(t, DEEP * period, period);
        g.done(t, sel ? (DEEP - 0.3) * period : 0.012, DEEP * period, period, sel, false);
    }
    CHECK(g.demotions() - before <= 34);
    // a new video starts again
    g.reset();
    g.restart(t, {rate, false, false});
    CHECK(g.current() == S::Grace);
    // a step down of the engine (Control) or a miss while Selection runs: back to NATIVE4 as well
    gateRun(g, t, 100, DEEP, 0.030, 0.012);
    CHECK(g.selecting());
    g.missed(t);
    CHECK(g.current() == S::Held && g.reason() == W::Missed);
    CHECK(gateRun(g, t, (int) (SelectGate::HOLD_MISSED * 24) - 5, DEEP, 0.030, 0.012) == 0);   // UI5: longer after a miss
    // while held, a short NATIVE4 queue restarts the wait
    double u = t;
    gateRun(g, u, (int) (SelectGate::HOLD_MISSED * 24) + 24, 1.0, 0.030, 0.012);
    CHECK(g.current() == S::Held);
}

// UI9: a scene that costs Selection 2.4 times as much for two seconds, through the film queue's own order (13 pairs
// ahead, five workers, first come first served): no picture is missed, because Selection gives way while there is still
// something in the queue. With UI5's thresholds (0.5 / 0.5 / two in a row) this very film missed pictures
TEST(enhance_select_gate_gives_way_before_a_picture_is_missed) {
    const double period = 1.0 / 24, start = 1;
    struct Done { double at; bool selection; double took, lead, whole; };
    for (const double load: {0.9, 1.0, 1.1, 1.2}) {
        SelectGate g;
        g.waitFirst();
        double worker[5] = {}, feeder = 0;
        std::vector<Done> open;
        bool shown = false;
        int missed = 0, selection = 0;
        const int pairs = 24 * 40;
        for (int i = 0; i < pairs; i++) {
            const double due = start + (i + 1) * period;
            feeder = std::max(feeder, std::max(0.0, due - 13 * period)) + 0.013;   // restoration's work first
            double &w = *std::min_element(worker, worker + 5);
            const double begins = std::max(w, feeder);
            for (;;) {   // what was finished before it, in time's order
                auto next = std::min_element(open.begin(), open.end(), [](const Done &a, const Done &b) { return a.at < b.at; });
                if (next == open.end() || next->at > begins) break;
                if (!shown && next->at >= start) {
                    g.restart(start, {1920.0 * 1080 * 24, true, false});
                    shown = true;
                }
                if (next->whole > 0) g.wholePair(next->whole, period);
                else g.done(next->at, next->took, next->lead, period, next->selection, false);
                open.erase(next);
            }
            const double hard = i >= 24 * 20 && i < 24 * 22 ? 2.4 : 1;
            const double lead = due + 0.3 * period - begins;
            const bool sel = g.choose(begins, lead, period);
            selection += sel;
            const double whole = (sel ? 0.150 * hard : 0.080 * (1 + 0.35 * (hard - 1))) * load, took = 0.8 * whole;
            w = begins + whole;
            missed += took > lead;
            open.push_back({begins + took, sel, took, lead, 0});
            if (!sel) open.push_back({begins + whole, sel, 0, 0, whole});
        }
        CHECK(missed == 0);
        CHECK(g.demotions() >= 1 && g.demotions() <= 3 && selection > pairs / 2);   // it did give way, and came back
    }
}

// NATIVE5-FIX2: two engines (two workers) analysing neighbouring pairs share the picture between them: the later one
// finds it built (Selection's source cache), and the results are those of an engine that built everything itself
TEST(enhance_selection_shares_sources_between_workers) {
    const int w = 320, h = 184;
    Buffer pics[3];
    Pyramid small[3];
    for (int k = 0; k < 3; k++) {
        CHECK(pics[k].resize(w, h) && small[k].resize(w, h));
        const Image &im = pics[k].image();
        for (int i = 0; i < 3; i++)
            for (int y = 0; y < im.p[i].height; y++)
                for (int x = 0; x < im.p[i].width; x++)
                    im.p[i].row(y)[x] = (uint8_t) (i ? 128 : 16 + ((x + 3 * k) * 7 + y * 3 + ((x / 9 + y / 7) % 3) * 40) % 200);
        const_cast<Image &>(im).key = newImageKey();   // as a session's keys
        small[k].build(im.p[0]);
    }
    Effort e = effortOf(Quality::High);
    e.select = true;
    PairMotion one, two, alone;
    CHECK(one.resize(w, h) && two.resize(w, h) && alone.resize(w, h));
    uint64_t built0 = 0, shared0 = 0, built1 = 0, shared1 = 0;
    Selection::sourceCounts(built0, shared0);
    CHECK(one.analyse(pics[0].image(), small[0], pics[1].image(), small[1], e));
    CHECK(one.selected() && one.selector().sharedSources() == 0);
    CHECK(two.analyse(pics[1].image(), small[1], pics[2].image(), small[2], e));
    CHECK(two.selected() && two.selector().sharedSources() == 1);   // picture 1: built by `one`
    Selection::sourceCounts(built1, shared1);
    CHECK(built1 - built0 == 3 && shared1 - shared0 == 1);
    // the same pair with pictures that have no key: built for it alone, the same vectors and choice
    Buffer copies[2];
    for (int k = 0; k < 2; k++) {
        CHECK(copies[k].resize(w, h));
        copies[k].copyFrom(pics[k + 1].image());
        const_cast<Image &>(copies[k].image()).key = 0;
    }
    CHECK(alone.analyse(copies[0].image(), small[1], copies[1].image(), small[2], e));
    CHECK(alone.selected() && alone.selector().sharedSources() == 0);
    Buffer o1, o2;
    CHECK(o1.resize(w, h) && o2.resize(w, h));
    const bool m1 = two.render(pics[1].image(), pics[2].image(), 0.5, o1.image());
    const bool m2 = alone.render(copies[0].image(), copies[1].image(), 0.5, o2.image());
    CHECK(m1 == m2);
    if (m1 && m2) {
        bool same = true;
        for (int i = 0; i < 3; i++)
            for (int y = 0; y < o1.image().p[i].height; y++)
                same = same && memcmp(o1.image().p[i].row(y), o2.image().p[i].row(y), (size_t) o1.image().p[i].width) == 0;
        CHECK(same);
    }
    const double *st = two.selector().stageSeconds();
    double sum = 0;
    for (int i = 0; i < Selection::STAGES; i++) {
        CHECK(st[i] >= 0);
        sum += st[i];
    }
    CHECK(sum > 0);
}
