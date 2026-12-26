// Movies and Series browsers (one template): a quiet category rail | a grid of large posters.
//
// Opening a browser loads its catalog lazily through VodLibrary (saved copy first, provider refresh in the
// background). The grid is virtualized (7 columns, 2 whole rows and a third that peeks out under the bottom
// fade); posters come from ImageLoader (kind Poster): the cells on screen first, then (NG28) two rows below and one
// above once scrolling pauses. NG28: a Stremio category's next page is read as the selection nears its end.
// Geometry: ui2/geometry.h.
//
// The header line names the open category with its count and order. The focused poster grows a little, gets
// the accent outline and full brightness (the others are dimmed), and shows its metadata under its title.
// Options opens Sort / Refresh catalog / Catalog info. The order applies inside the selected category and is
// kept per profile for Movies and Series separately; "Recently added" and "Continue watching" keep their own.

#include <unordered_map>

#include "common.h"
#include "../platform/clock.h"
#include "../core/format.h"
#include "../platform/log.h"
#include "../ui2/living.h"
#include "../ui2/sort_panel.h"
#include "../ui2/parts.h"

using namespace c2d;
using namespace iptv;

namespace {

    const int ALL_ROW = 0;
    const int RECENT_ROW = 1;
    const int CONTINUE_ROW = 2;
    const int FAVORITES_ROW = 3;
    const int FIRST_CATEGORY_ROW = 4;


    const size_t RECENT_LIMIT = 200;
    const double PREFETCH_PAUSE = 0.30;
    const int MORE_AHEAD = 3 * ui2::catalog::COLUMNS;   // NG28: cells before a category's end at which its next page is read

    struct MovieTraits {
        using Item = Movie;
        using Catalog = MovieCatalog;
        static constexpr ContentType TYPE = ContentType::Movie;
        static const int SEARCH_FILTER = 1;

        static const char *heading() { return "movies"; }   // screen name (log) i18n-exempt

        // localization keys
        static const char *headingKey() { return "home.movies"; }

        static screens::Section section() { return screens::Section::Movies; }

        static const char *allKey() { return "browse.movies_all"; }

        static const char *countKey() { return "home.movie_count"; }

        static const char *loadingKey() { return "browse.movies_loading"; }

        static const char *failedKey() { return "browse.movies_failed"; }

        static const char *sortKey() { return "browse.movies_sort"; }

        static const char *updatedKey() { return "browse.movies_updated"; }

        static const char *optionsKey() { return "browse.movies_options"; }

        static const char *infoKey() { return "browse.movies_info"; }

        static bool downloaded(App &a, const Item &m) {
            dl::Item d;
            return a.downloads().findCompleted(iptv::libraryIdOf(a.session().profile), dl::Kind::Movie, m.streamId, d);
        }

        static const Catalog &catalog(App &a) { return a.vod().movies(); }

        static const SectionStatus &status(App &a) { return a.vod().movieStatus(); }

        static void open(App &a) { a.vod().openMovies(a.session().profile); }

        static void refresh(App &a) { a.vod().refreshMovies(a.session().profile); }

        static const std::string &id(const Item &m) { return m.streamId; }

        static const std::string &title(const Item &m) { return m.title; }

        static const std::string &image(const Item &m) { return m.icon; }

        static std::string meta(App &a, const Item &m) {
            std::string s;
            auto add = [&s](const std::string &part) {
                if (!part.empty()) {
                    s += (s.empty() ? "" : "  \xC2\xB7  ") + part;
                }
            };
            add(m.year > 0 ? std::to_string(m.year) : "");
            add(fmt::rating(m.rating));
            const HistoryEntry *p = a.library().progressOf(TYPE, m.streamId);
            if (p && p->watched) {
                add("\xE2\x9C\x93 " + tr("progress.watched"));
            } else if (p && progress::inProgress(*p)) {
                add(fmt::remaining(p->position, p->duration));
            }
            return s;
        }

        static float progressOf(App &a, const Item &m, bool &watched) {
            const HistoryEntry *p = a.library().progressOf(TYPE, m.streamId);
            watched = p && p->watched;
            return p && progress::inProgress(*p)
                   ? std::max(0.02f, (float) progress::fraction(p->position, p->duration)) : 0.0f;
        }

        static std::vector<std::string> continueIds(App &a) {
            std::vector<std::string> ids;
            for (const HistoryEntry *e: a.library().continueWatching(100)) {
                if (e->type == TYPE) {
                    ids.push_back(e->id);
                }
            }
            return ids;
        }

        static Screen *detail(App &a, const Item &m) { return screens::makeMovieDetail(a, m); }
    };

    struct SeriesTraits {
        using Item = Series;
        using Catalog = SeriesCatalog;
        static constexpr ContentType TYPE = ContentType::Series;
        static const int SEARCH_FILTER = 2;

        static const char *heading() { return "series"; }   // screen name (log) i18n-exempt

        static const char *headingKey() { return "home.series"; }

        static screens::Section section() { return screens::Section::Series; }

        static const char *allKey() { return "browse.series_all"; }

        static const char *countKey() { return "home.series_count"; }

        static const char *loadingKey() { return "browse.series_loading"; }

        static const char *failedKey() { return "browse.series_failed"; }

        static const char *sortKey() { return "browse.series_sort"; }

        static const char *updatedKey() { return "browse.series_updated"; }

        static const char *optionsKey() { return "browse.series_options"; }

        static const char *infoKey() { return "browse.series_info"; }

