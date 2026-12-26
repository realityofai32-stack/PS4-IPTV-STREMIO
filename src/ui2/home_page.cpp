// Home (V7 Final r2): Continue Watching as an accordion, then two rows of wide cards.
//
//   the focused title is open: its landscape picture (or its poster on a plain surface), name, episode and progress;
//   the others show their posters. Four are whole on screen, the fifth looks in. Rows below: Recently Watched and
//   Favorites. Without Continue Watching the rows move up.
//
// Data and actions are the present Home's (screens/home_screen.cpp): the same store, the same order and limits, the same
// resume, details and removal. What is new is only how it looks, and where a landscape picture's address comes from:
// the title's details when they are in memory, else ui2::art() (art_book.h). Details are asked for one title only, the
// open one, once it has been open for a moment (the present Home asks the same for its hero).
//
// Drawing: the accordion's cards are all built once per list (at most CW_MAX); a card's picture is one opaque rectangle,
// its texture window follows the width while it opens (no clipping, no group opacity).

#include <cmath>
#include <set>

#include "living.h"
#include "parts.h"
#include "title_art.h"
#include "ui2.h"
#include "../app/home_cards.h"
#include "../app/offline.h"
#include "../app/source_switch.h"
#include "../core/format.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../screens/common.h"

using namespace c2d;
using namespace iptv;
using screens::VodItem;

namespace {

    namespace L = ui2::home;

    const int CW_MAX = 10, RECENT_MAX = 10, RECENT_LIVE_MAX = 4, FAVORITES_MAX = 12;
    constexpr float SHADE_TOP = 150, SECOND_Y = 350;                // on the open card
    const char *const DOT = " \xC2\xB7 ";

    enum class Kind { Continue, Recent, Favorites };

    struct Item {
        enum class Type { History, Channel, Movie, Series } type = Type::History;
        HistoryEntry history;
        int index = -1;            // Channel / Movie / Series: its place in the loaded catalog
    };

    std::string titleOf(const HistoryEntry &h) {
        return h.type == ContentType::Series && !h.seriesName.empty() ? h.seriesName : h.name;
    }

    // "1. Sezon · 4. Bölüm"
    std::string seasonEpisode(const HistoryEntry &h) {
        return tr("detail.season_number", {std::to_string(h.season)}) + DOT + tr("episode.number", {std::to_string(h.episode)});
    }

    class HomePage : public Screen {
    public:
        explicit HomePage(App &a) : Screen(a) {
            ui::background(this);
            const Session &s = app.session();
            playlist = s.profile.isPlaylist();
            page = ui::box(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), theme::none(), 0);
            if (!playlist) {
                rows.push_back({Kind::Continue});
            }
            rows.push_back({Kind::Recent});
            rows.push_back({Kind::Favorites});
            for (Row &r: rows) {
                if (r.kind == Kind::Continue) {
                    continue;
                }
                r.layer = ui::box(page, FloatRect(0, 0, 1, 1), theme::none(), 0);
                r.heading = ui::label(page, tr(r.kind == Kind::Recent ? "home.recently_watched" : "home.favorites"), theme::HEADING,
                                      ui2::header::X, 0, ui::Weight::SemiBold);
                r.empty = ui::label(page, "", theme::BODY, ui2::header::X, 0, ui::Weight::Regular, theme::textMuted());
                r.empty->setMaxWidth(ui2::header::W);
            }

            std::vector<screens::Section> sections = {screens::Section::Home};
            if (!playlist) sections.push_back(screens::Section::Discover);
            if (s.profile.hasLive()) sections.push_back(screens::Section::Live);
            if (!playlist) {
                sections.push_back(screens::Section::Movies);
                sections.push_back(screens::Section::Series);
            }
            sections.push_back(screens::Section::Local);
            screens::setNavSections(sections);      // the strip and L1 / R1
            ui2::setSourceName(s.profile.name);
            head = ui2::pageHeader(this, screens::Section::Home, "");
            const int64_t now = clockx::unixNow();
            head->setNotice(s.offline ? tr("ui2.offline")
                            : s.httpsWarning ? tr("home.https_notice")
                            : s.account.expiresAt > 0 && s.account.expiresAt - now < 7 * 86400
                              ? tr("home.expiry_notice", {clockx::localDate(s.account.expiresAt)}) : "");
            hints = screens::hintBar(this, {});
            rebuild();
            settle();
        }

        const char *name() const override { return "home"; }

        int topSection() const override { return (int) screens::Section::Home; }

        bool atLeftEdge() const override { return rows[(size_t) at].index == 0; }

        void onEnter() override { requestImages(); }

        void onResume() override {
            rebuild();
            settle();
            requestImages();
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
            ui2::saveArt();
        }

        bool animating() const override { return moving(app.now()); }

