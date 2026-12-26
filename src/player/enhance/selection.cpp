// SPDX-License-Identifier: GPL-3.0-or-later
// NATIVE5's choice of what to draw and its drawing on the processor: see selection.h.

#include "selection.h"
#include <new>
#include <memory>
#include <mutex>
#include <condition_variable>

#include <atomic>

#include "../gpu/select_layout.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <emmintrin.h>

#include "kernels.h"
#include "../../platform/clock.h"
#include "motion.h"

#ifdef V7_SELECTION_TIMING   // tests only: the time of every stage on stderr
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
namespace {
    struct StageTotals {   // printed at the end: the average ms of each stage per call
        std::map<std::string, std::pair<double, int>> m;
        ~StageTotals() { for (auto &e: m) fprintf(stderr, "stage %-10s %6.2f ms x %d\n", e.first.c_str(), 1000 * e.second.first / e.second.second, e.second.second); }
    } stageTotals;
}
#define STAGE(name) do { const double t_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); \
    auto &e_ = stageTotals.m[name]; e_.first += t_ - stageAt; e_.second++; stageAt = t_; } while (0)
static thread_local double stageAt = 0;
#define STAGE_START() (stageAt = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count())
#else
#define STAGE(name) do {} while (0)
#define STAGE_START() do {} while (0)
#endif

namespace enhance {

    using kernel::clampi;
    using kernel::total;

    namespace {

        // Values from the NATIVE5 study (build/v7-n5-work, docs/v7-native/NATIVE5-MOTION.md): 26 real clips, every
        // value on a broad plateau (+-50 % changed the mean by under 0.05 dB) unless said otherwise.
        constexpr int WIN = 12, MARGIN = 2;          // the compared window around an 8x8 block (8: -0.03 dB, 16: +0.0)
        constexpr int AREA = WIN * WIN;
        // smoothness of the fields and of the choice; one sweep each (two: +0.01 dB on average, +0.05 dB for the worst
        // tenth of the pictures, for 16 ms more a pair on the PC: the console's processor cannot spare it)
        constexpr int FIELD_WEIGHT = 24, FIELD_CAP = 16, FIELD_SWEEPS = 1;
        constexpr int CHOICE_WEIGHT = 24, CHOICE_CAP = 16, CHOICE_SWEEPS = 1;
        static_assert(FIELD_CAP == 16 && CHOICE_CAP == 16, "Selection::Around::cost");
        constexpr int OUTSIDE = 10;                  // per pixel: a window that leaves the picture (none to compare)
        constexpr int DETAIL_CREDIT = 8;             // of 16: the matched areas' detail taken off the difference
        constexpr int ALIAS_APART = 32;              // half pixels: a vector one repetition away (dealias)
        constexpr int ANSWER = 8;                    // half pixels (+ 1/16 of the length): a consistent reverse vector
        constexpr int UNSURE = 2, ONE_SIDED = 12, ON_TOP = 8;   // per pixel: costs of those candidates
        constexpr int OTHER_MOVE = 24, OTHERS = 3;   // occluded: this many of the 4 target blocks move this differently
        constexpr int LOOK_ALIKE = 12;               // brightness: blocks whose movement an inconsistent block takes
        // graphics that stay: edges (gradient SGE) that match in place (within HOLD_SAME) in at least HOLD_STRONG of
        // the 64 pixels (HOLD_WEAK beside such a block), and that the block's own vector does not explain better
        constexpr int HOLD_EDGE = 24, HOLD_SAME = 6, HOLD_STRONG = 14, HOLD_WEAK = 5, HOLD_MOVING = 4;
        // trust: a block is bad when its samples differ by TRUST_DIFF per pixel and more than TRUST_DETAIL/16 of its
        // detail; the share of bad blocks in the 7x7 around fades from full (TRUST_FROM %) to none (TRUST_TO %)
        constexpr int TRUST_DIFF = 14, TRUST_DETAIL = 22, TRUST_FROM = 10, TRUST_TO = 40, TRUST_RADIUS = 3;
        // UI5: the holes of an object's movement closed (mend()), and where the movement falls apart the plain picture
        // instead of torn pieces (trusting()'s loose blocks; only where LOOSE_BAD % of the blocks do not match either: a
        // turning sign's movement differs from block to block as well, and is right). On 9 hard film and sport clips (tests/v7-film): torn edges
        // 0.072 -> 0.053 per mille of the pixels, +0.15 dB; nothing changed on 18 quiet ones
        constexpr int MEND_RADIUS = 3, MEND_NEAR = 8, MEND_LEAST = 16, MEND_RATIO = 2, MEND_WORSE = 16, MEND_ONE = 12, MEND_GOOD = 20;
        constexpr int LOOSE_NEAR = 10, LOOSE_OTHERS = 3, LOOSE_FROM = 30, LOOSE_TO = 55, LOOSE_BAD = 8;
        // UI5, calm(): half pixels; the mean gradient a window needs, the share (of 16) of it that may differ, and how much
        // more than at the far away look-alike
        constexpr int CALM_STILL = 32, CALM_LONG = 32, CALM_EDGES = 6, CALM_SAME = 13, CALM_WORSE = 40;
        constexpr int HOLD_LONG = 8;                 // half pixels: shorter vectors pass over graphics unchanged

        // gpu/select.cl makes the same choice with these values
        static_assert(SL_WIN == WIN && SL_MARGIN == MARGIN && SL_AREA == AREA && SL_OUTSIDE == OUTSIDE
                      && SL_DETAIL_CREDIT == DETAIL_CREDIT && SL_UNSURE == UNSURE && SL_ONE_SIDED == ONE_SIDED
                      && SL_ON_TOP == ON_TOP && SL_CHOICE_WEIGHT == CHOICE_WEIGHT && SL_CHOICE_CAP == CHOICE_CAP
                      && SL_TRUST_DIFF == TRUST_DIFF && SL_TRUST_DETAIL == TRUST_DETAIL && SL_TRUST_FROM == TRUST_FROM
                      && SL_TRUST_TO == TRUST_TO && SL_TRUST_RADIUS == TRUST_RADIUS && SL_HOLD_LONG == HOLD_LONG
                      && SL_MEND_RADIUS == MEND_RADIUS && SL_MEND_NEAR == MEND_NEAR && SL_MEND_LEAST == MEND_LEAST
                      && SL_MEND_RATIO == MEND_RATIO && SL_MEND_WORSE == MEND_WORSE && SL_MEND_ONE == MEND_ONE
                      && SL_MEND_GOOD == MEND_GOOD && SL_LOOSE_NEAR == LOOSE_NEAR && SL_LOOSE_OTHERS == LOOSE_OTHERS
                      && SL_LOOSE_FROM == LOOSE_FROM && SL_LOOSE_TO == LOOSE_TO && SL_LOOSE_BAD == LOOSE_BAD,
                      "gpu/select_layout.h");
        static_assert(CHOICE_SWEEPS == 1, "gpu/select.cl: one sweep, the graphics rule, then selMend");
        static_assert(SL_MODE_BOTH == MODE_BOTH && SL_MODE_FROM == MODE_FROM && SL_MODE_TO == MODE_TO
                      && SL_MODE_SIDES == MODE_SIDES && SL_MODE_HOLD == MODE_HOLD, "gpu/select_layout.h");

        std::atomic<uint64_t> analyses{0};

        inline int part(int v, int share) { return (v * share + 128) >> 8; }

        inline int dist(int ax, int ay, int bx, int by) { return std::abs(ax - bx) + std::abs(ay - by); }

        // Catmull-Rom at 1/8 pixels, of 64
        constexpr int CR[8][4] = {{0, 64, 0, 0}, {-3, 62, 5, 0}, {-5, 57, 13, -1}, {-6, 50, 22, -2},
                                  {-4, 36, 36, -4}, {-2, 22, 50, -6}, {-1, 13, 57, -5}, {0, 5, 62, -3}};

        inline int texel(const Plane &p, int x, int y) {
            return p.row(clampi(y, 0, p.height - 1))[clampi(x, 0, p.width - 1)];
        }

        // a half pixel position, the rounded average of its 2 or 4 neighbours (kernel::fetch, gpu/paint.cl sample())
        inline int halfSample(const Plane &p, int x2, int y2) {
            const int x = x2 >> 1, y = y2 >> 1, hx = x2 & 1, hy = y2 & 1;
            const int a = texel(p, x, y);
            if (!hx && !hy) return a;
            const int b = texel(p, x + hx, y + hy);
            if (!hx || !hy) return (a + b + 1) >> 1;
            return (a + b + texel(p, x + 1, y) + texel(p, x, y + 1) + 2) >> 2;
        }

        // near + (far - near) * weight where the two agree (motion.cpp's mixed(), one pixel)
        inline int mixed(int near, int far, int farWeight) {
            constexpr int SAME = 12, DIFFERENT = 28;
            const int d = far - near;
            const int agree = clampi(DIFFERENT - std::abs(d), 0, DIFFERENT - SAME);
            return near + ((d * agree * farWeight + 128) >> 8);
        }

        void bands(const SplitWork &split, int n, const std::function<void(int)> &f) {
            if (split) {
                split(n, f);
            } else {
                for (int i = 0; i < n; i++) f(i);
            }
        }

        template<typename T>
        inline void add(T *list, int &n, const T &v, int cap) {
            for (int i = 0; i < n; i++) {
                if (list[i] == v) return;
            }
            if (n < cap) list[n++] = v;
        }
    }

    int fineSample(const Plane &p, int x8, int y8) {
        const int x = x8 >> 3, y = y8 >> 3;
        const int *cx = CR[x8 & 7], *cy = CR[y8 & 7];
        int t = 0;
        for (int j = 0; j < 4; j++) {
            if (!cy[j]) continue;
            const uint8_t *row = p.row(clampi(y + j - 1, 0, p.height - 1));
            int s = 0;
            for (int i = 0; i < 4; i++) {
                if (cx[i]) s += cx[i] * row[clampi(x + i - 1, 0, p.width - 1)];
            }
            t += cy[j] * s;
        }
        return clampi((t + 2048) >> 12, 0, 255);
    }

    // ---- padded planes ---------------------------------------------------------------------------------------------

    bool Selection::Padded::resize(int w, int h) {
        width = w;
        height = h;
        stride = (w + 2 * PAD + 16 + 15) & ~15;
        const size_t plane = (size_t) stride * (size_t) (h + 2 * PAD + 1);
        try {
            memory.assign(5 * plane + 64, 0);
        } catch (...) {
            return false;
        }
        uint8_t *aligned = memory.data() + ((64 - ((uintptr_t) memory.data() & 63)) & 63);
        for (int q = 0; q < 5; q++) base[q] = aligned + q * plane;
        return true;
    }

