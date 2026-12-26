#include "suite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../../platform/fs.h"
#include "../enhance/motion.h"
#include "../enhance/presets.h"
#include "../enhance/task_pool.h"
#include "../gpu/console_check.h"
#include "../gpu/gpu_gate.h"
#include "gpu_bench.h"
#include "speed_bench.h"

namespace bench {

    using consoletest::State;

    namespace {

        constexpr int SOFTWARE_THREADS = 6, COMPARED = 120;   // pictures per file

        // NATIVE5-FIX2: as long as the text is (NATIVE5-FIX1 cut a step's detail at 400 characters)
        template<typename... Args>
        std::string format(const char *f, Args... args) {
            char b[512];
            const int n = snprintf(b, sizeof(b), f, args...);
            if (n < (int) sizeof(b)) {
                return n < 0 ? std::string() : std::string(b, (size_t) n);
            }
            std::string out((size_t) n + 1, '\0');
            snprintf(&out[0], out.size(), f, args...);
            out.resize((size_t) n);
            return out;
        }

        std::string plain(const char *text) { return text; }

        void say(const Context &c, const std::string &text) {
            if (c.line) {
                c.line(text);
            }
        }

        bool stopped(const Context &c) { return c.cancel != nullptr && c.cancel->load(); }

        Outcome skipped(const std::string &why) {
            Outcome o;
            o.state = State::Skipped;
            o.text = why;
            return o;
        }

        Outcome missing(const char *name) { return skipped(plain("missing: ") + name); }

        // The software decoder's first pictures of a file. Computed once (it is as slow as software decoding is).
        DecodeResult referenceOf(Context &c, const char *name) {
            auto it = c.reference.find(name);
            if (it != c.reference.end()) {
                return it->second;
            }
            DecodeRequest r;
            r.path = c.path(name);
            r.threads = SOFTWARE_THREADS;
            r.maxPictures = COMPARED;
            r.maxSeconds = 60;
            r.hashes = true;
            DecodeResult d = decode(r, *c.cancel);
            if (d.ok()) {   // a stopped one is computed again
                c.reference.emplace(name, d);
            }
            return d;
        }

        // one file: the same pictures as the software decoder? Then how fast (without hashes)? "" = all right
        std::string compare(Context &c, const char *name, Outcome &out, double &fps) {
            fps = 0;
            const DecodeResult expected = referenceOf(c, name);
            DecodeRequest r;
            r.path = c.path(name);
            r.decoder = c.hardware;
            r.maxPictures = COMPARED;
            r.maxSeconds = 60;
            r.hashes = true;
            const DecodeResult got = decode(r, *c.cancel);
            std::string problem = difference(expected, got);
            if (problem.empty() && !got.complete) {
                problem = "too slow to compare every picture";
            }
            if (problem.empty() && c.used) {
                problem = c.used();
            }
            if (!problem.empty()) {
                say(c, plain(name) + ": " + problem);
                return plain(name) + ": " + problem;
            }
            out.pictures += got.pictures;
            r.hashes = false;
            r.maxPictures = 0;
            r.maxSeconds = 8 * c.scale;
            const DecodeResult speed = decode(r, *c.cancel);
            problem = !speed.ok() ? speed.error : c.used ? c.used() : "";
            if (!problem.empty()) {
                say(c, plain(name) + ": " + problem);
                return plain(name) + ": " + problem;
            }
            fps = speed.fps();
            say(c, format("%s: %d pictures identical; %s", name, got.pictures, speed.text().c_str()));
            return "";
        }
    }

    Outcome motionSpeed(Context &c) {
        Outcome out;
        int measured = 0;
        for (const char *name: {media::FILM, media::PITCH_1080, media::PITCH_720}) {
            std::string error;
            const Pictures p = loadPictures(c.path(name), 5, 9, *c.cancel, error);
            if (stopped(c)) {
                return skipped("stopped");
            }
            if (p.size() < 2) {
                say(c, plain(name) + ": " + (error.empty() ? "no pictures" : error));
                continue;
            }
            for (int q = enhance::QUALITIES - 1; q >= 0; q--) {
                const PairSpeed s = measurePairs(p, (enhance::Quality) q, 2 * c.scale, *c.cancel);
                if (stopped(c) || s.pair.count() == 0) {
                    return skipped("stopped");
                }
                say(c, format("%s quality %d: pair on one thread p50 %.1f p95 %.1f p99 %.1f worst %.1f ms (%d made, %d "
                              "refused)", name, q, s.pair.percentile(0.5), s.pair.percentile(0.95),
                              s.pair.percentile(0.99), s.pair.worst(), s.made, s.refused));
                say(c, format("  steps ms: small copies %.2f, 1/16 %.2f, 1/8 %.2f, 1/4 %.2f, 1/2 %.2f, second pass %.2f, "
                              "full size %.2f, vectors %.2f, 8x8 %.2f, picture %.2f", s.small, s.steps[0], s.steps[1],
                              s.steps[2], s.steps[3], s.steps[4], s.steps[5], s.steps[6], s.steps[7], s.steps[8]));
                if (q == (int) enhance::Quality::High) {
                    out.text += format("%s%s %.0f ms", measured ? ", " : "", name, s.pair.percentile(0.5));
                }
            }
            std::string threads;
            double one = 0;
            for (int n = 1; n <= 7; n++) {
                const double perSecond = measurePairThreads(p, enhance::Quality::High, n, 1.5 * c.scale, *c.cancel);
                if (stopped(c)) {
                    return skipped("stopped");
                }
                one = n == 1 ? perSecond : one;
                threads += format("%s%d: %.1f (x%.2f)", n > 1 ? ", " : "", n, perSecond, one > 0 ? perSecond / one : 0);
            }
            say(c, format("%s pairs a second by threads (high quality): %s", name, threads.c_str()));
            measured++;
        }
        out.state = measured > 0 ? State::Passed : State::Skipped;
        out.text = measured > 0 ? out.text : missing(media::FILM).text;
        return out;
    }

