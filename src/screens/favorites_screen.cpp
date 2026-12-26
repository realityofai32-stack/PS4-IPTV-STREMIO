// Favorites of all types: Channels | Movies | Series tabs (L2 / R2; L1 / R1 are the navigation's, NEXT2 §5). Movies and Series catalogs are loaded
// lazily (saved copy first) when the screen opens, so their favorites can be shown with posters.
// Favorites are per source; playlist (M3U) sources only have the Channels tab.

#include "common.h"
#include "../core/format.h"

#include "../ui2/channel_guide.h"
#include "../ui2/parts.h"

using namespace c2d;
using namespace iptv;

namespace {

    // tabs like Downloads, posters like the catalogs (8 columns at the full content width, two rows)
    const char *TAB_KEYS[] = {"favorites.tab_channels", "home.movies", "home.series"};

    ImageKind posterKind() {
        return ImageKind::PosterGrid;
    }

    class FavoritesScreen : public Screen {
    public:
        int navSection() const override { return (int) screens::Section::Favorites; }   // NEXT1-FIX1
        bool atLeftEdge() const override { return tab == 0 || vodItems.empty() || grid->selected() % ui2::catalog::COLUMNS == 0; }
        explicit FavoritesScreen(App &a) : Screen(a), listAdapter(this), gridAdapter(this) {
            tabs = app.session().profile.isPlaylist() ? 1 : 3;
            liveGen = app.session().liveGeneration;
            ui::background(this);
            screens::header(this, tr("home.favorites"), "", screens::Section::Favorites);
            build();
        }

        const char *name() const override { return "favorites"; }

        void onResume() override {
            liveGen = app.session().liveGeneration;
            rebuild();
        }

        void onInputDeviceChanged() override {
            if (count() == 0) {
                rebuild();   // the empty state names a key
            }
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        void tick(double now) override {
            (void) now;
            if (app.vod().generation() != vodGen || app.images().generation() != imageGen
                || app.session().liveGeneration != liveGen) {
                liveGen = app.session().liveGeneration;
                imageGen = app.images().generation();
                rebuild();
                redraw();
            }
            // as Live TV: the guide of the channel the focus rests on
            if (tab == 0 && !liveItems.empty()) {
                const LiveChannel &c = app.session().live.channels()[(size_t) liveItems[(size_t) channels->selected()]];
                if (now - restsSince >= GUIDE_REST && (guideFor != c.id || now >= guideAgain)) {
                    guideFor = c.id;
                    guideAgain = now + 1;
                    ui2::askGuide(app, c);
                }
                if (pane->tick(now)) {
                    redraw();
                }
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::L2:
                case PadButton::R2: {
                    // NEXT2 §5: the type tabs (L1 / R1 are the navigation's, App::switchSection); the ends stop
                    int t = tab + (e.button == PadButton::L2 ? -1 : 1);
                    if (t < firstTab) {
                        return;
                    }
                    if (!e.repeat && t >= 0 && t < tabs) {
                        tab = t;
                        rebuild();
                        requestImages();
                    }
                    return;
                }
                case PadButton::Up:
                case PadButton::Down:
                case PadButton::Left:
                case PadButton::Right: {
                    int dx = e.button == PadButton::Left ? -1 : e.button == PadButton::Right ? 1 : 0;
                    int dy = e.button == PadButton::Up ? -1 : e.button == PadButton::Down ? 1 : 0;
                    // the tabs are L2 / R2's; Left at the edge opens the menu
                    if (tab == 0) {
                        channels->moveSelection(dy);
                        showChannel();
                    } else {
                        grid->navigate(dx, dy);
                    }
                    requestImages();
                    return;
                }
                case PadButton::Cross:
                    if (!e.repeat) {
                        open();
                    }
                    return;
                case PadButton::Square:
                    if (!e.repeat) {
                        removeFavorite();
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        app.pop();
                    }
                    return;
                default:
                    return;
            }
        }

        // ------------------------------------------------------------------ channel rows
        int count() const { return tab == 0 ? (int) liveItems.size() : (int) vodItems.size(); }

        C2DObject *createRow(float w, float h) {
            ChannelRow r;
            r.bg = new ui::RowFrame(w, h);
            r.number = ui::label(r.bg, "", theme::LABEL, 40, ui::Label::centerOffset(theme::LABEL, h), ui::Weight::Regular, theme::textMuted());
            r.logo = new ui::LogoView(FloatRect(108, (h - 60) / 2, 104, 60), 24, 6, 1.25f);
            r.bg->add(r.logo);
            r.name = ui::label(r.bg, "", theme::BODY, 236, 0, ui::Weight::SemiBold);
            r.name->setMaxWidth(w - 236 - 40);
            r.meta = ui::label(r.bg, "", theme::LABEL, 236, 46, ui::Weight::Regular, theme::textSecondary());
            r.meta->setMaxWidth(w - 236 - 40);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int index, bool focused) {
            const LiveChannel &c = app.session().live.channels()[(size_t) liveItems[(size_t) index]];
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                std::shared_ptr<ImageSet> img = app.images().get(c.icon);
                r.logo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
                r.name->setText(c.name);
                r.meta->setText(categoryName(c.categoryId));
                ui2::logoGround(r.logo, img);
                r.number->setText(c.num > 0 ? std::to_string(c.num) : "");
                r.name->setPosition(236, r.meta->getText().empty() ? ui::Label::centerOffset(theme::BODY, ui2::favorites::ROW) : 9);
                r.bg->setState(focused);
                r.name->setColor(focused ? theme::textStrong() : theme::textPrimary());
            }
        }

