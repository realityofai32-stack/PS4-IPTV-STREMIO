#include "pipeline.h"

#include <utility>

#include "refresh.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace enhance {

    namespace {
        constexpr double SLOW_SHARE = 0.15, SLOW_SECONDS = 0.002;   // of a source picture's time; never less than 2 ms
    }

    bool Sample::noticeable(double waited, double interval) {
        return waited > std::max(SLOW_SECONDS, interval * SLOW_SHARE);
    }

    void Timings::add(double ms) {
        if (ms < 0 || !std::isfinite(ms)) {
            return;
        }
        const double scaled = ms <= 0.02 ? 0 : std::log(ms / 0.02) / std::log(1.1) + 1;
        bins[static_cast<int>(std::min<double>(BINS - 1, scaled))]++;
        n++;
        total += ms;
        most = std::max(most, ms);
    }

    double Timings::percentile(double share) const {
        if (n == 0) {
            return 0;
        }
        const uint64_t wanted = std::max<uint64_t>(1, (uint64_t) std::ceil(share * (double) n));
        uint64_t seen = 0;
        for (int i = 0; i + 1 < BINS; i++) {
            seen += bins[i];
            if (seen >= wanted) {
                return std::min(most, 0.02 * std::pow(1.1, i));   // the upper end of the step
            }
        }
        return most;
    }

    Control &Control::get() {
        static Control c;
        return c;
    }

    void Control::setSettings(const Settings &wanted) {
        std::lock_guard<std::mutex> l(mutex);
        s.wanted = s.active = wanted;
        s.quality = PLAYBACK_QUALITY;
        s.load = 0;
    }

    void Control::setBypass(bool original) {
        std::lock_guard<std::mutex> l(mutex);
        s.bypass = original;
    }

    void Control::setSpeed(double speed) {
        std::lock_guard<std::mutex> l(mutex);
        s.speed = sanePlaybackSpeed(speed);
    }

    double Control::speed() const {
        std::lock_guard<std::mutex> l(mutex);
        return s.speed;
    }

    void Control::setScreenHz(double hz) {
        std::lock_guard<std::mutex> l(mutex);
        s.screenHz = hz >= 20 && hz <= 130 ? hz : 0;
    }

    void Control::newVideo() {
        std::lock_guard<std::mutex> l(mutex);
        lastWait.store(-1e9);
        Stats fresh;
        fresh.wanted = s.wanted;
        fresh.screenHz = s.screenHz;
        fresh.speed = s.speed;   // the app's choice, not a statistic
        fresh.active = s.wanted;
        fresh.restoreSource = restorableSource;
        s = fresh;
        yieldUntil = windowStart = -1;   // NATIVE5: every video tries restoration again
        yieldFor = YIELD_FIRST;
        windowMisses = 0;
        engineUntil = engineWindowStart = engineBack = engineMissAt = -1;   // NATIVE5-FIX1: and the Selection engine
        engineFor = ENGINE_FIRST;
        engineWindowMisses = engineMisses = 0;
        motionYieldUntil = motionWindowStart = -1;   // NATIVE5-FIX3: and 4K's smoothing
        motionYieldFor = YIELD_FIRST;
        motionWindowMisses = 0;
        motionLightest = false;
        gate.reset();   // NATIVE5-FIX4: the film engine's rule starts again, and the grace
        graceUntil = -1;
        graceMissedSeen = 0;
        motionDropStart = -1;
        motionDropBase = 0;
        slowWindow = false;
        s.largeOriginal = largeSource && !largeSmoothAllowed && s.wanted.smooth != Smooth::Off;
        ++currentSession;   // a worker from the previous file may still be closing
        pairs = 0;
    }

    void Control::addDropped(int frames, double now) {
        const double waitAt = lastWait.load();
        std::lock_guard<std::mutex> l(mutex);
        if (s.running && !s.bypass) {
            s.drops += (uint64_t) std::max(0, frames);
            if (now >= 0 && now - waitAt <= DROP_AFTER_WAIT) {
                s.dropsAfterWait += (uint64_t) std::max(0, frames);
            }
        }
    }

    Stats Control::stats() const {
        std::lock_guard<std::mutex> l(mutex);
        return s;
    }

    uint64_t Control::beginSession(Idle idle, int threads) {
        std::lock_guard<std::mutex> l(mutex);
        graceUntil = INFINITY;   // NATIVE5-FIX4: until its first picture, and SelectGate::GRACE s after it
        gate.waitFirst();
        s.running = true;
        s.idle = idle;
        s.threads = threads;
        if (idle == Idle::None) {
            ++workingSessions;
        }
        return ++currentSession;
    }

    void Control::endSession(uint64_t session) {
        updateForSession(session, [](Stats &st) {
            st.running = false;
            st.delayMs = 0;
        });
    }

    void Control::setRestorableSource(bool on) {
        std::lock_guard<std::mutex> l(mutex);
        restorableSource = on;
        s.restoreSource = on;
    }

    void Control::setLargeSource(bool on) {
        std::lock_guard<std::mutex> l(mutex);
        largeSource = on;
        s.largeOriginal = largeSource && !largeSmoothAllowed && (s.wanted.smooth != Smooth::Off || s.wanted.restore);
    }

    void Control::setLargeSmoothing(bool allowed) {
        std::lock_guard<std::mutex> l(mutex);
        largeSmoothAllowed = allowed;
        s.largeOriginal = largeSource && !largeSmoothAllowed && (s.wanted.smooth != Smooth::Off || s.wanted.restore);
    }

    void Control::noteRealtime(double share, double now) {
        std::lock_guard<std::mutex> l(mutex);
        if (std::isfinite(share) && share < REALTIME_SLOW && !inGrace(now)) {
            slowWindow = true;
        }
    }

    void Control::firstPicture(double now, double pixelRate, bool restoring) {
        bool live;
        SelectGate::Prior prior;
        {
            std::lock_guard<std::mutex> l(mutex);
            graceUntil = now + SelectGate::GRACE;
            live = s.wanted.live;
            prior = {pixelRate, restoring, largeSource};
        }
        if (!live) {
            gate.restart(now, prior);
        }
    }

    void Control::gatePrior(double pixelRate, bool restoring) {
        SelectGate::Prior prior;
        {
            std::lock_guard<std::mutex> l(mutex);
            prior = {pixelRate, restoring, largeSource};
        }
        gate.setPrior(prior);
    }

    bool Control::motionGivesWay(const Settings &a, double now, bool selection) {
        if (s.largeFellBack) {
            return true;   // NATIVE5-FIX4: Original for the rest of the video
        }
        if (!largeSource || a.smooth == Smooth::Off || now < 0 || selectionHeld || offlineQuality.load()) {
            motionWindowStart = motionDropStart = -1;
            motionLightest = false;
            slowWindow = false;
            return false;
        }
        if (inGrace(now)) {
            // NATIVE5-FIX4: the start or a seek fills the pipeline: nothing it misses or drops then makes it give way
            // (the owner's 4K film gave way 0.1 s after its first picture in NATIVE5-FIX3)
            motionWindowStart = motionDropStart = now;
            motionWindowMisses = s.liveMisses + s.lateReplaced + s.dropsAfterWait;
            motionDropBase = s.drops;
            slowWindow = false;
            return false;
        }
        // NATIVE5-FIX4: mpv drops pictures while smoothing runs (the decoder is behind: the FIX3 console run's real 4K
        // film dropped 1698 with 0 missed), or the film plays slower than real time: Original for the rest of the video
        if (motionDropStart < 0 || now - motionDropStart > ENGINE_WINDOW || s.drops < motionDropBase) {
            motionDropStart = now;
            motionDropBase = s.drops;
        } else if (s.drops - motionDropBase >= (uint64_t) ENGINE_MISSES) {
            s.yieldsDrops++;
            s.motionYields++;
            s.largeFellBack = true;
            return true;
        }
        if (std::exchange(slowWindow, false)) {
            s.yieldsSlow++;
            s.motionYields++;
            s.largeFellBack = true;
            return true;
        }
        const uint64_t misses = s.liveMisses + s.lateReplaced + s.dropsAfterWait;
        PictureMaker *const maker = pictureMaker.load();
        // only what is missed with NATIVE4's engine counts (the lighter one: Selection steps down first), and not
        // during the picture maker's first checks
        // (a window starts when NATIVE4's engine does: the misses that made Selection step down are not counted again)
        const bool lightest = (!selection || s.motionLight) && !(maker != nullptr && maker->checking());
        const bool was = std::exchange(motionLightest, lightest);
        if (!lightest || !was || motionWindowStart < 0 || now - motionWindowStart > ENGINE_WINDOW || misses < motionWindowMisses) {
            motionWindowStart = now;
            motionWindowMisses = misses;
        } else if (misses - motionWindowMisses >= (uint64_t) ENGINE_MISSES) {
            // NATIVE5-FIX4: for the rest of the video (NATIVE5-FIX3 came back after 20 s, then 40 ...: and missed again)
            s.yieldsMissed++;
            s.motionYields++;
            s.largeFellBack = true;
            return true;
        }
        return false;
    }

    Rung Control::active(bool &bypass, double &screenHz, double now, bool selection) {
        std::lock_guard<std::mutex> l(mutex);
        bypass = s.bypass;
        screenHz = s.screenHz;
        Settings a = s.wanted;
        s.restoreSource = restorableSource;
        if (a.restore && !a.restoreAlways) {
            // NATIVE5 Auto: not for a source it does not suit; and it gives way when pictures are missed or late
            const uint64_t misses = s.liveMisses + s.lateReplaced + s.dropsAfterWait;
            if (now < 0) {
                // the time is not known: no capacity rule
            } else if (windowStart < 0 || now - windowStart > YIELD_WINDOW || misses < windowMisses) {
                windowStart = now;
                windowMisses = misses;
            } else if (misses - windowMisses >= (uint64_t) YIELD_MISSES && now >= yieldUntil) {
                yieldUntil = now + yieldFor;
                yieldFor = std::min(yieldFor * 2, YIELD_LONGEST);
                s.restoreYields++;
                windowStart = now;
                windowMisses = misses;
            }
            s.restoreYielded = now >= 0 && now < yieldUntil;
            a.restore = restorableSource && !s.restoreYielded;
        } else {
            s.restoreYielded = false;
        }
        // NATIVE5-FIX4: a source larger than 1080p plays at its own rate unless smoothing for it is allowed
        // NATIVE6: restoration as well (the filter is not even asked for then: Playback::processing)
        s.largeOriginal = largeSource && !largeSmoothAllowed && (a.smooth != Smooth::Off || a.restore);
        if (s.largeOriginal) {
            a.smooth = Smooth::Off;
            a.restore = false;
        }
        // NATIVE5-FIX4: what is missed in the grace after a start or a seek, counted apart (and still judged)
        const uint64_t missedNow = s.missed();
        if (missedNow > graceMissedSeen && inGrace(now)) {
            s.graceMisses += missedNow - graceMissedSeen;
        }
        graceMissedSeen = missedNow;
        // NATIVE5-FIX4: a film's pairs are Selection's only while its gate admits it (live streams and NATIVE5-FIX3's
        // replay as before)
        if (now >= 0) {
            gate.tick(now);
        }
        const bool selecting = selection && (a.live || fix3Budget() || gate.selecting());
        engine(a, now, selecting);
        s.motionYielded = motionGivesWay(a, now, selecting);   // NATIVE5-FIX3: 4K plays at its own rate meanwhile
        if (s.motionYielded) {
            a.smooth = Smooth::Off;
        }
        s.gateState = gate.current();
        s.gateWhy = gate.reason();
        s.gateAdmissions = gate.admissions();
        s.gateDemotions = gate.demotions();
        return Rung{a, PLAYBACK_QUALITY};
    }

    void Control::engine(const Settings &a, double now, bool selection) {
        if (a.smooth == Smooth::Off || !selection || now < 0 || selectionHeld) {
            s.motionLight = false;   // nothing to step down from (or no time to judge by, or held: a capture step)
            s.motionLightLeft = 0;
            return;
        }
        const uint64_t misses = s.liveMisses + s.lateReplaced + s.dropsAfterWait;
        if (misses < engineMisses || misses < engineWindowMisses) {   // the counters started again
            engineMisses = engineWindowMisses = misses;
            engineWindowStart = now;
        }
        if (engineWindowStart < 0 || now - engineWindowStart > ENGINE_WINDOW) {
            // a new window: those missed since the last call belong to it (none is lost between two windows)
            engineWindowStart = now;
            engineWindowMisses = engineMisses;
        }
        if (misses != engineMisses) {   // the last time one was missed
            engineMisses = misses;
            engineMissAt = now;
        }
        PictureMaker *const maker = pictureMaker.load();
        if (inGrace(now) && !s.motionLight) {
            // NATIVE5-FIX4: the start or a seek fills the pipeline (the owner's titles in NATIVE5-FIX3 stepped down
            // before their first picture): no window starts in it
            engineWindowStart = now;
            engineWindowMisses = misses;
            s.motionLightLeft = 0;
            return;
        }
        if (maker != nullptr && maker->checking() && !s.motionLight) {
            // NATIVE5-FIX2: its first checks (the warm-up's or the video's own) are not the engine's cost: what is
            // missed meanwhile starts no window (it is still counted, and judged, as missed). NATIVE5-FIX1's console
            // run stepped down before every 1080p warm-up ended.
            engineWindowStart = now;
            engineWindowMisses = misses;
            s.motionLightLeft = 0;
            return;
        }
        const bool missing = misses - engineWindowMisses >= (uint64_t) ENGINE_MISSES;
        const double pressure = maker != nullptr ? maker->pressure() : 0;
        if (!s.motionLight) {
            if (missing || pressure >= ENGINE_PRESSURE) {
                // a step down soon after it came back: the load is lasting, so it waits longer each time
                if (engineBack >= 0 && now - engineBack <= ENGINE_SETTLE) {
                    engineFor = std::min(engineFor * 2, ENGINE_LONGEST);
                } else {
                    engineFor = ENGINE_FIRST;
                }
                s.motionLight = true;
                gate.missed(now);   // NATIVE5-FIX4: a film's Selection gives way as well
                s.motionStep = missing ? EngineStep::Missed : EngineStep::Drawing;
                s.motionStepDowns++;
                engineUntil = now + engineFor;
                engineWindowStart = now;
                engineWindowMisses = misses;
            }
        } else if (now >= engineUntil) {
            // back when calm: nothing missed in the last window, and the drawing well below its guard
            const bool calm = (engineMissAt < 0 || now - engineMissAt >= ENGINE_WINDOW) && pressure < ENGINE_CALM;
            if (calm) {
                s.motionLight = false;
                engineBack = now;
            } else {
                engineUntil = now + ENGINE_LOOK;
            }
        }
        s.motionLightLeft = s.motionLight ? std::max(0.0, engineUntil - now) : 0;
    }

    void Control::report(const Sample &sample, uint64_t session) {
        std::lock_guard<std::mutex> l(mutex);
        if (session != 0 && session != currentSession) {
            return;
        }
        s.wait.add(sample.waited * 1000);
        s.waits += Sample::noticeable(sample.waited, sample.interval);
        s.load = s.load <= 0 ? sample.load() : s.load * 0.9 + sample.load() * 0.1;
    }

    void Control::pairDone(double ms, const double *stepSeconds, uint64_t session, double firstPhaseMs) {
        std::lock_guard<std::mutex> l(mutex);
        if (session != currentSession) {
            return;
        }
        s.pair.add(ms);
        if (firstPhaseMs > 0) s.firstPhase.add(firstPhaseMs);
        pairs++;
        for (int i = 0; i < STEPS; i++) {
            s.stepMs[i] += (stepSeconds[i] * 1000 - s.stepMs[i]) / (double) pairs;
        }
    }

    double targetHz(Smooth mode, double screenHz) {
        if (mode == Smooth::Off) {
            return 0;
        }
        // the console's "60 Hz" output is 60000/1001 (RefreshMeter reads every 60 Hz output as that)
        const double hz = mode == Smooth::Fixed60 ? FIXED_60_HZ : FIXED_50_HZ;
        // never more pictures than a known output shows (no PS4 output measured so far is below 59.94 Hz)
        const bool known = screenHz >= 20 && screenHz <= 130;
        return known && screenHz < hz * 0.99 ? screenHz : hz;
    }

    std::vector<Instant> instants(double first, double second, Smooth mode, double screenHz, double &grid,
                                  double sourceHz) {
        // NG15-NG26: Fixed60 used 60000/1001 and Match Screen the measured rate (60000/1001 on the console): the same
        // pictures. NG26-FIX2: targetHz() gives them for both targets
        const double hz = targetHz(mode, screenHz);
        std::vector<Instant> out;
        double length = second - first;
        if (!(length > 0) || length > MAX_GAP || mode == Smooth::Off) {
            grid = std::numeric_limits<double>::quiet_NaN();
            out.push_back({first, 0});
            return out;
        }
        const double span = length * hz;
        const double ratio = sourceHz > 0 ? hz / sourceHz : span;
        const double whole = std::round(ratio);
        // Container timebases can alternate 33 and 34 ms at 30 fps.
        // Determine the cadence from the running source rate and allow
        // timestamp rounding within it, without spanning a real gap.
        const bool integerCadence = whole >= 2 && whole <= 5 && std::fabs(ratio - whole) < 0.03
                                    && std::fabs(span - whole) < 0.20;
        if (hz <= 0 || integerCadence) {
            // 30 -> 60 (and 29.97 on 60), 25 -> 50: evenly spread, every source picture kept at its own time
            int n = hz <= 0 ? 2 : (int) whole;
            for (int i = 0; i < n; i++) {
                out.push_back({first + length * i / n, (double) i / n});
            }
            grid = std::numeric_limits<double>::quiet_NaN();
            return out;
        }
        // 24 -> 60, 25 -> 60, 24 -> 50, 29.97 -> 50: the target's own moments, whatever the source's
        double step = 1 / hz;
        if (!(grid >= first - step) || grid > second + step) {
            grid = first;
        }
        for (int guard = 0; grid < second - step * 0.02 && guard < 32; guard++, grid += step) {
            double phase = (grid - first) / length;
            out.push_back({grid, phase < 0.04 ? 0 : std::min(phase, 1.0)});
        }
        return out;   // may be empty (a source picture shorter than the screen's)
    }

    bool Cadence::add(double pts, double maxGap) {
        bool ok = std::isfinite(pts) && (!started || (pts - last > 0.001 && pts - last <= maxGap));
        if (!ok) {
            reset();
            if (!std::isfinite(pts)) {
                return false;
            }
        } else if (started) {
            intervals[next] = pts - last;
            next = (next + 1) % 16;
            count = std::min(16, count + 1);
        }
        last = pts;
        started = true;
        return ok;
    }

    void Cadence::reset() {
        started = false;
        count = next = 0;
    }

    double Cadence::fps() const {
        if (count < 3) {
            return 0;
        }
        double sum = 0, low = intervals[0], high = low;
        for (int i = 0; i < count; i++) {
            sum += intervals[i];
            low = std::min(low, intervals[i]);
            high = std::max(high, intervals[i]);
        }
        // Recognize a steady rate early, including millisecond-rounded PTS.
        if (count < 8 && high - low > 0.05 * (sum / count)) {
            return 0;
        }
        return count / sum;
    }
}
