// Search across Movies, Series and Live TV, from the prebuilt per-catalog indexes (iptv/search_index.h):
// nothing is normalized per keypress and no server request is made.
//
// Top: the query in a full-width field. Left: a compact on-screen keyboard (typing searches as you go, 200 ms
// after the last key). Right, owning the rest of the screen: All / Movies / Series / Live TV filters with their
// counts (L2 / R2; L1 / R1 are the navigation's, NEXT2 §5), the result count and the results with their type and poster / logo; before the first query
// a short left-aligned instruction sits where the results will be. Geometry: ui2/geometry.h. Opening Search loads the Movies / Series catalogs lazily
// (saved copy first) when needed; results appear as each catalog becomes ready.
//
// Playlist (M3U) sources only have Live TV: the filters are All / Live TV. Search covers the source that is
// open (like Favorites and Recently Watched, which are per source). A refreshed playlist re-runs the query.
//
// Stremio add-ons: the add-ons' own search is asked too (every catalog that answers a search, REMOTE_DELAY after the
// last key), its titles added after the ones already in the lists. An episode search ("dark s01e03", "dark 1x03",
// "dark sezon 1 bölüm 3") searches for the series and puts "Dark · S01 E03" first: it opens the series on that
// episode.

#include <set>

#include "common.h"
#include "../core/format.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../iptv/episode_query.h"
#include "../ui/keyboard_model.h"

#include "../ui2/parts.h"

using namespace c2d;
using namespace iptv;

namespace {

    const double DEBOUNCE = 0.2;
    const size_t MOVIE_LIMIT = 400;
    const size_t SERIES_LIMIT = 200;
    const size_t LIVE_LIMIT = 200;

    const char *FILTER_KEYS[] = {"search.filter_all", "home.movies", "home.series", "home.live_tv"};

    // seconds after the last key before the add-ons are asked (NG28: 1.0, was 0.7: on the controller's keyboard a
    // key takes longer than 0.7 s, so every key asked the add-ons; an answer in flight is cancelled by the next)
    const double REMOTE_DELAY = 1.0;
    const size_t EPISODE_SHORTCUTS = 3;

    struct Result {
        ContentType type;
        int index;   // into the catalog of that type (remote: into the add-ons' answer)
        int score;
        bool remote = false;   // from the add-ons' search, not in the lists
        int season = 0;        // an episode shortcut: the series opened on this season / episode
        int episode = 0;
    };

    class SearchScreen : public Screen, public ui::ListView::Adapter {
    public:
        int navSection() const override { return (int) screens::Section::Search; }   // NEXT1-FIX1
        bool atLeftEdge() const override { return zone == 0 && keyboard.focusCol() == 0; }
        SearchScreen(App &a, int initialFilter) : Screen(a), keyboard("", 120, KeyboardModel::Layout::Search),
                                                  filter(initialFilter < 0 || initialFilter > 3 ? 0 : initialFilter) {
            playlist = app.session().profile.isPlaylist();
            filters = playlist ? std::vector<int>{0, 3} : std::vector<int>{0, 1, 2, 3};
            if (std::find(filters.begin(), filters.end(), filter) == filters.end()) {
                filter = 0;
            }
            liveGen = app.session().liveGeneration;
            ui::background(this);
            build();
        }

        ~SearchScreen() override {
            remoteToken.cancel();
        }

        const char *name() const override { return "search"; }

        void onEnter() override {
            app.vod().openMovies(app.session().profile);
            app.vod().openSeries(app.session().profile);
            vodGen = app.vod().generation();
            refresh();
        }

