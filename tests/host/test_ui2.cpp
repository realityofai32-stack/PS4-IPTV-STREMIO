// V7's host-testable part (src/ui2): movements, geometry, the picker's list logic, what a
// row and the details say about a stream, pictures given back together, the measurement's percentiles.

#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/ui/looks.h"
#include "../../src/ui/tones.h"
#include "../../src/i18n/i18n.h"
#include "../../src/ui/palette.h"
#include "../../src/images/art_sizes.h"
#include "../../src/ui2/art_book.h"
#include "../../src/ui2/deferred_free.h"
#include "../../src/ui2/frame_stats.h"
#include "../../src/ui2/geometry.h"
#include "../../src/ui2/layer.h"
#include "../../src/ui2/motion.h"
#include "../../src/ui2/picker_model.h"
#include "../../src/ui2/patience.h"
#include "../../src/ui2/raster.h"
#include "../../src/ui2/receive_buffer.h"
#include "../../src/ui2/sort_orders.h"
#include "../../src/ui2/source_line.h"

using namespace ui2;

namespace {
    sources::StreamOption option(const std::string &name, const std::string &description, const std::string &file,
                                 const std::string &addon = "Atlas") {
        sources::StreamOption o;
        o.name = name;
        o.description = description;
        o.filename = file;
        o.addon = o.addonId = addon;
        o.url = "https://example.invalid/" + file + name;
        return o;
    }

    void makeTorrent(sources::StreamOption &o) {
        CHECK(torrent::parseMagnet("magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567", o.torrent));
        CHECK(o.isTorrent());
    }

    std::string factOf(const std::vector<SourceFact> &facts, const std::string &label) {
        for (const auto &f: facts) if (f.label == label) return f.value;
        return "(none)";
    }

    struct Turkish {
        Turkish() { i18n::setLanguage(i18n::Language::Turkish); }
        ~Turkish() { i18n::setLanguage(i18n::Language::English); }
    };
}

TEST(ui2_glide_is_by_time_and_turns_from_where_it_is) {
    CHECK_EQ(ease(0.0f), 0.0f);
    CHECK_EQ(ease(1.0f), 1.0f);
    for (int i = 1; i <= 100; i++) CHECK(ease(i / 100.0f) >= ease((i - 1) / 100.0f));
    CHECK(ease(0.25f) > 0.5f);   // it answers at once
    Glide g(0);
    g.go(100, 10.0, 0.2);
    CHECK_EQ(g.value(10.0), 0.0f);
    CHECK_EQ(g.value(10.2), 100.0f);
    CHECK(g.settled(10.2) && !g.settled(10.1));
    // the same place at the same time, however many frames were drawn
    const float at = g.value(10.07);
    for (double t = 10.0; t < 10.07; t += 0.001) (void) g.value(t);
    CHECK_EQ(g.value(10.07), at);
    // turned round in the middle: no jump, nothing waits for the first movement's end
    g.go(0, 10.07, 0.2);
    CHECK(std::fabs(g.value(10.07) - at) < 0.001f);
    CHECK(g.value(10.09) < at);
    CHECK_EQ(g.value(10.27), 0.0f);
    // the same target again does not start the movement anew
    Glide h(0);
    h.go(10, 0, 0.2);
    h.go(10, 0.1, 0.2);
    CHECK_EQ(h.value(0.2), 10.0f);
    // reduced motion
    Glide r(0);
    r.go(5, 1, 0.2, false);
    CHECK(r.settled(1) && r.value(1) == 5.0f);
    r.go(9, 1, 0.2);
    r.go(9, 1.05, 0.2, false);   // switched off on the way: there at once
    CHECK_EQ(r.value(1.05), 9.0f);
}

TEST(ui2_open_guard_holds_only_for_a_moment) {
    OpenGuard g;
    CHECK(!g.holds(0));
    g.opened(5);
    CHECK(g.holds(5.1));
    CHECK(!g.holds(5.2));
}

TEST(ui2_geometry_is_inside_the_safe_area_and_nothing_overlaps) {
    using namespace layout;
    namespace P = ui2::picker;
    namespace M = ui2::menu;
    CHECK(P::SPINE_X >= SAFE_X && P::SPINE_X + P::SPINE_W <= P::LIST_X);
    CHECK(P::TITLE_Y >= SAFE_Y && P::CHIPS_Y + P::CHIPS_H < P::LIST_Y);
    CHECK(P::BAR_X + P::BAR_W < P::ART_X);
    CHECK(P::LIST_Y + P::LIST_H <= ui2::hints::Y);
    CHECK(ui2::hints::Y + HINTS_H <= SAFE_BOTTOM);
    CHECK((float) (P::ROWS - 1) * P::PITCH + P::ROW_H <= P::LIST_H && (float) P::ROWS * P::PITCH + P::ROW_H > P::LIST_H);
    CHECK(P::RES_X + P::RES_W <= P::REL_X && P::REL_X + P::REL_W <= P::AUDIO_X);
    CHECK(P::RIGHT_X + P::RIGHT_W == P::STATE_X + P::STATE_W);   // one right edge
    CHECK(P::RIGHT_X + P::RIGHT_W < P::LIST_W && P::AUDIO_X + P::AUDIO_W <= P::RIGHT_X);
    CHECK(P::INFO_X + P::INFO_W == SAFE_RIGHT && P::PANEL_Y + P::PANEL_H <= ui2::hints::Y);
    CHECK_EQ(P::ART_X + P::ART_W, SCREEN_W);   // the picture reaches the screen's edge, its text stays inside
    // the side menu: every destination (6 tabs, 4 tools, the sources) above the safe area's bottom
    const int count = 11;
    CHECK(M::itemY(count - 1, 6, count, true) + M::ITEM_H <= SAFE_BOTTOM);
    for (int i = 1; i < count; i++) CHECK(M::itemY(i, 6, count, true) - M::itemY(i - 1, 6, count, true) >= M::ITEM_H);
    CHECK(M::ICON_X >= SAFE_X && M::TEXT_X > M::ICON_X + M::ICON && M::HINTS_X > M::W);
}