        // ------------------------------------------------------------------ poster cells
        C2DObject *createCell(float w, float h) {
            Cell c;
            const float ph = ui2::catalog::POSTER_H;
            c.root = ui::box(nullptr, FloatRect(0, 0, w, h), theme::none(), 0);
            c.tile = new ui2::Tile(c.root, FloatRect(0, 0, w, ph));
            c.title = ui::label(c.root, "", theme::LABEL, 0, ph + 11);
            c.title->setMaxWidth(w);
            cells.push_back(c);
            return c.root;
        }

        void bindCell(C2DObject *obj, int index, bool focused) {
            std::string title, image;
            itemInfo(index, title, image);
            for (auto &c: cells) {
                if (c.root != obj) {
                    continue;
                }
                c.tile->set(title, app.images().get(ImageKind::PosterGrid, image));
                c.tile->setDim(!focused);
                c.title->setText(title);
                c.title->setColor(focused ? theme::textStrong() : theme::textSecondary());
            }
        }

    private:
        void build() {
            namespace F = ui2::favorites;
            namespace G = ui2::catalog;
            const float x = ui2::header::X;
            tabsLine = new ui2::Tabs(this, x, ui2::TABS_Y);
            channels = new ui::ListView(FloatRect(x, F::Y, F::LIST_W, F::LIST_H), F::ROW, F::ROW_GAP, &listAdapter);
            add(channels);
            grid = new ui::GridView(FloatRect(x, F::Y, G::GRID_W, G::GRID_H), G::POSTER_W, G::CELL_H, G::COLUMNS, G::ROWS, &gridAdapter);
            add(grid);
            grid->setRing(new ui2::Ring(grid), G::POSTER_W, G::POSTER_H);
            pane = new ui2::ChannelPane(this, app);
            pane->setPosition(ui2::live::STAGE_X, F::Y);
            empty = new ui::EmptyState(FloatRect(x, 360, ui2::header::W, 300));
            empty->setIcon(ui::Pict::Star);
            add(empty);
            hints = screens::hintBar(this, {});
            app.vod().openMovies(app.session().profile);
            app.vod().openSeries(app.session().profile);
            if (!app.session().profile.hasLive() && tabs > 1) {
                firstTab = tab = 1;          // a source without Live TV has no channels
            }
            rebuild();
        }
        static constexpr double GUIDE_REST = 0.5;       // as Live TV
        ui2::ChannelPane *pane = nullptr;
        double restsSince = 0, guideAgain = 0;
        std::string guideFor, shownId;