    namespace {
        // Where NG7's hard 8x8 blocks showed (tests/v7-ng8/RESULTS.md): the film's fast scene at 30 s and a slower
        // one at 10 s. Floors from the PC (tests/v7-ng8/check_quality.sh), same code, same pictures: PSNR 0.1 dB under
        // NG8's, the grid between NG7's (+0.14, +0.69, +0.04) and NG8's (-0.32, -0.30, -0.24). NG7 fails each case.
        struct QualityCase {
            const char *file;
            double start;            // seconds
            enhance::Quality quality;
            double minPsnr, maxGrid;
            uint64_t hash;
        };
        // NG15: only the one playback quality (the Low cases tested a step the player no longer takes)
        // NG17 (tests/v7-ng17/check_ng17.sh): 31.73 dB, grid -0.32 (NG16's rules 31.77 dB, 0xa941bc05c97612be)
        // NG17-FIX4 (thin-line rule, motion.cpp LINE_RATIO): 31.79 dB, grid -0.32; NG17-FIX3's pixels 029f010687272e4d
        // NG18-FIX4 (light pairs, motion.cpp LIGHT_FAR: these pairs two pictures apart pass its test): 31.77 dB, grid
        // -0.27; NG18-FIX3's pixels a0fe531041c172f0
        // NG18-FIX5 (small-object rule, motion.cpp SMALL_MAP): 31.77 dB, grid -0.27; NG18-FIX4's pixels 18a5d427d997fa8a
        // NG22 (thin-line rule judged on shape in light pairs): 31.82 dB, grid -0.27; NG18-FIX5's pixels 18d0be856c5e1dae
        // NATIVE5 (Selection, then its dealias step for repeating patterns): 32.57 dB, grid -0.27 (Selection alone 32.63,
        // pixels fa0c50b6279dc18d); NG22's pixels cde8b4d75f4b513c
        // UI3A (repeating shapes, motion.cpp settleRepeats): 32.61 dB, grid -0.27; NATIVE5's pixels 36c92f4986520144
        constexpr QualityCase QUALITY_CASES[] = {
                {media::FILM, 30, enhance::PLAYBACK_QUALITY, 31.67, -0.10, 0x1f9857b654343c52ull},
        };
        constexpr int QUALITY_PICTURES = 9;   // 4 drawn between real ones
    }

    Outcome motionQuality(Context &c) {
        Outcome out;
        out.state = State::Passed;
        int measured = 0, different = 0;
        Pictures p;
        const QualityCase *loaded = nullptr;
        for (const QualityCase &k: QUALITY_CASES) {
            if (loaded == nullptr || loaded->file != k.file || loaded->start != k.start) {
                std::string error;
                p = loadPictures(c.path(k.file), k.start, QUALITY_PICTURES, *c.cancel, error);
                loaded = &k;
                if (stopped(c)) {
                    return skipped("stopped");
                }
                if (p.size() < 3) {
                    say(c, plain(k.file) + ": " + (error.empty() ? "no pictures" : error));
                }
            }
            if (p.size() < 3) {
                continue;
            }
            const PairQuality q = measureQuality(p, k.quality, *c.cancel);
            if (stopped(c)) {
                return skipped("stopped");
            }
            const bool low = q.made == 0 || q.psnr < k.minPsnr || q.grid > k.maxGrid;
            const bool same = q.hash == k.hash;
            say(c, format("%s at %.0f s, quality %d: %d drawn (%d refused), PSNR %.2f dB (blend %.2f, at least %.2f), grid %+.3f "
                          "(at most %+.3f), pixels %016llx %s", k.file, k.start, (int) k.quality, q.made, q.refused, q.psnr,
                          q.blendPsnr, k.minPsnr, q.grid, k.maxGrid, (unsigned long long) q.hash,
                          same ? "= PC" : "differ from the PC's"));
            out.text += format("%s%.0f s q%d %.2f dB grid %+.2f%s", measured ? ", " : "", k.start, (int) k.quality, q.psnr, q.grid,
                               low ? " LOW" : same ? "" : " (not the PC's pixels)");
            if (low) {
                out.state = State::Failed;
            }
            different += same ? 0 : 1;
            measured++;
        }
        if (measured == 0) {
            return missing(media::FILM);
        }
        if (out.state == State::Passed && different > 0) {
            out.state = State::Warning;   // good enough, but not what the PC drew: something differs in this build
        }
        return out;
    }

    namespace {
        // NG15: tests/v7-ng15/make_reference_media.sh. Floors from the PC (tests/v7-ng15/check_reference.sh), same code,
        // same pictures: PSNR 0.5 dB under the PC's, at least 5 dB better than repeating the nearer picture, at most
        // 1.5 % of the blocks broken, at least 88 % of the real pictures' detail, the caption at 30 dB or more.
        struct ReferenceCase {
            double start;            // seconds
            double minPsnr, minGain; // dB; gain: over repeating the nearer picture (what no smoothing shows)
            double maxBroken, minSharpness, minStillPsnr;
            uint64_t hash;
        };
        // PC 2026-12-04 (tests/v7-ng15/README.md): 32.27 / 31.26 / 28.31 dB, +10.58 / +8.51 / +6.07 dB over
        // repeating, 0.43 / 0.64 / 0.81 % broken blocks, detail 0.935 / 0.931 / 0.959, caption 39.7 / 40.0 / 36.4 dB.
        // The hash proves the console made the PC's pixels; the floors judge what a viewer would see.
        // NG17 (tests/v7-ng17/check_ng17.sh, the floors kept): 32.23 / 31.16 / 28.28 dB, +10.54 / +8.41 / +6.05 dB,
        // 0.43 / 0.65 / 0.80 % broken; NG16's rules still give the hashes above, now 6447217e / 480a984f / e8d96947.
        // NG17-FIX4 (thin-line rule, the floors kept): 32.22 / 31.16 / 28.28 dB, 0.44 / 0.65 / 0.80 % broken; NG17's
        // pixels ea546c00 / d4477e2d / fb167843.
        // NG18-FIX5 (small-object rule, the floors kept): 32.21 / 31.16 / 28.28 dB, 0.44 / 0.65 / 0.80 % broken;
        // NG18-FIX4's pixels 0d6e2002 / 4bf0f8db / 939b07e7.
        // NATIVE5 (Selection and its dealias step, the floors kept): 32.98 / 31.22 / 28.25 dB, +11.29 / +8.46 / +6.01 dB,
        // 0.36 / 0.63 / 0.81 % broken, detail 0.941 / 0.935 / 0.961; Selection alone 28.29 dB at 10 s, pixels 5b70f263 /
        // d6eab616 / 8fdb9ea3; NG22's pixels 5508f1aa / d9a3ca49 / e9a30dea.
        // UI3A (repeating shapes): 33.00 / 31.22 / 28.30 dB, 0.35 / 0.63 / 0.80 % broken; NATIVE5's pixels 864c6677 /
        // f33f55ed / c3ea1feb.
        // UI5A (loose blocks mended, look-alikes far away given up; the floors kept): 32.98 / 31.24 / 28.30 dB, 0.36 / 0.64 /
        // 0.80 % broken; UI3A's pixels f91f08ef / 8ae7ffcc / 59e0392e. Why: real film scenes (tests/v7-film) show fewer faults.
        constexpr ReferenceCase REFERENCE_CASES[] = {
                {2.0, 31.77, 5, 0.015, 0.88, 30, 0xddced7355dcfaac4ull},
                {5.0, 30.76, 5, 0.015, 0.88, 30, 0xf690d7517fa11614ull},
                {10.0, 27.81, 5, 0.015, 0.88, 30, 0x95ac6450a179288eull},
        };
        constexpr int REFERENCE_PICTURES = 17;               // 8 drawn between real ones
        constexpr int CAPTION_FROM = 1080 - 140, CAPTION_TO = 1080 - 50;   // the caption that never moves
    }