TEST(ui2_pages_fit_the_screen) {
    const float right = layout::SAFE_RIGHT, hintsY = layout::HINTS_RULE_Y;
    // Home: four cards of the accordion are whole, the fifth looks in; two rows of the cards below end above the hints
    CHECK(header::X + home::ACC_OPEN + 3 * (home::ACC_SHUT + home::ACC_GAP) <= right);
    CHECK(home::ACC_Y + home::ACC_H < home::ROWS_Y);
    CHECK(home::ROWS_Y + 54 + 170 + 70 <= hintsY);
    // Discover: nine posters whole, the shelf's text and posters inside its pitch, the text above the shelves
    CHECK(header::X + (discover::COLUMNS - 1) * discover::TILE_PITCH + discover::TILE_W <= right);
    CHECK(discover::TILE_Y + discover::TILE_H < discover::PITCH);
    CHECK(discover::PLOT_Y + 2 * 38 < discover::CLIP_Y);
    CHECK(discover::CLIP_Y + discover::CLIP_H <= hintsY);
    // the grids: two whole rows with their titles, seven columns, and the drawer beside the strip
    CHECK(header::X + (catalog::COLUMNS - 1) * catalog::PITCH_X + catalog::POSTER_W <= right);
    CHECK(catalog::GRID_Y + catalog::GRID_H <= hintsY);
    CHECK(catalog::GRID_Y + catalog::DRAWER_LIST_H <= catalog::GRID_Y + catalog::GRID_H);
    CHECK(header::X + catalog::DRAWER_W < header::X + catalog::DRAWER_SHIFT);
    CHECK(sorting::Y + 2 * sorting::PAD + sorting::TITLE_H + sorting::MOST * (sorting::ROW + sorting::GAP) <= hintsY);
}

TEST(ui2_marks_stand_on_the_lines_they_are_centred_on) {
    // the logo and the menu's icons on one axis; the header's logo, title and clock on one middle
    CHECK(menu::ICON_X + menu::ICON / 2 == header::MARK_X + header::MARK_W / 2);
    CHECK(header::MIDDLE == header::Y + header::H / 2);
    // the focus mark in the middle of the room before a row's text, of the plate before an icon
    CHECK(std::fabs(ROW_SLASH_X * 2 + SLASH_W - ROW_TEXT_X) <= 1);
    CHECK(std::fabs((menu::SLASH_X - menu::PLATE_X) - (menu::ICON_X - menu::SLASH_X - SLASH_W)) <= 1);
    // Favourites' channel panel stands beside its list as Live TV's does
    CHECK(header::X + favorites::LIST_W <= live::STAGE_X);
    CHECK(favorites::Y + live::STAGE_H <= hints::Y);
}

namespace {
    // the outlines as libcross2d hands them over (c2d::RectangleShape::getPoint, c2d::CircleShape::getPoint)
    std::vector<raster::Point> roundBox(float x, float y, float w, float h, float r, int perCorner) {
        std::vector<raster::Point> p;
        const float cx[4] = {w - r, r, r, w - r}, cy[4] = {r, r, h - r, h - r};
        for (int i = 0; i < perCorner * 4; i++) {
            const int c = i / perCorner;
            const float a = 90.0f / (float) (perCorner - 1) * (float) (i - c) * 3.141592654f / 180;
            p.push_back({x + r * std::cos(a) + cx[c], y - r * std::sin(a) + cy[c]});
        }
        return p;
    }

    std::vector<raster::Point> circle(float x, float y, float r, int n) {
        std::vector<raster::Point> p;
        for (int i = 0; i < n; i++) {
            const float a = (float) i * 2 * 3.141592654f / (float) n - 3.141592654f / 2;
            p.push_back({x + r + r * std::cos(a), y + r + r * std::sin(a)});
        }
        return p;
    }

    bool same(const raster::Rounded &b, float x, float y, float w, float h, float r) {
        const auto close = [](float a, float c) { return std::fabs(a - c) < 0.1f; };
        return b.is && close(b.x, x) && close(b.y, y) && close(b.w, w) && close(b.h, h) && close(b.radius, r);
    }
}

TEST(ui2_raster_knows_round_boxes_and_circles) {
    std::vector<raster::Point> p = roundBox(10, 20, 300, 80, 4, 8);
    CHECK(same(raster::rounded(p.data(), (int) p.size()), 10, 20, 300, 80, 4));
    p = roundBox(0, 0, 64, 34, 17, 8);          // a switch: its short sides are half circles
    CHECK(same(raster::rounded(p.data(), (int) p.size()), 0, 0, 64, 34, 17));
    p = roundBox(5, 5, 26, 26, 13, 8);          // a box that is a circle
    CHECK(same(raster::rounded(p.data(), (int) p.size()), 5, 5, 26, 26, 13));
    p = circle(100, 50, 14, 30);
    CHECK(same(raster::rounded(p.data(), (int) p.size()), 100, 50, 28, 28, 14));
    // a leaning band and a plain box are neither
    const raster::Point band[4] = {{10, 0}, {20, 0}, {10, 30}, {0, 30}};
    CHECK(!raster::rounded(band, 4).is);
    p = roundBox(0, 0, 64, 34, 17, 8);
    p[3].x += 5;
    CHECK(!raster::rounded(p.data(), (int) p.size()).is);
}

