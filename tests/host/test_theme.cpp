// The V7 Player dark theme: text contrast on every surface (WCAG 2.x ratios, TV viewing distance) for every accent
// preset, surfaces that stay dark, and no colour literals in screens / widgets / app code (everything goes
// through ui/theme.h).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/ui/looks.h"
#include "../../src/ui/palette.h"

using namespace palette;

namespace {
    struct Named {
        const char *name;
        Rgba color;
    };

    // every surface text is drawn on (translucent ones composited the way they appear)
    std::vector<Named> surfaces() {
        return {{"background", BACKGROUND},
                {"surface", SURFACE},
                {"card", CARD},
                {"surfaceElevated", SURFACE_ELEVATED},
                {"cardHover", CARD_HOVER},
                {"logoTile", LOGO_TILE},
                {"panel", over(PANEL, BACKGROUND)},
                {"overlay over video", over(OVERLAY, VIDEO_BACKGROUND)},
                {"overlay over a bright frame", over(OVERLAY, rgb(235, 235, 235))},
                {"scrim over a card", over(SCRIM, CARD)}};
    }

    void expectContrast(const char *what, Rgba fg, const Named &bg, double minimum) {
        double c = contrast(fg, bg.color);
        if (c < minimum) {
            std::printf("  %s on %s: contrast %.2f < %.2f\n", what, bg.name, c, minimum);
        }
        CHECK(c >= minimum);
    }
}

TEST(theme_text_contrast_on_every_surface) {
    for (const Named &bg: surfaces()) {
        expectContrast("textStrong", TEXT_STRONG, bg, 7.0);
        expectContrast("textPrimary", TEXT_PRIMARY, bg, 7.0);
        expectContrast("textSecondary", TEXT_SECONDARY, bg, 4.5);
        expectContrast("textMuted", TEXT_MUTED, bg, 3.0);       // metadata, never body text
    }
    // state colours are used as text on panels and rows (never accent-coloured)
    for (const Named &bg: {Named{"surface", SURFACE}, Named{"card", CARD}, Named{"background", BACKGROUND}}) {
        expectContrast("success", SUCCESS, bg, 4.5);
        expectContrast("warning", WARNING, bg, 4.5);
        expectContrast("danger", DANGER, bg, 4.5);
    }
    expectContrast("textPrimary", TEXT_PRIMARY, {"successSurface", SUCCESS_SURFACE}, 4.5);
    expectContrast("textPrimary", TEXT_PRIMARY, {"dangerSurface", DANGER_SURFACE}, 4.5);
    expectContrast("textStrong", TEXT_STRONG, {"monogram", MONOGRAM[0]}, 4.5);
    for (const Rgba &m: MONOGRAM) {
        CHECK(contrast(TEXT_STRONG, m) >= 4.5);   // initials on every placeholder tile
    }
}

// every accent preset, on every surface it appears with
TEST(theme_every_accent_preset_is_readable) {
    CHECK(ACCENT_COUNT >= 8);
    CHECK_EQ(DEFAULT_ACCENT, 0);
    // V7 White (NG16-FIX1); V7 Coral was NG16's default, V7 Blue the one before the V7 design (settings migrate once)
    CHECK_EQ(std::string(ACCENTS[DEFAULT_ACCENT].key), std::string("white"));
    CHECK_EQ(std::string(ACCENTS[CORAL_ACCENT].key), std::string("coral"));
    CHECK_EQ(std::string(ACCENTS[PREVIOUS_DEFAULT_ACCENT].key), std::string("blue"));
    for (int i = 0; i < ACCENT_COUNT; i++) {
        const Accent &a = ACCENTS[i];
        // focused row fill: text stays readable, and it differs from the rows around it
        expectContrast("textPrimary", TEXT_PRIMARY, {a.key, a.focus}, 7.0);
        expectContrast("textSecondary", TEXT_SECONDARY, {a.key, a.focus}, 4.5);
        // (the V7 design marks focus with the accent ring; the tinted fill only has to differ from the surfaces)
        CHECK(contrast(a.focus, SURFACE) >= 1.1);
        // selected chip / tab at rest
        expectContrast("textPrimary", TEXT_PRIMARY, {a.key, a.muted}, 7.0);
        // captions on an accent fill: large semibold text only (primary button, focused chip)
        expectContrast("onAccent", a.onAccent, {a.key, a.accent}, 3.0);
        // the accent as text (eyebrows, links, brand) on the dark surfaces
        for (const Named &bg: {Named{"surface", SURFACE}, Named{"card", CARD}, Named{"background", BACKGROUND},
                               Named{"focus", a.focus}}) {
            expectContrast("accent text", a.text, bg, 4.5);
        }
        // focus border / progress (non-text UI component): >= 3:1 against everything it surrounds
        for (const Named &bg: surfaces()) {
            if (std::string(bg.name).find("bright") == std::string::npos) {
                expectContrast("accent border", a.accent, bg, 3.0);
            }
        }
        expectContrast("accent border", a.accent, {"focus", a.focus}, 3.0);
        // the accent tints stay dark: no large bright surfaces
        CHECK(luminance(a.focus) < 0.06);
        CHECK(luminance(a.muted) < 0.06);
        // presets are distinct and addressable by their settings key
        CHECK_EQ(accentIndex(a.key), i);
        for (int j = 0; j < i; j++) {
            CHECK(std::string(ACCENTS[j].key) != a.key);
        }
    }
    CHECK_EQ(accentIndex("no-such-colour"), -1);
    CHECK_EQ(accentIndex(""), -1);
    CHECK_EQ(accentIndex(nullptr), -1);
}