        // any episode of the series downloaded
        static bool downloaded(App &a, const Item &s) {
            return a.downloads().hasCompletedEpisodes(iptv::libraryIdOf(a.session().profile), s.seriesId);
        }

        static const Catalog &catalog(App &a) { return a.vod().series(); }

        static const SectionStatus &status(App &a) { return a.vod().seriesStatus(); }

        static void open(App &a) { a.vod().openSeries(a.session().profile); }

        static void refresh(App &a) { a.vod().refreshSeries(a.session().profile); }

        static const std::string &id(const Item &s) { return s.seriesId; }

        static const std::string &title(const Item &s) { return s.title; }

        static const std::string &image(const Item &s) { return s.cover; }

        static std::string meta(App &, const Item &s) {
            std::string out;
            auto add = [&out](const std::string &part) {
                if (!part.empty()) {
                    out += (out.empty() ? "" : "  \xC2\xB7  ") + part;
                }
            };
            add(s.year > 0 ? std::to_string(s.year) : "");
            add(fmt::rating(s.rating));
            add(s.genre);
            return out;
        }

        static float progressOf(App &, const Item &, bool &watched) {
            watched = false;
            return 0;
        }

        static std::vector<std::string> continueIds(App &a) {
            std::vector<std::string> ids;
            for (const HistoryEntry *e: a.library().continueWatching(100)) {
                if (e->type == TYPE && !e->seriesId.empty()) {
                    ids.push_back(e->seriesId);
                }
            }
            return ids;
        }

        static Screen *detail(App &a, const Item &s) { return screens::makeSeriesDetail(a, s); }
    };

    template<typename Traits>
    class BrowseScreen : public Screen {
        using Item = typename Traits::Item;

    public:
        explicit BrowseScreen(App &a) : Screen(a), categoriesAdapter(this), gridAdapter(this) {
            ui::background(this);
            ui::Label *title = screens::header(this, tr(Traits::headingKey()), "", Traits::section());
            context = new screens::HeaderContext(this);
            statusLabel = screens::headerStatus(this);
            build(title);
            Traits::open(app);
            sync(true);
        }

        const char *name() const override { return Traits::heading(); }

        int topSection() const override { return (int) Traits::section(); }   // §15: L1 / R1 switch sections here
        bool atLeftEdge() const override { return focus == 0; }

        void onMenu() override {
            setFocus(1);   // Left in the drawer: the menu takes its place
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        // the posters below what is on screen, in the order shown
        void likely(std::vector<ImageLoader::Likely> &out) const override {
            const auto &items = Traits::catalog(app).items();
            const int from = std::max(0, grid->firstVisible()), to = std::min((int) visible.size(), from + 60 * ui2::catalog::COLUMNS);
            for (int i = from; i < to; i++) {
                const int at = visible[(size_t) i];
                if (at >= 0 && at < (int) items.size()) {
                    out.push_back({Traits::image(items[(size_t) at]), false});
                }
            }
        }

        void onInputDeviceChanged() override {
            refreshState();   // the empty / failed states name a key
            refreshInfo();
        }

        void onResume() override {
            // favorites / progress may have changed in a detail screen or the player
            sync(true);
            requestImages(true);
        }

        void tick(double now) override {
            if (app.vod().generation() != vodGeneration) {
                sync(false);
                announceRefresh();
                redraw();
            }
            if (app.images().generation() != imageGeneration) {
                imageGeneration = app.images().generation();
                grid->reload();
                redraw();
            }
            if (ui2::Living::litByTitles()) {
                if (const Item *it = selectedItem()) {      // the page takes its light from the poster in focus
                    ui2::Living::get().lightOf(app.images().get(ImageKind::PosterGrid, Traits::image(*it)));
                }
            }
            if (spinner->isVisible() && spinner->tick(now)) {
                redraw();
            }
            if (skeleton->tick(now)) {
                redraw();
            }
            if (previewAt >= 0 && now >= previewAt) {
                preview();
                redraw();
            }
            if (drawerShown != drawerX.value(now)) {
                placeDrawer(now);
                redraw();
            }
            if (spinner->isVisible() && now - lastProgressCheck >= 0.5) {
                lastProgressCheck = now;
                if (app.vod().loadingProgress(app.session().profile, Traits::TYPE == ContentType::Movie) != shownProgress) {
                    refreshState();
                    redraw();
                }
            }
            if (prefetchPending && now - lastMoveAt >= PREFETCH_PAUSE) {
                prefetchPending = false;
                requestImages(true);
            }
        }

        void handleInput(const InputEvent &e) override {
            if (drawerInput(e)) {
                return;
            }
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down: {
                    int d = e.button == PadButton::Up ? -1 : 1;
                    if (focus == 0) {
                        if (categoryList->moveSelection(d)) {
                            selectCategory(categoryList->selected());
                            moved(e.repeat);
                        }
                    } else if (grid->navigate(0, d)) {
                        moved(e.repeat);
                    }
                    return;
                }
                case PadButton::Left:
                    if (focus == 1 && !grid->navigate(-1, 0)) {
                        if (!e.repeat) {
                            setFocus(0);   // first column: back to the categories (a held Left stays in the grid)
                        }
                    } else if (focus == 1) {
                        moved(e.repeat);
                    }
                    return;
                case PadButton::Right:
                    if (focus == 0) {
                        if (!visible.empty()) {
                            setFocus(1);
                        }
                    } else if (grid->navigate(1, 0)) {
                        moved(e.repeat);
                    }
                    return;
                case PadButton::L2:
                case PadButton::R2:
                    // NEXT2 §5: the previous / next category whatever has the focus (L1 / R1 are the navigation's)
                    if (categoryList->moveSelection(e.button == PadButton::L2 ? -1 : 1)) {
                        selectCategory(categoryList->selected());
                        moved(e.repeat);
                    }
                    return;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    if (focus == 0) {
                        if (!visible.empty()) {
                            setFocus(1);
                        } else if (Traits::status(app).status == CatalogStatus::Failed) {
                            Traits::open(app);   // retry
                        }
                    } else if (const Item *it = selectedItem()) {
                        app.push(Traits::detail(app, *it));
                    }
                    return;
                case PadButton::Square:
                    if (!e.repeat && focus == 1) {
                        if (const Item *it = selectedItem()) {
                            bool on = app.library().toggleFavorite(Traits::TYPE, Traits::id(*it));
                            app.favoriteChanged(Traits::TYPE, Traits::id(*it), on, it->title, Traits::image(*it));
                            app.saveLibrary();
                            app.toast(tr(on ? "favorites.added" : "favorites.removed"),
                                      on ? ToastKind::Success : ToastKind::Info);
                            if (currentRow == FAVORITES_ROW) {
                                selectCategory(FAVORITES_ROW, true);
                            }
                            categoryList->reload();
                        }
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        app.push(screens::makeSearch(app, Traits::SEARCH_FILTER));
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        openOptions();
                    }
                    return;
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    if (focus == 1) {
                        setFocus(0);
                    } else {
                        app.pop();
                    }
                    return;
                default:
                    return;
            }
        }