        void onResume() override {
            if (app.session().liveGeneration != liveGen) {
                liveGen = app.session().liveGeneration;
                all.clear();   // live indices are stale
                shown.clear();
                if (!lastQuery.empty()) {
                    run(true);
                }
                refresh();
            }
            if (app.vod().generation() != vodGen) {
                // a catalog was refreshed meanwhile: the result indices are stale, search again first
                vodGen = app.vod().generation();
                if (!lastQuery.empty()) {
                    run(true);
                }
                refresh();
            }
            requestImages();
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        void tick(double now) override {
            if (app.session().liveGeneration != liveGen) {
                // the playlist was refreshed: Live TV results point into the old list, search again
                liveGen = app.session().liveGeneration;
                all.clear();
                shown.clear();
                if (!lastQuery.empty()) {
                    run(true);
                }
                refresh();
                redraw();
            }
            if (dueAt > 0 && now >= dueAt) {
                dueAt = 0;
                run(false);
                redraw();
            }
            if (remoteDueAt > 0 && now >= remoteDueAt) {
                remoteDueAt = 0;
                askAddons();
            }
            // a catalog finished loading or was refreshed: search again so its results appear
            if (app.vod().generation() != vodGen) {
                vodGen = app.vod().generation();
                if (!lastQuery.empty()) {
                    run(true);
                }
                refresh();
                redraw();
            }
            if (app.images().generation() != imageGen) {
                imageGen = app.images().generation();
                list->reload();
                redraw();
            }
        }

        // ------------------------------------------------------------------ results list
        int count() override { return (int) shown.size(); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h);
            r.tile = new ui2::Tile(r.bg, FloatRect(ui2::ROW_TEXT_X, 8, 67, 100), theme::CAPTION - 4);
            r.logo = new ui::LogoView(FloatRect(40, (h - 64) / 2, 112, 64), 26, 6, 1.25f);
            r.bg->add(r.logo);
            r.title = ui::label(r.bg, "", theme::HEADING, 132, 20, ui::Weight::SemiBold);
            r.title->setMaxWidth(w - 132 - 40);
            r.meta = ui::label(r.bg, "", theme::LABEL, 132, 67, ui::Weight::Regular, theme::textSecondary());
            r.meta->setMaxWidth(w - 132 - 40);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int index, bool, bool focused) override {
            const Result &res = shown[(size_t) index];
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                r.bg->setState(focused);
                r.title->setColor(focused ? theme::textStrong() : theme::textPrimary());
                bool live = res.type == ContentType::Live;
                ui2::show(r.tile, !live);
                r.tile->setDim(!focused);
                r.logo->setVisibility(live ? Visibility::Visible : Visibility::Hidden);
                std::string sep = " \xC2\xB7 ";
                if (live) {
                    const LiveChannel &c = app.session().live.channels()[(size_t) res.index];
                    std::shared_ptr<ImageSet> img = app.images().get(ImageKind::Logo, c.icon);
                    r.logo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
                    ui2::logoGround(r.logo, img);
                    r.title->setText(c.name);
                    std::string category = categoryName(c.categoryId);
                    r.meta->setText(category.empty() ? tr("home.kind_live") : tr("home.kind_live") + sep + category);
                } else if (res.type == ContentType::Movie) {
                    const Movie &m = movieOf(res);
                    std::shared_ptr<ImageSet> img = app.images().get(ImageKind::Poster, m.icon);
                    r.tile->set(m.title, img);
                    r.title->setText(m.title);
                    std::string meta = tr("home.kind_movie");
                    if (m.year > 0) {
                        meta += sep + std::to_string(m.year);
                    }
                    if (m.rating > 0) {
                        meta += sep + fmt::rating(m.rating);
                    }
                    dl::Item d;
                    if (app.downloads().findCompleted(app.session().profile.id, dl::Kind::Movie, m.streamId, d)) {
                        meta += sep + "\xE2\x86\x93 " + tr("download.badge");   // downloaded: plays offline
                    }
                    r.meta->setText(meta);
                } else {
                    const Series &se = seriesOf(res);
                    std::shared_ptr<ImageSet> img = app.images().get(ImageKind::Poster, se.cover);
                    r.tile->set(se.title, img);
                    r.title->setText(res.season > 0 ? se.title + sep + (res.episode > 0 ? fmt::episodeCode(res.season, res.episode)
                                                                                         : tr("detail.season_number", {std::to_string(res.season)}))
                                                    : se.title);
                    std::string meta = tr(res.season > 0 ? "search.episode_shortcut" : "home.kind_series");
                    if (se.year > 0) {
                        meta += sep + std::to_string(se.year);
                    }
                    if (!se.genre.empty()) {
                        meta += sep + se.genre;
                    }
                    r.meta->setText(meta);
                }
            }
        }

