// What moves by itself while it is on screen: a box that comes and goes (HUD, message, panel), a colour on its way to
// another. They keep the app drawing until they rest (ui::keepMoving). By time; at once without smooth scrolling.

#ifndef PS4IPTV_UI2_MOVES_H
#define PS4IPTV_UI2_MOVES_H

#include <cmath>

#include "cross2d/c2d.h"
#include "layer.h"

namespace ui2 {

    inline c2d::Color mix(const c2d::Color &a, const c2d::Color &b, float t) {
        const auto at = [t](uint8_t x, uint8_t y) { return (uint8_t) std::lround((float) x + ((float) y - (float) x) * t); };
        return c2d::Color(at(a.r, b.r), at(a.g, b.g), at(a.b, b.b), at(a.a, b.a));
    }

    // a colour that crosses over to the next one
    class Tint {
    public:
        // true: it moves from now on; false: it is there already
        bool go(const c2d::Color &c, double now, bool animate) {
            if (!set || !animate) {
                set = true;
                from = to = c;
                way.snap(1);
                return false;
            }
            if (c == to) {
                return !way.settled(now);
            }
            from = value(now);
            to = c;
            way.snap(0);
            way.go(1, now, FAST);
            return true;
        }

        c2d::Color value(double now) const { return mix(from, to, way.value(now)); }

        bool settled(double now) const { return way.settled(now); }

    private:
        c2d::Color from, to;
        Glide way{1};
        bool set = false;
    };

    // a box that fades and slides in from (dx, dy) beside its place, and out again; its children with it
    class Appear : public c2d::RectangleShape {
    public:
        Appear(const c2d::FloatRect &rect, float dx, float dy, double seconds = PANEL) : RectangleShape(rect), x(dx), y(dy), length(seconds) {}

        // made visible in any way it comes in; setShown(false) lets it go out before it is hidden (setVisibility: at once)
        void setShown(bool on);

        bool isShown() { return isVisible() && !leaving; }

        void again();       // comes in once more: something else stands in it

        void onUpdate() override;

        void onDraw(c2d::Transform &transform, bool draw) override;

    private:
        float x, y;
        double length;
        bool seen = false, leaving = false;
        Glide way;
    };

    Appear *appear(c2d::C2DObject *parent, const c2d::FloatRect &rect, const c2d::Color &color, float dx, float dy, double seconds = PANEL);

    // the menu strip and the status line: from section to section they stay while the page around them comes in
    class Still : public c2d::RectangleShape {
    public:
        explicit Still(const c2d::FloatRect &rect) : RectangleShape(rect) {}

        void onDraw(c2d::Transform &transform, bool draw) override {
            if (draw && Layer::current().still) {
                const LayerOutside outside;
                RectangleShape::onDraw(transform, draw);
            } else {
                RectangleShape::onDraw(transform, draw);
            }
        }
    };
}

#endif // PS4IPTV_UI2_MOVES_H
