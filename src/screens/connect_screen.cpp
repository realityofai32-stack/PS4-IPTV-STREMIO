// Sign-in and initial loading: account, then Live categories + streams. Movies and Series are loaded lazily when
// their section opens. Xtream and Stalker / MAG sources share this flow (App::sources routes by source type).
//
// When the provider cannot be reached (no network, server down, expired account...), "Continue offline" opens
// Home with the saved channel / movie / series lists and the Downloads section: completed downloads play
// without any provider request. It is focused first when the failure is a network one and downloads exist.
//
// Playlist (M3U / M3U8) sources have no sign-in: the saved playlist opens Home at once and is refreshed in the
// background when it is older than M3uService::REFRESH_AFTER. Only a source without a saved playlist waits for
// the download (a failure offers Retry / Edit / Profiles; there is nothing to continue offline with).

#include "common.h"
#include "../app/source_switch.h"
#include "../iptv/xtream.h"
#include "../platform/clock.h"
#include "../platform/log.h"

#include "../ui2/ui2.h"
#include "../ui2/parts.h"

using namespace c2d;
using namespace iptv;

namespace {

    const int BUTTONS = 4;
    enum ButtonId {
        BTN_OFFLINE,
        BTN_RETRY,
        BTN_EDIT,
        BTN_PROFILES
    };

    class ConnectScreen : public Screen {
    public:
        ConnectScreen(App &a, const Profile &p, std::string previous)
                : Screen(a), profile(p), previousId(std::move(previous)) {
            // NG28-FIX1: opened from Home's source selector: a failure offers to go back to the source it came from
            const Profile *prev = previousId.empty() || previousId == p.id ? nullptr : a.profiles().find(previousId);
            if (!prev) {
                previousId.clear();
            }
            ui::background(this);
            build(prev);
        }

        ~ConnectScreen() override {
            token.cancel();
        }

        const char *name() const override { return "connect"; }

        void onEnter() override {
            start();
        }

