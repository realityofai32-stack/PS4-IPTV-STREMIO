// The themes of V7 Player (Settings > Appearance > Theme): a whole look each - the ground, every surface on it, the text,
// the focused plate, the accent with its light, the letters' tiles and how round the corners are. The first is V7's own
// (ui/palette.h, unchanged); a saved name this build does not know falls back to it.
//
// UI7: the others differ by light and material, not by scenery: one quiet movement of light each (ui2/ground.h), their own
// surfaces and corners; one typeface, one focus, one mark - V7's - in all of them (only the picture house has a serif for its
// titles). Every theme has one choice of colour (ui/tones.h). V7's own and pure black stay flat.
// Host-testable: tests/host/test_theme.cpp checks every theme's text and focus on every one of its surfaces.

#ifndef PS4IPTV_UI_LOOKS_H
#define PS4IPTV_UI_LOOKS_H

#include "palette.h"

namespace palette {

    // what light does on a theme's page (ui2/ground.cpp); inks: its four colours
    enum class Light : uint8_t {
        None,           // a flat page
        Drift,          // large lights that go past each other
        Silk,           // long folds of cloth
        Heat,           // a fire below the picture
        Beam,           // the projector over the last row
        Rim,            // light from behind a great round edge
        Evening,        // the last light on soft hills
        Planes,         // light on brushed metal
        Cover           // the colours of the title in focus
    };

    // the face of the titles (ui/text.h, titleFace)
    enum class Face : uint8_t {
        V7, Playfair, COUNT
    };

    struct Look {
        const char *key;            // settings.json value
        const char *nameKey, *descKey;
        // darkest to lightest, as palette.h's
        Rgba background, surface, card, surfaceElevated, cardHover, logoTile, divider, panel, keyName;
        Rgba plate;                 // the focused button, key, mark; its text is textOnLight
        Rgba textStrong, textPrimary, textSecondary, textMuted, textOnLight;
        Rgba overlay;               // over video
        Rgba switchOff, switchKnobOff;
        Rgba monogram[8];
        float corner;               // px: plates, tiles, fields
        Accent accent;              // its own accent
        Light light;
        Rgba inks[4];
        float ringLight;            // light around the focused picture, 0 .. 1
        Rgba focusLit, plateLit;    // the focused row's and the focused button's left end (alpha 0: one colour)
        Face face;

        constexpr bool lit() const { return light != Light::None; }

        // its colour is one of the accents on neutral surfaces (V7, black, the titles' own light); the others turn as a
        // whole (ui/tones.h)
        constexpr bool neutral() const { return light == Light::None || light == Light::Cover; }
    };

