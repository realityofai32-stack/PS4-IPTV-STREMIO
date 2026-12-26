// What the video processing does with each picture.
//
//   Settings   what the user asked for (Original = nothing: mpv's filter chain is empty then)
//   Control    shared between the app (settings, dropped frames, statistics) and the filter (session.h). It lives as
//              long as the app: mpv creates the filter again after every seek.
//   instants() when pictures are shown between two source pictures
//
// NG15: one fixed configuration. Motion smoothing always runs at PLAYBACK_QUALITY and at the cadence asked for: it never
// steps down to a cheaper quality or a lower rate (NG5-NG13's ladder is gone). What it could not make in time is
// counted (Stats: substitutes, live misses, mpv's waits and drops) and reported, never hidden. Above 720p it needs the
// graphics processor (NG13-FIX3 / NG14-FIX3 console runs: the processor alone cannot keep 1080p film at the screen's
// rate); without it the video plays at its own cadence and says why (Idle::NeedsGpu).
//
// Motion smoothing counts as generated only what PairMotion::render() made. Everything else is a repeat.

#ifndef PS4IPTV_PLAYER_ENHANCE_PIPELINE_H
#define PS4IPTV_PLAYER_ENHANCE_PIPELINE_H

#include "select_budget.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

#include "motion.h"
#include "restoration.h"

namespace enhance {

    // NG26-FIX2: the user's interpolation target, in the order the settings show it. NG15-NG26's third choice, Match
    // Screen (the measured refresh rate), is gone: the PS4 sends 59.94 Hz to the TV whatever the panel can show (a
    // 100/120/144 Hz TV or monitor does not raise it), so it always equalled 60 FPS, and V7 never asks for another
    // output rate. Saved Match Screen choices became 60 FPS (storage/settings_store.cpp).
    enum class Smooth {
        Off,       // the source's own cadence
        Fixed50,   // 50 pictures a second: twice PAL's 25, the even cadence of 25 fps TV and film
        Fixed60    // 60 pictures a second, on the console's own output timing (59.94 Hz: 60000/1001)
    };

    constexpr double FIXED_60_HZ = 60000.0 / 1001.0;
    constexpr double FIXED_50_HZ = 50.0;

    // NG26-FIX2: the rate a target makes pictures at, on a screen measured at screenHz (0 = not known yet):
    //   60 FPS: 60000/1001, the console's own "60 Hz" output timing (59.94 Hz; RefreshMeter reads every 60 Hz output
    //           as that, and NG15's 60 FPS and Match Screen both used it on the console);
    //   50 FPS: 50 (shown on a 59.94 Hz output for one or two refreshes each: its cadence, not a fault);
    //   never more than a known output shows (a 50 Hz output gets 50 for 60 FPS): pictures nobody sees are not made.
    // Off: 0. Sources above MAX_SMOOTH_FPS are never smoothed whatever the target (they keep their own rate).
    double targetHz(Smooth mode, double screenHz);

    // NG15: the one quality of motion smoothing. High: the console keeps it at 0 drops on 1080p film at 59.94 with the
    // graphics processor (NG13-FIX3 play-gpu-screen, play-gpu-live); Low saves 0.05 dB of nothing visible.
    constexpr Quality PLAYBACK_QUALITY = Quality::High;

    // NG15: largest picture smoothed without the graphics processor (720p: play-live-720 kept 0 drops at full quality
    // on the processor alone; 1080p film did not, at any quality).
    constexpr long MAX_PROCESSOR_PIXELS = 1280L * 720L;

    struct Settings {
        bool restore = false;   // NG18 Picture Restoration
        // NATIVE5: "Always": restored whatever the source (NATIVE4's On). Otherwise (Auto) a source restoration does
        // not suit is left alone (larger than 1080p, more than 8 bits, HDR: restorable()), and restoration gives way
        // first when the console cannot keep up (Control::active)
        bool restoreAlways = false;
        Smooth smooth = Smooth::Off;
        bool live = false;
        // Not a user's choice since NG18 (Picture Sports is gone): the broadcast rule of motion reconstruction for a
        // stream that is not live (live streams always have it). Only Validation steps NG7-NG17 played with Sports.
        bool sports = false;

