// The steps of the console test that need no screen: what is measured on which files, and what counts as passed.
// (The steps that play videos are in screens/console_test_screen.cpp.)

#ifndef PS4IPTV_PLAYER_BENCH_SUITE_H
#define PS4IPTV_PLAYER_BENCH_SUITE_H

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "../../app/console_test.h"
#include "decode_bench.h"

namespace gpu {
    class Device;
}

namespace bench {

    // The test's videos, a folder on a USB drive. Names without spaces: they are also used in results.
    namespace media {
        constexpr const char *FOLDER = "validation-media-ng7";      // tests/v7-ng7/make_media.py, MANIFEST.json
        constexpr const char *FILM = "film-1080p24.mkv";             // standard: up to 4 references; NG7: no sound hole
        constexpr const char *FILM_23976 = "film-1080p23976.mp4";    // 23.976 -> 59.94 is 2.5 pictures per picture
        constexpr const char *MOTION_2997 = "motion-720p2997.mp4";
        constexpr const char *AV_HOLE = "av-hole-1080p24.mkv";       // 263 ms without sound at 15.84 s
        constexpr const char *PITCH_1080 = "pitch-1080p25.mkv";
        constexpr const char *PITCH_720 = "pitch-720p25.mkv";
        constexpr const char *MOTION_720_30 = "motion-720p30.mp4";
        constexpr const char *PITCH_50 = "pitch-1080p50.mkv";
        constexpr const char *PITCH_30 = "pitch-1080p30.mkv";
        constexpr const char *REFS_5 = "film-818p-5refs.mkv";        // extended
        constexpr const char *REFS_6 = "film-720p-6refs.mkv";
        constexpr const char *REFS_8 = "film-1080p-8refs.mkv";
        constexpr const char *MBPS_40 = "detail-1080p-40mbps-L50.mkv";
        constexpr const char *HEVC_8 = "film-1080p-hevc-8bit.mkv";
        constexpr const char *HEVC_10 = "film-1080p-hevc-10bit.mkv";
        constexpr const char *VP9 = "film-1080p-vp9.webm";
        constexpr const char *HIGH10 = "motion-1080p-h264-high10.mkv";
        constexpr const char *HLS = "ng3f-hls/master.m3u8";
        constexpr const char *PCM_51 = "audio-5.1-pcm.mkv";
        // NG15 (tests/v7-ng15/make_reference_media.sh): the same rendered pictures natively at 59.94 and every second
        // one at 29.97
        constexpr const char *REF_60 = "motion-1080p5994.mkv";
        constexpr const char *REF_30 = "motion-1080p2997-from60.mkv";
        // NG17 (tests/v7-ng17/make_media.sh): what the NG17 rules are for. Rain over a fast pan (synthetic rain on
        // Xiph park_joy), coloured lights flickering at night (synthetic on the football), whitewater (Xiph red_kayak:
        // every pair looked like a cut), muzzle flashes (Tears of Steel, with real cuts). The 50 fps ones have the
        // real pictures between the 25 fps ones (ng17-quality).
        constexpr const char *NG17_RAIN_50 = "ng17-rain-720p50.mkv";
        constexpr const char *NG17_RAIN = "ng17-rain-720p25.mkv";
        constexpr const char *NG17_NEON_50 = "ng17-neon-1080p50.mkv";
        constexpr const char *NG17_NEON = "ng17-neon-1080p25.mkv";
        constexpr const char *NG17_WATER = "ng17-water-1080p2997.mkv";
        constexpr const char *NG17_FLASHES = "ng17-flashes-720p24.mkv";
        // NG18 (tests/v7-ng18/make_media.sh): Picture Restoration. Elephants Dream's uncompressed 1080p master,
        // encoded as an IPTV channel is (constant 2.5 Mbit/s): banding in the dark, blocks, colour blotches
        constexpr const char *NG18_DARK = "ng18-dark-1080p24.mkv";
        // NG18-FIX1 (tests/v7-ng18fix1/make_media.sh): NG17's real water at a starved channel's 4 Mbit/s, 30 s:
        // demanding motion that restoration works on at its strongest (with the colour blotch stage)
        constexpr const char *NG18FIX1_WATER = "ng18fix1-water-iptv-1080p2997.mkv";
        // 4K candidate: NG28's 4K files (tests/v7-ng28 media, 20 Mbit/s HEVC Main 10 and 40 Mbit/s H.264), in the
        // folder's ng28-4k/ subfolder. Not in the size list (media_files.inc): without them the 4K steps are skipped.
        constexpr const char *K4_2160P24 = "ng28-4k/ng28-4k-sdr-hevc10-3840x2160-24.mkv";
        constexpr const char *K4_1600P = "ng28-4k/ng28-4k-hdr10-hevc10-3840x1600-23.976.mkv";
        constexpr const char *K4_DCI = "ng28-4k/ng28-dci-hdr10-hevc10-4096x2160-24.mkv";
        constexpr const char *K4_HLG_50 = "ng28-4k/ng28-4k-hlg-hevc10-3840x2160-50.mkv";
        constexpr const char *K4_H264 = "ng28-4k/ng28-4k-sdr-h264-3840x2160-24-40mbit.mkv";
        // NATIVE5-FIX1 (tests/v7-native5fix1/make_media.sh): real footage at 60 pictures a second cut together (fast
        // camera, action, complex motion, a cut every second for a while), as every second picture at 30 fps (each made
        // picture of 30 -> 60 FPS sits on a real one the PC keeps) and cropped to 1920x800 at 23.976. In the folder's
        // native5fix1/ subfolder, not in the size list: without them the motion-real steps are skipped.
        constexpr const char *MOTION_REAL = "native5fix1/n5f1-motion-1080p30.mkv";
        constexpr const char *MOTION_REAL_800 = "native5fix1/n5f1-motion-800p24.mkv";
        // UI5 (tests/v7-film): real film scenes as a 23.976 film and real action as 29.97, each with its table (the same
        // name, .v7film: bench/film_table.h) of what every pair looks like with either motion engine. In the folder's
        // film/ subfolder, not in the size list: without them the film steps are skipped.
        constexpr const char *REEL_FILM = "film/film24-1080p.mkv";
        constexpr const char *REEL_ACTION = "film/action30-1080p.mkv";
        // UI7 (tests/v7-film/make_in_stream.sh): the film reel in faster streams, its missing pictures repeated
        constexpr const char *FILM_IN_25 = "film/film24in25-1080p.mkv";
        constexpr const char *FILM_IN_30 = "film/film24in30-1080p.mkv";
        constexpr const char *FILM_IN_50 = "film/film24in50-1080p.mkv";
        // NATIVE5-FIX3 (tests/v7-native5fix3/make_media.sh), in the folder's native5fix3/ subfolder, not in the size list
        // (skipped without them): real footage as a 4K film is sold on the web (3840x1600 HEVC Main 10 at 23.976, about
        // 18 Mbit/s, Dolby Digital Plus 5.1, SubRip; the owner's FIX2 run lost pictures on such a film with 60 FPS), and
        // Dolby's own Dolby Digital Plus with Atmos (JOC) test files, unchanged (FFmpeg plays their 5.1 bed only)
        constexpr const char *FILM_4K = "native5fix3/n5f3-4k-film-1600p24.mkv";
        constexpr const char *ATMOS_SYNC = "native5fix3/dolby/AVSync_1280x720p_25fps_h264_6ch_640kbps_ddp_joc.mp4";
        constexpr const char *ATMOS_VOICES = "native5fix3/dolby/ChID_voices_1280x720p_25fps_h264_6ch_640kbps_ddp_joc.mp4";
    }