TEST(theme_focus_is_visible_and_surfaces_stay_dark) {
    // focused fills differ from what is around them (the border carries most of it)
    CHECK(contrast(CARD_HOVER, CARD) >= 1.3);
    CHECK(contrast(SURFACE, BACKGROUND) >= 1.05);   // V7: quiet charcoal steps, the controls carry thin edges
    // near-black / charcoal: no large bright surfaces (the accent only fills small things)
    for (const Rgba &s: {BACKGROUND, SURFACE, CARD, SURFACE_ELEVATED, CARD_HOVER,
                         LOGO_TILE}) {
        CHECK(luminance(s) < 0.06);
    }
    // the hierarchy gets lighter step by step
    CHECK(luminance(BACKGROUND) < luminance(SURFACE));
    CHECK(luminance(SURFACE) < luminance(CARD));
    CHECK(luminance(CARD) < luminance(SURFACE_ELEVATED));
    CHECK(luminance(SURFACE_ELEVATED) < luminance(CARD_HOVER));
}

// the focused surfaces and the accent beside them stand out from the page for every preset; dividers stay quiet
TEST(theme_row_focus_and_dividers) {
    for (const Accent &a: ACCENTS) {
        double surface = contrast(a.focus, BACKGROUND);
        if (surface < 1.2) {
            std::printf("  %s: focused row surface contrast %.2f < 1.20\n", a.key, surface);
        }
        CHECK(surface >= 1.2);
        CHECK(contrast(a.accent, a.focus) >= 3.0);         // the edge reads on the focused surface
        CHECK(contrast(a.accent, BACKGROUND) >= 4.5);      // and next to unfocused rows
    }
    double divider = contrast(DIVIDER, BACKGROUND);
    CHECK(divider >= 1.1 && divider <= 1.7);
}

// v3: the base reads as professional black + charcoal, never dark navy; the accent stays on small things. The
// focus / selected surfaces derived from an accent are raised neutral with a barely visible tint, so a focused row
// is never a large red / purple / green slab (v7-ui-2 Playback Options with Red).
TEST(theme_v3_neutral_black_base_and_restrained_accent) {
    auto chroma = [](Rgba c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); };
    auto coolCast = [](Rgba c) { return (int) c.b - (int) c.r; };
    for (const Named &bg: {Named{"background", BACKGROUND},
                           Named{"surface", SURFACE}, Named{"card", CARD}, Named{"surfaceElevated", SURFACE_ELEVATED},
                           Named{"cardHover", CARD_HOVER}, Named{"logoTile", LOGO_TILE}, Named{"divider", DIVIDER},
                           Named{"panel", PANEL}, Named{"focusNeutral", FOCUS_NEUTRAL},
                           Named{"overlay", OVERLAY}}) {
        if (coolCast(bg.color) > 13 || chroma(bg.color) > 13) {
            std::printf("  %s (%d, %d, %d) has a blue cast\n", bg.name, bg.color.r, bg.color.g, bg.color.b);
        }
        CHECK(coolCast(bg.color) <= 13);   // v2 was 9..31 (navy)
        CHECK(chroma(bg.color) <= 13);
    }
    // the page itself is a near-black charcoal (design-references/: about rgb(14, 15, 18))
    CHECK(luminance(BACKGROUND) < 0.006);
    CHECK(BACKGROUND.r <= 18 && BACKGROUND.g <= 18 && BACKGROUND.b <= 20);
    for (const Accent &a: ACCENTS) {
        // the focused / selected surfaces stay within a few levels of the neutral base, whatever the accent
        auto distance = [](Rgba x, Rgba y) {
            return std::max({std::abs(x.r - y.r), std::abs(x.g - y.g), std::abs(x.b - y.b)});
        };
        if (distance(a.focus, FOCUS_NEUTRAL) > 12) {
            std::printf("  %s focus (%d, %d, %d) is too tinted\n", a.key, a.focus.r, a.focus.g, a.focus.b);
        }
        CHECK(distance(a.focus, FOCUS_NEUTRAL) <= 12);
        CHECK(distance(a.muted, rgb(38, 42, 49)) <= 24);
        CHECK(chroma(a.focus) <= 22);
        // ...and are no brighter than a raised surface: the edge / ring carries the accent
        CHECK(luminance(a.focus) < luminance(CARD_HOVER) * 1.25);
    }
}

