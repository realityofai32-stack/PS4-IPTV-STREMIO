// The lit themes' pages (ui2/ground.h): readable everywhere, smooth, the same however large they are painted.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/images/corners.h"
#include "../../src/ui/tones.h"
#include "../../src/ui2/ground.h"
#include "../../src/ui/layout.h"

using namespace palette;

namespace {
    void expect(const char *look, const char *what, Rgba fg, Rgba bg, double least) {
        const double c = contrast(fg, bg);
        if (c < least) {
            std::printf("  %s: %s on (%d, %d, %d): %.2f < %.2f\n", look, what, bg.r, bg.g, bg.b, c, least);
        }
        CHECK(c >= least);
    }
}

// UI6: read from the painted picture itself, in every colour a theme can be given and all through its movement: a word may
// stand on any pixel of the safe area
TEST(ground_text_reads_on_every_part_of_a_lit_page) {
    const int W = 480, H = 270;
    std::vector<uint8_t> px((size_t) W * H * 4);
    for (int i = 0; i < LOOK_COUNT; i++) {
        for (int tone = OWN_TONE; tone < (LOOKS[i].neutral() ? 0 : TONE_COUNT); tone++) {
            const Look l = dressed(i, tone, -1);
            for (int key = 0; key < (ui2::ground::moves(l.light) ? ui2::ground::KEYS : 1); key++) {
                const std::string name = std::string(l.key) + " in " + (tone < 0 ? "its own" : TONES[tone].key) + " at " + std::to_string(key);
                ui2::ground::paint(l, W, H, px.data(), W * 4, (float) key / ui2::ground::KEYS);
                Rgba brightest = l.background, inList = l.background;
                for (int y = 10; y <= 260; y++) {
                    for (int x = 15; x <= (int) layout::SAFE_RIGHT / 4; x++) {
                        const uint8_t *p = &px[(size_t) (y * W + x) * 4];
                        const Rgba c = rgb(p[0], p[1], p[2]);
                        if (luminance(c) > luminance(brightest)) brightest = c;
                        if (x >= 50 && y >= 37 && y <= 225 && luminance(c) > luminance(inList)) inList = c;
                    }
                }
                expect(name.c_str(), "textStrong", l.textStrong, brightest, 7.0);
                expect(name.c_str(), "textPrimary", l.textPrimary, brightest, 7.0);
                expect(name.c_str(), "textSecondary", l.textSecondary, brightest, 4.5);
                expect(name.c_str(), "accent mark in a list", l.accent.accent, inList, 3.0);
                expect(name.c_str(), "textMuted", l.textMuted, brightest, 3.0);
                expect(name.c_str(), "accent", l.accent.accent, brightest, 3.0);
                CHECK(luminance(brightest) < 0.12);
            }
        }
    }
}

namespace {
    // how far two pictures are apart, on average over their channels
    double apart(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int *worst = nullptr) {
        long long sum = 0;
        for (size_t i = 0; i < a.size(); i++) {
            const int d = std::abs(a[i] - b[i]);
            sum += d;
            if (worst != nullptr) *worst = std::max(*worst, d);
        }
        return (double) sum / (double) a.size();
    }
}

// each theme's light is its own; a round of it ends where it began, and from one picture to the next it only shifts
TEST(ground_every_light_is_its_own_and_moves_softly) {
    const int W = 480, H = 270;
    std::vector<std::vector<uint8_t>> alone;
    int lit = 0;
    for (const Look &l: LOOKS) {
        if (!l.lit()) {
            CHECK(!ui2::ground::moves(l.light));
            continue;
        }
        lit++;
        Look same = LOOKS[lookIndex("midnight")];      // the light alone, in one theme's colours
        same.light = l.light;
        std::vector<uint8_t> px((size_t) W * H * 4);
        ui2::ground::paint(same, W, H, px.data(), W * 4);
        for (const auto &other: alone) {
            CHECK(apart(px, other) > 2);
        }
        alone.push_back(px);
        std::vector<uint8_t> first((size_t) W * H * 4), before, now((size_t) W * H * 4);
        ui2::ground::paint(l, W, H, first.data(), W * 4, 0);
        before = first;
        double most = 0;
        for (int k = 1; k <= ui2::ground::KEYS; k++) {
            ui2::ground::paint(l, W, H, now.data(), W * 4, (float) k / ui2::ground::KEYS);
            int worst = 0;
            const double step = apart(now, before, &worst);
            // seven seconds from one to the next: under a level of 255 a drawing (twenty a second)
            if (worst > 90) std::printf("  %s, picture %d: a pixel changes by %d\n", l.key, k, worst);
            CHECK(worst <= 90);
            most = std::max(most, step);
            before = now;
        }
        CHECK_EQ(most > 0.3, ui2::ground::moves(l.light));
        CHECK(apart(now, first) < 0.02);
    }
    CHECK_EQ(lit, LOOK_COUNT - 2);
}