        void showChannel() {
            const LiveChannel *c = tab == 0 && !liveItems.empty() ? &app.session().live.channels()[(size_t) liveItems[(size_t) channels->selected()]] : nullptr;
            pane->set(c, c ? categoryName(c->categoryId) : "");
            const std::string id = c ? c->id : "";
            restsSince = id != shownId ? app.now() : restsSince;
            shownId = id;
        }
        struct ListAdapter : ui::ListView::Adapter {
            explicit ListAdapter(FavoritesScreen *s) : screen(s) {}

            int count() override { return (int) screen->liveItems.size(); }

            C2DObject *createRow(float w, float h) override { return screen->createRow(w, h); }

            void bindRow(C2DObject *row, int index, bool, bool focused) override {
                screen->bindRow(row, index, focused);
            }

            FavoritesScreen *screen;
        };

        struct GridAdapter : ui::GridView::Adapter {
            explicit GridAdapter(FavoritesScreen *s) : screen(s) {}

            int count() override { return (int) screen->vodItems.size(); }

            C2DObject *createCell(float w, float h) override { return screen->createCell(w, h); }

            void bindCell(C2DObject *cell, int index, bool focused) override { screen->bindCell(cell, index, focused); }

            FavoritesScreen *screen;
        };

        struct ChannelRow {
            ui::RowFrame *bg;
            ui::LogoView *logo;
            ui::Label *name;
            ui::Label *meta;
            ui::Label *number = nullptr;
        };

        struct Cell {
            RectangleShape *root;
            ui::Label *title;
            ui2::Tile *tile = nullptr;
        };

        std::string categoryName(const std::string &id) const {
            return app.session().live.categoryName(id);   // Uncategorized in the current UI language
        }

        void itemInfo(int index, std::string &title, std::string &image) const {
            int i = vodItems[(size_t) index];
            if (tab == 1) {
                const Movie &m = app.vod().movies().items()[(size_t) i];
                title = m.title;
                image = m.icon;
            } else {
                const Series &s = app.vod().series().items()[(size_t) i];
                title = s.title;
                image = s.cover;
            }
        }

        void rebuild() {
            vodGen = app.vod().generation();
            liveItems = app.session().live.favorites(app.library().favorites(ContentType::Live));
            if (tab == 1) {
                vodItems = app.vod().movies().favorites(app.library().favorites(ContentType::Movie));
            } else if (tab == 2) {
                vodItems = app.vod().series().favorites(app.library().favorites(ContentType::Series));
            } else {
                vodItems.clear();
            }
            // the number of a loaded list's favorites is the number shown (a title its source no longer has is not)
            size_t counts[3] = {liveItems.size(), app.library().favorites(ContentType::Movie).size(),
                                app.library().favorites(ContentType::Series).size()};
            if (app.vod().movieStatus().status == CatalogStatus::Ready) {
                counts[1] = app.vod().movies().favorites(app.library().favorites(ContentType::Movie)).size();
            }
            if (app.vod().seriesStatus().status == CatalogStatus::Ready) {
                counts[2] = app.vod().series().favorites(app.library().favorites(ContentType::Series)).size();
            }
            std::vector<ui2::Tabs::Tab> line;
            for (int t = firstTab; t < tabs; t++) {
                line.push_back({tr(TAB_KEYS[t]), std::to_string(counts[t]), counts[t] == 0});
            }
            tabsLine->set(line, tab - firstTab);
            channels->setVisibility(tab == 0 ? Visibility::Visible : Visibility::Hidden);
            grid->setVisibility(tab != 0 ? Visibility::Visible : Visibility::Hidden);
            channels->reload();
            grid->reload();
            const SectionStatus &st = tab == 1 ? app.vod().movieStatus() : app.vod().seriesStatus();
            bool loading = tab != 0 && counts[tab] > 0 && vodItems.empty()
                           && (st.status == CatalogStatus::Loading || st.status == CatalogStatus::NotLoaded);
            if (loading) {
                empty->set(tr("common.loading"), "");
            } else if (count() == 0) {
                empty->set(tr("empty.favorites_title"),
                           tr(tab == 0 ? "favorites.empty_channels" : tab == 1 ? "favorites.empty_movies"
                                                                               : "favorites.empty_series",
                              {screens::keyName(A::Favorite)}));
            } else {
                empty->set("", "");
            }
            screens::Hints h;
            if (count() > 0) {
                h = {{A::Confirm, tr("common.open")}, {A::Remove, tr("common.remove")}};
            }
            h.push_back({A::Back, tr("common.back")});
            hints->setHints(h);
            showChannel();
            requestImages();
        }

