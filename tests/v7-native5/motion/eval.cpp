// NATIVE5: in-between pictures of real high-frame-rate footage against the real pictures (not product code).
//   eval <name> <w> <h> <frames.yuv> <step> <outdir|-> [broadcast 0|1] [maxpairs]
// Frames i and i + step are the two sources, those between them the truth. A pair the engine refuses shows the nearer
// source, as playback does. One line a clip:
//   psnr, ssim     of the luma, mean over the pictures (ssim: 8x8 windows, every 4 pixels)
//   p10            the 10th percentile of the pictures' PSNR (the bad ones)
//   broken         % of 8x8 blocks with a mean difference of 24 or more
//   area           mean over the pictures of the worst 64x64 area's mean difference (the one place the eye goes to)
//   ghost          % of pixels nearer to the plain blend than to the truth where the two differ by 20 or more
//   detail         gradient energy made / real
//   flick          mean |error(t) - error(t - 1)| of consecutive made pictures inside a pair or over a source
//   refused        pairs shown as repeats
//   ms             analyse per pair, render per picture (this PC)
// <outdir>: <name>.csv and the picture with the worst area: <name>-{a,real,made,b}.pgm, <name>.txt (frame, place).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#ifdef PROTO
#define private public
#endif
#include "player/enhance/motion.h"
#ifdef EVAL_POOL
#include "player/enhance/task_pool.h"
#endif
using namespace enhance;
#ifdef PROTO
#include PROTO
#endif

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}
static double psnr(const Plane &a, const Plane &b) {
    uint64_t s = 0;
    for (int y = 0; y < a.height; y++) for (int x = 0; x < a.width; x++) { const int d = a.row(y)[x] - b.row(y)[x]; s += (unsigned) (d * d); }
    return s == 0 ? 99 : 10 * std::log10(65025.0 * a.width * a.height / (double) s);
}
static double ssim(const Plane &a, const Plane &b) {
    double total = 0; long n = 0;
    for (int y = 0; y + 8 <= a.height; y += 4) for (int x = 0; x + 8 <= a.width; x += 4) {
        int sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (int j = 0; j < 8; j++) {
            const uint8_t *p = a.row(y + j) + x, *q = b.row(y + j) + x;
            for (int i = 0; i < 8; i++) { sa += p[i]; sb += q[i]; saa += p[i] * p[i]; sbb += q[i] * q[i]; sab += p[i] * q[i]; }
        }
        const double ma = sa / 64.0, mb = sb / 64.0, va = saa / 64.0 - ma * ma, vb = sbb / 64.0 - mb * mb, c = sab / 64.0 - ma * mb;
        total += (2 * ma * mb + 6.5025) * (2 * c + 58.5225) / ((ma * ma + mb * mb + 6.5025) * (va + vb + 58.5225));
        n++;
    }
    return total / (double) n;
}
static double grad(const Plane &p) {
    uint64_t g = 0;
    for (int y = 1; y < p.height; y++) for (int x = 1; x < p.width; x++)
        g += (unsigned) std::abs(p.row(y)[x] - p.row(y)[x - 1]) + (unsigned) std::abs(p.row(y)[x] - p.row(y - 1)[x]);
    return (double) g;
}
struct Blocks { double broken = 0, area = 0; int ax = 0, ay = 0; };
static Blocks blocks(const Plane &o, const Plane &t) {
    const int bc = o.width / 8, br = o.height / 8;
    std::vector<int> s((size_t) (bc * br));
    long bad = 0;
    for (int by = 0; by < br; by++) for (int bx = 0; bx < bc; bx++) {
        int d = 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) d += std::abs(o.row(by * 8 + y)[bx * 8 + x] - t.row(by * 8 + y)[bx * 8 + x]);
        s[(size_t) (by * bc + bx)] = d;
        bad += d >= 24 * 64;
    }
    Blocks b;
    b.broken = 100.0 * (double) bad / (bc * br);
    for (int by = 0; by + 8 <= br; by += 2) for (int bx = 0; bx + 8 <= bc; bx += 2) {
        long d = 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) d += s[(size_t) ((by + y) * bc + bx + x)];
        if ((double) d / 4096 > b.area) { b.area = (double) d / 4096; b.ax = bx * 8; b.ay = by * 8; }
    }
    return b;
}
// NATIVE5-FIX3: % of 8x8 blocks that are wrong (as `broken`) and also unlike both sources at the same place: what
// neither picture explains (a shredded edge, a hole). A clean repeated source picture has none; a correct moving
// object differs from both sources but matches the truth.
static double unexplained(const Plane &o, const Plane &t, const Plane &a, const Plane &b) {
    const int bc = o.width / 8, br = o.height / 8;
    long bad = 0;
    for (int by = 0; by < br; by++) for (int bx = 0; bx < bc; bx++) {
        int dt = 0, da = 0, db = 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            const int X = bx * 8 + x, Y = by * 8 + y, v = o.row(Y)[X];
            dt += std::abs(v - t.row(Y)[X]); da += std::abs(v - a.row(Y)[X]); db += std::abs(v - b.row(Y)[X]);
        }
        bad += dt >= 24 * 64 && da >= 24 * 64 && db >= 24 * 64;
    }
    return 100.0 * (double) bad / (bc * br);
}
// UI5: visible tearing, in 1/1000 of the pixels: a sharp edge (EDGE or more to the next pixel) in the made picture where the
// real one has nothing half as sharp within 4 pixels, and nor has either source at that place. Holes, specks and shredded
// borders are such edges; softness, a cross-fade and an edge a little beside its place are not.
static double torn(const Plane &o, const Plane &t, const Plane &a, const Plane &b) {
    constexpr int EDGE = 28, R = 4;
    const int w = o.width - 1, h = o.height - 1;
    auto g = [](const Plane &p, int x, int y) {
        const int v = p.row(y)[x];
        return std::max(std::abs(v - p.row(y)[x + 1]), std::abs(v - p.row(y + 1)[x]));
    };
    // the sharpest edge of the real pictures within R (rows, then columns)
    static std::vector<uint8_t> e, m;
    e.resize((size_t) w * h); m.resize((size_t) w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) e[(size_t) y * w + x] = (uint8_t) std::max({g(t, x, y), g(a, x, y), g(b, x, y)});
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int v = 0;
        for (int i = std::max(0, x - R); i <= std::min(w - 1, x + R); i++) v = std::max(v, (int) e[(size_t) y * w + i]);
        m[(size_t) y * w + x] = (uint8_t) v;
    }
    long n = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const int d = g(o, x, y);
        if (d < EDGE) continue;
        int v = 0;
        for (int j = std::max(0, y - R); j <= std::min(h - 1, y + R); j++) v = std::max(v, (int) m[(size_t) j * w + x]);
        n += 2 * v < d;
    }
    return 1000.0 * (double) n / ((double) w * h);
}
static void pgm(const std::string &path, const Plane &p) {
    if (FILE *f = fopen(path.c_str(), "wb")) {
        fprintf(f, "P5 %d %d 255\n", p.width, p.height);
        for (int y = 0; y < p.height; y++) fwrite(p.row(y), 1, (size_t) p.width, f);
        fclose(f);
    }
}
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int main(int argc, char **argv) {
    if (argc < 7) { fprintf(stderr, "usage: eval name w h frames.yuv step outdir|- [broadcast] [maxpairs]\n"); return 2; }
    const std::string name = argv[1], out = argv[6];
    const int w = atoi(argv[2]), h = atoi(argv[3]), step = atoi(argv[5]);
    const int maxPairs = argc > 8 ? atoi(argv[8]) : 1 << 30;
    FILE *f = fopen(argv[4], "rb");
    if (!f) { perror(argv[4]); return 1; }
    Effort eff = effortOf(Quality::High);
    eff.broadcast = argc > 7 && atoi(argv[7]) != 0;
    // NATIVE5-FIX1: EVAL_ENGINE=native4: NATIVE4's engine (the one the player steps down to: Effort::select off)
    if (const char *engine = getenv("EVAL_ENGINE"); engine != nullptr && strcmp(engine, "native4") == 0) eff.select = false;
    auto m = std::make_unique<PairMotion>();
#ifdef EVAL_POOL   // NATIVE5-FIX1: the work split over helpers as in the player (the pictures must be the same)
    static TaskPool pool(4);
    m->setSplit([](int n, const std::function<void(int)> &fn) { pool.parallel(n, fn); });
#endif
    Pyramid pa, pb;
    std::vector<Buffer> fr((size_t) step + 1);
    Buffer made;
    if (!m->resize(w, h) || !pa.resize(w, h) || !pb.resize(w, h) || !made.resize(w, h)) return 1;
    for (Buffer &b: fr) if (!b.resize(w, h)) return 1;
    const char *em = getenv("EVAL_MADE");
    const int plain = em == nullptr ? 0 : strcmp(em, "blend") == 0 ? 1 : strcmp(em, "near") == 0 ? 2 : 0;
    FILE *other = em != nullptr && !plain ? fopen((std::string(em) + "/" + name + ".yuv").c_str(), "rb") : nullptr;
    if (em != nullptr && !plain && !other) { perror(em); return 1; }
    FILE *csv = out != "-" ? fopen((out + "/" + name + ".csv").c_str(), "w") : nullptr;
    // UI5: EVAL_SOURCE: the source pictures as the player decodes them (frames.yuv then only gives the real ones between)
    FILE *sources = getenv("EVAL_SOURCE") ? fopen(getenv("EVAL_SOURCE"), "rb") : nullptr;
    if (getenv("EVAL_SOURCE") && !sources) { perror(getenv("EVAL_SOURCE")); return 1; }
    if (!readFrame(f, fr[0].image()) || (sources && !readFrame(sources, fr[0].image()))) return 1;
    pa.build(fr[0].image().p[0]);
    std::vector<double> ps;
    std::vector<int> error, last;
#ifdef PROTO
    proto::Engine5 five;
#endif
    double sPsnr = 0, sSsim = 0, sBroken = 0, sArea = 0, sGhost = 0, sDetail = 0, sFlick = 0, worst = -1, msA = 0, msR = 0;
    int n = 0, nFlick = 0, refused = 0, pairs = 0;
    uint64_t hash = 1469598103934665603ull;
    while (pairs < maxPairs) {
        bool all = true;
        for (int k = 1; k <= step && all; k++) all = readFrame(f, fr[(size_t) k].image());
        if (!all || (sources && !readFrame(sources, fr[(size_t) step].image()))) break;
        const Image &a = fr[0].image(), &b = fr[(size_t) step].image();
        pb.build(b.p[0]);
        double t0 = now();
        const bool scene = m->analyse(a, pa, b, pb, eff);
        msA += now() - t0;
        bool pairRefused = false;
        for (int k = 1; k < step; k++) {
            const double phase = (double) k / step;
            const Image &t = fr[(size_t) k].image(), &o = made.image();
            t0 = now();
            if (other) {   // EVAL_MADE: somebody else's pictures in this order; "blend", "near": the two plain ones
                if (!readFrame(other, o)) return 1;
            } else if (plain) {
                for (int i = 0; i < 3; i++) for (int y = 0; y < o.p[i].height; y++) for (int x = 0; x < o.p[i].width; x++)
                    o.p[i].row(y)[x] = plain == 2 ? (phase <= 0.5 ? a : b).p[i].row(y)[x]
                                                  : (uint8_t) ((a.p[i].row(y)[x] * (step - k) + b.p[i].row(y)[x] * k + step / 2) / step);
#ifdef PROTO
            } else if (scene) {
                if (k == 1) five.analyse(a, b, *m);
                five.truth = &t;
                five.render(a, b, phase, o);
#endif
            } else if (!scene || !m->render(a, b, phase, o)) { made.copyFrom(phase <= 0.5 ? a : b); pairRefused = true; }
            msR += now() - t0;
            if (getenv("EVAL_HASH")) {   // FNV-1a of every made picture: the same pixels after a change that must not alter them
                for (int i = 0; i < 3; i++) for (int y = 0; y < o.p[i].height; y++) for (int x = 0; x < o.p[i].width; x++) hash = (hash ^ o.p[i].row(y)[x]) * 1099511628211ull;
            }
            const double p = psnr(o.p[0], t.p[0]), s = ssim(o.p[0], t.p[0]);
            const Blocks bl = blocks(o.p[0], t.p[0]);
            long ghost = 0; double flick = 0;
            error.resize((size_t) w * h);
            for (int y = 0; y < h; y++) {
                const uint8_t *ra = a.p[0].row(y), *rb = b.p[0].row(y), *ro = o.p[0].row(y), *rt = t.p[0].row(y);
                for (int x = 0; x < w; x++) {
                    const int bv = (ra[x] * (step - k) + rb[x] * k + step / 2) / step;
                    ghost += std::abs(bv - rt[x]) >= 20 && std::abs(ro[x] - bv) < std::abs(ro[x] - rt[x]);
                    error[(size_t) y * w + x] = ro[x] - rt[x];
                }
            }
            if (!last.empty()) { for (size_t i = 0; i < error.size(); i++) flick += std::abs(error[i] - last[i]); sFlick += flick / (double) error.size(); nFlick++; }
            last = error;
            const double g = 100.0 * (double) ghost / ((double) w * h), d = grad(o.p[0]) / std::max(1.0, grad(t.p[0]));
            ps.push_back(p); sPsnr += p; sSsim += s; sBroken += bl.broken; sArea += bl.area; sGhost += g; sDetail += d; n++;
            // NATIVE5-FIX3: + the engine's own uncertain share of this picture (1: refused), the pair's residual, the
            // unexplained blocks, and the same measures had the nearer source been shown (a repeat): offline gate study
            const Image &nearer = phase <= 0.5 ? a : b;
            const Blocks nb = blocks(nearer.p[0], t.p[0]);
            if (csv) fprintf(csv, "%d,%d,%.2f,%.4f,%.2f,%.1f,%.2f,%.3f,%d,%.4f,%.2f,%.2f,%.2f,%.2f,%.1f,%.3f\n", pairs, k, p, s, bl.broken, bl.area, g, d, pairRefused,
                             pairRefused ? 1.0 : m->uncertain(), m->residual(), unexplained(o.p[0], t.p[0], a.p[0], b.p[0]),
                             psnr(nearer.p[0], t.p[0]), nb.broken, nb.area, torn(o.p[0], t.p[0], a.p[0], b.p[0]));
            if (const char *at = getenv("EVAL_AT"); at != nullptr && csv) {   // "pair.k,pair.k": these pictures as well
                const std::string one = std::to_string(pairs) + "." + std::to_string(k);
                if (("," + std::string(at) + ",").find("," + one + ",") != std::string::npos) pgm(out + "/" + name + "-" + one + ".pgm", o.p[0]);
            }
            if (bl.area > worst) {
                worst = bl.area;
                if (csv) {
#ifdef PROTO
                    five.dump((out + "/" + name + "-F.ppm").c_str(), five.F); five.dump((out + "/" + name + "-G.ppm").c_str(), five.G); five.dump((out + "/" + name + "-O.ppm").c_str(), five.out);
#endif
                    pgm(out + "/" + name + "-a.pgm", a.p[0]); pgm(out + "/" + name + "-b.pgm", b.p[0]);
                    pgm(out + "/" + name + "-real.pgm", t.p[0]); pgm(out + "/" + name + "-made.pgm", o.p[0]);
                    if (FILE *tf = fopen((out + "/" + name + ".txt").c_str(), "w")) { fprintf(tf, "%d %d %d %d %.1f\n", pairs, k, bl.ax, bl.ay, bl.area); fclose(tf); }
                }
            }
        }
        refused += pairRefused;
        pairs++;
        std::swap(fr[0], fr[(size_t) step]);
        std::swap(pa, pb);
    }
    if (getenv("EVAL_HASH")) fprintf(stderr, "%-10s hash %016llx\n", name.c_str(), (unsigned long long) hash);
    if (getenv("EVAL_STEPS")) {   // ms per pair of every step
        static const char *names[] = {"wide", "near", "quarter", "half", "reverse", "refine", "vectors", "blocks", "picture"};
        fprintf(stderr, "%-10s", name.c_str());
        for (int i = 0; i < STEPS; i++) fprintf(stderr, " %s %.1f", names[i], 1000 * m->stepSeconds()[i] / std::max(1, pairs));
        fprintf(stderr, "\n");
    }
    if (csv) fclose(csv);
    fclose(f);
    if (n == 0) return 1;
    std::sort(ps.begin(), ps.end());
    printf("%-10s %6.2f %6.2f %.4f %6.2f %6.1f %5.2f %.3f %5.2f %3d/%-3d %5.1f %5.1f\n", name.c_str(), sPsnr / n, ps[ps.size() / 10], sSsim / n,
           sBroken / n, sArea / n, sGhost / n, sDetail / n, nFlick ? sFlick / nFlick : 0, refused, pairs, 1000 * msA / pairs, 1000 * msR / n);
    return 0;
}
