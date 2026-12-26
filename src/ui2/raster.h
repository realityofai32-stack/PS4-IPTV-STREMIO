// Soft-edged shapes as coverage (host-testable, no graphics calls): V7's icons, key symbols and rounded
// corners. The renderer paints a pixel fully or not at all (its centre is inside a triangle or it is not); these masks
// carry how much of each pixel a shape covers and are drawn as textures in the wanted colour, one texel a pixel.
//
// Everything drawn on one Canvas is one shape: strokes that meet or cross leave no seam, whatever their opacity.

#ifndef PS4IPTV_UI2_RASTER_H
#define PS4IPTV_UI2_RASTER_H

#include <cstdint>
#include <vector>

namespace ui2 {
    namespace raster {

        struct Point {
            float x, y;
        };

        class Canvas {
        public:
            Canvas(int width, int height);

            void stroke(Point a, Point b, float width);                                  // round ends

            void arc(Point centre, float radius, float fromDeg, float toDeg, float width);   // clockwise from 3 o'clock, round ends

            void ring(Point centre, float radius, float width);                          // radius: the middle of the line

            void fill(const std::vector<Point> &polygon, float rounding = 0);            // any simple polygon; corners rounded outwards

            void box(float x, float y, float w, float h, float radius);

            void hollow(float x, float y, float w, float h, float radius, float width);  // the line lies inside the box

            int width() const { return w; }

            int height() const { return h; }

            std::vector<uint8_t> coverage() const;                                       // 0..255, row after row

        private:
            template<typename Distance>
            void add(float x0, float y0, float x1, float y1, Distance distance);

            int w, h;
            std::vector<float> away;   // px from each pixel's centre to the nearest edge, negative inside
        };

        // A coordinate of a straight stroke moved so that both of its edges lie between pixels; the same distance on both
        // sides of the middle (`size` / 2), so that what is drawn symmetrically stays symmetrical
        float crisp(float at, float size, float width);

        // ------------------------------------------------------------------ what the renderer is asked to draw
        // The outline of a shape as libcross2d hands it over: is it an upright box with round corners, or a circle?
        struct Rounded {
            float x = 0, y = 0, w = 0, h = 0, radius = 0;
            bool is = false;
        };

        // corners: the points of a RectangleShape with a corner radius, or of a CircleShape, in their order
        Rounded rounded(const Point *corners, int count);

        // One rectangle of a box drawn from a mask: the place on screen, and in the mask in texels
        struct Patch {
            float x0, y0, x1, y1, u0, v0, u1, v1;
        };

        // the side of a square mask that serves every box of this corner radius (and line width; 0 = filled)
        int maskSide(float radius, float width);

        // a box (whole pixels) cut into at most nine rectangles; a hollow one has no middle. Returns how many
        int patches(const Rounded &box, float width, Patch out[9]);

        // a small convex shape with soft edges: triangles of which the first corner of each three ... `inside` 1 = the
        // shape's colour, 0 = transparent. Edges that already lie between pixels stay as they are.
        struct Soft {
            float x, y;
            bool inside;
        };

        void soften(const Point *corners, int count, std::vector<Soft> &triangles);
    }
}

#endif // PS4IPTV_UI2_RASTER_H