        bool any() const { return restore || smooth != Smooth::Off; }
    };

    // NATIVE5: a source Picture Restoration Auto works on: at most 1920x1088, 8 bits, SDR. Larger, deeper and HDR
    // pictures are high-quality masters (4K, HDR streams): restoring them would first make them smaller and 8-bit, and
    // its measurements are tuned to SDR's curve
    inline bool restorable(int width, int height, int bits, bool hdr) {
        return width > 0 && height > 0 && width <= 1920 && height <= 1088 && bits <= 8 && !hdr;
    }

    // NG18: what restores a picture (the GPU painter). Only the feeder thread calls restore().
    struct RestoreJob {
        Image from, out;                 // the decoded picture (its key set), and the frame for the result
        restoration::Strength strength;
        double *waited = nullptr;        // adds the seconds this thread only waited for the graphics processor
        double *work = nullptr;          // adds the seconds from sending its commands until their end was seen
    };

    class Restorer {
    public:
        virtual ~Restorer() = default;

        // true: out holds the restored picture. false: nothing usable was made (stopped, or restoration is off);
        // usable() then says whether it may work again.
        virtual bool restore(const RestoreJob &job, const Stop *stop) = 0;

        virtual bool usable() const = 0;   // it restores (checking or working)
    };

    struct Rung {
        Settings settings;
        Quality quality = PLAYBACK_QUALITY;   // of the smoothing
    };

    // NATIVE5-FIX1: why the motion engine stepped down to NATIVE4's (Stats::motionLight)
    enum class EngineStep { None, Missed, Drawing };

    // One source picture's share of the work, known when the last of its pictures is taken (statistics only).
    struct Sample {
        double interval = 0;   // seconds to the next source picture
        double waited = 0;     // seconds mpv waited for it
        double work = 0;       // seconds of one thread
        int threads = 1;       // that share such work
        bool missedDeadline = false;

        // 1 = the threads are busy all the time
        double load() const { return interval > 0 && threads > 0 ? work / (interval * threads) : 0; }

        // a wait worth counting: over 15 % of a source picture's time, never less than 2 ms
        static bool noticeable(double waited, double interval);
    };

    // The times of one kind of work: a histogram with steps of 10 %, so no memory is needed while it runs.
    class Timings {
    public:
        void add(double ms);

        uint64_t count() const { return n; }

        double mean() const { return n > 0 ? total / (double) n : 0; }

        double worst() const { return most; }

        // the time that this share (0..1) of them stayed within; at most 10 % too high, never above the worst
        double percentile(double share) const;

    private:
        static constexpr int BINS = 112;       // 0.02 ms .. about 800 ms
        uint32_t bins[BINS] = {};
        uint64_t n = 0;
        double total = 0, most = 0;
    };

    enum class Idle {          // why motion smoothing (or everything) does nothing at the moment
        None,
        Format,                // not 8-bit 4:2:0, or larger than 1080p
        Interlaced,
        AlreadySmooth,         // more than 31 pictures a second
        NeedsGpu,              // larger than 720p and the graphics processor cannot draw (MAX_PROCESSOR_PIXELS)
        Memory,
        Unavailable,           // mpv refused the filter, or the processor cannot run it
        Large,                 // NG28: larger than 1920x1088: the graphics processor did not halve it (colour_plan.h)
        Paused                 // the user's comparison shows the original
    };

