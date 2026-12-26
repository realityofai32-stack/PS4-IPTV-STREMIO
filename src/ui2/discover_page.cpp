// Discover (V7 Final r2): the focused title's picture, name and plot above, shelves of posters below.
//
// The shelves and their order are the present Discover's (app/discovery.h): the source's own categories and the user's
// favorites, nothing ranked or invented. Two shelves are on screen, three are built; a shelf keeps its own place.
// The picture and the plot come from the title's details, asked for once the focus rests (title_art.h).

#include <algorithm>
#include <cmath>

#include "parts.h"
#include "title_art.h"
#include "ui2.h"
#include "../app/discovery.h"
#include "../core/format.h"
#include "../screens/common.h"

using namespace c2d;
using namespace iptv;
using discovery::Row;

namespace {

    namespace D = ui2::discover;
    using A = actions::Action;

    const int SHELVES = 4;                  // two on screen, one more at each side while it moves
    const int TILES = D::COLUMNS + 3;
    const char *const SEP = "   \xC2\xB7   ";

    struct Shelf {
        RectangleShape *root = nullptr;
        ui::Label *heading = nullptr;
        std::vector<ui2::Tile *> tiles;
        ui2::Ring *ring = nullptr;
    };

    class DiscoverPage final : public Screen {
    public:
        explicit DiscoverPage(App &a) : Screen(a) {
            ui::background(this);
            scene = new ui2::Scene(this, FloatRect(D::ART_X, 0, D::ART_W, D::ART_H));      // never a poster in its place
            title = ui2::titleLabel(this, ui2::type::SHELF, ui2::header::X, D::TITLE_W, 2);
            meta = ui::label(this, "", theme::LABEL, ui2::header::X, D::TEXT_Y, ui::Weight::SemiBold, theme::textSecondary());
            meta->setMaxWidth(D::TEXT_W);
            plot = ui::label(this, "", theme::BODY, ui2::header::X, D::PLOT_Y, ui::Weight::Regular, theme::textSecondary());
            plot->setMaxWidth(D::TEXT_W);
            plot->setMaxLines(2);
            panel = new ui::ClipPanel(FloatRect(D::CLIP_X, D::CLIP_Y, theme::SCREEN_W - D::CLIP_X, D::CLIP_H));
            add(panel);
            for (int i = 0; i < SHELVES; i++) {
                Shelf s;
                s.root = ui::box(panel, FloatRect(0, 0, panel->getSize().x, D::PITCH), theme::none(), 0);
                s.heading = ui::label(s.root, "", theme::BODY, ui2::header::X - D::CLIP_X, D::HEADING_Y, ui::Weight::SemiBold);
                s.heading->setMaxWidth(ui2::header::W);
                for (int k = 0; k < TILES; k++) {
                    s.tiles.push_back(new ui2::Tile(s.root, FloatRect(0, D::TILE_Y, D::TILE_W, D::TILE_H)));
                }
                s.ring = new ui2::Ring(s.root);
                shelves.push_back(s);
            }
            const float x = ui2::header::X;
            std::vector<FloatRect> places = {{x, 190, 620, 64}, {x, 280, 420, 28}};
            for (int i = 0; i < D::COLUMNS; i++) {
                places.push_back(FloatRect(x + (float) i * D::TILE_PITCH, D::CLIP_Y + D::TILE_Y, D::TILE_W, D::TILE_H));
            }
            skeleton = new ui2::Skeleton(this, places);
            notice = new ui2::Notice(this);
            ui2::pageHeader(this, screens::Section::Discover, "");
            hints = screens::hintBar(this, {});
            if (app.session().profile.hasVod()) {
                app.vod().openMovies(app.session().profile);
                app.vod().openSeries(app.session().profile);
            }
            rebuild();
        }

        const char *name() const override { return "discover"; }

        int topSection() const override { return (int) screens::Section::Discover; }

        bool atLeftEdge() const override { return rows.empty() || active().focus == 0; }

        void onEnter() override { requestImages(); }

        void onResume() override { rebuild(); }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
            ui2::saveArt();
        }

        bool animating() const override {
            const double t = app.now();
            return loading || !down.settled(t) || !across.settled(t) || scene->moving(t);
        }