        // ------------------------------------------------------------------ input
        // physical keyboard: typing always edits the query (searching as you go); Enter shows the results, and in
        // the results opens the selected one (Cross)
        bool handleKey(const kbd::Event &k) override {
            if (k.key == kbd::Key::Enter && zone == 1) {
                return false;   // Cross: open the selected result
            }
            switch (keyboard.applyKey(k)) {
                case KeyboardModel::KeyResult::Edited:
                    edited();
                    return true;
                case KeyboardModel::KeyResult::Ok:
                    flush();
                    if (!shown.empty()) {
                        setZone(1);
                    }
                    return true;
                case KeyboardModel::KeyResult::Cancel:
                case KeyboardModel::KeyResult::Unhandled:
                    return false;   // Escape = Circle, arrows move
                default:
                    return true;
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::L2:
                case PadButton::R2:
                    if (!e.repeat) {
                        // NEXT2 §5: the filters, in the keyboard and in the results alike (L1 / R1 are the
                        // navigation's, App::switchSection); they stop at their ends (NEXT1-FIX1)
                        const int n = (int) filters.size();
                        const int at = (int) (std::find(filters.begin(), filters.end(), filter) - filters.begin());
                        const int to = at + (e.button == PadButton::L2 ? -1 : 1);
                        if (to >= 0 && to < n) {
                            setFilter(filters[(size_t) to]);
                        }
                    }
                    return;
                case PadButton::Square:
                    keyboard.backspace();
                    edited();
                    return;
                case PadButton::Triangle:
                    keyboard.space();
                    edited();
                    return;
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    if (zone == 1) {
                        setZone(0);
                    } else {
                        app.pop();
                    }
                    return;
                default:
                    break;
            }
            if (zone == 0) {
                keyboardInput(e);
            } else {
                resultsInput(e);
            }
        }