    struct Stats {
        bool running = false;  // the filter exists and sees pictures
        Settings wanted, active;
        Quality quality = PLAYBACK_QUALITY;
        Idle idle = Idle::None;
        bool bypass = false;
        double sourceFps = 0, outputFps = 0, screenHz = 0;   // outputFps: handed to mpv, not what the screen shows
        double speed = 1;            // §12: mpv's playback speed
        bool speedLimited = false;   // §12: restoration stopped by the speed (fps * speed > MAX_RESTORE_RATE)
        uint64_t input = 0, output = 0;
        // UI7: film in a faster stream (repeats.h): the film's own pictures a second while it is believed (0: none; then
        // sourceFps is it), and the repeated source pictures left out so far
        double filmFps = 0;
        uint64_t leftOut = 0;
        uint64_t calculated = 0;     // finished by motion compensation, including queued output
        uint64_t generated = 0;      // motion-compensated frames returned to the filter graph
        uint64_t generatedHigh = 0;  // those made at full interpolation quality
        uint64_t generatedElsewhere = 0;   // those whose pixels a PictureMaker drew (the graphics processor)
        uint64_t searched = 0;             // pairs whose motion was searched (to the end)
        uint64_t searchedElsewhere = 0;    // ... whose vectors its MotionMaker found (NG9)
        uint64_t repeated = 0;       // returned source frames used in place of an interpolated frame
        uint64_t cutSubstitutes = 0; // deliberate copies at scene changes, part of repeated
        // UI3B: ... and inside a scene, where more than half of the picture has no partner in the next one (a muzzle
        // flash; PairMotion::tooDifferent()): the engine decided not to draw, it was not late. Part of repeated
        uint64_t differentSubstitutes = 0;
        // the made pictures that were not there when they were shown: neither of the two above
        uint64_t missed() const { return repeated - std::min(repeated, cutSubstitutes + differentSubstitutes); }
        uint64_t cuts = 0;
        // NG15: pairs whose two source pictures are the same (a still scene, animation drawn on twos): the pictures
        // between them are rightly the same picture again. Not a failure of the smoothing, unlike a substitute.
        uint64_t stillPairs = 0;
        // NG17: pairs the fine cut test took for a cut that the test at 1/16 size kept as one scene (water, fire,
        // flashes, flickering lights): made pictures instead of repeated ones
        uint64_t keptScenes = 0;
        int threads = 0;             // for the pairs (one more feeds them)
        double load = 0;             // average of the last pictures, 1 = all threads are always busy
        double queued = 0, finished = 0;   // average of the last pictures: sets of pictures (one per source picture)
                                           // still in the queue when one was taken, and how many of them were ready
        double delayMs = 0;          // how far a picture waits behind the newest one that was read ahead
        uint64_t waits = 0;          // source pictures mpv had to wait for noticeably
        uint64_t drops = 0;          // frames mpv dropped while the processing ran
        uint64_t liveMisses = 0;    // source groups that used original pixels to meet a deadline
        // NG28-FIX1: film pictures not finished when they were due (pull_clock.h): the nearer source picture was shown
        // in their place (part of repeated), so mpv did not have to drop pictures to catch up
        uint64_t lateReplaced = 0;
        // NG28-FIX1: drops by mpv within DROP_AFTER_WAIT s of a noticeable wait for the processing (the rest of
        // `drops` came without one: the decoder, the network or the presentation)
        uint64_t dropsAfterWait = 0;
        // NATIVE5-FIX2: pairs analysed with the Selection engine, with NATIVE4's while it stepped down, and with
        // NATIVE4's for that pair alone because Selection would have missed the film picture's time (deadline)
        uint64_t selectionPairs = 0, lightPairs = 0, deadlinePairs = 0;
        // NATIVE5-FIX3: pairs Selection made to measure itself while its estimate kept it out (SelectBudget), and
        // those whose first picture was late
        uint64_t selectProbes = 0, selectProbesLate = 0;
        // NATIVE5-FIX3: a source larger than 1080p (halved for the processing, software decoded): motion smoothing gave
        // way this many times, and gives way now (Control::setLargeSource)
        uint64_t motionYields = 0;
        bool motionYielded = false;
        // NATIVE5-FIX4: such a source plays at its own rate (Original) unless smoothing for it is allowed (the setting
        // Motion smoothing for 4K, off by default; Control::setLargeSmoothing); with it allowed, smoothing went back to
        // Original for the rest of the video (largeFellBack) when, after the start's grace, NATIVE4's engine still missed
        // pictures (yieldsMissed), mpv kept dropping pictures (yieldsDrops) or the film played slower than real time
        // (yieldsSlow; Control::noteRealtime)
        bool largeOriginal = false, largeFellBack = false;
        uint64_t yieldsMissed = 0, yieldsDrops = 0, yieldsSlow = 0;
        // NATIVE5-FIX4: a film's engine (SelectGate): its state and why, how often Selection was admitted and gave way,
        // and the pairs NATIVE4 made by it
        SelectGate::State gateState = SelectGate::State::Waiting;
        SelectGate::Why gateWhy = SelectGate::Why::None;
        uint64_t gateAdmissions = 0, gateDemotions = 0, gatePairs = 0;
        // NATIVE5-FIX4: made pictures missed in the first SelectGate::GRACE s after a start or a seek (part of repeated;
        // no engine change then)
        uint64_t graceMisses = 0;
        // NATIVE5-FIX6: the last made picture of a film pair with three of them (the one NATIVE5-FIX5's console run
        // missed: 19 of 19 waits in play-restore-60), measured where the pair's worker draws it:
        //   lastOf3            such pictures drawn, of them late (drawn after their time, film pull clock), and of
        //                      those the ones whose inputs were late (its draw began less than its own GPU time before
        //                      its time: no order could have made it) and the ones that waited (inputs in time)
        //   ...MarginMs        their time minus the end of the drawing, of those in time; ...LateMs: how late, the rest
        //   ...InputsMs        their time minus the start of the drawing (the vectors and the pair's earlier pictures
        //                      done); ...SearchMs: minus the end of the pair's search
        //   ...PlaceMs / SendMs / OwnMs  waited for a place, first submission to the end, the GPU's own clock
        // missedLastOf3 / missedOther: the pull clock's misses (mpv's thread), by the first picture of a pair that missed
        uint64_t lastOf3 = 0, lastOf3Late = 0, lastOf3InputsLate = 0, lastOf3Waited = 0;
        Timings lastOf3MarginMs, lastOf3LateMs, lastOf3InputsMs, lastOf3SearchMs, lastOf3PlaceMs, lastOf3SendMs,
                lastOf3OwnMs;
        uint64_t missedLastOf3 = 0, missedOther = 0;
        // NATIVE5-FIX2: the Selection engine's analysis on the processor, ms a pair (mean of selectionPairs): its two
        // sources (half pixel planes, detail, means), the start (fields from the search, dealiasing), the fields, their
        // consistency, the graphics; and the sources another pair had built already, of 2 a pair
        double selectStageMs[5] = {};
        uint64_t selectStaged = 0, sourcesShared = 0;
        // UI4A: of a pair's time, what was done for its next picture while the graphics processor drew the one before
        // (MotionEngine: Ahead), ms a pair that made pictures
        Timings ahead;
        int startupBuffered = 0;    // source groups ready before the first output
        int maxBuffered = 0;       // source pictures kept ahead by this filter
        Timings pair, wait, filter;  // ms: a whole pair on one thread, mpv's waits, a picture's preparation
                                     // (restoration and small copies)
        // NG18 Picture Restoration: source pictures restored / shown without it while it was wanted (no graphics
        // processor, no memory: then the whole stream stays without), the GPU's ms a picture, and the last strength
        uint64_t restored = 0, unrestored = 0;
        // NG18-FIX1: source pictures that measured clean (nothing to correct): shown exactly as decoded, as restoration
        // asks, with no work for the graphics processor. Neither restored nor shown without it.
        uint64_t clean = 0;
        // NATIVE5 Auto: why restoration does nothing now although it is wanted: the source (restorable()), or it gave
        // way to keep the pictures on time (missed / late pictures; tried again after a while, then later and later)
        bool restoreSource = true;   // the source is one Auto restores
        bool restoreYielded = false;
        uint64_t restoreYields = 0;
        // NATIVE5-FIX1: the motion engine stepped down to NATIVE4's for now (to keep the pictures on time, or before the
        // graphics processor's own guard would stop its drawing), why, how often in this video, and the seconds left
        // before it tries the Selection engine again
        bool motionLight = false;
        EngineStep motionStep = EngineStep::None;
        uint64_t motionStepDowns = 0;
        double motionLightLeft = 0;
        Timings restore;
        restoration::Strength strength;
        restoration::Defects defects;
        Timings firstPhase;        // ms to the first successfully reconstructed frame of a pair
        double stepMs[STEPS] = {};   // average of every step of a pair
    };