        // the focused shelf's next titles, then the shelves below
        void likely(std::vector<ImageLoader::Likely> &out) const override {
            const auto add = [&](const Row &r, int from, int posters, int landscapes) {
                for (int i = from; i < std::min((int) r.items.size(), from + posters); i++) {
                    out.push_back({image(r, r.items[(size_t) i]), false});
                }
                for (int i = from; i < std::min((int) r.items.size(), from + landscapes); i++) {
                    const std::string id = identity(r, r.items[(size_t) i]);
                    out.push_back({ui2::artOf(app, r.series ? ui2::ArtBook::series(id) : ui2::ArtBook::movie(id)), true});
                }
            };
            if (!rows.empty()) {
                add(active(), active().focus, 24, 8);
                for (int k = 1; k <= 2 && focusRow + k < (int) rows.size(); k++) {
                    const Row &r = rows[(size_t) (focusRow + k)];
                    add(r, r.focus, 9, 3);
                }
            }
        }

        void tick(double now) override {
            if (libraryGeneration != app.library().generation() || (listGeneration != app.vod().generation() && listsNow() != lists)) {
                rebuild();
            } else if (listGeneration != app.vod().generation()) {
                listGeneration = app.vod().generation();   // only a title's details came: the shelves stay
                if (!rows.empty()) {
                    showTitle();
                    requestImages();
                    redraw();
                }
            }
            if (imageGeneration != app.images().generation()) {
                imageGeneration = app.images().generation();
                showTitle();
                place(now);
                redraw();
            }
            asker.tick(now);
            const bool gliding = !down.settled(now) || !across.settled(now);
            if (gliding || moved) {
                place(now);
                redraw();
            }
            moved = gliding;
            if (scene->tick(now) || skeleton->tick(now)) {
                redraw();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Circle) {
                if (!e.repeat) app.pop();
                return;
            }
            if (e.button == PadButton::Triangle) {
                if (!e.repeat) app.push(screens::makeSearch(app));
                return;
            }
            if (rows.empty()) {
                return;
            }
            touched = true;
            if (e.button == PadButton::Up || e.button == PadButton::Down) {
                const int at = std::max(0, std::min((int) rows.size() - 1, focusRow + (e.button == PadButton::Up ? -1 : 1)));
                if (at != focusRow) {
                    focusRow = at;
                    across.snap((float) firstOf(active()));
                    down.go((float) focusRow, app.now(), ui2::PANEL, ui::smoothScrolling());
                    refresh();
                }
                return;
            }
            const int dx = e.button == PadButton::Left ? -1 : e.button == PadButton::Right ? 1
                           : e.button == PadButton::L2 ? -D::COLUMNS : e.button == PadButton::R2 ? D::COLUMNS : 0;
            Row &r = active();
            if (dx != 0) {
                const int at = std::max(0, std::min((int) r.items.size() - 1, r.focus + dx));
                if (at != r.focus) {
                    r.focus = at;
                    across.go((float) firstOf(r), app.now(), ui2::FAST, ui::smoothScrolling() && std::abs(dx) == 1);
                    refresh();
                }
                return;
            }
            if (e.button == PadButton::Cross && !e.repeat) {
                const size_t i = (size_t) r.items[(size_t) r.focus];
                app.push(r.series ? screens::makeSeriesDetail(app, app.vod().series().items()[i])
                                  : screens::makeMovieDetail(app, app.vod().movies().items()[i]));
            }
        }

    private:
        Row &active() { return rows[(size_t) focusRow]; }

        const Row &active() const { return rows[(size_t) focusRow]; }

        static int firstOf(const Row &r) { return std::max(0, std::min(r.focus - D::AHEAD, (int) r.items.size() - D::COLUMNS)); }

        std::string heading(const Row &r) const {
            switch (r.kind) {
                case discovery::Kind::Favorites:
                    return tr(r.series ? "discover.favorite_series" : "discover.favorite_movies");
                case discovery::Kind::Recent:
                    return tr(r.series ? "discover.recent_series" : "discover.recent_movies");
                case discovery::Kind::Explore:
                    return tr(r.series ? "discover.explore_series" : "discover.explore_movies");
                default:
                    break;
            }
            // a source may have a film and a series category of one name
            const long same = std::count_if(rows.begin(), rows.end(), [&r](const Row &o) { return o.kind == r.kind && o.title == r.title; });
            return same > 1 ? r.title + " \xC2\xB7 " + ui2::sectionName(r.series ? screens::Section::Series : screens::Section::Movies) : r.title;
        }

        const Movie &movie(int i) const { return app.vod().movies().items()[(size_t) i]; }

        const Series &serie(int i) const { return app.vod().series().items()[(size_t) i]; }

        std::string identity(const Row &r, int i) const { return r.series ? serie(i).seriesId : movie(i).streamId; }

        std::string image(const Row &r, int i) const { return r.series ? serie(i).cover : movie(i).icon; }