    Outcome reference60(Context &c) {
        Outcome out;
        out.state = State::Passed;
        int measured = 0, different = 0;
        for (const ReferenceCase &k: REFERENCE_CASES) {
            std::string error;
            const Pictures p = loadPictures(c.path(media::REF_60), k.start, REFERENCE_PICTURES, *c.cancel, error);
            if (stopped(c)) {
                return skipped("stopped");
            }
            if (p.size() < 3) {
                say(c, plain(media::REF_60) + ": " + (error.empty() ? "no pictures" : error));
                continue;
            }
            const PairQuality q = measureQuality(p, enhance::PLAYBACK_QUALITY, *c.cancel, CAPTION_FROM, CAPTION_TO);
            if (stopped(c)) {
                return skipped("stopped");
            }
            const double gain = q.psnr - q.repeatPsnr;
            const bool low = q.made == 0 || q.psnr < k.minPsnr || gain < k.minGain || q.brokenShare > k.maxBroken
                             || q.sharpness < k.minSharpness || q.stillPsnr < k.minStillPsnr;
            const bool same = q.hash == k.hash;
            say(c, format("29.97 -> 59.94 at %.1f s against the native 59.94 pictures: %d drawn (%d refused), PSNR %.2f dB "
                          "(repeating the nearer picture %.2f, blending %.2f: %+.2f dB over repeating), blocks off by "
                          "more than 20 levels %.2f %% (99th percentile %.0f), detail %.3f of the real pictures', caption "
                          "%.2f dB, grid %+.3f, pixels %016llx %s", k.start, q.made, q.refused, q.psnr, q.repeatPsnr,
                          q.blendPsnr, gain, 100 * q.brokenShare, q.worstBlock, q.sharpness, q.stillPsnr, q.grid,
                          (unsigned long long) q.hash, same ? "= PC" : "differ from the PC's"));
            out.text += format("%s%.1f s %.2f dB (%+.2f over repeating), broken %.2f %%, detail %.2f, caption %.1f dB%s",
                               measured ? "; " : "", k.start, q.psnr, gain, 100 * q.brokenShare, q.sharpness,
                               q.stillPsnr, low ? " LOW" : same ? "" : " (not the PC's pixels)");
            if (low) {
                out.state = State::Failed;
            }
            different += same ? 0 : 1;
            measured++;
        }
        if (measured == 0) {
            return missing(media::REF_60);
        }
        if (out.state == State::Passed && different > 0) {
            out.state = State::Warning;
        }
        return out;
    }

    namespace {
        // NG17: hashes from tests/v7-ng17/check_ng17.sh (the PC), of the NG16 rules' and the NG17 rules' pictures.
        // PC 2026-12-04: rain 21.55 -> 22.44 dB (broken blocks 12.7 -> 5.9 %), lights 30.48 -> 30.42 dB, whitewater
        // 8 of 8 pictures repeated -> 0 (shown 18.37 -> 21.04 dB). The water's NG16 hash is 0: it made no picture.
        // NG17-FIX4 (thin-line rule, in both rule sets): rain unchanged; lights 30.55 -> 30.49 dB (NG17-FIX3: 30.48 ->
        // 30.42), whitewater 21.04 dB; the earlier hashes a79b3de8 / de8accf7 / d414f3c5.
        // NG18-FIX4 (light pairs, in both rule sets): lights 31.38 -> 31.60 dB (NG18-FIX3: 30.55 -> 30.49, pixels
        // 70553e4f / 9fc98310); rain and whitewater unchanged.
        // NG18-FIX5 (small-object rule): lights 31.38 / 31.60 dB and whitewater 21.04 dB unchanged, pixels renewed
        // (NG18-FIX4: 5f4c2b3c / a6974ed2, whitewater 74b1e6de); rain the same pixels.
        // NG22 (thin-line rule judged on shape in light pairs): lights 31.38 -> 31.42 / 31.60 -> 31.64 dB (NG18-FIX5's
        // pixels ef8903ae / 58fac8b0); rain and whitewater the same pixels.
        struct Ng17Case {
            const char *file;
            double start;            // seconds
            uint64_t hashNg16, hashNg17;
        };
        // NATIVE5 (Selection): NG17's rules shape NATIVE4's choice, which Selection replaces, so both rule sets now make
        // the same pictures where a pair is made: rain 23.09 dB (3.3 % broken), lights 31.51 dB (NG22: 31.64),
        // whitewater 21.03 dB (NG16's rules still make no picture there: their cut test runs before the choice); with
        // the dealias step. Selection alone: fa7ab283 / d3cadee4 / 49e6c1a5.
        // NG22's pixels: rain 67553e64 / 81bd9b0c, lights d7fa48bc / e9b4aea0, whitewater 718df8d1.
        // UI3A (repeating shapes): 23.09 / 31.52 / 21.03 dB; NATIVE5's pixels e21b9a9c / 1f065dee / 0e9e70b1.
        constexpr Ng17Case NG17_CASES[] = {
                {media::NG17_RAIN_50, 2, 0x71b4dfacac7bb47aull, 0x71b4dfacac7bb47aull},
                {media::NG17_NEON_50, 4, 0x0c5f15297b597412ull, 0x0c5f15297b597412ull},
                {media::NG17_WATER, 3, 0, 0x06c1d4c4cc06ee3bull},
        };
        constexpr int NG17_PICTURES = 17;   // 8 made between real ones
        constexpr double NG17_TOLERANCE = 0.2;   // dB the NG17 rules may lose against the NG16 rules on one case
    }

    Outcome ng17Quality(Context &c) {
        Outcome out;
        out.state = State::Passed;
        int measured = 0, different = 0;
        for (const Ng17Case &k: NG17_CASES) {
            std::string error;
            const Pictures p = loadPictures(c.path(k.file), k.start, NG17_PICTURES, *c.cancel, error);
            if (stopped(c)) {
                return skipped("stopped");
            }
            if (p.size() < 3) {
                say(c, plain(k.file) + ": " + (error.empty() ? "no pictures" : error));
                continue;
            }
            PairQuality q[2];
            for (int rules = 0; rules < 2; rules++) {   // 0: NG16's, 1: NG17's
                enhance::setNg17Rules(rules == 1);
                q[rules] = measureQuality(p, enhance::PLAYBACK_QUALITY, *c.cancel);
            }
            enhance::setNg17Rules(true);
            if (stopped(c)) {
                return skipped("stopped");
            }
            const bool same = q[0].hash == k.hashNg16 && q[1].hash == k.hashNg17;
            const bool worse = q[1].refused > q[0].refused || q[1].shownPsnr < q[0].shownPsnr - NG17_TOLERANCE;
            for (int rules = 0; rules < 2; rules++) {
                const PairQuality &r = q[rules];
                say(c, format("%s at %.0f s, NG%d rules: %d made, %d repeated (cut or uncertain); shown %.2f dB, made %.2f "
                              "dB (repeating %.2f, blending %.2f), blocks off by more than 20 levels %.2f %%, detail %.3f, "
                              "pixels %016llx %s", k.file, k.start, rules ? 17 : 16, r.made, r.refused, r.shownPsnr, r.psnr,
                              r.repeatPsnr, r.blendPsnr, 100 * r.brokenShare, r.sharpness, (unsigned long long) r.hash,
                              r.hash == (rules ? k.hashNg17 : k.hashNg16) ? "= PC" : "differ from the PC's"));
            }
            out.text += format("%s%s %+.2f dB, repeats %d -> %d%s", measured ? "; " : "", k.file,
                               q[1].shownPsnr - q[0].shownPsnr, q[0].refused, q[1].refused,
                               worse ? " WORSE" : same ? "" : " (not the PC's pixels)");
            if (worse) {
                out.state = State::Failed;
            }
            different += same ? 0 : 1;
            measured++;
        }
        if (measured == 0) {
            return missing(media::NG17_RAIN_50);
        }
        if (out.state == State::Passed && different > 0) {
            out.state = State::Warning;
        }
        return out;
    }

