// A lit theme's page (ui/looks.h, Light): light on a dark ground, as pixels. Painted when a theme is chosen and then drawn
// as a picture. UI7: no drawn scenery any more - one large, quiet movement of light a theme, darkest where the page's title
// stands (upper left), as the grounds of the players people like are.
//
// Most of them move: `phase` 0 .. 1 is one round. The app paints KEYS pictures of a round once and lets each become the
// next (ui/components.cpp, Living): on the graphics side one more picture a frame, nothing is worked out while it moves.
// What has a sharp edge (the rim, the hills) stays where it is; only its light goes along it.
//
// Slow changes over a large picture show steps on a TV: every pixel is dithered. No pixel is brighter than the theme's
// words can stand on. Host-tested (tests/host/test_ground.cpp).

#ifndef PS4IPTV_UI2_GROUND_H
#define PS4IPTV_UI2_GROUND_H

#include <atomic>

#include "../ui/looks.h"

namespace ui2 {
    namespace ground {

        struct Colour {
            float r, g, b;      // 0 .. 255
        };

        constexpr int KEYS = 8;             // pictures of one round
        constexpr double ROUND = 56;        // s; slow: it is felt more than seen
        constexpr int W = 960, H = 540;     // a whole page's picture: there is no detail finer than two pixels of the screen

        // this theme's light moves
        inline bool moves(palette::Light l) {
            return l != palette::Light::None && l != palette::Light::Planes && l != palette::Light::Cover;
        }

        class Shade {
        public:
            // edge: how soft a sharp line is, in parts of the page's height (a pixel of the picture)
            explicit Shade(const palette::Look &look, float phase = 0, float edge = 0.002f);

            // the page at (x, y), parts of its width and height 0 .. 1
            Colour at(float x, float y) const;

            // points of it this close together are enough, in parts of the page's height
            float detail() const;

        private:
            Colour draw(float x, float y) const;

            palette::Light light;
            float cs, sn;                   // where the round is
            float soft;
            float knee, most;               // luminance: held back from the first on, never over the second
            Colour ground, a, b, c, d;
        };

        // w x h pixels, R G B A, `pitch` bytes a row; stop: given up early
        void paint(const palette::Look &look, int w, int h, uint8_t *pixels, int pitch, float phase = 0,
                   const std::atomic<bool> *stop = nullptr);
    }
}

#endif // PS4IPTV_UI2_GROUND_H