        std::string nameOf(const Row &r, int i) const {
            const std::string &t = r.series ? serie(i).title : movie(i).title, &n = r.series ? serie(i).name : movie(i).name;
            return discovery::displayTitle(t.empty() ? n : t, tr("discover.untitled"));
        }

        // changes when a list was loaded, extended or refreshed (the generation also counts every title's details)
        std::string listsNow() const {
            std::string out;
            for (const SectionStatus &s: {app.vod().movieStatus(), app.vod().seriesStatus()}) {
                out += std::to_string((int) s.status) + "/" + std::to_string(s.refreshes) + "/" + std::to_string(s.savedAt) + "/";
            }
            return out + std::to_string(app.vod().movies().size()) + "/" + std::to_string(app.vod().series().size());
        }

        void rebuild() {
            // before the viewer moved, the first shelf stays the open one, whichever list came first
            const std::string key = rows.empty() || !touched ? "" : active().key;
            const std::vector<Row> previous = std::move(rows);
            rows = discovery::build(app.vod().movies(), app.vod().series(), app.library().favorites(ContentType::Movie),
                                    app.library().favorites(ContentType::Series), app.session().profile.isAddon());
            focusRow = 0;
            for (size_t n = 0; n < rows.size(); n++) {
                Row &r = rows[n];
                for (const Row &old: previous) {
                    if (r.key != old.key) {
                        continue;
                    }
                    r.focus = std::min(old.focus, (int) r.items.size() - 1);
                    for (size_t j = 0; j < r.items.size(); j++) {
                        if (identity(r, r.items[j]) == old.focusedId) {
                            r.focus = (int) j;
                        }
                    }
                }
                if (r.key == key) {
                    focusRow = (int) n;
                }
            }
            listGeneration = app.vod().generation();
            lists = listsNow();
            libraryGeneration = app.library().generation();
            if (!rows.empty()) {
                across.snap((float) firstOf(active()));
                down.snap((float) focusRow);
            }
            refresh();
        }

        // after a focus or content change
        void refresh() {
            const bool has = !rows.empty();
            auto pending = [](CatalogStatus s) { return s == CatalogStatus::Loading || s == CatalogStatus::NotLoaded; };
            loading = !has && (pending(app.vod().movieStatus().status) || pending(app.vod().seriesStatus().status));
            for (C2DObject *o: std::vector<C2DObject *>{title, meta, plot, panel, scene}) {
                ui2::show(o, has);
            }
            ui2::show(skeleton, loading);
            notice->set(ui::Pict::Compass, has || loading ? "" : tr("discover.empty"), tr("discover.empty_help"));
            screens::Hints h;
            if (has) h.push_back({A::Details, tr("browse.details")});
            h.push_back({A::Search, tr("home.search")});
            h.push_back({A::Tabs, tr("nav.sections")});
            h.push_back({A::Back, tr("common.back")});
            hints->setHints(h);
            if (has) {
                for (Row &r: rows) {
                    r.focusedId = identity(r, r.items[(size_t) r.focus]);
                }
                showTitle();
                asker.rest(shownKey, app.now());
                place(app.now());
                moved = true;
            }
            requestImages();
            redraw();
        }

        // the picture and the words of the focused title: what is known of it, nothing in place of what is not
        void showTitle() {
            if (rows.empty()) {
                return;
            }
            const Row &r = active();
            const int i = r.items[(size_t) r.focus];
            const std::string id = identity(r, i), name = nameOf(r, i);
            shownKey = r.series ? ui2::ArtBook::series(id) : ui2::ArtBook::movie(id);
            int year = r.series ? serie(i).year : movie(i).year;
            float rating = r.series ? serie(i).rating : movie(i).rating;
            std::string genre = r.series ? serie(i).genre : "", about = r.series ? serie(i).plot : "";
            if (r.series) {
                if (auto info = app.vod().seriesInfo(id)) {
                    genre = genre.empty() ? info->series.genre : genre;
                    about = about.empty() ? info->series.plot : about;
                }
            } else if (auto info = app.vod().movieInfo(id)) {
                genre = info->genre;
                about = info->plot;
                rating = info->rating > 0 ? info->rating : rating;
            }
            if (title->getText() != name) {
                ui2::setTitleText(title, name);
                title->setPosition(ui2::header::X, D::TITLE_BOTTOM - title->height());
            }
            std::string line;
            for (const std::string &part: {year >= 1800 && year <= 3000 ? std::to_string(year) : std::string(), genre, fmt::rating(rating)}) {
                line += part.empty() ? "" : (line.empty() ? "" : SEP) + part;
            }
            meta->setText(line);
            plot->setText(about);
            ui2::showScene(scene, app.images(), shownKey, name, ui2::artOf(app, shownKey), "", ImageKind::PosterGrid, true, app.now());
        }