    class Control {
    public:
        static Control &get();

        // from the app
        void setSettings(const Settings &wanted);

        void setBypass(bool original);   // quick comparison: pictures pass through untouched

        void setScreenHz(double hz);     // 0 = not known

        // §12: mpv's playback speed (1 = normal); see restoreAtSpeed / smoothAtSpeed
        void setSpeed(double speed);

        double speed() const;

        void newVideo();                 // the counters start again

        // dropped by mpv since the last call; now: monotonic seconds (NG28-FIX1: drops soon after a wait are told apart)
        void addDropped(int frames, double now = -1);

        static constexpr double DROP_AFTER_WAIT = 1.0;   // seconds (the player asks for mpv's drops about every 0.5 s)

        // NG28-FIX1, from the filter: mpv waited noticeably for a picture at `when` (monotonic seconds)
        void noteWait(double when) { lastWait.store(when); }

        // Draws the pictures of motion smoothing if it can. It must live as long as the app. nullptr: nothing does
        void setMaker(PictureMaker *maker) { pictureMaker.store(maker); }

        // NG15: a maker is set and still draws (not stopped by its own guards): MAX_PROCESSOR_PIXELS
        bool makerDraws() const {
            PictureMaker *m = pictureMaker.load();
            return m != nullptr && m->drawing();
        }

