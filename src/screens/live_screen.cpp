// Live TV: categories | channels | the focused channel. The channel list dominates: rows are separators on the
// background (only the focused row gets a surface), the categories stay quiet, the channel card is compact.
// Geometry: ui2/geometry.h. No programme guide here: the player's guide panel
// asks the source for one channel at a time (iptv/epg.h, docs/v7-live-navigation.md).
//
// Lists are virtualized (ui::ListView: only the rows on screen exist and are re-bound when scrolling).
// Channel logos come from ImageLoader: the selected channel, the visible rows and - once scrolling pauses
// - a small window above/below are requested; rows show the initials until a logo is ready.
//
// Playlist (M3U) sources use the same browser: Favorites, All Channels, then the playlist's groups in playlist
// order (Uncategorized last). A refreshed playlist replaces the catalog (Session::liveGeneration): the screen rebuilds
// from channel / category ids, never from old indices.
//
// OPTIONS: Add to My Playlist (the focused channel; not for portal channels, whose addresses expire), My Playlists,
// and for playlist sources Refresh Playlist / Playlist Info.

#include <unordered_map>

#include "common.h"
#include "../core/format.h"
#include "../iptv/m3u.h"
#include "../iptv/xtream.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../ui2/channel_guide.h"

using namespace c2d;
using namespace iptv;

namespace {

    const int FAVORITES_ROW = 0;
    const int ALL_ROW = 1;
    const int FIRST_CATEGORY_ROW = 2;

    const int PREFETCH_ROWS = 8;         // above and below the visible rows, once scrolling pauses
    const double PREFETCH_PAUSE = 0.30;  // seconds without movement before prefetching

    class LiveScreen : public Screen {
    public:
        LiveScreen(App &a, bool startOnFavorites) : Screen(a), categoriesAdapter(this), channelsAdapter(this) {
            ui::background(this);
            playlist = app.session().profile.isPlaylist();
            screens::header(this, tr("home.live_tv"), "", screens::Section::Live);
            context = new screens::HeaderContext(this);
            notice = screens::headerStatus(this);
            generation = app.session().liveGeneration;
            updateNotice();
            build(startOnFavorites);
        }

        const char *name() const override { return "live"; }

        int topSection() const override { return (int) screens::Section::Live; }   // §15: L1 / R1 switch sections here
        bool atLeftEdge() const override { return focus == 0; }

        void onPause() override {
            app.images().want(std::vector<std::string>());   // no logo downloads competing with the stream
        }

        void onResume() override {
            if (app.session().liveGeneration != generation) {
                listReplaced();   // refreshed while another screen was on top
            }
            // favorites may have changed in the player or in search
            categoryList->reload();
            if (categoryList->selected() == FAVORITES_ROW) {
                selectCategory(FAVORITES_ROW, true);
            }
            // back from the player: focus the channel that was playing last (after zapping)
            if (!returnStreamId.empty()) {
                const auto &channels = app.session().live.channels();
                for (size_t i = 0; i < visible.size(); i++) {
                    if (channels[(size_t) visible[i]].id == returnStreamId) {
                        channelList->setSelected((int) i);
                        setFocus(1);
                        break;
                    }
                }
                returnStreamId.clear();
            }
            channelList->reload();
            refreshDetails();
            requestLogos(true);
        }

        void tick(double now) override {
            if (app.session().liveGeneration != generation) {
                listReplaced();
                redraw();
            }
            unsigned gen = app.images().generation();
            if (gen != logoGeneration) {
                logoGeneration = gen;
                channelList->reload();   // re-bind the visible rows: cheap, no objects are created
                refreshDetails();
                redraw();
            }
            const LiveChannel *c = selectedChannel();
            if (c != nullptr && now - lastMoveAt >= GUIDE_REST && (guideFor != c->id || now >= guideAgain)) {
                guideFor = c->id;
                guideAgain = now + 1;     // busy, or its programme ended: the cache knows when an answer is due
                ui2::askGuide(app, *c);
            }
            if (guidePane->tick(now)) {
                channelList->reload();    // the row names the programme too
                redraw();
            }
            if (prefetchPending && now - lastMoveAt >= PREFETCH_PAUSE) {
                prefetchPending = false;
                requestLogos(true);
            }
        }