    private:
        // ------------------------------------------------------------------ adapters
        struct CategoriesAdapter : ui::ListView::Adapter {
            explicit CategoriesAdapter(BrowseScreen *s) : screen(s) {}

            int count() override {
                return FIRST_CATEGORY_ROW + (int) Traits::catalog(screen->app).categories().size();
            }

            C2DObject *createRow(float w, float h) override {
                Row r;
                r.bg = new ui::RowFrame(w, h);
                r.name = ui::label(r.bg, "", theme::BODY, ui2::ROW_TEXT_X, ui::Label::centerOffset(theme::BODY, h));
                r.name->setMaxWidth(w - 44 - 110);
                r.count = ui::label(r.bg, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, h) + 1, ui::Weight::Regular, theme::textMuted());
                r.count->setAlign(ui::Align::Right, w - 20);
                r.rule = ui::box(r.bg, FloatRect(0, -ui2::catalog::DRAWER_GAP / 2 - 1, w, 1), theme::divider(), 0);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int index, bool selected, bool focused) override {
                // the open category in strong letters, the focused one on the plate
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    int n = 0;
                    std::string name = screen->rowName(index, n);
                    r.name->setText(name);
                    r.bg->setState(focused);
                    const bool open = index == screen->currentRow;
                    ui2::show(r.rule, index == FIRST_CATEGORY_ROW);
                    r.name->setWeight(focused || open ? ui::Weight::SemiBold : ui::Weight::Regular);
                    r.name->setColor(focused ? theme::textStrong() : open ? theme::textPrimary() : theme::textSecondary());
                    r.count->setText(index == RECENT_ROW || n > 0 ? withThousands((size_t) std::max(0, n)) : "");
                    r.count->setColor(focused ? theme::textSecondary() : theme::textMuted());
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::Label *name;
                ui::Label *count = nullptr;
                RectangleShape *rule = nullptr;      // between the library's own lists and the provider's
            };
            BrowseScreen *screen;
            std::vector<Row> rows;
        };

        struct GridAdapter : ui::GridView::Adapter {
            explicit GridAdapter(BrowseScreen *s) : screen(s) {}

            int count() override { return (int) screen->visible.size(); }

            C2DObject *createCell(float w, float h) override {
                Cell c;
                c.root = ui::box(nullptr, FloatRect(0, 0, w, h), theme::none(), 0);
                c.tile = new ui2::Tile(c.root, FloatRect(0, 0, w, ui2::catalog::POSTER_H));
                c.title = ui::label(c.root, "", theme::LABEL, 0, ui2::catalog::POSTER_H + 11);
                c.title->setMaxWidth(w);
                cells.push_back(c);
                return c.root;
            }

            void bindCell(C2DObject *obj, int index, bool focused) override {
                const auto &items = Traits::catalog(screen->app).items();
                if (index < 0 || index >= (int) screen->visible.size()
                    || screen->visible[(size_t) index] >= (int) items.size()) {
                    return;   // NG28: a list rebuilt after a refresh (never an index of the list before)
                }
                const Item &it = items[(size_t) screen->visible[(size_t) index]];
                for (auto &c: cells) {
                    if (c.root != obj) {
                        continue;
                    }
                    bool seen = false;
                    c.tile->set(Traits::title(it), screen->app.images().get(ImageKind::PosterGrid, Traits::image(it)));
                    c.tile->setProgress(Traits::progressOf(screen->app, it, seen));
                    c.tile->setMarks(seen, Traits::downloaded(screen->app, it));
                    c.tile->setDim(!focused);
                    c.title->setText(Traits::title(it));
                    c.title->setColor(focused ? theme::textStrong() : theme::textSecondary());
                }
            }

            struct Cell {
                RectangleShape *root;
                ui::Label *title;
                ui2::Tile *tile = nullptr;
            };
            BrowseScreen *screen;
            std::vector<Cell> cells;
        };