        void tick(double t) override {
            if (app.vod().generation() != vodGen && listsNow() == lists && app.library().generation() == libraryGen
                && app.session().liveGeneration == liveGen) {
                vodGen = app.vod().generation();        // only a title's details came: the cards stay as they are
                for (size_t i = 0; i < cards.size(); i++) {
                    cards[i].second->setText(secondLine(rows[0].items[i].history));
                }
                bindImages();
                requestImages();
                redraw();
            } else if (app.vod().generation() != vodGen || app.library().generation() != libraryGen
                || app.session().liveGeneration != liveGen) {
                rebuild();
                layout(t, false);
                requestImages();
                redraw();
            } else if (app.images().generation() != imageGen) {
                bindImages();
                redraw();
            }
            asker.tick(t);
            if (rows[0].kind == Kind::Continue && at == 0 && rows[0].index < (int) rows[0].items.size()) {
                // UI8A: the card that rests under the focus: Cross plays it, its sources are asked for ahead
                const HistoryEntry &h = rows[0].items[(size_t) rows[0].index].history;
                app.sources().addons().restingOn(app.session().profile, h.type == ContentType::Series,
                                                 h.type == ContentType::Live || app.session().offline || LibraryStore::isLocalId(h.id) ? "" : h.id, t);
            }
            lightPage();
            const bool now = moving(t);
            if (now || moved) {
                place(t);
                redraw();
            }
            moved = now;   // once more after the last step: everything rests at its place
        }

        void handleInput(const InputEvent &e) override {
            Row &r = rows[(size_t) at];
            const int n = (int) r.items.size();
            switch (e.button) {
                case PadButton::Left:
                case PadButton::Right:
                    r.index = std::max(0, std::min(r.index + (e.button == PadButton::Left ? -1 : 1), n - 1));
                    break;
                case PadButton::Up:
                case PadButton::Down:
                    if (e.repeat) {
                        return;
                    }
                    at = std::max(0, std::min(at + (e.button == PadButton::Up ? -1 : 1), (int) rows.size() - 1));
                    break;
                case PadButton::Cross:
                    if (!e.repeat && r.index < n) {
                        activate(r.kind, r.items[(size_t) r.index]);
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        app.push(screens::makeSearch(app));
                    }
                    return;
                case PadButton::Square:
                    // a copy: the row is rebuilt by the removal; a held key never repeats (one card per press)
                    if (!e.repeat && r.kind != Kind::Favorites && r.index < n) {
                        const HistoryEntry h = r.items[(size_t) r.index].history;
                        removeEntry(r.kind, h);
                    }
                    return;
                case PadButton::R3:
                    if (!e.repeat && r.kind == Kind::Continue && r.index < n) {
                        openRecent(r.items[(size_t) r.index].history);
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        app.push(screens::makeSettings(app));
                    }
                    return;
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    if (at != 0 || r.index != 0) {
                        at = 0;
                        rows[0].index = 0;
                        break;
                    }
                    app.push(screens::makeDialog(app, tr("app.exit_title"), "", {tr("common.cancel"), tr("common.exit")},
                                                 [this](int c) {
                        if (c == 1) {
                            app.quit();
                        }
                    }));
                    return;
                default:
                    return;
            }
            layout(app.now(), true);
            refreshHints();
            requestImages();
        }

    private:
        struct Row {
            Kind kind;
            std::vector<Item> items;
            int index = 0, first = 0;
            RectangleShape *layer = nullptr;
            ui::Label *heading = nullptr, *empty = nullptr;
            std::vector<ui2::WideCard *> cards;
            ui2::Ring *ring = nullptr;                               // one for the row: it follows the focus
            int ringAt = -1;
            float y = 0;
            ui2::Glide roll;
        };

        // one title of Continue Watching
        struct Card {
            RectangleShape *root = nullptr, *ground = nullptr, *picture = nullptr, *shade = nullptr, *under = nullptr;
            ui2::Tile *poster = nullptr, *small = nullptr;
            ui::Label *title = nullptr, *second = nullptr;           // on the open card
            ui::ProgressBar *bar = nullptr;
            ui2::Ring *ring = nullptr;
            ui::Pictogram *play = nullptr;
            ui::Label *action = nullptr, *left = nullptr;            // under the open card
            ui::Label *name = nullptr, *note = nullptr;              // under a shut one
            std::shared_ptr<ImageSet> art;                           // the landscape picture shown
            float progress = 0;
            ui2::Glide x, open, comes{1};                            // comes: the landscape picture, over the plain card
            float shaded = -1, shadedW = 0;                          // what the shade was last drawn for
            bool waits = false;                                      // its landscape picture is on its way
        };

