// Movie and Series detail screens: the plain page, the text on the left, the sharp framed poster at the right safe edge with a very faint light (no backdrop
// layer: v7-ux-14 - on the TV any tint around the poster read as fog), and the text column next to it.
// Geometry: ui2/geometry.h.
//
// Both open at once with what the catalog already has (title, year, rating, poster; for series also plot,
// cast, genre) and request their detail response lazily (get_vod_info / get_series_info). The large poster
// is loaded as its own image kind; the grid poster (usually cached already) is shown until it arrives.
//
// Downloads: Movie details offer Download (then "Download 42%" with its actions, then Delete download once it
// is complete); Play / Resume use the downloaded file when there is one. Episode rows show their download
// state; Square downloads the focused episode, OPTIONS opens its actions (incl. downloading the whole season
// after a confirmation).

#include <set>
#include <cctype>

#include "../downloads/season_plan.h"
#include "common.h"
#include "../app/offline.h"
#include "../app/series_plan.h"
#include "../core/format.h"
#include "../platform/log.h"
#include "../ui2/ui2.h"
#include "../ui2/episode_strip.h"
#include "../ui2/title_art.h"

using namespace c2d;
using namespace iptv;
using screens::VodItem;

namespace {

    std::string join(const std::vector<std::string> &parts) {
        std::string out;
        for (const auto &p: parts) {
            if (!p.empty()) {
                out += (out.empty() ? "" : "  \xC2\xB7  ") + p;
            }
        }
        return out;
    }

    // the movie page's technical columns (design-references/movie-details.webp): "H.264 · 1080p", "AC-3 · Stereo",
    // "MKV" - only what the provider sent
    struct MediaParts {
        std::string video, audio, container;
    };

    MediaParts mediaParts(const MediaSummary &m, const std::string &extension) {
        MediaParts p;
        std::string video = m.videoCodec == "h264" ? "H.264" : m.videoCodec == "hevc" ? "HEVC" : m.videoCodec;
        for (auto &c: video) {
            c = (char) toupper((unsigned char) c);
        }
        std::string res = fmt::resolution(m.width, m.height);
        p.video = video.empty() ? res : res.empty() ? video : video + " \xC2\xB7 " + res;
        p.audio = m.audioCodec.empty() ? "" : tracks::codecName(m.audioCodec);
        if (!p.audio.empty() && m.audioChannels > 0) {
            p.audio += " \xC2\xB7 " + tracks::channelsName(m.audioChannels);
        }
        p.container = extension;
        for (auto &c: p.container) {
            c = (char) toupper((unsigned char) c);
        }
        return p;
    }

    // short state of a download for buttons and rows: "Download 42%", "Queued", "Paused" ...
    std::string downloadLabel(const dl::Item &d, const dl::LiveProgress &live) {
        switch (d.state) {
            case dl::State::Downloading: {
                int64_t bytes = d.key == live.key ? live.bytes : d.downloadedBytes;
                int64_t total = d.key == live.key ? live.total : d.expectedBytes;
                int pct = dl::percent(bytes, total);
                return pct >= 0 ? tr("download.button_pct", {std::to_string(pct)}) : tr("download.state.downloading");
            }
            case dl::State::Queued:
                return tr("download.state.queued");
            case dl::State::Paused:
                return tr("download.state.paused");
            case dl::State::WaitingForNetwork:
                return tr("download.state.waiting");
            case dl::State::Failed:
                return tr("download.state.failed");
            default:
                return tr("download.state.completed");
        }
    }

    // toast for an enqueue result
    void announceEnqueue(App &app, dl::DownloadManager::Enqueue r) {
        switch (r) {
            case dl::DownloadManager::Enqueue::Added:
                app.toast(tr(app.downloads().playbackActive() ? "download.queued_playback" : "download.queued"),
                          ToastKind::Success);
                break;
            case dl::DownloadManager::Enqueue::Resumed:
                app.toast(tr("download.resumed"), ToastKind::Success);
                break;
            case dl::DownloadManager::Enqueue::Exists:
                app.toast(tr("download.exists"));
                break;
            case dl::DownloadManager::Enqueue::Completed:
                app.toast(tr("download.already"));
                break;
            case dl::DownloadManager::Enqueue::NoProfile:
                app.toast(tr("download.problem.profile_missing"), ToastKind::Error);
                break;
            case dl::DownloadManager::Enqueue::NoSpace:
                app.toast(tr("download.problem.no_space"), ToastKind::Error);
                break;
        }
    }

    // a torrent only once the viewer accepted the peer-to-peer notice; a direct link at once
    void queueDownload(App &app, const dl::Item &d) {
        App *a = &app;
        const auto go = [a, d] { announceEnqueue(*a, a->downloads().enqueue(d)); };
        if (d.isTorrent()) {
            screens::withTorrentConsent(app, go);
        } else {
            go();
        }
    }

    // ------------------------------------------------------------------ movie


    class MovieDetailScreen : public Screen {
    public:
        MovieDetailScreen(App &a, Movie m) : Screen(a), movie(std::move(m)) {
            ui::background(this);
            build();
            app.vod().requestMovieInfo(app.session().profile, movie.streamId);
            if (app.session().profile.isAddon()) {
                askSources();
            }
            refresh();
        }

        ~MovieDetailScreen() override {
            sourcesToken.cancel();
        }

        const char *name() const override { return "movie-detail"; }

        void onEnter() override {
            requestImages();
        }