    struct Context {
        std::string dir;                                        // with a trailing slash
        std::string hardware = "h264_ps4";                      // FFmpeg's name of the decoder under test
        const std::atomic<bool> *cancel = nullptr;
        std::function<void(const std::string &)> line;          // each result, for the log and the results file
        std::map<std::string, DecodeResult> reference;          // the software decoder's pictures, kept between steps
        // Called after every decode with the decoder under test: "" when it really worked as asked for (mode, depth).
        // It may have used a smaller depth because memory was short; that would prove nothing about the asked one.
        std::function<std::string()> used;
        double scale = 1;                                       // of the measuring times (tests)
        gpu::Device *gpu = nullptr;                             // instead of the system's (tests)

        std::string path(const char *name) const { return dir + name; }
    };

    // NG19-FIX1: what Context::used says when the decoder could only be set up at a smaller depth than asked
    constexpr const char *NOT_AT_DEPTH = ": only depth ";

    struct Outcome {
        consoletest::State state = consoletest::State::Failed;
        std::string text;                                       // one line
        int pictures = 0, references = 0;                       // extendedPictures(): compared, and the most references
    };

    // the speed of the motion smoothing at every quality, and with 1 to 7 threads
    Outcome motionSpeed(Context &c);

    Outcome gpuRestore(Context &c);   // NG18 Picture Restoration: the GPU against the processor's twin, its cost