        void handleInput(const InputEvent &e) override {
            ui::ListView *list = focus == 0 ? categoryList : channelList;
            int before = list->selected();
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    break;
                case PadButton::Down:
                    list->moveSelection(1);
                    break;
                case PadButton::L2:
                case PadButton::R2: {
                    // NEXT2 §5: the previous / next category whatever has the focus (L1 / R1 are the navigation's)
                    const int at = categoryList->selected();
                    categoryList->moveSelection(e.button == PadButton::L2 ? -1 : 1);
                    if (categoryList->selected() == at) {
                        return;   // the first / last category
                    }
                    selectCategory(categoryList->selected());
                    refreshDetails();
                    moved(e.repeat);
                    return;
                }
                case PadButton::Left:
                    if (focus == 1 && !e.repeat) {
                        setFocus(0);
                    }
                    return;
                case PadButton::Right:
                    if (focus == 0 && !visible.empty() && !e.repeat) {
                        setFocus(1);
                    }
                    return;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    if (focus == 0) {
                        if (!visible.empty()) {
                            setFocus(1);
                        }
                    } else if (!visible.empty()) {
                        play(channelList->selected());
                    }
                    return;
                case PadButton::Square:
                    if (!e.repeat && focus == 1 && !visible.empty()) {
                        toggleFavorite();
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        app.push(screens::makeSearch(app));
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        optionsMenu();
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
            if (list->selected() == before) {
                return;   // at the end of the list
            }
            if (focus == 0) {
                selectCategory(categoryList->selected());
            }
            refreshDetails();
            moved(e.repeat);
        }

    private:
        static constexpr double GUIDE_REST = 0.5;   // s on a channel before its guide is asked for

        void build(bool startOnFavorites) {
            namespace N = ui2::live;
            const float x = ui2::header::X;
            categoryList = new ui::ListView(FloatRect(x, N::Y, N::GROUPS_W + N::GUTTER, N::H - N::GROUP_GAP), N::GROUP_ROW, N::GROUP_GAP, &categoriesAdapter);
            add(categoryList);
            channelList = new ui::ListView(FloatRect(N::LIST_X, N::Y, N::LIST_W + N::GUTTER, N::H - N::ROW_GAP), N::ROW, N::ROW_GAP, &channelsAdapter);
            add(channelList);
            empty = ui::label(this, "", theme::BODY, N::LIST_X + 32, 300, ui::Weight::Regular, theme::textSecondary());
            empty->setMaxWidth(N::LIST_W - 40);
            empty->setMaxLines(4);
            guidePane = new ui2::ChannelPane(this, app);
            hints = screens::hintBar(this, {});
            categoryList->setSelected(startOnFavorites ? FAVORITES_ROW : ALL_ROW);
            selectCategory(categoryList->selected());
            setFocus(!visible.empty() ? 1 : 0);
        }
        // ------------------------------------------------------------------ adapters
        struct CategoriesAdapter : ui::ListView::Adapter {
            explicit CategoriesAdapter(LiveScreen *s) : screen(s) {}

            int count() override {
                return FIRST_CATEGORY_ROW + (int) screen->app.session().live.categories().size();
            }

            C2DObject *createRow(float w, float h) override {
                Row r;
                r.bg = new ui::RowFrame(w, h);
                r.name = ui::label(r.bg, "", theme::BODY, 32, ui::Label::centerOffset(theme::BODY, h));
                r.count = ui::label(r.bg, "", theme::CAPTION, 0, ui::Label::centerOffset(theme::CAPTION, h),
                                    ui::Weight::Regular, theme::textMuted());
                r.count->setAlign(ui::Align::Right, w - 14);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int index, bool selected, bool focused) override {
                const LiveCatalog &live = screen->app.session().live;
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    std::string name;
                    int n;
                    if (index == FAVORITES_ROW) {
                        name = tr("home.favorites");
                        n = (int) live.favorites(screen->app.library().favorites(ContentType::Live)).size();
                    } else if (index == ALL_ROW) {
                        name = tr("live.all_channels");
                        n = (int) live.providerCount();   // the source's channels (not the user groups' extras)
                    } else {
                        const Category &c = live.categories()[(size_t) (index - FIRST_CATEGORY_ROW)];
                        name = live.categoryName(c.id);   // Uncategorized in the current UI language
                        n = live.countInCategory(c.id);
                    }
                    r.count->setText(std::to_string(n));
                    r.name->setMaxWidth(r.bg->getSize().x - 32.0f - r.count->width() - 20);
                    r.name->setText(name);
                    // the open category keeps its accent edge while the channel list has focus; the others step
                    // back then
                    bool railFocused = screen->focus == 0;
                    r.bg->setState(focused);
                    r.name->setWeight(selected ? ui::Weight::SemiBold : ui::Weight::Regular);
                    if (index == ALL_ROW) {
                        ui2::orShorter(r.name, r.bg->getSize().x - 32 - r.count->width() - 20, selected, tr("ui2.live.all"));
                    }
                    r.name->setColor(focused ? theme::textStrong() : selected ? theme::textPrimary()
                                     : railFocused ? theme::textSecondary() : theme::textMuted());
                    r.count->setColor(focused ? theme::textSecondary() : theme::textMuted());
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::Label *name;
                ui::Label *count;
            };
            LiveScreen *screen;
            std::vector<Row> rows;
        };

        struct ChannelsAdapter : ui::ListView::Adapter {
            explicit ChannelsAdapter(LiveScreen *s) : screen(s) {}

            int count() override { return (int) screen->visible.size(); }

            C2DObject *createRow(float w, float h) override {
                Row r;
                r.bg = new ui::RowFrame(w, h);
                r.num = ui::label(r.bg, "", theme::CAPTION, 36, ui::Label::centerOffset(theme::CAPTION, h), ui::Weight::Regular, theme::textMuted());
                r.logo = new ui::LogoView(FloatRect(96, std::round((h - 56) / 2), 96, 56), 24, 6, 1.25f);
                r.bg->add(r.logo);
                r.name = ui::label(r.bg, "", theme::BODY, 212, ui::Label::centerOffset(theme::BODY, h));
                r.name->setMaxWidth(w - 212 - 54);
                r.now = ui::label(r.bg, "", theme::LABEL, 212, 46, ui::Weight::Regular, theme::textSecondary());
                r.now->setMaxWidth(w - 212 - 54);
                r.star = new ui::Pictogram(ui::Pict::StarFilled, 22, theme::accentText());
                r.star->setPosition(w - 22 - 22, std::round((h - 22) / 2));
                r.bg->add(r.star);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int index, bool selected, bool focused) override {
                const LiveCatalog &live = screen->app.session().live;
                const LiveChannel &c = live.channels()[(size_t) screen->visible[(size_t) index]];
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    std::shared_ptr<ImageSet> img = screen->app.images().get(c.icon);
                    r.logo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
                    r.num->setText(c.num > 0 ? std::to_string(c.num) : "");
                    ui2::logoGround(r.logo, img);
                    const std::string on = ui2::onAir(screen->app, c);
                    r.now->setText(on);
                    r.name->setPosition(212, on.empty() ? ui::Label::centerOffset(theme::BODY, ui2::live::ROW) : 9);
                    r.name->setText(c.name);
                    r.name->setWeight(focused ? ui::Weight::SemiBold : ui::Weight::Regular);
                    r.name->setColor(focused ? theme::textStrong() : theme::textPrimary());
                    r.num->setColor(focused ? theme::textPrimary() : theme::textMuted());
                    ui2::show(r.star, screen->app.library().isFavorite(ContentType::Live, c.id));
                    r.bg->setState(focused);
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::Label *num;
                ui::LogoView *logo;
                ui::Label *name;
                ui::Label *now = nullptr;
                ui::Pictogram *star = nullptr;
            };
            LiveScreen *screen;
            std::vector<Row> rows;
        };

        // ------------------------------------------------------------------ details panel

        void onInputDeviceChanged() override {
            if (!empty->getText().empty() && categoryList->selected() == FAVORITES_ROW && app.session().liveLoaded) {
                empty->setText(tr("live.no_favorites", {screens::keyName(A::Favorite)}));
            }
        }

        void refreshDetails() {
            const LiveChannel *c = selectedChannel();
            focusedId = c ? c->id : std::string();
            guidePane->set(c, c ? categoryName(c->categoryId) : "");
        }

        // ------------------------------------------------------------------ behaviour
        std::string categoryName(const std::string &id) const {
            return app.session().live.categoryName(id);
        }

        // ------------------------------------------------------------------ playlist sources
        void updateNotice() {
            const Session &s = app.session();
            notice->setText(playlist && s.playlistRefreshing ? tr("m3u.refreshing") : s.liveNotice);
            notice->setColor(theme::textSecondary());
        }

        void optionsMenu() {
            std::vector<std::string> names;
            std::vector<std::function<void()>> acts;
            const LiveChannel *c = focus == 1 ? selectedChannel() : nullptr;
            if (c != nullptr && !app.session().profile.isStalker()) {
                LiveChannel copy = *c;
                names.push_back(tr("playlists.add_to"));
                acts.push_back([this, copy] { addToPlaylist(copy); });
            }
            names.push_back(tr("playlists.title"));
            acts.push_back([this] { app.push(screens::makeMyPlaylists(app)); });
            if (playlist) {
                names.push_back(tr("m3u.refresh"));
                acts.push_back([this] {
                    app.refreshPlaylist(true);
                    updateNotice();
                });
                names.push_back(tr("m3u.info"));
                acts.push_back([this] { app.push(screens::makePlaylistInfo(app)); });
            }
            app.push(screens::makeMenu(app, tr(playlist ? "m3u.options" : "live.options"), names, -1,
                                       whileAlive([acts](int choice) {
                                           if (choice >= 0 && choice < (int) acts.size()) {
                                               acts[(size_t) choice]();
                                           }
                                       })));
        }

        // the channel as a playlist entry: its own address (a playlist's) or the provider's live address (Xtream)
        void addToPlaylist(const LiveChannel &c) {
            const Session &s = app.session();
            userpl::Entry e;
            e.name = c.name;
            e.logo = c.icon;
            bool own = !s.live.isUserGroup(c.categoryId);   // the source's channel (not a user playlist's extra)
            e.group = c.categoryId == UNCATEGORIZED_ID || !own ? "" : s.live.categoryName(c.categoryId);
            e.tvgId = m3u::usableTvgId(c.epgId) ? c.epgId : "";
            if (own) {
                // in this source's Live TV the entry is this very channel (app/user_groups.h): nothing copied
                e.sourceId = s.profile.id;
                e.channelId = c.id;
            }
            if (c.isPlaylist()) {
                e.url = c.url;
                e.userAgent = c.userAgent.empty() ? s.profile.userAgent : c.userAgent;
            } else {
                e.url = xtream::liveUrl(s.profile, c.id, s.learnedLiveFormat == "m3u8" ? "m3u8" : "ts");
            }
            if (!userpl::validUrl(e.url)) {
                app.toast(tr("playlists.invalid_url"), ToastKind::Error);
                return;
            }
            screens::addToMyPlaylist(app, e);
        }

        // the catalog was replaced (playlist refresh): every index this screen holds is stale. Rebuild from the
        // open category's id and the focused channel's id.
        void listReplaced() {
            generation = app.session().liveGeneration;
            std::string categoryId = openCategoryId;
            std::string keep = focusedId;
            visible.clear();                 // never read through an old index again
            lastInCategory.clear();
            categoryList->reload();
            int row = currentCategoryRow < FIRST_CATEGORY_ROW ? std::max(currentCategoryRow, 0) : ALL_ROW;
            const auto &cats = app.session().live.categories();
            for (size_t i = 0; i < cats.size() && !categoryId.empty(); i++) {
                if (cats[i].id == categoryId) {
                    row = FIRST_CATEGORY_ROW + (int) i;
                }
            }
            categoryList->setSelected(row);
            currentCategoryRow = -1;
            lastInCategory[row] = keep;
            selectCategory(row);
            channelList->reload();
            updateNotice();
            requestLogos(true);
        }

        std::string selectedStreamId() const {
            const LiveChannel *c = selectedChannel();
            return c ? c->id : std::string();
        }

        void selectCategory(int row, bool force = false) {
            if (row == currentCategoryRow && !force) {
                return;
            }
            // remember where we were in the category we leave
            if (currentCategoryRow >= 0 && !visible.empty()) {
                lastInCategory[currentCategoryRow] = selectedStreamId();
            }
            std::string keep = force ? selectedStreamId() : lastInCategory[row];
            currentCategoryRow = row;
            const LiveCatalog &live = app.session().live;
            std::string caption;
            if (row == FAVORITES_ROW) {
                visible = live.favorites(app.library().favorites(ContentType::Live));
                caption = tr("live.favorites_caption");
            } else if (row == ALL_ROW) {
                visible.resize(live.providerCount());
                for (size_t i = 0; i < visible.size(); i++) {
                    visible[i] = (int) i;
                }
                caption = tr("live.all_caption");
            } else {
                const Category &cat = live.categories()[(size_t) (row - FIRST_CATEGORY_ROW)];
                visible = live.inCategory(cat.id);
                caption = live.categoryName(cat.id);
            }
            openCategoryId = row >= FIRST_CATEGORY_ROW ? live.categories()[(size_t) (row - FIRST_CATEGORY_ROW)].id
                                                       : std::string();
            // the open category and its size on the header line
            int index = 0;
            if (!keep.empty()) {
                for (size_t i = 0; i < visible.size(); i++) {
                    if (live.channels()[(size_t) visible[i]].id == keep) {
                        index = (int) i;
                        break;
                    }
                }
            }
            channelList->setSelected(index);
            if (!app.session().liveLoaded) {
                empty->setText(tr("live.list_failed"));
            } else if (visible.empty()) {
                empty->setText(row == FAVORITES_ROW ? tr("live.no_favorites", {screens::keyName(A::Favorite)})
                                                    : tr("live.empty_category"));
            } else {
                empty->setText("");
            }
            if (visible.empty() && focus == 1) {
                setFocus(0);
            }
            refreshDetails();
        }

        void setFocus(int f) {
            focus = f;
            categoryList->setFocused(focus == 0);
            channelList->setFocused(focus == 1);
            screens::Hints h;
            if (focus == 0) {
                h = {{A::Confirm, tr("common.open")}, {A::Page, tr("live.category")}, {A::Tabs, tr("nav.sections")},
                     {A::Search, tr("home.search")}};
            } else {
                h = {{A::Confirm, tr("live.watch")}, {A::Favorite, tr("common.favorite")}, {A::Page, tr("live.category")},
                     {A::Tabs, tr("nav.sections")}, {A::Search, tr("home.search")}};
            }
            h.push_back({A::Options, tr(playlist ? "m3u.options" : "live.options")});
            h.push_back({A::Back, tr(focus == 0 ? "common.back" : "live.categories")});
            hints->setHints(h);
            refreshDetails();
        }

        const LiveChannel *selectedChannel() const {
            if (visible.empty()) {
                return nullptr;
            }
            int i = std::min(std::max(channelList->selected(), 0), (int) visible.size() - 1);
            return &app.session().live.channels()[(size_t) visible[(size_t) i]];
        }

        // the selection moved: logos for what is on screen now; the prefetch window once it settles
        void moved(bool repeating) {
            lastMoveAt = app.now();
            prefetchPending = true;
            requestLogos(!repeating);
        }

        void requestLogos(bool prefetch) {
            prefetch = prefetch && connection::rulesOf(app.settings().get().connection).nearRows;
            std::vector<std::string> urls;
            if (app.settings().get().loadImages && !visible.empty()) {
                const auto &channels = app.session().live.channels();
                int n = (int) visible.size();
                auto add = [&](int i) {
                    if (i >= 0 && i < n) {
                        urls.push_back(channels[(size_t) visible[(size_t) i]].icon);
                    }
                };
                add(channelList->selected());
                int first = channelList->firstVisible();
                int last = first + channelList->visibleCount() - 1;
                for (int i = first; i <= last; i++) {
                    add(i);
                }
                for (int d = 1; prefetch && d <= PREFETCH_ROWS; d++) {
                    add(last + d);
                    add(first - d);
                }
            }
            app.images().want(urls);
        }

        void toggleFavorite() {
            const LiveChannel *c = selectedChannel();
            bool on = app.library().toggleFavorite(ContentType::Live, c->id);
            app.saveLibrary();
            app.toast(tr(on ? "favorites.added" : "favorites.removed"), on ? ToastKind::Success : ToastKind::Info);
            if (currentCategoryRow == FAVORITES_ROW) {
                selectCategory(FAVORITES_ROW, true);
            } else {
                channelList->reload();
            }
            categoryList->reload();
            refreshDetails();
        }

        void play(int index) {
            std::weak_ptr<bool> alive = aliveToken;
            // the in-player channel list opens on the list shown here
            livenav::Group group = currentCategoryRow == FAVORITES_ROW ? livenav::Group::of(livenav::Group::Kind::Favorites)
                                   : currentCategoryRow == ALL_ROW ? livenav::Group::of(livenav::Group::Kind::All)
                                   : livenav::Group::of(livenav::Group::Kind::Category, openCategoryId);
            app.push(screens::makeLivePlayer(app, visible, index, [this, alive](const std::string &streamId) {
                if (alive.lock()) {
                    returnStreamId = streamId;
                }
            }, group));
        }

        CategoriesAdapter categoriesAdapter;
        ChannelsAdapter channelsAdapter;
        ui::ListView *categoryList;
        ui::ListView *channelList;
        screens::HeaderContext *context;
        ui::Label *empty;
        ui2::ChannelPane *guidePane = nullptr;
        std::string guideFor;                    // the channel whose guide was asked for last
        double guideAgain = 0;
        ui::HintBar *hints;
        std::vector<int> visible;
        std::unordered_map<int, std::string> lastInCategory;   // category row -> last selected stream id
        std::shared_ptr<bool> aliveToken = std::make_shared<bool>(true);
        int currentCategoryRow = -1;
        int focus = 0;
        std::string returnStreamId;
        std::string focusedId;        // the selected channel (survives a catalog replacement)
        std::string openCategoryId;   // "" for Favorites / All Channels
        ui::Label *notice = nullptr;
        bool playlist = false;
        unsigned generation = 0;
        unsigned logoGeneration = 0;
        double lastMoveAt = 0;
        bool prefetchPending = true;
    };
}

namespace screens {
    Screen *makeLive(App &app, bool startOnFavorites) {
        return new LiveScreen(app, startOnFavorites);
    }
}