// UI4: every theme (ui/looks.h): its text, its focus and its own accent on every one of its surfaces, and every accent
// the viewer may choose instead
TEST(theme_every_look_is_readable) {
    CHECK(LOOK_COUNT == 10);
    CHECK_EQ(DEFAULT_LOOK, 0);
    CHECK_EQ(std::string(LOOKS[DEFAULT_LOOK].key), std::string("v7"));
    // V7's own is the palette itself: nothing of it changed
    const Look &v7 = LOOKS[DEFAULT_LOOK];
    auto same = [](Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
    CHECK(same(v7.background, BACKGROUND) && same(v7.surface, SURFACE) && same(v7.card, CARD) && same(v7.plate, PLATE));
    CHECK(same(v7.surfaceElevated, SURFACE_ELEVATED) && same(v7.cardHover, CARD_HOVER) && same(v7.logoTile, LOGO_TILE));
    CHECK(same(v7.panel, PANEL) && same(v7.overlay, OVERLAY) && same(v7.textStrong, TEXT_STRONG) && same(v7.textPrimary, TEXT_PRIMARY));
    CHECK(same(v7.textSecondary, TEXT_SECONDARY) && same(v7.textMuted, TEXT_MUTED) && same(v7.textOnLight, TEXT_ON_LIGHT));
    CHECK(same(v7.accent.accent, ACCENTS[DEFAULT_ACCENT].accent) && same(v7.accent.focus, ACCENTS[DEFAULT_ACCENT].focus));
    CHECK_EQ(v7.corner, 4.0f);
    for (int i = 0; i < LOOK_COUNT; i++) {
        const Look &l = LOOKS[i];
        CHECK_EQ(lookIndex(l.key), i);
        const std::vector<Named> on = {{"background", l.background}, {"surface", l.surface}, {"card", l.card},
                                       {"surfaceElevated", l.surfaceElevated}, {"cardHover", l.cardHover}, {"logoTile", l.logoTile},
                                       {"panel", over(l.panel, l.background)}, {"overlay", over(l.overlay, VIDEO_BACKGROUND)},
                                       {"overlay over a bright frame", over(l.overlay, rgb(235, 235, 235))},
                                       {"focus", l.accent.focus}, {"muted", l.accent.muted}};
        for (const Named &bg: on) {
            const std::string where = std::string(l.key) + " " + bg.name;
            const Named n{where.c_str(), bg.color};
            expectContrast("textStrong", l.textStrong, n, 7.0);
            expectContrast("textPrimary", l.textPrimary, n, 7.0);
            expectContrast("textSecondary", l.textSecondary, n, 4.5);
            expectContrast("textMuted", l.textMuted, n, 3.0);
            expectContrast("accent", l.accent.accent, n, 3.0);
            CHECK(luminance(bg.color) < 0.12);      // every theme is a dark one: pictures and video lead
        }
        const std::string key = l.key;
        for (const Named &bg: {Named{"background", l.background}, Named{"surface", l.surface}, Named{"card", l.card}}) {
            const std::string where = key + " " + bg.name;
            const Named n{where.c_str(), bg.color};
            expectContrast("success", SUCCESS, n, 4.5);
            expectContrast("warning", WARNING, n, 4.5);
            expectContrast("danger", DANGER, n, 4.5);
            expectContrast("accent text", l.accent.text, n, 4.5);
            for (const Accent &a: ACCENTS) {        // chosen in place of the theme's own: marks and bars, words
                const std::string who = where + " " + a.key;
                expectContrast("chosen accent", a.accent, {who.c_str(), bg.color}, 3.0);
                expectContrast("chosen accent text", a.text, {who.c_str(), bg.color}, 4.5);
            }
        }
        for (const Accent &a: ACCENTS) {
            const std::string who = key + " focus " + a.key;
            expectContrast("chosen accent", a.accent, {who.c_str(), l.accent.focus}, 2.2);    // beside a focused row's plate
        }
        const std::string plate = key + " plate", fill = key + " accent";
        expectContrast("textOnLight", l.textOnLight, {plate.c_str(), l.plate}, 7.0);
        expectContrast("onAccent", l.accent.onAccent, {fill.c_str(), l.accent.accent}, 4.5);
        CHECK(contrast(l.plate, l.background) >= 7.0);
        for (const Rgba &m: l.monogram) {
            expectContrast("initials", l.textStrong, {key.c_str(), m}, 4.5);
        }
        // step by step lighter, the focused row told from the page and from a resting row
        CHECK(luminance(l.background) < luminance(l.surface));
        CHECK(luminance(l.surface) < luminance(l.card));
        CHECK(luminance(l.card) < luminance(l.surfaceElevated));
        CHECK(luminance(l.surfaceElevated) < luminance(l.cardHover));
        CHECK(contrast(l.accent.focus, l.background) >= 1.2);
        CHECK(contrast(l.accent.focus, l.surface) >= 1.1);
        CHECK(contrast(l.switchOff, l.surface) >= 1.3);
        CHECK(contrast(l.switchKnobOff, l.switchOff) >= 3.0);
        CHECK(l.corner >= 0 && l.corner <= 18);
        for (int j = 0; j < i; j++) {
            CHECK(std::string(LOOKS[j].key) != l.key);
        }
        if (l.lit()) {      // a focused row's and button's lit end
            expectContrast("textStrong", l.textStrong, {(key + " lit row").c_str(), l.focusLit}, 4.5);
            expectContrast("textSecondary", l.textSecondary, {(key + " lit row").c_str(), l.focusLit}, 3.0);
            expectContrast("accent", l.accent.accent, {(key + " lit row").c_str(), l.focusLit}, 2.2);
            expectContrast("textOnLight", l.textOnLight, {(key + " lit plate").c_str(), l.plateLit}, 7.0);
        }
    }
    CHECK(!LOOKS[DEFAULT_LOOK].lit() && !LOOKS[lookIndex("black")].lit());       // flat pages stay flat
    CHECK(LOOKS[DEFAULT_LOOK].neutral() && LOOKS[lookIndex("cover")].neutral() && !LOOKS[lookIndex("ember")].neutral());
    // UI6's themes that are gone open in the one nearest to them
    for (const auto &g: GONE) {
        CHECK(lookIndex(g[0]) > 0 && lookIndex(g[0]) == lookIndex(g[1]));
    }
    CHECK_EQ(lookIndex("no-such-theme"), -1);
    CHECK_EQ(lookIndex(""), -1);
    CHECK_EQ(lookIndex(nullptr), -1);
}

TEST(theme_no_colour_literals_outside_the_theme) {
    const char *src = std::getenv("PS4IPTV_SOURCE_DIR");
    if (!src) {
        std::printf("  (skipped: PS4IPTV_SOURCE_DIR not set)\n");
        return;
    }
    namespace fsys = std::filesystem;
    const std::regex literal(R"(\bColor\s*\(\s*\d|\bColor::[A-Z]|static\s+const\s+Color\b)");
    int hits = 0;
    int files = 0;
    for (const char *dir: {"screens", "ui", "app"}) {
        for (const auto &e: fsys::recursive_directory_iterator(fsys::path(src) / dir)) {
            std::string name = e.path().filename().string();
            if (!e.is_regular_file() || name == "theme.h" || name == "palette.h" || name == "looks.h") {
                continue;
            }
            if (e.path().extension() != ".cpp" && e.path().extension() != ".h") {
                continue;
            }
            files++;
            std::ifstream in(e.path());
            std::string line;
            int n = 0;
            while (std::getline(in, line)) {
                n++;
                if (std::regex_search(line, literal)) {
                    std::printf("  %s:%d colour literal: %s\n", name.c_str(), n, line.c_str());
                    hits++;
                }
            }
        }
    }
    CHECK(files > 20);
    CHECK_EQ(hits, 0);
}

// Focus treatment is one design-system rule: every focused outline uses a theme thickness token (no per-screen
// numbers), and every accent fill on a text control picks its caption colour from the preset (onAccent).
TEST(theme_focus_outlines_use_tokens) {
    const char *src = std::getenv("PS4IPTV_SOURCE_DIR");
    if (!src) {
        std::printf("  (skipped: PS4IPTV_SOURCE_DIR not set)\n");
        return;
    }
    namespace fsys = std::filesystem;
    const std::regex rawFocus(R"(setOutlineThickness\(\s*(focused|f|foc|focus\s*==\s*\w+)\s*\?\s*\d)");
    int hits = 0;
    for (const char *dir: {"screens", "ui"}) {
        for (const auto &e: fsys::recursive_directory_iterator(fsys::path(src) / dir)) {
            if (!e.is_regular_file() || e.path().extension() != ".cpp") {
                continue;
            }
            std::ifstream in(e.path());
            std::string line;
            int n = 0;
            while (std::getline(in, line)) {
                n++;
                if (std::regex_search(line, rawFocus)) {
                    std::printf("  %s:%d focus outline without a token: %s\n", e.path().filename().string().c_str(), n,
                                line.c_str());
                    hits++;
                }
            }
        }
    }
    CHECK_EQ(hits, 0);
}
