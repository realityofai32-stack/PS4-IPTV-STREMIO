// Home's entries (what Continue watching says of an episode), the menu's order for L1 / R1, the Settings gear and the
// player's steps.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/home_cards.h"
#include "../../src/app/player_steps.h"
#include "../../src/i18n/i18n.h"
#include "../../src/platform/input_actions.h"

using iptv::ContentType;

namespace {
    HistoryEntry entry(ContentType t, double pos, double dur, bool watched = false) {
        HistoryEntry h;
        h.type = t;
        h.id = "x";
        h.name = "Pilot";
        h.seriesId = t == ContentType::Series ? "s1" : "";
        h.seriesName = "The Series";
        h.season = 1;
        h.episode = 3;
        h.position = pos;
        h.duration = dur;
        h.watched = watched;
        return h;
    }
}

TEST(home_an_episode_is_named_by_its_number_and_title) {
    i18n::setLanguage(i18n::Language::English);
    HistoryEntry e = entry(ContentType::Series, 1200, 2700);
    CHECK_EQ(homecards::episodeLine(e), std::string("S01E03 \xC2\xB7 Pilot"));
    CHECK(!homecards::isUpNext(e));
    e.name = "";
    CHECK_EQ(homecards::episodeLine(e), "S01E03 \xC2\xB7 " + i18n::tr("episode.number", {"3"}));
    HistoryEntry next = entry(ContentType::Series, 0, 2700);
    next.upNext = true;
    CHECK(homecards::isUpNext(next));
    HistoryEntry movie = entry(ContentType::Movie, 0, 6000);
    movie.upNext = true;
    CHECK(!homecards::isUpNext(movie));           // a film has no next episode
}

// ---- the Settings gear, L1 / R1 through the menu's destinations

#include <cmath>

#include "../../src/app/home_nav.h"
#include "../../src/ui/icon_shapes.h"

TEST(home_settings_icon_is_a_gear_like_the_other_icons) {
    const float s = 64, c = s / 2;
    std::vector<ui::icons::Point> p = ui::icons::gear(c, c, s);
    CHECK_EQ(p.size(), (size_t) (4 * ui::icons::GEAR_TEETH));
    float maxR = 0, minR = 1e9f, prev = -1e9f;
    double turn = 0;
    for (size_t i = 0; i < p.size(); i++) {
        float r = std::hypot(p[i].x - c, p[i].y - c);
        maxR = std::max(maxR, r);
        minR = std::min(minR, r);
        // star-shaped around the centre: the angle only ever increases (the fan fill and the outline both work)
        float a = std::atan2(p[i].y - c, p[i].x - c);
        if (i > 0) {
            float d = a - prev;
            while (d < 0) {
                d += 2 * 3.14159265f;
            }
            CHECK(d > 0 && d < 3.14159265f);
            turn += d;
        }
        prev = a;
    }
    // closing the outline (last point -> first) completes exactly one turn around the centre
    float close = std::atan2(p[0].y - c, p[0].x - c) - prev;
    while (close < 0) {
        close += 2 * 3.14159265f;
    }
    CHECK(close > 0 && std::fabs(turn + close - 2 * 3.14159265) < 0.001);
    // the same size as the other icons (the favorites star's points reach 0.24 x the button): teeth stand out
    CHECK(std::fabs(maxR - 0.235f * s) < 0.01f && std::fabs(minR - 0.175f * s) < 0.01f);
    CHECK(maxR - minR > 0.05f * s && maxR <= 0.25f * s);
    CHECK(ui::icons::GEAR_HUB * s > 2 && ui::icons::GEAR_HUB < ui::icons::GEAR_INNER / 2);
    // inside the round button
    for (const auto &q: p) {
        CHECK(q.x > 0 && q.x < s && q.y > 0 && q.y < s);
    }
}