        void place(double now) {
            if (rows.empty()) {
                return;
            }
            const float pos = down.value(now);
            const int top = std::max(0, (int) std::floor(pos) - 1);
            for (int n = 0; n < SHELVES; n++) {
                const int at = top + n;
                Shelf &s = shelves[(size_t) (at % SHELVES)];   // a shelf keeps its place in the pool while it is near
                const float y = std::round(((float) at - pos) * D::PITCH);
                const bool seen = at < (int) rows.size() && y > -D::PITCH && y < D::CLIP_H;
                ui2::show(s.root, seen);
                if (!seen) {
                    continue;
                }
                const Row &r = rows[(size_t) at];
                const bool current = at == focusRow;
                s.root->setPosition(0, y);
                s.heading->setText(heading(r));
                s.heading->setColor(current ? theme::textStrong() : theme::textMuted());
                const float first = current ? across.value(now) : (float) firstOf(r);
                const int start = std::max(0, (int) std::floor(first) - 1);
                const float left = ui2::header::X - D::CLIP_X;
                ui2::show(s.ring, current);
                for (int k = 0; k < TILES; k++) {
                    const int item = start + k;
                    ui2::Tile *t = s.tiles[(size_t) (item % TILES)];
                    const float x = std::round(left + ((float) item - first) * D::TILE_PITCH);
                    const bool shown = item < (int) r.items.size() && x > -D::TILE_W && x < theme::SCREEN_W - D::CLIP_X;
                    ui2::show(t, shown);
                    if (!shown) {
                        continue;
                    }
                    const int index = r.items[(size_t) item];
                    t->setPosition(x, D::TILE_Y);
                    const std::string cover = image(r, index);
                    t->set(nameOf(r, index), app.images().get(ImageKind::PosterGrid, cover), !cover.empty() && app.images().enabled() && !app.images().failed(ImageKind::PosterGrid, cover));
                    t->setDim(!current || item != r.focus);
                    if (current && item == r.focus) {
                        s.ring->around(x, D::TILE_Y, D::TILE_W, D::TILE_H);
                    }
                }
            }
        }

        // the focused title, its shelf, the shelves below and above
        void requestImages() {
            std::vector<ImageRequest> req;
            if (app.settings().get().loadImages && !rows.empty()) {
                const Row &now = active();
                const auto landscape = [&](const Row &r, int focus) {
                    if (focus >= 0 && focus < (int) r.items.size()) {
                        const std::string id = identity(r, r.items[(size_t) focus]);
                        const std::string address = ui2::artOf(app, r.series ? ui2::ArtBook::series(id) : ui2::ArtBook::movie(id));
                        if (!address.empty()) {
                            req.push_back({ImageKind::Backdrop, address});
                        }
                    }
                };
                landscape(now, now.focus);
                req.push_back({ImageKind::PosterGrid, image(now, now.items[(size_t) now.focus])});
                for (int row: {focusRow, focusRow + 1, focusRow - 1}) {
                    if (row < 0 || row >= (int) rows.size()) {
                        continue;
                    }
                    const Row &r = rows[(size_t) row];
                    const int first = firstOf(r);
                    for (int i = std::max(0, first - 1); i < std::min((int) r.items.size(), first + D::COLUMNS + 1); i++) {
                        req.push_back({ImageKind::PosterGrid, image(r, r.items[(size_t) i])});
                    }
                    if (row == focusRow) {      // where the focus goes next: its picture is there before it
                        landscape(now, now.focus + 1);
                        landscape(now, now.focus - 1);
                    } else if (row == focusRow + 1) {
                        landscape(r, r.focus);
                    }
                }
            }
            app.images().want(req);
        }

        ui2::Scene *scene;
        ui::Label *title, *meta, *plot;
        ui::ClipPanel *panel;
        ui2::Skeleton *skeleton;
        ui2::Notice *notice;
        ui::HintBar *hints;
        std::vector<Shelf> shelves;
        std::vector<Row> rows;
        int focusRow = 0;
        bool touched = false;       // the viewer moved on this page
        ui2::Glide across, down;
        ui2::DetailAsker asker{app, true};
        std::string shownKey, lists;
        bool loading = false, moved = false;
        unsigned listGeneration = 0, libraryGeneration = 0, imageGeneration = 0;
    };
}

Screen *screens::makeDiscover(App &app) { return new DiscoverPage(app); }