        // ------------------------------------------------------------------ data
        // changes when a list was loaded or refreshed (the generation also counts every title's details)
        std::string listsNow() const {
            std::string out;
            for (const SectionStatus &st: {app.vod().movieStatus(), app.vod().seriesStatus()}) {
                out += std::to_string((int) st.status) + "/" + std::to_string(st.refreshes) + "/" + std::to_string(st.savedAt) + "/";
            }
            return out + std::to_string(app.vod().movies().size()) + "/" + std::to_string(app.vod().series().size());
        }

        void rebuild() {
            lists = listsNow();
            vodGen = app.vod().generation();
            libraryGen = app.library().generation();
            liveGen = app.session().liveGeneration;
            for (Row &r: rows) {
                r.items.clear();
                if (r.kind == Kind::Favorites) {
                    collectFavorites(r.items);
                } else {
                    const auto list = r.kind == Kind::Continue ? app.library().continueWatching(CW_MAX)
                                                               : app.library().recentlyWatched(RECENT_MAX, RECENT_LIVE_MAX);
                    for (const HistoryEntry *h: list) {
                        Item it;
                        it.history = *h;
                        r.items.push_back(it);
                    }
                }
                r.index = std::max(0, std::min(r.index, (int) r.items.size() - 1));
            }
            // the accordion only while there is something to continue
            const bool wanted = !playlist && !app.library().continueWatching(1).empty();
            if (!playlist && wanted != (rows[0].kind == Kind::Continue)) {
                if (wanted) {
                    Row cw{Kind::Continue};
                    for (const HistoryEntry *h: app.library().continueWatching(CW_MAX)) {
                        Item it;
                        it.history = *h;
                        cw.items.push_back(it);
                    }
                    rows.insert(rows.begin(), cw);
                    at++;
                } else {
                    rows.erase(rows.begin());
                    at = std::max(0, at - 1);
                }
            }
            head->title()->setText(tr(wanted ? "home.continue_watching" : "nav.home"));
            buildAccordion();
            float y = wanted ? L::ROWS_Y : L::ACC_Y;
            for (Row &r: rows) {
                if (r.kind != Kind::Continue) {
                    r.y = y;
                    y += L::ROW_PITCH;
                    buildRow(r);
                }
            }
            bindImages(true);
            refreshHints();
        }

        void collectFavorites(std::vector<Item> &out) {
            const Session &s = app.session();
            favoritesTotal = 0;
            for (ContentType t: {ContentType::Live, ContentType::Movie, ContentType::Series}) {
                favoritesTotal += app.library().favorites(t).size();
            }
            auto add = [&out](Item::Type type, const std::vector<int> &indices) {
                for (int i: indices) {
                    if ((int) out.size() < FAVORITES_MAX) {
                        Item it;
                        it.type = type;
                        it.index = i;
                        out.push_back(it);
                    }
                }
            };
            if (s.liveLoaded) {
                add(Item::Type::Channel, s.live.favorites(app.library().favorites(ContentType::Live)));
            }
            if (!playlist) {   // only catalogs already in memory: Home never starts a catalog load
                add(Item::Type::Movie, app.vod().movies().favorites(app.library().favorites(ContentType::Movie)));
                add(Item::Type::Series, app.vod().series().favorites(app.library().favorites(ContentType::Series)));
            }
        }

        struct Facts {
            std::string title, note, poster, artKey;   // artKey: ArtBook's key, "" for a channel
            float progress = 0;
            bool live = false;
        };

        Facts factsOf(const Item &it) const {
            Facts f;
            switch (it.type) {
                case Item::Type::Channel: {
                    const LiveChannel &c = app.session().live.channels()[(size_t) it.index];
                    f.title = c.name;
                    f.note = tr("home.kind_live");
                    f.poster = c.icon;
                    f.live = true;
                    return f;
                }
                case Item::Type::Movie: {
                    const Movie &m = app.vod().movies().items()[(size_t) it.index];
                    f.title = m.title;
                    f.note = tr("home.kind_movie") + (m.year > 0 ? DOT + std::to_string(m.year) : "");
                    f.poster = m.icon;
                    f.artKey = ui2::ArtBook::movie(m.streamId);
                    return f;
                }
                case Item::Type::Series: {
                    const Series &s = app.vod().series().items()[(size_t) it.index];
                    f.title = s.title;
                    f.note = tr("home.kind_series") + (s.year > 0 ? DOT + std::to_string(s.year) : "");
                    f.poster = s.cover;
                    f.artKey = ui2::ArtBook::series(s.seriesId);
                    return f;
                }
                case Item::Type::History:
                    break;
            }
            const HistoryEntry &h = it.history;
            f.title = titleOf(h);
            f.poster = h.icon;
            f.live = h.type == ContentType::Live;
            if (f.live) {
                f.note = tr("home.kind_live");
                return f;
            }
            f.artKey = h.type == ContentType::Series ? ui2::ArtBook::series(h.seriesId) : ui2::ArtBook::movie(h.id);
            if (progress::inProgress(h)) {
                f.note = fmt::remaining(h.position, h.duration);
                f.progress = std::max(0.02f, (float) progress::fraction(h.position, h.duration));
            }
            if (f.note.empty()) {
                f.note = h.type == ContentType::Series ? seasonEpisode(h) : tr("home.kind_movie") + (h.watched ? DOT + tr("progress.watched") : "");
            }
            return f;
        }

