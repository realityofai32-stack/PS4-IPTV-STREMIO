// Small shapes.

#ifndef PS4IPTV_UI2_SHAPES_H
#define PS4IPTV_UI2_SHAPES_H

#include "cross2d/c2d.h"
#include "geometry.h"
#include "../ui/theme.h"

namespace ui2 {

    // The accent mark of what has the focus / of the open page: V7's slash. (x, y): the top left corner of its box
    inline c2d::ConvexShape *slash(c2d::C2DObject *parent, float x, float y) {
        auto *s = new c2d::ConvexShape(4);
        const float lean = SLASH_LEAN * SLASH_H / 2;
        s->setPoint(0, {lean, 0});
        s->setPoint(1, {SLASH_W + lean, 0});
        s->setPoint(2, {SLASH_W - lean, SLASH_H});
        s->setPoint(3, {-lean, SLASH_H});
        s->setFillColor(theme::accent());
        s->setPosition(x, y);
        parent->add(s);
        return s;
    }
}

#endif // PS4IPTV_UI2_SHAPES_H