TEST(ui2_raster_patches_cover_the_box_once) {
    for (const auto &b: {raster::Rounded{10, 20, 300, 80, 4, true}, raster::Rounded{0, 0, 64, 34, 17, true}, raster::Rounded{5, 5, 26, 26, 13, true}}) {
        for (const float width: {0.0f, 2.0f}) {
            raster::Patch out[9];
            const int n = raster::patches(b, width, out);
            const float side = (float) raster::maskSide(b.radius, width);
            CHECK(n >= 4 && n <= 9);
            float area = 0;
            for (int i = 0; i < n; i++) {
                CHECK(out[i].x0 >= b.x && out[i].y0 >= b.y && out[i].x1 <= b.x + b.w && out[i].y1 <= b.y + b.h);
                CHECK(out[i].u0 >= 0 && out[i].v0 >= 0 && out[i].u1 <= side && out[i].v1 <= side);
                area += (out[i].x1 - out[i].x0) * (out[i].y1 - out[i].y0);
                for (int j = 0; j < i; j++) {    // half-transparent boxes: no pixel twice
                    CHECK(out[i].x1 <= out[j].x0 || out[j].x1 <= out[i].x0 || out[i].y1 <= out[j].y0 || out[j].y1 <= out[i].y0);
                }
            }
            CHECK(width > 0 ? area <= b.w * b.h : std::fabs(area - b.w * b.h) < 0.5f);
        }
    }
}

TEST(ui2_raster_masks_are_even_on_both_sides) {
    raster::Canvas c(28, 28);
    c.ring({14, 14}, 10, 2);
    c.stroke({14, 6}, {14, 22}, 2);
    c.stroke({6, 14}, {22, 14}, 2);
    const std::vector<uint8_t> m = c.coverage();
    CHECK_EQ(m.size(), (size_t) 28 * 28);
    bool even = true, soft = false;
    for (int y = 0; y < 28; y++) {
        for (int x = 0; x < 28; x++) {
            const int v = m[(size_t) (y * 28 + x)];
            even = even && std::abs(v - m[(size_t) (y * 28 + 27 - x)]) <= 1 && std::abs(v - m[(size_t) ((27 - y) * 28 + x)]) <= 1;
            soft = soft || (v > 40 && v < 215);
        }
    }
    CHECK(even);
    CHECK(soft);
    CHECK_EQ((int) m[14 * 28 + 14], 255);
    CHECK_EQ((int) m[0], 0);
    // a straight line: whole pixels, no grey beside it; mirrored places stay mirrored
    for (const float at: {3.3f, 7.0f, 11.6f}) {
        const float a = raster::crisp(at, 28, 2), b = raster::crisp(28 - at, 28, 2);
        CHECK(std::fabs(a - 1 - std::round(a - 1)) < 0.001f);
        CHECK(std::fabs(a + b - 28) < 0.001f);
        CHECK(std::fabs(a - at) <= 1);
    }
}

TEST(ui2_entrance_counts_drawn_pictures_and_ends) {
    Entrance e;
    CHECK(!e.running());
    CHECK(e.layer().plain());
    e.begin(44, 0, PANEL);
    e.step(10);
    Layer l = e.layer();
    CHECK(e.running() && l.alpha == 0 && l.dx == 44 && l.dy == 0);
    e.step(12);             // a picture that took two seconds counts 1/30 s: the movement is not lost
    CHECK(e.running() && e.layer().alpha > 0 && e.layer().alpha < 1);
    float last = e.layer().dx;
    int steps = 0;
    for (double t = 12; e.running() && steps < 100; steps++) {
        t += 1.0 / 60;
        e.step(t);
        l = e.layer();
        CHECK(l.dx <= last && l.dx >= 0 && l.alpha <= 1);
        last = l.dx;
    }
    CHECK(steps >= 9 && steps <= 13);       // the rest of 0.2 s at 60 pictures a second
    CHECK(e.layer().plain());
    e.begin(0, 24, 0);                      // no length: nothing to do
    CHECK(!e.running() && e.layer().plain());
}

TEST(ui2_layers_add_up_and_are_put_back) {
    CHECK(Layer::current().plain());
    {
        Layer page;
        page.alpha = 0.5f, page.dx = 40, page.still = true;
        const LayerScope a(page);
        {
            Layer box;
            box.alpha = 0.5f, box.dy = 16;
            const LayerScope b(box);
            CHECK(Layer::current().alpha == 0.25f && Layer::current().dx == 40 && Layer::current().dy == 16);
            const LayerOutside out;
            CHECK(Layer::current().plain());
        }
        CHECK(Layer::current().alpha == 0.5f && Layer::current().dy == 0 && Layer::current().still);
    }
    CHECK(Layer::current().plain() && !Layer::current().still);
}

