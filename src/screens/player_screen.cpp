// Live TV playback screen on the proven pPlay backend (player/playback + pplay VideoTexture).
//
// Before every open the selected stability preset's mpv options are applied (player/stability.h). A
// stability::Recovery state machine watches playback progress every frame and decides when to show
// "Buffering...", when to reconnect (bounded, with back-off), when to try the other stream format, how
// long to wait after HTTP 403, and when to give up. Circle always leaves (cancelling any pending retry);
// X retries at once.
//
// Playlist (M3U) channels play their media URL as-is through the same backend: no Xtream URL, no TS / HLS
// format fallback (the playlist decides the format), the entry's #EXTVLCOPT User-Agent or the source's custom
// one. URLs the FFmpeg build cannot open (rtsp, mms...) fail at once with a localized reason.
//
// Stalker / MAG channels: every open (first open, zap, reconnect) asks the portal for a fresh address
// (create_link, single-use play token) and plays it with the MAG User-Agent; the portal decides the format.
//
// In-player navigation (app/live_nav.h decides, this screen draws; the video goes on behind every panel): Left opens
// the channel list of the current group on the left edge, Left again the group list next to it; Right opens the
// playing channel's guide on the right edge; Circle steps back. A channel picked in the list plays at once, without
// leaving the player. The lists are the session's catalog indices; rows show only logos already in memory (no image
// download competes with the stream). The guide asks the source for one channel's short guide when it is shown
// (iptv/epg.h: never for Xtream channels without an EPG id; a playlist reads its saved XMLTV guide, downloaded once
// when first needed - app/xmltv_service.h; answers kept in the session).

#include <cmath>

#include "common.h"
#include "../player/hwdec/broker.h"
#include "../app/live_nav.h"
#include "../core/format.h"
#include "../iptv/epg.h"
#include "../player/display.h"
#include "../iptv/m3u.h"
#include "../iptv/xtream.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../player/pplay/video_texture.h"

#include "../ui2/channel_guide.h"
#include "../ui2/shapes.h"

#include "../ui2/patience.h"
#include "../ui2/glass.h"
#include "../ui2/receive_buffer.h"
#define POLICY(preset) patience::policy(preset, true)
#define OPEN(playback, url, format) (playback).open(url, format, withReceiveBuffer(url))

using namespace c2d;
using namespace iptv;

namespace {

    const double OVERLAY_TIMEOUT = 5.0;
    const double ZAP_DEBOUNCE = 0.65;

    // i18n-exempt-begin: technical stream format names
    // "HLS" / "MPEG-TS" / "MP4" / "RTMP": what the info overlay calls a playlist channel's stream
    std::string playlistFormat(const std::string &url) {
        std::string key = m3u::stableUrlKey(url);
        std::string ext;
        size_t slash = key.rfind('/');
        size_t dot = key.rfind('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            for (size_t i = dot + 1; i < key.size(); i++) {
                ext += (char) std::toupper((unsigned char) key[i]);
            }
        }
        if (ext == "M3U8") {
            return "HLS";
        }
        if (ext == "TS") {
            return "MPEG-TS";
        }
        if (!ext.empty() && ext.size() <= 5) {
            return ext;
        }
        std::string scheme = m3u::schemeOf(url);
        for (char &c: scheme) {
            c = (char) std::toupper((unsigned char) c);
        }
        return scheme;
    }
    // i18n-exempt-end

    stability::FormatSetting formatSetting(StreamFormat f) {
        return f == StreamFormat::Ts ? stability::FormatSetting::PreferTs
                                     : f == StreamFormat::Hls ? stability::FormatSetting::PreferHls
                                                              : stability::FormatSetting::Auto;
    }

    // i18n-exempt-begin: English status names for the log
    const char *statusName(stability::Status s) {
        switch (s) {
            case stability::Status::Opening:
                return "opening";
            case stability::Status::Playing:
                return "playing";
            case stability::Status::Buffering:
                return "buffering";
            case stability::Status::Reconnecting:
                return "reconnecting";
            case stability::Status::Refused:
                return "waiting (HTTP 403)";
            default:
                return "failed";
        }
    }
    // i18n-exempt-end

#ifdef PS4IPTV_ENGINEERING   // NG26: the recovery state is in the engineering detail only