    Outcome gpuAutoCheck(Context &c) {
        gpu::Device *device = c.gpu ? c.gpu : gpu::systemDevice();
        if (device == nullptr) {
            return skipped("there is no graphics processor to use here");
        }
        gpu::Painter painter(*device);
        gpu::FramePool testPool;
        painter.setFramePool(c.gpu ? &testPool : &gpu::FramePool::shared());
        std::atomic<bool> stop{false};
        const gpu::consolecheck::Outcome o = gpu::consolecheck::run(painter, c.cancel ? *c.cancel : stop);
        say(c, "the check as an untested console runs it: " + gpu::consolecheck::describe(o));
        if (stopped(c)) {
            return skipped("stopped");
        }
        // the gate with that result, for a console it never opened by itself (12.50, base PS4)
        const gpugate::Console untested{"12.50", false};
        const std::string build = "native6-validation";
        const gpugate::Decision before = gpugate::decide(untested, gpugate::Record(), build, false);
        const gpugate::Record record = gpu::consolecheck::record(o, build, untested);
        const gpugate::Record back = gpugate::Record::parse(record.text());
        const gpugate::Decision after = gpugate::decide(untested, back, build, false);
        say(c, "12.50 before: " + gpugate::describe(untested, before) + "; after: " + gpugate::describe(untested, after));
        Outcome out;
        out.text = gpu::consolecheck::describe(o) + "; untested console: " + (after.open ? "open" : "closed")
                   + (after.open && !after.motion ? ", motion search on the processor" : "")
                   + (after.open && !after.restoration ? ", restoration on the processor" : "");
        const bool gateRight = !before.open && before.autoCheck && back.valid() && after.open == o.passed
                               && after.motion == (o.passed && !o.motionFailed)
                               && after.restoration == (o.passed && !o.restorationFailed) && !after.autoCheck;
        if (!gateRight) {
            out.text = "the gate did not follow the check: " + out.text;
            return out;
        }
        out.state = o.passed && !o.motionFailed && !o.restorationFailed ? State::Passed : State::Failed;
        return out;
    }

    Outcome gpuDrawing(Context &c) {
        gpu::Device *device = c.gpu ? c.gpu : gpu::systemDevice();
        if (device == nullptr) {
            return skipped("there is no graphics processor to use here");
        }
        std::string error;
        const Pictures p = loadPictures(c.path(media::FILM), 5, 6, *c.cancel, error);
        if (stopped(c)) {
            return skipped("stopped");
        }
        if (p.size() < 2) {
            return missing(media::FILM);
        }
        gpu::Painter painter(*device);
        gpu::FramePool testPool;   // NG11: a simulated device (PC tests) gets a pool of its own
        painter.setFramePool(c.gpu ? &testPool : &gpu::FramePool::shared());
        Outcome out;
        if (!painter.open(error)) {
            out.text = error;
            return out;
        }
        const int threads = std::max(1, enhance::TaskPool::shared().threads());
        const GpuSpeed s = measureGpu(p, painter, 120, threads, 4 * c.scale, *c.cancel);
        // NG11: the same drawing without copies (frames of the pool), after the comparisons above
        const InPlaceSpeed ip = s.problem.empty() && !stopped(c) ? measureInPlace(p, painter, 40, *c.cancel)
                                                                 : InPlaceSpeed();
        const bool closed = painter.close();
        auto times = [](const enhance::Timings &t) {
            return format("p50 %.2f p95 %.2f p99 %.2f worst %.2f ms (%llu)", t.percentile(0.5), t.percentile(0.95),
                          t.percentile(0.99), t.worst(), (unsigned long long) t.count());
        };
        say(c, format("%d pictures compared, every byte; last step on one thread: processor ", s.compared)
               + times(s.processor) + ", GPU with copies " + times(s.graphics));
        say(c, "GPU commands of one picture (from sending to seeing their end) " + times(s.stats.work) + ", copy in "
               + times(s.stats.upload) + ", copy out " + times(s.stats.download));
        if (s.problem.empty()) {
            say(c, "NG11 in place (no copy in or out): " + (ip.problem.empty() ? std::string() : ip.problem + "; ")
                   + format("%d pictures compared, every byte; %llu drawn into their frame, %llu sources read in "
                            "place; GPU ", ip.pictures, (unsigned long long) ip.direct,
                            (unsigned long long) ip.inPlace) + times(ip.graphics)
                   + format("; with copies p50 %.2f ms", s.graphics.percentile(0.5)));
        }
        say(c, format("pairs a second with %d threads: processor %.1f, with GPU %.1f; %llu shown, %llu left to the "
                      "processor; sources %llu copied, %llu reused; memory %s", threads, s.processorPairs,
                      s.graphicsPairs, (unsigned long long) s.stats.drawn, (unsigned long long) s.stats.busy,
                      (unsigned long long) s.stats.copied, (unsigned long long) s.stats.reused,
                      closed ? "given back" : "KEPT"));
        if (stopped(c) && s.problem.empty() && closed) {
            return skipped("stopped");
        }
        out.state = s.problem.empty() && ip.problem.empty() && closed ? State::Passed : State::Failed;
        out.text = !s.problem.empty() ? s.problem : !ip.problem.empty() ? "in place: " + ip.problem
                : !closed ? "its memory was not given back"
                : format("%d the same; %.1f -> %.1f ms a picture (in place %.1f), %.1f -> %.1f pairs/s", s.compared,
                         s.processor.percentile(0.5), s.graphics.percentile(0.5), ip.graphics.percentile(0.5),
                         s.processorPairs, s.graphicsPairs);
        return out;
    }