    // NG8: the motion pictures against the real ones between their sources (the film at full quality): the same pixels
    // as on the PC (hash), and no less quality, no block grid (tests/v7-ng8/RESULTS.md)
    Outcome motionQuality(Context &c);

    // NG15: the pictures made from the 29.97 version against the native 59.94 pictures between them (the same rendered
    // scene): PSNR against repeating the nearer picture, break-ups and ghosts (blocks far off), softness (flicker
    // between sharp real and soft made pictures), and the caption that never moves. The same pixels as on the PC.
    Outcome reference60(Context &c);

    // NG17: the same pictures made with the NG16 rules and with the NG17 rules (enhance::setNg17Rules), against the
    // real pictures between them: rain, flickering lights, whitewater. Substitutes (a cut seen, or too uncertain) count
    // as the repeated source picture a viewer sees. The same pixels as on the PC (both hashes).
    Outcome ng17Quality(Context &c);

    // the standard mode: the same pictures as the software decoder, and its speed
    Outcome standardPictures(Context &c);

    // the extended mode as it is set up now (one depth): the same pictures for 5, 6 and 8 references and level 5.0,
    // and its speed. Every file must be there and every picture right.
    Outcome extendedPictures(Context &c);

    // Drawing on the graphics processor while the app's own drawing goes on: the same pictures as the processor's, and
    // the speed of both. Skipped where there is none.
    Outcome gpuDrawing(Context &c);

    // NATIVE6 (engineering): the automatic graphics processor check (gpu/console_check.h) exactly as an untested console
    // runs it, forced on this one: its own painter, every part compared; then the gate's decision for a made-up
    // untested console (system software 12.50) with that result: open, each part as the check found it. Passed only
    // when every part passed. Proves the check on real hardware; not the console of a viewer
    Outcome gpuAutoCheck(Context &c);

    // NG9: the motion search on the graphics processor: every vector, cost and picture the same as the processor's on
    // the film and football at 1080p, then its speed alone and with all threads (both drawing on the GPU), and where
    // its time goes (the GPU's clock). Skipped where there is none.
    Outcome gpuMotion(Context &c);

