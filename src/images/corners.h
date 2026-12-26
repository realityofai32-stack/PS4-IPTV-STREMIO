// The colours of a picture's four corners, for a page lit by the title in focus (ui/looks.h, Light::Cover): of each
// quarter its liveliest colour rather than its average, which is a grey-brown for most posters; then brought down to a
// light a page can have, with its hue kept and its strength held between a hint and a glow. Upper left, upper right,
// lower left, lower right. Worked out where the picture is decoded, from some thousand of its pixels.
// Host-tested (tests/host/test_ground.cpp).

#ifndef PS4IPTV_IMAGES_CORNERS_H
#define PS4IPTV_IMAGES_CORNERS_H

#include <algorithm>
#include <array>
#include <cstdint>

#include "../ui/tones.h"

namespace images {

    using Corners = std::array<palette::Rgba, 4>;      // alpha 0: none

    inline Corners cornersOf(const uint8_t *rgba, int w, int h, int pitch) {
        Corners out{};
        if (rgba == nullptr || w < 8 || h < 8) {
            return out;
        }
        const int across = std::min(24, w / 2), down = std::min(24, h / 2);
        for (int q = 0; q < 4; q++) {
            const int x0 = q % 2 ? w - w / 2 : 0, y0 = q >= 2 ? h - h / 2 : 0;
            double sum[3] = {0, 0, 0}, all = 0;
            for (int j = 0; j < down; j++) {
                for (int i = 0; i < across; i++) {
                    const uint8_t *p = rgba + (size_t) (y0 + j * (h / 2) / down) * (size_t) pitch + (size_t) (x0 + i * (w / 2) / across) * 4;
                    const int most = std::max({p[0], p[1], p[2]}), least = std::min({p[0], p[1], p[2]});
                    // strong colours lead; black bars and burnt out skies say little
                    const double lively = (most - least) / 255.0, weight = (0.02 + lively * lively) * (most > 24 ? 1 : 0.05) * p[3] / 255.0;
                    for (int k = 0; k < 3; k++) sum[k] += weight * palette::tones::linear(p[k]);
                    all += weight;
                }
            }
            if (all <= 0) {
                continue;
            }
            const palette::Rgba mean = palette::rgb(palette::tones::level(sum[0] / all), palette::tones::level(sum[1] / all), palette::tones::level(sum[2] / all));
            palette::tones::Lch c = palette::tones::lch(mean);
            c.c = c.c < 0.012 ? c.c : std::max(0.035, std::min(0.105, c.c * 0.9));
            c.l = 0.235 + 0.135 * std::max(0.0, std::min(1.0, c.l));
            double rgb[3];
            while (!palette::tones::rgbOf(c, rgb) && c.c > 0.005) {
                c.c *= 0.92;
            }
            out[(size_t) q] = palette::rgb(palette::tones::level(rgb[0]), palette::tones::level(rgb[1]), palette::tones::level(rgb[2]));
        }
        return out;
    }
}

#endif // PS4IPTV_IMAGES_CORNERS_H