// §15: L1 / R1 on a tab's page open the neighbouring tab; the ends stop; a page that is not a tab is not taken
TEST(nav_l1_r1_step_through_the_tabs) {
    enum S { Home, Discover, Live, Movies, Series, Local, Search };
    const std::vector<S> tabs = {Home, Discover, Live, Movies, Series, Local};
    CHECK(homenav::sectionStep(tabs, Home, 1) == 1);
    CHECK(homenav::sectionStep(tabs, Movies, -1) == 2);
    CHECK(homenav::sectionStep(tabs, Series, 1) == 5);
    CHECK(homenav::sectionStep(tabs, Home, -1) == -1);     // the first tab: nothing further
    CHECK(homenav::sectionStep(tabs, Local, 1) == -1);     // the last tab
    CHECK(homenav::sectionStep(tabs, Search, 1) == -2);    // an icon page keeps its own L1 / R1
    const std::vector<S> playlist = {Home, Live, Local};   // an M3U source: no Discover, Movies, Series
    CHECK(homenav::sectionStep(playlist, Live, 1) == 2);
    CHECK(homenav::sectionStep(playlist, Movies, 1) == -2);
}

// §11.2: subtitle timing in even 0.25 s steps, 0.00 in the middle, wide range; §12: speeds, 1x the default
TEST(player_subtitle_timing_and_speed_steps) {
    using namespace playersteps;
    // §11.2: 0.25 s steps from 0.00, no user-facing limit (owner 2026-12-15: the ±60 s of P3 removed)
    CHECK(stepDelay(0, 1) == 0.25 && stepDelay(0, -1) == -0.25 && stepDelay(0.25, -1) == 0.0);
    double v = 0;
    for (int i = 0; i < 1000; i++) {
        v = stepDelay(v, 1);
    }
    CHECK(v == 250.0);                                   // far beyond P3's 60 s, exact (no drift after 1000 presses)
    CHECK(stepDelay(-59.75, -4) == -60.75);
    CHECK(snapDelay(7.3) == 7.25 && snapDelay(-13.4) == -13.5);
    CHECK(snapDelay(1e9) == DELAY_SAFETY && snapDelay(-1e9) == -DELAY_SAFETY);   // only the numerical bound
    CHECK(snapDelay(std::nan("")) == 0 && snapDelay(INFINITY) == 0);
    CHECK(!std::signbit(snapDelay(-0.1)));                 // never "-0.00"
    TimingAdjust t(0);
    CHECK(t.apply(PadButton::Right, false, 0) == TimingAdjust::Result::Changed && t.value == 0.25);
    CHECK(t.apply(PadButton::Left, false, 0) == TimingAdjust::Result::Changed && t.value == 0);
    CHECK(t.apply(PadButton::Left, true, 3) == TimingAdjust::Result::Changed && t.value == -0.25);
    CHECK(t.apply(PadButton::Left, true, DELAY_FAST_AFTER) == TimingAdjust::Result::Changed && t.value == -1.25);
    CHECK(t.apply(PadButton::R1, false, 0) == TimingAdjust::Result::Changed && t.value == 3.75);
    CHECK(t.apply(PadButton::L1, false, 0) == TimingAdjust::Result::Changed && t.value == -1.25);
    CHECK(t.apply(PadButton::Square, false, 0) == TimingAdjust::Result::Changed && t.value == 0);
    CHECK(t.apply(PadButton::Square, false, 0) == TimingAdjust::Result::None);
    CHECK(t.apply(PadButton::Up, false, 0) == TimingAdjust::Result::None);
    CHECK(t.apply(PadButton::Cross, true, 2) == TimingAdjust::Result::None);   // a held Cross from the menu
    CHECK(t.apply(PadButton::Circle, false, 0) == TimingAdjust::Result::Done);
    TimingAdjust edge(DELAY_SAFETY);
    CHECK(edge.apply(PadButton::Right, false, 0) == TimingAdjust::Result::None && edge.value == DELAY_SAFETY);
    CHECK(SPEEDS[speedIndex(1)] == 1.0 && SPEEDS[speedIndex(1.26)] == 1.25 && SPEEDS[speedIndex(9)] == 2.0);
}