    // NATIVE5-FIX1: rows in bands at once (every row is written by one band; the second pass reads the next row)
    void Selection::Padded::build(const Plane &p, const SplitWork &split) {
        const int rows = height + 2 * PAD + 1, last = (int) stride - PAD;   // columns [-PAD, last)
        bands(split, BANDS, [&](int band) {
        for (int y = -PAD + rows * band / BANDS; y < -PAD + rows * (band + 1) / BANDS; y++) {
            const uint8_t *src = p.row(clampi(y, 0, height - 1));
            uint8_t *dst = base[0] + (y + PAD) * stride + PAD;
            memset(dst - PAD, src[0], PAD);
            memcpy(dst, src, (size_t) width);
            memset(dst + width, src[width - 1], (size_t) (last - width));
        }
        });
        bands(split, BANDS, [&](int band) {
        const __m128i zero = _mm_setzero_si128(), two = _mm_set1_epi16(2);
        for (int y = -PAD + rows * band / BANDS; y < -PAD + rows * (band + 1) / BANDS; y++) {
            const uint8_t *f = base[0] + (y + PAD) * stride;
            const uint8_t *g = y + 1 < height + PAD + 1 ? f + stride : f;
            uint8_t *hh = base[1] + (y + PAD) * stride, *vv = base[2] + (y + PAD) * stride,
                    *hv = base[3] + (y + PAD) * stride;
            const int n = (int) stride - 1;   // the last column has no right neighbour: itself
            int x = 0;
            for (; x + 16 <= n; x += 16) {
                const __m128i a = kernel::load16(f + x), b = kernel::load16(f + x + 1);
                const __m128i c = kernel::load16(g + x), d = kernel::load16(g + x + 1);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(hh + x), _mm_avg_epu8(a, b));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(vv + x), _mm_avg_epu8(a, c));
                // (the halves chosen by a flag: an intrinsic's address is no function below -O2, and the link fails)
                auto sum = [&](bool high) {
                    const auto un = [&](__m128i v) {
                        return high ? _mm_unpackhi_epi8(v, zero) : _mm_unpacklo_epi8(v, zero);
                    };
                    return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_add_epi16(un(a), un(b)),
                                                                      _mm_add_epi16(un(c), un(d))), two), 2);
                };
                _mm_storeu_si128(reinterpret_cast<__m128i *>(hv + x), _mm_packus_epi16(sum(false), sum(true)));
            }
            for (; x < (int) stride; x++) {
                const int r = std::min(x + 1, n);
                hh[x] = (uint8_t) ((f[x] + f[r] + 1) >> 1);
                vv[x] = (uint8_t) ((f[x] + g[x] + 1) >> 1);
                hv[x] = (uint8_t) ((f[x] + f[r] + g[x] + g[r] + 2) >> 2);
            }
            // the gradient: the padding repeats the edge, so it is 0 there as texel()'s clamping makes it
            uint8_t *gr = base[4] + (y + PAD) * stride;
            x = 0;
            for (; x + 16 <= n; x += 16) {
                const __m128i a = kernel::load16(f + x), b = kernel::load16(f + x + 1), c = kernel::load16(g + x);
                const __m128i dx = _mm_or_si128(_mm_subs_epu8(a, b), _mm_subs_epu8(b, a));
                const __m128i dy = _mm_or_si128(_mm_subs_epu8(a, c), _mm_subs_epu8(c, a));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(gr + x), _mm_max_epu8(dx, dy));
            }
            for (; x < (int) stride; x++) {
                const int r = std::min(x + 1, n);
                gr[x] = (uint8_t) std::max(std::abs(f[x] - f[r]), std::abs(f[x] - g[x]));
            }
        }
        });
    }

    // ---- per pair ---------------------------------------------------------------------------------------------------

    bool Selection::resize(int width, int height) {
        w = width;
        h = height;
        fc = (width + 15) / 16 * 2;
        fr = (height + 15) / 16 * 2;
        aw = width / 4 + 1;
        ah = height / 4 + 1;
        sa.reset();
        sb.reset();
        return true;
    }

    bool Selection::gone(int x2, int y2) const {
        return x2 < -8 || y2 < -8 || x2 + 16 > 2 * w + 8 || y2 + 16 > 2 * h + 8;
    }

    int Selection::activityAt(const std::vector<int> &m, int x2, int y2) const {
        const int c = clampi((x2 / 2 + 4 + 2) >> 2, 0, aw - 1), r = clampi((y2 / 2 + 4 + 2) >> 2, 0, ah - 1);
        return m[(size_t) (r * aw + c)];
    }

    // the 12x12 windows around the 8x8 blocks at these half pixel positions (not gone(): inside the padding), every
    // second row counted twice (all rows: within 0.01 dB on the NATIVE5 clips, twice the time)
    int Selection::windowSad(const Padded &a, int ax2, int ay2, const Padded &b, int bx2, int by2, int limit) const {
        const uint8_t *p = a.at((ax2 & 1) | (ay2 & 1) << 1, (ax2 >> 1) - MARGIN, (ay2 >> 1) - MARGIN);
        const uint8_t *q = b.at((bx2 & 1) | (by2 & 1) << 1, (bx2 >> 1) - MARGIN, (by2 >> 1) - MARGIN);
        const __m128i mask = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0, 0);
        const ptrdiff_t sa = 2 * a.stride, sb = 2 * b.stride;
        __m128i sum = _mm_setzero_si128();
        for (int j = 0; j < WIN / 2; j++) {
            const __m128i x = _mm_and_si128(kernel::load16(p), mask), y = _mm_and_si128(kernel::load16(q), mask);
            sum = _mm_add_epi64(sum, _mm_sad_epu8(x, y));
            p += sa;
            q += sb;
            if (j == 2 && 2 * total(sum) >= limit) break;
        }
        return 2 * total(sum);
    }

    int Selection::windowSadFull(const Padded &a, int ax2, int ay2, const Padded &b, int bx2, int by2, int limit) const {
        const uint8_t *p = a.at((ax2 & 1) | (ay2 & 1) << 1, (ax2 >> 1) - MARGIN, (ay2 >> 1) - MARGIN);
        const uint8_t *q = b.at((bx2 & 1) | (by2 & 1) << 1, (bx2 >> 1) - MARGIN, (by2 >> 1) - MARGIN);
        const __m128i mask = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0, 0);
        __m128i sum = _mm_setzero_si128();
        for (int j = 0; j < WIN; j++) {
            sum = _mm_add_epi64(sum, _mm_sad_epu8(_mm_and_si128(kernel::load16(p), mask), _mm_and_si128(kernel::load16(q), mask)));
            p += a.stride;
            q += b.stride;
            if ((j & 3) == 3 && j + 1 < WIN && total(sum) >= limit) break;
        }
        return total(sum);
    }

    // detail (mean absolute deviation x 256, every second row) of the 16x16 window around every 4th pixel
    static void activityOf(const Selection::Padded &p, int aw, int ah, std::vector<int> &o, const SplitWork &split) {
        o.resize((size_t) (aw * ah));
        bands(split, Selection::BANDS, [&](int band) {
        const __m128i zero = _mm_setzero_si128();
        for (int r = ah * band / Selection::BANDS; r < ah * (band + 1) / Selection::BANDS; r++) {
            for (int c = 0; c < aw; c++) {
                const uint8_t *s = p.at(0, 4 * c - 8, 4 * r - 8);
                __m128i rows[8], sum = zero;
                for (int j = 0; j < 8; j++) {
                    rows[j] = kernel::load16(s + 2 * j * p.stride);
                    sum = _mm_add_epi64(sum, _mm_sad_epu8(rows[j], zero));
                }
                const int m = (total(sum) + 64) / 128;
                const __m128i mean = _mm_set1_epi8((char) m);
                __m128i d = zero;
                for (int j = 0; j < 8; j++) d = _mm_add_epi64(d, _mm_sad_epu8(rows[j], mean));
                o[(size_t) (r * aw + c)] = total(d) * 2;
            }
        }
        });
    }

    static void meansOf(const Selection::Padded &p, int fc, int fr, std::vector<int> &o, const SplitWork &split) {
        o.resize((size_t) (fc * fr));
        bands(split, Selection::BANDS, [&](int band) {
        const __m128i zero = _mm_setzero_si128();
        for (int r = fr * band / Selection::BANDS; r < fr * (band + 1) / Selection::BANDS; r++) {
            for (int c = 0; c < fc; c++) {
                const uint8_t *s = p.at(0, 8 * c, 8 * r);
                __m128i sum = zero;
                for (int j = 0; j < 8; j += 2) {
                    sum = _mm_add_epi64(sum, _mm_sad_epu8(kernel::pair8(s + j * p.stride, s + (j + 1) * p.stride), zero));
                }
                o[(size_t) (r * fc + c)] = total(sum) / 64;
            }
        }
        });
    }

    void Selection::build16(const Vector *v16, int cols, int rows, std::vector<V> &f) const {
        f.resize((size_t) (fc * fr));
        for (int r = 0; r < fr; r++) {
            for (int c = 0; c < fc; c++) {
                const Vector &v = v16[clampi(r / 2, 0, rows - 1) * cols + clampi(c / 2, 0, cols - 1)];
                f[(size_t) (r * fc + c)] = {v.x, v.y};
            }
        }
    }

    // the 8 neighbours of (c, r) with their weights, those of other bands as they were at the start of the sweep
    void Selection::neighbours(const std::vector<V> &f, int c, int r, Around &o) const {
        static const int D[8][3] = {{-1, 0, 2}, {1, 0, 2}, {0, -1, 2}, {0, 1, 2}, {-1, -1, 1}, {1, -1, 1}, {-1, 1, 1},
                                    {1, 1, 1}};
        o.n = 0;
        for (const auto &d: D) {
            const int cc = c + d[0], rr = r + d[1];
            if (cc < 0 || rr < 0 || cc >= fc || rr >= fr) continue;
            const V &q = f[(size_t) (rr * fc + cc)];
            o.x[o.n] = q.x;
            o.y[o.n] = q.y;
            o.w[o.n] = d[2];
            o.n++;
        }
    }

    namespace {
        inline uint32_t pack(int x, int y) { return (uint32_t) (uint16_t) x | (uint32_t) (uint16_t) y << 16; }
        inline int unpackX(uint32_t v) { return (int16_t) (v & 0xffff); }
        inline int unpackY(uint32_t v) { return (int16_t) (v >> 16); }
    }

    // FIELD_SWEEPS per direction: every 8x8 block takes, of its own vector, those of its 3x3 neighbours and of the blocks
    // two away, the one with the least difference of the 12x12 window plus FIELD_WEIGHT times its distance to the 8
    // neighbours (capped at 16; the sides count twice). Bands of rows at once, each reading the others as they were at
    // the start of the sweep.
    // NATIVE5: in a repeating pattern (stripes, seats, a fence, a tiled floor) a block also matches one repetition away,
    // and the search can lock onto that in one direction and not in the other (host test
    // enhance_interpolation_takes_the_short_movement_of_a_pattern: stripes moving (-3, 2), the backward search at
    // (-96, 96)). The fields' smoothness then keeps the whole wrong area. A block whose vector the other direction
    // does not answer takes the reversed vector found at its target instead, when that is shorter and its window
    // matches at least as well, and lies a repetition away (ALIAS_APART: a 16 pixel period or more; nearer ones are the
    // ordinary disagreements the consistency step handles): the pattern's true movement is the short one, and a block
    // the other direction answers (a real large movement) is never touched. Blocks only read `g` and write themselves.
    // Measured on the 15 hard clips: 30.37 / 28.40 dB (without: 30.38 / 28.40; a 1/16 margin or no distance cost
    // 0.01 - 0.02 dB of p10).
    void Selection::dealias(std::vector<V> &f, const std::vector<V> &g, const Padded &a, const Padded &b,
                            const SplitWork &split) const {
        bands(split, BANDS, [&](int band) {
            const int r0 = fr * band / BANDS, r1 = fr * (band + 1) / BANDS;
            for (int r = r0; r < r1; r++) {
                for (int c = 0; c < fc; c++) {
                    V &own = f[(size_t) (r * fc + c)];
                    const int tx = 16 * c + own.x, ty = 16 * r + own.y;   // its target, half pixels
                    const int tc = std::min(std::max((tx + 8) >> 4, 0), fc - 1), tr = std::min(std::max((ty + 8) >> 4, 0), fr - 1);
                    const V back = g[(size_t) (tr * fc + tc)], rev{-back.x, -back.y};
                    const int ownLength = std::abs(own.x) + std::abs(own.y);
                    if (std::abs(rev.x - own.x) + std::abs(rev.y - own.y) < ALIAS_APART
                        || std::abs(rev.x) + std::abs(rev.y) >= ownLength || gone(16 * c + rev.x, 16 * r + rev.y)) {
                        continue;   // answered (or nearly), or not shorter, or leaving the picture
                    }
                    const int mine = gone(tx, ty) ? OUTSIDE * AREA : windowSadFull(a, 16 * c, 16 * r, b, tx, ty, INT_MAX);
                    if (windowSadFull(a, 16 * c, 16 * r, b, 16 * c + rev.x, 16 * r + rev.y, mine + 1) <= mine) {
                        own = rev;
                    }
                }
            }
        });
    }

    // UI5: blinds, railings, shelves: every slat looks like the next, and where the light between them changes (somebody
    // walks past behind the window) the search finds a better likeness one or more slats away. The whole patch then moves
    // there and back: torn pieces in a scene that stands still, which is where a viewer sees them best (tests/v7-film,
    // "bar"). dealias() cannot tell: both directions often answer each other, and the brightness matches better there.
    // The edges tell it: they stayed. So in a place that hardly moves (the middle of the 5x5 vectors around is shorter
    // than CALM_STILL), a block with a movement CALM_LONG or more away from that (or from none) gives it up when its
    // edges are where the short movement says. A thing that really moves fast there has edges of its own, which are not.
    // Measured: "bar" 42.65 -> 44.09 dB, visible faults 8.0 -> 1.4 % of its pictures; none of the other clips changed by
    // more than 0.03 dB.
    void Selection::calm(const Padded &a, const Padded &b, const Vector *v16, int cols, int rows, std::vector<V> &f,
                         const SplitWork &split) const {
        constexpr int AROUND = 2, SIDE = 12, EDGE = 2, PIXELS = SIDE * SIDE;
        // the difference of the two gradients in the 12x12 window, and how much gradient there is
        auto edges = [&](int c, int r, V v, int &there) {
            const int bx = clampi(8 * c + ((v.x + 1) >> 1), -4, w - 4), by = clampi(8 * r + ((v.y + 1) >> 1), -4, h - 4);
            const __m128i zero = _mm_setzero_si128(), twelve = _mm_setr_epi32(-1, -1, -1, 0);
            __m128i apart = zero, sum = zero;
            for (int y = -EDGE; y < SIDE - EDGE; y++) {
                const __m128i p = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a.at(4, 8 * c - EDGE, 8 * r + y))), twelve);
                const __m128i q = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i *>(b.at(4, bx - EDGE, by + y))), twelve);
                apart = _mm_add_epi64(apart, _mm_sad_epu8(p, q));
                sum = _mm_add_epi64(sum, _mm_sad_epu8(_mm_max_epu8(p, q), zero));
            }
            there = _mm_cvtsi128_si32(sum) + _mm_cvtsi128_si32(_mm_srli_si128(sum, 8));
            return _mm_cvtsi128_si32(apart) + _mm_cvtsi128_si32(_mm_srli_si128(apart, 8));
        };
        bands(split, BANDS, [&](int band) {
            for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                for (int c = 0; c < fc; c += 2) {   // the two columns of a 16x16 block
                    V *const row = &f[(size_t) (r * fc)];
                    const int end = std::min(c + 2, fc);
                    bool any = false;
                    for (int i = c; i < end; i++) any = any || dist(row[i].x, row[i].y, 0, 0) >= CALM_LONG / 2;
                    if (!any) continue;
                    int16_t x[25], y[25];
                    int n = 0;
                    for (int j = std::max(0, r / 2 - AROUND); j <= std::min(rows - 1, r / 2 + AROUND); j++) {
                        for (int i = std::max(0, c / 2 - AROUND); i <= std::min(cols - 1, c / 2 + AROUND); i++) {
                            x[n] = v16[j * cols + i].x;
                            y[n++] = v16[j * cols + i].y;
                        }
                    }
                    if (n == 0) continue;
                    std::nth_element(x, x + n / 2, x + n);
                    std::nth_element(y, y + n / 2, y + n);
                    const V middle{x[n / 2], y[n / 2]};
                    if (dist(middle.x, middle.y, 0, 0) >= CALM_STILL) continue;   // the place itself moves
                    for (int i = c; i < end; i++) {
                        const V own = row[i];
                        int before = -1;
                        for (const V v: {middle, V()}) {
                            if (dist(v.x, v.y, own.x, own.y) < CALM_LONG || dist(v.x, v.y, 0, 0) >= dist(own.x, own.y, 0, 0)
                                || gone(16 * i + v.x, 16 * r + v.y)) {
                                continue;
                            }
                            int there = 0, unused = 0;
                            const int here = edges(i, r, v, there);
                            if (before < 0) before = edges(i, r, own, unused);
                            if (there >= CALM_EDGES * PIXELS && here * 16 <= CALM_SAME * there && here <= before + CALM_WORSE * PIXELS) {
                                row[i] = v;
                                break;
                            }
                        }
                    }
                }
            }
        });
    }

    void Selection::field(const Padded &a, const Padded &b, std::vector<V> &f, const SplitWork &split) {
        std::vector<uint32_t> cur((size_t) (fc * fr)), old;
        for (size_t i = 0; i < cur.size(); i++) cur[i] = pack(f[i].x, f[i].y);
        for (int it = 0; it < FIELD_SWEEPS; it++) {
            old = cur;
            bands(split, BANDS, [&](int band) {
                const int r0 = fr * band / BANDS, r1 = fr * (band + 1) / BANDS, n = (r1 - r0) * fc;
                auto row = [&](int rr) -> const uint32_t * {
                    return (rr >= r0 && rr < r1 ? cur.data() : old.data()) + (size_t) rr * (size_t) fc;
                };
                for (int i = 0; i < n; i++) {
                    const int k = (it & 1) ? r0 * fc + n - 1 - i : r0 * fc + i, c = k % fc, r = k / fc;
                    // the candidates in their order: its own vector, the 3x3 around it (raster order), the four two
                    // away (left, above, right, below). Equal ones need no dedupe: they cost the same and only a
                    // lower cost replaces the best, so the first of them decides as before.
                    alignas(16) int16_t sx[16], sy[16];
                    uint32_t src[16];
                    int valid = 0;   // bit per candidate
                    const uint32_t *rows3[3] = {r > 0 ? row(r - 1) : nullptr, row(r), r + 1 < fr ? row(r + 1) : nullptr};
                    int n0 = 0;
                    auto put = [&](uint32_t v, bool ok) {
                        src[n0] = ok ? v : 0;
                        sx[n0] = (int16_t) unpackX(src[n0]);
                        sy[n0] = (int16_t) unpackY(src[n0]);
                        valid |= (int) ok << n0;
                        n0++;
                    };
                    put(cur[(size_t) k], true);
                    // the 8 neighbours (16-bit lanes; outside: weight 0) with their weights (sides 2, corners 1)
                    alignas(16) int16_t lx[8], ly[8], lw[8];
                    for (int j = 0; j < 3; j++) {
                        for (int q = 0; q < 3; q++) {
                            if (j == 1 && q == 1) continue;   // itself: its own vector, above
                            const int cc = c + q - 1;
                            const bool ok = rows3[j] != nullptr && cc >= 0 && cc < fc;
                            put(ok ? rows3[j][cc] : 0, ok);
                            const int at = j * 3 + q - (j * 3 + q > 4);   // 0 .. 7
                            lx[at] = sx[n0 - 1];
                            ly[at] = sy[n0 - 1];
                            lw[at] = (int16_t) (ok ? ((j == 1 || q == 1) ? 2 : 1) : 0);
                        }
                    }
                    put(c >= 2 ? row(r)[c - 2] : 0, c >= 2);
                    put(r >= 2 ? row(r - 2)[c] : 0, r >= 2);
                    put(c + 2 < fc ? row(r)[c + 2] : 0, c + 2 < fc);
                    put(r + 2 < fr ? row(r + 2)[c] : 0, r + 2 < fr);
                    sx[13] = sx[14] = sx[15] = sy[13] = sy[14] = sy[15] = 0;
                    {   // all the same as its own: nothing to choose
                        bool all = true;
                        for (int j = 1; j < 13; j++) all = all && (!((valid >> j) & 1) || src[j] == src[0]);
                        if (all) continue;
                    }
                    // the smoothness cost of all candidates at once (lanes = candidates)
                    const __m128i cap = _mm_set1_epi16(FIELD_CAP), zero = _mm_setzero_si128();
                    const __m128i cx0 = _mm_load_si128(reinterpret_cast<const __m128i *>(sx)),
                                  cx1 = _mm_load_si128(reinterpret_cast<const __m128i *>(sx + 8));
                    const __m128i cy0 = _mm_load_si128(reinterpret_cast<const __m128i *>(sy)),
                                  cy1 = _mm_load_si128(reinterpret_cast<const __m128i *>(sy + 8));
                    __m128i acc0 = zero, acc1 = zero;
                    for (int q = 0; q < 8; q++) {
                        if (!lw[q]) continue;
                        const __m128i nx = _mm_set1_epi16(lx[q]), ny = _mm_set1_epi16(ly[q]);
                        auto term = [&](__m128i cx, __m128i cy) {
                            const __m128i dx = _mm_sub_epi16(cx, nx), dy = _mm_sub_epi16(cy, ny);
                            const __m128i ax = _mm_min_epi16(_mm_max_epi16(dx, _mm_sub_epi16(zero, dx)), cap);
                            const __m128i ay = _mm_min_epi16(_mm_max_epi16(dy, _mm_sub_epi16(zero, dy)), cap);
                            const __m128i t = _mm_min_epi16(_mm_add_epi16(ax, ay), cap);
                            return lw[q] == 2 ? _mm_add_epi16(t, t) : t;
                        };
                        acc0 = _mm_add_epi16(acc0, term(cx0, cy0));
                        acc1 = _mm_add_epi16(acc1, term(cx1, cy1));
                    }
                    alignas(16) int16_t smoothCost[16];   // at most 12 x 16: 16 bits
                    _mm_store_si128(reinterpret_cast<__m128i *>(smoothCost), acc0);
                    _mm_store_si128(reinterpret_cast<__m128i *>(smoothCost + 8), acc1);
                    int best = INT_MAX, tested = 0;
                    uint32_t bv = src[0], seen[13];
                    for (int j = 0; j < 13; j++) {
                        if (!((valid >> j) & 1)) continue;
                        const int s = smoothCost[j] * FIELD_WEIGHT;
                        if (s >= best) continue;
                        bool again = false;   // measured already (an equal candidate before it)
                        for (int q = 0; q < tested; q++) again = again || seen[q] == src[j];
                        if (again) continue;
                        seen[tested++] = src[j];
                        const int vx = sx[j], vy = sy[j];
                        const int bx = 16 * c + vx, by = 16 * r + vy;
                        const int d = gone(bx, by) ? OUTSIDE * AREA : windowSadFull(a, 16 * c, 16 * r, b, bx, by, best - s);
                        if (d + s < best) {
                            best = d + s;
                            bv = src[j];
                        }
                    }
                    cur[(size_t) k] = bv;
                }
            });
        }
        for (size_t i = 0; i < cur.size(); i++) f[i] = {unpackX(cur[i]), unpackY(cur[i])};
    }

    // NATIVE5-FIX1: bands of rows at once (each block writes only itself)
    void Selection::consistent(const std::vector<V> &f, const std::vector<V> &g, std::vector<uint8_t> &o,
                               const SplitWork &split) const {
        std::vector<uint8_t> t((size_t) (fc * fr), 0);
        bands(split, BANDS, [&](int band) {
        for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
            for (int c = 0; c < fc; c++) {
                const V v = f[(size_t) (r * fc + c)];
                const int x2 = 16 * c + v.x, y2 = 16 * r + v.y;
                if (gone(x2, y2)) {
                    t[(size_t) (r * fc + c)] = 1;
                    continue;
                }
                int best = INT_MAX;   // any of the up to four blocks it lands on
                for (int j = 0; j < 2; j++) {
                    for (int i = 0; i < 2; i++) {
                        const int cc = clampi((x2 >> 4) + i, 0, fc - 1), rr = clampi((y2 >> 4) + j, 0, fr - 1);
                        const V q = g[(size_t) (rr * fc + cc)];
                        best = std::min(best, std::abs(v.x + q.x) + std::abs(v.y + q.y));
                    }
                }
                t[(size_t) (r * fc + c)] = best > ANSWER + (std::abs(v.x) + std::abs(v.y)) / 16;
            }
        }
        });
        o = t;   // single blocks: the majority around
        bands(split, BANDS, [&](int band) {
        for (int r = std::max(1, fr * band / BANDS); r < std::min(fr - 1, fr * (band + 1) / BANDS); r++) {
            for (int c = 1; c + 1 < fc; c++) {
                int n = 0;
                for (int j = -1; j <= 1; j++) {
                    for (int i = -1; i <= 1; i++) n += t[(size_t) ((r + j) * fc + c + i)];
                }
                o[(size_t) (r * fc + c)] = n >= 5 || (t[(size_t) (r * fc + c)] && n >= 3);
            }
        }
        });
    }

    // inconsistent blocks take the movement of the consistent ones around them that look alike (the background's,
    // not the object's in front of it), from the known ones inwards
    void Selection::extend(std::vector<V> &f, const std::vector<uint8_t> &o, const std::vector<int> &m,
                           const SplitWork &split) {
        std::vector<uint8_t> have(o.size());
        for (size_t i = 0; i < o.size(); i++) have[i] = !o[i];
        // A block stays unknown only while no known block lies in its 5x5: after the first round only those next to a
        // block found in the last round can change (near[]).
        std::vector<uint8_t> near(o.size(), 1);
        std::vector<int> unknown, next;
        for (int k = 0; k < fc * fr; k++) {
            if (!have[(size_t) k]) unknown.push_back(k);
        }
        for (int it = 1; it < 64 && !unknown.empty(); it++) {
            next.clear();
            // every unknown block reads only known ones and writes only itself: bands of the list at once
            std::vector<uint8_t> found(unknown.size(), 0);
            bands(split, BANDS, [&](int band) {
                const size_t u0 = unknown.size() * (size_t) band / BANDS, u1 = unknown.size() * (size_t) (band + 1) / BANDS;
                for (size_t u = u0; u < u1; u++) {
                    const int kk = unknown[u], c = kk % fc, r = kk / fc;
                    const size_t k = (size_t) kk;
                    if (!near[k]) continue;
                    // the known blocks around, grouped by vector (first seen first): how much each vector counts,
                    // summed over the blocks that have it (how alike each looks)
                    int ux[24], uy[24], uf[24], n = 0;
                    for (int j = -2; j <= 2; j++) {
                        for (int i = -2; i <= 2; i++) {
                            const int cc = c + i, rr = r + j;
                            if (cc < 0 || rr < 0 || cc >= fc || rr >= fr) continue;
                            const size_t o2 = (size_t) (rr * fc + cc);
                            if (!have[o2]) continue;
                            const int weight = std::max(1, 64 - 64 * std::abs(m[k] - m[o2]) / (4 * LOOK_ALIKE));
                            int q = 0;
                            while (q < n && !(ux[q] == f[o2].x && uy[q] == f[o2].y)) q++;
                            if (q == n) {
                                ux[n] = f[o2].x;
                                uy[n] = f[o2].y;
                                uf[n] = 0;
                                n++;
                            }
                            uf[q] += weight;
                        }
                    }
                    int best = -1;
                    V bv;
                    for (int q = 0; q < n; q++) {   // each vector, by the blocks that move within 8 half pixels of it
                        int weight = 0;
                        for (int i = 0; i < n; i++) {
                            const int dv = dist(ux[i], uy[i], ux[q], uy[q]);
                            if (dv <= 8) weight += (8 - dv) * uf[i];
                        }
                        if (weight > best) {
                            best = weight;
                            bv = {ux[q], uy[q]};
                        }
                    }
                    if (best >= 0) {
                        f[k] = bv;
                        found[u] = 1;
                    }
                }
            });
            for (size_t u = 0; u < unknown.size(); u++) {
                near[(size_t) unknown[u]] = 0;
                if (!found[u]) next.push_back(unknown[u]);
            }
            if (next.size() == unknown.size()) break;
            for (size_t u = 0; u < unknown.size(); u++) {
                if (!found[u]) continue;
                const int kk = unknown[u], c = kk % fc, r = kk / fc;
                have[(size_t) kk] = 1;
                for (int rr = std::max(0, r - 2); rr <= std::min(fr - 1, r + 2); rr++) {
                    for (int cc = std::max(0, c - 2); cc <= std::min(fc - 1, c + 2); cc++) near[(size_t) (rr * fc + cc)] = 1;
                }
            }
            unknown.swap(next);
        }
    }

    // is an inconsistent block (its vector now its surroundings') really behind something? 1 yes, 2 unclear; the
    // blocks on top of it are marked in `top`
    void Selection::covered(const std::vector<V> &f, const std::vector<uint8_t> &fo, const std::vector<V> &g,
                            const std::vector<uint8_t> &go, std::vector<uint8_t> &o, std::vector<uint8_t> &top) const {
        top.assign((size_t) (fc * fr), 0);
        for (int r = 0; r < fr; r++) {
            for (int c = 0; c < fc; c++) {
                const size_t k = (size_t) (r * fc + c);
                if (!fo[k]) continue;
                const V v = f[k];
                const int x2 = 16 * c + v.x, y2 = 16 * r + v.y;
                if (gone(x2, y2)) {
                    o[k] = 1;
                    continue;
                }
                size_t q[4];
                bool other[4];
                int n = 0;
                for (int j = 0; j < 2; j++) {
                    for (int i = 0; i < 2; i++) {
                        const int at = 2 * j + i;
                        q[at] = (size_t) (clampi((y2 >> 4) + j, 0, fr - 1) * fc + clampi((x2 >> 4) + i, 0, fc - 1));
                        other[at] = !go[q[at]] && dist(-g[q[at]].x, -g[q[at]].y, v.x, v.y) > OTHER_MOVE;
                        n += other[at];
                    }
                }
                o[k] = n >= OTHERS ? 1 : 2;
                if (n >= OTHERS) {
                    for (int at = 0; at < 4; at++) {
                        if (other[at]) top[q[at]] = 1;
                    }
                }
            }
        }
    }

    // graphics that stay where they are (graphic[]: the blocks drawn held where both pictures agree)
    void Selection::graphics(const SplitWork &split) {
        const Padded &pa = sa->planes, &pb = sb->planes;   // NATIVE5-FIX2: the shared sources
        const size_t N = (size_t) (fc * fr);
        scratch8.assign(N, 0);
        graphic.assign(N, 0);
        auto px = [](const Padded &p, int x, int y) { return (int) *p.at(0, x, y); };
        bands(split, BANDS, [&](int band) {
            for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                for (int c = 0; c < fc; c++) {
                    // edges in both pictures (HOLD_EDGE or more), and which of them match in place (within HOLD_SAME)
                    int e = 0, m = 0;
                    const __m128i edge = _mm_set1_epi8((char) (HOLD_EDGE - 1)), same = _mm_set1_epi8((char) HOLD_SAME);
                    const __m128i zero = _mm_setzero_si128();
                    for (int j = 0; j < 8; j += 2) {
                        const int y = 8 * r + j;
                        const __m128i ga = kernel::pair8(pa.at(4, 8 * c, y), pa.at(4, 8 * c, y + 1));
                        const __m128i gb = kernel::pair8(pb.at(4, 8 * c, y), pb.at(4, 8 * c, y + 1));
                        const __m128i va = kernel::pair8(pa.at(0, 8 * c, y), pa.at(0, 8 * c, y + 1));
                        const __m128i vb = kernel::pair8(pb.at(0, 8 * c, y), pb.at(0, 8 * c, y + 1));
                        const __m128i isEdge = _mm_xor_si128(_mm_cmpeq_epi8(_mm_subs_epu8(_mm_min_epu8(ga, gb), edge), zero),
                                                             _mm_set1_epi8(-1));
                        const __m128i d = _mm_or_si128(_mm_subs_epu8(va, vb), _mm_subs_epu8(vb, va));
                        const __m128i isSame = _mm_cmpeq_epi8(_mm_subs_epu8(d, same), zero);
                        e += __builtin_popcount((unsigned) _mm_movemask_epi8(isEdge));
                        m += __builtin_popcount((unsigned) _mm_movemask_epi8(_mm_and_si128(isEdge, isSame)));
                    }
                    uint8_t q = 4 * m < e ? 0 : m >= HOLD_STRONG ? 2 : m >= HOLD_WEAK ? 1 : 0;
                    const V v = F0[(size_t) (r * fc + c)];
                    if (q && std::abs(v.x) + std::abs(v.y) > 2) {   // does the block's own movement explain it better?
                        int d0 = 0, dv = 0;
                        for (int y = 8 * r; y < 8 * r + 8; y++) {
                            for (int x = 8 * c; x < 8 * c + 8; x++) {
                                const int va = px(pa, x, y);
                                d0 += std::abs(va - px(pb, x, y));
                                const int bx = clampi(2 * x + v.x, 0, 2 * w - 2), by = clampi(2 * y + v.y, 0, 2 * h - 2);
                                dv += std::abs(va - (int) *pb.at((bx & 1) | (by & 1) << 1, bx >> 1, by >> 1));
                            }
                        }
                        if (dv < 2 * d0 + HOLD_MOVING * 64) q = 0;
                    }
                    scratch8[(size_t) (r * fc + c)] = q;
                }
            }
        });
        std::vector<uint8_t> g(N, 0);   // weak blocks count beside strong ones
        for (int r = 0; r < fr; r++) {
            for (int c = 0; c < fc; c++) {
                const uint8_t q = scratch8[(size_t) (r * fc + c)];
                if (q != 1) {
                    g[(size_t) (r * fc + c)] = q == 2;
                    continue;
                }
                for (int j = -1; j <= 1; j++) {
                    for (int i = -1; i <= 1; i++) {
                        const int cc = c + i, rr = r + j;
                        if (cc >= 0 && rr >= 0 && cc < fc && rr < fr && scratch8[(size_t) (rr * fc + cc)] == 2) {
                            g[(size_t) (r * fc + c)] = 1;
                        }
                    }
                }
            }
        }
        for (int r = 0; r < fr; r++) {   // and their neighbours
            for (int c = 0; c < fc; c++) {
                int n = 0;
                for (int j = -1; j <= 1; j++) {
                    for (int i = -1; i <= 1; i++) {
                        const int cc = c + i, rr = r + j;
                        if (cc >= 0 && rr >= 0 && cc < fc && rr < fr) n += g[(size_t) (rr * fc + cc)];
                    }
                }
                graphic[(size_t) (r * fc + c)] = n > 0;
            }
        }
    }

    // NG18-FIX4's rule for light pairs (the whole picture's light changes under one camera movement): a vector far
    // from the camera's must match the shape (its brightness offset removed) clearly better than the camera's
    void Selection::lightField(const Padded &a, const Padded &b, const Vector *v16, int cols, int rows,
                               const LightPair &l, bool backward, std::vector<Vector> &o) const {
        o.assign(v16, v16 + cols * rows);
        const int camX = backward ? -l.cameraX : l.cameraX, camY = backward ? -l.cameraY : l.cameraY;
        const int far = std::max(2, l.far);
        auto pxA = [&](int x, int y) { return (int) *a.at(0, clampi(x, 0, w - 1), clampi(y, 0, h - 1)); };
        auto hpB = [&](int x2, int y2) {
            x2 = clampi(x2, 0, 2 * w - 2);
            y2 = clampi(y2, 0, 2 * h - 2);
            return (int) *b.at((x2 & 1) | (y2 & 1) << 1, x2 >> 1, y2 >> 1);
        };
        auto shape = [&](int x, int y, int vx, int vy) {
            int sa = 0, sb = 0, s = 0;
            const int bx = 2 * x + vx, by = 2 * y + vy;
            for (int j = 0; j < 16; j++) {
                for (int i = 0; i < 16; i++) {
                    sa += pxA(x + i, y + j);
                    sb += hpB(bx + 2 * i, by + 2 * j);
                }
            }
            const int off = (sb - sa) / 256;
            for (int j = 0; j < 16; j++) {
                for (int i = 0; i < 16; i++) s += std::abs(pxA(x + i, y + j) + off - hpB(bx + 2 * i, by + 2 * j));
            }
            return s;
        };
        for (int r = 0; r < rows; r++) {
            for (int c = 0; c < cols; c++) {
                Vector &q = o[(size_t) (r * cols + c)];
                if (std::abs(q.x - camX) < far && std::abs(q.y - camY) < far) continue;
                const int x = std::min(16 * c, w - 16), y = std::min(16 * r, h - 16);
                const int sc = shape(x, y, camX, camY), so = shape(x, y, q.x, q.y);
                if (4 * so >= 3 * sc - 256 || (l.strong && (std::abs(q.x - camX) > 64 || std::abs(q.y - camY) > 64))) {
                    q.x = (int16_t) camX;
                    q.y = (int16_t) camY;
                }
            }
        }
    }

    // ---- NATIVE5-FIX2: the sources' cache ---------------------------------------------------------------------------
    // Pairs run on several workers at once, so a pair rarely found its earlier picture in its own Selection (the last
    // pair that Selection analysed was another worker's): each source was built twice. The cache keeps the latest
    // SOURCES by key and size; a source another worker is building is waited for (that worker builds it at once,
    // waiting for nothing: no two wait for each other). A picture without a key is built for this pair only.
    namespace {
        struct SourceCache {
            static constexpr int SOURCES = 12;   // in flight (two a pair, a pair a worker) and the latest
            struct Entry {
                uint64_t key = 0, lastUse = 0;
                int width = 0, height = 0;
                bool ready = false;
                std::shared_ptr<void> value;   // Selection::Source (private)
            };
            std::mutex mutex;
            std::condition_variable changed;
            Entry entries[SOURCES];
            uint64_t clock = 0;
            std::atomic<uint64_t> built{0}, shared{0};
        };

        SourceCache &sourceCache() {
            static auto *c = new SourceCache();   // never destroyed: workers may use it while the app closes
            return *c;
        }
    }

    std::shared_ptr<const Selection::Source> Selection::sourceOf(const Image &image, const SplitWork &split,
                                                                 bool &found) const {
        found = false;
        auto make = [&]() -> std::shared_ptr<Source> {
            std::shared_ptr<Source> s(new(std::nothrow) Source());
            if (s == nullptr || !s->planes.resize(w, h)) {
                return nullptr;
            }
            try {
                s->planes.build(image.p[0], split);
                activityOf(s->planes, aw, ah, s->act, split);
                meansOf(s->planes, fc, fr, s->mean, split);
            } catch (const std::bad_alloc &) {
                return nullptr;
            }
            return s;
        };
        SourceCache &cache = sourceCache();
        if (image.key == 0) {
            cache.built++;
            return make();
        }
        int at = -1;
        {
            std::unique_lock<std::mutex> l(cache.mutex);
            for (;;) {
                at = -1;
                for (int i = 0; i < SourceCache::SOURCES; i++) {
                    const SourceCache::Entry &e = cache.entries[i];
                    if (e.key == image.key && e.width == w && e.height == h) {
                        at = i;
                        break;
                    }
                }
                if (at < 0 || cache.entries[at].ready) {
                    break;
                }
                cache.changed.wait(l);   // another worker builds it now
            }
            if (at >= 0) {
                SourceCache::Entry &e = cache.entries[at];
                e.lastUse = ++cache.clock;
                cache.shared++;
                found = true;
                return std::static_pointer_cast<const Source>(e.value);
            }
            // the place of the least recently used one (not one being built; its holders keep theirs)
            for (int i = 0; i < SourceCache::SOURCES; i++) {
                const SourceCache::Entry &e = cache.entries[i];
                if ((e.ready || e.key == 0) && (at < 0 || e.lastUse < cache.entries[at].lastUse)) {
                    at = i;
                }
            }
            if (at >= 0) {
                SourceCache::Entry &e = cache.entries[at];
                e.key = image.key;
                e.width = w;
                e.height = h;
                e.ready = false;
                e.value.reset();
                e.lastUse = ++cache.clock;
            }
        }
        std::shared_ptr<Source> s = make();
        cache.built++;
        if (at >= 0) {
            std::lock_guard<std::mutex> l(cache.mutex);
            SourceCache::Entry &e = cache.entries[at];
            if (s != nullptr) {
                e.value = s;
                e.ready = true;
            } else {
                e = SourceCache::Entry();   // those waiting build it themselves (and may find no memory either)
            }
            cache.changed.notify_all();
        }
        return s;
    }

    void Selection::sourceCounts(uint64_t &built, uint64_t &shared) {
        built = sourceCache().built.load();
        shared = sourceCache().shared.load();
    }

    void Selection::analyse(const Image &a, const Image &b, const Vector *forward, const Vector *backward, int cols,
                            int rows, const LightPair &light, const SplitWork &split) {
        STAGE_START();
        // NATIVE5-FIX1's bands (the planes, the consistency) only where they pay: a small picture's work is less than
        // handing it to the helpers (the same result either way)
        const SplitWork none;
        const SplitWork &wide = (long) a.width() * a.height() >= BAND_PIXELS ? split : none;
        double t = clockx::monotonic();   // NATIVE5-FIX2: the stages for the console report
        auto stage = [&](Stage k) {
            const double now = clockx::monotonic();
            stages[k] = now - t;
            t = now;
        };
        bool foundA = false, foundB = false;
        sa = sourceOf(a, wide, foundA);   // NATIVE5-FIX2: built once for every pair that uses the picture
        sb = sourceOf(b, wide, foundB);
        if (sa == nullptr || sb == nullptr) {
            throw std::bad_alloc();   // as the vectors' memory: the pair is not made (VideoSession::render)
        }
        shared = (int) foundA + (int) foundB;
        const Padded &pa = sa->planes, &pb = sb->planes;
        STAGE("planes");
        stage(STAGE_SOURCES);
        const Vector *vf = forward, *vg = backward;
        if (light.on) {
            lightField(pa, pb, forward, cols, rows, light, false, lightF);
            lightField(pb, pa, backward, cols, rows, light, true, lightG);
            vf = lightF.data();
            vg = lightG.data();
        }
        build16(vf, cols, rows, F);
        build16(vg, cols, rows, G);
        {
            const std::vector<V> f16 = F;   // both against the other's search result
            dealias(F, G, pa, pb, split);
            dealias(G, f16, pb, pa, split);
        }
        calm(pa, pb, vf, cols, rows, F, split);
        calm(pb, pa, vg, cols, rows, G, split);
        STAGE("dealias");
        stage(STAGE_START);
        field(pa, pb, F, split);
        field(pb, pa, G, split);
        STAGE("fields");
        stage(STAGE_FIELDS);
        F0 = F;
        G0 = G;
        consistent(F, G, FO, wide);
        consistent(G, F, GO, wide);
        STAGE("consistent");
        extend(F, FO, sa->mean, split);
        extend(G, GO, sb->mean, split);
        STAGE("extend");
        const std::vector<uint8_t> a0 = FO, b0 = GO;
        covered(F, a0, G, b0, FO, topB);
        covered(G, b0, F, a0, GO, topA);
        STAGE("consist");
        stage(STAGE_CONSISTENCY);
        graphics(split);
        reach[0] = reachOf(F);
        reach[1] = reachOf(G);
        reach[2] = reachOf(F0);
        reach[3] = reachOf(G0);
        const size_t N = (size_t) (fc * fr);
        packed.resize(4 * N);
        const std::vector<V> *fields[4] = {&F, &G, &F0, &G0};
        for (int l = 0; l < 4; l++) {
            for (size_t k = 0; k < N; k++) {
                const V v = (*fields[l])[k];
                packed[l * N + k] = (uint32_t) (uint16_t) v.x | (uint32_t) (uint16_t) v.y << 16;
            }
        }
        key = ++analyses;
        STAGE("graphics");
        stage(STAGE_GRAPHICS);
    }

    Selection::GpuPair Selection::gpuPair() const {
        GpuPair p;
        const size_t N = (size_t) (fc * fr);
        if (key == 0 || packed.size() != 4 * N) return p;
        p.key = key;
        p.cols = fc;
        p.rows = fr;
        p.actW = aw;
        p.actH = ah;
        p.width = w;
        p.height = h;
        for (int i = 0; i < 4; i++) p.reach[i] = reach[i];
        p.F = packed.data();
        p.G = p.F + N;
        p.F0 = p.G + N;
        p.G0 = p.F0 + N;
        p.actA = sa->act.data();
        p.actB = sb->act.data();
        p.FO = FO.data();
        p.GO = GO.data();
        p.topA = topA.data();
        p.topB = topB.data();
        p.graphic = graphic.data();
        return p;
    }

    // ---- per picture -----------------------------------------------------------------------------------------------

    int Selection::reachOf(const std::vector<V> &f) {
        int most = 0;
        for (const V &v: f) most = std::max(most, std::abs(v.y));
        return most / 16 + 2;   // half pixels of a 16-row block, the block's own extent and the rounding
    }

    // every path of either field that crosses an output block of rows [r0, r1), in one order for all bands
    void Selection::gather(int p256, int r0, int r1) {
        for (int pass = 0; pass < 2; pass++) {
            for (int d = 0; d < 2; d++) {
                const std::vector<V> &f = pass ? (d ? G0 : F0) : (d ? G : F);
                const std::vector<uint8_t> &inc = d ? GO : FO, &top = d ? topB : topA;
                const int share = d ? 256 - p256 : p256, far = reach[2 * pass + d];
                for (int r = std::max(0, r0 - far); r < std::min(fr, r1 + far); r++) {
                    for (int c = 0; c < fc; c++) {
                        const size_t k = (size_t) (r * fc + c);
                        if (pass && !inc[k]) continue;
                        V v = f[k];
                        const int y = r * 16 + part(v.y, share);
                        const int first = std::max(r0, y >> 4), last = std::min(r1 - 1, (y + 15) >> 4);
                        if (first > last) continue;
                        const int x = c * 16 + part(v.x, share);
                        const uint8_t tp = !pass && !inc[k] && top[k];
                        const uint8_t md = pass ? 3 : inc[k] == 1 ? (uint8_t) (d + 1) : inc[k] == 2 ? 3 : 0;
                        if (d) v = {-v.x, -v.y};
                        for (int rr = first; rr <= last; rr++) {
                            for (int cc = std::max(0, x >> 4); cc <= std::min(fc - 1, (x + 15) >> 4); cc++) {
                                const size_t at = (size_t) (rr * fc + cc);
                                const int n = cn[at];
                                int i = 0;
                                while (i < n && !(cand[at * K + (size_t) i] == v && cm[at * K + (size_t) i] == md)) i++;
                                if (i == n && n < K) {
                                    cand[at * K + (size_t) n] = v;
                                    cm[at * K + (size_t) n] = md;
                                    ct[at * K + (size_t) n] = 0;
                                    cn[at] = (uint8_t) (n + 1);
                                }
                                if (i < K) ct[at * K + (size_t) i] |= tp;
                            }
                        }
                    }
                }
            }
        }
    }

    void Selection::costs(int p256, int r0, int r1) {
        const Padded &pa = sa->planes, &pb = sb->planes;   // NATIVE5-FIX2: the shared sources
        const std::vector<int> &actA = sa->act, &actB = sb->act;
        for (int r = r0; r < r1; r++) {
            for (int c = 0; c < fc; c++) {
                const size_t at = (size_t) (r * fc + c);
                const int n = cn[at] & 127;
                if (n == 1) {   // nothing to compare: the sweeps leave it too
                    out[at] = cand[at * K];
                    mode[at] = cm[at * K] == MODE_SIDES ? MODE_BOTH : cm[at * K];
                    continue;
                }
                int best = INT_MAX;
                for (int i = 0; i < n; i++) {
                    const size_t s = at * K + (size_t) i;
                    const V v = cand[s];
                    const int ax = 16 * c - part(v.x, p256), ay = 16 * r - part(v.y, p256);
                    int d;
                    uint8_t &md = cm[s];
                    if (md == MODE_FROM || md == MODE_TO) {
                        d = ONE_SIDED * AREA;
                    } else if (gone(ax, ay) || gone(ax + v.x, ay + v.y)) {
                        d = OUTSIDE * AREA;
                    } else {
                        d = windowSad(pa, ax, ay, pb, ax + v.x, ay + v.y, INT_MAX)
                            - std::min(activityAt(actA, ax, ay), activityAt(actB, ax + v.x, ay + v.y)) * DETAIL_CREDIT / 16;
                    }
                    if (md == MODE_SIDES) {
                        d += UNSURE * AREA;
                        md = MODE_BOTH;
                    }
                    if (ct[s]) d -= ON_TOP * AREA;
                    D[s] = d;
                    if (d < best) {
                        best = d;
                        out[at] = v;
                        mode[at] = md;
                    }
                }
            }
        }
    }

    // Every block with a choice takes the candidate with the least cost plus CHOICE_WEIGHT times its distance to its 8
    // neighbours' choices as they were before the sweep (Jacobi: blocks independent of each other, as on the GPU;
    // measured as good as updating in place)
    void Selection::sweeps(const SplitWork &split, int count) {
        for (int it = 0; it < count; it++) {
            snap = out;
            bands(split, BANDS, [&](int band) {
                for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                    for (int c = 0; c < fc; c++) {
                        const size_t at = (size_t) (r * fc + c);
                        const int m = cn[at] & 127;
                        if (m < 2) continue;
                        int best = INT_MAX, bi = 0;
                        Around around;
                        neighbours(snap, c, r, around);
                        for (int j = 0; j < m; j++) {
                            const int e = D[at * K + (size_t) j] + around.cost(cand[at * K + (size_t) j]) * CHOICE_WEIGHT;
                            if (e < best) {
                                best = e;
                                bi = j;
                            }
                        }
                        out[at] = cand[at * K + (size_t) bi];
                        mode[at] = cm[at * K + (size_t) bi];
                    }
                }
            });
        }
    }

    // UI5: a block whose movement less than half of the blocks around share takes the one most of them agree on, where
    // that one matches nearly as well: small holes and specks inside an object, seen as torn pieces
    void Selection::mend(int p256, const SplitWork &split) {
        static const int RING[16][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-2, -2}, {2, -2}, {-2, 2}, {2, 2},
                                        {-3, 0}, {3, 0}, {0, -3}, {0, 3}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        const Padded &pa = sa->planes, &pb = sb->planes;
        snap = out;
        bands(split, BANDS, [&](int band) {
            for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                for (int c = 0; c < fc; c++) {
                    const size_t at = (size_t) (r * fc + c);
                    const V own = snap[at];
                    const int r0 = std::max(0, r - MEND_RADIUS), r1 = std::min(fr - 1, r + MEND_RADIUS);
                    const int c0 = std::max(0, c - MEND_RADIUS), c1 = std::min(fc - 1, c + MEND_RADIUS);
                    auto movingAs = [&](V v) {
                        int n = 0;
                        for (int rr = r0; rr <= r1; rr++) {
                            const V *row = &snap[(size_t) (rr * fc)];
                            for (int cc = c0; cc <= c1; cc++) n += dist(row[cc].x, row[cc].y, v.x, v.y) <= MEND_NEAR;
                        }
                        return n;
                    };
                    auto matched = [&](V v) {
                        const int ax = 16 * c - part(v.x, p256), ay = 16 * r - part(v.y, p256);
                        if (gone(ax, ay) || gone(ax + v.x, ay + v.y)) return OUTSIDE * AREA;
                        return windowSad(pa, ax, ay, pb, ax + v.x, ay + v.y, INT_MAX);
                    };
                    const int mine = movingAs(own);
                    if (2 * mine >= (r1 - r0 + 1) * (c1 - c0 + 1)) continue;
                    const int allowed = std::min(MEND_GOOD * AREA, mode[at] == MODE_BOTH ? matched(own) + MEND_WORSE * AREA
                                                                                        : MEND_ONE * AREA);
                    int best = mine * MEND_RATIO;
                    V v = own;
                    for (const auto &q: RING) {
                        const int cc = c + q[0], rr = r + q[1];
                        if (cc < 0 || rr < 0 || cc >= fc || rr >= fr) continue;
                        const V u = snap[(size_t) (rr * fc + cc)];
                        if (u == v || dist(u.x, u.y, own.x, own.y) <= MEND_NEAR) continue;
                        const int n = movingAs(u);
                        if (n >= MEND_LEAST && n > best && matched(u) <= allowed) {
                            best = n;
                            v = u;
                        }
                    }
                    if (!(v == own)) {
                        out[at] = v;
                        mode[at] = MODE_BOTH;
                    }
                }
            }
        });
    }

    void Selection::trusting(int p256, const SplitWork &split) {
        const Padded &pa = sa->planes, &pb = sb->planes;   // NATIVE5-FIX2: the shared sources
        const std::vector<int> &actA = sa->act, &actB = sb->act;
        const size_t N = (size_t) (fc * fr);
        bad.assign(N, 0);
        trusted.assign(N, 16);
        bands(split, BANDS, [&](int band) {
            for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                for (int c = 0; c < fc; c++) {
                    const size_t k = (size_t) (r * fc + c);
                    const V v = out[k];
                    int others = 0;   // UI5: neighbours that move otherwise
                    for (int rr = std::max(0, r - 1); rr <= std::min(fr - 1, r + 1); rr++) {
                        for (int cc = std::max(0, c - 1); cc <= std::min(fc - 1, c + 1); cc++) {
                            const V u = out[(size_t) (rr * fc + cc)];
                            others += dist(u.x, u.y, v.x, v.y) > LOOSE_NEAR;
                        }
                    }
                    const uint8_t loose = others > LOOSE_OTHERS ? 1 << 4 : 0;
                    bad[k] = loose;
                    if ((mode[k] & 3) != MODE_BOTH) continue;
                    const int ax = clampi(16 * c - part(v.x, p256), -16, 2 * w);
                    const int ay = clampi(16 * r - part(v.y, p256), -16, 2 * h);
                    const int bx = clampi(ax + v.x, -16, 2 * w), by = clampi(ay + v.y, -16, 2 * h);
                    const uint8_t *p = pa.at((ax & 1) | (ay & 1) << 1, ax >> 1, ay >> 1);
                    const uint8_t *q = pb.at((bx & 1) | (by & 1) << 1, bx >> 1, by >> 1);
                    const int d = kernel::sad8(p, pa.stride, q, pb.stride, INT_MAX);
                    bad[k] = (uint8_t) (loose + (d >= TRUST_DIFF * 64 && (d >> 6) * 256 * 16 >= TRUST_DETAIL
                                                 * std::min(activityAt(actA, ax, ay), activityAt(actB, bx, by))));
                }
            }
        });
        // the share of bad (and of loose) blocks in the 7x7 around (inside the picture): sums of columns, then of rows.
        // Both in one number: at most 7 of each in a column (bad: 0 .. 15, loose: from 16), 49 in all (split below)
        static_assert(TRUST_RADIUS == 3, "a column's bad blocks are at most 15");
        std::vector<uint16_t> &col = sums;
        col.assign(N, 0);
        for (int c = 0; c < fc; c++) {
            for (int r = 0; r < fr; r++) {
                int s = 0;
                for (int j = std::max(0, r - TRUST_RADIUS); j <= std::min(fr - 1, r + TRUST_RADIUS); j++) s += bad[(size_t) (j * fc + c)];
                col[(size_t) (r * fc + c)] = (uint16_t) s;
            }
        }
        for (int r = 0; r < fr; r++) {
            const int rows = std::min(fr - 1, r + TRUST_RADIUS) - std::max(0, r - TRUST_RADIUS) + 1;
            for (int c = 0; c < fc; c++) {
                int s = 0, loose = 0;
                const int i0 = std::max(0, c - TRUST_RADIUS), i1 = std::min(fc - 1, c + TRUST_RADIUS);
                for (int i = i0; i <= i1; i++) {
                    s += col[(size_t) (r * fc + i)] & 15;
                    loose += col[(size_t) (r * fc + i)] >> 4;
                }
                const int all = rows * (i1 - i0 + 1), share = 100 * s / all, apart = 100 * loose / all;
                trusted[(size_t) (r * fc + c)] = (uint8_t) std::min(
                        clampi((TRUST_TO - share) * 16 / (TRUST_TO - TRUST_FROM), 0, 16),
                        share < LOOSE_BAD ? 16 : clampi((LOOSE_TO - apart) * 16 / (LOOSE_TO - LOOSE_FROM), 0, 16));
            }
        }
        // a block nobody trusts moves nowhere: its neighbours are not drawn with its movement either
        for (size_t k = 0; k < N; k++) {
            if (trusted[k] == 0) {
                out[k] = V();
                mode[k] = MODE_BOTH;
            }
        }
    }

    double Selection::choose(int p256, const SplitWork &split) {
        static_assert(K == SL_K, "gpu/select_layout.h");
        const size_t N = (size_t) (fc * fr);
        STAGE_START();
        cand.resize(N * K);   // a slot is written before it is read
        cn.assign(N, 0);
        cm.resize(N * K);
        ct.resize(N * K);
        D.resize(N * K);
        out.assign(N, V());
        mode.assign(N, 0);
        bands(split, BANDS, [&](int band) { gather(p256, fr * band / BANDS, fr * (band + 1) / BANDS); });
        // where no path crosses (what comes into view): the candidates of the nearest blocks that have some
        scratch8.assign(N, 0);
        bands(split, BANDS, [&](int band) {
            for (int r = fr * band / BANDS; r < fr * (band + 1) / BANDS; r++) {
                for (int c = 0; c < fc; c++) {
                    const size_t at = (size_t) (r * fc + c);
                    if (cn[at] != 0) continue;
                    int n = 0;
                    for (int q = 1; q < SL_RINGS && n == 0; q++) {
                        for (int rr = std::max(0, r - q); rr <= std::min(fr - 1, r + q); rr++) {
                            for (int cc = std::max(0, c - q); cc <= std::min(fc - 1, c + q); cc++) {
                                const size_t o = (size_t) (rr * fc + cc);
                                if (std::max(std::abs(rr - r), std::abs(cc - c)) != q || cn[o] == 0) continue;
                                for (int i = 0; i < cn[o]; i++) add(&cand[at * K], n, cand[o * K + (size_t) i], K);
                            }
                        }
                    }
                    for (int i = 0; i < n; i++) {   // plain candidates, both sides
                        cm[at * K + (size_t) i] = MODE_BOTH;
                        ct[at * K + (size_t) i] = 0;
                    }
                    scratch8[at] = (uint8_t) (n | SL_RING_MARK);
                }
            }
        });
        for (size_t at = 0; at < N; at++) {
            if (scratch8[at]) cn[at] = scratch8[at];
        }
        STAGE("gather");
        bands(split, BANDS, [&](int band) { costs(p256, fr * band / BANDS, fr * (band + 1) / BANDS); });
        STAGE("costs");
        sweeps(split, CHOICE_SWEEPS);
        STAGE("sweeps");
        // graphics: a long vector does not carry them along, nor draws a moving picture from over them
        for (size_t k = 0; k < N; k++) {
            const V v = out[k];
            if (std::abs(v.x) + std::abs(v.y) < HOLD_LONG) continue;
            const int c = (int) (k % (size_t) fc), r = (int) (k / (size_t) fc);
            const int ax = 16 * c - part(v.x, p256), ay = 16 * r - part(v.y, p256);
            auto on = [&](int x2, int y2) {
                return graphic[(size_t) (clampi((y2 + 8) >> 4, 0, fr - 1) * fc + clampi((x2 + 8) >> 4, 0, fc - 1))] != 0;
            };
            const bool ga = on(ax, ay), gb = on(ax + v.x, ay + v.y);
            if ((ga || mode[k] == MODE_TO) && (gb || mode[k] == MODE_FROM)) {
                out[k] = V();
                mode[k] = MODE_BOTH;
            } else if (ga) {
                mode[k] = MODE_TO;
            } else if (gb) {
                mode[k] = MODE_FROM;
            }
        }
        STAGE("graphics");
        mend(p256, split);
        STAGE("mend");
        trusting(p256, split);
        STAGE("trust");
        drawn.resize(N);
        long uncertain = 0;
        for (size_t k = 0; k < N; k++) {
            drawn[k].x = (int16_t) out[k].x;
            drawn[k].y = (int16_t) out[k].y;
            if (graphic[k]) mode[k] |= MODE_HOLD;
            uncertain += trusted[k] < 8;
        }
        return (double) uncertain / (double) N;
    }

    const Vector *Selection::vectors() const { return drawn.data(); }

    // ---- the drawing ---------------------------------------------------------------------------------------------

    namespace {

        // 8x8 samples at 1/8 pixel positions with one phase: whole pixel (ix, iy) of the first, fraction (fx, fy) of 8
        void fine8x8(const Plane &p, int ix, int iy, int fx, int fy, uint8_t *out /* 8 x 8 */) {
            alignas(16) uint8_t tmp[kernel::AREA_BYTES];
            ptrdiff_t ss;
            const uint8_t *s = kernel::area(p, ix - 1, iy - 1, 11, 11, tmp, ss);
            const int *cx = CR[fx], *cy = CR[fy];
            const __m128i zero = _mm_setzero_si128();
            __m128i hrow[11];
            const __m128i c0 = _mm_set1_epi16((short) cx[0]), c1 = _mm_set1_epi16((short) cx[1]),
                          c2 = _mm_set1_epi16((short) cx[2]), c3 = _mm_set1_epi16((short) cx[3]);
            for (int j = 0; j < 11; j++) {
                const uint8_t *r = s + j * ss;
                // |sum| <= 78 * 255: 16 bits
                hrow[j] = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(kernel::load8(r), zero), c0),
                                                      _mm_mullo_epi16(_mm_unpacklo_epi8(kernel::load8(r + 1), zero), c1)),
                                        _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(kernel::load8(r + 2), zero), c2),
                                                      _mm_mullo_epi16(_mm_unpacklo_epi8(kernel::load8(r + 3), zero), c3)));
            }
            const __m128i y01 = _mm_set1_epi32((int) ((uint32_t) (uint16_t) cy[0] | (uint32_t) (uint16_t) cy[1] << 16));
            const __m128i y23 = _mm_set1_epi32((int) ((uint32_t) (uint16_t) cy[2] | (uint32_t) (uint16_t) cy[3] << 16));
            const __m128i round = _mm_set1_epi32(2048);
            for (int j = 0; j < 8; j++) {
                const __m128i lo = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(hrow[j], hrow[j + 1]), y01),
                                                 _mm_madd_epi16(_mm_unpacklo_epi16(hrow[j + 2], hrow[j + 3]), y23));
                const __m128i hi = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(hrow[j], hrow[j + 1]), y01),
                                                 _mm_madd_epi16(_mm_unpackhi_epi16(hrow[j + 2], hrow[j + 3]), y23));
                const __m128i words = _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(lo, round), 12),
                                                      _mm_srai_epi32(_mm_add_epi32(hi, round), 12));
                _mm_storel_epi64(reinterpret_cast<__m128i *>(out + 8 * j), _mm_packus_epi16(words, words));
            }
        }

        // near + (far - near) * weight where they agree, 8 pixels of 16 bits (mixed() above)
        inline __m128i mixed8(__m128i near, __m128i far, __m128i weight) {
            const __m128i d = _mm_sub_epi16(far, near);
            const __m128i m = _mm_max_epi16(d, _mm_sub_epi16(_mm_setzero_si128(), d));
            const __m128i agree = _mm_min_epi16(_mm_max_epi16(_mm_sub_epi16(_mm_set1_epi16(28), m), _mm_setzero_si128()),
                                                _mm_set1_epi16(16));
            const __m128i add = _mm_mullo_epi16(_mm_mullo_epi16(d, agree), weight);
            return _mm_add_epi16(near, _mm_srai_epi16(_mm_add_epi16(add, _mm_set1_epi16(128)), 8));
        }
    }

    // Brightness in tiles that lie between the centres of four blocks (all of a tile's pixels have the same four, and
    // with one vector the same 1/8 pixel phase): each distinct vector's samples are filtered once per tile.
    void paint5Rows(const PaintJob &job, int y0, int y1) {
        const Plane &a = job.from.p[0], &b = job.to.p[0], &o = job.out.p[0];
        const int fc = job.cols, fr = job.rows, p = job.phase, far = job.farWeight, tw = job.toWeight;
        const bool nearA = job.nearIsFrom;
        const __m128i farW = _mm_set1_epi16((short) far), zero = _mm_setzero_si128();
        y1 = std::min(y1, o.height);
        if (y0 >= y1) return;
        // tile t covers pixels [8 t + 4, 8 t + 12) between blocks t and t + 1 (clamped), t = -1 .. last
        for (int tr = (y0 - 4) >> 3; 8 * tr + 4 < y1; tr++) {
            const int north = clampi(tr, 0, fr - 1), south = clampi(tr + 1, 0, fr - 1);
            const int ty0 = std::max(y0, 8 * tr + 4), ty1 = std::min(y1, 8 * tr + 12);
            if (ty0 >= ty1) continue;
            for (int t = -1; 8 * t + 4 < o.width; t++) {
                const int west = clampi(t, 0, fc - 1), east = clampi(t + 1, 0, fc - 1);
                const int tx0 = std::max(0, 8 * t + 4), tx1 = std::min(o.width, 8 * t + 12);
                const int at[4] = {north * fc + west, north * fc + east, south * fc + west, south * fc + east};
                Vector v[4];
                int md[4], first[4], distinct = 0, trustAll = 0, minTrust = 16;
                bool hold = false;
                for (int k = 0; k < 4; k++) {
                    v[k] = job.vectors[at[k]];
                    md[k] = job.modes[at[k]] & 3;
                    first[k] = k;
                    for (int j = 0; j < k; j++) {
                        if (v[j] == v[k] && md[j] == md[k]) {
                            first[k] = first[j];
                            break;
                        }
                    }
                    distinct += first[k] == k;
                    minTrust = std::min(minTrust, (int) job.trust[at[k]]);
                    trustAll += job.trust[at[k]];
                }
                // the pixels' own blocks: the four quadrants of the tile
                for (int y = ty0; y < ty1 && !hold; y += 4) {
                    for (int x = tx0; x < tx1 && !hold; x += 4) {
                        hold = (job.modes[clampi(y >> 3, 0, fr - 1) * fc + clampi(x >> 3, 0, fc - 1)] & MODE_HOLD) != 0;
                    }
                }
                // samples of every distinct vector over the whole 8x8 tile (the tile's pixel (i, j) = (8 t + 4 + i, ...))
                alignas(16) uint8_t sa[4][64], sb[4][64];
                for (int k = 0; k < 4; k++) {
                    if (first[k] != k) continue;
                    const int vx = 4 * v[k].x, vy = 4 * v[k].y;
                    const int fx = 8 * (8 * t + 4) - ((vx * p + 128) >> 8), fy = 8 * (8 * tr + 4) - ((vy * p + 128) >> 8);
                    if (md[k] != MODE_TO) fine8x8(a, fx >> 3, fy >> 3, fx & 7, fy & 7, sa[k]);
                    if (md[k] != MODE_FROM) fine8x8(b, (fx + vx) >> 3, (fy + vy) >> 3, (fx + vx) & 7, (fy + vy) & 7, sb[k]);
                }
                alignas(16) uint8_t value[64];
                if (distinct == 1) {   // one vector: its value everywhere (the window's division gives it exactly)
                    for (int j = 0; j < 8; j++) {
                        __m128i r;
                        if (md[0] == MODE_FROM) {
                            r = kernel::load8(sa[0] + 8 * j);
                        } else if (md[0] == MODE_TO) {
                            r = kernel::load8(sb[0] + 8 * j);
                        } else {
                            const __m128i xa = _mm_unpacklo_epi8(kernel::load8(sa[0] + 8 * j), zero);
                            const __m128i xb = _mm_unpacklo_epi8(kernel::load8(sb[0] + 8 * j), zero);
                            const __m128i m = nearA ? mixed8(xa, xb, farW) : mixed8(xb, xa, farW);
                            r = _mm_packus_epi16(m, m);
                        }
                        _mm_storel_epi64(reinterpret_cast<__m128i *>(value + 8 * j), r);
                    }
                } else {
                    for (int y = ty0; y < ty1; y++) {
                        const int j = y - (8 * tr + 4), ry = (2 * y + 1 - 8) & 15;
                        for (int x = tx0; x < tx1; x++) {
                            const int i = x - (8 * t + 4), rx = (2 * x + 1 - 8) & 15;
                            const int win[4] = {(16 - ry) * (16 - rx), (16 - ry) * rx, ry * (16 - rx), ry * rx};
                            int num = 0, sum = 0;
                            for (int k = 0; k < 4; k++) {
                                const int f = first[k], m = md[f];
                                const int va = m != MODE_TO ? sa[f][8 * j + i] : 0, vb = m != MODE_FROM ? sb[f][8 * j + i] : 0;
                                const int pv = m == MODE_FROM ? va : m == MODE_TO ? vb
                                               : nearA ? mixed(va, vb, far) : mixed(vb, va, far);
                                const int dv = m ? 0 : std::abs(va - vb);
                                const int wk = win[k] * std::max(1, 16 - (dv >> 1));
                                num += wk * pv;
                                sum += wk;
                            }
                            value[8 * j + i] = (uint8_t) ((num + sum / 2) / sum);
                        }
                    }
                }
                const bool fade = minTrust < 16;
                for (int y = ty0; y < ty1; y++) {
                    const int j = y - (8 * tr + 4), ry = (2 * y + 1 - 8) & 15;
                    uint8_t *dst = o.row(y);
                    if (!fade && !hold) {
                        memcpy(dst + tx0, value + 8 * j + (tx0 - (8 * t + 4)), (size_t) (tx1 - tx0));
                        continue;
                    }
                    const uint8_t *ra = a.row(y), *rb = b.row(y);
                    for (int x = tx0; x < tx1; x++) {
                        const int i = x - (8 * t + 4), rx = (2 * x + 1 - 8) & 15;
                        int out = value[8 * j + i];
                        const int va = ra[x], vb = rb[x];
                        if (fade) {
                            const int win[4] = {(16 - ry) * (16 - rx), (16 - ry) * rx, ry * (16 - rx), ry * rx};
                            const int tt = (win[0] * job.trust[at[0]] + win[1] * job.trust[at[1]] + win[2] * job.trust[at[2]]
                                            + win[3] * job.trust[at[3]] + 128) >> 8;
                            if (tt < 16) {
                                const int plain = job.broadcast ? (nearA ? va : vb) : (va * (16 - tw) + vb * tw + 8) >> 4;
                                out = (out * tt + plain * (16 - tt) + 8) >> 4;
                            }
                        }
                        if (hold && (job.modes[clampi(y >> 3, 0, fr - 1) * fc + clampi(x >> 3, 0, fc - 1)] & MODE_HOLD)
                            && std::abs(va - vb) <= HOLD_SAME) {
                            out = (va + vb + 1) >> 1;
                        }
                        dst[x] = (uint8_t) out;
                    }
                }
                (void) trustAll;
            }
        }
        // colour: each 4x4 block from its own block's vector (halved), mode and trust, half pixel samples
        for (int plane = 1; plane <= 2; plane++) {
            const Plane &ca = job.from.p[plane], &cb = job.to.p[plane], &co = job.out.p[plane];
            const int c0 = y0 / 2, c1 = std::min(co.height, (y1 + 1) / 2);
            for (int by = c0 & ~3; by < c1; by += 4) {
                const int r = clampi(by >> 2, 0, fr - 1), l0 = std::max(c0, by), l1 = std::min(c1, by + 4);
                for (int bx = 0; bx < co.width; bx += 4) {
                    const int k = r * fc + clampi(bx >> 2, 0, fc - 1), md = job.modes[k] & 3, t = job.trust[k];
                    const bool hold = (job.modes[k] & MODE_HOLD) != 0;
                    const int n = std::min(4, co.width - bx);
                    alignas(16) uint8_t ta[kernel::AREA_BYTES], tb[kernel::AREA_BYTES], fa[64], fb[64], pa4[kernel::AREA_BYTES],
                            pb4[kernel::AREA_BYTES];
                    ptrdiff_t spa, spb;
                    const uint8_t *plainA = kernel::area(ca, bx, by, 4, 4, pa4, spa);
                    const uint8_t *plainB = kernel::area(cb, bx, by, 4, 4, pb4, spb);
                    const uint8_t *sa = nullptr, *sb = nullptr;
                    ptrdiff_t ssa = 0, ssb = 0;
                    if (t > 0) {
                        const Vector v = job.vectors[k];
                        const int qx = v.x / 2, qy = v.y / 2;
                        const int ax = 2 * bx - part(qx, p), ay = 2 * by - part(qy, p);
                        sa = kernel::source<4>(ca, ax, ay, 4, ta, ssa);
                        sb = kernel::source<4>(cb, ax + qx, ay + qy, 4, tb, ssb);
                    }
                    (void) fa;
                    (void) fb;
                    for (int y = l0; y < l1; y++) {
                        const int j = y - by;
                        uint8_t *dst = co.row(y) + bx;
                        for (int i = 0; i < n; i++) {
                            const int va = plainA[j * spa + i], vb = plainB[j * spb + i];
                            const int plain = job.broadcast ? (nearA ? va : vb) : (va * (16 - tw) + vb * tw + 8) >> 4;
                            int value = plain;
                            if (t > 0) {
                                const int xa = sa[j * ssa + i], xb = sb[j * ssb + i];
                                const int pred = md == MODE_FROM ? xa : md == MODE_TO ? xb
                                                 : nearA ? mixed(xa, xb, far) : mixed(xb, xa, far);
                                value = (pred * t + plain * (16 - t) + 8) >> 4;
                            }
                            if (hold && std::abs(va - vb) <= HOLD_SAME) value = (va + vb + 1) >> 1;
                            dst[i] = (uint8_t) value;
                        }
                    }
                }
            }
        }
    }

    // the same pixels, one at a time (tests compare the drawing above and gpu/paint.cl with it)
    void paint5RowsReference(const PaintJob &job, int y0, int y1) {
        const Plane &a = job.from.p[0], &b = job.to.p[0], &o = job.out.p[0];
        const int fc = job.cols, fr = job.rows, p = job.phase, far = job.farWeight, tw = job.toWeight;
        const bool nearA = job.nearIsFrom;
        y1 = std::min(y1, o.height);
        for (int y = y0; y < y1; y++) {
            const int ty = 2 * y + 1 - 8, ry = ty & 15;
            const int north = clampi(ty >> 4, 0, fr - 1), south = clampi((ty >> 4) + 1, 0, fr - 1);
            uint8_t *dst = o.row(y);
            const uint8_t *ra = a.row(y), *rb = b.row(y);
            for (int x = 0; x < o.width; x++) {
                const int tx = 2 * x + 1 - 8, rx = tx & 15;
                const int west = clampi(tx >> 4, 0, fc - 1), east = clampi((tx >> 4) + 1, 0, fc - 1);
                const int at[4] = {north * fc + west, north * fc + east, south * fc + west, south * fc + east};
                const int win[4] = {(16 - ry) * (16 - rx), (16 - ry) * rx, ry * (16 - rx), ry * rx};
                int num = 0, sum = 0, pv[4] = {}, dv[4] = {}, trust = 0;
                for (int k = 0; k < 4; k++) {
                    const Vector v = job.vectors[at[k]];
                    const int md = job.modes[at[k]] & 3;
                    trust += win[k] * job.trust[at[k]];
                    int same = -1;
                    for (int j = 0; j < k; j++) {
                        if (job.vectors[at[j]] == v && (job.modes[at[j]] & 3) == md) same = j;
                    }
                    if (same >= 0) {
                        pv[k] = pv[same];
                        dv[k] = dv[same];
                    } else {
                        const int vx = 4 * v.x, vy = 4 * v.y;
                        const int fx = 8 * x - ((vx * p + 128) >> 8), fy = 8 * y - ((vy * p + 128) >> 8);
                        const int sa = fineSample(a, fx, fy), sb = fineSample(b, fx + vx, fy + vy);
                        dv[k] = md ? 0 : std::abs(sa - sb);
                        pv[k] = md == MODE_FROM ? sa : md == MODE_TO ? sb : nearA ? mixed(sa, sb, far) : mixed(sb, sa, far);
                    }
                    const int wk = win[k] * std::max(1, 16 - (dv[k] >> 1));
                    num += wk * pv[k];
                    sum += wk;
                }
                int value = (num + sum / 2) / sum;
                const int t = (trust + 128) >> 8;
                const int va = ra[x], vb = rb[x];
                if (t < 16) {
                    const int plain = job.broadcast ? (nearA ? va : vb) : (va * (16 - tw) + vb * tw + 8) >> 4;
                    value = (value * t + plain * (16 - t) + 8) >> 4;
                }
                if ((job.modes[clampi(y >> 3, 0, fr - 1) * fc + clampi(x >> 3, 0, fc - 1)] & MODE_HOLD)
                    && std::abs(va - vb) <= HOLD_SAME) {
                    value = (va + vb + 1) >> 1;
                }
                dst[x] = (uint8_t) value;
            }
        }
        // colour: the pixel's own block (its vector halved, its mode and trust), half pixel samples
        for (int plane = 1; plane <= 2; plane++) {
            const Plane &ca = job.from.p[plane], &cb = job.to.p[plane], &co = job.out.p[plane];
            const int c0 = y0 / 2, c1 = std::min(co.height, (y1 + 1) / 2);
            for (int y = c0; y < c1; y++) {
                uint8_t *dst = co.row(y);
                for (int x = 0; x < co.width; x++) {
                    const int k = clampi(y >> 2, 0, fr - 1) * fc + clampi(x >> 2, 0, fc - 1);
                    const Vector v = job.vectors[k];
                    const int md = job.modes[k] & 3, t = job.trust[k];
                    const int va = texel(ca, x, y), vb = texel(cb, x, y);
                    const int plain = job.broadcast ? (nearA ? va : vb) : (va * (16 - tw) + vb * tw + 8) >> 4;
                    int value = plain;
                    if (t > 0) {
                        const int qx = v.x / 2, qy = v.y / 2;
                        const int ax = 2 * x - part(qx, p), ay = 2 * y - part(qy, p);
                        const int sa = halfSample(ca, ax, ay), sb = halfSample(cb, ax + qx, ay + qy);
                        const int pred = md == MODE_FROM ? sa : md == MODE_TO ? sb
                                         : nearA ? mixed(sa, sb, far) : mixed(sb, sa, far);
                        value = (pred * t + plain * (16 - t) + 8) >> 4;
                    }
                    if ((job.modes[k] & MODE_HOLD) && std::abs(va - vb) <= HOLD_SAME) value = (va + vb + 1) >> 1;
                    dst[x] = (uint8_t) value;
                }
            }
        }
    }
}