        // ------------------------------------------------------------------ data
        std::string rowName(int row, int &count) {
            const auto &cat = Traits::catalog(app);
            switch (row) {
                case ALL_ROW:
                    count = (int) cat.size();
                    return tr(Traits::allKey());
                case RECENT_ROW:
                    count = -1;
                    return tr("browse.recently_added");
                case CONTINUE_ROW:
                    count = continueCount;
                    return tr("browse.continue");
                case FAVORITES_ROW:
                    count = (int) cat.favorites(app.library().favorites(Traits::TYPE)).size();
                    // every name starts at the same place
                    return tr("home.favorites");
                default: {
                    const Category &c = cat.categories()[(size_t) (row - FIRST_CATEGORY_ROW)];
                    count = (int) cat.inCategory(c.id).size();
                    return c.name;
                }
            }
        }

        const Item *selectedItem() const {
            if (visible.empty()) {
                return nullptr;
            }
            int i = std::min(std::max(grid->selected(), 0), (int) visible.size() - 1);
            const auto &items = Traits::catalog(app).items();
            // NG28: `visible` is rebuilt after the catalog changed (sync): until then it may hold indices of the list
            // before (a refreshed Stremio list is shorter: its first page again)
            if (visible[(size_t) i] < 0 || visible[(size_t) i] >= (int) items.size()) {
                return nullptr;
            }
            return &items[(size_t) visible[(size_t) i]];
        }

        std::string selectedId() const {
            const Item *it = selectedItem();
            return it ? Traits::id(*it) : std::string();
        }

        // the order chosen in Options, inside the category (Recently added / Continue watching keep theirs)
        std::vector<int> sorted(std::vector<int> list) {
            const auto &cat = Traits::catalog(app);
            if (sortMode == SortMode::Provider || !cat.sortSupport().supports(sortMode)) {
                return list;
            }
            double t0 = clockx::monotonic();
            if (sortMode == SortMode::RecentlyWatched) {
                std::vector<int64_t> activity(cat.size(), 0);
                for (const auto &a: app.library().lastActivity(Traits::TYPE)) {
                    int i = cat.indexOf(a.first);
                    if (i >= 0) {
                        activity[(size_t) i] = a.second;
                    }
                }
                cat.sort(list, sortMode, &activity);
            } else {
                cat.sort(list, sortMode);
            }
            LOG_V("browse", "%s: %d items sorted (%s) in %.1f ms", Traits::heading(), (int) list.size(),
                  sortModeKey(sortMode), (clockx::monotonic() - t0) * 1000);
            return list;
        }

        std::vector<int> itemsOf(int row) {
            const auto &cat = Traits::catalog(app);
            switch (row) {
                case ALL_ROW:
                    return sorted(cat.all());
                case RECENT_ROW:
                    return cat.recent(RECENT_LIMIT);
                case CONTINUE_ROW: {
                    std::vector<int> out;
                    for (const auto &id: Traits::continueIds(app)) {
                        if (const Item *it = cat.find(id)) {
                            out.push_back((int) (it - cat.items().data()));
                        }
                    }
                    return out;
                }
                case FAVORITES_ROW:
                    return sorted(cat.favorites(app.library().favorites(Traits::TYPE)));
                default:
                    if (row - FIRST_CATEGORY_ROW < (int) cat.categories().size()) {
                        return sorted(cat.inCategory(cat.categories()[(size_t) (row - FIRST_CATEGORY_ROW)].id));
                    }
                    return {};
            }
        }

        void selectCategory(int row, bool force = false) {
            if (row == currentRow && !force) {
                return;
            }
            // NG28: the title shown as selected, as it was noted when it was (refreshInfo), never read through
            // `visible`, which may still index the catalog before this change
            if (currentRow >= 0 && !shownId.empty()) {
                lastInCategory[currentRow] = shownId;
            }
            const bool same = force && row == currentRow;
            if (!same) {
                restoreId.clear();
            }
            std::string keep = !restoreId.empty() ? restoreId : force ? shownId : lastInCategory[row];
            // NG28: a refreshed list without the selected title keeps the place instead (never back to the first)
            const int place = !restoreId.empty() ? restorePlace : same ? grid->selected() : 0;
            currentRow = row;
            visible = itemsOf(row);
            int index = std::max(0, std::min(place, (int) visible.size() - 1));
            bool found = false;
            if (!keep.empty()) {
                const auto &items = Traits::catalog(app).items();
                for (size_t i = 0; i < visible.size(); i++) {
                    if (Traits::id(items[(size_t) visible[i]]) == keep) {
                        index = (int) i;
                        found = true;
                        break;
                    }
                }
            }
            // NG28: a refreshed Stremio list starts with its first page again: until the title (or its place) is
            // reached again, its next pages are read (loadMoreIfNear: the selection waits at the list's end)
            if (same && !found && !keep.empty() && place >= (int) visible.size() && hasMorePages()) {
                if (restoreId.empty()) {
                    LOG_I("browse", "refreshed list: title %d not in its first %zu, reading on", place + 1, visible.size());
                }
                restoreId = keep;
                restorePlace = place;
            } else {
                restoreId.clear();
            }
            grid->setSelected(index);
            if (row >= FIRST_CATEGORY_ROW && row - FIRST_CATEGORY_ROW < (int) Traits::catalog(app).categories().size()) {
                currentCategoryId = Traits::catalog(app).categories()[(size_t) (row - FIRST_CATEGORY_ROW)].id;
            } else {
                currentCategoryId.clear();
            }
            refreshState();
            refreshInfo();
        }