TEST(ground_is_smooth_and_flat_themes_stay_flat) {
    const int W = 480, H = 270;
    std::vector<uint8_t> px((size_t) W * H * 4);
    for (const Look &l: LOOKS) {
        ui2::ground::paint(l, W, H, px.data(), W * 4);
        const ui2::ground::Shade shade(l, 0, 0.7f / H);
        double worst = 0, off = 0;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                const uint8_t *p = &px[(size_t) (y * W + x) * 4];
                const ui2::ground::Colour c = shade.at((float) x / W, (float) y / H);
                CHECK(p[3] == 255);
                worst = std::max({worst, std::fabs((double) p[0] - c.r), std::fabs((double) p[1] - c.g), std::fabs((double) p[2] - c.b)});
                off += p[1] - c.g;
                if (!l.lit()) {
                    CHECK(std::abs(p[0] - l.background.r) <= 1 && std::abs(p[2] - l.background.b) <= 1);
                }
            }
        }
        if (worst > 6 || std::fabs(off / (W * H)) > 0.15) {
            std::printf("  %s: worst %.2f, mean %.3f\n", l.key, worst, off / (W * H));
        }
        CHECK(worst <= 6);                              // the straight lines between the worked out points, and the dither
        CHECK(std::fabs(off / (W * H)) <= 0.15);        // the dither adds no light
    }
}

// given up: at once, and nobody's memory is touched after
TEST(ground_painting_stops_when_it_is_told_to) {
    std::vector<uint8_t> px((size_t) 960 * 540 * 4, 7);
    const std::atomic<bool> stop{true};
    ui2::ground::paint(LOOKS[lookIndex("neon")], 960, 540, px.data(), 960 * 4, 0.5f, &stop);
    CHECK(std::all_of(px.begin(), px.end(), [](uint8_t v) { return v == 7; }));
}

// the colours a title lights the page with: its liveliest, deep enough for a page, each in its corner
TEST(ground_takes_the_colours_of_a_title) {
    const int W = 200, H = 300;
    std::vector<uint8_t> px((size_t) W * H * 4, 255);
    auto fill = [&](int x0, int y0, Rgba c, bool sparse) {
        for (int y = y0; y < y0 + H / 2; y++) {
            for (int x = x0; x < x0 + W / 2; x++) {
                const Rgba v = sparse && (x + y) % 4 ? rgb(118, 116, 114) : c;      // most of it is grey
                uint8_t *p = &px[(size_t) (y * W + x) * 4];
                p[0] = v.r, p[1] = v.g, p[2] = v.b;
            }
        }
    };
    fill(0, 0, rgb(20, 60, 200), false);
    fill(W / 2, 0, rgb(210, 40, 30), true);
    fill(0, H / 2, rgb(20, 160, 90), true);
    fill(W / 2, H / 2, rgb(128, 128, 128), false);
    const images::Corners c = images::cornersOf(px.data(), W, H, W * 4);
    const double hues[3] = {tones::lch(rgb(20, 60, 200)).h, tones::lch(rgb(210, 40, 30)).h, tones::lch(rgb(20, 160, 90)).h};
    for (int i = 0; i < 4; i++) {
        const tones::Lch is = tones::lch(c[(size_t) i]);
        CHECK(c[(size_t) i].a == 255 && luminance(c[(size_t) i]) < 0.06);
        if (i < 3) {
            CHECK(tones::apart(is.h, hues[i]) < 25 && is.c > 0.03);
        } else {
            CHECK(is.c < 0.02);
        }
    }
    CHECK(images::cornersOf(nullptr, 100, 100, 400)[0].a == 0 && images::cornersOf(px.data(), 4, 4, 16)[0].a == 0);
    // a page in the most glaring colours a title can have stays one words can stand on
    Look l = LOOKS[lookIndex("cover")];
    for (Rgba &k: l.inks) k = rgb(255, 240, 200);
    std::vector<uint8_t> page((size_t) 240 * 135 * 4);
    ui2::ground::paint(l, 240, 135, page.data(), 240 * 4);
    for (size_t i = 0; i < page.size(); i += 4) {
        CHECK(contrast(l.textSecondary, rgb(page[i], page[i + 1], page[i + 2])) >= 4.5);
    }
}
