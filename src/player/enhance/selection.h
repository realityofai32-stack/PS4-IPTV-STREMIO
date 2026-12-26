// SPDX-License-Identifier: GPL-3.0-or-later
// NATIVE5: how V7's motion smoothing chooses what to draw (Quality::High, the player's fixed quality). The search
// (PairMotion::search, or gpu/motion.cl) still finds the vectors of 16x16 blocks in both directions; from them this
// part builds what the drawing needs, and replaces NATIVE4's choice by the least difference with its special rules.
//
// Why: the least-difference choice let a plain area (sky, grass, a wall) take a vector that jumps over a moving object
// (plain matched plain perfectly there), which left holes in objects and shredded edges; what a moving object covers
// or uncovers was always drawn from both pictures (one of them shows something else there); blocks moving out of the
// picture were compared against its repeated edge. On real 24-60 fps footage (UVG, Netflix/Xiph, Blender; NATIVE5
// README) this design measured +0.6 dB over NATIVE4 on 26 clips, +0.8 dB on the 15 hardest.
//
// Per pair (analyse):
//   1. fields: one vector per 8x8 block in each direction (A->B and B->A), chosen among its own 16x16 vector and
//      those of its neighbours by the difference of a 12x12 window plus a smoothness cost (one sweep); before that,
//      a block the other direction does not answer takes the reversed vector at its target when that is shorter and
//      matches as well (a repeating pattern matches one repetition away too: the search can lock onto that in one
//      direction only);
//   2. consistency: a block whose vector no block at its target answers with the reverse vector is inconsistent;
//      it takes the movement of similar-looking blocks around it (the background's, not the object's in front);
//      it is occluded (drawn from its own picture only) when its target is clearly something else moving
//      differently (that target is the layer on top), else unclear;
//   3. graphics that stay where they are (a logo, a score, burnt-in text): edges that match in place.
// Per picture (choose):
//   4. candidates: every path of either field that crosses the output block; occluded ones are one-sided;
//   5. cost: the difference along the candidate (12x12 window) minus the detail of the matched areas (plain matching
//      plain says nothing), the layer on top preferred, then a smoothness sweep (Jacobi);
//   6. trust: a block whose two samples differ clearly more than its detail explains is bad; the share of bad blocks
//      around a block fades it into the plain cross-fade.
// The drawing (selection.cpp paint5Rows, gpu/paint.cl FINE5): overlapped blocks as before, samples at 1/8 pixels
// with a 4-tap filter (sharper than half pixels), one-sided blocks from their picture, graphics held.
//
// Whole numbers only; the result does not depend on how many threads take part (bands of rows, each reading its
// neighbours outside the band as they were at the start of a sweep). Steps 4 to 6 also run on the graphics processor
// (gpu/select.cl), with the same result: gpuPair() is what it needs of steps 1 to 3.

#ifndef PS4IPTV_PLAYER_ENHANCE_SELECTION_H
#define PS4IPTV_PLAYER_ENHANCE_SELECTION_H

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

#include "image.h"

namespace enhance {

    struct Vector;
    struct PaintJob;

    // runs f(0) .. f(parts - 1), at once if it can, and returns when all are done
    using SplitWork = std::function<void(int, const std::function<void(int)> &)>;

    struct LightPair {
        bool on = false, strong = false;
        int far = 0;        // half pixels from the camera's movement from which a vector is replaced
        int cameraX = 0, cameraY = 0;
    };

    // the mode byte of a drawn 8x8 block
    constexpr uint8_t MODE_BOTH = 0, MODE_FROM = 1, MODE_TO = 2, MODE_SIDES = 3, MODE_HOLD = 4;

    // UI5: changes with every change of the pictures an engine makes: the Validation's film tables (bench/film_table.h)
    // name the one they were worked out with
    constexpr char ENGINE_REVISION[] = "ui5-3";   // i18n-exempt: a file's contents

