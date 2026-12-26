// How things come in (V7 Final r2): a page, a dialog or a panel is drawn a little beside its place and lighter, and
// reaches it in a fifth of a second. Nothing in the pages moves: whatever is drawn inside a LayerScope passes through
// App::draw with the scope's offset and opacity. Shapes that fill the whole picture keep their place (no edge shows).
//
// Entrance keeps the time. It counts what was drawn, at most 1/30 s a picture: a page whose first picture takes long to
// make does not lose its movement. All of it only with Settings' smooth scrolling on. Host-tested.

#ifndef PS4IPTV_UI2_LAYER_H
#define PS4IPTV_UI2_LAYER_H

#include "motion.h"

namespace ui2 {

    struct Layer {
        float alpha = 1, dx = 0, dy = 0;
        bool still = false;             // from section to section: the menu strip and the status line stay

        bool plain() const { return alpha >= 1 && dx == 0 && dy == 0; }

        // what is being drawn now is inside this one (main thread only)
        static Layer &current() {
            static Layer now;
            return now;
        }
    };

    // inside another one: both apply
    class LayerScope {
    public:
        explicit LayerScope(const Layer &l) : before(Layer::current()) {
            Layer &c = Layer::current();
            c.alpha = before.alpha * l.alpha;
            c.dx = before.dx + l.dx;
            c.dy = before.dy + l.dy;
            c.still = l.still;
        }

        ~LayerScope() { Layer::current() = before; }

        LayerScope(const LayerScope &) = delete;

        LayerScope &operator=(const LayerScope &) = delete;

    private:
        Layer before;
    };

    // nothing of the layers around it applies
    class LayerOutside {
    public:
        LayerOutside() : before(Layer::current()) { Layer::current() = Layer(); }

        ~LayerOutside() { Layer::current() = before; }

        LayerOutside(const LayerOutside &) = delete;

        LayerOutside &operator=(const LayerOutside &) = delete;

    private:
        Layer before;
    };

    class Entrance {
    public:
        static constexpr double MOST = 1.0 / 30;    // s a picture counts at most

        // from `dx`, `dy` beside its place, invisible (or `alpha`), after `wait`
        void begin(float dx, float dy, double seconds, double wait = 0, float alpha = 0) {
            x = dx, y = dy, from = alpha;
            length = seconds, delay = wait;
            passed = 0;
            last = -1;
            on = seconds > 0;
        }

        void end() { on = false; }

        bool running() const { return on; }

        // before every picture
        void step(double now) {
            if (!on) {
                return;
            }
            if (last >= 0 && now > last) {
                passed += std::min(MOST, now - last);
            }
            last = now;
            on = passed < delay + length;
        }

        Layer layer() const {
            Layer l;
            if (on) {
                const float t = ease((float) ((passed - delay) / length));
                l.alpha = from + (1 - from) * t;
                l.dx = std::round(x * (1 - t));
                l.dy = std::round(y * (1 - t));
            }
            return l;
        }

    private:
        float x = 0, y = 0, from = 0;
        double length = 0, delay = 0, passed = 0, last = -1;
        bool on = false;
    };
}

#endif // PS4IPTV_UI2_LAYER_H