// NEXT1-FIX1: every destination of the navigation; a press opens the neighbour, a hold walks the highlight and opens
// what it rests on when let go; the ends stop; the other button never steps a walk
TEST(nav_shoulder_walk_through_every_destination) {
    enum S { Home, Discover, Live, Movies, Series, Local, Search, Favorites, Downloads, Settings, Profiles };
    const std::vector<S> dest = {Home, Discover, Live, Movies, Series, Local, Search, Favorites, Downloads, Settings};
    const int n = (int) dest.size();
    // a press on Local Media now reaches Search (the NEXT1 console run: it stopped at Local Media)
    CHECK(homenav::sectionStep(dest, Local, 1) == 6);
    CHECK(homenav::sectionStep(dest, Settings, 1) == -1 && homenav::sectionStep(dest, Home, -1) == -1);
    CHECK(homenav::sectionStep(dest, Profiles, 1) == -2);   // not a destination: not taken
    // held R1 from Home: the press opened Discover, 7 repeats walk to Settings and further repeats stay there
    homenav::ShoulderWalk w;
    CHECK(!w.walking() && w.highlighted() == -1 && w.release() == -1 && !w.step(1, n));
    w.start(1, 1);
    CHECK(w.walking() && w.highlighted() == 1);
    for (int i = 0; i < 7; i++) CHECK(w.step(1, n));
    CHECK(w.highlighted() == 8);
    for (int i = 0; i < 5; i++) CHECK(w.step(1, n));
    CHECK(w.highlighted() == 9);                     // Settings: the end, no wrap
    CHECK(!w.step(-1, n) && w.highlighted() == 9);   // L1's repeat never steps an R1 walk
    CHECK(w.release() == 9 && !w.walking());         // let go: Settings opens
    // a press with no repeat (a tap): nothing more opens at the release
    w.start(4, -1);
    CHECK(w.release() == -1);
    // held L1 from Series: the press opened Movies (3), the walk ends at Home (0)
    w.start(3, -1);
    for (int i = 0; i < 9; i++) w.step(-1, n);
    CHECK(w.highlighted() == 0 && w.release() == 0);
    // a playlist source (Home, Live TV, Local Media + the four icons): the indexes follow its own list
    const std::vector<S> playlist = {Home, Live, Local, Search, Favorites, Downloads, Settings};
    CHECK(homenav::sectionStep(playlist, Local, 1) == 3 && homenav::sectionStep(playlist, Search, -1) == 2);
    w.start(1, 1);
    for (int i = 0; i < 20; i++) w.step(1, (int) playlist.size());
    CHECK(w.release() == 6);
    // cancelled (a modal opened, the page changed under it): nothing opens
    w.start(2, 1);
    w.step(1, n);
    w.cancel();
    CHECK(!w.walking() && w.release() == -1);
}

// NEXT3 §11 (owner, NEXT2 console use): the source chip right of the icons is the last destination: R1 on Settings
// reaches it, L1 from it returns to Settings, a hold walks onto it and stops there; it opens no page (App focuses the
// chip on Home; the active source changes only in the selector Cross opens)
TEST(nav_source_chip_is_the_last_destination) {
    enum S { Home, Discover, Live, Movies, Series, Local, Search, Favorites, Downloads, Settings, Source };
    const std::vector<S> dest = {Home, Discover, Live, Movies, Series, Local, Search, Favorites, Downloads, Settings,
                                 Source};
    const int n = (int) dest.size();
    CHECK(homenav::sectionStep(dest, Settings, 1) == 10);   // R1 on Settings: the chip
    CHECK(homenav::sectionStep(dest, Source, -1) == 9);     // L1 on the chip: Settings again
    CHECK(homenav::sectionStep(dest, Source, 1) == -1);     // the end: nothing further, no wrap
    homenav::ShoulderWalk w;
    w.start(1, 1);                                          // held R1 from Home
    for (int i = 0; i < 30; i++) w.step(1, n);
    CHECK(w.highlighted() == 10 && w.release() == 10);      // the walk rests on the chip
    w.start(9, -1);                                         // held L1 from the chip: the press opened Settings
    for (int i = 0; i < 30; i++) w.step(-1, n);
    CHECK(w.release() == 0);                                // ... and walks back to Home
    // a playlist source keeps its own list, the chip last
    const std::vector<S> playlist = {Home, Live, Local, Search, Favorites, Downloads, Settings, Source};
    CHECK(homenav::sectionStep(playlist, Settings, 1) == 7 && homenav::sectionStep(playlist, Source, -1) == 6);
}