    class Selection {
    public:
        static constexpr int BANDS = 8;   // fixed: the result must not depend on the threads
        static constexpr long BAND_PIXELS = 640L * 360;   // NATIVE5-FIX1: the planes and the consistency in bands from here

        bool resize(int width, int height);

        // the pair's two pictures (their brightness) and its 16x16 vectors (half pixels, rows of cols), forward and
        // backward. What it builds of a picture is kept for the next pair when that starts with it (Image::key).
        void analyse(const Image &a, const Image &b, const Vector *forward, const Vector *backward, int cols, int rows,
                     const LightPair &light, const SplitWork &split);

        // per output picture: fills vectors(), modes(), trust(); returns the share of blocks trusted less than half
        double choose(int p256, const SplitWork &split);

        // NATIVE5: what the graphics processor needs of the last analyse() to choose itself (gpu/select_layout.h)
        struct GpuPair {
            uint64_t key = 0;   // this analysis: unique while the app runs
            int cols = 0, rows = 0, actW = 0, actH = 0, width = 0, height = 0;
            int reach[4] = {};
            const uint32_t *F = nullptr, *G = nullptr, *F0 = nullptr, *G0 = nullptr;   // x in the low half, y high
            const int *actA = nullptr, *actB = nullptr;
            const uint8_t *FO = nullptr, *GO = nullptr, *topA = nullptr, *topB = nullptr, *graphic = nullptr;
        };
        GpuPair gpuPair() const;

        // NATIVE5-FIX2: sources built and found built (shared) since the app started (sourceOf())
        static void sourceCounts(uint64_t &built, uint64_t &shared);

        // NATIVE5-FIX2: the last analyse()'s stages in seconds (the console report: where the processor's time goes),
        // and how many of its two sources another pair had built already
        enum Stage { STAGE_SOURCES, STAGE_START, STAGE_FIELDS, STAGE_CONSISTENCY, STAGE_GRAPHICS, STAGES };
        const double *stageSeconds() const { return stages; }
        int sharedSources() const { return shared; }

        const Vector *vectors() const;
        const uint8_t *modes() const { return mode.data(); }
        const uint8_t *trust() const { return trusted.data(); }
        int columns() const { return fc; }
        int rows() const { return fr; }

        // the plane with padding the drawing and tests may read (phase 0 = whole pixels)
        struct Padded {
            static constexpr int PAD = 16;
            int width = 0, height = 0;
            ptrdiff_t stride = 0;
            std::vector<uint8_t> memory;
            uint8_t *base[5] = {};   // whole pixels, + half in x, + half in y, + half in both; [4] the gradient:
                                     // max(|right - it|, |below - it|) of the whole pixels (0 at the edge and beyond)

            bool resize(int w, int h);
            void build(const Plane &p, const SplitWork &split = {});   // NATIVE5-FIX1: bands of rows at once
            const uint8_t *at(int phase, int x, int y) const { return base[phase] + (y + PAD) * stride + x + PAD; }
        };

    private:
        struct V {
            int x = 0, y = 0;
            bool operator==(const V &o) const { return x == o.x && y == o.y; }
        };
        static constexpr int K = 16;   // candidates of an output block

        int w = 0, h = 0, fc = 0, fr = 0, aw = 0, ah = 0;
        // NATIVE5-FIX2: what analyse() builds of a source picture (Image::key, the size), shared by every pair that
        // uses it, on any worker: each source is built once instead of in both of its pairs (sourceOf())
        struct Source {
            Padded planes;
            std::vector<int> act;    // detail of the 16x16 window around every 4th pixel
            std::vector<int> mean;   // of every 8x8 block
        };
        std::shared_ptr<const Source> sa, sb;     // the pair's earlier and later picture
        double stages[STAGES] = {};
        int shared = 0;
        std::shared_ptr<const Source> sourceOf(const Image &image, const SplitWork &split, bool &found) const;
        std::vector<V> F, G, F0, G0, snap;        // fields (after / before consistency), a sweep's start
        std::vector<uint8_t> FO, GO, topA, topB, graphic, scratch8;
        int reach[4] = {};                        // block rows a path of F, G, F0, G0 may move
        std::vector<Vector> lightF, lightG;
        // choose()
        std::vector<V> cand, out;
        std::vector<uint8_t> cn, cm, ct, mode, trusted, bad;
        std::vector<int> D;
        std::vector<uint16_t> sums;
        std::vector<uint32_t> packed;   // F, G, F0, G0 for gpuPair()
        uint64_t key = 0;
        mutable std::vector<Vector> drawn;