    constexpr Look LOOKS[] = {
            // V7's own: neutral, near-black, silver
            {"v7", "theme.v7", "theme.v7.desc",
             BACKGROUND, SURFACE, CARD, SURFACE_ELEVATED, CARD_HOVER, LOGO_TILE, DIVIDER, PANEL, KEY_NAME,
             PLATE,
             TEXT_STRONG, TEXT_PRIMARY, TEXT_SECONDARY, TEXT_MUTED, TEXT_ON_LIGHT,
             OVERLAY,
             SWITCH_OFF, SWITCH_KNOB_OFF,
             {MONOGRAM[0], MONOGRAM[1], MONOGRAM[2], MONOGRAM[3], MONOGRAM[4], MONOGRAM[5], MONOGRAM[6], MONOGRAM[7]},
             4, ACCENTS[DEFAULT_ACCENT],
             Light::None, {rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), rgb(0, 0, 0, 0)}, 0, rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), Face::V7},
            // pure black: nothing glows around the picture (OLED, a dark room)
            {"black", "theme.black", "theme.black.desc",
             rgb(0, 0, 0), rgb(13, 13, 13), rgb(16, 16, 16), rgb(23, 23, 23), rgb(44, 44, 44), rgb(46, 46, 46), rgb(30, 30, 30), rgb(6, 6, 6, 248), rgb(36, 36, 36),
             rgb(244, 244, 244),
             rgb(255, 255, 255), rgb(238, 238, 238), rgb(178, 178, 178), rgb(130, 130, 130), rgb(12, 12, 12),
             rgb(0, 0, 0, 232),
             rgb(58, 58, 58), rgb(190, 190, 190),
             {rgb(38, 46, 60), rgb(54, 44, 66), rgb(30, 56, 56), rgb(62, 48, 38), rgb(60, 38, 46), rgb(38, 52, 40), rgb(46, 48, 62), rgb(32, 52, 68)},
             0, {"black", "theme.black", rgb(236, 236, 236), rgb(222, 222, 222), rgb(40, 40, 40), rgb(36, 36, 36), rgb(12, 12, 12), rgb(255, 255, 255)},
             Light::None, {rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), rgb(0, 0, 0, 0)}, 0, rgb(0, 0, 0, 0), rgb(0, 0, 0, 0), Face::V7},
            // the title in focus lights the page (UI7): neutral surfaces, so that every film fits
            {"cover", "theme.cover", "theme.cover.desc",
             rgb(9, 10, 12), SURFACE, CARD, SURFACE_ELEVATED, CARD_HOVER, LOGO_TILE, DIVIDER, PANEL, KEY_NAME,
             PLATE,
             TEXT_STRONG, TEXT_PRIMARY, TEXT_SECONDARY, TEXT_MUTED, TEXT_ON_LIGHT,
             OVERLAY,
             SWITCH_OFF, SWITCH_KNOB_OFF,
             {MONOGRAM[0], MONOGRAM[1], MONOGRAM[2], MONOGRAM[3], MONOGRAM[4], MONOGRAM[5], MONOGRAM[6], MONOGRAM[7]},
             8, ACCENTS[DEFAULT_ACCENT],
             Light::Cover, {rgb(28, 40, 58), rgb(52, 62, 92), rgb(20, 34, 42), rgb(64, 48, 58)}, 0.2, rgb(52, 54, 60), rgb(214, 219, 228), Face::V7},
            // a clear night: ink blue, a light far away, violet below it
            {"midnight", "theme.midnight", "theme.midnight.desc",
             rgb(8, 10, 24), rgb(20, 24, 44), rgb(24, 28, 49), rgb(32, 37, 60), rgb(52, 58, 87), rgb(57, 62, 82), rgb(39, 44, 65), rgb(14, 18, 38, 246), rgb(44, 50, 74),
             rgb(236, 240, 254),
             rgb(255, 255, 255), rgb(234, 236, 245), rgb(191, 197, 218), rgb(155, 161, 185), rgb(14, 18, 38),
             rgb(3, 4, 16, 232),
             rgb(61, 67, 90), rgb(194, 200, 221),
             {rgb(50, 70, 107), rgb(76, 62, 101), rgb(21, 77, 100), rgb(63, 66, 106), rgb(86, 58, 93), rgb(5, 79, 93), rgb(60, 67, 107), rgb(36, 74, 104)},
             10, {"midnight", "theme.midnight", rgb(122, 162, 247), rgb(164, 192, 255), rgb(43, 49, 79), rgb(40, 46, 78), rgb(14, 18, 38), rgb(125, 207, 255)},
             Light::Drift, {rgb(30, 58, 164), rgb(88, 50, 176), rgb(15, 33, 92), rgb(58, 112, 214)}, 0.28, rgb(40, 65, 121), rgb(204, 220, 252), Face::V7},
            // northern lights: green silk, violet in its folds
            {"aurora", "theme.aurora", "theme.aurora.desc",
             rgb(2, 13, 16), rgb(5, 28, 31), rgb(8, 32, 35), rgb(15, 42, 45), rgb(33, 64, 68), rgb(44, 65, 68), rgb(24, 48, 50), rgb(1, 22, 25, 246), rgb(28, 55, 58),
             rgb(224, 245, 247),
             rgb(255, 255, 255), rgb(228, 239, 241), rgb(176, 204, 207), rgb(141, 168, 171), rgb(2, 24, 26),
             rgb(0, 5, 6, 232),
             rgb(47, 71, 74), rgb(179, 207, 210),
             {rgb(3, 81, 84), rgb(70, 64, 104), rgb(27, 82, 61), rgb(82, 70, 21), rgb(89, 57, 90), rgb(41, 81, 50), rgb(48, 70, 107), rgb(16, 78, 98)},
             14, {"aurora", "theme.aurora", rgb(79, 227, 176), rgb(134, 239, 203), rgb(21, 56, 59), rgb(14, 53, 57), rgb(2, 24, 26), rgb(183, 155, 255)},
             Light::Silk, {rgb(10, 92, 84), rgb(36, 176, 132), rgb(70, 66, 170), rgb(6, 50, 58)}, 0.28, rgb(1, 79, 57), rgb(188, 244, 225), Face::V7},
            // embers: the fire is below, the room above it dark and warm
            {"ember", "theme.ember", "theme.ember.desc",
             rgb(17, 9, 6), rgb(35, 21, 15), rgb(39, 25, 19), rgb(50, 34, 26), rgb(74, 54, 45), rgb(73, 58, 52), rgb(55, 40, 33), rgb(29, 15, 9, 246), rgb(63, 46, 38),
             rgb(254, 236, 228),
             rgb(255, 255, 255), rgb(244, 234, 230), rgb(213, 193, 184), rgb(177, 157, 149), rgb(30, 16, 10),
             rgb(9, 3, 1, 232),
             rgb(79, 63, 56), rgb(216, 196, 187),
             {rgb(101, 57, 41), rgb(102, 55, 55), rgb(92, 65, 23), rgb(98, 60, 32), rgb(102, 55, 48), rgb(73, 73, 26), rgb(98, 54, 75), rgb(97, 61, 29)},
             6, {"ember", "theme.ember", rgb(255, 154, 77), rgb(255, 187, 133), rgb(66, 45, 35), rgb(64, 42, 32), rgb(30, 16, 10), rgb(255, 224, 138)},
             Light::Heat, {rgb(172, 62, 20), rgb(104, 28, 16), rgb(238, 136, 52), rgb(50, 22, 15)}, 0.28, rgb(98, 55, 21), rgb(255, 217, 187), Face::V7},
            // the picture house: burgundy in the dark, the projector's light, brass
            {"cinema", "theme.cinema", "theme.cinema.desc",
             rgb(20, 4, 8), rgb(43, 13, 18), rgb(47, 17, 22), rgb(59, 25, 30), rgb(86, 44, 50), rgb(82, 51, 55), rgb(65, 32, 37), rgb(36, 7, 12, 246), rgb(73, 37, 42),
             rgb(255, 234, 236),
             rgb(255, 255, 255), rgb(245, 234, 235), rgb(216, 190, 192), rgb(183, 154, 156), rgb(38, 8, 14),
             rgb(14, 0, 2, 232),
             rgb(90, 55, 59), rgb(220, 193, 196),
             {rgb(102, 54, 58), rgb(95, 55, 82), rgb(97, 61, 29), rgb(101, 57, 41), rgb(102, 55, 55), rgb(89, 66, 22), rgb(82, 60, 98), rgb(63, 66, 106)},
             4, {"cinema", "theme.cinema", rgb(230, 189, 114), rgb(242, 212, 156), rgb(78, 33, 40), rgb(77, 29, 37), rgb(38, 8, 14), rgb(255, 234, 184)},
             Light::Beam, {rgb(110, 20, 36), rgb(236, 182, 88), rgb(58, 8, 20), rgb(0, 0, 0, 0)}, 0.22, rgb(87, 61, 1), rgb(246, 230, 201), Face::Playfair},
            // light from behind the edge of the night: blue, violet, magenta
            {"neon", "theme.neon", "theme.neon.desc",
             rgb(9, 6, 18), rgb(30, 18, 47), rgb(34, 22, 51), rgb(43, 31, 63), rgb(65, 51, 90), rgb(66, 56, 85), rgb(49, 38, 68), rgb(23, 12, 40, 246), rgb(56, 43, 77),
             rgb(242, 237, 253),
             rgb(255, 255, 255), rgb(238, 235, 244), rgb(200, 194, 215), rgb(165, 158, 181), rgb(23, 14, 39),
             rgb(7, 1, 17, 232),
             rgb(72, 61, 93), rgb(204, 197, 218),
             {rgb(76, 62, 101), rgb(93, 56, 85), rgb(44, 72, 106), rgb(96, 55, 79), rgb(100, 54, 69), rgb(26, 76, 102), rgb(67, 65, 105), rgb(5, 79, 93)},
             6, {"neon", "theme.neon", rgb(255, 110, 199), rgb(255, 163, 220), rgb(57, 41, 83), rgb(55, 37, 82), rgb(23, 14, 39), rgb(95, 227, 255)},
             Light::Rim, {rgb(236, 52, 160), rgb(48, 150, 255), rgb(118, 60, 240), rgb(0, 0, 0, 0)}, 0.35, rgb(103, 42, 79), rgb(255, 200, 234), Face::V7},
            // after sunset: indigo above, the last light on the hills
            {"dusk", "theme.dusk", "theme.dusk.desc",
             rgb(14, 13, 36), rgb(26, 24, 48), rgb(30, 28, 52), rgb(38, 37, 64), rgb(59, 58, 91), rgb(63, 62, 86), rgb(45, 44, 69), rgb(20, 18, 41, 246), rgb(51, 50, 78),
             rgb(238, 238, 255),
             rgb(255, 255, 255), rgb(236, 236, 245), rgb(195, 195, 217), rgb(159, 160, 184), rgb(18, 16, 39),
             rgb(5, 4, 19, 232),
             rgb(68, 67, 94), rgb(198, 199, 220),
             {rgb(67, 65, 105), rgb(98, 54, 75), rgb(31, 75, 103), rgb(100, 58, 38), rgb(102, 55, 55), rgb(5, 79, 93), rgb(86, 58, 93), rgb(48, 70, 107)},
             12, {"dusk", "theme.dusk", rgb(255, 179, 138), rgb(255, 203, 173), rgb(50, 48, 83), rgb(48, 45, 83), rgb(18, 16, 39), rgb(255, 143, 168)},
             Light::Evening, {rgb(242, 132, 96), rgb(176, 72, 120), rgb(74, 52, 132), rgb(0, 0, 0, 0)}, 0.28, rgb(111, 50, 8), rgb(255, 226, 211), Face::V7},
            // graphite: a lighter ground and stronger text, for a bright room
            {"graphite", "theme.graphite", "theme.graphite.desc",
             rgb(24, 25, 28), rgb(38, 40, 44), rgb(42, 45, 48), rgb(51, 54, 58), rgb(73, 77, 82), rgb(76, 79, 83), rgb(58, 61, 65), rgb(31, 34, 37, 246), rgb(64, 67, 72),
             rgb(231, 241, 254),
             rgb(255, 255, 255), rgb(232, 237, 245), rgb(194, 198, 203), rgb(159, 162, 167), rgb(17, 20, 23),
             rgb(14, 16, 19, 232),
             rgb(81, 85, 89), rgb(197, 201, 206),
             {rgb(44, 72, 106), rgb(76, 62, 101), rgb(4, 81, 81), rgb(98, 60, 32), rgb(100, 54, 69), rgb(41, 81, 50), rgb(60, 67, 107), rgb(26, 76, 102)},
             2, {"graphite", "theme.graphite", rgb(255, 210, 87), rgb(255, 224, 140), rgb(63, 67, 73), rgb(60, 65, 70), rgb(17, 20, 23), rgb(255, 240, 184)},
             Light::Planes, {rgb(84, 90, 100), rgb(60, 64, 72), rgb(44, 47, 53), rgb(17, 18, 20)}, 0, rgb(93, 84, 60), rgb(255, 238, 191), Face::V7},
    };

    constexpr int LOOK_COUNT = (int) (sizeof(LOOKS) / sizeof(LOOKS[0]));
    constexpr int DEFAULT_LOOK = 0;

    // themes that were there before (never published) and the ones nearest to them
    constexpr const char *GONE[][2] = {{"rose", "dusk"}, {"nord", "graphite"}, {"mocha", "midnight"}};

    // index of a settings key, -1 when unknown
    inline int lookIndex(const char *key) {
        for (const auto &g: GONE) {
            if (key && std::strcmp(g[0], key) == 0) {
                key = g[1];
            }
        }
        for (int i = 0; i < LOOK_COUNT; i++) {
            if (key && std::strcmp(LOOKS[i].key, key) == 0) {
                return i;
            }
        }
        return -1;
    }
}

#endif // PS4IPTV_UI_LOOKS_H