        std::string artOf(const std::string &key, bool small = false) const { return ui2::artOf(app, key, small); }

        // the open card's second line: the episode, or the film's year and genre when they are known
        std::string secondLine(const HistoryEntry &h) const {
            if (h.type == ContentType::Series) {
                const std::string plain = tr("episode.number", {std::to_string(h.episode)});
                return seasonEpisode(h) + (h.name.empty() || h.name == plain ? "" : DOT + h.name);
            }
            std::string year, genre;
            if (auto info = app.vod().movieInfo(h.id)) {
                year = info->releaseDate.substr(0, 4);
                genre = info->genre;
            }
            if (year.empty()) {
                const Movie *m = app.vod().movies().find(h.id);
                year = m != nullptr && m->year > 0 ? std::to_string(m->year) : "";
            }
            if (year.empty() && genre.empty()) {
                return tr("home.kind_movie");
            }
            return year + (year.empty() || genre.empty() ? "" : DOT) + genre;
        }

        static std::string leftOf(const HistoryEntry &h) {
            return homecards::isUpNext(h) ? tr("home.up_next")
                   : h.duration > 0 ? fmt::remaining(h.position, h.duration) : fmt::clock(h.position);
        }

        // ------------------------------------------------------------------ building
        void buildAccordion() {
            for (Card &c: cards) {
                page->remove(c.root);
                delete c.root;
                page->remove(c.under);
                delete c.under;
            }
            cards.clear();
            if (rows[0].kind != Kind::Continue) {
                return;
            }
            for (const Item &it: rows[0].items) {
                const HistoryEntry &h = it.history;
                Card c;
                const float W = L::ACC_OPEN, H = L::ACC_H, S = L::ACC_SHUT;
                c.root = ui::box(page, FloatRect(0, L::ACC_Y, S, H), theme::none(), 0);
                c.ground = ui::box(c.root, FloatRect(0, 0, S, H), theme::card(), theme::corner());
                c.poster = new ui2::Tile(c.root, FloatRect(0, 0, S, H), theme::BODY);
                c.poster->setDim(true);
                c.small = new ui2::Tile(c.root, FloatRect(24, 24, 240, 360));
                c.picture = ui::box(c.root, FloatRect(0, 0, S, H), theme::untinted(), theme::corner());
                c.picture->setCornerPointCount(4);
                c.shade = ui::fade(c.root, FloatRect(0, SHADE_TOP, W, H - SHADE_TOP), theme::none(), ui::Edge::Bottom);
                c.title = ui2::titleLabel(c.root, ui2::type::CARD, 32, 690, 2);
                c.second = ui::label(c.root, secondLine(h), theme::LABEL, 32, SECOND_Y, ui::Weight::SemiBold, theme::textSecondary());
                c.second->setMaxWidth(690);
                ui2::setTitleText(c.title, titleOf(h));
                c.progress = progress::inProgress(h) && h.duration > 0 ? (float) progress::fraction(h.position, h.duration) : 0;
                if (c.progress > 0) {
                    c.bar = ui2::line(c.root, 0, H - 5, S, 5, true);
                    c.bar->setFraction(c.progress);
                }
                c.ring = new ui2::Ring(c.root);
                c.under = ui::box(page, FloatRect(0, L::ACC_Y + H + 16, W, 70), theme::none(), 0);
                c.play = new ui::Pictogram(ui::Pict::Play, 20, theme::textStrong());
                c.play->setPosition(-c.play->inkLeft(), 6);
                c.under->add(c.play);
                c.action = ui::label(c.under, tr(homecards::isUpNext(h) ? "common.play" : "common.resume"), theme::LABEL, 28, 0,
                                     ui::Weight::SemiBold, theme::textStrong());
                c.left = ui::label(c.under, std::string("\xC2\xB7  ") + leftOf(h), theme::LABEL, 28 + c.action->width() + 12, 0,
                                   ui::Weight::Regular, theme::textSecondary());
                c.name = ui::label(c.under, titleOf(h), theme::LABEL, 0, 0, ui::Weight::SemiBold, theme::textSecondary());
                c.name->setMaxWidth(S);
                c.note = ui::label(c.under, leftOf(h), theme::CAPTION, 0, 32, ui::Weight::Regular, theme::textMuted());
                c.note->setMaxWidth(S);
                cards.push_back(std::move(c));
            }
        }