        PictureMaker *maker() const { return pictureMaker.load(); }

        // NG18: restores pictures (the painter) while it is set; nullptr: nothing does (then nothing is restored)
        void setRestorer(Restorer *r) { pictureRestorer.store(r); }

        Restorer *restorer() const { return pictureRestorer.load(); }

        // NG11: makes a frame with the properties of `like` (the filter's frame) for a w x h picture in memory the
        // graphics processor uses where it is; kind: gpu::FramePool::Kind. nullptr: not possible now (then the filter
        // makes it, as before). Set by the app; it must live as long as the app.
        using FrameFactory = void *(*)(void *like, int width, int height, int kind);

        void setFrameFactory(FrameFactory f) { frameFactory.store(f); }

        FrameFactory factory() const { return frameFactory.load(); }

        Stats stats() const;

        // NATIVE5: the playing source suits Picture Restoration Auto (restorable()); kept until the next call
        void setRestorableSource(bool on);

        // NATIVE5: Auto's state as of the last active(): -1 not Auto, 0 restores, 1 not for this source, 2 gave way
        int autoRestore(uint64_t &yields) const {
            std::lock_guard<std::mutex> l(mutex);
            yields = s.restoreYields;
            return !s.wanted.restore || s.wanted.restoreAlways ? -1 : !s.restoreSource ? 1 : s.restoreYielded ? 2 : 0;
        }

        // NATIVE5 Auto's capacity rule: this many missed / late pictures within YIELD_WINDOW s make restoration give
        // way for YIELD_FIRST s, each time again twice as long (at most YIELD_LONGEST s)
        static constexpr int YIELD_MISSES = 3;
        static constexpr double YIELD_WINDOW = 2, YIELD_FIRST = 20, YIELD_LONGEST = 160;