        void build16(const Vector *v16, int cols, int rows, std::vector<V> &f) const;
        // UI5: a block that found a far away look-alike in a place that hardly moves goes back to the movement around it
        void calm(const Padded &a, const Padded &b, const Vector *v16, int cols, int rows, std::vector<V> &f,
                  const SplitWork &split) const;
        void field(const Padded &a, const Padded &b, std::vector<V> &f, const SplitWork &split);
        void dealias(std::vector<V> &f, const std::vector<V> &g, const Padded &a, const Padded &b,
                     const SplitWork &split) const;
        void consistent(const std::vector<V> &f, const std::vector<V> &g, std::vector<uint8_t> &o,
                        const SplitWork &split) const;
        void extend(std::vector<V> &f, const std::vector<uint8_t> &o, const std::vector<int> &m, const SplitWork &split);
        void covered(const std::vector<V> &f, const std::vector<uint8_t> &fo, const std::vector<V> &g,
                     const std::vector<uint8_t> &go, std::vector<uint8_t> &o, std::vector<uint8_t> &top) const;
        void graphics(const SplitWork &split);
        void lightField(const Padded &a, const Padded &b, const Vector *v16, int cols, int rows, const LightPair &l,
                        bool backward, std::vector<Vector> &o) const;
        void gather(int p256, int r0, int r1);
        static int reachOf(const std::vector<V> &f);
        void costs(int p256, int r0, int r1);
        void sweeps(const SplitWork &split, int count);
        void mend(int p256, const SplitWork &split);   // UI5

        void trusting(int p256, const SplitWork &split);

        struct Around {   // the neighbours of a block and their weights
            int n = 0, x[8], y[8], w[8];
            int cost(V v) const {
                int s = 0;
                for (int i = 0; i < n; i++) s += w[i] * std::min(16, std::abs(x[i] - v.x) + std::abs(y[i] - v.y));
                return s;
            }
        };
        void neighbours(const std::vector<V> &f, int c, int r, Around &o) const;
        int windowSad(const Padded &a, int ax2, int ay2, const Padded &b, int bx2, int by2, int limit) const;
        int windowSadFull(const Padded &a, int ax2, int ay2, const Padded &b, int bx2, int by2, int limit) const;
        int activityAt(const std::vector<int> &m, int x2, int y2) const;
        bool gone(int x2, int y2) const;
    };

    // NATIVE5: a picture's choice for the graphics processor (PaintJob::select)
    struct SelectWork {
        Selection::GpuPair pair;
        int phase = 0;          // 1..255 of 256
        long uncertain = -1;    // out (Made::Yes, Check): blocks trusted less than half, as choose() counts them
        long expected = -1;     // Check: the processor's count, before PictureMaker::checked()
    };

    // NATIVE5's drawing of rows [y0, y1) of the brightness (and the colour rows that belong to them) on the processor;
    // gpu/paint.cl draws the same bytes
    void paint5Rows(const PaintJob &job, int y0, int y1);
    void paint5RowsReference(const PaintJob &job, int y0, int y1);   // one pixel at a time: the definition

    // 1/8 pixel 4-tap sample (Catmull-Rom), positions in 1/8 pixels, clamped to the plane (tests, the drawing)
    int fineSample(const Plane &p, int x8, int y8);
}

#endif // PS4IPTV_PLAYER_ENHANCE_SELECTION_H