        void buildRow(Row &r) {
            for (auto *c: r.cards) {
                r.layer->remove(c);
                delete c;
            }
            r.cards.clear();
            if (r.ring == nullptr) {
                r.ring = new ui2::Ring(r.layer);
            }
            r.layer->remove(r.ring);     // above the cards
            r.heading->setPosition(ui2::header::X, r.y);
            for (size_t i = 0; i < r.items.size(); i++) {
                auto *c = new ui2::WideCard(r.layer, ui2::header::X + (float) i * ui2::WideCard::PITCH, r.y + 54);
                const Facts f = factsOf(r.items[i]);
                c->setText(f.title, f.note, f.progress);
                r.cards.push_back(c);
            }
            r.layer->add(r.ring);
            r.empty->setPosition(ui2::header::X, r.y + 60);
            // favorites exist, but only films / series whose section was not opened yet: say why they are missing
            r.empty->setText(!r.items.empty() ? "" : tr(r.kind == Kind::Recent ? "home.recent_empty"
                                                        : favoritesTotal > 0 ? "home.favorites_more" : "home.favorites_empty"));
        }

        // the theme lit by the title in focus (ui2/living.h)
        void lightPage() {
            if (!ui2::Living::litByTitles() || at < 0 || at >= (int) rows.size() || rows[(size_t) at].items.empty()) {
                return;
            }
            const Row &r = rows[(size_t) at];
            const Facts f = factsOf(r.items[(size_t) std::max(0, std::min((int) r.items.size() - 1, r.index))]);
            if (!f.live && !ui2::Living::get().lightOf(app.images().get(ImageKind::Stage, artOf(f.artKey)))
                && !ui2::Living::get().lightOf(app.images().get(ImageKind::Wide, artOf(f.artKey, true)))
                && !ui2::Living::get().lightOf(app.images().get(ImageKind::PosterCard, f.poster))) {
                ui2::Living::get().lightOf(app.images().get(ImageKind::PosterSmall, f.poster));
            }
        }

        // fresh: the cards were just built: what is there already is simply there
        void bindImages(bool fresh = false) {
            imageGen = app.images().generation();
            for (size_t i = 0; i < cards.size(); i++) {
                Card &c = cards[i];
                const Facts f = factsOf(rows[0].items[i]);
                const std::shared_ptr<ImageSet> poster = app.images().get(ImageKind::PosterCard, f.poster);
                c.poster->set(f.title, poster, comingPoster(f.poster));
                c.small->set(f.title, poster);
                const std::string address = artOf(f.artKey);
                const std::shared_ptr<ImageSet> art = app.images().get(ImageKind::Stage, address);
                const bool waits = art == nullptr && c.art == nullptr
                                   && (address.empty() ? asker.coming(f.artKey) : !app.images().failed(ImageKind::Stage, address));
                moved = moved || waits != c.waits;
                c.waits = waits;
                if (art && c.art == nullptr) {      // a card keeps the picture it has
                    c.picture->setTexture(art->at(0).texture.get(), true);
                    c.art = art;
                    if (c.open.value(app.now()) > 0 && !fresh) {
                        c.comes.snap(0);
                        c.comes.go(1, app.now(), 0.32, ui::smoothScrolling());
                    }
                    moved = true;
                }
            }
            for (Row &r: rows) {
                for (size_t i = 0; i < r.cards.size(); i++) {
                    const Facts f = factsOf(r.items[i]);
                    if (f.live) {
                        r.cards[i]->setChannel(f.title, app.images().get(ImageKind::Logo, f.poster));
                    } else {
                        const std::string art = artOf(f.artKey, true);
                        r.cards[i]->setPicture(f.title, app.images().get(ImageKind::Wide, art), app.images().get(ImageKind::PosterSmall, f.poster),
                                               art.empty() ? asker.coming(f.artKey) || comingPoster(f.poster) : !app.images().failed(ImageKind::Wide, art));
                    }
                }
            }
        }

        bool comingPoster(const std::string &address) const {
            return !address.empty() && app.settings().get().loadImages && app.images().get(ImageKind::PosterSmall, address) == nullptr
                   && !app.images().failed(ImageKind::PosterSmall, address) && !app.images().failed(ImageKind::PosterCard, address);
        }

