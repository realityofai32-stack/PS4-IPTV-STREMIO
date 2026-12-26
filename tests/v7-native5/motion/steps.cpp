// UI7: what the eye follows: how far things move from one shown picture to the next, and whether they stay as sharp.
// eval.cpp scores every made picture against the real one on its own; two pictures can each be nearly right and the
// movement between them still halt and leap. (Not product code.)
//   steps <name> <w> <h> <frames.yuv|/dev/stdin> <step> [outdir]
// The shown sequence (source, made ..., source) against the real one at the same moments. Half size brightness, blocks of
// 16x16 there (32x32 of the picture), each matched from picture to picture in both sequences. Blocks counted: textured,
// matched well in the real pictures, moving MOVING pixels or more a shown picture.
//   moving   % of the blocks that count
//   stuck    % of them that move less than a third of the way the real ones do
//   leap     % that move 5/3 of the way or more
//   err      mean distance between the two steps in pixels, and as a share of the real step
//   uneven   the same place's error from one step to the next: mean change in pixels (judder)
//   detail   gradient energy of the moving blocks, shown / real, made pictures only (the sources: 1)
//   pulse    how far that swings from picture to picture, over all shown pictures (a source is 1 again)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "player/enhance/motion.h"
using namespace enhance;
static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p) for (int y = 0; y < p.height; y++) if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}
struct Half { int w = 0, h = 0; std::vector<uint8_t> d; const uint8_t *at(int x, int y) const { return d.data() + (size_t) y * w + x; } };
static void halve(const Plane &p, Half &o) {
    o.w = p.width / 2; o.h = p.height / 2; o.d.resize((size_t) o.w * o.h);
    for (int y = 0; y < o.h; y++) for (int x = 0; x < o.w; x++)
        o.d[(size_t) y * o.w + x] = (uint8_t) ((p.row(2 * y)[2 * x] + p.row(2 * y)[2 * x + 1] + p.row(2 * y + 1)[2 * x] + p.row(2 * y + 1)[2 * x + 1] + 2) / 4);
}
constexpr int B = 16, R = 20;
static int sad(const uint8_t *a, const uint8_t *b, int s) { int t = 0; for (int y = 0; y < B; y++, a += s, b += s) for (int x = 0; x < B; x++) t += std::abs(a[x] - b[x]); return t; }
struct Move { float x = 0, y = 0; int cost = 0; };
static Move match(const Half &a, const Half &b, int bx, int by) {   // where a's block went in b; full pixels, then a parabola
    int best = 1 << 30, mx = 0, my = 0; const uint8_t *p = a.at(bx, by);
    for (int dy = -R; dy <= R; dy++) for (int dx = -R; dx <= R; dx++) {
        if (bx + dx < 0 || by + dy < 0 || bx + dx + B > b.w || by + dy + B > b.h) continue;
        const int c = sad(p, b.at(bx + dx, by + dy), a.w) + 4 * (std::abs(dx) + std::abs(dy));
        if (c < best) { best = c; mx = dx; my = dy; }
    }
    auto sub = [&](int dx, int dy) {
        if (bx + mx - dx < 0 || by + my - dy < 0 || bx + mx + dx + B > b.w || by + my + dy + B > b.h) return 0.f;
        const float l = (float) sad(p, b.at(bx + mx - dx, by + my - dy), a.w), c = (float) sad(p, b.at(bx + mx, by + my), a.w), r = (float) sad(p, b.at(bx + mx + dx, by + my + dy), a.w);
        const float d = l - 2 * c + r; return d <= 0 ? 0.f : std::clamp(0.5f * (l - r) / d, -0.5f, 0.5f);
    };
    return {mx + sub(1, 0), my + sub(0, 1), best};
}
static double energy(const Plane &p, int x0, int y0) { long g = 0; for (int y = y0; y < y0 + 31; y++) for (int x = x0; x < x0 + 31; x++) g += std::abs(p.row(y)[x + 1] - p.row(y)[x]) + std::abs(p.row(y + 1)[x] - p.row(y)[x]); return (double) g; }