    Outcome gpuMotion(Context &c) {
        gpu::Device *device = c.gpu ? c.gpu : gpu::systemDevice();
        if (device == nullptr) {
            return skipped("there is no graphics processor to use here");
        }
        // the film's fast scene (NG8: where the processor's search is slowest) and the football
        std::string error, pitchError;
        const Pictures film = loadPictures(c.path(media::FILM), 30, 5, *c.cancel, error);
        const Pictures pitch = loadPictures(c.path(media::PITCH_1080), 4, 5, *c.cancel, pitchError);
        if (stopped(c)) {
            return skipped("stopped");
        }
        if (film.size() < 2) {
            return missing(media::FILM);
        }
        if (pitch.size() < 2) {
            say(c, plain(media::PITCH_1080) + ": " + (pitchError.empty() ? "no pictures" : pitchError));
        }
        gpu::Painter painter(*device);
        painter.setMotionSearch(true);
        painter.setMotionLimits(1e9, 1e9);   // measured here: the player's limits are judged below
        Outcome out;
        if (!painter.open(error)) {
            out.text = error;
            return out;
        }
        if (painter.motionStats().state != gpu::MotionState::Checking) {
            out.text = "motion search: " + painter.motionStats().reason;
            painter.close();
            return out;
        }
        if (!painter.measureClock(0.3, error)) {
            say(c, "GPU clock not measured: " + error);
        }
        const int threads = std::max(1, enhance::TaskPool::shared().threads());
        const GpuMotionSpeed s = measureGpuMotion({&film, &pitch}, painter, threads, 4 * c.scale, *c.cancel);
        const bool closed = painter.close();
        auto times = [](const enhance::Timings &t) {
            return format("p50 %.2f p95 %.2f worst %.2f ms (%llu)", t.percentile(0.5), t.percentile(0.95), t.worst(),
                          (unsigned long long) t.count());
        };
        say(c, format("%d pairs searched by both (%d with the GPU's vectors), every vector and cost the same; %d pictures "
                      "drawn from the GPU's vectors, every byte the same", s.pairs, s.fromGpu, s.pictures));
        say(c, "one pair's search alone (high quality, one thread): processor " + times(s.processorSearch) + "; GPU "
               + times(s.graphicsSearch) + ", of which the processor's own work " + times(s.graphicsWork));
        say(c, format("pairs a second with %d threads, drawing on the GPU: processor's search %.1f (processor work %.1f ms "
                      "a pair), GPU's search %.1f (processor work %.1f ms a pair, %.0f %% of pairs searched by the GPU)",
                      threads, s.processorPairs, s.processorPairWork, s.graphicsPairs, s.graphicsPairWork,
                      s.graphicsShare * 100));
        say(c, "motion search: " + gpu::motionSummary(s.stats));
        say(c, gpu::motionStages(s.stats));
        say(c, format("memory %s", closed ? "given back" : "KEPT"));
        if (stopped(c) && s.problem.empty() && closed) {
            return skipped("stopped");
        }
        if (!s.problem.empty() || !closed) {
            out.text = !s.problem.empty() ? s.problem : "its memory was not given back";
            return out;
        }
        const double cpuMs = s.processorSearch.percentile(0.5), gpuMs = s.graphicsSearch.percentile(0.5);
        const double gpuWork = s.stats.gpu.count() > 0 ? s.stats.gpu.percentile(0.5) : -1;
        out.text = format("%d pairs, %d pictures the same; search %.1f -> %.1f ms (processor's part %.1f); %.1f -> %.1f "
                          "pairs/s, processor %.1f -> %.1f ms a pair", s.pairs, s.pictures, cpuMs, gpuMs,
                          s.graphicsWork.percentile(0.5), s.processorPairs, s.graphicsPairs, s.processorPairWork,
                          s.graphicsPairWork);
        if (gpuWork >= 0) {
            out.text += format("; GPU compute %.1f ms", gpuWork);
        }
        // right, but no gain, or more of the GPU than the player gives it (Slow): a warning, the numbers tell why
        std::string why;
        if (s.graphicsPairs < s.processorPairs * 0.97) {
            why = "fewer pairs a second";
        } else if (s.graphicsPairWork > s.processorPairWork * 0.97) {
            why = "no less work for the processor";
        } else if (gpuWork > gpu::Painter::MOTION_TOO_SLOW * 1000) {
            why = "more GPU time than the player allows";
        } else if (s.stats.whole.count() > 0
                   && s.stats.whole.percentile(0.5) > gpu::Painter::MOTION_TOO_LATE * 1000) {
            // UI9: the time the player's limit is about (painter_motion.cpp: a pair's search). graphicsSearch holds
            // Selection's choice on the processor too since NATIVE5, which no limit of the player's counts
            why = "slower than the player allows";
        } else if (gpuWork < 0) {
            why = "the GPU's clock was not read";
        }
        out.state = why.empty() ? State::Passed : State::Warning;
        out.text = why.empty() ? out.text : why + ": " + out.text;
        return out;
    }

    // NG18: Picture Restoration on the graphics processor: whole pictures against the processor's twin (every byte),
    // then its cost per picture. The low-bitrate dark film (what it is for) and the clean film (little to do).
    Outcome gpuRestore(Context &c) {
        gpu::Device *device = c.gpu ? c.gpu : gpu::systemDevice();
        if (device == nullptr) {
            return skipped("there is no graphics processor to use here");
        }
        std::string error, filmError;
        const Pictures dark = loadPictures(c.path(media::NG18_DARK), 4, 4, *c.cancel, error);
        const Pictures film = loadPictures(c.path(media::FILM), 5, 2, *c.cancel, filmError);
        if (stopped(c)) {
            return skipped("stopped");
        }
        if (dark.size() < 2) {
            return missing(media::NG18_DARK);
        }
        gpu::Painter painter(*device);
        gpu::FramePool testPool;
        painter.setFramePool(c.gpu ? &testPool : &gpu::FramePool::shared());
        Outcome out;
        if (!painter.open(error)) {
            out.text = error;
            return out;
        }
        const GpuRestoreSpeed d = measureGpuRestore(dark, painter, 40, *c.cancel);
        const GpuRestoreSpeed f = d.problem.empty() && film.size() >= 2 && !stopped(c)
                                  ? measureGpuRestore(film, painter, 20, *c.cancel) : GpuRestoreSpeed();
        const bool closed = painter.close();
        auto times = [](const enhance::Timings &t) {
            return format("p50 %.2f p95 %.2f worst %.2f ms (%llu)", t.percentile(0.5), t.percentile(0.95), t.worst(),
                          (unsigned long long) t.count());
        };
        for (const GpuRestoreSpeed *s: {&d, &f}) {
            if (s->compared == 0 && s->problem.empty()) continue;
            say(c, format("%s: %d whole pictures compared, every byte; measured %s", s == &d ? "dark film 2.5 Mbit/s"
                                                                                           : "clean film",
                          s->compared, restoration::describe(s->defects, s->measured).c_str()));
            // NG18-FIX1: footage measured clean is shown as it is, with no work for the graphics processor
            say(c, "  GPU commands of one picture: weakest " + times(s->weakest) + ", strongest " + times(s->strongest)
                   + ", chosen " + (s->measured.any() ? times(s->chosen) : std::string("none (clean: no GPU work)"))
                   + "; a whole call at the strongest " + times(s->whole) + "; the processor's measurement "
                   + times(s->measure));
        }
        say(c, format("sources %llu read in place, %llu copied; memory %s", (unsigned long long) d.stats.inPlace,
                      (unsigned long long) d.stats.copied, closed ? "given back" : "KEPT"));
        if (stopped(c) && d.problem.empty() && closed) {
            return skipped("stopped");
        }
        const std::string problem = !d.problem.empty() ? "dark film: " + d.problem
                                    : !f.problem.empty() ? "clean film: " + f.problem : std::string();
        out.state = problem.empty() && closed ? State::Passed : State::Failed;
        out.text = !problem.empty() ? problem : !closed ? "its memory was not given back"
                 : format("%d pictures the same; GPU ms a picture: strongest p50 %.2f p95 %.2f, chosen p50 %.2f",
                          d.compared + f.compared, d.strongest.percentile(0.5), d.strongest.percentile(0.95),
                          d.chosen.percentile(0.5));
        return out;
    }