        // NATIVE5-FIX1: the motion engine (Selection, NATIVE5) steps down to NATIVE4's for new pairs when ENGINE_MISSES
        // pictures are missed or late within ENGINE_WINDOW s, or when the graphics processor's drawing reaches
        // ENGINE_PRESSURE of its own guard (PictureMaker::pressure(): the guard would stop it for the whole video). It
        // tries Selection again after ENGINE_FIRST s when nothing was missed in the last ENGINE_WINDOW s and the
        // drawing is below ENGINE_CALM (else it looks again every ENGINE_LOOK s). A step down within ENGINE_SETTLE s of
        // coming back doubles the wait (at most ENGINE_LONGEST s); ENGINE_SETTLE s without one start it again.
        // NATIVE5-FIX2: not while the picture maker still makes its first checks (PictureMaker::checking()), and its
        // pressure counts only the video's own pictures (gpu::Painter::pressure()).
        static constexpr int ENGINE_MISSES = 3;
        static constexpr double ENGINE_WINDOW = 2, ENGINE_PRESSURE = 2.0 / 3, ENGINE_CALM = 0.4;
        static constexpr double ENGINE_FIRST = 10, ENGINE_LONGEST = 160, ENGINE_LOOK = 2, ENGINE_SETTLE = 30;

        // NATIVE5-FIX3: 4K. The source is larger than 1080p (the graphics processor halves it, the processor decodes
        // it in software): when pictures are still missed or late ENGINE_MISSES times within ENGINE_WINDOW s although
        // the engine already stepped down to NATIVE4's (or there is only that one), motion smoothing gives way: the
        // video plays at its own rate for YIELD_FIRST s, each time again twice as long (at most YIELD_LONGEST s).
        // The owner's 4K film on the console (HEVC 10-bit 3840x1600, torrent, subtitles, 5.1) repeated 7 % of its
        // pictures with smoothing on; 4K playback itself stays as it is. Kept until set again (the player, per video)
        void setLargeSource(bool on);

        // NATIVE5-FIX1: the Validation's capture steps (never judged on speed: their copies slow them) keep the Selection
        // engine, so what they capture is its pictures; kept until set again (not per video). NATIVE5-FIX2: no pair is
        // handed to NATIVE4's engine for its deadline either (held())
        void holdSelection(bool on) {
            std::lock_guard<std::mutex> l(mutex);
            selectionHeld = on;
            selectionHeldNow.store(on);
        }

        bool held() const { return selectionHeldNow.load(); }

        // NATIVE5-FIX2: offline picture quality (the Validation's capture steps): a film's made picture is waited for
        // until it is made (no pull-clock deadline, no pair handed to NATIVE4 for its deadline), so every picture the
        // capture keeps is the engine's own; such a step is never judged on time (its timings are not real-time
        // evidence). Kept until set again (not per video)
        void setOfflineQuality(bool on) { offlineQuality.store(on); }

        bool offline() const { return offlineQuality.load(); }

        // NATIVE5-FIX1: the engine's state as of the last active() (Stats::motionLight ...)
        bool lightMotion(EngineStep &why, uint64_t &steps) const {
            std::lock_guard<std::mutex> l(mutex);
            why = s.motionStep;
            steps = s.motionStepDowns;
            return s.motionLight;
        }

        // NATIVE5-FIX3: 4K's smoothing gives way now (setLargeSource), and how often it did in this video
        bool motionYielding(uint64_t &yields) const {
            std::lock_guard<std::mutex> l(mutex);
            yields = s.motionYields;
            return s.motionYielded;
        }

        // NATIVE5-FIX4: smoothing for a source larger than 1080p is allowed (the setting; Validation's steps allow it
        // but for the one that checks the default). Kept until set again
        void setLargeSmoothing(bool allowed);

        bool largeSmoothing() const {
            std::lock_guard<std::mutex> l(mutex);
            return largeSmoothAllowed;
        }

        // NATIVE6: whether the picture size of the video opening is known yet (the demuxer's track list at the preload,
        // or its first picture). False from an open until then and while nothing plays: the graphics processor's
        // drawing is not opened anew before it is (a 4K film warmed it up and compared pictures for nothing), one open
        // already stays (the next 1080p episode keeps it). A stream whose demuxer does not say (HLS) counts as known
        // at the preload: as before, the size then comes with its first picture.
        void setSourceSizeChecked(bool known) {
            std::lock_guard<std::mutex> l(mutex);
            sizeChecked = known;
        }