int main(int argc, char **argv) {
    if (argc < 6) return 2;
    const int w = atoi(argv[2]), h = atoi(argv[3]), step = atoi(argv[5]);
    FILE *f = strcmp(argv[4], "-") == 0 ? stdin : fopen(argv[4], "rb"); if (!f) return 1;
    Effort eff = effortOf(Quality::High);
    const char *engine = getenv("EVAL_ENGINE"); const std::string e = engine ? engine : "selection";
    eff.select = e != "native4";
    auto m = std::make_unique<PairMotion>(); Pyramid pa, pb; std::vector<Buffer> fr((size_t) step + 1); Buffer made;
    if (!m->resize(w, h) || !pa.resize(w, h) || !pb.resize(w, h) || !made.resize(w, h)) return 1;
    for (Buffer &b: fr) if (!b.resize(w, h)) return 1;
    if (!readFrame(f, fr[0].image())) return 1;
    pa.build(fr[0].image().p[0]);
    Half tl, ol, t, o; halve(fr[0].image().p[0], tl); ol = tl;
    const int bc = w / 32, br = h / 32;
    std::vector<float> lx((size_t) (bc * br)), ly = lx; std::vector<uint8_t> had((size_t) (bc * br));
    FILE *other = getenv("EVAL_MADE") ? fopen(getenv("EVAL_MADE"), "rb") : nullptr;   // somebody else's pictures, in order
    if (getenv("EVAL_MADE") && !other) return 1;
    FILE *csv = argc > 6 ? fopen((std::string(argv[6]) + "/" + argv[1] + ".csv").c_str(), "w") : nullptr;
    double MOVING = 1.0, sErr = 0, sRel = 0, sUneven = 0, sDet = 0, sPulse = 0; long blocks = 0, moving = 0, stuck = 0, leap = 0, nUneven = 0, nDet = 0, nPulse = 0; double lastDet = -1;
    for (int pair = 0;; pair++) {
        bool all = true; for (int k = 1; k <= step && all; k++) all = readFrame(f, fr[(size_t) k].image());
        if (!all) break;
        const Image &a = fr[0].image(), &b = fr[(size_t) step].image(); pb.build(b.p[0]);
        const bool scene = m->analyse(a, pa, b, pb, eff);
        for (int k = 1; k <= step; k++) {
            const double phase = (double) k / step; const Plane *shown = &b.p[0];
            if (k < step) {
                shown = &made.image().p[0];
                if (other) { if (!readFrame(other, made.image())) goto end; }
                else if (e == "near" || !scene || !m->render(a, b, phase, made.image())) made.copyFrom(phase <= 0.5 ? a : b);
                if (e == "real") made.copyFrom(fr[(size_t) k].image());
            }
            const Plane &real = fr[(size_t) k].image().p[0];
            halve(real, t); halve(*shown, o);
            double dShown = 0, dReal = 0; long mv = 0, st = 0, lp = 0; double er = 0;
            for (int by = 0; by < br; by++) for (int bx = 0; bx < bc; bx++) {
                const size_t i = (size_t) (by * bc + bx); const int X = bx * B, Y = by * B; if (Y + B > t.h) continue;
                blocks++;
                const double g = energy(real, bx * 32, by * 32);
                bool ok = g > 31 * 31 * 6;
                Move r; if (ok) { r = match(tl, t, X, Y); ok = r.cost < 256 * 5 + 100; }
                const double len = 2 * std::hypot(r.x, r.y);   // pixels of the full picture
                ok = ok && len >= MOVING && len < 2 * R;
                if (!ok) { had[i] = 0; continue; }
                const Move s = match(ol, o, X, Y);
                const double along = (s.x * r.x + s.y * r.y) / (r.x * r.x + r.y * r.y), ex = 2 * (s.x - r.x), ey = 2 * (s.y - r.y), d = std::hypot(ex, ey);
                mv++; st += along < 1.0 / 3; lp += along > 5.0 / 3; er += d; sRel += std::min(3.0, d / len);
                if (had[i]) { sUneven += std::min(40.0, std::hypot(ex - lx[i], ey - ly[i])); nUneven++; }
                lx[i] = (float) ex; ly[i] = (float) ey; had[i] = 1;
                dShown += energy(*shown, bx * 32, by * 32); dReal += g;
            }
            moving += mv; stuck += st; leap += lp; sErr += er;
            const double det = mv > 40 ? dShown / dReal : -1;
            if (det >= 0) { if (k < step) { sDet += det; nDet++; } if (lastDet >= 0) { sPulse += std::abs(det - lastDet); nPulse++; } }
            lastDet = det;
            if (csv) fprintf(csv, "%d,%d,%ld,%ld,%ld,%.3f,%.3f,%d\n", pair, k, mv, st, lp, mv ? er / mv : 0, det, scene);
            tl = t; ol = o;
        }
        std::swap(fr[0], fr[(size_t) step]); std::swap(pa, pb);
    }
end:
    const double n = std::max(1L, moving);
    printf("%-12s %-9s %6.1f %6.2f %6.2f %6.2f %6.3f %6.2f %6.3f %6.3f\n", argv[1], e.c_str(), 100.0 * moving / std::max(1L, blocks), 100.0 * stuck / n, 100.0 * leap / n, sErr / n, sRel / n,
           sUneven / std::max(1L, nUneven), sDet / std::max(1L, nDet), sPulse / std::max(1L, nPulse));
}
