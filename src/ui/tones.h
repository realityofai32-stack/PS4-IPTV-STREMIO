// A theme's colour, chosen within it (Settings > Appearance > Theme): UI7: one choice a theme. A neutral theme (V7, black,
// the titles' light) takes one of the accents; the others turn as a whole, surfaces, light and accent.
//
// Another colour keeps every surface's and every letter's brightness as WCAG measures it, to a level or so of 8 bits: what
// is readable in the theme's own colours is as readable in every other one (tests/host/test_tones.cpp checks them all).
// Only the hue turns (in OKLCH, whose hue and strength are even to the eye); lights and accents far from the ground's
// colour (a warm lamp over red velvet, the sun of a sunset) keep theirs, so the theme stays the theme.

#ifndef PS4IPTV_UI_TONES_H
#define PS4IPTV_UI_TONES_H

#include <algorithm>
#include <cmath>

#include "looks.h"

namespace palette {

    struct Tone {
        const char *key;            // settings.json value
        const char *nameKey;
        float hue;                  // degrees of OKLCH; < 0: no colour (greys)
    };

    constexpr Tone TONES[] = {
            {"blue", "appearance.accent.blue", 259},
            {"cyan", "appearance.accent.cyan", 222},
            {"teal", "appearance.accent.teal", 188},
            {"green", "appearance.accent.green", 152},
            {"gold", "theme.tone.gold", 88},
            {"orange", "appearance.accent.orange", 55},
            {"red", "appearance.accent.red", 22},
            {"magenta", "appearance.accent.magenta", 345},
            {"purple", "appearance.accent.purple", 303},
            {"grey", "theme.tone.grey", -1},
    };
    constexpr int TONE_COUNT = (int) (sizeof(TONES) / sizeof(TONES[0]));
    constexpr int OWN_TONE = -1;

    // index of a settings key, OWN_TONE when unknown
    inline int toneIndex(const char *key) {
        for (int i = 0; i < TONE_COUNT; i++) {
            if (key && std::strcmp(TONES[i].key, key) == 0) {
                return i;
            }
        }
        return OWN_TONE;
    }

    namespace tones {

        struct Lch {
            double l, c, h;         // h in degrees
        };

        inline double linear(uint8_t v) {
            const double s = v / 255.0;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        }