        void requestImages() {
            if (!app.settings().get().loadImages) {
                return;
            }
            std::vector<ImageRequest> req;
            if (tab == 0) {
                int first = channels->firstVisible();
                for (int i = first; i < first + channels->visibleCount() && i < (int) liveItems.size(); i++) {
                    req.push_back({ImageKind::Logo, app.session().live.channels()[(size_t) liveItems[(size_t) i]].icon});
                }
            } else {
                int first = grid->firstVisible();
                for (int i = first; i < first + grid->cellCount() && i < (int) vodItems.size(); i++) {
                    std::string title, image;
                    itemInfo(i, title, image);
                    req.push_back({posterKind(), image});
                }
            }
            app.images().want(req);
        }

        void open() {
            if (tab == 0) {
                if (!liveItems.empty()) {
                    app.push(screens::makeLivePlayer(app, liveItems, channels->selected(), nullptr,
                                                     livenav::Group::of(livenav::Group::Kind::Favorites)));
                }
            } else if (!vodItems.empty()) {
                int i = vodItems[(size_t) grid->selected()];
                if (tab == 1) {
                    app.push(screens::makeMovieDetail(app, app.vod().movies().items()[(size_t) i]));
                } else {
                    app.push(screens::makeSeriesDetail(app, app.vod().series().items()[(size_t) i]));
                }
            }
        }

        void removeFavorite() {
            if (count() == 0) {
                return;
            }
            if (tab == 0) {
                app.library().toggleFavorite(ContentType::Live,
                                             app.session().live.channels()[(size_t) liveItems[(size_t) channels->selected()]].id);
            } else {
                int i = vodItems[(size_t) grid->selected()];
                std::string title, image;
                itemInfo(grid->selected(), title, image);
                if (tab == 1) {
                    const std::string id = app.vod().movies().items()[(size_t) i].streamId;
                    app.favoriteChanged(ContentType::Movie, id, app.library().toggleFavorite(ContentType::Movie, id), title, image);
                } else {
                    const std::string id = app.vod().series().items()[(size_t) i].seriesId;
                    app.favoriteChanged(ContentType::Series, id, app.library().toggleFavorite(ContentType::Series, id), title, image);
                }
            }
            app.saveLibrary();
            app.toast(tr("favorites.removed"));
            rebuild();
        }

        ui2::Tabs *tabsLine = nullptr;
        ui::HintBar *hints = nullptr;
        int firstTab = 0;
        ListAdapter listAdapter;
        GridAdapter gridAdapter;
        ui::ListView *channels;
        ui::GridView *grid;
        ui::EmptyState *empty;
        std::vector<ChannelRow> rows;
        std::vector<Cell> cells;
        std::vector<int> liveItems;
        std::vector<int> vodItems;
        int tab = 0;
        int tabs = 3;            // Channels, Movies, Series (playlist sources: Channels only)
        unsigned liveGen = 0;
        unsigned vodGen = 0;
        unsigned imageGen = 0;
    };
}

namespace screens {
    Screen *makeFavorites(App &app) {
        return new FavoritesScreen(app);
    }
}