    Outcome standardPictures(Context &c) {
        Outcome out;
        for (const char *name: {media::FILM, media::PITCH_50}) {
            if (!fs::exists(c.path(name))) {
                return missing(name);
            }
            double fps = 0;
            const std::string problem = compare(c, name, out, fps);
            if (stopped(c)) {
                return skipped("stopped");
            }
            if (!problem.empty()) {
                out.text = problem;
                return out;
            }
            out.text += format("%s%.0f fps", out.text.empty() ? "identical; " : ", ", fps);
        }
        out.state = State::Passed;
        return out;
    }

    Outcome extendedPictures(Context &c) {
        Outcome out;
        struct File {
            const char *name;
            int references;
        };
        std::string untested;
        for (const File &f: {File{media::REFS_5, 5}, File{media::REFS_6, 6}, File{media::REFS_8, 8},
                             File{media::MBPS_40, 4}}) {
            if (!fs::exists(c.path(f.name))) {
                return missing(f.name);   // a proof with a file less is none
            }
            double fps = 0;
            const std::string problem = compare(c, f.name, out, fps);
            if (stopped(c)) {
                return skipped("stopped");
            }
            // NG19-FIX1: the decoder could only be set up at a smaller depth (direct memory): this file says nothing
            // about the asked depth. The proof then covers the files that were tested (out.references: the player
            // uses the depth only for streams with no more references than that)
            if (problem.find(NOT_AT_DEPTH) != std::string::npos) {
                untested += (untested.empty() ? "" : ", ") + plain(f.name);
                out.text += format("%s-", out.text.empty() ? "identical; fps " : " / ");
                continue;
            }
            if (!problem.empty()) {
                out.text = problem;
                return out;
            }
            out.references = std::max(out.references, f.references);
            out.text += format("%s%.0f", out.text.empty() ? "identical; fps " : " / ", fps);
        }
        if (!untested.empty()) {
            out.text += "; not tested at this depth (direct memory): " + untested;
        }
        out.state = out.references > 4 ? State::Passed : State::Unsupported;
        if (out.state == State::Unsupported) {
            out.text = "not tested: no file with more than 4 references could be set up at this depth (" + untested + ")";
        }
        return out;
    }

    double Played::targetFps() const {
        const double screen = screenHz > 0 ? screenHz : 0;
        double target = sourceFps;
        if (smooth != (int) enhance::Smooth::Off && sourceFps > 0 && sourceFps <= enhance::MAX_SMOOTH_FPS) {
            target = enhance::targetHz(enhance::clampSmooth(smooth), screen);   // NG26-FIX2: 50 or 60 FPS
        }
        return screen > 0 && target > screen ? screen : target;
    }