        // the catalog or its status changed (first load, refresh, sign-in)
        void sync(bool force) {
            vodGeneration = app.vod().generation();
            const auto &cat = Traits::catalog(app);
            bool catalogChanged = catalogSize != cat.size() || catalogSavedAt != cat.savedAt;
            if (catalogChanged || force) {
                catalogSize = cat.size();
                catalogSavedAt = cat.savedAt;
                if (!cat.sortSupport().supports(sortMode)) {
                    sortMode = SortMode::Provider;   // this catalog has no such metadata
                }
                continueCount = (int) itemsOf(CONTINUE_ROW).size();
                int row = std::min(categoryList->selected(), categoriesAdapter.count() - 1);
                if (catalogChanged && !currentCategoryId.empty()) {
                    // a refreshed list may order its categories differently: stay in the same one
                    row = ALL_ROW;
                    for (size_t i = 0; i < cat.categories().size(); i++) {
                        if (cat.categories()[i].id == currentCategoryId) {
                            row = FIRST_CATEGORY_ROW + (int) i;
                        }
                    }
                }
                categoryList->setSelected(row);
                selectCategory(row, true);
                if (catalogChanged && !cat.empty()) {
                    requestImages(true);
                }
            }
            refreshState();
            loadMoreIfNear();   // NG28: a page arrived and the selection is still near the end, or a list just opened
        }

        void refreshState() {
            const SectionStatus &st = Traits::status(app);
            const auto &cat = Traits::catalog(app);
            bool loading = st.status == CatalogStatus::Loading || st.status == CatalogStatus::NotLoaded;
            std::string text;
            if (loading && cat.empty()) {
                // a portal's paged list: how far the first download is
                shownProgress = app.vod().loadingProgress(app.session().profile, Traits::TYPE == ContentType::Movie);
                text = tr(Traits::loadingKey())
                       + (st.status == CatalogStatus::Loading ? "\n" + tr("browse.first_time") : "")
                       + (shownProgress > 0 ? "\n" + i18n::count("browse.loaded_so_far", shownProgress) : "");
            } else if (st.status == CatalogStatus::Failed) {
                text = tr(Traits::failedKey(), {st.message}) + "\n" + tr("browse.press_x_retry", {screens::keyName(A::Confirm)});
            } else if (visible.empty()) {
                text = currentRow == FAVORITES_ROW ? tr("browse.no_favorites", {screens::keyName(A::Favorite)})
                       : tr(currentRow == CONTINUE_ROW ? "browse.nothing_continue" : "browse.empty_category");
            }
            // loading: where the posters will be; otherwise why there are none
            const bool wait = loading && cat.empty();
            ui2::show(skeleton, wait);
            notice->setLines(st.status == CatalogStatus::Failed ? ui::Pict::Alert : ui::Pict::Movies, wait ? "" : text);
            waiting = wait ? text.substr(0, text.find('\n'))
                             + (shownProgress > 0 ? "   " + i18n::count("browse.loaded_so_far", shownProgress) : "") : "";
            refreshHints();
            spinner->setVisibility(loading && cat.empty() ? Visibility::Visible : Visibility::Hidden);

            // the counts are on the header line already: the status only says where the list comes from
            std::string status;
            if (!cat.empty()) {
                status = st.refreshing ? tr("browse.refreshing")
                         : app.vod().loadingMore(Traits::TYPE == ContentType::Movie) ? tr("browse.loading_more")
                         : st.fromCache ? tr("browse.saved_list") : "";
            }
            if (!st.message.empty() && !cat.empty()) {
                status = st.message;
            }
            if (status.empty() && currentRow != RECENT_ROW && currentRow != CONTINUE_ROW && !cat.empty()) {
                status = tr("browse.sort_value", {sortModeName(sortMode, Traits::TYPE)});
            }
            statusLabel->setText(status);
            statusLabel->setColor(!st.message.empty() ? theme::warning() : theme::textMuted());
        }

        static std::string withThousands(size_t n) {
            std::string digits = std::to_string(n);
            std::string out;
            for (size_t i = 0; i < digits.size(); i++) {
                if (i > 0 && (digits.size() - i) % 3 == 0) {
                    out += ',';
                }
                out += digits[i];
            }
            return out;
        }

        void refreshInfo() {
            shownId = selectedId();   // NG28: what selectCategory keeps when the list changes
            // the header line: the open category, complete, with its count and order
            int dummy = 0;
            int row = currentRow < 0 ? ALL_ROW : currentRow;
            std::string name = row < categoriesAdapter.count() ? rowName(row, dummy) : "";
            const Item *it = selectedItem();
            std::string about = it != nullptr ? Traits::title(*it) : waiting;
            const std::string more = it != nullptr ? Traits::meta(app, *it) : "";
            context->set(about, more);
            const float x = pager->getPosition().x;
            pager->set(name, Traits::catalog(app).empty() ? "" : withThousands(visible.size()), 1340 - x);
        }

        // ------------------------------------------------------------------ options
        void openOptions() {
            std::vector<std::string> options = {tr("browse.sort_value", {sortModeName(sortMode, Traits::TYPE)}),
                                                tr("browse.refresh"), tr("browse.catalog_info")};
            std::vector<std::string> details = {tr("browse.sort_detail"), tr("browse.refresh_detail"),
                                                tr("browse.catalog_info_detail")};
            app.push(screens::makeMenu(app, tr(Traits::optionsKey()), options, -1,
                                       guardedChoice([this](int c) {
                                           if (c == 0) {
                                               openSortMenu();
                                           } else if (c == 1) {
                                               refreshCatalog();
                                           } else if (c == 2) {
                                               showDiagnostics();
                                           }
                                       }), details));
        }