    // What a playback step saw, and what counts as passed (NG15): what reached the screen, not what was asked for.
    // From the sixth second on ("sustained"): new pictures a second against the cadence the screen should get, the
    // share of them that followed the one before after exactly one refresh where every refresh should bring a new one
    // (a repeat shows as two), mpv's drops, pictures the smoothing could not make in time (a source picture shown
    // instead, outside scene cuts), and pictures shown off their timestamps' rhythm. Pairs whose two source pictures
    // are identical (still scenes, animation drawn on twos) are counted apart: showing them again is right.
    struct Played {
        bool started = false;
        double seconds = 0, wanted = 0;        // played, and meant to be played
        double positionAdvance = 0;           // media clock, independent of elapsed host time
        double sourceFps = 0;                  // 0 = not known
        double screenHz = 0;                   // 0 = not known
        int smooth = 0;                        // enhance::Smooth asked for
        uint64_t rendered = 0, swapped = 0;   // successful render calls and distinct swaps
        bool swapMeasured = false;
        long long dropped = 0;                 // by mpv and by the decoder
        // sustained: after the first 5 s
        double sustainedSeconds = 0;
        uint64_t sustainedSwaps = 0, sustainedGaps[4] = {}, rhythmSamples = 0, offRhythm = 0;
        long long sustainedDrops = 0;
        // NG28FIX1K2: the media clock over the sustained part (0 = not measured). With smoothing the screen gets its
        // 50 / 60 pictures a second whatever the film's own pace, so the cadence alone never shows a film that plays
        // slower than real time (the owner's NG28FIX1K run: 0.82-0.93 with smoothing)
        double sustainedAdvance = 0;
        double sustainedClock = 0;             // ... over this much real time (both positions' arrival)
        double longestGapMs = 0;               // between two new pictures at the swaps, 0 = not measured
        bool hardware = false, hardwareRequired = false;
        // NG19-FIX1: why the hardware decoder does not apply to this stream (not H.264, a profile, interlaced coding
        // ...): software decoding is then expected, reported, and not a failure; hardwareRequired is false
        std::string softwareBecause;
        bool audioRequired = false, audioPlaying = false;
        unsigned avOver80 = 0;                 // A/V samples over 80 ms
        bool askedSmooth = false;
        bool askedRestore = false;             // NG18 Picture Restoration: every source picture must be restored
        bool running = false;                  // V7's filter was in the chain at the end
        std::string idle;                      // why the smoothing did nothing ("" = it ran)
        unsigned long long restored = 0, unrestored = 0;   // NG18: source pictures restored / shown without it
        unsigned long long clean = 0;   // NG18-FIX1: ... measured clean: shown as decoded, no GPU work (as asked)
        double restoreP50 = 0, restoreP95 = 0;   // NG18-FIX1: ms a restored picture took (the feeder's wait)
        std::string restoreProblem;            // why the graphics processor stopped restoring ("" = it did not)
        // NATIVE5 Picture Restoration Auto: asked; the source is one it leaves as it is (then askedRestore is false
        // and nothing may be restored); the times it gave way (with askedRestore a failure: a picture went without)
        bool autoRestore = false, autoSourceLeft = false;
        unsigned long long restoreYields = 0;
        // NATIVE5-FIX1: the motion engine (Selection) stepped down to NATIVE4's this many times (with askedSmooth a
        // failure, as NATIVE5's guard turning the smoothing off was: Selection did not keep up)
        unsigned long long engineStepDowns = 0;
        // NATIVE5-FIX2: pairs by their engine (enhance::Stats): Selection, NATIVE4 while stepped down, NATIVE4 for a
        // pair Selection would have finished after its time (more than MAX_DEADLINE_PAIRS of them: a failure)
        unsigned long long selectionPairs = 0, lightPairs = 0, deadlinePairs = 0;
        // NATIVE5-FIX3: Selection's probes (and those late), and how often a larger-than-1080p source's smoothing gave
        // way (any: a failure, the step did not get its made pictures)
        unsigned long long selectProbes = 0, selectProbesLate = 0, motionYields = 0;
        // NATIVE5-FIX4: the film engine's gate (enhance::SelectGate): pairs NATIVE4 made by it, its admissions and
        // demotions, and its last reason; what was missed in the grace after a start or a seek (part of `missed`, judged
        // with it); a source larger than 1080p played Original (not allowed, or fell back: why, by count)
        unsigned long long gatePairs = 0, gateAdmissions = 0, gateDemotions = 0, graceMisses = 0;
        std::string gateWhy;
        bool largeOriginal = false, largeFellBack = false, decoderSkips = false;
        unsigned long long yieldsMissed = 0, yieldsDrops = 0, yieldsSlow = 0;
        // NATIVE5-FIX4: the cost to the others (NATIVE5-FIX3's console run): the motion workers' load (0-1), and the
        // graphics processor's motion search a pair, all of it and its queue (ms p50 / p95; 0 = none searched there)
        double workerLoad = -1, gpuSearchP50 = 0, gpuSearchP95 = 0, gpuQueueP50 = 0, gpuQueueP95 = 0;
        // NATIVE5-FIX5: the graphics processor's work by its own clock, ms a second of the step: drawing (with the choice
        // in its submissions), the motion search, the restoration (< 0: not measured). Their sum over 1000 is how busy
        // the processing kept it; V7's compositor draws beside it (about 1.2 ms a refresh at 1080p)
        double gpuDrawMsPerS = -1, gpuSearchMsPerS = -1, gpuRestoreMsPerS = -1;
        // NATIVE5-FIX6: the last made picture of film pairs with three (enhance::Stats::lastOf3): drawn, late, of those
        // with late inputs / that waited; its margin to its time p5 (ms, those in time); the misses' first picture at the
        // last of 3 / elsewhere; the pairs ready when one was taken (Stats::finished, < 0: not known); the search chunks
        // and restoration slices that waited for pictures (drawing first; gpu::setDrawFirst)
        unsigned long long lastOf3 = 0, lastOf3Late = 0, lastOf3InputsLate = 0, lastOf3Waited = 0;
        double lastOf3MarginP5 = 0, lastOf3MarginP50 = 0;
        unsigned long long missedLastOf3 = 0, missedOther = 0;
        double pairP50 = 0, pairP95 = 0, aheadP50 = 0;      // UI4A: a pair's ms, and of them begun while the GPU drew
        double readyPairs = -1;
        unsigned long long searchGaveWay = 0, restoreGaveWay = 0;
        bool drawFirst = false;   // NATIVE6: rejected on the console (NATIVE5-FIX6 run), engineering only
        // NATIVE6 A/B: the step ran with NATIVE5-FIX5's room for restored films and its 24-slot frame pool
        bool fix5Lookahead = false;
        unsigned long long created = 0, missed = 0, stillPairs = 0, cutRepeats = 0;
        // UI3B: source pictures shown inside a scene because the engine found too little in common between two pictures
        // (a muzzle flash; enhance::Stats::differentSubstitutes). Until UI3A they were in `missed`, though every one was in
        // time: 10 in each of ng17-flashes' five console runs. Their own limit: MAX_DIFFERENT
        unsigned long long different = 0;
        bool askedGpu = false;                 // the smoothing needs the graphics processor (above 720p)
        unsigned long long drawnByGpu = 0;     // of `created`
        std::string gpuProblem;                // why it was not used (any more)
        bool askedGpuMotion = false;           // the GPU searched motion as well
        unsigned long long searched = 0, searchedByGpu = 0;   // pairs
        std::string gpuMotionProblem;          // why it was not used (any more)