TEST(ui2_player_parts_do_not_meet) {
    namespace H = ui2::hud;
    namespace D = ui2::drawer;
    CHECK(H::Y + H::H == 1080);
    CHECK(H::Y + H::CTL_Y + H::CTL_H <= hints::Y);
    CHECK(H::LINE_Y + 34 <= H::BAR_Y);
    CHECK(H::MARK_Y + H::MARK_H <= H::CTL_Y);
    CHECK(H::SEEK_Y + H::SEEK_H <= H::MARK_Y);
    CHECK(layout::SAFE_X + H::TITLE_W + H::TIME_W <= layout::SAFE_RIGHT);
    CHECK(H::MENU_X + H::MENU_W == layout::SAFE_RIGHT);
    // the longest menu and the waiting panel stand above the band's text, the menu under the clock
    CHECK(H::MENU_BOTTOM - (16 + H::MENU_TITLE_H + H::MENU_ROWS * (H::MENU_ROW + H::MENU_GAP) + 8 + H::MENU_KEYS_H + 12) >= H::EDGE);
    CHECK(1080 - H::MENU_BOTTOM == 1920 - (H::MENU_X + H::MENU_W));      // as far from the right edge as from the lower one
    CHECK(H::INFO_Y + 16 + H::INFO_TITLE_H + 8 * H::INFO_ROW + 24 <= H::Y - H::SHADE_UP);
    CHECK(ui2::glass::Y + ui2::glass::H <= H::Y);
    CHECK(H::NEXT_Y + H::NEXT_H <= H::Y);
    // the next episode's card beside a cover (UI4): the whole cover, 2:3, in the same corner of the screen
    CHECK(H::NEXT_Y + H::TALL_H <= H::Y);
    CHECK(H::TALL_X >= layout::SAFE_X && H::TALL_X + H::TALL_W == layout::SAFE_RIGHT);
    CHECK(H::TALL_ART_W * 3 == H::TALL_H * 2);
    CHECK(H::TALL_TEXT_X >= H::TALL_ART_W + 20 && H::TALL_W - H::TALL_TEXT_X >= 460);
    // Settings > Appearance > Theme
    namespace T = ui2::themes;
    CHECK(T::PAGE_X + 8 * T::CARD_W + 7 * T::CARD_GAP <= layout::SAFE_RIGHT);
    CHECK(T::PAGE_Y + T::PAGE_H + 20 <= T::CARD_Y);
    CHECK(T::NAME_Y + 34 <= hints::Y);
    CHECK(T::INFO_X + (float) (T::COLOURS - 1) * T::SWATCH_STEP + T::SWATCH + 5 <= T::INFO_X + T::INFO_W + 0.5f);
    CHECK(palette::ACCENT_COUNT <= T::COLOURS && 1 + palette::TONE_COUNT <= T::COLOURS && T::SWATCH + 10 < T::SWATCH_STEP + 4);
    // subtitles end above the band's first words (mpv leaves 22 of 720 under them), and no more than a line above them
    CHECK(1080 * H::SUBTITLE_LOWEST / 100 - 33 <= H::Y + H::TITLE_Y - 12);
    CHECK(1080 * H::SUBTITLE_LOWEST / 100 - 33 >= H::Y + H::TITLE_Y - 70);
    // Live TV
    CHECK(H::NAME_X + H::PROGRESS_W <= H::LEFT_X);
    CHECK(H::Y + H::LOGO_Y + H::LOGO_H <= hints::Y);
    CHECK(D::X + D::LIST_W <= D::W);
    CHECK(D::CHANNELS_AT + D::X + D::LIST_W <= D::GROUPS_W);
    CHECK(D::X + D::GROUP_LIST_W <= D::CHANNELS_AT + D::X);
    CHECK(D::LIST_Y + D::LIST_H <= hints::Y);
    CHECK(D::GUIDE_X + D::GUIDE_W == 1920);
    CHECK(D::PAD + D::GUIDE_TEXT_W <= D::GUIDE_W);
    // the opening page: title, line, what runs, what is awaited, hint
    namespace O = ui2::opening;
    CHECK(O::TITLE_BOTTOM < O::LINE_Y && O::LINE_Y + 40 <= O::SWEEP_Y && O::SWEEP_Y + 2 < O::STATUS_Y && O::STATUS_Y + 34 <= hints::Y);
    CHECK(O::X + O::STATUS_W <= layout::SAFE_RIGHT - O::SOURCE_W);
}

TEST(ui2_lists_and_forms_end_above_the_hints) {
    const float bottom = hints::Y - 8, right = layout::SAFE_RIGHT + ui2::live::GUTTER;
    struct Area { float x, y, w, h; };
    for (const Area &a: {Area{ui2::header::X, ui2::favorites::Y, ui2::favorites::LIST_W, ui2::favorites::LIST_H}, Area{ui2::search::LIST_X, ui2::search::LIST_Y, ui2::search::LIST_W, ui2::search::LIST_H},
                         Area{ui2::header::X, ui2::downloads::Y, ui2::downloads::W, ui2::downloads::H}, Area{ui2::header::X, ui2::local::Y, ui2::local::W, ui2::local::H},
                         Area{ui2::settings::X, ui2::settings::Y, ui2::settings::W, ui2::settings::H}, Area{ui2::manage::X, ui2::manage::Y, ui2::manage::W, ui2::manage::H},
                         Area{ui2::live::STAGE_X, ui2::live::Y, ui2::live::STAGE_W, ui2::live::STAGE_H}, Area{ui2::form::X, ui2::form::Y, ui2::form::W, 5 * ui2::form::PITCH + 24 + ui2::form::BUTTON_H}}) {
        CHECK(a.x >= layout::SAFE_X);
        CHECK(a.y >= ui2::header::Y + ui2::header::H);
        CHECK(a.x + a.w <= right);
        CHECK(a.y + a.h <= bottom);
    }
    // columns beside each other
    CHECK(ui2::header::X + ui2::settings::CATS_W <= ui2::settings::X);
    CHECK(ui2::settings::X + ui2::settings::W <= ui2::settings::INFO_X);
    CHECK(ui2::manage::X + ui2::manage::W <= ui2::manage::INFO_X);
    CHECK(ui2::form::X + ui2::form::W <= ui2::form::INFO_X);
    CHECK(ui2::header::X + ui2::live::GROUPS_W <= ui2::live::LIST_X + ui2::live::GUTTER);
    CHECK(ui2::live::LIST_X + ui2::live::LIST_W <= ui2::live::STAGE_X);
    CHECK(ui2::search::X + 12 * ui2::search::KEY_UNIT + 11 * ui2::search::KEY_GAP <= ui2::search::LIST_X);
    CHECK(ui2::favorites::Y >= TABS_Y + 56);
    // the text keyboard's six rows are inside its dialog
    CHECK(ui2::keys::KEYS_Y + 6 * ui2::keys::KEY_H + 5 * ui2::keys::GAP <= ui2::keys::H);
    CHECK(ui2::keys::PAD * 2 + 12 * ui2::keys::UNIT + 11 * ui2::keys::GAP <= ui2::keys::W + 4);
    // detail pages: what is under each other does not meet
    CHECK(ui2::title::FILM_BUTTONS_Y + ui2::title::BUTTON_H <= ui2::title::FILM_LINE_Y);
    CHECK(ui2::title::SERIES_BUTTONS_Y + ui2::title::BUTTON_H <= ui2::title::SEASONS_Y);
    CHECK(ui2::title::POSTER_Y + ui2::title::SERIES_POSTER_H <= ui2::episodes::Y);
}

