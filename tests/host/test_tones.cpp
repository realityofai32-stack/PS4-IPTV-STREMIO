// A theme's colours, changed within it (ui/tones.h): every theme in every colour with every accent stays as readable as in
// its own, and what is not asked for does not change.

#include <cmath>
#include <cstdio>
#include <string>

#include "check.h"
#include "../../src/ui/tones.h"

using namespace palette;

namespace {
    bool same(Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

    void expect(const std::string &where, const char *what, Rgba fg, Rgba bg, double least) {
        const double c = contrast(fg, bg);
        if (c < least) {
            std::printf("  %s: %s %.2f < %.2f\n", where.c_str(), what, c, least);
        }
        CHECK(c >= least);
    }
}

TEST(tones_own_colours_change_nothing) {
    for (int i = 0; i < LOOK_COUNT; i++) {
        const Look l = dressed(i, OWN_TONE, -1), &base = LOOKS[i];
        CHECK(same(l.background, base.background) && same(l.surface, base.surface) && same(l.accent.accent, base.accent.accent));
        CHECK(same(l.textMuted, base.textMuted) && same(l.focusLit, base.focusLit) && same(l.inks[0], base.inks[0]) && same(l.inks[3], base.inks[3]));
        CHECK(l.light == base.light && l.face == base.face && l.corner == base.corner);
        for (const int bad: {-7, TONE_COUNT, 999}) {
            CHECK(same(dressed(i, bad, 999).surface, base.surface));
        }
    }
    CHECK(same(dressed(-1, OWN_TONE, -1).background, BACKGROUND) && same(dressed(99, OWN_TONE, -1).background, BACKGROUND));
    // V7's own page with a preset: the preset whole, as before the colours
    for (int a = 0; a < ACCENT_COUNT; a++) {
        const Look l = dressed(DEFAULT_LOOK, OWN_TONE, a);
        CHECK(same(l.accent.focus, ACCENTS[a].focus) && same(l.accent.muted, ACCENTS[a].muted) && same(l.accent.accent, ACCENTS[a].accent));
        CHECK(same(l.background, BACKGROUND) && same(l.textPrimary, TEXT_PRIMARY));
    }
}

TEST(tones_keep_every_brightness) {
    for (int i = 0; i < LOOK_COUNT; i++) {
        for (int t = 0; t < TONE_COUNT; t++) {
            const Look l = dressed(i, t, -1), &b = LOOKS[i];
            const Rgba pairs[][2] = {{l.background, b.background}, {l.surface, b.surface}, {l.card, b.card}, {l.surfaceElevated, b.surfaceElevated},
                                     {l.cardHover, b.cardHover}, {l.logoTile, b.logoTile}, {l.divider, b.divider}, {l.textPrimary, b.textPrimary},
                                     {l.textSecondary, b.textSecondary}, {l.textMuted, b.textMuted}, {l.plate, b.plate}, {l.accent.accent, b.accent.accent},
                                     {l.accent.focus, b.accent.focus}, {l.accent.muted, b.accent.muted}, {l.focusLit, b.focusLit}};
            for (const auto &p: pairs) {
                const double now = luminance(p[0]), was = luminance(p[1]);
                if (std::fabs(now - was) > 0.0012 + was * 0.02) {
                    std::printf("  %s in %s: %.4f, was %.4f\n", b.key, TONES[t].key, now, was);
                }
                CHECK(std::fabs(now - was) <= 0.0012 + was * 0.02);
                CHECK_EQ((int) p[0].a, (int) p[1].a);
            }
            for (int k = 0; k < 4; k++) {       // a light may be darker, never brighter
                CHECK(luminance(l.inks[k]) <= luminance(b.inks[k]) * 1.02 + 0.0012);
            }
        }
    }
}

TEST(tones_every_theme_colour_and_accent_reads) {
    for (int i = 0; i < LOOK_COUNT; i++) {
        for (int t = OWN_TONE; t < TONE_COUNT; t++) {
            for (int a = -1; a < ACCENT_COUNT; a++) {
                const Look l = dressed(i, t, a);
                const std::string where = std::string(LOOKS[i].key) + "/" + (t < 0 ? "own" : TONES[t].key) + "/" + (a < 0 ? "own" : ACCENTS[a].key);
                for (const Rgba bg: {l.background, l.surface, l.card, l.surfaceElevated, l.cardHover, l.accent.focus, l.accent.muted, over(l.panel, l.background)}) {
                    expect(where, "textStrong", l.textStrong, bg, 7.0);
                    expect(where, "textPrimary", l.textPrimary, bg, 7.0);
                    expect(where, "textSecondary", l.textSecondary, bg, 4.5);
                    expect(where, "textMuted", l.textMuted, bg, 3.0);
                }
                for (const Rgba bg: {l.background, l.surface, l.card}) {
                    expect(where, "accent", l.accent.accent, bg, 3.0);
                    expect(where, "accent text", l.accent.text, bg, 4.5);
                    expect(where, "danger", DANGER, bg, 4.5);
                }
                expect(where, "accent on a focused row", l.accent.accent, l.accent.focus, 2.2);
                expect(where, "a button's words", l.textOnLight, l.plate, 7.0);
                expect(where, "words on the accent", l.accent.onAccent, l.accent.accent, 3.0);
                if (l.lit()) {
                    expect(where, "textStrong on a lit row", l.textStrong, l.focusLit, 4.5);
                    expect(where, "textSecondary on a lit row", l.textSecondary, l.focusLit, 3.0);
                    expect(where, "a lit button's words", l.textOnLight, l.plateLit, 7.0);
                }
            }
        }
    }
}

// a colour is seen: every coloured tone turns the page's raised surface towards its hue, grey takes the colour away; a
// lamp over velvet keeps its own
TEST(tones_are_seen_and_known_by_their_keys) {
    for (int i = 0; i < LOOK_COUNT; i++) {
        if (LOOKS[i].neutral()) {       // its colour is an accent: a tone changes nothing
            for (int t = 0; t < TONE_COUNT; t++) {
                CHECK(same(dressed(i, t, -1).cardHover, LOOKS[i].cardHover));
            }
            for (int a = 0; a < ACCENT_COUNT; a++) {
                CHECK(same(dressed(i, OWN_TONE, a).accent.accent, ACCENTS[a].accent));
            }
            continue;
        }
        CHECK(same(dressed(i, OWN_TONE, 3).accent.accent, LOOKS[i].accent.accent));       // and the other way round
        for (int t = 0; t < TONE_COUNT; t++) {
            const tones::Lch c = tones::lch(dressed(i, t, -1).cardHover);
            if (TONES[t].hue < 0) {
                CHECK(c.c < 0.01);
            } else {
                CHECK(c.c > 0.012);
                CHECK(tones::apart(c.h, TONES[t].hue) < 14);
            }
        }
    }
    const Look &cinema = LOOKS[lookIndex("cinema")];
    const Look blue = dressed(lookIndex("cinema"), toneIndex("blue"), -1);
    CHECK(same(blue.inks[1], cinema.inks[1]) && same(blue.accent.accent, cinema.accent.accent));
    CHECK(!same(blue.inks[0], cinema.inks[0]) && !same(blue.surface, cinema.surface));
    for (int t = 0; t < TONE_COUNT; t++) {
        CHECK_EQ(toneIndex(TONES[t].key), t);
    }
    for (const char *none: {"", "own", "no-such-colour"}) {
        CHECK_EQ(toneIndex(none), OWN_TONE);
    }
    CHECK_EQ(toneIndex(nullptr), OWN_TONE);
}
