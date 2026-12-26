// NATIVE5-FIX3: which engine makes a film pair, by its time (host-testable, no system calls).
//
// NATIVE5-FIX2 handed a film pair to NATIVE4's engine when Selection would finish its first picture after that picture
// is due. Its estimate of Selection's time was the moving mean of the pairs Selection made, so it only changed when
// Selection made a pair. On the console (play-motion-real, 1080p30) the first 7 pairs ran cold at 81 ms, every later
// pair then looked too late, Selection made no further pair, and the estimate never came down: 1490 of 1497 pairs went
// to NATIVE4 at their deadline, though the same clip with restoration (no lock-in) gave Selection 44.7 %. And a mean
// lets about half of the pairs it admits run late: the misses that made FIX2's 1080p steps step down.
//
// Now:
//   - the estimate is the mean plus twice the mean deviation (about the 95th percentile of a pair's time), so a pair is
//     only given to Selection when it will very likely be on time: stable pictures come first, Selection's share second;
//   - pairs made while the picture maker still makes its first checks (the warm-up) do not count;
//   - when the estimate keeps Selection out, one pair a while is still given to Selection (a probe) and measured. A
//     probe faster than the estimate replaces its mean at once (a stale estimate is the lock-in). A probe that missed
//     its time doubles the wait for the next one (PROBE_FIRST .. PROBE_LONGEST s), so a real overload costs at most one
//     late picture per PROBE_LONGEST s.
#ifndef PS4IPTV_PLAYER_ENHANCE_SELECT_BUDGET_H
#define PS4IPTV_PLAYER_ENHANCE_SELECT_BUDGET_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace enhance {

    class SelectBudget {
    public:
        enum class Choice { Selection, Probe, Light };

        static constexpr double WEIGHT = 1.0 / 8;        // of a new time in the mean and the deviation
        static constexpr double SPREAD = 2;              // the estimate: mean + SPREAD x mean deviation
        static constexpr double PROBE_FIRST = 1, PROBE_LONGEST = 32;   // s between probes

        // lead: seconds from the pair's start until its first picture is due; now: monotonic seconds
        Choice choose(double lead, double now) {
            std::lock_guard<std::mutex> l(mutex);
            if (!std::isfinite(lead) || n == 0 || lead >= estimateLocked()) {
                return Choice::Selection;
            }
            if (now >= probeAt && !probing) {
                probing = true;
                probeAt = now + probeGap;
                probes++;
                return Choice::Probe;
            }
            return Choice::Light;
        }

        // a pair Selection made: took = its first picture's time after the start; lead as given to choose(); warm: the
        // picture maker still made its first checks (not counted); probe: choose() said Probe
        void done(double took, double lead, bool probe, bool warm) {
            std::lock_guard<std::mutex> l(mutex);
            if (probe) {
                probing = false;
                const bool inTime = !std::isfinite(lead) || took <= lead;
                probeGap = inTime ? PROBE_FIRST : std::min(probeGap * 2, PROBE_LONGEST);
                probeFailures += !inTime;
            }
            if (warm || !(took > 0) || !std::isfinite(took)) {
                return;
            }
            if (n == 0) {
                mean = took;
                deviation = took / 4;
            } else if (probe && took < mean) {
                deviation += (std::fabs(took - mean) - deviation) * WEIGHT;
                mean = took;   // the estimate was stale
            } else {
                deviation += (std::fabs(took - mean) - deviation) * WEIGHT;
                mean += (took - mean) * WEIGHT;
            }
            n++;
        }

        // a probe pair that was not made (stopped, a cut): the next one may come at the usual time
        void probeAbandoned() {
            std::lock_guard<std::mutex> l(mutex);
            probing = false;
        }

        double estimate() const {
            std::lock_guard<std::mutex> l(mutex);
            return estimateLocked();
        }

        double meanSeconds() const {
            std::lock_guard<std::mutex> l(mutex);
            return mean;
        }

        unsigned long long probeCount() const {
            std::lock_guard<std::mutex> l(mutex);
            return probes;
        }

        unsigned long long failedProbes() const {
            std::lock_guard<std::mutex> l(mutex);
            return probeFailures;
        }

    private:
        double estimateLocked() const { return n == 0 ? 0 : mean + SPREAD * deviation; }

        mutable std::mutex mutex;
        double mean = 0, deviation = 0;
        unsigned long long n = 0, probes = 0, probeFailures = 0;
        double probeAt = 0, probeGap = PROBE_FIRST;
        bool probing = false;
    };

    // NATIVE5-FIX4: the Validation's A/B replays NATIVE5-FIX3's SelectBudget for films (console_test_screen.cpp);
    // the product uses SelectGate
    inline std::atomic<bool> &fix3BudgetFlag() {
        static std::atomic<bool> on{false};
        return on;
    }

    inline void setFix3Budget(bool on) { fix3BudgetFlag().store(on); }

    inline bool fix3Budget() { return fix3BudgetFlag().load(); }

    // NATIVE5-FIX4: which engine makes a film's pairs, by how far ahead of the screen the ready pairs are (host-testable,
    // no system calls). The NATIVE5-FIX3 console run (docs/v7-native/NATIVE5-FIX3-CONSOLE-RESULTS.md):
    //   - SelectBudget admitted Selection pair by pair by its own time. At 1080p30 Selection's work is 44 ms a pair against
    //     a pair every 33 ms: the queue ran dry, pairs reached their time, the engine stepped down and came back (18
    //     missed where NATIVE4's engine alone missed 3);
    //   - where Selection ran on 25-45 % of a 1080p film's pairs, 1.5-30 % of the made pictures were missed, NATIVE4's
    //     pairs and restoration included (its feeder 23 instead of 16 ms, the motion search's GPU queue 23 instead of
    //     9 ms): its cost to the others is not in its own time;
    //   - the engine changed at every start and seek, while the pipeline filled.
    // Now, for a film (live streams keep their own rules):
    //   - from the first picture of a start or a seek, GRACE s with NATIVE4's engine only: nothing is changed in that
    //     time (what is missed is counted, and judged, as before), and the queue is measured: each pair's slack, the
    //     seconds from its first picture being ready to that picture's time;
    //   - Selection is admitted only for a source the console's runs showed it keeps up with (Prior: at most
    //     MAX_PIXEL_RATE pixels a second, no restoration, not a source larger than 1080p, which the processor decodes),
    //     and only when, at the end of the grace (or within QUEUE_WAIT s more), the last GRACE_PAIRS pairs in a row had at
    //     least ADMIT_SLACK pair periods of slack; else NATIVE4's engine for the rest of the video;
    //   - while Selection makes the pairs, it gives way to NATIVE4's engine early, before a picture is missed: a pair
    //     finished with less than DEMOTE_SLACK periods of slack, or two pairs in a row starting with less lead than
    //     Selection's time (mean + 2 deviations) plus DEMOTE_MARGIN periods;
    //   - back to Selection once, after HOLD s, only if NATIVE4's pairs kept that time plus ADMIT_SLACK periods of
    //     lead for PROMOTE_WINDOW s; a second step back keeps NATIVE4's engine for the rest of the video (no swinging).
    //     Nothing is ever made to measure Selection meanwhile (no probes: no cost to the others).
    // UI5: that kept every 1080p film on NATIVE4's engine, whose holes and torn edges a viewer sees though nothing is
    // dropped (tests/v7-film: torn edges 0.113 per mille of the pixels against Selection's 0.042, on hard clips), and one
    // short moment at the start cost a 800p film 30 s and more of it. The UI4A console run measured what Selection costs
    // since NATIVE5-FIX5 / UI4A: its choice 1.7 ms of the graphics processor a picture (800p; the drawing takes the same
    // as NATIVE4's), the workers 14-34 % busy at 1080p. So the measured room decides, not the source's size:
    //   - up to 1080p30 without restoration, up to 1080p25 with it;
    //   - Selection gives way at DEMOTE_SLACK as before a picture is missed, for HOLD_FIRST s; each time soon after it came
    //     back twice as long (at most HOLD_LONGEST), after a missed picture at least HOLD_MISSED. It comes back whenever
    //     NATIVE4's pairs had the room for PROMOTE_WINDOW s. The engines' pictures differ too little to be seen changing.
    // UI9: it gave way too late. The UI8A console run missed pictures in bursts (play-film-all 17, play-gpu-all 28,
    // play-50-restore 4, all passed before UI5), each just when Selection gave way: half a period of slack was left
    // then, while up to five Selection pairs of 189-345 ms were still being made and the queue behind them was empty.
    // So it gives way at DEMOTE_SLACK = 3 periods (125 ms of a 24 pictures a second film's half second), at the first
    // pair that starts short, and is only taken with more room than that. A model of the queue, fitted to that run
    // (60 s films, 400 of each): missed pictures a minute 6.8 -> 0.5 where everything is on, 2.2 -> 0.05 with
    // restoration, 4.8 -> 0.3 for action at 30, 0.5 -> 0 for a plain film, whose pairs Selection still makes to 79 %
    // (87 %). The console has to confirm it.
    class SelectGate {
    public:
        enum class State { Waiting, Grace, Selection, Held, Native4 };
        enum class Why { None, Admitted, PixelRate, Restoration, Large, Queue, Slack, Lead, Promoted, Missed, Busy };

        static constexpr double GRACE = 3;                     // s after the first picture of a start or a seek
        static constexpr int GRACE_PAIRS = 8;                  // pairs in a row with room, at the end of the grace
        static constexpr double QUEUE_WAIT = 9;                // s more to find them (a start that fills slowly)
        static constexpr double MAX_PIXEL_RATE = 1920.0 * 1088 * 30.5;        // 1080p30
        static constexpr double MAX_RESTORING_RATE = 1920.0 * 1088 * 25.5;    // 1080p25 with restoration
        static constexpr double ADMIT_SLACK = 3.5, ADMIT_RESTORING = 3.5;     // pair periods
        static constexpr double DEMOTE_SLACK = 3, DEMOTE_MARGIN = 3;
        static constexpr double HOLD_FIRST = 8, HOLD_MISSED = 30, HOLD_LONGEST = 120, PROMOTE_WINDOW = 2;
        static constexpr double SETTLED = 60;                  // s with Selection: the next hold is the first again
        static constexpr double WEIGHT = 1.0 / 8, SPREAD = 2;
        // UI6: NATIVE4's whole pairs (search, drawing, waits for the graphics processor) in pair periods, above which
        // Selection is not tried: the UI5A console run had film 1.6 and action 1.8 (Selection fits), ng17-neon 2.9 and
        // play-restore-60 3.7 (it missed pictures at once)
        static constexpr double BUSY_PERIODS = 2.4;
        static constexpr double FIRST_NEEDS = 0.2;             // s: Selection's time before it made any (measured: 0.14-0.24)

        struct Prior {
            double pixelRate = 0;      // the source's pixels a second (on the screen's time)
            bool restoring = false;    // restoration works on its pictures
            bool large = false;        // larger than 1080p (decoded by the processor, halved for the processing)
        };

        // a new video: everything as at the start
        void reset() {
            std::lock_guard<std::mutex> l(mutex);
            state = State::Waiting;
            why = Why::None;
            prior = Prior();
            graceUntil = heldUntil = calmSince = 0;
            gracePairs = 0;
            hold = HOLD_FIRST;
            selectingSince = 0;
            mean = deviation = whole = 0;
            n = wholes = admitted = demoted = 0;
        }

        // what the source is now (it may be known only after its first pictures: its rate)
        void setPrior(const Prior &p) {
            std::lock_guard<std::mutex> l(mutex);
            prior = p;
        }

        // a start or a seek: the first picture is shown at `now`; the prior of this source
        void restart(double now, const Prior &p) {
            std::lock_guard<std::mutex> l(mutex);
            prior = p;
            graceUntil = now + GRACE;
            gracePairs = 0;
            if (state != State::Native4) {
                state = State::Grace;   // "not for this source" stays
            }
        }

        // before the first picture of a start or a seek
        void waitFirst() {
            std::lock_guard<std::mutex> l(mutex);
            if (state != State::Native4) {
                state = State::Waiting;
            }
        }

        // the time passes (the grace's end, the hold's): Control::active() for every picture
        void tick(double now) {
            std::lock_guard<std::mutex> l(mutex);
            advance(now);
        }

        // whether Selection makes a film pair starting at `now` whose first picture is due in `lead` s (NaN: not known);
        // period: the seconds between its two source pictures on the screen
        bool choose(double now, double lead, double period) {
            std::lock_guard<std::mutex> l(mutex);
            advance(now);
            if (state == State::Selection && std::isfinite(lead) && period > 0 && n > 0) {
                const double needed = mean + SPREAD * deviation + DEMOTE_MARGIN * period;
                if (lead < needed) {
                    demote(now, Why::Lead);
                }
            }
            return state == State::Selection;
        }

        // a film pair whose first picture was made `took` s after its start (lead as given to choose()); selection: made
        // by Selection; warm: while the picture maker made its first checks (not Selection's own time)
        void done(double now, double took, double lead, double period, bool selection, bool warm) {
            std::lock_guard<std::mutex> l(mutex);
            if (!(took > 0) || !std::isfinite(took)) {
                return;
            }
            const bool known = std::isfinite(lead) && period > 0;
            const double slack = known ? lead - took : NAN;
            if (selection && !warm) {
                if (n == 0) {
                    mean = took;
                    deviation = took / 4;
                } else {
                    deviation += (std::fabs(took - mean) - deviation) * WEIGHT;
                    mean += (took - mean) * WEIGHT;
                }
                n++;
            }
            if (state == State::Grace && known) {
                gracePairs = slack >= room() * period ? gracePairs + 1 : 0;   // in a row
            } else if (state == State::Selection && selection && known && slack < DEMOTE_SLACK * period) {
                demote(now, Why::Slack);
            } else if (state == State::Held && !selection && known) {
                // Selection's time so far; before it made any: NATIVE4's and a period more
                const double needs = n > 0 ? mean + SPREAD * deviation : std::max(took + period, FIRST_NEEDS);
                if (lead < needs + room() * period) {
                    calmSince = now;   // not enough room for Selection's time
                }
            }
            advance(now);
        }

        // UI6: a film pair made by NATIVE4's engine took `seconds` from its start to its last picture
        void wholePair(double seconds, double period) {
            std::lock_guard<std::mutex> l(mutex);
            if (!(seconds > 0) || !(period > 0)) return;
            const double x = seconds / period;
            whole = wholes++ == 0 ? x : whole + (x - whole) * WEIGHT;
        }

        // a miss or a step down of the engine (Control's rule): Selection gives way as for too little slack
        void missed(double now) {
            std::lock_guard<std::mutex> l(mutex);
            if (state == State::Selection) {
                demote(now, Why::Missed);
            } else if (state == State::Held) {
                calmSince = now;
            }
        }

        State current() const {
            std::lock_guard<std::mutex> l(mutex);
            return state;
        }

        bool selecting() const {
            std::lock_guard<std::mutex> l(mutex);
            return state == State::Selection;
        }

        Why reason() const {
            std::lock_guard<std::mutex> l(mutex);
            return why;
        }

        // changes of the engine: to Selection (admitted or back), and back to NATIVE4's
        unsigned long long admissions() const {
            std::lock_guard<std::mutex> l(mutex);
            return admitted;
        }

        unsigned long long demotions() const {
            std::lock_guard<std::mutex> l(mutex);
            return demoted;
        }

        double estimate() const {
            std::lock_guard<std::mutex> l(mutex);
            return n == 0 ? 0 : mean + SPREAD * deviation;
        }

        static const char *whyText(Why w) {
            switch (w) {
                // i18n-exempt-begin: log text
                case Why::None: return "-";
                case Why::Admitted: return "admitted: the source is one Selection keeps up with and the queue had room";
                case Why::PixelRate: return "not admitted: more pixels a second than Selection keeps up with (above 1080p30)";
                case Why::Restoration: return "not admitted: restoration works on this source above 1080p25";
                case Why::Large: return "not admitted: larger than 1080p (the processor decodes it)";
                case Why::Queue: return "not yet admitted: the queue had too little room after the start";
                case Why::Slack: return "back to NATIVE4: a Selection pair finished too close to its time";
                case Why::Lead: return "back to NATIVE4: the ready pairs ran too short for Selection's time";
                case Why::Promoted: return "back to Selection: NATIVE4's pairs kept room for it";
                case Why::Busy: return "NATIVE4: its pairs already take most of the time there is";
                case Why::Missed: return "back to NATIVE4: a picture was missed while Selection ran";
                // i18n-exempt-end
            }
            return "";
        }

    private:
        double room() const { return prior.restoring ? ADMIT_RESTORING : ADMIT_SLACK; }   // pair periods

        bool busy() const { return wholes > 0 && whole > BUSY_PERIODS; }

        void demote(double now, Why w) {
            demoted++;
            if (now - selectingSince >= SETTLED) {
                hold = HOLD_FIRST;   // it ran well: a moment's load, not a source it cannot keep up with
            }
            if (w == Why::Missed) {
                hold = std::max(hold, HOLD_MISSED);
            }
            state = State::Held;
            why = w;
            heldUntil = now + hold;
            hold = std::min(2 * hold, HOLD_LONGEST);
            calmSince = now;
        }

        void select(double now, Why w) {
            why = w;
            state = State::Selection;
            admitted++;
            selectingSince = now;
        }

        void advance(double now) {
            if (state == State::Grace && now >= graceUntil) {
                if (prior.large) {
                    why = Why::Large;
                } else if (prior.restoring && prior.pixelRate > MAX_RESTORING_RATE) {
                    why = Why::Restoration;
                } else if (!(prior.pixelRate > 0) || prior.pixelRate > MAX_PIXEL_RATE) {
                    why = Why::PixelRate;
                } else if (busy()) {
                    if (now < graceUntil + QUEUE_WAIT) return;
                    why = Why::Busy;
                    state = State::Held;
                    heldUntil = calmSince = now;
                    return;
                } else if (gracePairs >= GRACE_PAIRS) {
                    select(now, Why::Admitted);
                    return;
                } else if (now < graceUntil + QUEUE_WAIT) {
                    return;   // still measuring (a start that fills slowly): NATIVE4's engine meanwhile
                } else {
                    why = Why::Queue;
                    state = State::Held;   // until the queue has room
                    heldUntil = calmSince = now;
                    return;
                }
                state = State::Native4;   // not for this source: NATIVE4's engine for the rest of the video
            } else if (state == State::Held && now >= heldUntil && now - calmSince >= PROMOTE_WINDOW && !busy()) {
                select(now, Why::Promoted);
            }
        }

        mutable std::mutex mutex;
        State state = State::Waiting;
        Why why = Why::None;
        Prior prior;
        double graceUntil = 0, heldUntil = 0, calmSince = 0;
        int gracePairs = 0;
        double hold = HOLD_FIRST, selectingSince = 0;
        double mean = 0, deviation = 0, whole = 0;   // whole: NATIVE4's pairs, in periods
        unsigned long long n = 0, wholes = 0, admitted = 0, demoted = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_SELECT_BUDGET_H
