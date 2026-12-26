// Soft edges for what V7's interface draws (raster.h). Two ways in:
//   draw()   every shape on its way to the renderer (App::draw): boxes with round corners, circles and their outlines are
//            drawn from a mask, small slanted shapes (the slash) with a soft band along their edges. Nothing in the pages
//            changes for it; fewer triangles are drawn than before.
//   Ink      an icon or a symbol: drawn once, kept, coloured where it is used
//
// Main thread only. The masks stay until the app ends (some dozens, a few KiB each).

#ifndef PS4IPTV_UI2_SMOOTH_H
#define PS4IPTV_UI2_SMOOTH_H

#include <functional>
#include <string>

#include "cross2d/c2d.h"
#include "layer.h"
#include "raster.h"

namespace ui2 {
    namespace smooth {

        using Sink = std::function<void(c2d::VertexArray *, const c2d::Transform &, c2d::Texture *)>;

        // true: drawn through `sink`; false: not a shape for this (the caller draws it as it is)
        bool draw(c2d::VertexArray &shape, const c2d::Transform &transform, c2d::Texture *texture, const Sink &sink);

        // soft light around a box, nothing on it: `reach` px far
        void halo(const c2d::FloatRect &box, float radius, float reach, const c2d::Color &colour, const c2d::Transform &transform, const Sink &sink);

        // the shape beside its place and lighter (layer.h); one that fills the picture stays at its place
        void shift(c2d::VertexArray &shape, const c2d::Transform &transform, c2d::Texture *texture, const Layer &layer, const Sink &sink);
    }

    // A mask in one colour: `paint` draws it the first time `key` is asked for. The box may be larger than what is laid
    // out (`margin` on every side): round ends reach a little over an icon's own box.
    class Ink : public c2d::RectangleShape {
    public:
        Ink(const std::string &key, int width, int height, const std::function<void(raster::Canvas &)> &paint, c2d::Color color);

        static bool known(const std::string &key);   // drawn before: `paint` will not be asked
    };
}

#endif // PS4IPTV_UI2_SMOOTH_H