        void tick(double now) override {
            accountTimeout(now);
            if (now >= nextPictures) {       // again now and then: the network may come a moment after the start
                nextPictures = now + 1;
                ui2::wantHome(app, profile.id);
            }
            ui2::show(sweep, !failed);
            if (sweep->tick(now)) {
                redraw();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (failed) {
                if (e.button == PadButton::Left && focus > firstButton()) {
                    focus--;
                } else if (e.button == PadButton::Right && focus < BUTTONS - 1) {
                    focus++;
                } else if (e.button == PadButton::Cross && !e.repeat) {
                    switch (focus) {
                        case BTN_OFFLINE:
                            continueOffline();
                            break;
                        case BTN_RETRY:
                            start();
                            break;
                        case BTN_EDIT:
                            app.replaceAll(screens::makeProfiles(app));
                            app.push(screens::makeProfileEdit(app, profile));
                            break;
                        default:
                            leave();
                            break;
                    }
                    return;
                } else if (e.button == PadButton::Circle) {
                    leave();
                    return;
                }
                for (int i = 0; i < BUTTONS; i++) {
                    buttons[i]->setFocused(i == focus);
                }
            } else if (e.button == PadButton::Circle) {
                token.cancel();
                LOG_I("connect", "canceled by the user");
                leave();
            }
        }

        // Back / the last button: the source the selector came from (NG28-FIX1), else the list of sources
        void leave() {
            const Profile *prev = previousId.empty() ? nullptr : app.profiles().find(previousId);
            if (prev && sourceswitch::listed(*prev)) {
                LOG_I("connect", "back to the previous source");
                const Profile back = *prev;
                app.profiles().setActive(back.id);
                app.profiles().save();
                app.replaceAll(screens::makeConnect(app, back));   // never offers to come back here: no ping-pong
                return;
            }
            app.replaceAll(screens::makeProfiles(app));
        }

    private:
        enum class State {
            Pending,
            Running,
            Done,
            Failed
        };

        struct Step {
            RectangleShape *bg;
            ui::Label *detail;
            ui::Label *name;
            ui::Pictogram *icon = nullptr;
            State state = State::Pending;
        };

        // the source's name, a line that runs while something is asked, the steps under it
        void build(const Profile *prev) {
            namespace N = ui2::connect;
            auto *t = ui::label(this, profile.name, theme::TITLE, N::X, N::TITLE_Y, ui::Weight::SemiBold, theme::textStrong());
            t->setMaxWidth(1400);
            auto *h = ui::label(this, screens::sourceTypeName(profile.type) + "  \xC2\xB7  " + screens::sourceLocation(profile), theme::BODY,
                                N::X, N::TITLE_Y + 66, ui::Weight::Regular, theme::textSecondary());
            h->setMaxWidth(1400);
            sweep = new ui2::Sweep(this, N::X, N::SWEEP_Y, N::SWEEP_W);
            const char *names[STEPS] = {profile.isPlaylist() ? "connect.step_saved_playlist" : "connect.step_account",
                                        profile.isPlaylist() ? "connect.step_download_playlist" : !profile.hasLive() ? "connect.step_media" : "connect.step_live"};
            for (int i = 0; i < STEPS; i++) {
                Step &s = steps[i];
                s.bg = ui::box(this, FloatRect(N::X, N::STEPS_Y + (float) i * N::STEP, 1400, N::STEP), theme::none(), 0);
                s.name = ui::label(s.bg, tr(names[i]), theme::BODY, 42, 0);
                s.detail = ui::label(s.bg, "", theme::LABEL, 42 + s.name->width() + 28, 4, ui::Weight::Regular, theme::textSecondary());
                s.detail->setMaxWidth(900);
                setStep(i, State::Pending, "");
            }
            message = ui::label(this, "", theme::BODY, N::X, N::STEPS_Y + STEPS * N::STEP + 24, ui::Weight::Regular, theme::danger());
            message->setMaxWidth(1300);
            message->setMaxLines(3);
            if (prev != nullptr) {
                backText = tr("connect.back_to", {sourceswitch::shortName(prev->name, 18)});
            }
            const std::string labels[BUTTONS] = {tr("connect.continue_offline"), tr("common.retry"), tr("connect.edit_profile"),
                                                 prev != nullptr ? backText : tr("connect.profiles")};
            float x = N::X;
            for (int i = 0; i < BUTTONS; i++) {
                buttons[i] = new ui::Button(labels[i], FloatRect(x, 850, 200, 68));
                buttons[i]->fitWidth(160, 460);
                buttons[i]->setPosition(x, 850);
                ui2::show(buttons[i], false);
                add(buttons[i]);
                x += profile.isPlaylist() && i == BTN_OFFLINE ? 0 : buttons[i]->getSize().x + 12;   // no offline button there
            }
            hints = screens::hintBar(this, {{A::Back, tr("common.cancel")}});
        }

        void setStep(int i, State state, const std::string &detail) {
            Step &s = steps[i];
            s.state = state;
            const Color c = state == State::Done ? theme::success() : state == State::Failed ? theme::danger()
                            : state == State::Running ? theme::textStrong() : theme::textMuted();
            const ui::Pict pict = state == State::Done ? ui::Pict::Check : state == State::Failed ? ui::Pict::Alert : ui::Pict::More;
            if (s.icon == nullptr || s.icon->kind() != pict) {
                if (s.icon != nullptr) {
                    s.bg->remove(s.icon);
                    delete s.icon;
                }
                s.icon = new ui::Pictogram(pict, 26, c);
                s.icon->setPosition(0, 6);
                s.bg->add(s.icon);
            }
            s.icon->setColor(c);
            s.name->setColor(c);
            s.detail->setText(detail);
            redraw();
        }

        void start() {
            failed = false;
            offline = false;
            message->setText("");
            for (auto *b: buttons) {
                b->setVisibility(Visibility::Hidden);
            }
            hints->setHints({{A::Back, tr("common.cancel")}});
            for (int i = 0; i < STEPS; i++) {
                setStep(i, State::Pending, "");
            }
            app.resetSession();
            if (profile.isPlaylist()) {
                startPlaylist();
                return;
            }
            if (profile.isStremioSource()) {
                startStremio();
                return;
            }
            authenticate();
        }

        // NG27-FIX1: the Stremio source: its account first (add-ons, library; app/stremio_account.h), then its add-ons.
        // NEXT4 §9: through the app's one account request (App::syncStremio), and never longer than
        // stremiosync::START_WAIT: a slow account opens the source with the add-ons saved here (the owner's quick
        // start), its answer is applied by the app when it comes (the next title asks the new add-ons)
        void startStremio() {
            StremioAccount &acc = app.stremio();
            acc.open(profile.id);
            acc.setSession("");
            syncNote.clear();
            if (!profile.stremioSignedIn()) {
                app.syncStremio(stremiosync::Reason::Startup);   // only logs, once: not signed in
                authenticate();
                return;
            }
            setStep(0, State::Running, tr("stremio.syncing"));
            waitingForAccount = true;
            accountDeadline = app.now() + stremiosync::START_WAIT;
            std::weak_ptr<bool> life = alive;
            app.syncStremio(stremiosync::Reason::Startup, [this, life](const App::StremioSyncResult &r) {
                if (life.expired() || !waitingForAccount) {
                    return;   // gone, or opened already with the saved add-ons (the app applied the answer)
                }
                waitingForAccount = false;
                if (const Profile *now = app.profiles().find(profile.id)) {
                    profile = *now;   // the app may have signed it out (session ended) or noted the account's e-mail
                }
                if (r.signedOut) {
                    syncNote = tr("stremio.session_ended");
                } else {
                    app.stremio().setSession(profile.password);
                    if (r.asked && !r.ok) {
                        syncNote = tr("stremio.sync_failed", {r.message});   // the saved add-ons and library
                    } else if (r.asked) {
                        LOG_I("connect", "Stremio account synced: %d add-ons added, %d removed", r.added, r.removed);
                    }
                }
                authenticate();
            });
        }

        // NEXT4 §9: the account is slow: the source opens with the saved add-ons (marked by the log)
        void accountTimeout(double now) {
            if (!waitingForAccount || now < accountDeadline) {
                return;
            }
            waitingForAccount = false;
            LOG_W("connect", "Stremio account: no answer in %.0f s: opening with the add-ons saved here; the account's "
                             "answer is applied when it comes", stremiosync::START_WAIT);
            app.stremio().setSession(profile.password);
            authenticate();
        }

        void authenticate() {
            setStep(0, State::Running, tr("connect.signing_in"));
            // the token is canceled in the destructor, so the callback never runs after this screen is gone
            token = app.sources().authenticate(profile, [this](const XtreamService::AuthOutcome &o) {
                onAuth(o);
            });
        }

        void onAuth(const XtreamService::AuthOutcome &o) {
            int64_t now = clockx::unixNow();
            app.profiles().setLastStatus(profile.id, o.message, now);
            if (o.result.status == AuthStatus::Ok && o.helper) {
                // a Stremio helper add-on (subtitles / streams; its role was lost, e.g. saved by an older build):
                // remembered again, and
                // the most recently used other source becomes the active one again
                app.profiles().setAddonRole(profile.id, o.role);
                const Profile *other = nullptr;
                for (const auto &p: app.profiles().profiles()) {
                    if (p.id != profile.id && !p.isHelperAddon() && (other == nullptr || p.lastUsedAt > other->lastUsedAt)) {
                        other = &p;
                    }
                }
                if (other != nullptr) {
                    app.profiles().setActive(other->id);
                }
                app.profiles().save();
                setStep(0, State::Done, o.result.account.message);
                fail(tr(o.role == iptv::ADDON_ROLE_STREAMS ? "stremio.streams_only_info" : "stremio.subtitles_only_info"),
                     false);
                return;
            }
            app.profiles().save();
            if (o.result.status != AuthStatus::Ok) {
                setStep(0, State::Failed, o.message);
                std::string msg = o.message;
                if (o.result.status == AuthStatus::Expired && o.result.account.expiresAt > 0) {
                    msg = tr("connect.expired_on", {msg, clockx::localDate(o.result.account.expiresAt)});
                } else if (o.result.status == AuthStatus::Network) {
                    msg = tr("connect.check_network", {msg});
                }
                fail(msg, o.result.status == AuthStatus::Network);
                return;
            }
            Session &s = app.session();
            s.profile = profile;
            s.account = o.result.account;
            s.httpsWarning = o.httpsWarning;
            app.library().setProfile(iptv::libraryIdOf(profile));
            if (profile.isStremioSource()) {
                app.stremio().applyLibrary(app.library());   // favorites and Continue Watching of the account
                if (!syncNote.empty()) {
                    app.toast(syncNote, ToastKind::Error);
                }
            }
            app.vod().reset();   // Movies/Series of this profile load when first opened
            app.vod().setOffline(false);
            setStep(0, State::Done, !profile.hasLive() ? o.result.account.message
                                    : o.result.account.expiresAt > 0
                                      ? tr("connect.active_until", {clockx::localDate(o.result.account.expiresAt)})
                                      : tr("account.active"));
            loadLive(false);
        }

        // the provider cannot be reached: the saved lists and the downloads
        void continueOffline() {
            LOG_I("connect", "continuing offline with profile %s", profile.id.c_str());
            failed = false;
            offline = true;
            for (auto *b: buttons) {
                b->setVisibility(Visibility::Hidden);
            }
            message->setText("");
            app.resetSession();
            Session &s = app.session();
            s.profile = profile;
            s.offline = true;
            app.library().setProfile(iptv::libraryIdOf(profile));
            if (profile.isStremioSource()) {
                app.stremio().open(profile.id);
                app.stremio().setSession("");   // nothing is sent while offline (changes wait in the source's file)
            }
            app.vod().reset();
            app.vod().setOffline(true);
            loadLive(true);
        }

        void loadLive(bool cacheOnly) {
            if (!profile.hasLive()) {
                // media servers / add-ons: no Live TV; Movies / Series load when opened (the saved copy first)
                Session &s = app.session();
                s.connected = !offline;
                setStep(1, State::Done, tr(cacheOnly ? "connect.media_saved" : "connect.media_ready"));
                LOG_I("connect", "media server ready%s", offline ? " (offline)" : "");
                app.replaceAll(screens::makeHome(app));
                return;
            }
            setStep(1, State::Running, tr(cacheOnly ? "connect.loading_saved" : "connect.loading_channels"));
            token = app.sources().loadLive(profile, APP_DATA_DIR, [this](XtreamService::LiveOutcome &o) {
                Session &s = app.session();
                if (o.ok) {
                    s.categories[0] = o.categories;
                    s.categoriesLoaded[0] = true;
                    s.live.assign(std::move(o.categories), std::move(o.channels));
                    s.live.fromCache = o.fromCache;
                    s.live.loadedAt = o.fromCache ? o.savedAt : clockx::unixNow();
                    s.liveLoaded = true;
                    s.liveNotice = o.fromCache ? o.message : "";
                    app.applyUserGroups();   // the user's playlists as Live TV groups
                    std::string detail = i18n::count("connect.categories", (long long) s.live.categories().size())
                                         + "  \xE2\x80\xA2  "
                                         + i18n::count("home.channels", (long long) s.live.channels().size());
                    setStep(1, State::Done, o.fromCache ? tr("connect.saved_list", {detail}) : detail);
                } else {
                    setStep(1, State::Failed, o.message);
                }
                s.connected = !offline;
                LOG_I("connect", "ready%s: live %d categories / %d channels", offline ? " (offline)" : "",
                      (int) s.categories[0].size(), (int) s.live.channels().size());
                app.replaceAll(screens::makeHome(app));
            }, cacheOnly);
        }

        // ------------------------------------------------------------------ playlist sources
        void startPlaylist() {
            Session &s = app.session();
            s.profile = profile;
            app.library().setProfile(iptv::libraryIdOf(profile));
            app.vod().reset();
            app.vod().setOffline(false);
            setStep(0, State::Running, tr("connect.loading_saved"));
            token = app.m3u().load(profile, APP_DATA_DIR, M3uService::Source::Cache, false, [this](M3uService::Outcome &o) {
                if (!o.ok) {
                    setStep(0, State::Done, tr("connect.no_saved_playlist"));
                    downloadPlaylist();
                    return;
                }
                setStep(0, State::Done, playlistDetail(o));
                bool stale = clockx::unixNow() - o.info.savedAt > M3uService::REFRESH_AFTER;
                setStep(1, State::Done, tr(stale ? "connect.update_background" : "connect.playlist_current"));
                finishPlaylist(o, stale);
            });
        }

        void downloadPlaylist() {
            setStep(1, State::Running, tr("connect.downloading_playlist"));
            token = app.m3u().load(profile, APP_DATA_DIR, M3uService::Source::Network, true, [this](M3uService::Outcome &o) {
                if (!o.ok) {
                    setStep(1, State::Failed, o.message);
                    app.profiles().setLastStatus(profile.id, o.message, clockx::unixNow());
                    app.profiles().save();
                    fail(o.networkFailure ? tr("connect.check_playlist_network", {o.message}) : o.message, false);
                    return;
                }
                setStep(1, State::Done, playlistDetail(o));
                finishPlaylist(o, false);
            });
        }

        static std::string playlistDetail(const M3uService::Outcome &o) {
            return i18n::count("connect.categories", (long long) o.catalog->categories().size()) + "  \xE2\x80\xA2  "
                   + i18n::count("home.channels", (long long) o.catalog->channels().size());
        }

        void finishPlaylist(M3uService::Outcome &o, bool refreshAfter) {
            int channels = (int) o.catalog->channels().size();
            Session &s = app.session();
            s.connected = true;
            app.setPlaylist(o.catalog, o.info);
            app.notePlaylistLoaded(profile.id, channels);
            LOG_I("connect", "playlist ready: %d groups / %d channels%s", (int) s.live.categories().size(), channels,
                  refreshAfter ? ", refreshing in the background" : "");
            app.replaceAll(screens::makeHome(app));
            if (refreshAfter) {
                app.refreshPlaylist(false);
            }
        }

        // playlist sources have nothing to continue offline with: the buttons start at Retry
        int firstButton() const {
            return profile.isPlaylist() ? BTN_RETRY : BTN_OFFLINE;
        }

        void fail(const std::string &msg, bool networkProblem) {
            failed = true;
            message->setText(msg);
            // with downloads on the console and no connection, watching them is the likely wish
            dl::Totals t = app.downloads().totals();
            focus = networkProblem && t.completed > 0 && !profile.isPlaylist() ? BTN_OFFLINE : BTN_RETRY;
            for (int i = 0; i < BUTTONS; i++) {
                buttons[i]->setVisibility(i >= firstButton() ? Visibility::Visible : Visibility::Hidden);
                buttons[i]->setFocused(i == focus);
            }
            hints->setHints({{A::Confirm, tr("common.select")},
                             {A::Back, previousId.empty() ? tr("connect.profiles") : backText}});
        }

        static constexpr int STEPS = 2;

        Profile profile;
        std::string previousId;
        std::string backText;   // "Back to <previous source>"
        Step steps[STEPS];
        ui2::Sweep *sweep = nullptr;
        ui::Label *message;
        ui::Button *buttons[BUTTONS];
        ui::HintBar *hints;
        CancelToken token;
        bool failed = false;
        std::string syncNote;
        bool waitingForAccount = false;   // NEXT4 §9: the Stremio account's answer is awaited (START_WAIT at most)
        double nextPictures = 0;
        double accountDeadline = 0;
        std::shared_ptr<bool> alive = std::make_shared<bool>(true);
        bool offline = false;
        int focus = 0;
    };
}

namespace screens {
    Screen *makeConnect(App &app, const Profile &profile, const std::string &previousId) {
        return new ConnectScreen(app, profile, previousId);
    }
}