        void onResume() override {
            requestImages();
            if (backFromPlayback) {
                backFromPlayback = false;
                focus = 0;   // the primary action (Resume / Play again), where the user started
            }
            refresh();
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        void tick(double now) override {
            bool downloads = app.downloads().generation() != downloadsGen && now - lastDownloadRefresh >= 0.25;
            if (downloads || app.vod().generation() != vodGen || app.images().generation() != imageGen
                || app.library().generation() != libraryGen) {
                lastDownloadRefresh = now;
                refresh();
                redraw();
            }
            if (scene->tick(now)) {
                redraw();
            }
        }
        bool animating() const override { return scene->moving(app.now()); }

        void handleInput(const InputEvent &e) override {
            if (e.repeat && e.button != PadButton::Left && e.button != PadButton::Right) {
                return;
            }
            switch (e.button) {
                case PadButton::Left:
                    if (focus > 0) {
                        focus--;
                    }
                    break;
                case PadButton::Right:
                    if (focus + 1 < buttonCount) {
                        focus++;
                    }
                    break;
                case PadButton::Cross:
                    activate(actions[focus]);
                    return;
                case PadButton::Options:
                case PadButton::Triangle:
                    if (hasDownload) {
                        activate(Action::DownloadActions);
                    }
                    return;
                case PadButton::Square:
                    activate(Action::Favorite);
                    return;
                case PadButton::Circle:
                    app.pop();
                    return;
                default:
                    return;
            }
            refreshButtons();
        }

    private:
        enum class Action {
            Resume,
            Play,
            StartOver,
            Favorite,
            ResetProgress,
            Download,
            DownloadActions,
            DeleteDownload,
            Sources
        };

        static const int BUTTONS = 5;   // play / resume, start over, sources, download, favorite

        void build() {
            namespace T = ui2::title;
            scene = new ui2::Scene(this, FloatRect(T::ART_X, 0, T::ART_W, T::ART_H), FloatRect(T::POSTER_X, T::POSTER_Y, T::POSTER_W, T::POSTER_H));
            new ui2::PageHeader(this, "", screens::Section::None);
            title = ui2::titleLabel(this, ui2::type::PAGE, T::X, T::TITLE_W, 2);
            ui2::setTitleText(title, movie.title);
            meta = ui::label(this, "", theme::BODY, T::X, 0, ui::Weight::SemiBold, theme::textSecondary());
            meta->setMaxWidth(T::TITLE_W);
            plot = ui::label(this, "", theme::BODY, T::X, 0, ui::Weight::Regular, theme::textPrimary());
            plot->setMaxWidth(T::TEXT_W);
            plot->setMaxLines(3);
            for (ui::Label **l: {&genre, &credits}) {   // director, cast
                *l = ui::label(this, "", theme::LABEL, T::X, 0, ui::Weight::Regular, theme::textMuted());
                (*l)->setMaxWidth(T::TEXT_W);
            }
            progressText = ui::label(this, "", theme::LABEL, T::X, 0, ui::Weight::Regular, theme::textSecondary());
            bar = ui2::line(this, T::X, T::FILM_PROGRESS_Y, T::PROGRESS_W);
            for (int i = 0; i < BUTTONS; i++) {
                buttons[i] = new ui::Button("", FloatRect(T::X, T::FILM_BUTTONS_Y, layout::buttons::MIN_W, T::BUTTON_H));
                add(buttons[i]);
            }
            tech = ui::label(this, "", theme::LABEL, T::X, T::FILM_LINE_Y, ui::Weight::Regular, theme::textMuted());
            tech->setMaxWidth(1100);
            if (app.session().profile.isAddon()) {
                sourcesText = tech;
            }
            screens::hintBar(this, {{A::Confirm, tr("common.select")}, {A::Favorite, tr("common.favorite")},
                                    {A::Back, tr("common.back")}});
        }

        // the texts; what the buttons do and offer is refresh()'s
        void refreshTexts() {
            namespace T = ui2::title;
            std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(movie.streamId);
            const std::string error = app.vod().detailError("m" + movie.streamId), key = ui2::ArtBook::movie(movie.streamId);
            ui2::showScene(scene, app.images(), key, movie.title, ui2::artOf(app, key), movie.icon, ImageKind::PosterLarge,
                           info != nullptr || !error.empty(), app.now());
            const std::string year = movie.year > 0 ? std::to_string(movie.year) : info ? info->releaseDate.substr(0, 4) : "";
            meta->setText(join({year, info ? info->genre : "",
                                fmt::duration(info ? info->durationSeconds : 0),
                                fmt::rating(info && info->rating > 0 ? info->rating : movie.rating)}));
            plot->setText(info ? info->plot : error.empty() ? tr("detail.loading") : tr("detail.movie_unavailable", {error}));
            plot->setColor(info ? theme::textPrimary() : theme::textMuted());
            genre->setText(info && !info->director.empty() ? tr("detail.director", {info->director}) : "");
            credits->setText(info && !info->cast.empty() ? tr("detail.cast", {info->cast}) : "");
            const bool people = !genre->getText().empty() || !credits->getText().empty();
            const float bottom = people ? T::FILM_BOTTOM : T::FILM_BOTTOM_PLAIN;
            title->setPosition(T::X, bottom - title->height());
            meta->setPosition(T::X, bottom + 20);
            plot->setPosition(T::X, bottom + 70);
            genre->setPosition(T::X, bottom + 206);
            credits->setPosition(T::X, bottom + (genre->getText().empty() ? 206 : 242));

            const HistoryEntry *p = app.library().progressOf(ContentType::Movie, movie.streamId);
            const bool resumable = p && progress::inProgress(*p);
            ui2::show(bar, resumable);
            if (resumable) {
                bar->setFraction((float) progress::fraction(p->position, p->duration));
            }
            progressText->setText(resumable ? fmt::remaining(p->position, p->duration)
                                            : p && p->watched ? "\xE2\x9C\x93  " + tr("progress.watched") : "");
            progressText->setPosition(resumable ? T::X + T::PROGRESS_W + 20 : T::X, T::FILM_PROGRESS_Y + 2 - 14 - (resumable ? 0 : 6));
            if (sourcesText != nullptr) {
                sourcesText->setText(screens::sourcesSummary(app, sources, runtimeSeconds()));
                sourcesText->setColor(sources.done && sources.options.empty() ? theme::warning() : theme::textMuted());
            } else if (info) {
                MediaParts mp = mediaParts(info->media, movie.extension);   // only what the provider sent
                tech->setText(join({mp.video, mp.audio, mp.container}));
            }
            buttonsY = T::FILM_BUTTONS_Y;
        }

        void askSources() {
            std::weak_ptr<bool> w = token;
            sourcesToken = app.sources().addons().streams(app.session().profile, false, movie.streamId,
                                                          [this, w](const StremioService::StreamsUpdate &u) {
                if (!w.lock()) {
                    return;
                }
                sources = u;
                sourceFeed->publish(u);
                refresh();
                redraw();
            });
        }

        // a stream picked in the Sources menu ("" = Automatic) plays from the saved position, if any
        double runtimeSeconds() const {
            auto info = app.vod().movieInfo(movie.streamId);
            return info ? info->durationSeconds : 0;
        }

        void playPicked(const std::string &key) {
            VodItem it = item();
            it.pickedStream = key;
            const HistoryEntry *p = app.library().progressOf(ContentType::Movie, movie.streamId);
            backFromPlayback = true;
            app.push(screens::makeVodPlayer(app, {it}, 0, p && progress::inProgress(*p)));
        }

        void requestImages() {
            if (app.settings().get().loadImages) {
                const std::string art = ui2::artOf(app, ui2::ArtBook::movie(movie.streamId));
                app.images().want(std::vector<ImageRequest>{art.empty() ? ImageRequest{ImageKind::PosterLarge, movie.icon}
                                                                        : ImageRequest{ImageKind::Backdrop, art}});
            }
        }

        VodItem item() const {
            VodItem it;
            it.type = ContentType::Movie;
            it.id = movie.streamId;
            it.extension = movie.extension.empty() ? "mkv" : movie.extension;
            it.title = movie.title;
            it.image = movie.icon;
            it.year = movie.year;
            std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(movie.streamId);
            it.durationHint = info ? info->durationSeconds : 0;
            offline::preferLocal(app.downloads(), it, iptv::libraryIdOf(app.session().profile));   // the downloaded copy, if any
            return it;
        }

        dl::Item downloadItem() const {
            dl::Item d;
            d.kind = dl::Kind::Movie;
            d.profileId = app.session().profile.id;
            d.contentId = movie.streamId;
            d.title = movie.title;
            d.year = movie.year;
            d.extension = movie.extension.empty() ? "mkv" : movie.extension;
            d.poster = movie.icon;
            std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(movie.streamId);
            d.durationHint = info ? info->durationSeconds : 0;
            return d;
        }

        void downloadActions() {
            dl::Item d;
            if (!app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Movie, movie.streamId, d)) {
                return;
            }
            std::vector<std::string> names;
            std::vector<std::function<void()>> acts;
            std::string key = d.key;
            if (d.state == dl::State::Completed) {
                names.push_back(tr("download.delete"));
                acts.push_back([this] { activate(Action::DeleteDownload); });
            } else {
                bool running = d.state == dl::State::Downloading || d.state == dl::State::Queued
                               || d.state == dl::State::WaitingForNetwork;
                if (d.problem == dl::Problem::RestartNeeded) {
                    names.push_back(tr("download.restart"));
                    acts.push_back([this, key] { app.downloads().confirmRestart(key); });
                } else {
                    names.push_back(tr(running ? "download.pause" : d.state == dl::State::Failed ? "download.retry"
                                                                                                  : "download.resume"));
                    acts.push_back([this, key, running] {
                        if (running) {
                            app.downloads().pause(key);
                        } else {
                            app.downloads().resume(key);
                        }
                    });
                }
                names.push_back(tr("download.cancel"));
                acts.push_back([this, key] {
                    app.push(screens::makeDialog(app, tr("download.cancel_title"), tr("download.cancel_text", {movie.title}),
                                                 {tr("common.cancel"), tr("download.cancel")}, guarded2([this, key](int c) {
                                if (c == 1) {
                                    app.downloads().cancel(key);
                                    app.toast(tr("download.cancelled"));
                                }
                            }), true));
                });
            }
            names.push_back(tr("downloads.open"));
            acts.push_back([this] { app.push(screens::makeDownloads(app)); });
            std::weak_ptr<bool> w = token;
            app.push(screens::makeMenu(app, tr("downloads.title"), names, -1, [w, acts](int i) {
                if (w.lock() && i >= 0 && i < (int) acts.size()) {
                    acts[(size_t) i]();
                }
            }));
        }

        std::function<void(int)> guarded2(std::function<void(int)> f) {
            std::weak_ptr<bool> w = token;
            return [w, f](int c) {
                if (w.lock()) {
                    f(c);
                }
            };
        }