        // the open title first, then what is on screen, the neighbours, and at last every other card of Home: whoever moves
        // finds them there. The next start asks for the same ones while it signs in (home_list.h)
        void requestImages() {
            if (!app.settings().get().loadImages) {
                return;
            }
            std::vector<std::string> unknown, later;    // cards whose picture only the title's details can name
            std::vector<ImageRequest> req, rest;
            for (const Row &r: rows) {
                const bool cw = r.kind == Kind::Continue;
                const int from = cw ? r.first : firstOf(r), to = from + (cw ? L::ACC_VISIBLE + 1 : L::ROW_VISIBLE + 1);
                const int n = (int) r.items.size();
                if (cw && r.index < n) {
                    req.push_back({ImageKind::Stage, artOf(factsOf(r.items[(size_t) r.index]).artKey)});
                }
                for (int i = 0; i < n; i++) {
                    const Facts f = factsOf(r.items[(size_t) i]);
                    const bool seen = i >= from && i < to;
                    const std::string art = f.live || cw ? "" : artOf(f.artKey, true);
                    (seen ? req : rest).push_back(f.live ? ImageRequest{ImageKind::Logo, f.poster} : cw ? ImageRequest{ImageKind::PosterCard, f.poster}
                                                  : art.empty() ? ImageRequest{ImageKind::PosterSmall, f.poster} : ImageRequest{ImageKind::Wide, art});
                    (seen ? unknown : later).push_back(f.artKey);
                }
                // the cards beside the open one are ready before they open, then the farther ones
                for (int d = 1; cw && d < n; d++) {
                    for (int i: {r.index + d, r.index - d}) {
                        if (i >= 0 && i < n) {
                            (d <= 2 ? req : rest).push_back({ImageKind::Stage, artOf(factsOf(r.items[(size_t) i]).artKey)});
                        }
                    }
                }
            }
            unknown.insert(unknown.end(), later.begin(), later.end());
            asker.pictures(unknown);
            req.insert(req.end(), rest.begin(), rest.end());
            app.images().want(req);
            remember(req);
        }

        void remember(const std::vector<ImageRequest> &req) {
            std::vector<ui2::HomeList::Picture> shown;
            for (const ImageRequest &q: req) {
                using Kind = ui2::HomeList::Kind;
                shown.emplace_back(q.kind == ImageKind::Stage ? Kind::Stage : q.kind == ImageKind::PosterCard ? Kind::Card
                                   : q.kind == ImageKind::Wide ? Kind::Wide : q.kind == ImageKind::PosterSmall ? Kind::Small : Kind::Logo, q.url);
            }
            ui2::homeList().set(app.session().profile.id, shown);
        }

        // ------------------------------------------------------------------ layout
        static int firstOf(const Row &r) { return std::max(0, std::min(r.index - 3, (int) r.items.size() - L::ROW_VISIBLE)); }

        // where everything goes; place() draws it for the moment
        void layout(double now, bool animate) {
            animate = animate && ui::smoothScrolling();
            if (rows[0].kind == Kind::Continue) {
                Row &r = rows[0];
                r.first = std::max(0, std::min(r.first, (int) r.items.size() - L::ACC_VISIBLE));
                r.first = r.index < r.first ? r.index : std::max(r.first, r.index - L::ACC_VISIBLE + 1);
                for (int k = 0; k < (int) cards.size(); k++) {
                    Card &c = cards[(size_t) k];
                    c.x.go(ui2::header::X + (float) (k - r.first) * (L::ACC_SHUT + L::ACC_GAP)
                           + (k > r.index ? L::ACC_OPEN - L::ACC_SHUT : 0), now, ui2::PANEL, animate);
                    c.open.go(k == r.index ? 1 : 0, now, ui2::PANEL, animate);
                    ui2::show(c.ring, at == 0 && k == r.index);
                    c.action->setColor(at == 0 ? theme::textStrong() : theme::textSecondary());
                    c.play->setColor(at == 0 ? theme::textStrong() : theme::textSecondary());
                }
                // a film's line names its genre: only its details know it
                const bool film = at == 0 && r.index < (int) r.items.size() && r.items[(size_t) r.index].history.type != ContentType::Series;
                asker.rest(film ? factsOf(r.items[(size_t) r.index]).artKey : "", now);
            }
            const int below = rows[0].kind == Kind::Continue ? at - 1 : at - 2;   // rows above the last one on screen
            lift.go((float) std::max(0, below) * L::ROW_PITCH, now, ui2::PANEL, animate);
            for (size_t ri = 0; ri < rows.size(); ri++) {
                Row &r = rows[ri];
                if (r.kind == Kind::Continue) {
                    continue;
                }
                const bool here = (int) ri == at;
                r.heading->setColor(here ? theme::textStrong() : theme::textSecondary());
                r.roll.go((float) firstOf(r) * ui2::WideCard::PITCH, now, ui2::PANEL, animate);
                for (int i = 0; i < (int) r.cards.size(); i++) {
                    r.cards[(size_t) i]->setFocused(here && i == r.index);
                }
                const bool marked = here && r.index < (int) r.cards.size();
                ui2::show(r.ring, marked);
                if (marked) {
                    if (animate && r.ringAt >= 0) {
                        r.ring->from((float) (r.ringAt - r.index) * ui2::WideCard::PITCH, 0);
                    }
                    r.ring->around(ui2::header::X + (float) r.index * ui2::WideCard::PITCH, r.y + 54, ui2::WideCard::W, ui2::WideCard::H);
                }
                r.ringAt = marked ? r.index : -1;
            }
            place(now);
            moved = true;
        }

