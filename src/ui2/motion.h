// V7's movements (host-testable): by time, never by frames. A new target starts from where the thing is
// drawn now, so nothing queues up and a press never waits for a movement. Lists and the focus plate use Follow; Glide is
// for what opens and closes (the side menu).

#ifndef PS4IPTV_UI2_MOTION_H
#define PS4IPTV_UI2_MOTION_H

#include <algorithm>
#include <cmath>

namespace ui2 {

    constexpr double FAST = 0.12;    // focus, labels
    constexpr double PANEL = 0.20;   // the side menu, panels

    // cubic-bezier(0.2, 0.76, 0.25, 1): quick to answer, soft at its end
    inline float ease(float x) {
        if (x <= 0) return 0;
        if (x >= 1) return 1;
        auto bezier = [](float t, float a, float b) {
            const float u = 1 - t;
            return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
        };
        float lo = 0, hi = 1, t = x;
        for (int i = 0; i < 18; i++) {   // x(t) only grows: halving finds it
            t = (lo + hi) / 2;
            (bezier(t, 0.2f, 0.25f) < x ? lo : hi) = t;
        }
        return bezier(t, 0.76f, 1.0f);
    }

    class Glide {
    public:
        Glide() : Glide(0) {}

        explicit Glide(float at) : from(at), to(at) {}

        // moves to `target` in `seconds`, from where it is at `now`; animate false (reduced motion): at once
        void go(float target, double now, double seconds, bool animate = true) {
            if (target == to && (animate || settled(now))) {
                return;
            }
            from = animate ? value(now) : target;
            to = target;
            start = now;
            length = animate ? seconds : 0;
        }

        void snap(float v) {
            from = to = v;
            length = 0;
        }

        float value(double now) const {
            return settled(now) ? to : from + (to - from) * ease((float) ((now - start) / length));
        }

        float target() const { return to; }

        bool settled(double now) const { return length <= 0 || now >= start + length || from == to; }

    private:
        float from, to;
        double start = 0, length = 0;
    };

    // Follows a target that keeps changing (rows under a held key, the focus plate): starts softly, ends softly, keeps
    // its speed when the target moves on. Used where scroll::Smooth was: that one covers most of the way in its first
    // picture when the screen rested before the press (its step is as long as the rest, up to 0.1 s), which is seen as a
    // jump. Here the first picture after a rest counts as one picture.
    struct Follow {
        static constexpr double LONGEST = 1.0 / 30;     // s a single picture may count for
        static constexpr double ROWS = 21, FOCUS = 30;  // per second: 90 % of the way in 0.19 s / 0.13 s

        float pos = 0;

        void step(float target, double dt, double rate = ROWS, float maxLag = 1.6f, float near = 0.002f) {
            dt = std::max(0.0, std::min(dt, LONGEST));
            double away = (double) pos - target;
            away = std::max(-(double) maxLag, std::min((double) maxLag, away));
            const double e = std::exp(-rate * dt), t = (speed + rate * away) * dt;
            speed = (speed - rate * t) * e;
            away = (away + t) * e;
            pos = target + (float) away;
            if (std::fabs(away) < near && std::fabs(speed) < near * rate) {
                snap(target);
            }
        }

        void snap(float target) {
            pos = target;
            speed = 0;
        }

        bool settled(float target) const { return pos == target && speed == 0; }

    private:
        double speed = 0;
    };

    // A page that just opened takes no Cross for a moment: a second press meant for the page before does not choose here.
    // Every other button works at once.
    class OpenGuard {
    public:
        static constexpr double SECONDS = 0.2;

        void opened(double now) { until = now + SECONDS; }

        bool holds(double now) const { return now < until; }

    private:
        double until = 0;
    };
}

#endif // PS4IPTV_UI2_MOTION_H