    Outcome judge(const Played &p) {
        Outcome o;
        const double target = p.targetFps();
        const double cadence = p.sustainedSeconds > 0 ? (double) p.sustainedSwaps / p.sustainedSeconds : 0;
        uint64_t gaps = 0;
        for (uint64_t g: p.sustainedGaps) gaps += g;
        const double oneRefresh = gaps ? (double) p.sustainedGaps[0] / (double) gaps : 0;
        // every refresh should bring a new picture: the target is the screen's own rate
        const bool everyRefresh = p.screenHz > 0 && target > 0 && std::fabs(target / p.screenHz - 1) < 0.01;
        const double pictures = target * p.positionAdvance;
        o.text = format("%.1f s, %s", p.positionAdvance, p.hardware ? "hardware" : "software");
        if (!p.hardware && !p.softwareBecause.empty()) {
            o.text += " (hardware not applicable: " + p.softwareBecause + ")";
        }
        // NG28FIX1K2: the film's own pace over the sustained part
        const bool realtimeMeasured = p.sustainedAdvance > 0 && p.sustainedClock >= MIN_REALTIME_SECONDS;
        const double realtime = realtimeMeasured ? p.sustainedAdvance / p.sustainedClock : 0;
        if (p.swapMeasured && p.sustainedSeconds > 0) {
            o.text += format(", %.2f new pictures/s of %.2f (%.1f %%)", cadence, target, target > 0 ? 100 * cadence / target : 0);
            if (everyRefresh) {
                o.text += format(", one-refresh gaps %.2f %%", 100 * oneRefresh);
            }
        }
        if (realtimeMeasured) {
            o.text += format(", media %.1f %% of real time", 100 * realtime);
        }
        o.text += format(", %lld dropped (%lld after 5 s)", p.dropped, p.sustainedDrops);
        if (p.askedSmooth) {
            o.text += format(", %llu made, %llu missed, %llu still pairs, %llu at cuts", p.created, p.missed,
                             p.stillPairs, p.cutRepeats);
            if (p.different > 0) {
                o.text += format(", %llu not made (too little in common between two pictures)", p.different);
            }
        }
        if (p.rhythmSamples > 0) {
            o.text += format(", off rhythm %.2f %%", 100.0 * (double) p.offRhythm / (double) p.rhythmSamples);
        }
        if (p.longestGapMs > 0) {
            o.text += format(", longest picture %.0f ms", p.longestGapMs);
        }
        if (p.askedGpu) {
            o.text += format(", GPU drew %llu, searched %llu of %llu pairs", p.drawnByGpu, p.searchedByGpu, p.searched);
        }
        if (p.engineStepDowns > 0) {
            o.text += format(", motion engine stepped down %llu times", p.engineStepDowns);
        }
        const unsigned long long enginePairs = p.selectionPairs + p.lightPairs + p.deadlinePairs + p.gatePairs;
        if (enginePairs > 0) {   // NATIVE5-FIX2: each pair's engine
            o.text += format(", Selection made %llu of %llu pairs (%.1f %%; NATIVE4 %llu stepped down, %llu at their "
                             "deadline, %llu by the film gate)", p.selectionPairs, enginePairs,
                             100.0 * (double) p.selectionPairs / (double) enginePairs, p.lightPairs, p.deadlinePairs,
                             p.gatePairs);
            if (p.selectProbes > 0) {   // NATIVE5-FIX3
                o.text += format(" (%llu probes, %llu late)", p.selectProbes, p.selectProbesLate);
            }
        }
        if (!p.gateWhy.empty()) {   // NATIVE5-FIX4
            o.text += format(", film gate: admitted %llu, gave way %llu (%s)", p.gateAdmissions, p.gateDemotions,
                             p.gateWhy.c_str());
        }
        if (p.askedSmooth && p.graceMisses > 0) {   // NATIVE5-FIX4: part of `missed`, judged with it
            o.text += format(", %llu of the missed in the start/seek grace", p.graceMisses);
        }
        if (p.workerLoad >= 0) {   // NATIVE5-FIX4: the cost to the others
            o.text += format(", motion workers %.0f %%", 100 * p.workerLoad);
        }
        if (p.gpuSearchP50 > 0) {
            o.text += format(", GPU search ms p50 %.1f p95 %.1f (queue p50 %.1f p95 %.1f)", p.gpuSearchP50,
                             p.gpuSearchP95, p.gpuQueueP50, p.gpuQueueP95);
        }
        if (p.lastOf3 > 0) {   // NATIVE5-FIX6
            o.text += format(", last of 3: %llu drawn, %llu late (inputs late %llu, waited %llu), margin ms p5 %.1f p50 "
                             "%.1f", p.lastOf3, p.lastOf3Late, p.lastOf3InputsLate, p.lastOf3Waited, p.lastOf3MarginP5,
                             p.lastOf3MarginP50);
        }
        if (p.missedLastOf3 + p.missedOther > 0) {
            o.text += format(", first missed at the last of 3 %llu, elsewhere %llu", p.missedLastOf3, p.missedOther);
        }
        if (p.pairP50 > 0) {
            o.text += format(", a pair ms p50 %.0f p95 %.0f (%.0f begun while the GPU drew)", p.pairP50, p.pairP95, p.aheadP50);
        }
        if (p.readyPairs >= 0) {
            o.text += format(", ready pairs %.1f", p.readyPairs);
        }
        if (p.drawFirst) {   // NATIVE5-FIX6's candidate (rejected): only an engineering step runs it
            o.text += format(", drawing first (search waited %llu, restoration %llu times)", p.searchGaveWay,
                             p.restoreGaveWay);
        }
        if (p.fix5Lookahead) {   // NATIVE6 A/B
            o.text += ", NATIVE5-FIX5's room and frame pool";
        }
        if (p.gpuDrawMsPerS >= 0 || p.gpuSearchMsPerS >= 0 || p.gpuRestoreMsPerS >= 0) {   // NATIVE5-FIX5
            const double draw = std::max(0.0, p.gpuDrawMsPerS), search = std::max(0.0, p.gpuSearchMsPerS),
                         restore = std::max(0.0, p.gpuRestoreMsPerS);
            o.text += format(", GPU busy %.0f %% by its own clock (drawing %.0f, search %.0f, restoration %.0f ms a second)",
                             (draw + search + restore) / 10, draw, search, restore);
        }
        if (p.motionYields > 0) {   // NATIVE5-FIX3
            o.text += format(", smoothing gave way %llu times (larger than 1080p)", p.motionYields);
        }
        if (p.largeFellBack) {   // NATIVE5-FIX4: why
            o.text += format(", back to Original for the rest of the video (missed %llu, mpv drops %llu, slower than "
                             "real time %llu)", p.yieldsMissed, p.yieldsDrops, p.yieldsSlow);
        } else if (p.largeOriginal) {
            o.text += ", larger than 1080p: Original (motion smoothing for 4K off)";
        }
        if (p.decoderSkips) {
            o.text += ", frame dropping decoder+vo";
        }
        if (p.autoSourceLeft) {
            o.text += format(", restoration Auto: source left as it is (%llu restored)", p.restored);
        } else if (p.autoRestore) {
            o.text += format(", restoration Auto (gave way %llu times)", p.restoreYields);
        }
        if (p.askedRestore) {
            o.text += format(", restored %llu of %llu", p.restored, p.restored + p.unrestored + p.clean);
            if (p.clean > 0) {
                o.text += format(" (%llu clean: nothing to restore)", p.clean);
            }
            if (p.restoreP50 > 0) {
                o.text += format(", restoration ms p50 %.1f p95 %.1f", p.restoreP50, p.restoreP95);
            }
        }
        std::string why;
        if (!p.started || p.rendered == 0) {
            why = "it did not start";
        } else if (std::min(p.seconds, p.positionAdvance) < p.wanted * 0.8) {
            why = "the media clock advanced too little";
        } else if (p.hardwareRequired && !p.hardware) {
            why = "the session fell back to software decoding";
        } else if (p.audioRequired && !p.audioPlaying) {
            why = "audio output or the audio clock was not observed";
        } else if ((p.askedSmooth || p.askedRestore) && !p.running) {
            why = "the processing did not run";
        } else if (p.askedSmooth && !p.idle.empty()) {
            why = "the smoothing did not run (" + p.idle + ")";
        } else if (p.askedSmooth && p.created == 0) {
            why = "no pictures were made";
        } else if (p.sourceFps <= 0 || target <= 0) {
            why = "the video's rate is not known, so its cadence cannot be judged";
        } else if (realtimeMeasured && realtime < MIN_REALTIME) {
            why = "the film played slower than real time";
        } else if (p.swapMeasured && p.sustainedSeconds > 0 && cadence < target * MIN_CADENCE) {
            why = "too few new pictures reached the screen";
        } else if (p.swapMeasured && everyRefresh && gaps > 0 && oneRefresh < MIN_ONE_REFRESH) {
            why = "pictures were repeated on the screen";
        } else if ((double) p.dropped > pictures * MAX_DROPPED
                   || (double) p.sustainedDrops > std::max(1.0, target * p.sustainedSeconds * MAX_SUSTAINED_DROPS)) {
            why = "too many dropped pictures";
        } else if (p.askedSmooth && (double) p.missed > std::max(1.0, (double) p.created * MAX_MISSED)) {
            why = "the smoothing missed pictures (a source picture shown instead)";
        } else if (p.askedSmooth && (double) p.different > std::max(1.0, (double) p.created * MAX_DIFFERENT)) {
            why = "the smoothing gave up on too many pictures (too little in common)";
        } else if (p.rhythmSamples > 0 && (double) p.offRhythm > (double) p.rhythmSamples * MAX_OFF_RHYTHM) {
            why = "pictures were shown off their rhythm";
        } else if (p.longestGapMs > FREEZE_MS) {
            why = format("the picture froze for %.0f ms", p.longestGapMs);
        } else if (p.avOver80 > MAX_AV_OVER_80) {
            why = format("sound and picture drifted apart (%u samples over 80 ms)", p.avOver80);
        } else if (p.askedGpu && !p.gpuProblem.empty()) {
            why = "GPU drawing stopped (" + p.gpuProblem + ")";
        } else if (p.askedGpu && p.drawnByGpu < p.created * MIN_GPU_SHARE) {
            why = "the GPU drew too few of the pictures";
        } else if (p.askedGpuMotion && !p.gpuMotionProblem.empty()) {
            why = "GPU motion search stopped (" + p.gpuMotionProblem + ")";
        } else if (p.askedGpuMotion && p.searchedByGpu < p.searched * MIN_GPU_SHARE) {
            why = "the GPU searched too few of the pairs";
        } else if (p.askedRestore && !p.restoreProblem.empty()) {
            why = "picture restoration stopped (" + p.restoreProblem + ")";
        } else if (p.askedRestore && p.restored + p.clean == 0) {
            why = "no picture was restored";
        } else if (p.askedRestore && p.unrestored > 0) {
            why = format("%llu pictures were shown without restoration", p.unrestored);   // every one, or none
        } else if (p.askedSmooth && p.motionYields > 0) {
            // NATIVE5-FIX3: even NATIVE4's engine missed pictures of this large source, so it played at its own rate
            why = format("motion smoothing gave way %llu times", p.motionYields);
        } else if (p.askedSmooth && p.engineStepDowns > 0) {
            // NATIVE5-FIX1: the lighter engine kept the pictures on time, but Selection did not keep up
            why = format("the motion engine stepped down %llu times", p.engineStepDowns);
        } else if (p.askedSmooth && (double) p.deadlinePairs > (double) enginePairs * MAX_DEADLINE_PAIRS) {
            // NATIVE5-FIX2: NATIVE4 made more than a few of the pairs because Selection would have been late
            why = format("Selection was too late for %llu of %llu pairs", p.deadlinePairs, enginePairs);
        } else if (p.askedRestore && p.restoreYields > 0) {
            why = format("restoration (Auto) gave way %llu times", p.restoreYields);   // NATIVE5: pictures went without
        } else if (p.autoSourceLeft && p.restored > 0) {
            why = "restoration (Auto) restored a source it leaves as it is";
        }
        o.state = why.empty() ? State::Passed : State::Failed;
        o.text = why.empty() ? o.text : why + ": " + o.text;
        return o;
    }