#endif

    class LivePlayerScreen : public Screen {
    public:
        LivePlayerScreen(App &a, std::vector<int> channelList, int start,
                         std::function<void(const std::string &)> exitCallback, livenav::Group group)
                : Screen(a), list(std::move(channelList)), index(start), onExit(std::move(exitCallback)),
                  nav(a.session().live, a.library().favorites(ContentType::Live), list, group, list[(size_t) start]),
                  groupRows(this), channelRows(this) {
            setFillColor(theme::videoBackground());
            app.setPlaybackActive(true, true);   // live video uses a smaller processing queue
            // the decoder the setting asks for (an A/B switch of an earlier playback does not carry over)
            app.playback().setHardwareDecoding(hwdec::Broker::get().usable());
            app.session().livePlayers++;   // a refreshed playlist waits: `list` holds indices into the catalog
            video = new VideoTexture(app.playback().backend(), {theme::SCREEN_W, theme::SCREEN_H});
            video->setShowGate([this]() { return app.playback().pictureReady(); });   // NG20: colour plan
            add(video);

            build();
            return;
        }

        ~LivePlayerScreen() override {
            linkToken.cancel();
            app.playback().stop();
            app.playback().setUserAgent("");
            app.setPlaybackActive(false);
            app.session().livePlayers--;
        }

        const char *name() const override { return "live-player"; }

        Arrival arrival() const override { return Arrival::None; }

        bool animating() const override { return true; }  // video: draw every frame

        void onEnter() override {
            startChannel(index, true);
        }

        void tick(double now) override {
            if (nav.tick(now)) {
                syncPanels();   // a panel left alone closed by itself
            }
            tickParts(now);
            if (nav.panel() == livenav::Panel::Guide && (guideDirty || now - lastGuide >= 1.0)) {
                renderGuide(now);
            }
            Playback &pb = app.playback();
            pb.setFramesRendered(video->getFramesRendered());
            pb.setRenderTiming(video->renderTiming());  // counter is reset on every open()

            // debounced zapping
            if (pendingIndex >= 0 && now >= zapAt) {
                int target = pendingIndex;
                pendingIndex = -1;
                startChannel(target, false);
            }
            if (pendingIndex < 0) {
                supervise(now);
            }
            if (pb.started() && !historyRecorded) {
                historyRecorded = true;
                recordHistory();
            }
            if (overlayVisible && now - lastInput > OVERLAY_TIMEOUT && recovery.status() == stability::Status::Playing
                && pendingIndex < 0) {
                setOverlay(false);
            }
            if (now - lastRefresh >= 0.25) {
                lastRefresh = now;
                refresh(now);
            }
        }

        void handleInput(const InputEvent &e) override {
            lastInput = app.now();
            // the channel list / group list / guide first (app/live_nav.h); what they do not take is the player's
            livenav::Outcome o = nav.press(e.button, e.repeat, lastInput);
            if (o.handled) {
                if (o.play) {
                    LOG_I("player", "channel picked in the channel list (%d in the group)", (int) o.list.size());
                    list = std::move(o.list);   // the group becomes the zap list
                    pendingIndex = -1;
                    startChannel(o.index, false);
                }
                if (o.changed) {
                    syncPanels();
                    if (nav.panel() == livenav::Panel::None) {
                        setOverlay(true);   // back to the picture: the channel line for a moment
                    }
                }
                return;
            }
            switch (e.button) {
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    // leaving cancels any pending reconnect / HTTP 403 retry (the destructor stops playback)
                    if (recovery.waitingToReopen()) {
                        LOG_I("player", "retry canceled by the user");
                    }
                    if (onExit) {
                        onExit(channel(pendingIndex >= 0 ? pendingIndex : index).id);
                    }
                    app.pop();
                    return;
                case PadButton::Cross: {
                    if (e.repeat) {
                        return;
                    }
                    stability::Status s = recovery.status();
                    bool stalledNoRetry = s == stability::Status::Buffering && !recovery.reason().empty()
                                          && !app.settings().get().retryOnStall;
                    if (pendingIndex < 0 && (s == stability::Status::Failed || s == stability::Status::Refused
                                             || s == stability::Status::Reconnecting || stalledNoRetry)) {
                        LOG_I("player", "retry requested by the user (%s)", statusName(s));
                        recovery.retryNow(app.now());
                        open();
                    } else {
                        setOverlay(!overlayVisible);
                    }
                    return;
                }
                case PadButton::Up:
                case PadButton::L1:
                    zap(-1);  // previous channel
                    return;
                case PadButton::Down:
                case PadButton::R1:
                    zap(1);   // next channel
                    return;
                case PadButton::Square:
                    if (!e.repeat) {
                        bool on = app.library().toggleFavorite(ContentType::Live, channel(index).id);
                        app.saveLibrary();
                        nav.refresh();   // the Favorites group of the channel list
                        app.toast(tr(on ? "favorites.added" : "favorites.removed"));
                        setOverlay(true);
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        infoWanted = !infoWanted;
                        info->setVisibility(infoWanted ? Visibility::Visible : Visibility::Hidden);
                        refresh(app.now());
                    }
                    return;
                default:
                    setOverlay(true);
                    return;
            }
        }

    private:
        // ------------------------------------------------------------------ the picture's bands (V7 Final r2)
        void build() {
            namespace H = ui2::hud;
            stage = new ui2::Identity(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), FloatRect(480, 120, 960, 540));   // until the first picture
            top = ui::box(this, FloatRect(0, 0, 1, 1), theme::none(), 0);
            bottom = bands[1] = ui2::appear(this, FloatRect(0, H::Y, theme::SCREEN_W, H::H), theme::none(), 0, 16);
            auto *shade = ui::box(bottom, FloatRect(0, -H::SHADE_UP, theme::SCREEN_W, H::H + H::SHADE_UP), theme::none(), 0);
            screens::hudShade(shade, H::H + H::SHADE_UP, H::SOLID, false);
            logo = new ui::LogoView(FloatRect(layout::SAFE_X, H::LOGO_Y, H::LOGO_W, H::LOGO_H), theme::HEADING, 12, 1.25f);
            logo->setCornersRadius(theme::corner());
            bottom->add(logo);
            title = ui::label(bottom, "", theme::HEADING, H::NAME_X, H::NAME_Y, ui::Weight::SemiBold, theme::textStrong());
            title->setMaxWidth(H::PROGRESS_W);
            subtitle = ui::label(bottom, "", theme::BODY, H::NAME_X, H::SHOW_Y, ui::Weight::Regular, theme::textSecondary());
            subtitle->setMaxWidth(H::PROGRESS_W);
            progress = ui2::line(bottom, H::NAME_X, H::PROGRESS_Y, H::PROGRESS_W);
            progress->setFillColor(theme::progressTrack());
            status = ui::label(bottom, "", theme::LABEL, H::NAME_X, H::PROGRESS_Y - 6, ui::Weight::Regular, theme::warning());
            status->setMaxWidth(H::PROGRESS_W);
            left = ui::label(bottom, "", theme::LABEL, H::LEFT_X, H::LEFT_Y, ui::Weight::Regular, theme::textSecondary());
            sweep = new ui2::Sweep(bottom, H::NAME_X, H::SHOW_Y + 20, 300);
            waiting = ui::label(bottom, "", theme::LABEL, H::NAME_X + 326, H::SHOW_Y + 4, ui::Weight::Regular, theme::textSecondary());
            waiting->setMaxWidth(800);
            number = ui::label(bottom, "", theme::HEADING, 0, H::NAME_Y, ui::Weight::SemiBold, theme::textSecondary());
            number->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            star = new ui::Pictogram(ui::Pict::StarFilled, 24, theme::accentText());
            bottom->add(star);
            after = ui::label(bottom, "", theme::LABEL, 0, H::SHOW_Y + 2, ui::Weight::Regular, theme::textSecondary());
            after->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            after->setMaxWidth(layout::SAFE_RIGHT - H::NAME_X - H::PROGRESS_W - 40);
            clockBand = bands[0] = ui2::appear(this, FloatRect(0, 0, theme::SCREEN_W, H::CLOCK_H), theme::none(), 0, -12);
            ui::fade(clockBand, FloatRect(0, 0, theme::SCREEN_W, H::CLOCK_H), theme::overlay(), ui::Edge::Top);
            clock = ui::label(clockBand, "", theme::BODY, 0, H::CLOCK_Y, ui::Weight::SemiBold, theme::textStrong());
            clock->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setPosition(layout::SAFE_X, ui2::hints::Y - H::Y);
            bottom->add(hints);
            glass = new ui2::Glass(this);
            info = infoPanel.build(this, layout::SAFE_X, H::INFO_Y);
            infoWanted = app.settings().get().showTechnicalInfo;
            ui2::show(info, infoWanted);
            buildDrawer();
            buildGuide();
            lastInput = app.now();       // the band stays its five seconds
        }

        void tickParts(double now) {
            sweep->tick(now);
            glass->tick(now);
            for (auto *g: {&drawerIn, &guideIn}) {
                const bool side = g == &guideIn;
                RectangleShape *box = side ? guidePanel : drawer;
                if (box->isVisible()) {
                    const float off = std::round(ui2::drawer::SLIDE * (1 - g->value(now)));
                    box->setPosition(side ? ui2::drawer::GUIDE_X + off : -off, 0);
                }
            }
            // the playing channel's programme, once it plays quietly (answers are kept in the session; one at a time)
            if (pendingIndex < 0 && overlayVisible && recovery.status() == stability::Status::Playing) {
                if (playsSince < 0) {
                    playsSince = now;
                } else if (now - playsSince > 1) {
                    ui2::askGuide(app, channel(index));
                }
            } else {
                playsSince = -1;
            }
        }

        // after refresh(): the lines of the band, from what it found
        void refreshBand(stability::Status rs, bool zapping, const std::string &problem, const std::string &problemText) {
            namespace H = ui2::hud;
            const LiveChannel &c = channel(zapping ? pendingIndex : index);
            const std::shared_ptr<ImageSet> img = app.images().get(c.icon);      // memory only: no request
            logo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
            ui2::logoGround(logo, img);
            title->setText(c.name);
            number->setText(c.num > 0 ? std::to_string(c.num) : "");
            ui2::show(star, app.library().isFavorite(ContentType::Live, c.id));
            star->setPosition(H::NAME_X + title->width() + 18, H::NAME_Y + 10);
            const bool opens = zapping || rs == stability::Status::Opening;
            const bool fails = !zapping && (rs == stability::Status::Refused || rs == stability::Status::Failed || rs == stability::Status::Reconnecting);
            const epg::Cache::Entry &e = app.session().guide.get(c.id);
            const int64_t t = clockx::unixNow();
            const epg::NowNext nn = !opens && !fails && guideSource(c) != epg::Source::None && e.state == epg::Cache::State::Ready
                                    ? epg::nowNext(e.programmes, t) : epg::NowNext();
            const epg::Programme *p = nn.now >= 0 ? &e.programmes[(size_t) nn.now] : nullptr;
            subtitle->setText(opens ? "" : fails ? problem : p ? p->title : app.session().live.categoryName(c.categoryId));
            subtitle->setColor(rs == stability::Status::Failed && fails ? theme::danger() : theme::textSecondary());
            status->setText(fails ? problemText : "");
            ui2::show(sweep, opens);
            waiting->setText(!opens ? "" : zapping || !app.playback().started() ? tr("live.switching") : "");
            ui2::show(progress, p != nullptr);
            if (p) {
                progress->setFraction((float) epg::progress(*p, t));
            }
            left->setText(p ? tr("live.minutes_left", {std::to_string(epg::minutesLeft(*p, t))}) : "");
            after->setText(nn.next >= 0 ? tr("live.next") + ":  " + e.programmes[(size_t) nn.next].title : "");
            const bool waits = !zapping && rs == stability::Status::Buffering;
            waitingSince = !waits ? -1 : waitingSince < 0 ? app.now() : waitingSince;
            glass->setShown(waits);
            if (waits) {
                const bool manual = !app.settings().get().retryOnStall && !recovery.reason().empty();
                ui2::fillGlass(glass, app.playback(), app.now() - waitingSince, flow.quiet(app.now()), manual ? tr("live.buffering_manual") : "");
            }
            // nothing played yet: the channel's identity instead of a black screen
            const bool bare = (opens || fails) && !app.playback().started();
            ui2::show(stage, bare);
            if (bare) {
                stage->set(c.name, img);
            }
            screens::Hints h;
            if (fails) {
                h = {{A::Confirm, tr("player.retry")}, {A::ChannelList, tr("live.channels")}, {A::Back, tr("common.back")}};
            } else {
                h = {{A::Tabs, tr("live.channel")}, {A::ChannelList, tr("live.channels")}, {A::Guide, tr("live.guide")},
                     {A::Favorite, tr("common.favorite")}, {A::Info, tr("player.info")}, {A::Back, tr("common.back")}};
            }
            hints->setHints(h);
            // what goes wrong is said although the band had left
            if (fails || opens) {
                lastInput = app.now();
                if (!overlayVisible) {
                    setOverlay(true);
                }
            }
        }

        void buildDrawer() {
            namespace D = ui2::drawer;
            drawer = ui::box(this, FloatRect(0, 0, D::W, theme::SCREEN_H), theme::surface(), 0);
            groupsTitle = ui::label(drawer, tr("live.groups"), theme::HEADING, D::PAD, D::TITLE_Y, ui::Weight::SemiBold, theme::textStrong());
            groupsTitle->setMaxWidth(300);
            groupList = new ui::ListView(FloatRect(D::X, D::LIST_Y, D::GROUP_LIST_W, 12 * 66 - 4), 62, 4, &groupRows);
            drawer->add(groupList);
            channelsTitle = ui::label(drawer, "", theme::HEADING, D::PAD, D::TITLE_Y, ui::Weight::SemiBold, theme::textStrong());
            channelsTitle->setMaxWidth(440);
            channelsCount = ui::label(drawer, "", theme::LABEL, 0, D::TITLE_Y + 8, ui::Weight::Regular, theme::textMuted());
            channelList = new ui::ListView(FloatRect(D::X, D::LIST_Y, D::LIST_W, D::LIST_H), D::ROW, D::ROW_GAP, &channelRows);
            drawer->add(channelList);
            channelsEmpty = ui::label(drawer, "", theme::BODY, D::PAD, D::LIST_Y + 30, ui::Weight::Regular, theme::textMuted());
            channelsEmpty->setMaxWidth(560);
            drawerHints = new ui::HintBar();
            drawerHints->setOwner(this);
            drawer->add(drawerHints);
            ui2::show(drawer, false);
            nav.setPageSize(channelList->pageSize());
        }

        void buildGuide() {
            namespace D = ui2::drawer;
            const float x = D::PAD, w = D::GUIDE_TEXT_W;
            guidePanel = ui::box(this, FloatRect(D::GUIDE_X, 0, D::GUIDE_W, theme::SCREEN_H), theme::surface(), 0);
            auto *head = ui::label(guidePanel, tr("live.guide"), theme::HEADING, x, D::TITLE_Y, ui::Weight::SemiBold, theme::textStrong());
            head->setMaxWidth(w);
            guideLogo = new ui::LogoView(FloatRect(x, D::LIST_Y, ui2::hud::LOGO_W, ui2::hud::LOGO_H), theme::HEADING, 12, 1.25f);
            guideLogo->setCornersRadius(theme::corner());
            guidePanel->add(guideLogo);
            const float tx = x + ui2::hud::LOGO_W + 24;
            guideName = ui::label(guidePanel, "", theme::BODY, tx, D::LIST_Y + 14, ui::Weight::SemiBold);
            guideName->setMaxWidth(x + w - tx);
            guideMeta = ui::label(guidePanel, "", theme::LABEL, tx, D::LIST_Y + 52, ui::Weight::Regular, theme::textSecondary());
            guideMeta->setMaxWidth(x + w - tx);
            guideState = ui::label(guidePanel, "", theme::BODY, x, D::GUIDE_Y, ui::Weight::Regular, theme::textSecondary());
            guideState->setMaxWidth(w);
            guideState->setMaxLines(2);
            nowTag = ui::label(guidePanel, tr("live.now"), theme::CAPTION, x, 0, ui::Weight::SemiBold, theme::accentText());
            nowTime = ui::label(guidePanel, "", theme::LABEL, x, 0, ui::Weight::Regular, theme::textSecondary());
            nowTime->setMaxWidth(w);
            nowTitle = ui::label(guidePanel, "", theme::HEADING, x, 0, ui::Weight::SemiBold, theme::textStrong());
            nowTitle->setMaxWidth(w);
            nowTitle->setMaxLines(2);
            nowTrack = ui::box(guidePanel, FloatRect(x, 0, w, 4), theme::progressTrack(), 0);
            nowFill = ui::box(nowTrack, FloatRect(0, 0, 1, 4), theme::accent(), 0);
            nowDesc = ui::label(guidePanel, "", theme::LABEL, x, 0, ui::Weight::Regular, theme::textSecondary());
            nowDesc->setMaxWidth(w);
            nowDesc->setMaxLines(6);
            nextTag = ui::label(guidePanel, tr("live.next"), theme::CAPTION, x, 0, ui::Weight::SemiBold, theme::textMuted());
            for (auto &l: nextLines) {
                l = ui::label(guidePanel, "", theme::BODY, x, 0);
                l->setMaxWidth(w);
            }
            auto *bar = new ui::HintBar();
            bar->setOwner(this);
            bar->setPosition(x, ui2::hints::Y);
            bar->setSize(w, layout::HINTS_H);
            bar->setHints({{A::ChannelList, tr("live.channels")}, {A::Back, tr("common.close")}});
            guidePanel->add(bar);
            ui2::show(guidePanel, false);
        }

        // after syncPanels(): where the parts of the drawers stand here
        void placePanels(bool lists, bool groups, bool guide) {
            namespace D = ui2::drawer;
            const double t = app.now();
            if (lists != drawerShown) {
                drawerShown = lists;
                drawerIn.snap(lists ? 0.0f : 1.0f);
                drawerIn.go(1, t, ui2::PANEL, ui::smoothScrolling());
            }
            if (guide != guideShownNow) {
                guideShownNow = guide;
                guideIn.snap(guide ? 0.0f : 1.0f);
                guideIn.go(1, t, ui2::PANEL, ui::smoothScrolling());
            }
            const float x = groups ? D::CHANNELS_AT : 0;
            drawer->setSize(groups ? D::GROUPS_W : D::W, theme::SCREEN_H);
            channelsTitle->setPosition(x + D::PAD, D::TITLE_Y);
            channelsCount->setPosition(x + D::PAD + channelsTitle->width() + 18, D::TITLE_Y + 8);
            channelList->setPosition(x + D::X, D::LIST_Y);
            channelsEmpty->setPosition(x + D::PAD, D::LIST_Y + 30);
            drawerHints->setPosition(D::PAD, ui2::hints::Y);
        }

        ui2::Identity *stage = nullptr;
        ui::LogoView *logo = nullptr, *guideLogo = nullptr;
        ui::Label *left = nullptr, *after = nullptr, *number = nullptr, *waiting = nullptr;
        ui::Pictogram *star = nullptr;
        ui::ProgressBar *progress = nullptr;
        ui2::Sweep *sweep = nullptr;
        ui2::Glass *glass = nullptr;
        double waitingSince = -1;
        RectangleShape *clockBand = nullptr;
        ui2::Appear *bands[2] = {};               // the clock's, the channel's
        ui2::Glide drawerIn{1}, guideIn{1};
        bool drawerShown = false, guideShownNow = false;
        double playsSince = -1;
        const LiveChannel &channel(int i) const {
            return app.session().live.channels()[(size_t) list[(size_t) i]];
        }

        void zap(int delta) {
            int base = pendingIndex >= 0 ? pendingIndex : index;
            int n = (int) list.size();
            if (n <= 1) {
                return;
            }
            pendingIndex = (base + delta + n) % n;
            zapAt = app.now() + ZAP_DEBOUNCE;
            setOverlay(true);
            guideDirty = true;   // an open guide names the channel at once (its guide is asked once the zap settles)
            refresh(app.now());
        }

        void startChannel(int i, bool first) {
            index = i;
            historyRecorded = false;
            const Settings &s = app.settings().get();
            if (channel(index).isPlaylist()) {
                // the playlist's URL is the stream: no alternative format to fall back to
                plan = stability::FormatPlan();
                plan.first = playlistFormat(channel(index).url) == "HLS" ? "m3u8" : "ts";
            } else if (app.session().profile.isStalker()) {
                plan = stability::FormatPlan();   // the portal's link decides the format
                plan.first = "ts";
            } else {
                plan = stability::planFormats(formatSetting(app.sourceSettings().streamFormat), app.session().account.outputFormats,
                                              app.session().learnedLiveFormat);
            }
            format = plan.first;
            preset = s.stability;
            recovery.begin(POLICY(preset), s.retryOnStall, !plan.fallback.empty(), app.now());
            LOG_I("player", "%s channel %s (%s): format %s%s%s, stability %s, auto-retry %s", first ? "open" : "zap",
                  channel(index).id.c_str(), channel(index).name.c_str(), format.c_str(),
                  plan.fallback.empty() ? "" : " then ", plan.fallback.c_str(), stabilityName(preset),
                  s.retryOnStall ? "on" : "off");
            open();
            setOverlay(true);
            nav.setPlaying(list[(size_t) index]);   // the lists mark it, the guide follows it
            guideDirty = true;
        }

        void open() {
            Playback &pb = app.playback();
            pb.setBufferKind(bufferpolicy::Kind::Live, preset);   // §8: the preset itself, measured and explained
            // the default video geometry (mpv keeps vo properties between files: a change made in a movie's
            // Options panel must not carry over to Live TV)
            pb.applyOptions(display::mpvOptions(app.settings().get().defaultGeometry(), (int) theme::SCREEN_W,
                                                (int) theme::SCREEN_H));
            const LiveChannel &c = channel(index);
            linkToken.cancel();
            if (c.isPlaylist()) {
                pb.setUserAgent(c.userAgent.empty() ? app.session().profile.userAgent : c.userAgent);
                OPEN(pb, c.url, playlistFormat(c.url));
            } else if (app.session().profile.isStalker()) {
                // a fresh single-use address from the portal for every open
                pb.prepare("");
                std::string id = c.id;
                linkToken = app.stalker().resolveLive(app.session().profile, c, [this, id](const sources::LinkOutcome &o) {
                    if (channel(index).id != id) {
                        return;   // zapped meanwhile
                    }
                    Playback &p = app.playback();
                    if (!o.ok) {
                        p.failBeforeOpen(o.message, "create_link failed", true);   // i18n-exempt: technical value
                    } else {
                        p.setUserAgent(o.userAgent);
                        OPEN(p, o.url, playlistFormat(o.url));
                    }
                    refresh(app.now());
                });
            } else {
                pb.setUserAgent("");
                std::string url = xtream::liveUrl(app.session().profile, c.id, format);
                OPEN(pb, url, format == "ts" ? "MPEG-TS" : "HLS");
            }
            video->resetFrameStats();
            refresh(app.now());
        }

        static Playback::OpenOptions withReceiveBuffer(const std::string &url) {
            Playback::OpenOptions o;
            o.extraLoadOptions = receivebuffer::option(url);
            return o;
        }

        patience::Flow flow;        // when data last came
        double flowOpen = patience::NEVER;

        // feeds the recovery state machine and performs what it decides
        void supervise(double now) {
            Playback &pb = app.playback();
            stability::Observation o;
            o.hadFrame = pb.started();
            switch (pb.state()) {
                case PlaybackState::Error:
                    o.phase = stability::Phase::Failed;
                    o.failKind = pb.failKind();
                    break;
                case PlaybackState::Ended:
                    o.phase = stability::Phase::Ended;
                    break;
                case PlaybackState::Buffering:
                case PlaybackState::Playing:
                case PlaybackState::Paused:
                    if (pb.started()) {
                        o.phase = stability::Phase::Running;
                        o.sinceProgress = pb.state() == PlaybackState::Paused ? 0 : pb.sinceProgress(now);
                        o.pausedForCache = pb.pausedForCache();
                        o.dataArriving = pb.info().cacheSpeed > 0;
                        break;
                    }
                    [[fallthrough]];   // loaded, but no picture yet
                default:
                    o.phase = stability::Phase::Opening;
                    o.sinceOpen = pb.openSeconds(now);
                    break;
            }
            // ui2/patience.h
            if (o.phase == stability::Phase::Opening && o.sinceOpen < flowOpen) {
                flow.begin(now);
            }
            flowOpen = o.phase == stability::Phase::Opening ? o.sinceOpen : patience::NEVER;
            flow.sample(pb.info().cache.cacheEnd, pb.info().cache.totalBytes, now);
            o.dataArriving = flow.arriving(now);
            stability::Status before = recovery.status();
            stability::Action action = recovery.update(o, now);
            stability::Status after = recovery.status();
            if (after != before) {
                LOG_I("player", "status %s -> %s (attempt %d/%d%s%s)", statusName(before), statusName(after),
                      recovery.attempts(), recovery.maxAttempts(), recovery.reason().empty() ? "" : ", ",
                      recovery.reason().c_str());
            }
            // release the stream while waiting: frees the provider's connection slot before the re-open
            if ((recovery.waitingToReopen() || after == stability::Status::Failed) && pb.state() != PlaybackState::Idle
                && pb.state() != PlaybackState::Error && pb.state() != PlaybackState::Ended) {
                pb.stop();
            }
            if (action == stability::Action::ReopenOtherFormat) {
                format = format == plan.first ? plan.fallback : plan.first;
                LOG_I("player", "no picture with %s: trying %s once", format == "ts" ? "HLS" : "MPEG-TS",
                      format == "ts" ? "MPEG-TS" : "HLS");
                open();
            } else if (action == stability::Action::Reopen) {
                LOG_I("player", "reconnecting (%s, attempt %d/%d)", format.c_str(), recovery.attempts(),
                      recovery.maxAttempts());
                open();
            }
            // Auto mode remembers a format that only worked as the fallback, for the next channels
            if (pb.started() && recovery.fallbackUsed() && format != plan.first
                && app.sourceSettings().streamFormat == StreamFormat::Auto
                && app.session().learnedLiveFormat != format) {
                app.session().learnedLiveFormat = format;
                LOG_I("player", "auto format: %s works for this provider, using it first from now on", format.c_str());
            }
        }

        void recordHistory() {
            HistoryEntry h;
            h.type = ContentType::Live;
            h.id = channel(index).id;
            h.name = channel(index).name;
            h.icon = channel(index).icon;
            h.watchedAt = clockx::unixNow();
            app.library().addHistory(h);
            app.saveLibrary();
        }

        void setOverlay(bool show) {
            show = show && nav.panel() == livenav::Panel::None;   // a panel open: no channel line under it
            overlayVisible = show;
            for (ui2::Appear *b: bands) {
                b->setShown(show);
            }
        }

        void refresh(double now) {
            Playback &pb = app.playback();
            clock->setText(clockx::localTime());
            stability::Status rs = recovery.status();
            int secondsLeft = (int) std::ceil(recovery.secondsLeft(now));
            std::string attempt = tr("player.attempt_of", {std::to_string(recovery.attempts()),
                                                           std::to_string(recovery.maxAttempts())});
            bool zapping = pendingIndex >= 0;

            // why there is no picture, and what happens next (the band says it: refreshBand)
            std::string problem, problemText;
            if (rs == stability::Status::Reconnecting) {
                problem = tr("player.reconnecting");
                problemText = (secondsLeft > 0 ? tr("player.next_attempt", {std::to_string(secondsLeft), attempt})
                                                    : tr("player.attempt", {attempt}) + (format == "ts" ? "" : "  (HLS)"));
            } else if (rs == stability::Status::Refused) {
                problem = tr("player.http_403");
                problemText = (tr("player.retrying_in", {std::to_string(secondsLeft), attempt}));
            } else if (rs == stability::Status::Failed) {
                bool stopped = pb.state() == PlaybackState::Error;
                problem = stopped && !pb.errorMessage().empty() ? pb.errorMessage() : tr("live.unavailable");
                problemText = (recovery.attempts() > 0 ? tr("player.gave_up", {std::to_string(recovery.attempts())})
                                                            : pb.state() == PlaybackState::Ended
                                                              ? tr("live.ended") : "");
            }

            refreshBand(rs, zapping, problem, problemText);
            if (info->isVisible()) {
                infoPanel.set(screens::playbackBrief(app.playback()));
                return;                      // every counter is in the log and in Validation's report
            }
        }

        // ------------------------------------------------------------------ in-player channel list / groups
        // rows of the group list: the name and the number of channels
        struct GroupRows : ui::ListView::Adapter {
            explicit GroupRows(LivePlayerScreen *s) : screen(s) {}

            int count() override { return (int) screen->nav.groups().size(); }

            C2DObject *createRow(float w, float h) override {
                Row r;
                r.bg = new ui::RowFrame(w, h);
                r.name = ui::label(r.bg, "", theme::BODY, 40, ui::Label::centerOffset(theme::BODY, h));
                r.count = ui::label(r.bg, "", theme::CAPTION, 0, ui::Label::centerOffset(theme::CAPTION, h),
                                    ui::Weight::Regular, theme::textMuted());
                r.count->setAlign(ui::Align::Right, w - 14);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int i, bool selected, bool focused) override {
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    r.count->setText(std::to_string(screen->nav.count(i)));
                    r.name->setMaxWidth(r.bg->getSize().x - 40.0f - r.count->width() - 26);
                    r.name->setText(screen->nav.name(i));
                    r.name->setWeight(selected ? ui::Weight::SemiBold : ui::Weight::Regular);
                    if (screen->nav.name(i) == tr("live.all_channels")) {
                        ui2::orShorter(r.name, r.bg->getSize().x - 40 - r.count->width() - 26, selected, tr("ui2.live.all"));
                    }
                    r.name->setColor(focused ? theme::textStrong() : selected ? theme::textPrimary()
                                                                              : theme::textSecondary());
                    r.count->setColor(focused ? theme::textSecondary() : theme::textMuted());
                    r.bg->setState(focused);
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::Label *name;
                ui::Label *count;
            };
            LivePlayerScreen *screen;
            std::vector<Row> rows;
        };

        // rows of the channel list: number, logo (only one already in memory: no download while streaming), name,
        // the playing mark and the favorite star
        struct ChannelRows : ui::ListView::Adapter {
            explicit ChannelRows(LivePlayerScreen *s) : screen(s) {}

            int count() override { return (int) screen->nav.channels().size(); }

            C2DObject *createRow(float w, float h) override {
                namespace D = ui2::drawer;
                Row r;
                r.bg = new ui::RowFrame(w, h);
                r.logo = new ui::LogoView(FloatRect(D::LOGO_X, (h - D::LOGO_H) / 2, D::LOGO_W, D::LOGO_H), 20, 4, 1.25f);
                r.logo->setCornersRadius(theme::corner());
                r.bg->add(r.logo);
                r.name = ui::label(r.bg, "", theme::BODY, D::NAME_X, 0, ui::Weight::SemiBold);
                r.on = ui::label(r.bg, "", theme::CAPTION, D::NAME_X, 44, ui::Weight::Regular, theme::textSecondary());
                r.play = new ui::Pictogram(ui::Pict::Play, 22, theme::accentText());
                r.play->setPosition(w - 42, (h - 22) / 2);
                r.bg->add(r.play);
                r.star = new ui::Pictogram(ui::Pict::StarFilled, 22, theme::accentText());
                r.star->setPosition(w - 76, (h - 22) / 2);
                r.bg->add(r.star);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int i, bool selected, bool focused) override {
                const LiveCatalog &live = screen->app.session().live;
                int ci = screen->nav.channels()[(size_t) i];
                const LiveChannel &c = live.channels()[(size_t) ci];
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    std::shared_ptr<ImageSet> img = screen->app.images().get(c.icon);   // memory only: no request
                    r.logo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
                    const std::string show = ui2::onAir(screen->app, c);       // what the session knows; never asked here
                    const bool star = screen->app.library().isFavorite(ContentType::Live, c.id), plays = ci == screen->nav.playing();
                    const float room = r.bg->getSize().x - ui2::drawer::NAME_X - (star ? 90 : 56);
                    ui2::logoGround(r.logo, img);
                    r.name->setMaxWidth(room);
                    r.name->setText(c.name);
                    r.name->setColor(focused ? theme::textStrong() : theme::textPrimary());
                    r.name->setPosition(ui2::drawer::NAME_X, show.empty() ? ui::Label::centerOffset(theme::BODY, r.bg->getSize().y) : 7);
                    r.on->setMaxWidth(room);
                    r.on->setText(show);
                    ui2::show(r.play, plays);
                    ui2::show(r.star, star);
                    r.bg->setState(focused);
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::LogoView *logo;
                ui::Label *name;
                ui::Label *on = nullptr;             // what is on
                ui::Pictogram *play = nullptr, *star = nullptr;
            };
            LivePlayerScreen *screen;
            std::vector<Row> rows;
        };

        // shows the panels as the navigation has them
        void syncPanels() {
            livenav::Panel p = nav.panel();
            bool lists = p == livenav::Panel::Channels || p == livenav::Panel::Groups;
            bool groups = p == livenav::Panel::Groups;
            if (p != livenav::Panel::None) {
                setOverlay(false);   // the channel line would sit under the panel
            }
            drawer->setVisibility(lists ? Visibility::Visible : Visibility::Hidden);
            if (lists) {
                groupsTitle->setVisibility(groups ? Visibility::Visible : Visibility::Hidden);
                groupList->setVisibility(groups ? Visibility::Visible : Visibility::Hidden);
                groupList->setFocused(groups);
                channelList->setFocused(!groups);
                if (groups) {
                    if (nav.groupSelected() != groupList->selected() && drawnGroups) {
                        groupList->moveSelection(nav.groupSelected() - groupList->selected());
                    } else {
                        groupList->setSelected(nav.groupSelected());
                    }
                }
                drawnGroups = groups;
                // the same group: the selection glides; another group: the list is bound again
                int shownGroup = nav.groupShown();
                if (shownGroup == drawnGroup && (int) nav.channels().size() == drawnCount) {
                    if (nav.channelSelected() != channelList->selected()) {
                        channelList->moveSelection(nav.channelSelected() - channelList->selected());
                    } else {
                        channelList->reload();   // the playing mark / stars
                    }
                } else {
                    channelList->reload();
                    channelList->setSelected(nav.channelSelected());
                }
                drawnGroup = shownGroup;
                drawnCount = (int) nav.channels().size();
                channelsTitle->setText(nav.name(shownGroup));
                channelsCount->setText(nav.channels().empty() ? "" : fmt::number((long long) nav.channels().size()));
                channelsEmpty->setText(nav.channels().empty() ? tr("live.no_channels") : "");
                // size first: the hint bar picks its compact layout from its width when the hints change
                drawerHints->setSize((groups ? ui2::drawer::GROUPS_W : ui2::drawer::W) - 2 * ui2::drawer::PAD, layout::HINTS_H);
                if (groups) {
                    drawerHints->setHints({{A::Confirm, tr("common.open")}, {A::Back, tr("common.back")}});
                } else {
                    drawerHints->setHints({{A::Confirm, tr("live.watch")}, {A::Tabs, tr("live.group")},
                                           {A::ChannelList, tr("live.groups")}, {A::Back, tr("common.close")}});
                }
            } else {
                drawnGroup = -1;   // bound again when it opens
                drawnGroups = false;
            }
            bool guideShown = p == livenav::Panel::Guide;
            placePanels(lists, groups, guideShown);
            guidePanel->setVisibility(guideShown ? Visibility::Visible : Visibility::Hidden);
            // the technical info would sit under the guide: hidden meanwhile, back after
            info->setVisibility(infoWanted && !guideShown ? Visibility::Visible : Visibility::Hidden);
            if (guideShown) {
                renderGuide(app.now());
            }
        }

        // ------------------------------------------------------------------ in-player guide

        // where the guide of a channel comes from (None: "no program information" without a request)
        epg::Source guideSource(const LiveChannel &c) const {
            return epg::sourceFor(app.session().profile.type, c, !app.session().live.guideUrls.empty());
        }

        // asks the source for the playing channel's guide when it has one and the answer it has is due
        void requestGuide() {
            const LiveChannel &c = channel(index);
            epg::Source source = guideSource(c);
            if (source == epg::Source::None) {
                return;   // no request: the source has no guide for this channel
            }
            epg::Cache &cache = app.session().guide;
            int64_t now = clockx::unixNow();
            if (!cache.due(c.id, now)) {
                return;
            }
            bool offline = app.session().offline;
            if (offline && source != epg::Source::Xmltv) {
                cache.failed(c.id, now);   // the provider is out of reach: not "loading" forever
                return;
            }
            cache.loading(c.id, now);
            App *a = &app;
            unsigned serial = app.session().serial;
            std::string id = c.id;
            std::weak_ptr<bool> alive = guideAlive;
            app.sources().loadGuide(app.session().profile, app.session().live, c, offline,
                                    [a, serial, id, alive, this](sources::GuideOutcome &o) {
                if (a->session().serial != serial) {
                    return;   // signed in to another source meanwhile
                }
                int64_t t = clockx::unixNow();
                if (o.ok) {
                    a->session().guide.store(id, std::move(o.programmes), t);
                } else {
                    a->session().guide.failed(id, t);
                }
                if (alive.lock()) {
                    guideDirty = true;
                }
            });
        }

        void layoutGuide(const epg::Cache::Entry &e, const epg::NowNext &nn, int64_t now) {
            namespace D = ui2::drawer;
            const float x = D::PAD, w = D::GUIDE_TEXT_W;
            float y = D::GUIDE_Y;
            if (nn.now >= 0) {
                const epg::Programme &p = e.programmes[(size_t) nn.now];
                nowTag->setPosition(x, y);
                nowTitle->setText(p.title);
                nowTitle->setPosition(x, y + 32);
                y += 32 + nowTitle->height() + 16;
                nowTrack->setPosition(x, y);
                nowFill->setSize(std::max(1.0f, (float) (w * epg::progress(p, now))), 4);
                nowTime->setText(clockx::localTimeOf(p.start) + " \xE2\x80\x93 " + clockx::localTimeOf(p.stop) + "  \xC2\xB7  "      // i18n-exempt
                                 + tr("live.minutes_left", {std::to_string(epg::minutesLeft(p, now))}));
                nowTime->setPosition(x, y + 16);
                y += 16 + 32 + 20;
                nowDesc->setText(p.description);
                nowDesc->setPosition(x, y);
                y += p.description.empty() ? 0 : nowDesc->height() + 34;
                for (C2DObject *o: std::initializer_list<C2DObject *>{nowTag, nowTime, nowTitle, nowTrack}) {
                    ui2::show(o, true);
                }
                ui2::show(nowDesc, !p.description.empty());
            }
            if (nn.next >= 0) {
                nextTag->setPosition(x, y);
                ui2::show(nextTag, true);
                y += 32;
                for (int k = 0; k < 3 && nn.next + k < (int) e.programmes.size(); k++) {
                    const epg::Programme &p = e.programmes[(size_t) (nn.next + k)];
                    nextLines[k]->setText(clockx::localTimeOf(p.start) + "   " + p.title);
                    nextLines[k]->setColor(k == 0 ? theme::textPrimary() : theme::textSecondary());
                    nextLines[k]->setPosition(x, y);
                    ui2::show(nextLines[k], true);
                    y += 46;
                }
            }
        }

        // the guide of the channel shown (the zap target while zapping): the programme on air with its time,
        // progress and description, then the next ones - or one clean line when there is nothing to show
        void renderGuide(double t) {
            guideDirty = false;
            lastGuide = t;
            int shownIndex = pendingIndex >= 0 ? pendingIndex : index;
            const LiveChannel &c = channel(shownIndex);
            guideName->setText(c.name);
            std::string group = app.session().live.categoryName(c.categoryId);
            guideMeta->setText(c.num > 0 ? std::to_string(c.num) + (group.empty() ? "" : "   \xC2\xB7   " + group) : group);
            if (pendingIndex < 0) {
                requestGuide();   // never for every channel passed while zapping
            }
            for (C2DObject *o: std::initializer_list<C2DObject *>{nowTag, nowTime, nowTitle, nowTrack, nowDesc, nextTag,
                                                                  nextLines[0], nextLines[1], nextLines[2]}) {
                o->setVisibility(Visibility::Hidden);
            }
            bool none = guideSource(c) == epg::Source::None;
            const epg::Cache::Entry &e = none ? noGuide : app.session().guide.get(c.id);
            int64_t now = clockx::unixNow();
            std::string state;
            bool loading = false;
            epg::NowNext nn;
            if (none || e.state == epg::Cache::State::Empty) {
                state = tr("live.no_program");
            } else if (e.state == epg::Cache::State::Failed) {
                state = tr("live.program_failed");
            } else if (e.state == epg::Cache::State::Missing || e.state == epg::Cache::State::Loading) {
                state = tr("live.program_loading");
                loading = true;
            } else {
                nn = epg::nowNext(e.programmes, now);
                if (nn.now < 0 && nn.next < 0) {
                    state = tr("live.no_program");   // everything it sent has ended
                }
            }
            guideState->setText(state);
            const std::shared_ptr<ImageSet> img = app.images().get(c.icon);
            guideLogo->set(c.name, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
            ui2::logoGround(guideLogo, img);
            if (state.empty()) {
                layoutGuide(e, nn, now);
            }
        }

        std::vector<int> list;
        int index;
        std::function<void(const std::string &)> onExit;
        livenav::Navigator nav;   // the channel list / group list / guide (after `list`: built from it)
        GroupRows groupRows;
        ChannelRows channelRows;
        RectangleShape *drawer = nullptr;
        ui::Label *groupsTitle = nullptr;
        ui::ListView *groupList = nullptr;
        ui::Label *channelsTitle = nullptr;
        ui::Label *channelsCount = nullptr;
        ui::ListView *channelList = nullptr;
        ui::Label *channelsEmpty = nullptr;
        ui::HintBar *drawerHints = nullptr;
        int drawnGroup = -1;
        int drawnCount = -1;
        bool drawnGroups = false;
        RectangleShape *guidePanel = nullptr;
        ui::Label *guideName = nullptr;
        ui::Label *guideMeta = nullptr;
        ui::Label *guideState = nullptr;
        ui::Label *nowTag = nullptr;
        ui::Label *nowTime = nullptr;
        ui::Label *nowTitle = nullptr;
        RectangleShape *nowTrack = nullptr;
        RectangleShape *nowFill = nullptr;
        ui::Label *nowDesc = nullptr;
        ui::Label *nextTag = nullptr;
        ui::Label *nextLines[3] = {nullptr, nullptr, nullptr};
        epg::Cache::Entry noGuide;          // what a channel without a guide source shows
        bool guideDirty = false;
        double lastGuide = 0;
        std::shared_ptr<bool> guideAlive = std::make_shared<bool>(true);   // guide answers after the screen left
        bool infoWanted = false;
        int pendingIndex = -1;
        double zapAt = 0;
        std::string format = "ts";
        CancelToken linkToken;   // Stalker: the create_link request of the current open
        stability::FormatPlan plan;
        StabilityPreset preset = StabilityPreset::Balanced;
        stability::Recovery recovery;
        bool historyRecorded = false;
        bool overlayVisible = true;
        double lastInput = 0;
        double lastRefresh = 0;

        VideoTexture *video;
        RectangleShape *top;
        RectangleShape *bottom;
        RectangleShape *info;
        ui::Label *title;
        ui::Label *subtitle;
        ui::Label *clock;
        ui::Label *status;

        screens::InfoPanel infoPanel;
        ui::HintBar *hints;
    };
}

namespace screens {
    Screen *makeLivePlayer(App &app, const std::vector<int> &channels, int index,
                           std::function<void(const std::string &)> onExit, livenav::Group group) {
        return new LivePlayerScreen(app, channels, index, std::move(onExit), group);
    }
}