TEST(ui2_art_book_keeps_addresses_and_forgets_the_oldest) {
    ArtBook b;
    std::string a = "x";
    CHECK(!b.find("p", ArtBook::movie("1"), a));
    CHECK_EQ(a, std::string("x"));
    CHECK(!b.dirty());
    b.note("p", ArtBook::movie("1"), "https://example.invalid/1.jpg");
    b.note("p", ArtBook::series("1"), "");                       // known to have none
    b.note("q", ArtBook::movie("1"), "https://example.invalid/q.jpg");
    CHECK(b.dirty());
    CHECK(b.find("p", "m1", a));
    CHECK_EQ(a, std::string("https://example.invalid/1.jpg"));
    CHECK(b.find("p", "s1", a));
    CHECK_EQ(a, std::string(""));
    CHECK(b.find("q", "m1", a));
    CHECK_EQ(a, std::string("https://example.invalid/q.jpg"));   // another source's title 1

    // written and read back: the same; a second writing changes nothing
    ArtBook c;
    c.read(b.text());
    CHECK(!c.dirty());
    CHECK_EQ(c.text(), b.text());
    b.saved();
    b.note("p", "m1", "https://example.invalid/1.jpg");
    CHECK(!b.dirty());
    b.note("p", "m1", "https://example.invalid/new.jpg");
    CHECK(b.dirty());
    CHECK_EQ(b.size(), (size_t) 3);

    // what would break a line is never kept; a damaged file gives what is whole in it
    b.saved();
    b.note("p", "m2", "https://example.invalid/a\tb");
    b.note("p", "m3\nz", "https://example.invalid/a");
    b.note("", "m4", "https://example.invalid/a");
    b.note("p", "m5", std::string(ArtBook::MAX_ADDRESS + 1, 'a'));
    CHECK(!b.dirty());
    ArtBook d;
    d.read("rubbish\np\tm1\nq\tm7\thttps://example.invalid/7.jpg\n\t\t\n\0half");
    CHECK_EQ(d.size(), (size_t) 1);
    CHECK(d.find("q", "m7", a));

    const int many = (int) ArtBook::MAX + 160;
    for (int i = 0; i < many; i++) {
        d.note("p", ArtBook::movie(std::to_string(i)), "https://example.invalid/" + std::to_string(i));
    }
    CHECK_EQ(d.size(), ArtBook::MAX);
    CHECK(!d.find("p", "m0", a));
    CHECK(d.find("p", "m" + std::to_string(many - 1), a));
}

TEST(ui2_picker_addon_steps_and_kept_place) {
    const std::vector<AddonGroup> g = addonGroups({"a", "a", "a", "b", "c", "c"});
    CHECK_EQ(g.size(), (size_t) 3);
    CHECK(g[1].first == 3 && g[1].count == 1 && g[2].first == 4 && g[2].count == 2);
    CHECK_EQ(addonStep(g, 1, 1), 3);
    CHECK_EQ(addonStep(g, 3, 1), 4);
    CHECK_EQ(addonStep(g, 5, 1), 5);    // the last add-on: stays
    CHECK_EQ(addonStep(g, 5, -1), 4);   // first this add-on's start
    CHECK_EQ(addonStep(g, 4, -1), 3);
    CHECK_EQ(addonStep(g, 2, -1), 0);
    CHECK_EQ(addonStep(g, 0, -1), 0);
    CHECK(addonGroups({}).empty() && addonStep({}, 0, 1) == 0);
    // an add-on listed twice in the account keeps both places
    CHECK_EQ(addonGroups({"a", "b", "a"}).size(), (size_t) 3);

    // rows come in above: the focused row keeps its place on screen
    CHECK_EQ(keepPlace(2, 5, 25, 9, 60), 22);
    CHECK_EQ(keepPlace(0, 3, 3, 9, 60), 0);     // rows below: nothing moves
    CHECK_EQ(keepPlace(0, 3, 8, 9, 11), 2);     // as far as the end allows (the row stays visible)
    for (int first = 0; first < 20; first++)
        for (int now = 0; now < 40; now++) {
            const int f = keepPlace(first, first + 4, now, 9, 40);
            CHECK(f >= 0 && f <= 31 && now >= f && now < f + 9);
        }
    // the add-on's name stays beside its rows
    CHECK_EQ(spineRow(g[0], 0), 0.0f);
    CHECK_EQ(spineRow(g[0], 1.5f), 1.5f);
    CHECK_EQ(spineRow(g[0], 9), 2.0f);
    CHECK_EQ(spineRow(g[2], 1), 4.0f);
}

TEST(ui2_languages_are_short_and_the_viewers_own_comes_first) {
    LanguageLine l = languageLine({"eng", "tur"}, "tur");
    CHECK(l.own == "TR" && l.rest == "EN");
    l = languageLine({"eng", "fra", "tur", "deu"}, "tur");
    CHECK(l.own == "TR" && l.rest == "+3");
    l = languageLine({"eng", "fra", "deu"}, "tur");
    CHECK(l.own.empty() && l.rest == "EN +2");
    l = languageLine({"eng", "eng"}, "");
    CHECK(l.own.empty() && l.rest == "EN");
    CHECK(languageLine({}, "tur").empty());
    CHECK_EQ(addonMark("Orion"), std::string("O"));
    CHECK_EQ(addonMark("[ torrentio ]"), std::string("T"));
    CHECK_EQ(addonMark("\xE2\x9A\xA1 7Film"), std::string("7"));
    CHECK_EQ(addonMark("\xC3\x96rnek"), std::string("\xC3\x96"));
    CHECK_EQ(addonMark(""), std::string("?"));
}