        template<typename F>
        std::function<void(int)> guardedChoice(F f) {
            std::weak_ptr<bool> w = aliveToken;
            return [w, f](int c) {
                if (w.lock()) {
                    f(c);
                }
            };
        }

        void openSortMenu() {
            const SortSupport &support = Traits::catalog(app).sortSupport();
            std::vector<SortMode> modes;
            std::vector<std::string> names;
            int checked = 0;
            for (int i = 0; i < (int) SortMode::Count; i++) {
                SortMode m = (SortMode) i;
                if (!support.supports(m)) {
                    continue;   // only orders the provider metadata supports
                }
                if (m == sortMode) {
                    checked = (int) modes.size();
                }
                modes.push_back(m);
                names.push_back(sortModeName(m, Traits::TYPE));
            }
            app.push(screens::makeMenu(app, tr(Traits::sortKey()), names, checked,
                                       guardedChoice([this, modes](int c) {
                                           if (c < 0 || c >= (int) modes.size() || modes[(size_t) c] == sortMode) {
                                               return;
                                           }
                                           sortMode = modes[(size_t) c];
                                           app.settings().setSortMode(app.session().profile.id, Traits::TYPE, sortMode);
                                           std::string err;
                                           if (!app.settings().save(&err)) {
                                               LOG_E("settings", "save failed: %s", err.c_str());
                                           }
                                           selectCategory(currentRow < 0 ? ALL_ROW : currentRow, true);
                                           grid->setSelected(0);   // the new order starts at its top
                                           refreshInfo();
                                           requestImages(true);
                                       })));
        }

        void refreshCatalog() {
            // NG28: posters that could not be loaded are tried again (those shown stay: the cache is kept)
            app.images().retryFailed();
            requestImages(true);
            refreshRequested = true;
            refreshSeen = Traits::status(app).refreshes;
            Traits::refresh(app);
            app.toast(tr("browse.refreshing"));
            refreshState();
        }

        // after a refresh started from Options: "Catalog updated" or what went wrong
        void announceRefresh() {
            const SectionStatus &st = Traits::status(app);
            if (!refreshRequested || st.refreshes == refreshSeen || st.refreshing) {
                return;
            }
            refreshRequested = false;
            if (st.lastRefreshOk) {
                app.toast(tr(Traits::updatedKey(), {i18n::count(Traits::countKey(), (long long) Traits::catalog(app).size())}),
                          ToastKind::Success);
            } else {
                app.toast(tr("browse.refresh_failed", {st.lastRefreshError}), ToastKind::Error);
            }
        }

        void showDiagnostics() {
            const auto &cat = Traits::catalog(app);
            const CatalogDiagnostics &d = cat.diagnostics();
            const SectionStatus &st = Traits::status(app);
            auto n = [](int v) { return v < 0 ? std::string("-") : withThousands((size_t) v); };
            std::string sep = "   \xC2\xB7   ";
            std::string text;
            if (cat.empty()) {
                text = tr("browse.info_not_loaded");
            } else {
                (void) sep;
                text = tr("browse.info_counts", {n(d.parse.raw), n(d.parse.parsed), n(d.cached)})
                       + "\n" + tr("browse.info_visible", {n(d.visible), n(d.indexed), n(d.uncategorized), n(d.dropped())})
                       + "\n" + tr("browse.info_dropped", {n(d.parse.rejectedMissingId), n(d.parse.rejectedDuplicateId),
                                                           n(d.parse.rejectedNotObject)})
                       + "\n" + tr("browse.info_kept", {n(d.parse.missingName), n(d.parse.missingCategory),
                                                        n(d.parse.missingPoster)})
                       + "\n" + tr(st.fromCache ? "browse.info_saved" : "browse.info_downloaded",
                                   {n(d.categories), clockx::localDate(cat.savedAt)})
                       + "\n" + tr("browse.info_timing", {std::to_string((int) d.parseMs), std::to_string((int) d.indexMs),
                                                          std::to_string((int) (d.indexBytes / 1024))});
            }
            app.push(screens::makeDialog(app, tr(Traits::infoKey()), text, {tr("common.close")}, nullptr));
        }

        void setFocus(int f) {
            focus = f;
            categoryList->setFocused(true);
            grid->setFocused(focus == 1);
            previewAt = -1;
            if (focus == 0) {
                openedAt = std::max(0, currentRow);
                categoryList->setSelected(openedAt);
            }
            drawer->setShown(focus == 0);
            drawerX.go(focus == 0 ? 1.0f : 0.0f, app.now(), ui2::PANEL, ui::smoothScrolling());
            placeDrawer(app.now());
            refreshHints();
            refreshInfo();
        }