        void settle() { layout(app.now(), false); }

        bool moving(double t) const {
            if (!lift.settled(t)) return true;
            for (const Card &c: cards) if (!c.x.settled(t) || !c.open.settled(t) || !c.comes.settled(t)) return true;
            for (const Row &r: rows) if (r.kind != Kind::Continue && !r.roll.settled(t)) return true;
            return false;
        }

        void place(double t) {
            const float y = std::round(lift.value(t));
            page->setPosition(0, -y);
            head->setLift(y);
            for (Card &c: cards) {
                placeCard(c, std::round(c.x.value(t)), c.open.value(t), c.art ? c.comes.value(t) : 0, y);
            }
            for (Row &r: rows) {
                if (r.kind == Kind::Continue) {
                    continue;
                }
                const float roll = std::round(r.roll.value(t));
                r.layer->setPosition(-roll, 0);
                const bool rowSeen = r.y - y < layout::HINTS_RULE_Y;
                ui2::show(r.heading, rowSeen);
                for (size_t i = 0; i < r.cards.size(); i++) {
                    const float x = ui2::header::X + (float) i * ui2::WideCard::PITCH - roll;
                    ui2::show(r.cards[i], rowSeen && x + ui2::WideCard::W > ui2::menu::STRIP_W && x < theme::SCREEN_W);
                }
            }
        }

        void placeCard(Card &c, float x, float o, float in, float lifted) {
            const float w = std::round(L::ACC_SHUT + (L::ACC_OPEN - L::ACC_SHUT) * o), H = L::ACC_H;
            // one that rests left of the page ends under the strip: not drawn
            const bool seen = x < theme::SCREEN_W && x + w > ui2::header::X - 8 && L::ACC_Y + H + 90 > lifted;
            ui2::show(c.root, seen);
            ui2::show(c.under, seen);
            if (!seen) {
                return;
            }
            c.root->setPosition(x, L::ACC_Y);
            c.under->setPosition(x, L::ACC_Y + H + 16);
            const bool art = c.art != nullptr, open = o > 0, plain = !art && !c.waits;      // plain: this title has no landscape picture
            const float text = std::max(0.0f, (o - 0.7f) / 0.3f);   // the words come once there is room for them
            c.ground->setSize(w, H);
            ui2::show(c.ground, open && !(art && o >= 1 && in >= 1));
            ui2::show(c.poster, !(o >= 1));
            c.poster->setOpacity(1 - o);
            ui2::show(c.small, open && plain);
            c.small->setOpacity(o);
            ui2::show(c.picture, open && art);
            if (open && art) {
                // the window of the picture at its full width, as wide as the card is now
                const Vector2i size = c.art->at(0).size;
                fit::Rect src = fit::place(fit::Mode::Cover, (float) size.x, (float) size.y, L::ACC_OPEN, H).src;
                src.w *= w / L::ACC_OPEN;
                c.picture->setTextureRect(ui::texelRect(src));
                c.picture->setSize(w, H);
                c.picture->setFillColor(ui2::faded(theme::untinted(), o * in));
            }
            // the shade under the words comes with the picture, not after it
            const float shade = art ? in * std::max(0.0f, std::min(1.0f, (o - 0.2f) / 0.8f)) : 0;
            ui2::show(c.shade, shade > 0);
            if (shade > 0 && (shade != c.shaded || w != c.shadedW)) {
                c.shaded = shade;
                c.shadedW = w;
                ui::refade(c.shade, FloatRect(0, SHADE_TOP, w, H - SHADE_TOP),
                           theme::withAlpha(theme::background(), (uint8_t) std::lround(230 * shade)), ui::Edge::Bottom);
            }
            const float tx = plain ? 296 : 32;
            ui2::show(c.title, text > 0);
            ui2::show(c.second, text > 0);
            if (text > 0) {
                c.title->setMaxWidth(plain ? 430 : 690);
                c.second->setMaxWidth(plain ? 430 : 690);
                c.title->setPosition(tx, plain ? 56 : SECOND_Y - 10 - c.title->height());
                c.second->setPosition(tx, SECOND_Y);
                c.title->setColor(ui2::faded(theme::textStrong(), text));
                c.second->setColor(ui2::faded(theme::textSecondary(), text));
            }
            if (c.bar) {
                c.bar->setSize(w, 5);
                c.bar->setFraction(c.progress);
            }
            c.ring->around(0, 0, w, H);
            for (C2DObject *l: {(C2DObject *) c.play, (C2DObject *) c.action, (C2DObject *) c.left}) ui2::show(l, o > 0.5f);
            for (C2DObject *l: {(C2DObject *) c.name, (C2DObject *) c.note}) ui2::show(l, o <= 0.5f);
        }