    private:
        void build() {
            namespace N = ui2::search;
            if (!playlist && !app.session().profile.hasLive()) {
                filters = {0, 1, 2};          // no Live TV in this source
                filter = filter == 3 ? 0 : filter;
            }
            screens::header(this, tr("home.search"), "", screens::Section::Search);
            field = ui::box(this, FloatRect(N::X, N::FIELD_Y, N::FIELD_W, N::FIELD_H), theme::none(), 0);
            fieldLine = ui::box(field, FloatRect(0, N::FIELD_H - 2, N::FIELD_W, 2), theme::divider(), 0);
            queryText = ui::label(field, "", theme::HEADING, 0, 14, ui::Weight::SemiBold);
            queryText->setMaxWidth(N::FIELD_W - 20);
            const auto &rows = keyboard.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                std::vector<KeyView> line;
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const Key &k = rows[(size_t) r][(size_t) c];
                    const float w = (float) k.span * (N::KEY_UNIT + N::KEY_GAP) - N::KEY_GAP;
                    const unsigned size = k.action != KeyAction::Char ? theme::CAPTION : theme::BODY;
                    KeyView v;
                    v.bg = ui::box(this, FloatRect(N::X + (float) keyboard.keyStart(r, c) * (N::KEY_UNIT + N::KEY_GAP),
                                                   N::KEYS_Y + (float) r * (N::KEY_H + N::KEY_GAP), w, N::KEY_H), theme::surfaceElevated(), theme::corner());
                    v.label = ui::label(v.bg, keyboard.label(k), size, 0, ui::Label::centerOffset(size, N::KEY_H), ui::Weight::SemiBold);
                    v.label->setAlign(ui::Align::Center, w);
                    if (v.label->width() > w - 10) {
                        v.label->setCharSize(theme::CAPTION - 4);
                        v.label->setPosition(0, ui::Label::centerOffset(theme::CAPTION - 4, N::KEY_H));
                    }
                    v.label->setMaxWidth(w - 4);
                    line.push_back(v);
                }
                keys.push_back(line);
            }
            help = ui::label(this, "", theme::LABEL, N::X, N::HELP_Y, ui::Weight::Regular, theme::textMuted());
            help->setMaxWidth(N::HELP_W);
            help->setMaxLines(6);
            tabsLine = new ui2::Tabs(this, N::TABS_X, N::TABS_Y);
            intro = ui::label(this, "", theme::BODY, N::TABS_X, N::TABS_Y, ui::Weight::Regular, theme::textSecondary());
            intro->setMaxWidth(layout::SAFE_RIGHT - N::TABS_X);
            intro->setMaxLines(3);
            list = new ui::ListView(FloatRect(N::LIST_X, N::LIST_Y, N::LIST_W, N::LIST_H), N::ROW, N::ROW_GAP, this);
            add(list);
            empty = new ui::EmptyState(FloatRect(N::TABS_X, 260, layout::SAFE_RIGHT - N::TABS_X, 300));
            empty->setIcon(ui::Pict::Search);
            add(empty);
            hints = screens::hintBar(this, {});
            list->setFocused(false);
            refresh();
        }

        void refresh() {
            const std::string &q = keyboard.text();
            const bool searched = !search::normalize(lastQuery).empty();
            queryText->setText(q.empty() ? tr(playlist || app.session().profile.hasLive() ? "search.placeholder" : "ui2.search_title") : q + (zone == 0 ? "|" : ""));
            queryText->setColor(q.empty() ? theme::textMuted() : theme::textStrong());
            fieldLine->setFillColor(zone == 0 ? theme::accent() : theme::divider());
            const auto &rows = keyboard.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const KeyView &v = keys[(size_t) r][(size_t) c];
                    const bool on = zone == 0 && r == keyboard.focusRow() && c == keyboard.focusCol();
                    v.bg->setFillColor(on ? theme::plate() : theme::surfaceElevated());
                    v.label->setColor(on ? theme::textOnLight() : zone == 0 ? theme::textPrimary() : theme::textMuted());
                }
            }
            const SectionStatus &ms = app.vod().movieStatus(), &ss = app.vod().seriesStatus();
            const bool loading = !playlist && (ms.status == CatalogStatus::Loading || ss.status == CatalogStatus::Loading
                                               || ms.status == CatalogStatus::NotLoaded || ss.status == CatalogStatus::NotLoaded);
            // left, under the keys: what is searched, and how; right: the results or why there are none
            const std::string dot = "  \xC2\xB7  ", how = tr("search.intro");
            const size_t cut = how.find('\n');
            const bool live = playlist || app.session().profile.hasLive();
            std::string where = app.session().liveLoaded ? tr("search.channels.count", {countText((int) app.session().live.providerCount())})
                                                         : tr("search.channels.unavailable");
            if (!playlist) {
                where = sectionState(ms, app.vod().movies().size(), "search.movies") + dot
                        + sectionState(ss, app.vod().series().size(), "search.series") + (live ? dot + where : "");
            }
            const std::string busy = searched && (remoteBusy || remoteDueAt > 0) ? "\n" + tr("search.asking_addons") : "";
            const std::string best = searched && (int) shown.size() < totals[filter] ? "\n" + tr("search.best_shown", {countText((int) shown.size())}) : "";
            help->setText((searched || cut == std::string::npos ? "" : how.substr(cut + 1) + "\n") + tr("search.searching", {where}) + best + busy);
            intro->setText(searched ? "" : live ? how.substr(0, cut) : tr("ui2.search_titles"));
            ui2::show(tabsLine, searched);
            if (searched) {
                std::vector<ui2::Tabs::Tab> tabs;
                int at = 0;
                for (int f: filters) {
                    at = f == filter ? (int) tabs.size() : at;
                    tabs.push_back({tr(FILTER_KEYS[f]), countText(totals[f]), totals[f] == 0});
                }
                tabsLine->set(tabs, at);
            }
            if (searched && shown.empty()) {
                empty->set(filter != 0 && totals[0] > 0 ? tr("search.no_results_in", {lastQuery, tr(FILTER_KEYS[filter])})
                                                        : tr("search.no_results", {lastQuery}),
                           loading ? tr("search.still_loading") : tr("empty.search_none_hint"));
            } else {
                empty->set("", "");
            }
            list->reload();
            if (zone == 0) {
                hints->setHints({{A::Type, tr("keyboard.hint_type")}, {A::TextBackspace, tr("common.delete")},
                                 {A::TextSpace, tr("keyboard.hint_space")}, {A::Back, tr("common.back")}});
            } else {
                hints->setHints({{A::Confirm, tr("common.open")}, {A::Back, tr("search.keyboard")}});
            }
        }
        struct KeyView {
            RectangleShape *bg;
            ui::Label *label;
        };

        struct Row {
            ui::RowFrame *bg;
            ui::LogoView *logo;
            ui::Label *title;
            ui::Label *meta;
            ui2::Tile *tile = nullptr;
        };

        void keyboardInput(const InputEvent &e) {
            switch (e.button) {
                case PadButton::Up:
                    keyboard.move(0, -1);
                    break;
                case PadButton::Down:
                    keyboard.move(0, 1);
                    break;
                case PadButton::Left:
                    keyboard.move(-1, 0);
                    break;
                case PadButton::Right:
                    // right edge of the keyboard: on to the results
                    if (keyboard.focusCol() + 1 == (int) keyboard.rows()[(size_t) keyboard.focusRow()].size()
                        && !shown.empty()) {
                        if (!e.repeat) {
                            setZone(1);
                        }
                        return;
                    }
                    keyboard.move(1, 0);
                    break;
                case PadButton::Cross: {
                    if (e.repeat) {
                        return;
                    }
                    std::string before = keyboard.text();
                    KeyboardModel::Result r = keyboard.press();
                    if (r == KeyboardModel::Result::Ok) {
                        flush();
                        if (!shown.empty()) {
                            setZone(1);
                        }
                        return;
                    }
                    if (keyboard.text() != before) {
                        edited();
                        return;
                    }
                    break;
                }
                default:
                    return;
            }
            refresh();
        }

        void resultsInput(const InputEvent &e) {
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    break;
                case PadButton::Down:
                    list->moveSelection(1);
                    break;
                case PadButton::Left:
                    if (!e.repeat) {
                        setZone(0);   // a held direction scrolls, it never switches zones
                    }
                    return;
                case PadButton::Cross:
                    if (!e.repeat && !shown.empty()) {
                        open(list->selected());
                    }
                    return;
                default:
                    return;
            }
            requestImages();
        }

        void setZone(int z) {
            zone = z;
            list->setFocused(zone == 1);
            refresh();
        }

        void setFilter(int f) {
            filter = f;
            buildShown();
            list->setSelected(0);
            if (zone == 1 && shown.empty()) {
                setZone(0);
            }
            refresh();
            requestImages();
        }

        // the query changed: search when typing pauses
        void edited() {
            dueAt = app.now() + DEBOUNCE;
            refresh();
        }

        // search now if a debounced query is waiting
        void flush() {
            if (dueAt > 0) {
                dueAt = 0;
                run(false);
            }
        }

        std::string categoryName(const std::string &id) const {
            return app.session().live.categoryName(id);   // Uncategorized in the current UI language
        }

        void run(bool keepSelection) {
            std::string typed = keyboard.text();
            // "dark s01e03": the series is searched for; the season / episode become a shortcut
            epquery::Query eq = epquery::parse(typed);
            std::string query = eq.season > 0 ? eq.title : typed;
            double t0 = clockx::monotonic();
            all.clear();
            totals[1] = totals[2] = totals[3] = 0;
            if (!search::normalize(query).empty()) {
                search::Result movies = app.vod().movies().searchRanked(query, MOVIE_LIMIT);
                search::Result series = app.vod().series().searchRanked(query, SERIES_LIMIT);
                search::Result live = app.session().live.searchRanked(query, LIVE_LIMIT);
                totals[1] = movies.total;
                totals[2] = series.total;
                totals[3] = live.total;
                for (const auto &h: movies.hits) {
                    all.push_back({ContentType::Movie, h.item, h.score});
                }
                for (const auto &h: series.hits) {
                    all.push_back({ContentType::Series, h.item, h.score});
                }
                for (const auto &h: live.hits) {
                    all.push_back({ContentType::Live, h.item, h.score});
                }
                // one ranking across types (each list is already best-first)
                std::stable_sort(all.begin(), all.end(), [](const Result &a, const Result &b) {
                    return a.score > b.score;
                });
                // the add-ons' answer for this text: the titles the lists do not have, after the others
                if (remoteFor == query) {
                    std::set<std::string> known;
                    for (const auto &r: all) {
                        known.insert(r.type == ContentType::Movie ? "m" + movieOf(r).streamId
                                     : r.type == ContentType::Series ? "s" + seriesOf(r).seriesId : "");
                    }
                    for (size_t i = 0; i < remoteMovies.size(); i++) {
                        if (known.insert("m" + remoteMovies[i].streamId).second) {
                            Result r{ContentType::Movie, (int) i, 0};
                            r.remote = true;
                            all.push_back(r);
                            totals[1]++;
                        }
                    }
                    for (size_t i = 0; i < remoteSeries.size(); i++) {
                        if (known.insert("s" + remoteSeries[i].seriesId).second) {
                            Result r{ContentType::Series, (int) i, 0};
                            r.remote = true;
                            all.push_back(r);
                            totals[2]++;
                        }
                    }
                }
                if (eq.season > 0) {
                    // the first series found, opened on that episode, at the top
                    std::vector<Result> shortcuts;
                    for (const auto &r: all) {
                        if (r.type == ContentType::Series && r.season == 0 && shortcuts.size() < EPISODE_SHORTCUTS) {
                            Result e = r;
                            e.season = eq.season;
                            e.episode = eq.episode;
                            shortcuts.push_back(e);
                        }
                    }
                    all.insert(all.begin(), shortcuts.begin(), shortcuts.end());
                    totals[2] += (int) shortcuts.size();
                }
            }
            totals[0] = totals[1] + totals[2] + totals[3];
            lastQuery = typed;
            // Stremio add-ons: their search for this text, shortly after the last key
            if (app.session().profile.isAddon() && search::normalize(query).size() >= 2 && query != remoteFor
                && query != remotePending) {
                remotePending = query;
                remoteDueAt = app.now() + REMOTE_DELAY;
            }
            double ms = (clockx::monotonic() - t0) * 1000;
            LOG_V("search", "query of %d chars: %d movies, %d series, %d live in %.1f ms", (int) query.size(),
                  totals[1], totals[2], totals[3], ms);
            int keep = keepSelection ? list->selected() : 0;
            buildShown();
            list->setSelected(keep);
            if (zone == 1 && shown.empty()) {
                setZone(0);
            }
            refresh();
            requestImages();
        }

        void buildShown() {
            shown.clear();
            for (const auto &r: all) {
                if (filter == 0 || (filter == 1 && r.type == ContentType::Movie)
                    || (filter == 2 && r.type == ContentType::Series) || (filter == 3 && r.type == ContentType::Live)) {
                    shown.push_back(r);
                }
            }
        }

        void open(int index) {
            const Result &r = shown[(size_t) index];
            if (r.type == ContentType::Live) {
                // zap context: the live results of this search
                std::vector<int> liveResults;
                int position = 0;
                for (const auto &x: all) {
                    if (x.type == ContentType::Live) {
                        if (x.index == r.index) {
                            position = (int) liveResults.size();
                        }
                        liveResults.push_back(x.index);
                    }
                }
                app.push(screens::makeLivePlayer(app, liveResults, position, nullptr,
                                                 livenav::Group::of(livenav::Group::Kind::Results)));
            } else if (r.type == ContentType::Movie) {
                app.push(screens::makeMovieDetail(app, movieOf(r)));
            } else if (r.season > 0) {
                app.push(screens::makeSeriesDetail(app, seriesOf(r), r.season, r.episode));
            } else {
                app.push(screens::makeSeriesDetail(app, seriesOf(r)));
            }
        }

        const Movie &movieOf(const Result &r) const {
            return r.remote ? remoteMovies[(size_t) r.index] : app.vod().movies().items()[(size_t) r.index];
        }

        const Series &seriesOf(const Result &r) const {
            return r.remote ? remoteSeries[(size_t) r.index] : app.vod().series().items()[(size_t) r.index];
        }

        // the add-ons' search (StremioService::search); its answers arrive add-on by add-on
        void askAddons() {
            std::string query = remotePending;
            remotePending.clear();
            if (query.empty()) {
                return;
            }
            remoteToken.cancel();
            remoteBusy = true;
            std::weak_ptr<bool> w = remoteAlive;
            LOG_I("search", "asking the add-ons (%d chars)", (int) query.size());
            remoteToken = app.sources().addons().search(app.session().profile, query,
                                                        [this, w, query](const StremioService::SearchUpdate &u) {
                if (!w.lock()) {
                    return;
                }
                remoteFor = query;
                remoteMovies = u.movies;
                remoteSeries = u.series;
                remoteBusy = !u.done;
                remoteAsked = u.asked;
                if (u.done) {
                    LOG_I("search", "add-ons answered: %zu movies, %zu series from %d of %d add-ons", u.movies.size(),
                          u.series.size(), u.answered, u.asked);
                }
                run(true);
                redraw();
            });
        }

        void requestImages() {
            if (!app.settings().get().loadImages || shown.empty()) {
                app.images().want(std::vector<ImageRequest>());
                return;
            }
            std::vector<ImageRequest> req;
            int first = list->firstVisible();
            int last = std::min((int) shown.size(), first + list->visibleCount() + 2);
            for (int i = std::max(0, first - 1); i < last; i++) {
                const Result &r = shown[(size_t) i];
                if (r.type == ContentType::Live) {
                    req.push_back({ImageKind::Logo, app.session().live.channels()[(size_t) r.index].icon});
                } else if (r.type == ContentType::Movie) {
                    req.push_back({ImageKind::Poster, movieOf(r).icon});
                } else {
                    req.push_back({ImageKind::Poster, seriesOf(r).cover});
                }
            }
            app.images().want(req);
        }

        static std::string countText(int n) {
            return fmt::number(n);   // 19,797 / 19.797
        }

        // keyPrefix "search.movies" -> .count / .unavailable / .none / .loading
        static std::string sectionState(const SectionStatus &st, size_t n, const std::string &keyPrefix) {
            if (n > 0) {
                return tr((keyPrefix + ".count").c_str(), {countText((int) n)});
            }
            switch (st.status) {
                case CatalogStatus::Failed:
                    return tr((keyPrefix + ".unavailable").c_str());
                case CatalogStatus::Ready:
                    return tr((keyPrefix + ".none").c_str());
                default:
                    return tr((keyPrefix + ".loading").c_str());
            }
        }

        KeyboardModel keyboard;
        ui2::Tabs *tabsLine = nullptr;
        RectangleShape *fieldLine = nullptr;
        ui::Label *help = nullptr, *intro = nullptr;
        // Stremio add-ons' search
        std::vector<Movie> remoteMovies;
        std::vector<Series> remoteSeries;
        std::string remoteFor;       // the text the remote results answer
        std::string remotePending;   // the text to ask for at remoteDueAt
        double remoteDueAt = 0;
        bool remoteBusy = false;
        int remoteAsked = 0;
        CancelToken remoteToken;
        std::shared_ptr<bool> remoteAlive = std::make_shared<bool>(true);
        int filter;
        bool playlist = false;
        std::vector<int> filters;   // the filters this source has (0 All, 1 Movies, 2 Series, 3 Live TV)
        unsigned liveGen = 0;
        int zone = 0;            // 0 keyboard, 1 results
        double dueAt = 0;        // debounced search time (0 = none waiting)
        std::string lastQuery;   // what the results are for
        std::vector<Result> all;
        std::vector<Result> shown;
        int totals[4] = {0, 0, 0, 0};
        unsigned vodGen = 0;
        unsigned imageGen = 0;
        RectangleShape *field;
        ui::Label *queryText;
        std::vector<std::vector<KeyView>> keys;
        ui::ListView *list;
        ui::EmptyState *empty;
        ui::HintBar *hints;
        std::vector<Row> rows;
    };
}

namespace screens {
    Screen *makeSearch(App &app, int filter) {
        return new SearchScreen(app, filter);
    }
}