        // posters over the whole width, the categories in a drawer (Left at the first column); the
        // drawer changes the category only when one is chosen
        void build(ui::Label *title) {
            namespace C = ui2::catalog;
            const float x = ui2::header::X;
            grid = new ui::GridView(FloatRect(x, C::GRID_Y, C::GRID_W, C::GRID_H), C::POSTER_W, C::CELL_H, C::COLUMNS, C::ROWS, &gridAdapter);
            add(grid);
            grid->setRing(new ui2::Ring(grid), C::POSTER_W, C::POSTER_H);
            pager = new ui2::Pager(this, x + title->width() + 40, ui2::header::Y + ui2::header::H / 2 + 4);
            std::vector<FloatRect> places;
            for (int i = 0; i < C::COLUMNS * C::ROWS; i++) {
                places.push_back(FloatRect(x + (float) (i % C::COLUMNS) * C::PITCH_X, C::GRID_Y + (float) (i / C::COLUMNS) * C::PITCH_Y,
                                           C::POSTER_W, C::POSTER_H));
            }
            skeleton = new ui2::Skeleton(this, places);
            notice = new ui2::Notice(this);
            stateText = ui::label(this, "", theme::BODY, 0, 0);   // unused here
            spinner = new ui::Spinner(18);
            spinner->setVisibility(Visibility::Hidden);
            drawer = ui2::appear(this, FloatRect(x, C::GRID_Y, C::DRAWER_W, C::DRAWER_LIST_H), theme::none(), -36, 0);
            categoryList = new ui::ListView(FloatRect(0, 0, C::DRAWER_W + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP, C::DRAWER_LIST_H),
                                            C::DRAWER_ROW, C::DRAWER_GAP, &categoriesAdapter);
            drawer->add(categoryList);
            ui2::show(drawer, false);
            sortPanel = new ui2::SortPanel(this, tr(Traits::sortKey()), {[this](SortMode m) { sortBy(m); }, [this]() { refreshCatalog(); },
                                                                       [this]() { showDiagnostics(); }, [this]() { refreshHints(); }});
            hints = screens::hintBar(this, {});
            sortMode = app.settings().sortMode(app.session().profile.id, Traits::TYPE);
            categoryList->setSelected(ALL_ROW);
            setFocus(1);
        }

        // the posters make room for the categories
        void placeDrawer(double now) {
            drawerShown = drawerX.value(now);
            const float by = std::round(ui2::catalog::DRAWER_SHIFT * drawerShown);
            grid->setPosition(ui2::header::X + by, ui2::catalog::GRID_Y);
            skeleton->setPosition(by, 0);
            notice->setPosition(ui2::header::X + by, notice->getPosition().y);
        }

        // the category the focus rests on, beside the list
        void preview() {
            previewAt = -1;
            if (categoryList->selected() != currentRow) {
                selectCategory(categoryList->selected());
                categoryList->reload();
                moved(false);
            }
        }

        void sortBy(SortMode m) {
            if (m == sortMode) {
                return;
            }
            sortMode = m;
            app.settings().setSortMode(app.session().profile.id, Traits::TYPE, sortMode);
            std::string err;
            if (!app.settings().save(&err)) {
                LOG_E("settings", "save failed: %s", err.c_str());
            }
            selectCategory(currentRow < 0 ? ALL_ROW : currentRow, true);
            grid->setSelected(0);   // the new order starts at its top
            refreshInfo();
            requestImages(true);
        }