        // the new pictures a second the screen should get
        double targetFps() const;
    };

    constexpr double MAX_DROPPED = 0.01;       // of the pictures, over the whole step (its start included)
    constexpr double MIN_CADENCE = 0.985;      // sustained new pictures a second, of the target
    constexpr double MIN_ONE_REFRESH = 0.985;  // sustained share of one-refresh gaps where every refresh is new
    constexpr double MAX_SUSTAINED_DROPS = 0.002, MAX_MISSED = 0.005, MAX_OFF_RHYTHM = 0.01;
    constexpr double MAX_DIFFERENT = 0.02;     // UI3B: of the made pictures: more is an engine that gives up too easily
    constexpr double FREEZE_MS = 250;          // a picture that stays this long is a freeze, however many came in all
    constexpr double MIN_GPU_SHARE = 0.9;      // of the made pictures and searched pairs, where the GPU is needed
    constexpr unsigned MAX_AV_OVER_80 = 2;
    constexpr double MAX_DEADLINE_PAIRS = 0.05;   // NATIVE5-FIX2: of the pairs, made by NATIVE4 as Selection was late
    constexpr double MIN_REALTIME = 0.98;      // NG28FIX1K2: sustained media seconds a second (the cadence's margin)
    constexpr double MIN_REALTIME_SECONDS = 5; // ... judged over at least this much (a picture at each end: < 1 %)

    Outcome judge(const Played &p);

    // what the processor can decode in real time (there is no other decoder for HEVC, VP9 and 10 bits)
    Outcome softwareSpeed(Context &c);
    // 4K candidate: the software decoder's speed on the 4K files (no picture shown), against each file's own rate
    Outcome software4k(Context &c);
}

#endif // PS4IPTV_PLAYER_BENCH_SUITE_H