TEST(ui2_source_line_says_only_what_the_source_said) {
    Turkish tr;
    streamchoice::Context c;
    c.audioLanguage = c.subtitleLanguage = "tur";
    const auto o = option("Atlas\n4K", "WEB-DL HEVC 10bit HDR10 DDP5.1 \xF0\x9F\x92\xBE 14.2 GB", "Film.2024.2160p.WEB-DL.HEVC.10bit.HDR10.DDP5.1.mkv");
    SourceLine s = sourceLine(o, c, nullptr, sourceinfo::Badge::Best4K, false, false);
    CHECK(!s.bare);
    CHECK_EQ(s.resolution, std::string("4K"));
    CHECK_EQ(s.release, std::string("WEB-DL"));
    CHECK(s.format.find("HEVC") == 0 && s.format.find("HDR10") != std::string::npos && s.format.find("4K") == std::string::npos);
    CHECK(s.audio.find("DD+") == 0);
    CHECK(s.audioLanguages.empty() && s.subtitleLanguages.empty());   // not stated: nothing shown
    CHECK_EQ(s.size, std::string("14 GB"));
    CHECK(s.tag == Tag::Best4K);
    CHECK(s.state.icon == StateIcon::Link && s.state.tone == Tone::Muted);
    CHECK(sourceLine(o, c, nullptr, sourceinfo::Badge::Best4K, false, true).tag == Tag::LastUsed);
    CHECK(sourceLine(o, c, nullptr, sourceinfo::Badge::Best4K, true, true).tag == Tag::Playing);

    // a source that says nothing: its own words, no guess
    const auto b = option("Yay\xC4\xB1n 1", "", "");
    s = sourceLine(b, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK(s.bare && s.resolution.empty() && s.release.empty() && s.size.empty());
    CHECK_EQ(s.name, std::string("Yay\xC4\xB1n 1"));
    CHECK_EQ(s.note, i18n::tr("source.quality_unknown"));
    const std::vector<SourceFact> facts = sourceFacts(b, c, nullptr);
    for (const auto &f: facts) CHECK(!f.value.empty() && !f.label.empty());
    CHECK_EQ(factOf(facts, i18n::tr("source.f.size")), std::string("(none)"));
    CHECK_EQ(factOf(facts, i18n::tr("source.f.server")), std::string("(none)"));
    CHECK_EQ(factOf(facts, i18n::tr("ui2.f.cache")), std::string("(none)"));
}

// the add-on's cache mark, the way of delivery and the server's answer are three lines, never one "ready"
TEST(ui2_source_state_never_mixes_cache_delivery_and_answer) {
    Turkish tr;
    std::map<std::string, streamfacts::Check> checks;
    streamchoice::Context c;
    c.checks = &checks;
    const auto cached = option("[RD+] Atlas\n1080p", "WEB-DL H264", "Film.2024.1080p.WEB-DL.H264.mkv");
    SourceLine s = sourceLine(cached, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK_EQ(s.state.text, i18n::tr("source.row_cached"));
    CHECK(s.state.icon == StateIcon::Bolt && s.state.tone == Tone::Secondary);
    std::vector<SourceFact> f = sourceFacts(cached, c, nullptr);
    CHECK_EQ(factOf(f, i18n::tr("ui2.f.cache")), i18n::tr("ui2.cache_yes"));
    CHECK_EQ(factOf(f, i18n::tr("source.f.delivery")), i18n::tr("source.delivery_direct"));   // without the cache's word
    CHECK_EQ(factOf(f, i18n::tr("source.f.server")), std::string("(none)"));                  // it was not asked

    streamfacts::Check answer;
    answer.state = streamfacts::Check::State::Available;
    answer.size = 5000000000ll;
    checks[cached.url] = answer;
    s = sourceLine(cached, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK_EQ(s.state.text, i18n::tr("source.available"));
    CHECK(s.state.tone == Tone::Secondary && !s.unusable);   // an answer, not a success
    f = sourceFacts(cached, c, nullptr);
    CHECK(factOf(f, i18n::tr("source.f.server")).find(i18n::tr("source.available")) == 0);
    CHECK_EQ(factOf(f, i18n::tr("ui2.f.cache")), i18n::tr("ui2.cache_yes"));

    // gone / refused / a status clip: said, and never suggested
    checks[cached.url].state = streamfacts::Check::State::Gone;
    s = sourceLine(cached, c, nullptr, sourceinfo::Badge::Recommended, false, false);
    CHECK(s.unusable && s.state.tone == Tone::Bad && s.tag == Tag::None);
    checks[cached.url].state = streamfacts::Check::State::Refused;
    CHECK(sourceLine(cached, c, nullptr, sourceinfo::Badge::None, false, false).unusable);
    checks[cached.url] = answer;
    checks[cached.url].size = 1000000;
    CHECK_EQ(sourceLine(cached, c, nullptr, sourceinfo::Badge::None, false, false).state.text, i18n::tr("source.mark_clip"));

    const auto waiting = option("[RD download] Atlas\n1080p", "WEB-DL", "Film.1080p.WEB-DL.mkv");
    s = sourceLine(waiting, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK(s.state.tone == Tone::Warning && s.state.icon == StateIcon::Download);

    auto t = option("Orion\n1080p", "WEB-DL \xF0\x9F\x91\xA4 214", "Film.1080p.WEB-DL.mkv");
    makeTorrent(t);
    s = sourceLine(t, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK(s.state.icon == StateIcon::Peers && s.state.text.find("214") == 0);
    auto silent = option("Orion\n1080p", "WEB-DL", "Film.1080p.WEB-DL.mkv");
    makeTorrent(silent);
    s = sourceLine(silent, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK(s.state.icon == StateIcon::Ask && s.state.tone == Tone::Muted);
    auto none = option("Orion\n1080p", "WEB-DL \xF0\x9F\x91\xA4 0", "Film.1080p.WEB-DL.mkv");
    makeTorrent(none);
    CHECK(sourceLine(none, c, nullptr, sourceinfo::Badge::None, false, false).state.tone == Tone::Warning);
}

TEST(ui2_details_end_with_the_whole_file_name) {
    Turkish tr;
    streamchoice::Context c;
    const std::string file = "Film.2024.2160p.UHD.BluRay.REMUX.HEVC.10bit.DV.HDR10.TrueHD.Atmos.7.1.TR.EN.FR.DE-GROUP.mkv";
    const std::vector<SourceFact> f = sourceFacts(option("Atlas\n4K", "", file), c, nullptr);
    CHECK(!f.empty() && f.back().value == file && f.back().longName);
    CHECK(factOf(f, i18n::tr("source.f.picture")).find("HDR10") == std::string::npos);   // on its own line
    CHECK(factOf(f, "HDR").find("Dolby Vision") != std::string::npos);
}

TEST(ui2_a_source_text_has_no_picture_the_fonts_lack) {
    streamchoice::Context c;
    const sources::StreamOption o = option("\xF0\x9F\x8E\xAC Atlas", "\xF0\x9F\x91\xA4 27 Night \xF0\x9F\x8F\xB7\xEF\xB8\x8F train", "");
    const SourceLine s = sourceLine(o, c, nullptr, sourceinfo::Badge::None, false, false);
    CHECK_EQ(s.name, std::string("Night train"));
    for (const SourceFact &f: sourceFacts(o, c, nullptr)) {
        CHECK(f.value.find("\xF0\x9F") == std::string::npos);
    }
}

TEST(ui2_pictures_are_given_back_together_when_nothing_moves) {
    DeferredFree d;
    int freed = 0;
    auto add = [&](int64_t bytes) { d.add(bytes, [&freed] { freed++; }); };
    double t = 0;
    for (int i = 0; i < 30; i++, t += 0.016) {   // scrolling: a picture leaves in every pass
        add(256 * 1024);
        CHECK(!d.tick(t, true));
    }
    CHECK_EQ(freed, 0);
    CHECK(!d.tick(t + 0.05, false));
    CHECK(d.tick(t + 0.2, false));               // quiet: all in one batch
    CHECK_EQ(freed, 30);
    CHECK_EQ(d.stats().batches, (uint64_t) 1);
    CHECK_EQ(d.stats().pendingBytes, (int64_t) 0);
    // never above the limit, however long the movement lasts
    for (int i = 0; i < 1000; i++, t += 0.016) {
        add(1024 * 1024);
        d.tick(t, true);
        CHECK(d.stats().pendingBytes < DeferredFree::MAX_BYTES);
    }
    CHECK_EQ(d.stats().worstBytes, DeferredFree::MAX_BYTES);
    // a movement without an end: the oldest does not wait longer than MAX_AGE
    d.flush();
    freed = 0;
    add(1);
    d.tick(100, true);
    CHECK(!d.tick(100 + DeferredFree::MAX_AGE - 0.1, true));
    CHECK(d.tick(100 + DeferredFree::MAX_AGE, true));
    CHECK_EQ(freed, 1);
    // a release that drops another picture: the next batch takes it
    d.add(1, [&] { add(1); });
    d.flush();
    CHECK_EQ(d.count(), (size_t) 1);
    d.flush();
    CHECK_EQ(d.count(), (size_t) 0);
}

TEST(ui2_a_stream_is_not_interrupted_while_data_comes) {
    using namespace patience;
    Flow f;
    f.begin(100);
    CHECK(f.arriving(119) && !f.arriving(120));
    // a slow connection: a little every 15 s
    double t = 100;
    for (int i = 0; i < 20; i++) {
        t += 15;
        f.sample(i, 1000 * i, t);
        CHECK(f.quiet(t) == 0 && f.arriving(t + 14));
    }
    // the same numbers again are no data
    f.sample(19, 19000, t + 10);
    CHECK(f.quiet(t + 19) == 19 && !f.arriving(t + 20));
    // only the bytes move (what is held is full): still data
    f.sample(19, 19001, t + 21);
    CHECK(f.arriving(t + 40));
    f.begin(t + 100);
    CHECK(f.arriving(t + 101));

    for (StabilityPreset p: {StabilityPreset::Fast, StabilityPreset::Balanced, StabilityPreset::MaxStability}) {
        const stability::Policy old = stability::policy(p), film = policy(p, false), live = policy(p, true);
        CHECK(film.stallReconnect > old.stallReconnect && film.openTimeout >= old.openTimeout);
        CHECK(film.stallHardLimit >= NEVER);
        CHECK(live.stallReconnect <= film.stallReconnect && live.stallReconnect < live.stallHardLimit);
        // opening: past the limit only while data comes, and never for ever
        Flow o;
        o.begin(0);
        o.sample(1, 1, 90);
        CHECK(patience::opening(5, o, film, 5) == 5);
        CHECK(patience::opening(100, o, film, 100) == film.openTimeout);
        CHECK(patience::opening(111, o, film, 111) == 111);
        o.sample(2, 2, OPEN_MOST);
        CHECK(patience::opening(OPEN_MOST, o, film, OPEN_MOST) == OPEN_MOST);
    }
}

TEST(ui2_the_receive_buffer_is_asked_for_network_streams_only) {
    receivebuffer::Size s;
    s.system = s.used = 65536;
    CHECK_EQ(receivebuffer::option("https://a.example/f.mkv", s), std::string(""));      // nothing larger is accepted
    s.asked = s.used = 1 << 20;
    const std::string o = "stream-lavf-o-append=recv_buffer_size=1048576";
    CHECK_EQ(receivebuffer::option("https://a.example/f.mkv", s), o);
    CHECK_EQ(receivebuffer::option("http://a.example/live.ts", s), o);
    CHECK_EQ(receivebuffer::option("http://127.0.0.1:8090/t/1", s), std::string(""));
    CHECK_EQ(receivebuffer::option("/data/PS4IPTV/downloads/a.mkv", s), std::string(""));
    CHECK_EQ(receivebuffer::option("smb://nas/films/a.mkv", s), std::string(""));
    const receivebuffer::Size &here = receivebuffer::size();        // this computer's
    CHECK(here.system > 0 && (here.asked == 0 ? here.used == here.system : here.used > here.system));
}

TEST(ui2_a_title_has_one_landscape_picture_in_the_size_needed) {
    CHECK_EQ(imdbPicture("tt0111161", true), std::string("https://images.metahub.space/background/small/tt0111161/img"));
    CHECK_EQ(imdbPicture("tt0111161", false), std::string("https://images.metahub.space/background/medium/tt0111161/img"));
    for (const char *id: {"", "tt", "tt12", "kitsu:1", "tt0111161:1:2", "tt01111x1", "tmdb:603"}) {
        CHECK_EQ(imdbPicture(id, true), std::string(""));
    }
    const std::string t = "https://image.tmdb.org/t/p/";
    CHECK_EQ(sizedPicture(t + "original/a.jpg", true), t + "w780/a.jpg");
    CHECK_EQ(sizedPicture(t + "w1280/a.jpg", false), t + "w1280/a.jpg");
    CHECK_EQ(sizedPicture(t + "w500/a.jpg", true), t + "w500/a.jpg");
    CHECK_EQ(sizedPicture(t + "original", true), t + "original");
    CHECK_EQ(sizedPicture("http://provider.example/b/original/a.jpg", true), std::string("http://provider.example/b/original/a.jpg"));
    CHECK_EQ(sizedPicture("", true), std::string(""));
}

TEST(ui2_more_landscape_pictures_leave_the_others_their_room) {
    using namespace images::art;
    const int64_t one = page(BACKDROP.w, BACKDROP.h, true).bytes, before = 48ll * 1024 * 1024 - 2 * one;   // 1.1.1: two in 48 MiB
    CHECK(MEMORY_BYTES - MAX_BACKDROPS * one >= before);        // posters, cards and logos lose nothing
    CHECK(MEMORY_BYTES <= 64ll * 1024 * 1024);
}

TEST(ui2_the_order_panel_offers_what_the_list_knows) {
    using iptv::SortMode;
    iptv::SortSupport none, all;
    all.added = all.year = all.rating = true;
    std::set<SortMode> seen;
    const auto rows = ordersOf(all, iptv::ContentType::Movie);
    CHECK((int) rows.size() + 2 <= sorting::MOST);
    for (const Order &o: rows) {
        CHECK(!o.name.empty());
        CHECK(!o.turns() || (!o.ways[0].empty() && !o.ways[1].empty() && o.ways[0] != o.ways[1]));
        seen.insert(o.modes[0]);
        seen.insert(o.modes[1]);
    }
    CHECK((int) seen.size() == (int) SortMode::Count);       // every saved order has its row
    for (const Order &o: ordersOf(none, iptv::ContentType::Series)) {
        CHECK(none.supports(o.modes[0]) && none.supports(o.modes[1]));
    }
    CHECK(ordersOf(all, iptv::ContentType::Series)[2].name != rows[2].name);     // added / updated
}

TEST(ui2_rows_follow_without_a_jump) {
    // after a rest (one long picture) a row's glide starts softly, never passes its goal, and ends
    Follow f;
    float before = 0;
    int pictures = 0;
    for (; pictures < 200 && f.pos != 1; pictures++) {
        f.step(1, pictures == 0 ? 0.4 : 1 / 60.0);
        CHECK(f.pos >= before && f.pos <= 1);
        CHECK(f.pos - before < 0.25f);
        before = f.pos;
    }
    CHECK(f.pos == 1 && pictures > 8 && pictures < 45);
}

TEST(ui2_percentiles_are_exact) {
    Times t;
    CHECK_EQ(t.percentile(0.95), 0.0);
    for (int i = 100; i >= 1; i--) t.add(i);
    CHECK_EQ(t.percentile(0.95), 95.0);
    CHECK_EQ(t.percentile(0.99), 99.0);
    CHECK_EQ(t.percentile(0.5), 50.0);
    CHECK_EQ(t.worst(), 100.0);
    CHECK_EQ(t.average(), 50.5);
    CHECK_EQ(t.above(90), (size_t) 10);
}

TEST(ui2_ice_is_an_accent_and_white_stays_the_default) {
    const int ice = palette::accentIndex("ice");
    CHECK_EQ(ice, palette::ACCENT_COUNT - 1);   // the end: every other accent keeps its place
    CHECK_EQ(palette::DEFAULT_ACCENT, 0);
    for (i18n::Language l: i18n::languages()) CHECK(!i18n::lookup(l, "appearance.accent.ice").empty());
}

// IPTV panels send an episode's poster where others send a still: the frames take the pictures' shape (ui2/geometry.h)
TEST(ui2_episode_frames_have_the_shape_of_their_pictures) {
    namespace E = ui2::episodes;
    const E::Frame unknown = E::frameFor(0), still = E::frameFor(16.0f / 9), poster = E::frameFor(2.0f / 3), old = E::frameFor(4.0f / 3);
    CHECK(unknown.w == E::SHUT && unknown.h == E::H && unknown.visible == E::VISIBLE && !unknown.tall);
    CHECK(still.w == E::SHUT && still.h == E::H && still.visible == E::VISIBLE);
    CHECK(poster.tall && poster.w == 132 && poster.h == E::TALL_H && poster.visible == 7);
    CHECK(!old.tall && old.w == 225 && old.h == E::H);
    for (const float a: {0.3f, 0.6f, 0.66f, 0.75f, 0.89f, 0.95f, 1.0f, 1.33f, 1.6f, 1.78f, 2.4f}) {
        const E::Frame f = E::frameFor(a);
        // the whole cards end where the four wide ones did, and the line has cards enough (EpisodeStrip::CARDS)
        CHECK(E::OPEN + (float) (f.visible - 1) * (f.w + E::GAP) <= E::OPEN + (E::VISIBLE - 1) * (E::SHUT + E::GAP) + 0.5f);
        CHECK(f.visible >= E::VISIBLE && f.visible + 4 <= 12);
        // no picture is stretched, cut by more than a sixth, or outside its frame
        const E::Spot s = E::placeIn(f, a);
        CHECK(s.x >= 0 && s.y >= 0 && s.x + s.w <= f.w + 1 && s.y + s.h <= f.h + 1);
        const float shape = s.w / s.h;
        CHECK(shape / a < 1.21f && a / shape < 1.21f);
    }
    // one still among posters, one poster among stills: whole, in the middle
    const E::Spot in = E::placeIn(still, 2.0f / 3), wide = E::placeIn(poster, 16.0f / 9);
    CHECK(in.h == E::H && in.w == 113 && in.x == 93);
    CHECK(wide.w == 132 && wide.h == 74 && wide.y == 61);
    // the captions under the tallest frame end above the hints
    CHECK(E::Y + E::TALL_H + 38 + 28 <= ui2::hints::Y);
}