        bool sourceSizeChecked() const {
            std::lock_guard<std::mutex> l(mutex);
            return sizeChecked;
        }

        // NATIVE6: processing sessions begun so far that could work (Idle::None at their start; the Validation: a step
        // that plays a 4K film as it is begins none). 1.1.0: not currentSession, which also counts every new file
        // and a pass-through filter (NATIVE6's Full Validation: play-4k-1600p-restore "2 sessions", both of no work)
        uint64_t sessionsBegun() const {
            std::lock_guard<std::mutex> l(mutex);
            return workingSessions;
        }

        // NATIVE5-FIX4: a source larger than 1080p plays at its own rate now: smoothing not allowed for it, or it went
        // back to Original for the rest of the video (the player then takes the processing out)
        bool largeOriginalNow() const {
            std::lock_guard<std::mutex> l(mutex);
            return largeSource && (s.largeFellBack || !largeSmoothAllowed);
        }

        // NATIVE5-FIX4: the player's window of steady playback ended: media seconds a second (Playback::watchRealtime)
        void noteRealtime(double share, double now);

        static constexpr double REALTIME_SLOW = 0.97;   // as Playback's StreamInfo::REALTIME_SLOW

        // NATIVE5-FIX4: the film engine's rule (select_budget.h), for this video
        SelectGate &selectGate() { return gate; }

        // NATIVE5-FIX4: the filter showed its first picture after a start or a seek: its grace starts (SelectGate::GRACE
        // s without an engine change; what is missed meanwhile is counted apart, and still judged)
        void firstPicture(double now, double pixelRate, bool restoring);

        // NATIVE5-FIX4: what the film's gate knows of the source now (its prior; larger than 1080p from setLargeSource)
        void gatePrior(double pixelRate, bool restoring);

        // from the filter
        uint64_t beginSession(Idle idle, int threads);
        void endSession(uint64_t session);

        // NATIVE5: now: monotonic seconds, for Picture Restoration Auto's capacity rule (negative: none).
        // NATIVE5-FIX1: selection: the Selection engine is the one in use (enhance::selectionEngine()): only then can
        // the motion engine step down
        Rung active(bool &bypass, double &screenHz, double now = -1, bool selection = false);

        // the statistics of one source picture's work
        void report(const Sample &sample, uint64_t session = 0);

        // a pair that was made (its time, and that of every step)
        void pairDone(double ms, const double *stepSeconds, uint64_t session, double firstPhaseMs = 0);

        template<typename F>
        void update(F f) {
            std::lock_guard<std::mutex> l(mutex);
            f(s);
        }

        template<typename F>
        void updateForSession(uint64_t session, F f) {
            std::lock_guard<std::mutex> l(mutex);
            if (session == currentSession) {
                f(s);
            }
        }