        void activate(Action a) {
            switch (a) {
                case Action::Resume:
                case Action::Play:
                case Action::StartOver:
                    if (a == Action::StartOver) {
                        app.library().resetProgress(ContentType::Movie, movie.streamId);
                    }
                    backFromPlayback = true;
                    app.push(screens::makeVodPlayer(app, {item()}, 0, a == Action::Resume));
                    return;
                case Action::Favorite: {
                    bool on = app.library().toggleFavorite(ContentType::Movie, movie.streamId);
                    app.favoriteChanged(ContentType::Movie, movie.streamId, on, movie.title, movie.icon);
                    app.saveLibrary();
                    app.toast(tr(on ? "favorites.added" : "favorites.removed"), on ? ToastKind::Success
                                                                                  : ToastKind::Info);
                    break;
                }
                case Action::ResetProgress:
                    app.library().resetProgress(ContentType::Movie, movie.streamId);
                    app.saveLibrary();
                    app.toast(tr("progress.marked_unwatched"));
                    break;
                case Action::Download:
                    if (app.session().profile.isAddon()) {
                        // §4 (next cycle): the viewer picks the stream in the source sheet (never a silent choice);
                        // the download keeps exactly that stream (dl::Item torrent or link, and its description)
                        if (!screens::anyDownloadable(sources.options)) {
                            app.toast(tr("download.no_torrent"));
                            break;
                        }
                        App *a = &app;
                        const dl::Item base = downloadItem();
                        const double runtime = runtimeSeconds();
                        screens::showDownloadSourceSheet(app, movie.title, movie.streamId, sources, runtime,
                                                         [a, base, runtime](const sources::StreamOption &o) {
                            dl::Item d = screens::sourceDownload(*a, base, o, runtime);
                            queueDownload(*a, d);
                        }, sourceFeed);
                        return;
                    }
                    announceEnqueue(app, app.downloads().enqueue(downloadItem()));
                    break;
                case Action::DownloadActions:
                    downloadActions();
                    return;
                case Action::Sources: {
                    if (sources.options.empty()) {
                        app.toast(tr(sources.done ? "detail.sources_none_toast" : "detail.sources_searching"));
                        return;
                    }
                    std::weak_ptr<bool> w = token;
                    screens::showSourceSheet(app, movie.title, movie.streamId, sources, runtimeSeconds(),
                                             [this, w](const std::string &key, const std::string &) {
                        if (w.lock()) {
                            playPicked(key);
                        }
                    }, "", sourceFeed);
                    return;
                }
                case Action::DeleteDownload: {
                    dl::Item d;
                    if (!app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Movie, movie.streamId, d)) {
                        return;
                    }
                    std::string key = d.key;
                    app.push(screens::makeDialog(app, tr("download.delete_title"), tr("download.delete_text", {movie.title}),
                                                 {tr("common.cancel"), tr("download.delete")}, guarded2([this, key](int c) {
                                if (c != 1) {
                                    return;
                                }
                                if (app.downloads().remove(key)) {
                                    app.toast(tr("download.deleted"), ToastKind::Success);   // progress is kept
                                } else {
                                    app.toast(tr("download.delete_failed"), ToastKind::Error);
                                }
                                refresh();
                            }), true));
                    return;
                }
            }
            refresh();
        }

