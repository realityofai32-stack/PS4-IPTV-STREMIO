#include "moves.h"
#include "geometry.h"
#include "../platform/clock.h"
#include "../ui/widgets.h"

using namespace c2d;

namespace ui2 {

    void Appear::setShown(bool on) {
        const double now = clockx::monotonic();
        if (on) {
            if (!isVisible()) {
                setVisibility(Visibility::Visible);     // onUpdate sees it
            } else if (leaving) {
                way.go(1, now, length, ui::smoothScrolling());
            }
            leaving = false;
        } else if (isVisible() && !leaving) {
            if (ui::smoothScrolling() && seen) {
                leaving = true;
                way.go(0, now, FAST);
            } else {
                setVisibility(Visibility::Hidden);
            }
        }
        ui::keepMoving();
    }

    void Appear::again() {
        if (ui::smoothScrolling()) {
            way.snap(0);
            way.go(1, clockx::monotonic(), length);
            ui::keepMoving();
        }
    }

    void Appear::onUpdate() {
        const double now = clockx::monotonic();
        if (isVisible() != seen) {
            seen = isVisible();
            leaving = false;
            way.snap(1);
            if (seen) {
                again();
            }
        }
        if (!way.settled(now)) {
            ui::keepMoving();
        } else if (leaving) {
            setVisibility(Visibility::Hidden);
            leaving = seen = false;
            ui::keepMoving();
        }
        RectangleShape::onUpdate();
    }

    void Appear::onDraw(Transform &transform, bool draw) {
        const float t = way.value(clockx::monotonic());
        if (!draw || !isVisible() || t >= 1) {
            RectangleShape::onDraw(transform, draw);
            return;
        }
        Layer l;
        l.alpha = t;
        l.dx = std::round(x * (1 - t));
        l.dy = std::round(y * (1 - t));
        l.still = Layer::current().still;
        const LayerScope scope(l);
        RectangleShape::onDraw(transform, draw);
    }

    Appear *appear(C2DObject *parent, const FloatRect &rect, const Color &color, float dx, float dy, double seconds) {
        auto *a = new Appear(rect, dx, dy, seconds);
        a->setFillColor(color);
        a->setCornersRadius(color.a > 0 ? theme::corner() : 0);
        a->setCornerPointCount(8);
        if (parent != nullptr) {
            parent->add(a);
        }
        return a;
    }
}