    private:
        mutable std::mutex mutex;
        Stats s;
        uint64_t pairs = 0;
        uint64_t currentSession = 0;
        uint64_t workingSessions = 0;   // 1.1.0: sessionsBegun()
        std::atomic<PictureMaker *> pictureMaker{nullptr};
        std::atomic<Restorer *> pictureRestorer{nullptr};
        std::atomic<FrameFactory> frameFactory{nullptr};
        std::atomic<double> lastWait{-1e9};
        bool restorableSource = true;
        double yieldUntil = -1, yieldFor = YIELD_FIRST, windowStart = -1;
        uint64_t windowMisses = 0;
        // NATIVE5-FIX1: the motion engine's capacity rule
        double engineUntil = -1, engineFor = ENGINE_FIRST, engineWindowStart = -1, engineBack = -1, engineMissAt = -1;
        uint64_t engineWindowMisses = 0, engineMisses = 0;
        bool selectionHeld = false;
        // NATIVE5-FIX3: 4K's give-way (setLargeSource)
        bool largeSource = false;
        bool sizeChecked = true;   // NATIVE6 (setSourceSizeChecked)
        double motionYieldUntil = -1, motionYieldFor = YIELD_FIRST, motionWindowStart = -1;
        uint64_t motionWindowMisses = 0;
        bool motionLightest = false;   // ... the last call found NATIVE4's engine making the pairs
        // NATIVE5-FIX4
        SelectGate gate;
        bool largeSmoothAllowed = true;
        double graceUntil = -1;                       // +inf before the first picture of a start or a seek
        uint64_t graceMissedSeen = 0;                 // Stats::missed() at the last look
        double motionDropStart = -1;
        uint64_t motionDropBase = 0;
        bool slowWindow = false;                      // a window under REALTIME_SLOW ended after the grace
        // -1: no filter session in this video yet (nothing is made, so nothing to hold back)
        bool inGrace(double now) const { return graceUntil >= 0 && (now < 0 || now < graceUntil); }
        std::atomic<bool> offlineQuality{false};   // NATIVE5-FIX2 (setOfflineQuality)
        std::atomic<bool> selectionHeldNow{false};   // NATIVE5-FIX2: selectionHeld for the workers (held())
        void engine(const Settings &a, double now, bool selection);
        bool motionGivesWay(const Settings &a, double now, bool selection);   // NATIVE5-FIX3
    };

    struct Instant {
        double time = 0;
        double phase = 0;      // 0 = the first picture itself
    };

    constexpr double MAX_SMOOTH_FPS = 31, MAX_GAP = 0.2;   // seconds between two pictures of one stretch

    // Next cycle §12: the processing at a playback speed other than 1x (P3 switched it all off; owner 2026-12-15:
    // keep what is reliable). The filter works in the video's own time and mpv shows it `speed` times as fast, so:
    //   - smoothing plans its moments in screen time (instants() of the times divided by the speed): at 1x the same
    //     numbers, exactly. The source then shows fps * speed pictures a second; above MAX_SMOOTH_FPS there is no
    //     smoothing, as for a fast source at 1x (24 fps: kept at 0.5x to 1.25x, 1.25x = 30 a second = a 30 fps film
    //     at 1x; off from 1.5x). The pairs a second never exceed what a 1x source of that rate asks.
    //   - restoration works on every decoded picture: it is kept while fps * speed stays within MAX_RESTORE_RATE, the
    //     most a 1x stream gives it (60 fps live streams), and stops above (a 60 fps source at 1.25x).
    //   - the film pull clock (pull_clock.h) runs in screen time too.
    // The pairs are planned at the speed in effect when their second picture came; a change starts the grid and the
    // pull clock again (as after a seek).
    constexpr double MAX_RESTORE_RATE = 61;

    inline double sanePlaybackSpeed(double speed) {
        return std::isfinite(speed) && speed >= 0.25 && speed <= 4 ? speed : 1;
    }

    // sourceFps 0 (not known yet): kept until it is known
    inline bool restoreAtSpeed(double sourceFps, double speed) {
        return !(sourceFps > 0) || sourceFps * sanePlaybackSpeed(speed) <= MAX_RESTORE_RATE;
    }

    inline bool smoothAtSpeed(double sourceFps, double speed) {
        return !(sourceFps > 0) || sourceFps * sanePlaybackSpeed(speed) <= MAX_SMOOTH_FPS;
    }

    // The pictures to show from `first` up to (not including) `second`. hz = the screen's measured rate (0: not known
    // yet); the pictures are made at targetHz(mode, hz). grid = the next free moment of that rate (NaN: starts at
    // `first`), kept between calls.
    std::vector<Instant> instants(double first, double second, Smooth mode, double hz, double &grid, double sourceHz = 0);

    // the pace of the pictures: the average of the last intervals, 0 until there are 8 regular ones
    class Cadence {
    public:
        // false: a gap (seek, missing timestamps, longer than MAX_GAP or backwards): what came before does not count
        bool add(double pts, double maxGap = MAX_GAP);

        void reset();

        double fps() const;

    private:
        double last = 0, intervals[16] = {};
        bool started = false;
        int count = 0, next = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_PIPELINE_H
