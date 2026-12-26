// Line icons of the V7 design (design-references/): navigation sections, buttons, the player's controls. One stroke
// language everywhere: rounded strokes on a 24-unit grid, scaled to the drawn size, in one colour (setColor follows the
// control's state). Built from libcross2d shapes (strokes are thin rounded rectangles, fills convex shapes): no
// textures, no fonts.

#ifndef PS4IPTV_UI_PICTOGRAM_H
#define PS4IPTV_UI_PICTOGRAM_H

#include <algorithm>

#include <vector>

#include "cross2d/c2d.h"

namespace ui2 {
    namespace raster {
        class Canvas;
    }
}

namespace ui {

    enum class Pict {
        None,
        Home,
        LiveTv,
        Movies,
        Series,
        Folder,
        Discover,
        Search,
        Star,
        StarFilled,
        Download,
        Settings,
        Play,
        Pause,
        Check,
        ChevronRight,
        Replay10,
        Forward10,
        Audio,
        Subtitles,
        Picture,
        Plus,
        Trash,
        User,
        Restart,
        Info
        , Source, Alert, Bolt, Peers, Ask, Link, Compass, Sliders, Disc, Usb, Net, Film, List, More   // V7's interface (src/ui2)
    };

    class Pictogram : public c2d::RectangleShape {
    public:
        // size: the drawn box (square); stroke: the line width in px (0 = size / 13)
        Pictogram(Pict kind, float size, c2d::Color color, float stroke = 0);

        void setColor(const c2d::Color &color);

        Pict kind() const { return what; }

        // where its drawing starts and how wide it is inside the box: what is aligned to an edge or centred is what is seen
        float inkLeft() const { return inkTo > inkFrom ? inkFrom : 0; }

        float inkWidth() const { return inkTo > inkFrom ? inkTo - inkFrom : getSize().x; }

    private:
        void line(float x0, float y0, float x1, float y1);

        void polyline(const std::vector<c2d::Vector2f> &points, bool closed = false);

        void arc(float cx, float cy, float r, float fromDeg, float toDeg, int segments);

        void filled(const std::vector<c2d::Vector2f> &points);

        void ring(float cx, float cy, float r);

        void text(const char *s, float cx, float cy, float height);

        c2d::Vector2f at(float x, float y) const { return {x * unit, y * unit}; }

        Pict what;
        float unit;
        float stroke;
        std::vector<c2d::Shape *> fills;     // coloured by their fill
        std::vector<c2d::Shape *> outlines;  // coloured by their outline
        std::vector<c2d::C2DObject *> texts;
        // the strokes go into one picture with soft edges (ui2/smooth.h), drawn once for every kind,
        // size and line width; `canvas` is there only while it is drawn
        bool soft = false;
        ui2::raster::Canvas *canvas = nullptr;
        c2d::RectangleShape *ink = nullptr;
        float inkFrom = 1000, inkTo = -1000;

        void covers(float x, float half) {
            inkFrom = std::min(inkFrom, x - half);
            inkTo = std::max(inkTo, x + half);
        }
    };
}

#endif // PS4IPTV_UI_PICTOGRAM_H