        // the page's texts, then what the buttons are
        void refresh() {
            vodGen = app.vod().generation();
            imageGen = app.images().generation();
            libraryGen = app.library().generation();
            std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(movie.streamId);
            if (info != backdropInfo || !app.vod().detailError("m" + movie.streamId).empty()) {
                backdropInfo = info;
                requestImages();
            }
            refreshTexts();
            const HistoryEntry *p = app.library().progressOf(ContentType::Movie, movie.streamId);
            bool resumable = p && progress::inProgress(*p);
            bool watched = p && p->watched;
            bool fav = app.library().isFavorite(ContentType::Movie, movie.streamId);
            downloadsGen = app.downloads().generation();
            dl::Item d;
            hasDownload = app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Movie, movie.streamId, d);
            bool local = hasDownload && d.state == dl::State::Completed
                         && !offline::localFile(app.downloads(), iptv::libraryIdOf(app.session().profile), ContentType::Movie,
                                                movie.streamId).empty();
            buttonCount = 0;
            auto addButton = [this](Action a, const std::string &text, ui::Pict icon) {
                if (buttonCount >= BUTTONS) {
                    return;
                }
                actions[buttonCount] = a;
                buttons[buttonCount]->setText(text);
                buttons[buttonCount]->setIcon(icon);
                buttonCount++;
            };
            if (resumable) {
                // exactly there ("Resume 9:18"); from the downloaded file when there is one
                addButton(Action::Resume, local ? tr("detail.resume_offline", {fmt::clock(p->position)})
                                                : tr("detail.resume", {fmt::clock(p->position)}), ui::Pict::Play);
                addButton(Action::StartOver, tr("common.start_over"), ui::Pict::None);
            } else {
                addButton(Action::Play, tr(local ? (watched ? "detail.play_again_offline" : "download.play_offline")
                                                 : (watched ? "detail.play_again" : "common.play")), ui::Pict::Play);
                if (watched) {
                    addButton(Action::ResetProgress, tr("progress.mark_unwatched"), ui::Pict::None);
                }
            }
            if (sourcesText != nullptr) {
                addButton(Action::Sources, sources.options.empty() ? tr("detail.sources")
                                                                   : tr("detail.sources_n", {std::to_string(sources.options.size())}),
                          ui::Pict::None);
            }
            if (local) {
                addButton(Action::DeleteDownload, tr("download.delete"), ui::Pict::Trash);
            } else if (hasDownload) {
                addButton(Action::DownloadActions, downloadLabel(d, app.downloads().live()), ui::Pict::Download);
            } else if (app.session().profile.supportsDownloads()
                       || (app.session().profile.isAddon() && screens::anyDownloadable(sources.options))) {
                // (Stalker portals: single-use play links, no downloads; add-ons: when a source is a torrent or a direct link)
                addButton(Action::Download, tr("download.download"), ui::Pict::Download);
            }
            addButton(Action::Favorite, fav ? tr("favorites.in_favorites") : tr("favorites.add"),
                      fav ? ui::Pict::StarFilled : ui::Pict::Star);
            focus = std::min(focus, buttonCount - 1);
            refreshButtons();
        }

        void refreshButtons() {
            // the primary action (Play / Resume) first; the others follow on the same line
            for (int i = 0; i < BUTTONS; i++) {
                buttons[i]->setVisibility(i < buttonCount ? Visibility::Visible : Visibility::Hidden);
                buttons[i]->setFocused(i == focus);
            }
            screens::layoutButtons(buttons, buttonCount, layout::SAFE_X, buttonsY, theme::CONTENT_W);
        }

        Movie movie;
        ui::Label *sourcesText = nullptr;                 // Stremio add-ons: what they offer for the movie
        StremioService::StreamsUpdate sources;
        CancelToken sourcesToken;
        // NATIVE6: every update reaches an open source sheet too (screens::SourceFeed)
        std::shared_ptr<screens::SourceFeed> sourceFeed = std::make_shared<screens::SourceFeed>();
        std::shared_ptr<const MovieInfo> backdropInfo;    // the details the picture was asked for with
        ui2::Scene *scene = nullptr;
        ui::Label *title;
        ui::Label *meta;
        ui::Label *genre;
        ui::Label *tech;
        ui::Label *credits;
        ui::Label *plot;
        ui::Label *progressText;
        ui::ProgressBar *bar;
        float buttonsY = 600;
        ui::Button *buttons[BUTTONS];
        Action actions[BUTTONS] = {Action::Play, Action::Favorite, Action::Favorite, Action::Favorite};
        int buttonCount = 0;
        int focus = 0;
        bool backFromPlayback = false;
        bool hasDownload = false;
        unsigned vodGen = 0;
        unsigned imageGen = 0;
        unsigned libraryGen = 0;
        unsigned downloadsGen = 0;
        double lastDownloadRefresh = 0;
        std::shared_ptr<bool> token = std::make_shared<bool>(true);
    };

    // ------------------------------------------------------------------ series

    class SeriesDetailScreen : public Screen, public ui::ListView::Adapter {
    public:
        SeriesDetailScreen(App &a, Series s) : Screen(a), series(std::move(s)) {
            ui::background(this);
            build();
            app.vod().requestSeriesInfo(app.session().profile, series.seriesId);
            refreshAll();
        }

        const char *name() const override { return "series-detail"; }

        ~SeriesDetailScreen() override {
            sourcesToken.cancel();
            episodeDlToken.cancel();
        }

        void onEnter() override {
            requestImages();
        }
        bool animating() const override { return strip->moving(app.now()) || scene->moving(app.now()); }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        void onInputDeviceChanged() override {
            refreshAll();   // "Press {key} to try again"
        }

        void onResume() override {
            requestImages();
            // back from an episode: select the episode that was playing last
            if (!returnEpisode.empty() && info) {
                for (size_t s = 0; s < info->seasons.size(); s++) {
                    const auto &eps = info->seasons[s].episodes;
                    for (size_t e = 0; e < eps.size(); e++) {
                        if (eps[e].id == returnEpisode) {
                            seasonIndex = (int) s;
                            episodes->setSelected((int) e);
                            setFocus(2);
                            stripSeason = -1;   // at its place at once
                        }
                    }
                }
                returnEpisode.clear();
            }
            refreshAll();
        }

        void tick(double now) override {
            if (app.vod().generation() != vodGen || app.library().generation() != libraryGen) {
                refreshAll();
                redraw();
            }
            restOnEpisode(now);
            if (app.downloads().generation() != downloadsGen && now - lastDownloadRefresh >= 0.25) {
                lastDownloadRefresh = now;   // episode download states / percentages
                downloadsGen = app.downloads().generation();
                liveDownload = app.downloads().live();
                updateSeasonButton();
                episodes->reload();
                fillStrip();
                if (focus == 2) {
                    refreshFocus();   // NEXT1-FIX1: Options' hint follows the episode's download (Download / Pause ...)
                }
                redraw();
            }
            if (app.images().generation() != imageGen) {
                imageGen = app.images().generation();
                showArt();
                strip->bindImages();
                requestImages();   // upright stills are asked for larger once their shape is known
                episodes->reload();   // episode stills
                redraw();
            }
            if ((int) strip->tick(now) | (int) scene->tick(now) | (int) skeleton->tick(now)) {
                redraw();
            }
        }

        // ------------------------------------------------------------------ episode rows
        int count() override {
            return info && seasonIndex < (int) info->seasons.size()
                   ? (int) info->seasons[(size_t) seasonIndex].episodes.size() : 0;
        }

        C2DObject *createRow(float w, float h) override {
            return ui::box(nullptr, FloatRect(0, 0, w, h), theme::none(), 0);   // the strip draws the episodes
        }

        void bindRow(C2DObject *, int, bool, bool) override {}

        // ------------------------------------------------------------------ input
        void handleInput(const InputEvent &e) override {
            if (moveInput(e)) {
                return;
            }
            switch (e.button) {
                case PadButton::Left:
                    if (focus == 0 && buttonFocus > 0) {
                        buttonFocus--;
                    }
                    break;
                case PadButton::Right:
                    if (focus == 0 && buttonFocus + 1 < buttonCount) {
                        buttonFocus++;
                    }
                    break;
                case PadButton::L1:
                case PadButton::R1:
                    if (!e.repeat) {
                        selectSeason(seasonIndex + (e.button == PadButton::L1 ? -1 : 1));
                    }
                    break;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    if (focus == 0) {
                        activate(actions[buttonFocus]);
                    } else if (count() > 0) {
                        playEpisode(seasonIndex, episodes->selected(), true);
                    }
                    return;
                case PadButton::Square:
                    if (!e.repeat) {
                        activate(Action::Favorite);   // NEXT1-FIX1: the series' favorite everywhere on the page
                    }
                    return;
                case PadButton::Options:
                    // NEXT1-FIX1 §4: the focused episode's main action is its download where the source has them
                    // (a Stremio source: that episode's own source sheet; others: queued at once; a download under
                    // way: pause / resume; finished or to restart: its actions); elsewhere its menu
                    if (!e.repeat && focus == 2 && count() > 0) {
                        if (episodesDownloadable()) {
                            episodeDownload(seasonIndex, episodes->selected());
                        } else {
                            episodeMenu(seasonIndex, episodes->selected());
                        }
                    }
                    return;
                case PadButton::Triangle:   // the episode's other actions (play / resume, its download's, the season's)
                    if (!e.repeat && focus == 2 && count() > 0) {
                        episodeMenu(seasonIndex, episodes->selected());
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
            refreshFocus();
        }

    private:
        enum class Action {
            Resume,
            Favorite,
            Retry,
            Season
        };

        // ------------------------------------------------------------------ the page: the buttons, below them the season's
        // episodes in a line (ui2::EpisodeStrip). `episodes` is only the selection: it is not drawn
        void build() {
            namespace T = ui2::title;
            scene = new ui2::Scene(this, FloatRect(T::ART_X, 0, T::ART_W, T::ART_H), FloatRect(layout::SAFE_RIGHT - T::SERIES_POSTER_W, T::POSTER_Y, T::SERIES_POSTER_W, T::SERIES_POSTER_H));
            new ui2::PageHeader(this, "", screens::Section::None);
            title = ui2::titleLabel(this, ui2::type::PAGE, T::X, T::TITLE_W, 2);
            ui2::setTitleText(title, series.title);
            title->setPosition(T::X, T::SERIES_BOTTOM - title->height());
            meta = ui::label(this, "", theme::BODY, T::X, T::SERIES_META_Y, ui::Weight::SemiBold, theme::textSecondary());
            meta->setMaxWidth(T::TITLE_W);
            plot = ui::label(this, "", theme::BODY, T::X, T::SERIES_META_Y + 48, ui::Weight::Regular, theme::textPrimary());
            plot->setMaxWidth(T::TEXT_W);
            cast = ui::label(this, "", theme::LABEL, T::X, T::SERIES_META_Y + 160, ui::Weight::Regular, theme::textMuted());
            cast->setMaxWidth(T::TEXT_W);
            for (auto &b: buttons) {
                b = new ui::Button("", FloatRect(T::X, T::SERIES_BUTTONS_Y, layout::buttons::MIN_W, T::BUTTON_H));
                add(b);
            }
            seasons = new ui2::Tabs(this, T::X, T::SEASONS_Y, A::Tabs);
            seasons->setWidth(T::SEASONS_W);
            counter = ui::label(this, "", theme::LABEL, 0, T::SEASONS_Y + 6, ui::Weight::Regular, theme::textMuted());
            counter->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            strip = new ui2::EpisodeStrip(this, app.images());
            std::vector<FloatRect> places;
            for (int i = 0; i < ui2::episodes::VISIBLE; i++) {
                places.push_back(FloatRect(T::X + (i > 0 ? ui2::episodes::OPEN - ui2::episodes::SHUT : 0)
                                           + (float) i * (ui2::episodes::SHUT + ui2::episodes::GAP), ui2::episodes::Y,
                                           i == 0 ? ui2::episodes::OPEN : ui2::episodes::SHUT, ui2::episodes::H));
            }
            skeleton = new ui2::Skeleton(this, places);
            stateText = ui::label(this, "", theme::BODY, T::X, ui2::episodes::Y + 20, ui::Weight::Regular, theme::textSecondary());
            stateText->setMaxWidth(1400);
            stateText->setMaxLines(2);
            episodes = new ui::ListView(FloatRect(0, 0, 10, 10), 10, 0, this);
            episodes->setVisibility(Visibility::Hidden);
            add(episodes);
            hints = screens::hintBar(this, {});
            hints->setHidden([](const ui::Hint &h) { return h.action == A::Tabs || h.text.empty(); });   // L1 / R1: at the seasons
        }

        void showArt() {
            const std::string key = ui2::ArtBook::series(series.seriesId);
            ui2::showScene(scene, app.images(), key, series.title, ui2::artOf(app, key), series.cover, ImageKind::PosterLarge,
                           info != nullptr || !app.vod().detailError("s" + series.seriesId).empty(), app.now());
        }

        // the season's episodes as the strip shows them: progress, watched, downloads
        void fillStrip() {
            std::vector<ui2::EpisodeStrip::Episode> list;
            for (int i = 0; i < count(); i++) {
                const Episode &ep = info->seasons[(size_t) seasonIndex].episodes[(size_t) i];
                const HistoryEntry *p = app.library().progressOf(ContentType::Series, ep.id);
                seriesplan::EpisodeState state = seriesplan::episodeState(p);
                if (state == seriesplan::EpisodeState::Untouched && accountWatched.count(ep.id) != 0) {
                    state = seriesplan::EpisodeState::Watched;
                }
                ui2::EpisodeStrip::Episode e;
                e.number = std::to_string(ep.number);
                e.title = ep.title.empty() ? tr("episode.number", {e.number})
                          : ep.title.rfind(e.number + ".", 0) == 0 ? ep.title : e.number + ". " + ep.title;
                e.plot = ep.plot;
                e.length = join({fmt::duration(ep.durationSeconds), fmt::resolution(ep.media.width, ep.media.height)});
                e.image = ep.image == series.cover ? "" : ep.image;   // the series' own poster says nothing about it
                std::string watched;
                if (state == seriesplan::EpisodeState::InProgress) {
                    const double total = p->duration > 0 ? p->duration : ep.durationSeconds;
                    watched = total > 0 ? fmt::remaining(p->position, total) : fmt::clock(p->position);
                    e.progress = std::max(0.02f, (float) progress::fraction(p->position, total));
                } else if (state == seriesplan::EpisodeState::Watched) {
                    watched = tr("progress.watched");
                }
                dl::Item d;
                const bool has = app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Episode, ep.id, d);
                e.state = join({watched, !has ? "" : d.state == dl::State::Completed ? tr("download.badge") : downloadLabel(d, liveDownload)});
                list.push_back(e);
            }
            const bool fresh = stripSeason != seasonIndex;
            stripSeason = list.empty() ? -1 : seasonIndex;
            strip->set(std::move(list), episodes->selected(), focus == 2, app.now(), fresh);
        }

        void refreshTexts() {
            showArt();
            meta->setText(join({series.year > 0 ? std::to_string(series.year) : "", series.genre,
                                hasSeasons() ? i18n::count("detail.seasons", (long long) info->seasons.size()) : "",
                                series.runtimeMinutes > 0 ? tr("detail.per_episode", {std::to_string(series.runtimeMinutes)}) : "",
                                fmt::rating(series.rating)}));
            cast->setText(series.cast.empty() ? "" : tr("detail.cast", {series.cast}));
            plot->setMaxLines(series.cast.empty() ? 4 : 3);
            plot->setText(series.plot);
            const std::string error = app.vod().detailError("s" + series.seriesId);
            ui2::show(skeleton, !info && error.empty());
            stateText->setText(!info && error.empty() ? "" : !info ? (app.session().offline
                                   ? tr("detail.episodes_offline", {error}) : tr("detail.episodes_failed", {error, screens::keyName(A::Confirm)}))
                               : info->seasons.empty() ? tr("detail.no_episodes") : "");
            fillStrip();
        }

        void refreshSeasons() {
            std::vector<ui2::Tabs::Tab> tabs;
            for (size_t i = 0; hasSeasons() && i < info->seasons.size(); i++) {
                const int number = info->seasons[i].number;
                tabs.push_back({number > 0 ? tr("detail.season_number", {std::to_string(number)}) : tr("detail.specials"), "",
                                info->seasons[i].episodes.empty()});
            }
            seasons->set(tabs, seasonIndex);
            counter->setText(count() > 0 ? tr("ui2.episode_of", {std::to_string(episodes->selected() + 1), std::to_string(count())}) : "");
        }

        // the directions: the buttons, below them the season's episodes
        bool moveInput(const InputEvent &e) {
            const int before = episodes->selected();
            switch (e.button) {
                case PadButton::Up:
                    if (!e.repeat && focus != 0) setFocus(0);
                    return true;
                case PadButton::Down:
                    if (!e.repeat && focus == 0 && count() > 0) setFocus(2);
                    return true;
                case PadButton::L2:
                case PadButton::R2:
                    if (count() == 0) {
                        return true;
                    }
                    episodes->moveSelection(e.button == PadButton::L2 ? -strip->visible() : strip->visible());
                    focus = 2;
                    break;
                case PadButton::Left:
                case PadButton::Right:
                    if (focus != 2) {
                        return false;
                    }
                    episodes->moveSelection(e.button == PadButton::Left ? -1 : 1);
                    if (before == episodes->selected()) {
                        return true;
                    }
                    break;
                case PadButton::Circle:
                    if (focus != 2 || e.repeat) {
                        return false;
                    }
                    setFocus(0);
                    return true;
                default:
                    return false;
            }
            refreshFocus();
            return true;
        }


        bool hasSeasons() const { return info && !info->seasons.empty(); }

        // the provider's landscape backdrop from get_series_info ("" = none or not loaded yet)
        std::string backdropUrl() const { return info ? info->series.backdrop : std::string(); }

        // the cover (large, then grid size) and the stills of the episodes on screen and a few below
        void requestImages() {
            if (!app.settings().get().loadImages) {
                return;
            }
            const std::string art = ui2::artOf(app, ui2::ArtBook::series(series.seriesId));
            std::vector<ImageRequest> want = {art.empty() ? ImageRequest{ImageKind::PosterLarge, series.cover} : ImageRequest{ImageKind::Backdrop, art}};
            strip->addImages(want);
            app.images().want(want);
        }

        // every episode of every season, in order: the player's "next episode" queue
        // the chosen episode; its neighbours come from screens::seriesEpisodeQueue (the shared episode setup)
        VodItem episodeVodItem(const Episode &ep) const {
            VodItem it;
            it.type = ContentType::Series;
            it.id = ep.id;
            it.extension = ep.extension.empty() ? "mkv" : ep.extension;
            it.title = ep.title;
            it.image = series.cover;
            it.year = series.year;
            it.seriesId = series.seriesId;
            it.seriesName = series.title;
            it.season = ep.season;
            it.episode = ep.number;
            it.durationHint = ep.durationSeconds;
            it.cmd = ep.cmd;
            it.linkSeries = ep.linkSeries;
            offline::preferLocal(app.downloads(), it, iptv::libraryIdOf(app.session().profile));   // a downloaded episode
            return it;
        }

        dl::Item episodeItem(const Episode &ep) const {
            dl::Item d;
            d.kind = dl::Kind::Episode;
            d.profileId = app.session().profile.id;
            d.contentId = ep.id;
            d.seriesId = series.seriesId;
            d.seriesName = series.title;
            d.season = ep.season;
            d.episode = ep.number;
            d.title = ep.title;
            d.year = series.year;
            d.extension = ep.extension.empty() ? "mkv" : ep.extension;
            d.poster = series.cover;
            d.durationHint = ep.durationSeconds;
            return d;
        }

        // Square on an episode: download it, or pause / resume its download
        bool episodesDownloadable() const {
            return app.session().profile.supportsDownloads() || app.session().profile.isAddon();
        }

        // what Options does to the focused episode (episodeDownload), as its hint says it
        std::string episodeDownloadHint() {
            if (!info || seasonIndex < 0 || seasonIndex >= (int) info->seasons.size() || count() <= 0) {
                return tr("download.download");
            }
            const auto &eps = info->seasons[(size_t) seasonIndex].episodes;
            const int i = episodes->selected();
            if (i < 0 || i >= (int) eps.size()) {
                return tr("download.download");
            }
            dl::Item d;
            if (!app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Episode, eps[(size_t) i].id, d)) {
                return tr("download.download");
            }
            if (d.state == dl::State::Completed || d.problem == dl::Problem::RestartNeeded) {
                return tr("detail.episode_options");
            }
            const bool running = d.state == dl::State::Downloading || d.state == dl::State::Queued
                                 || d.state == dl::State::WaitingForNetwork;
            return tr(running ? "download.pause" : "download.resume");
        }

        void episodeDownload(int season, int index) {
            const Episode &ep = info->seasons[(size_t) season].episodes[(size_t) index];
            dl::Item d;
            if (app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Episode, ep.id, d)) {
                if (d.state == dl::State::Completed) {
                    episodeMenu(season, index);
                } else if (d.state == dl::State::Downloading || d.state == dl::State::Queued
                           || d.state == dl::State::WaitingForNetwork) {
                    app.downloads().pause(d.key);
                    app.toast(tr("download.paused_toast"));
                } else if (d.problem == dl::Problem::RestartNeeded) {
                    episodeMenu(season, index);
                } else {
                    app.downloads().resume(d.key);
                    app.toast(tr("download.resumed"));
                }
                return;
            }
            if (app.session().profile.isAddon()) {
                // NG27: the add-ons are asked for the episode's sources; the viewer picks one
                dl::Item base = episodeItem(ep);
                std::string id = ep.id;
                double runtime = ep.durationSeconds;
                std::weak_ptr<bool> w = aliveToken;
                app.toast(tr("detail.sources_searching"));
                episodeDlToken.cancel();
                const std::string label = series.title + "  \xC2\xB7  " + fmt::episodeCode(ep.season, ep.number)
                                          + (ep.title.empty() ? "" : "  " + ep.title);
                // NATIVE6: the sheet opens with the first source that can be saved (it waited for the slowest add-on); the later answers
                // reach it while it is open (SourceFeed)
                auto feed = std::make_shared<screens::SourceFeed>();
                auto opened = std::make_shared<bool>(false);
                episodeDlToken = app.sources().addons().streams(app.session().profile, true, id,
                        [this, w, base, runtime, id, label, feed, opened](const StremioService::StreamsUpdate &u) {
                    if (!w.lock()) {
                        return;
                    }
                    feed->publish(u);
                    if (*opened) {
                        return;
                    }
                    if (!screens::anyDownloadable(u.options)) {
                        if (u.done) {
                            app.toast(tr("download.no_torrent"));
                        }
                        return;
                    }
                    *opened = true;
                    // §4: the viewer picks the episode's stream (never a silent choice)
                    App *a = &app;
                    screens::showDownloadSourceSheet(app, label, id, u, runtime,
                                                     [a, base, runtime](const sources::StreamOption &o) {
                        dl::Item d = screens::sourceDownload(*a, base, o, runtime);
                        queueDownload(*a, d);
                    }, feed);
                });
                return;
            }
            announceEnqueue(app, app.downloads().enqueue(episodeItem(ep)));
        }

        void episodeMenu(int season, int index) {
            const Episode &ep = info->seasons[(size_t) season].episodes[(size_t) index];
            std::vector<std::string> names;
            std::vector<std::function<void()>> acts;
            const HistoryEntry *p = app.library().progressOf(ContentType::Series, ep.id);
            bool partial = seriesplan::episodeState(p) == seriesplan::EpisodeState::InProgress;
            dl::Item d;
            bool hasDl = app.downloads().find(iptv::libraryIdOf(app.session().profile), dl::Kind::Episode, ep.id, d);
            bool local = hasDl && d.state == dl::State::Completed;
            names.push_back(partial ? tr(local ? "detail.resume_offline" : "detail.resume", {fmt::clock(p->position)})
                                    : tr(local ? "download.play_offline" : "common.play"));
            acts.push_back([this, season, index] { playEpisode(season, index, true); });
            std::string key = hasDl ? d.key : "";
            std::string name = fmt::episodeCode(ep.season, ep.number);
            bool downloadable = app.session().profile.supportsDownloads() || app.session().profile.isAddon();
            if (!downloadable) {
                // a Stalker portal: play only
            } else if (!hasDl) {
                names.push_back(tr("download.download_episode"));
                acts.push_back([this, season, index] { episodeDownload(season, index); });
            } else if (local) {
                names.push_back(tr("download.delete"));
                acts.push_back([this, key, name] {
                    app.push(screens::makeDialog(app, tr("download.delete_title"), tr("download.delete_text", {name}),
                                                 {tr("common.cancel"), tr("download.delete")}, guardedChoice([this, key](int c) {
                                if (c == 1) {
                                    app.toast(tr(app.downloads().remove(key) ? "download.deleted" : "download.delete_failed"));
                                    episodes->reload();
                                }
                            }), true));
                });
            } else {
                bool running = d.state == dl::State::Downloading || d.state == dl::State::Queued
                               || d.state == dl::State::WaitingForNetwork;
                if (d.problem == dl::Problem::RestartNeeded) {
                    names.push_back(tr("download.restart"));
                    acts.push_back([this, key] { app.downloads().confirmRestart(key); });
                } else {
                    names.push_back(tr(running ? "download.pause" : d.state == dl::State::Failed ? "download.retry"
                                                                                                  : "download.resume"));
                    acts.push_back([this, key, running] {
                        if (running) {
                            app.downloads().pause(key);
                        } else {
                            app.downloads().resume(key);
                        }
                    });
                }
                names.push_back(tr("download.cancel"));
                acts.push_back([this, key] { app.downloads().cancel(key); });
            }
            if (app.session().profile.isAddon()) {
                names.push_back(tr("detail.choose_source"));
                acts.push_back([this, season, index] { chooseEpisodeSource(season, index); });
            }
            const Season &s = info->seasons[(size_t) season];
            if (downloadable) {
                if (app.session().profile.supportsDownloads()) {    // an add-on's episodes: each from a source the viewer picks
                    names.push_back(tr("download.download_season", {std::to_string(s.number)}));
                    acts.push_back([this, season] { confirmSeasonDownload(season); });
                }
                names.push_back(tr("downloads.open"));
                acts.push_back([this] { app.push(screens::makeDownloads(app)); });
            }
            std::weak_ptr<bool> w = aliveToken;
            app.push(screens::makeMenu(app, name + "  " + (ep.title.empty() ? tr("episode.number", {std::to_string(ep.number)})
                                                                            : ep.title),
                                       names, -1, [w, acts](int i) {
                        if (w.lock() && i >= 0 && i < (int) acts.size()) {
                            acts[(size_t) i]();
                        }
                    }));
        }

        // ------------------------------------------------------------------ the season's downloads (season_plan.h)
        dl::SeasonStatus seasonState(int season) const {
            std::vector<std::string> ids;
            if (info && season >= 0 && season < (int) info->seasons.size()) {
                for (const Episode &ep: info->seasons[(size_t) season].episodes) {
                    ids.push_back(ep.id);
                }
            }
            return dl::seasonStatus(app.downloads().items(), app.downloads().live(), iptv::libraryIdOf(app.session().profile), ids);
        }

        void layoutActions() {
            screens::layoutButtons(buttons, buttonCount, ui2::title::X, ui2::title::SERIES_BUTTONS_Y,
                                   ui2::title::BUTTONS_W);
        }

        void updateSeasonButton() {
            if (seasonButton < 0 || !info || seasonIndex >= (int) info->seasons.size()) {
                return;
            }
            const std::string number = std::to_string(info->seasons[(size_t) seasonIndex].number);
            const dl::SeasonStatus s = seasonState(seasonIndex);
            std::string text = tr("download.download_season", {number});
            if (s.total > 0 && s.completed == s.total) {
                text = tr("download.season_complete", {number});
            } else if (s.missing < s.total) {
                text = tr("download.season_progress", {number, std::to_string(s.completed), std::to_string(s.total)});
            }
            buttons[seasonButton]->setIcon(ui::Pict::Download);
            buttons[seasonButton]->setText(text);
            layoutActions();
        }

        // nothing in Downloads yet: ask and queue everything; else the season's actions
        void seasonDownloads(int season) {
            if (!info || season < 0 || season >= (int) info->seasons.size()) {
                return;
            }
            const std::string number = std::to_string(info->seasons[(size_t) season].number);
            const dl::SeasonStatus s = seasonState(season);
            if (s.total == 0 || s.missing == s.total) {
                confirmSeasonDownload(season);
                return;
            }
            std::vector<std::string> names;
            std::vector<std::function<void()>> acts;
            if (s.canQueue()) {
                names.push_back(tr(s.missing > 0 ? "download.season_rest" : "download.season_resume"));
                acts.push_back([this, season] { confirmSeasonDownload(season); });
            }
            if (s.running > 0) {
                names.push_back(tr("download.season_pause"));
                acts.push_back([this, season] {
                    app.downloads().pauseAll(seasonState(season).active);
                    app.toast(tr("download.paused_toast"));
                });
            }
            if (!s.unfinished.empty()) {
                names.push_back(tr("download.season_cancel"));
                acts.push_back([this, season, number] {
                    app.push(screens::makeDialog(app, tr("download.season_cancel_title", {number}),
                                                 tr("download.season_cancel_text"),
                                                 {tr("common.cancel"), tr("download.season_cancel")},
                                                 guardedChoice([this, season](int c) {
                                if (c == 1) {
                                    // the current list: an episode finished meanwhile is kept
                                    app.downloads().cancelAll(seasonState(season).unfinished);
                                    app.toast(tr("download.cancelled"));
                                }
                            }), true));
                });
            }
            names.push_back(tr("downloads.open"));
            acts.push_back([this] { app.push(screens::makeDownloads(app)); });
            std::string heading = tr("download.season_progress", {number, std::to_string(s.completed),
                                                                 std::to_string(s.total)});
            if (s.doneBytes > 0) {
                heading += "  \xC2\xB7  " + dl::formatBytes(s.doneBytes);
            }
            if (s.failed > 0) {
                heading += "  \xC2\xB7  " + i18n::count("download.season_failed", s.failed);
            }
            std::weak_ptr<bool> w = aliveToken;
            app.push(screens::makeMenu(app, heading, names, -1, [w, acts](int i) {
                if (w.lock() && i >= 0 && i < (int) acts.size()) {
                    acts[(size_t) i]();
                }
            }));
        }

        // queues every episode that is not downloaded, running or queued, after the user agrees
        void confirmSeasonDownload(int season) {
            if (!info || season < 0 || season >= (int) info->seasons.size()) {
                return;
            }
            const dl::SeasonStatus s = seasonState(season);
            if (!s.canQueue()) {
                app.toast(tr(s.restartNeeded > 0 ? "download.season_restart_needed" : "download.season_done"));
                return;
            }
            // the provider gives no file sizes: they are known only once each download starts
            const int64_t free = app.downloads().freeBytes();
            std::string text = tr("download.season_text",
                                  {i18n::count("download.episodes", s.missing + s.paused + s.failed - s.restartNeeded)})
                               + " " + (free >= 0 ? tr("download.season_size_unknown_free", {dl::formatBytes(free)})
                                                  : tr("download.season_size_unknown"));
            app.push(screens::makeDialog(app, tr("download.season_title",
                                                 {std::to_string(info->seasons[(size_t) season].number)}),
                                         text, {tr("common.cancel"), tr("download.download")},
                                         guardedChoice([this, season](int c) {
                        if (c != 1 || !info || season >= (int) info->seasons.size()) {
                            return;
                        }
                        std::vector<dl::Item> items;
                        for (const Episode &ep: info->seasons[(size_t) season].episodes) {
                            items.push_back(episodeItem(ep));
                        }
                        const dl::SeasonQueued q = dl::queueSeason(app.downloads(), items);
                        const int queued = q.added + q.resumed;
                        if (q.noProfile) {
                            app.toast(tr("download.problem.profile_missing"), ToastKind::Error);
                        } else if (q.noSpace) {
                            app.toast(tr("download.season_no_space", {std::to_string(queued)}), ToastKind::Error);
                        } else {
                            app.toast(i18n::count("download.season_queued", queued), ToastKind::Success);
                        }
                        updateSeasonButton();
                        episodes->reload();
                    })));
        }

        std::function<void(int)> guardedChoice(std::function<void(int)> f) {
            std::weak_ptr<bool> w = aliveToken;
            return [w, f](int c) {
                if (w.lock()) {
                    f(c);
                }
            };
        }

        // UI8A: the episode Cross would play (the main button's, the focused one) has its sources asked for ahead
        void restOnEpisode(double now) {
            if (!app.session().profile.isAddon() || app.session().offline || now - restLooked < 0.2) {
                return;
            }
            restLooked = now;
            int s = seasonIndex, e = -1;
            if (focus == 2 && count() > 0) {
                e = episodes->selected();
            } else if (focus == 0 && info && actions[buttonFocus] == Action::Resume) {
                const seriesplan::Action a = plan();
                s = a.season;
                e = a.kind != seriesplan::Kind::None ? a.episode : -1;
            }
            const bool there = info && s >= 0 && s < (int) info->seasons.size() && e >= 0
                               && e < (int) info->seasons[(size_t) s].episodes.size();
            app.sources().addons().restingOn(app.session().profile, true,
                                             there ? info->seasons[(size_t) s].episodes[(size_t) e].id : "", now);
        }

        // Stremio add-ons: every add-on's streams for the episode, then the source picker (the episode plays with the
        // stream chosen; Automatic leaves the choice to the player)
        void chooseEpisodeSource(int season, int index) {
            if (!info || season >= (int) info->seasons.size() || index >= (int) info->seasons[(size_t) season].episodes.size()) {
                return;
            }
            const Episode &ep = info->seasons[(size_t) season].episodes[(size_t) index];
            std::string id = ep.id;
            double runtime = ep.durationSeconds;
            std::string title = fmt::episodeCode(ep.season, ep.number) + "  " + series.title;
            app.toast(tr("detail.sources_searching"));
            sourcesToken.cancel();
            std::weak_ptr<bool> w = aliveToken;
            // NATIVE6: the sheet opens with the first source (it waited for the slowest add-on, up to its time limit);
            // the later answers reach it while it is open (SourceFeed), the focused row kept
            auto feed = std::make_shared<screens::SourceFeed>();
            auto opened = std::make_shared<bool>(false);
            sourcesToken = app.sources().addons().streams(app.session().profile, true, id,
                                                          [this, w, season, index, id, title, runtime, feed, opened](const StremioService::StreamsUpdate &u) {
                if (!w.lock()) {
                    return;
                }
                feed->publish(u);
                if (*opened) {
                    return;
                }
                if (u.options.empty()) {
                    if (u.done) {
                        app.toast(screens::sourcesSummary(app, u), ToastKind::Error);
                    }
                    return;
                }
                *opened = true;
                screens::showSourceSheet(app, title, id, u, runtime, [this, w, season, index](const std::string &key,
                                                                                      const std::string &) {
                    if (w.lock()) {
                        playEpisode(season, index, true, key);
                    }
                }, "", feed);
            });
        }

        void playEpisode(int season, int episode, bool resume, const std::string &pickedStream = "") {
            if (!info || season < 0 || season >= (int) info->seasons.size() || episode < 0
                || episode >= (int) info->seasons[(size_t) season].episodes.size()) {
                return;
            }
            VodItem it = episodeVodItem(info->seasons[(size_t) season].episodes[(size_t) episode]);
            it.pickedStream = pickedStream;
            std::weak_ptr<bool> alive = aliveToken;
            app.push(screens::playSeriesEpisode(app, it, resume, [this, alive](const std::string &id) {
                if (alive.lock()) {
                    returnEpisode = id;
                }
            }));
        }

        seriesplan::Action plan() const {
            return info ? seriesplan::defaultAction(*info, series.seriesId, app.library()) : seriesplan::Action();
        }

        void activate(Action a) {
            switch (a) {
                case Action::Resume: {
                    seriesplan::Action a = plan();
                    if (a.kind != seriesplan::Kind::None) {
                        playEpisode(a.season, a.episode, a.kind == seriesplan::Kind::Resume);
                    }
                    return;
                }
                case Action::Favorite: {
                    bool on = app.library().toggleFavorite(ContentType::Series, series.seriesId);
                    app.favoriteChanged(ContentType::Series, series.seriesId, on, series.title, series.cover);
                    app.saveLibrary();
                    app.toast(tr(on ? "favorites.added" : "favorites.removed"), on ? ToastKind::Success
                                                                                  : ToastKind::Info);
                    refreshAll();
                    return;
                }
                case Action::Retry:
                    app.vod().requestSeriesInfo(app.session().profile, series.seriesId, true);
                    refreshAll();
                    return;
                case Action::Season:
                    seasonDownloads(seasonIndex);
                    return;
            }
        }

        void selectSeason(int s) {
            if (!hasSeasons() || s < 0 || s >= (int) info->seasons.size() || s == seasonIndex) {
                return;
            }
            seasonIndex = s;
            episodes->setSelected(0);
            episodes->reload();
            updateSeasonButton();
            fillStrip();
            setFocus(count() == 0 ? 0 : focus);
        }

        void setFocus(int f) {
            focus = f;
            refreshFocus();
        }

        void refreshFocus() {
            for (int i = 0; i < MAX_BUTTONS; i++) {
                buttons[i]->setVisibility(i < buttonCount ? Visibility::Visible : Visibility::Hidden);
                buttons[i]->setFocused(focus == 0 && i == buttonFocus);
            }
            layoutActions();
            episodes->setFocused(focus == 2);
            strip->setOpen(episodes->selected(), focus == 2, app.now());
            refreshSeasons();
            redraw();
            requestImages();   // stills of the episodes now on screen
            if (focus == 2) {
                // NEXT1-FIX1 §4: Options = the focused episode's download (its label follows the download's state),
                // Triangle = its other actions; a source without downloads keeps Options = More
                if (episodesDownloadable()) {
                    hints->setHints({{A::Confirm, tr("common.play")}, {A::Options, episodeDownloadHint()},
                                     {A::MoreOptions, tr("detail.episode_options")}, {A::Favorite, tr("common.favorite")},
                                     {A::Tabs, tr("detail.season")}, {A::Back, tr("common.back")}});
                } else {
                    hints->setHints({{A::Confirm, tr("common.play")}, {A::Options, tr("detail.episode_options")},
                                     {A::Favorite, tr("common.favorite")}, {A::Tabs, tr("detail.season")},
                                     {A::Back, tr("common.back")}});
                }
            } else {
                hints->setHints({{A::Confirm, tr("common.select")}, {A::Tabs, tr("detail.season")},
                                 {A::Favorite, tr("common.favorite")}, {A::Back, tr("common.back")}});
            }
        }

        void refreshAll() {
            vodGen = app.vod().generation();
            libraryGen = app.library().generation();
            std::shared_ptr<const SeriesInfo> fresh = app.vod().seriesInfo(series.seriesId);
            if (fresh && fresh != info) {
                info = fresh;
                // NATIVE6: the episodes the Stremio account marks watched (another device's too)
                screens::noteStremioSeries(app, *info);
                accountWatched.clear();
                for (std::string &id: app.stremio().watchedEpisodes(info->seriesId)) {
                    accountWatched.insert(std::move(id));
                }
                // prefer the detail response's text when the list entry had none
                const Series &d = info->series;
                if (series.plot.empty()) {
                    series.plot = d.plot;
                }
                if (series.cast.empty()) {
                    series.cast = d.cast;
                }
                if (series.director.empty()) {
                    series.director = d.director;
                }
                if (series.genre.empty()) {
                    series.genre = d.genre;
                }
                seriesplan::Action a = plan();
                if (wantSeason > 0) {
                    // opened for one season / episode (a search like "dark s01e03"): that one, in the episode list
                    for (size_t si = 0; si < info->seasons.size(); si++) {
                        if (info->seasons[si].number != wantSeason) {
                            continue;
                        }
                        seasonIndex = (int) si;
                        int at = 0;
                        const auto &eps = info->seasons[si].episodes;
                        for (size_t e = 0; e < eps.size(); e++) {
                            if (eps[e].number == wantEpisode) {
                                at = (int) e;
                            }
                        }
                        episodes->setSelected(at);
                        setFocus(2);
                    }
                    wantSeason = 0;
                } else if (a.kind != seriesplan::Kind::None && returnEpisode.empty()) {
                    seasonIndex = a.season;   // open on the episode the main button plays
                    episodes->setSelected(a.episode);
                }
                LOG_I("detail", "series info: provider backdrop %s", backdropUrl().empty() ? "none" : "present");
                requestImages();   // the stills of the season shown
            }
            imageGen = app.images().generation();
            refreshTexts();
            requestImages();
            const std::string error = app.vod().detailError("s" + series.seriesId);

            buttonCount = 0;
            seriesplan::Action a = plan();
            if (info && a.kind != seriesplan::Kind::None) {
                actions[buttonCount] = Action::Resume;
                buttons[buttonCount]->setIcon(ui::Pict::Play);
                buttons[buttonCount++]->setText(seriesplan::label(a, *info));
            } else if (!info && !error.empty()) {
                actions[buttonCount] = Action::Retry;
                buttons[buttonCount]->setIcon(ui::Pict::Restart);
                buttons[buttonCount++]->setText(tr("common.try_again"));
            }
            bool fav = app.library().isFavorite(ContentType::Series, series.seriesId);
            actions[buttonCount] = Action::Favorite;
            buttons[buttonCount]->setIcon(fav ? ui::Pict::StarFilled : ui::Pict::Star);
            buttons[buttonCount++]->setText(fav ? tr("favorites.in_favorites") : tr("favorites.add"));
            // sources with downloads only. The third button keeps its place: without a main button (nothing to play) it
            // is not offered
            seasonButton = -1;
            if (buttonCount == 2 && hasSeasons() && app.session().profile.supportsDownloads()) {
                seasonButton = buttonCount;
                actions[buttonCount++] = Action::Season;
                updateSeasonButton();
            }
            buttonFocus = std::min(buttonFocus, buttonCount - 1);
            if (focus != 0 && !hasSeasons()) {
                focus = 0;
            }
            episodes->reload();
            refreshFocus();
        }

        Series series;
        std::shared_ptr<const SeriesInfo> info;
        std::set<std::string> accountWatched;   // NATIVE6: the Stremio account's watched episodes of this series
        ui2::EpisodeStrip *strip = nullptr;
        ui2::Scene *scene = nullptr;
        ui2::Tabs *seasons = nullptr;
        ui2::Skeleton *skeleton = nullptr;
        ui::Label *cast = nullptr, *counter = nullptr;
        int stripSeason = -1;                   // the season in the strip
        ui::Label *title;
        ui::Label *meta;
        ui::Label *plot;
        static constexpr int MAX_BUTTONS = 3;   // main button, favorite, the season's downloads
        ui::Button *buttons[MAX_BUTTONS];
        int seasonButton = -1;   // its index in buttons (-1: not offered)
        Action actions[MAX_BUTTONS] = {Action::Resume, Action::Favorite, Action::Season};
        ui::ListView *episodes;
        ui::Label *stateText;
        ui::HintBar *hints;
        std::shared_ptr<bool> aliveToken = std::make_shared<bool>(true);
        CancelToken sourcesToken;   // Stremio add-ons: an episode's streams for the source picker
        CancelToken episodeDlToken;   // NG27: an episode's streams for its torrent download
        std::string returnEpisode;
    public:
        int wantSeason = 0;    // open on this season (number) and episode (number, 0 = the first) once the list is in
        int wantEpisode = 0;
    private:
        int seasonIndex = 0;
        int focus = 0;
        double restLooked = 0;
        int buttonFocus = 0;
        int buttonCount = 0;
        unsigned vodGen = 0;
        unsigned imageGen = 0;
        unsigned libraryGen = 0;
        unsigned downloadsGen = 0;
        double lastDownloadRefresh = 0;
        dl::LiveProgress liveDownload;
    };
}

namespace screens {
    Screen *makeMovieDetail(App &app, const Movie &movie) {
        return new MovieDetailScreen(app, movie);
    }

    Screen *makeSeriesDetail(App &app, const Series &series) {
        return new SeriesDetailScreen(app, series);
    }

    Screen *makeSeriesDetail(App &app, const Series &series, int season, int episode) {
        auto *d = new SeriesDetailScreen(app, series);
        d->wantSeason = season;
        d->wantEpisode = episode;
        return d;
    }
}