        // ------------------------------------------------------------------ actions
        void activate(Kind kind, const Item &it) {
            switch (it.type) {
                case Item::Type::History:
                    if (kind == Kind::Continue) {
                        resume(it.history);
                    } else {
                        openRecent(it.history);
                    }
                    return;
                case Item::Type::Channel: {
                    // zapping goes through the favorite channels, like in Favorites
                    std::vector<int> list = app.session().live.favorites(app.library().favorites(ContentType::Live));
                    int pos = 0;
                    for (size_t i = 0; i < list.size(); i++) {
                        pos = list[i] == it.index ? (int) i : pos;
                    }
                    app.push(screens::makeLivePlayer(app, list.empty() ? std::vector<int>{it.index} : list, pos, nullptr,
                                                     list.empty() ? livenav::Group()
                                                                  : livenav::Group::of(livenav::Group::Kind::Favorites)));
                    return;
                }
                case Item::Type::Movie:
                    app.push(screens::makeMovieDetail(app, app.vod().movies().items()[(size_t) it.index]));
                    return;
                case Item::Type::Series:
                    app.push(screens::makeSeriesDetail(app, app.vod().series().items()[(size_t) it.index]));
                    return;
            }
        }

        void resume(const HistoryEntry &h) {
            VodItem it;
            it.type = h.type;
            it.id = h.id;
            it.extension = h.extension.empty() ? "mkv" : h.extension;
            it.title = h.name;
            it.image = h.icon;
            it.seriesId = h.seriesId;
            it.seriesName = h.seriesName;
            it.season = h.season;
            it.episode = h.episode;
            it.durationHint = h.duration;
            offline::preferLocal(app.downloads(), it, iptv::libraryIdOf(app.session().profile));   // a downloaded copy plays from the disk
            if (h.type == ContentType::Series) {
                app.push(screens::playSeriesEpisode(app, it, true));
                return;
            }
            app.push(screens::makeVodPlayer(app, {it}, 0, true));
        }

        void removeEntry(Kind kind, const HistoryEntry &h) {
            const bool cw = kind == Kind::Continue;
            if (!(cw ? app.library().dismissFromContinueWatching(h.type, h.id) : app.library().removeFromRecentlyWatched(h))) {
                return;
            }
            app.saveLibrary();
            rebuild();
            settle();
            requestImages();
            redraw();
            app.toast(tr(cw ? "home.cw_removed" : "home.recent_removed"));
        }

        void openRecent(const HistoryEntry &h) {
            if (h.type == ContentType::Live) {
                const auto &channels = app.session().live.channels();
                for (int i = 0; i < (int) channels.size(); i++) {
                    if (channels[(size_t) i].id == h.id) {
                        app.push(screens::makeLivePlayer(app, {i}, 0));
                        return;
                    }
                }
                app.toast(tr("live.channel_gone"), ToastKind::Error);
            } else if (h.type == ContentType::Movie) {
                Movie known;   // the catalog may not be loaded yet: what the history knows is enough
                known.streamId = h.id;
                known.name = known.title = h.name;
                known.icon = h.icon;
                known.extension = h.extension;
                const Movie *m = app.vod().movies().find(h.id);
                app.push(screens::makeMovieDetail(app, m ? *m : known));
            } else {
                Series known;
                known.seriesId = h.seriesId;
                known.name = known.title = h.seriesName;
                known.cover = h.icon;
                const Series *s = app.vod().series().find(h.seriesId);
                app.push(screens::makeSeriesDetail(app, s ? *s : known));
            }
        }

        void refreshHints() {
            const Row &r = rows[(size_t) at];
            const bool some = !r.items.empty(), cw = r.kind == Kind::Continue;
            screens::Hints h;
            if (some) {
                h.push_back({A::Confirm, tr(cw ? "common.resume" : "common.open")});
                if (cw) h.push_back({A::OpenDetails, tr("home.hero_details")});
                if (r.kind != Kind::Favorites) h.push_back({A::Remove, tr("common.remove")});
            }
            h.push_back({A::Tabs, tr("nav.sections")});
            h.push_back({A::Search, tr("home.search")});
            h.push_back({A::Options, ""});   // the settings key stays, as before; it is not shown
            h.push_back({A::Back, tr("common.exit")});
            hints->setHints(h);
        }

        bool playlist = false;
        RectangleShape *page;
        ui2::PageHeader *head = nullptr;
        ui::HintBar *hints;
        std::vector<Row> rows;
        std::vector<Card> cards;
        size_t favoritesTotal = 0;
        int at = 0;                      // the row that has the focus
        ui2::Glide lift;
        ui2::DetailAsker asker{app, true};
        bool moved = false;
        std::string lists;
        unsigned liveGen = 0, vodGen = 0, imageGen = 0, libraryGen = 0;
    };
}

Screen *screens::makeHome(App &app) { return new HomePage(app); }