    Outcome softwareSpeed(Context &c) {
        Outcome out;
        unsigned passed = 0, failed = 0, missingFiles = 0;
        for (const char *name: {media::FILM, media::MBPS_40, media::HEVC_8, media::HEVC_10, media::VP9}) {
            if (!fs::exists(c.path(name))) {
                say(c, plain("missing: ") + name);
                ++missingFiles;
                continue;
            }
            DecodeRequest r;
            r.path = c.path(name);
            r.threads = SOFTWARE_THREADS;
            r.maxSeconds = 8 * c.scale;
            const DecodeResult d = decode(r, *c.cancel);
            if (stopped(c)) {
                return skipped("stopped");
            }
            say(c, format("software, %s: %s%s", name, d.ok() ? d.text().c_str() : d.error.c_str(),
                          d.ok() && d.sourceFps > 0 ? format(" (%.1f x real time)", d.fps() / d.sourceFps).c_str() : ""));
            if (d.ok()) {
                ++passed;
                out.text += format("%s%s %.1fx", out.text.empty() ? "" : ", ", d.codec.c_str(),
                                   d.sourceFps > 0 ? d.fps() / d.sourceFps : 0);
            } else {
                ++failed;
            }
        }
        out.state = failed ? State::Failed : missingFiles ? State::Skipped : State::Passed;
        out.text = format("%u decoded, %u failed, %u missing%s%s", passed, failed, missingFiles,
                          out.text.empty() ? "" : "; ", out.text.c_str());
        return out;
    }

    // 4K candidate: what the console's software decoder sustains on 4K (6 threads, decoding only: nothing shown, no
    // colour conversion), as pictures a second and as a multiple of the file's own rate. Below 1.0x the file cannot
    // play without drops whatever the player does; just above it, anything else running (the colour conversion, the
    // sound, the screen) decides. Judged on decoding without errors only: the numbers are the evidence.
    Outcome software4k(Context &c) {
        Outcome out;
        unsigned passed = 0, failed = 0, missingFiles = 0;
        // NATIVE5-FIX4: and the real web 4K film (NATIVE5-FIX3's play-4k-film: 51.8 % of real time Original): its decoding
        // alone, as the others (optional: its folder may not be on the stick)
        for (const char *name: {media::K4_1600P, media::K4_2160P24, media::K4_DCI, media::K4_HLG_50, media::K4_H264,
                                media::FILM_4K}) {
            const bool film = std::string(name) == media::FILM_4K;
            if (!fs::exists(c.path(name))) {
                say(c, plain(film ? "missing (optional, the real film): " : "missing: ") + name);
                missingFiles += film ? 0 : 1;
                continue;
            }
            DecodeRequest r;
            r.path = c.path(name);
            r.threads = SOFTWARE_THREADS;
            r.maxSeconds = 12 * c.scale;
            const DecodeResult d = decode(r, *c.cancel);
            if (stopped(c)) {
                return skipped("stopped");
            }
            const double x = d.ok() && d.sourceFps > 0 ? d.fps() / d.sourceFps : 0;
            say(c, format("software 4K, %s: %s%s", name, d.ok() ? d.text().c_str() : d.error.c_str(),
                          x > 0 ? format(" (%.2f x real time)", x).c_str() : ""));
            if (d.ok()) {
                ++passed;
                out.text += format("%s%s%dx%d %s %.1f fps %.2fx", out.text.empty() ? "" : ", ", film ? "real film " : "",
                                   d.width, d.height, d.codec.c_str(), d.fps(), x);
                if (film && x < 1) {
                    // NATIVE5-FIX5: the FIX4 console run decoded it at 0.80x (no player can then show every picture):
                    // how much the loop filter (deblocking, SAO) costs, measured only (never used for playback here)
                    DecodeRequest fast = r;
                    fast.skipLoopFilter = SKIP_LOOP_FILTER_ALL;
                    const DecodeResult f = decode(fast, *c.cancel);
                    if (stopped(c)) {
                        return skipped("stopped");
                    }
                    const double fx = f.ok() && f.sourceFps > 0 ? f.fps() / f.sourceFps : 0;
                    say(c, format("software 4K, %s without the loop filter (measurement only): %s%s", name,
                                  f.ok() ? f.text().c_str() : f.error.c_str(),
                                  fx > 0 ? format(" (%.2f x real time)", fx).c_str() : ""));
                    if (f.ok()) {
                        out.text += format(" (without the loop filter %.1f fps %.2fx)", f.fps(), fx);
                    }
                }
            } else {
                ++failed;
            }
        }
        out.state = failed ? State::Failed : passed == 0 ? State::Skipped : State::Passed;
        out.text = format("%u decoded, %u failed, %u missing%s%s", passed, failed, missingFiles,
                          out.text.empty() ? "" : "; ", out.text.c_str());
        return out;
    }
}