        inline Lch lch(Rgba x) {    // Ottosson's OKLab
            const double r = linear(x.r), g = linear(x.g), b = linear(x.b);
            const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b),
                    m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b),
                    s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
            const double a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s, bb = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
            double h = std::atan2(bb, a) * 180 / 3.14159265358979;
            return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, std::hypot(a, bb), h < 0 ? h + 360 : h};
        }

        // false: not a colour sRGB has
        inline bool rgbOf(const Lch &x, double out[3]) {
            const double a = x.c * std::cos(x.h * 3.14159265358979 / 180), b = x.c * std::sin(x.h * 3.14159265358979 / 180);
            const double l = std::pow(x.l + 0.3963377774 * a + 0.2158037573 * b, 3), m = std::pow(x.l - 0.1055613458 * a - 0.0638541728 * b, 3),
                    s = std::pow(x.l - 0.0894841775 * a - 1.2914855480 * b, 3);
            out[0] = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
            out[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
            out[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
            bool in = true;
            for (int i = 0; i < 3; i++) {
                in = in && out[i] >= -1e-6 && out[i] <= 1 + 1e-6;
                out[i] = std::max(0.0, std::min(1.0, out[i]));
            }
            return in;
        }

        inline uint8_t level(double v) {
            const double s = v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
            return (uint8_t) std::lround(255 * std::max(0.0, std::min(1.0, s)));
        }

        // the colour of this hue and strength (weaker where sRGB has none so strong) that is as bright as `like`
        inline Rgba asBright(Rgba like, double chroma, double hue) {
            const double want = luminance(like);
            double from = 0, to = 1, c[3] = {0, 0, 0};
            for (int i = 0; i < 18; i++) {
                const double l = (from + to) / 2;
                double strong = chroma, weak = 0;
                if (!rgbOf({l, strong, hue}, c)) {
                    for (int k = 0; k < 10; k++) {
                        const double mid = (strong + weak) / 2;
                        (rgbOf({l, mid, hue}, c) ? weak : strong) = mid;
                    }
                    rgbOf({l, weak, hue}, c);
                }
                (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2] < want ? from : to) = l;
            }
            return {level(c[0]), level(c[1]), level(c[2]), like.a};
        }

        // a light's: never brighter than `like`, and not so bright that sRGB has only a pale colour of this hue (a red light
        // as bright as an orange one is pink)
        inline Rgba asLight(Rgba like, double chroma, double hue) {
            double fullest = 0, at = 1, c[3];
            for (int i = 20; i < 95; i++) {
                double weak = 0, strong = 0.4;
                for (int k = 0; k < 9; k++) {
                    const double mid = (strong + weak) / 2;
                    (rgbOf({i / 100.0, mid, hue}, c) ? weak : strong) = mid;
                }
                if (weak > fullest) {
                    fullest = weak;
                    at = i / 100.0;
                }
            }
            const Rgba same = asBright(like, chroma, hue);
            const Lch is = lch(same);
            if (is.l <= at || is.c >= chroma * 0.97) {
                return same;
            }
            rgbOf({at, std::min(chroma, fullest), hue}, c);
            return {level(c[0]), level(c[1]), level(c[2]), like.a};
        }

        inline double apart(double a, double b) {
            const double d = std::fabs(std::fmod(a - b + 540, 360) - 180);
            return d;
        }

        // turns with the ground when it is of the ground's colour (or of none), else stays; least: a grey thing's strength
        struct Turn {
            double from, to;        // hues; to < 0: greys
            bool plain;             // the ground has no colour of its own to compare with

            Rgba operator()(Rgba x, double least, bool light = false) const {
                const Lch c = lch(x);
                if (to < 0) {
                    return asBright(x, 0, 0);
                }
                const double strong = std::max(c.c, least), hue = plain || c.c < 0.03 ? to : c.h + (to - from);
                return light ? asLight(x, strong, hue) : asBright(x, strong, hue);
            }

            bool moves(Rgba x) const {
                const Lch c = lch(x);
                return !plain && c.c >= 0.03 && apart(c.h, from) < 62;
            }
        };
    }

    // `base` in another colour; OWN_TONE: as it is
    inline Look toned(const Look &base, int tone) {
        if (tone < 0 || tone >= TONE_COUNT) {
            return base;
        }
        Look l = base;
        const tones::Lch ground = tones::lch(base.surfaceElevated);
        const tones::Turn turn{ground.h, TONES[tone].hue, ground.c < 0.02};
        // a neutral theme's surfaces take a little of the colour, a coloured one's keep their own strength
        const double least = 0.026;
        for (Rgba *c: {&l.background, &l.surface, &l.card, &l.surfaceElevated, &l.cardHover, &l.logoTile, &l.divider, &l.panel, &l.keyName,
                       &l.overlay, &l.switchOff, &l.accent.muted, &l.accent.focus}) {
            *c = turn(*c, least);
        }
        for (Rgba *c: {&l.textPrimary, &l.textSecondary, &l.textMuted, &l.textOnLight, &l.accent.onAccent, &l.plate, &l.switchKnobOff}) {
            *c = turn(*c, 0);
        }
        for (Rgba &x: l.inks) {
            if (x.a > 0 && (turn.plain || turn.moves(x))) {
                x = turn(x, 0.07, true);
            }
        }
        if (turn.moves(l.accent.accent)) {
            for (Rgba *c: {&l.accent.accent, &l.accent.text, &l.focusLit, &l.plateLit}) {
                *c = turn(*c, 0);
            }
            if (turn.moves(l.accent.glow)) {
                l.accent.glow = turn(l.accent.glow, 0);
            }
        }
        return l;
    }

    // a theme as it is worn, in the colour chosen for it: a neutral one with an accent of the presets, the others turned as
    // a whole (< 0: their own)
    inline Look dressed(int look, int tone, int accent) {
        const int i = look >= 0 && look < LOOK_COUNT ? look : DEFAULT_LOOK;
        if (!LOOKS[i].neutral()) {
            return toned(LOOKS[i], tone);
        }
        Look l = LOOKS[i];
        if (accent < 0 || accent >= ACCENT_COUNT) {
            return l;
        }
        const Accent &a = ACCENTS[accent];
        if (i == DEFAULT_LOOK) {
            l.accent = a;           // the presets are made for V7's own page: with their surfaces
            return l;
        }
        // on another ground a chosen accent keeps to the small things; the raised surfaces are the theme's
        l.accent.key = a.key;
        l.accent.nameKey = a.nameKey;
        l.accent.accent = a.accent;
        l.accent.text = a.text;
        l.accent.onAccent = a.onAccent;
        l.accent.glow = a.glow;
        if (l.lit()) {              // the light on the focused row and button is the accent's
            const tones::Lch c = tones::lch(a.accent);
            l.focusLit = tones::asBright(l.focusLit, std::min(c.c, 0.05), c.h);
            l.plateLit = tones::asBright(l.plateLit, std::min(c.c, 0.05), c.h);
        }
        return l;
    }
}

#endif // PS4IPTV_UI_TONES_H