        bool drawerInput(const InputEvent &e) {
            if (sortPanel->isOpen()) {
                sortPanel->handle(e);
                return true;
            }
            if (e.button == PadButton::Options) {
                if (!e.repeat) {
                    if (focus == 0) {
                        preview();
                        setFocus(1);
                    }
                    sortPanel->open(Traits::catalog(app).sortSupport(), Traits::TYPE, sortMode);
                    refreshHints();
                }
                return true;
            }
            if (focus != 0) {
                if (e.button == PadButton::Circle) {   // a place of the menu: back to Home
                    if (!e.repeat) app.pop();
                    return true;
                }
                if (e.button == PadButton::R3) {       // from any column
                    if (!e.repeat) setFocus(0);
                    return true;
                }
                if (e.button == PadButton::Cross && visible.empty()) {
                    if (!e.repeat && Traits::status(app).status == CatalogStatus::Failed) Traits::open(app);   // retry
                    return true;
                }
                return false;
            }
            const auto step = [this](int by) {
                if (categoryList->moveSelection(by)) {
                    previewAt = app.now() + PREVIEW_AFTER;
                }
            };
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down:
                    step(e.button == PadButton::Up ? -1 : 1);
                    return true;
                case PadButton::L2:
                case PadButton::R2:
                    step(e.button == PadButton::L2 ? -categoryList->pageSize() : categoryList->pageSize());
                    return true;
                case PadButton::Cross:
                case PadButton::Right:
                case PadButton::R3:
                    if (!e.repeat) {
                        preview();
                        setFocus(1);
                    }
                    return true;
                case PadButton::Circle:
                    if (!e.repeat) {
                        categoryList->setSelected(openedAt);      // nothing chosen: what was open before
                        preview();
                        setFocus(1);
                    }
                    return true;
                case PadButton::Left:
                case PadButton::Square:
                    return true;
                default:
                    return false;
            }
        }

        void refreshHints() {
            if (focus == 0) {
                hints->setHints({{A::Confirm, tr("ui2.show")}, {A::Options, tr("browse.sort")}, {A::Tabs, tr("nav.sections")}, {A::Search, ""},
                                 {A::Page, ""}, {A::OpenDetails, ""}, {A::Back, tr("common.close")}});
                return;
            }
            if (sortPanel->isOpen()) {
                hints->setHints({{A::Confirm, tr("common.select")}, {A::Change, tr("ui2.sort.turn")}, {A::Tabs, tr("nav.sections")},
                                 {A::Back, tr("common.close")}});
                return;
            }
            const bool failed = visible.empty() && Traits::status(app).status == CatalogStatus::Failed;
            screens::Hints h;
            if (failed) {
                h.push_back({A::Confirm, tr("common.try_again")});
            } else if (!visible.empty()) {
                h.push_back({A::Details, tr("browse.details")});
                h.push_back({A::Favorite, tr("common.favorite")});
            }
            h.push_back({A::Options, tr("browse.options_hint")});
            h.push_back({A::OpenDetails, tr("live.categories")});
            h.push_back({A::Search, tr("home.search")});
            h.push_back({A::Page, ""});
            h.push_back({A::Tabs, tr("nav.sections")});
            h.push_back({A::Back, tr("common.back")});
            hints->setHints(h);
        }

        ui2::Pager *pager = nullptr;
        ui2::Skeleton *skeleton = nullptr;
        ui2::Notice *notice = nullptr;
        ui2::Appear *drawer = nullptr;
        ui2::SortPanel *sortPanel = nullptr;
        static constexpr double PREVIEW_AFTER = 0.25;       // s the focus rests on a category before its titles are shown
        double previewAt = -1;
        int openedAt = ALL_ROW;
        ui2::Glide drawerX;
        float drawerShown = -1;
        std::string waiting;     // what is loading, on the line of the focused title

        void moved(bool repeating) {
            restoreId.clear();   // NG28: the viewer moved: no earlier place is waited for any more
            refreshInfo();
            lastMoveAt = app.now();
            prefetchPending = true;
            requestImages(!repeating);
            loadMoreIfNear();
        }

        // NG28: a Stremio category's next page once the selection is within MORE_AHEAD cells of its end, so that its
        // titles are there before they are reached (one page at a time: VodLibrary; "All": any category with more)
        // the open list is an add-on category (or "All") with pages still to read
        bool hasMorePages(std::string *category = nullptr) {
            if (!app.session().profile.isAddon()) {
                return false;
            }
            std::string c;
            if (currentRow >= FIRST_CATEGORY_ROW && !currentCategoryId.empty()) {
                c = currentCategoryId;
            } else if (currentRow != ALL_ROW) {
                return false;   // Recently added, Continue watching, Favorites: not an add-on's list
            }
            if (category != nullptr) {
                *category = c;
            }
            return app.vod().hasMore(Traits::TYPE == ContentType::Movie, c);
        }

        void loadMoreIfNear() {
            std::string category;
            if (visible.empty() || !hasMorePages(&category)) {
                return;
            }
            const bool movies = Traits::TYPE == ContentType::Movie;
            if (grid->selected() + MORE_AHEAD >= (int) visible.size()) {
                app.vod().loadMore(app.session().profile, movies, category);
            }
        }

        void requestImages(bool prefetch) {
            prefetch = prefetch && connection::rulesOf(app.settings().get().connection).nearRows;
            std::vector<ImageRequest> req;
            if (app.settings().get().loadImages && !visible.empty()) {
                const auto &items = Traits::catalog(app).items();
                int n = (int) visible.size();
                auto add = [&](int i) {
                    if (i >= 0 && i < n && visible[(size_t) i] >= 0 && visible[(size_t) i] < (int) items.size()) {
                        const ImageKind kind = ImageKind::PosterGrid;
                        req.push_back({kind, Traits::image(items[(size_t) visible[(size_t) i]])});
                    }
                };
                add(grid->selected());
                int first = grid->firstVisible();
                int last = first + grid->cellCount() - 1;
                for (int i = first; i <= last; i++) {
                    add(i);
                }
                // NG28: two rows below (where the selection usually goes) and one above, once scrolling pauses
                for (int d = 1; prefetch && d <= 2 * ui2::catalog::COLUMNS; d++) {
                    add(last + d);
                }
                for (int d = 1; prefetch && d <= ui2::catalog::COLUMNS; d++) {
                    add(first - d);
                }
            }
            app.images().want(req);
        }

        CategoriesAdapter categoriesAdapter;
        GridAdapter gridAdapter;
        ui::ListView *categoryList;
        ui::GridView *grid;
        screens::HeaderContext *context;
        ui::Label *statusLabel;
        ui::Label *stateText;
        ui::Spinner *spinner;
        ui::HintBar *hints;
        std::vector<int> visible;
        std::unordered_map<int, std::string> lastInCategory;
        int currentRow = -1;
        int focus = 0;
        int continueCount = 0;
        size_t catalogSize = (size_t) -1;
        int64_t catalogSavedAt = -1;
        unsigned vodGeneration = 0;
        int shownProgress = 0;          // entries of a paged (Stalker) list read so far, as shown
        double lastProgressCheck = 0;
        unsigned imageGeneration = 0;
        double lastMoveAt = 0;
        bool prefetchPending = true;
        SortMode sortMode = SortMode::Provider;
        std::string currentCategoryId;
        std::string shownId;            // NG28: the selected title's id, noted whenever the selection is shown
        std::string restoreId;          // NG28: after a refresh: the title read on for (its pages), "" when none
        int restorePlace = 0;           // ... and its place in the list before
        bool refreshRequested = false;
        unsigned refreshSeen = 0;
        std::shared_ptr<bool> aliveToken = std::make_shared<bool>(true);
    };
}

namespace screens {
    Screen *makeMovies(App &app) {
        return new BrowseScreen<MovieTraits>(app);
    }

    Screen *makeSeries(App &app) {
        return new BrowseScreen<SeriesTraits>(app);
    }
}
