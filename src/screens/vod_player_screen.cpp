// Movie / episode playback on the proven pPlay backend (player/playback + pplay VideoTexture).
//
// Same mpv instance, options and recovery logic as Live TV, plus what VOD needs:
//   - resume: mpv's per-file "start" option at exactly the saved position (precise seek, see Playback)
//   - seeking: Left/Right 10 s, L2/R2 1 min; presses accumulate and one keyframe seek is sent when they stop
//   - tracks: picked automatically when the file loads (Settings: audio language, subtitle mode/language),
//     switched at runtime from the Options panel through mpv's aid / sid (no reload)
//   - progress (app/vod_progress): the store every 5 s, history.json every 15 s; on pause, Circle, next
//     episode and app exit the position is queried from mpv right before stopping and written at once
//   - overlay: hides 4 s after the last input while playing (player/hud_logic.h)
//   - episodes: L1/R1 previous/next, an "Up next" panel at the end (app/auto_next.h for both moments below):
//     * Continue Watching: once 45 s or less remain, the episode is complete for Continue Watching (CompletionLatch)
//       and the next episode becomes the series' Continue Watching entry at 0 s right away (LibraryStore::markUpNext),
//       whatever happens next - exit, end of file, Auto-play off, Watch credits.
//     * The Next Episode card (Settings > Playback > Auto-play next episode, on by default): 45 s before the end (or
//       the time chosen in Settings > Playback > Show the Next Episode card: 15 / 30 / 45 / 60 / 90 s) a
//       compact card bottom right (NEXT EPISODE / S02 E05 · title / [Play now]  Watch credits / a thin bar) counts
//       its 7 seconds and then starts the next episode without waiting for the end of file. Play now (Cross /
//       Enter) starts it at once, Watch credits (Circle / Esc) dismisses it for this playback. Only while it is shown
//       do Cross / Circle mean that. An end of file is the transition too, exactly once; playback errors never are.
//       Every transition is startItem(), the same path as L1 / R1.
//     Every entry point builds the queue with screens::playSeriesEpisode; when the series' catalog was not in
//     memory (Continue Watching right after start), the player asks for it once and completes its queue then.
//   - video geometry (player/display): Aspect Ratio, Crop / Fill, Zoom and Position in the Options panel's Video
//     menu, mpv properties set at runtime (no reload: position, pause state and tracks stay). The Settings
//     defaults apply when the player opens; a change in the panel lasts for this playback only, unless the
//     user chooses "Set as default" there
//   - offline: a downloaded item (VodItem::localPath) opens the local file through the same Playback /
//     mpv path; tracks, video geometry, resume and progress work identically. Progress is kept in the download's
//     profile (the library switches to it while the player is open)
//   - downloads pause while the player is open (App::setPlaybackActive): decoding comes first
//   - Stalker / MAG sources: every open asks the portal for a fresh address (create_link) and plays it with the MAG
//     User-Agent; an episode without its play command waits for the series' episode list
//   - Local Media (VodItem::localMedia): a file from the console's storage, same player and Options panel, but no
//     history, favorites or next episode (it belongs to no source). Its position is kept for the whole console under
//     the file's resume id (localmedia::resumeId; Resume / Start over in Local Media); typed addresses and .strm links
//     are never remembered
//   - external subtitles (player/external_subtitles.h), loaded once the file is: subtitle files next to a local file,
//     a media server's subtitle files for the item, a Stremio stream's own subtitles. Each is read on a worker,
//     converted to UTF-8 (this mpv build has no iconv) and added as a track; the automatic choice then runs again
//     unless a track was picked by hand. Options > Subtitles > Timing moves them (this item only, kept on reconnect).

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

#include "common.h"
#include "../core/format.h"
#include "../iptv/mediabrowser.h"
#include "../iptv/stream_quality.h"
#include "../iptv/xtream.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../app/auto_next.h"
#include "../app/playback_progress.h"
#include "../app/series_plan.h"
#include "../app/stream_choice.h"
#include "../app/edition.h"
#include "../app/subtitle_fetch.h"
#include "../player/display.h"
#include "../player/dovi.h"
#include "../player/external_subtitles.h"
#include "../player/subtitle_check.h"
#include "../player/subtitle_files.h"
#include "../media/local_media.h"
#include "../player/hwdec/broker.h"
#include "../player/hud_logic.h"
#include "../ui/pictogram.h"
#include "../app/source_info.h"
#include "../player/subtitle_files.h"
#include "../player/subtitle_style.h"
#include "../platform/fs.h"
#include "../ui/option_input.h"
#include "../player/pplay/video_texture.h"
#include "../downloads/download_model.h"
#include "../torrent/engine.h"
#include "../core/hash.h"
#include "../torrent/mpv_bridge.h"
#include "../app/player_steps.h"
#include "../app/system_ui_pause.h"
#include "../ui2/art_book.h"
#include "../ui2/opening.h"
#include "../ui2/parts.h"
#include "../ui2/shapes.h"
#include "../ui2/title_art.h"
#include "../ui2/ui2.h"

#include "../ui2/patience.h"
#include "../ui2/glass.h"
#include "../ui2/receive_buffer.h"
// the player waits for data as ui2/patience.h says, and asks for a larger receive buffer (ui2/receive_buffer.h)
#define POLICY(preset) patience::policy(preset, false)
#define OPEN_OPTIONS(url, start) withReceiveBuffer(openOptions(start), url)

using namespace c2d;
using namespace iptv;
using screens::VodItem;

namespace {

    // an item id as the log shows it: a local file's id is its path ("local:/usb0/<folder>/<name>"), never logged
    std::string logId(const std::string &id) {
        return id.compare(0, 6, "local:") == 0 ? "[local file]" : id;   // i18n-exempt: log text
    }

    const double SEEK_COMMIT_DELAY = 0.45;    // seconds after the last seek press
    const double END_MARGIN = 30;             // an end of file this close to the duration is the real end


    // Options > Subtitles > Timing (mpv sub-delay, seconds; positive = shown later). Next cycle §11.2: 0.25 s steps
    // from 0.00 with no user-facing limit (1.0.0: 21 uneven steps within 10 s), in the timing adjuster
    // (screens::makeTimingAdjuster, logic app/player_steps.h)

    // "1.50" -> "1,50" where the menu language writes a decimal comma (§10)
    std::string localDecimal(std::string number) {
        const size_t dot = number.find('.');
        if (dot != std::string::npos) {
            number.replace(dot, 1, tr("format.decimal_point"));
        }
        return number;
    }

    // "+0.25 s (later)", "−1.50 s (earlier)"; 0: "0.00 s (in sync)"
    std::string delayText(double seconds) {
        if (std::fabs(seconds) < 0.001) {
            return tr("subtitle.timing_none");
        }
        return tr(seconds > 0 ? "subtitle.timing_later" : "subtitle.timing_earlier",
                  {std::string(seconds > 0 ? "+" : "\xE2\x88\x92") + localDecimal(diag::format("%.2f", std::fabs(seconds)))});
    }

    // the timing chosen for an item stays with it while V7 runs (stopped and resumed, opened again): §11.2
    std::map<std::string, double> &itemTimings() {
        static std::map<std::string, double> m;
        return m;
    }

    // Options > Playback speed (§12): mpv keeps the pitch (scaletempo, audio-pitch-correction: on by default)
    using playersteps::SPEEDS;
    using playersteps::SPEED_COUNT;

    std::string speedText(double speed) {
        std::string n = diag::format("%.2f", speed);
        while (n.back() == '0') {
            n.pop_back();
        }
        if (n.back() == '.') {
            n.pop_back();
        }
        return n + "\xC3\x97";   // "1.25×"
    }

    // most subtitle files loaded per kind of source (a sidecar folder: subfiles::MAX_SIDECARS)
    constexpr size_t MAX_ONLINE_SUBTITLES = 8;

    // a stream's identity across re-asks (addresses change and expire): its add-on and what it says about itself
    std::string optionKey(const sources::StreamOption &o) {
        return streamchoice::pickKey(o);
    }


    // the log's English status names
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

    std::string episodeTitle(const VodItem &it) {
        return it.title.empty() ? tr("episode.number", {std::to_string(it.episode)}) : it.title;
    }

    class VodPlayerScreen : public Screen, public ui::ListView::Adapter {
    public:
        VodPlayerScreen(App &a, std::vector<VodItem> items, int start, bool resumeFirst,
                        std::function<void(const std::string &)> exitCallback)
                : Screen(a), queue(std::move(items)), index(start), resumeOnStart(resumeFirst),
                  onExit(std::move(exitCallback)), tracker(a.library(), &clockx::unixNow) {
            setFillColor(theme::videoBackground());
            geometry = app.settings().get().defaultGeometry();
            app.setPlaybackActive(true);
            // the decoder the setting asks for (an A/B switch of an earlier playback does not carry over)
            app.playback().setHardwareDecoding(hwdec::Broker::get().usable());
            video = new VideoTexture(app.playback().backend(), {theme::SCREEN_W, theme::SCREEN_H});
            video->setShowGate([this]() { return app.playback().pictureReady(); });   // NG20: colour plan
            add(video);
            buildOverlay();
            buildCentre();
            buildPanel();
            buildInfo();
            buildNextPanel();
        }

        ~VodPlayerScreen() override {
            linkToken.cancel();
            std::string err;
            if (app.streamPrefs().dirty() && !app.streamPrefs().save(&err)) {
                LOG_W("player", "stream choices not saved: %s", err.c_str());
            }
            cancelSubtitleLoads();
            checkToken.cancel();
            requestSubtitleCheck();   // NG25: before the stop (what played is still known)
            app.playback().stop();
            closeTorrent();   // NG27: after the stop: a read mpv still waits in ends at once
            app.playback().setUserAgent("");
            app.setPlaybackActive(false);
            if (!previousProfile.empty()) {
                app.library().setProfile(previousProfile);   // back to the signed-in profile
            }
        }

        const char *name() const override { return "vod-player"; }

        Arrival arrival() const override { return Arrival::None; }

        bool animating() const override { return true; }

        bool ticksUnderModal() const override { return true; }   // under the choice picker: playback goes on

        void onEnter() override {
            startItem(index, resumeOnStart);
        }

        // the app is closing with this player open: keep the exact position
        void onAppExit() override {
            if (!finished) {
                saveFinal("app exit");
            }
        }

        // the system's interface over V7: a close or "Turn off PS4" may follow without notice (app/system_ui_pause.h)
        void onSystemUi(bool over) override {
            Playback &pb = app.playback();
            const PlaybackState s = pb.state();
            const bool playing = !finished && (s == PlaybackState::Playing || s == PlaybackState::Buffering);
            switch (systemPause.change(over, playing, s == PlaybackState::Paused)) {
                case sysui::Action::SaveAndPause:
                    saveFinal("system interface", false);   // log reason i18n-exempt
                    pb.setPaused(true);
                    LOG_I("player", "system interface over V7: position written, film paused until V7 is in front");
                    break;
                case sysui::Action::Resume:
                    LOG_I("player", "V7 in front again: the film V7 paused plays on");
                    pb.setPaused(false);
                    break;
                case sysui::Action::None:
                    break;
            }
            refresh(app.now());
        }

        // ------------------------------------------------------------------ frame
        void tick(double now) override {
            Playback &pb = app.playback();
            pb.setFramesRendered(video->getFramesRendered());
            pb.setRenderTiming(video->renderTiming());
            if (!finished) {
                supervise(now);
            }
            if (pendingSeek && now >= seekCommitAt) {
                pendingSeek = false;
                LOG_I("player", "seek to %.1fs", seekTarget);
                pb.seekTo(seekTarget);
                lastSeekAt = now;
                tracker.seekCommitted(seekTarget, now);
                reportStremio(StremioAccount::Moment::Seek, seekTarget);
                lastActivity = now;
            }
            bool sampling = pb.state() == PlaybackState::Playing || pb.state() == PlaybackState::Paused
                            || pb.state() == PlaybackState::Buffering;
            // NG21: an add-on's status clip is not the title: its length and position never reach the library
            if (!statusClipPlaying) {
                tracker.observe(sampling ? pb.position() : -1, pb.duration(), pb.started() && sampling, now);
            }
            if (!finished && !statusClipPlaying) {
                updateCompletion(now);
                VodProgress::Due due = tracker.due(now);
                if (due != VodProgress::Due::None) {
                    saveProgress(due == VodProgress::Due::Disk);
                }
            }
            if (!languagesRecorded && !pb.trackList().empty()) {
                languagesRecorded = true;   // offered in Settings > preferred languages
                for (const auto &t: pb.trackList()) {
                    std::string lang = tracks::effectiveLanguage(t);
                    if (!lang.empty()) {
                        app.session().seenLanguages.insert(lang);
                    }
                }
            }
            // NG21: an add-on's status clip ("downloading", "failed access") plays like a film: never remembered as
            // this title's stream, and an automatic choice hands over to the next stream
            if (clipCheckPending && pb.started() && streamChosen < streamOptions.size()) {
                if (clipCheckSince < 0) {
                    clipCheckSince = now;
                }
                if (pb.duration() > 0) {
                    clipCheckPending = false;
                    if (streamchoice::statusClipLength(pb.duration(), item().durationHint)) {
                        LOG_I("player", "add-on stream %zu is a status clip of %.0f s (runtime %.0f s), not the film",
                              streamChosen + 1, pb.duration(), item().durationHint);
                        verifyPending = false;
                        statusClipPlaying = true;   // until another stream plays (playOption)
                        if (!tryNextSource("a status clip of the add-on")) {   // log reason i18n-exempt
                            app.toast(tr("source.status_clip"));
                        }
                    }
                } else if (now - clipCheckSince > 5) {
                    clipCheckPending = false;   // no duration (a live stream): nothing to judge
                }
            }
            if (verifyPending && !clipCheckPending && pb.started() && streamChosen < streamOptions.size()) {
                verifyPending = false;
                startedAt = now;
                playedKey = currentKey;      // from now on a lost connection is opened again, not given up for the list
                app.reliability().played(streamOptions[streamChosen].addonId);
                const StreamInfo &si = pb.info();
                quality::Verified v;
                v.width = si.width;
                v.height = si.height;
                v.videoCodec = si.videoCodec;
                v.bitDepth = quality::bitDepthOf(si.pixelFormat);
                v.transfer = si.transfer;
                v.audioCodec = si.audioCodec;
                v.audioChannels = si.channels;
                for (const auto &t: pb.trackList()) {
                    if (t.kind == tracks::Kind::Subtitle && !t.external && !t.lang.empty()) {
                        v.subtitleLanguages.push_back(tracks::normalizeLanguage(t.lang));   // §4: in the stream itself
                    } else if (t.kind == tracks::Kind::Audio && !t.external && !t.lang.empty()) {
                        v.audioLanguages.push_back(tracks::normalizeLanguage(t.lang));      // NEXT1-FIX1 §3
                    }
                }
                screens::setMeasuredStream(app, item().id, streamOptions[streamChosen], v);
                LOG_I("player", "add-on stream %zu measured: %s", streamChosen + 1, quality::summary(v).c_str());
                // it plays: the title's stream next time (and the series' release for the next episode); saved when
                // the player closes
                app.streamPrefs().remember(item().id, isEpisode() ? item().seriesId : "",
                                           streamchoice::remember(streamOptions[streamChosen], !pickedStream.empty(),
                                                                  clockx::unixNow()));
            }
            // the stream chosen for this playback is waited for longer than a remembered one: only the list follows it
            const double wantedWait = currentKey.empty() && pickedStream.empty() ? WANTED_WAIT : CHOSEN_WAIT;
            if (pendingStart && firstOptionAt >= 0 && now - firstOptionAt >= wantedWait) {
                startAddonStream("its add-on did not answer in time");   // log reason i18n-exempt
            }
            if (pb.subtitlesDisabledByRenderer() && !subtitleWarningShown) {
                subtitleWarningShown = true;
                app.toast(tr("player.subtitles_unsupported"), ToastKind::Error);
            }
            // NATIVE5: Dolby Vision profile 5 found in the film itself (player/dovi.h): said once a file
            if (pb.info().dolbyVision == dovi::PROFILE_5 && !dolbyWarningShown) {
                dolbyWarningShown = true;
                app.toast(tr("player.dv_profile5"), ToastKind::Error);
            }
            askCatalog(now);
            completeQueue();
            retryAwaitingInfo();
            if ((!finished || countdown.afterEnd()) && updateCountdown()) {
                if (countdown.afterEnd() || finished) {
                    startNext("card countdown after the end of file");   // log reason i18n-exempt
                } else {
                    advance("card countdown");   // log reason i18n-exempt
                }
                return;
            }
            bool paused = pb.state() == PlaybackState::Paused;
            bool playing = recovery.status() == stability::Status::Playing && !paused;
            if (playing && !wasPlaying) {
                lastActivity = now;   // playback (re)started: the overlay stays for the full 4 s
            }
            wasPlaying = playing;
            hud::State h;
            h.visible = overlayVisible;
            h.playing = playing;
            h.paused = paused;
            h.panelOpen = panelOpen;
            h.seekPending = pendingSeek;
            h.finished = finished;
            h.lastActivity = lastActivity;
            if (hud::shouldAutoHide(h, now) || (choosing && overlayVisible)) {
                setOverlay(false);   // 1.1.0: nothing of the player shows through the start's source sheet
            }
            openingPage->tick(now);
            glass->tick(now);
            if (now - lastRefresh >= 0.25) {
                lastRefresh = now;
                refresh(now);
            }
        }

        // ------------------------------------------------------------------ input
        void handleInput(const InputEvent &e) override {
            lastActivity = app.now();
            if (panelOpen) {
                panelInput(e);
                return;
            }
            if (finished) {
                endInput(e);
                return;
            }
            // the countdown panel has Cross / Circle only while it is shown; everything else works as always
            if (countdown.visible() && (e.button == PadButton::Cross || e.button == PadButton::Circle)) {
                if (e.repeat) {
                    return;
                }
                if (e.button == PadButton::Cross && countdown.playNow()) {
                    advance("play now");   // log reason i18n-exempt
                } else if (e.button == PadButton::Circle && countdown.cancel()) {
                    LOG_I("player", "next episode card: watch credits (no automatic next episode for this playback)");
                    showNextPanel(false);
                    refresh(app.now());
                }
                return;
            }
            switch (e.button) {
                case PadButton::Circle:
                    if (!e.repeat) {
                        exit();
                    }
                    return;
                case PadButton::Cross: {
                    if (e.repeat) {
                        return;
                    }
                    stability::Status s = recovery.status();
                    if (s == stability::Status::Failed || s == stability::Status::Refused
                        || s == stability::Status::Reconnecting) {
                        LOG_I("player", "retry requested by the user (%s)", statusName(s));
                        recovery.retryNow(app.now());
                        open(tracker.position());
                    } else if (hudFocus >= 0 && overlayVisible) {
                        pressControl(hudFocus);
                    } else {
                        togglePause();
                    }
                    return;
                }
                case PadButton::Left:
                case PadButton::Right:
                    if (hudFocus >= 0 && overlayVisible) {
                        // along the HUD's buttons (no wrap)
                        int to = hudFocus + (e.button == PadButton::Left ? -1 : 1);
                        if (to >= 0 && to < HUD_CONTROLS) {
                            hudFocus = to;
                        }
                        refresh(app.now());
                        return;
                    }
                    seekBy(e.button == PadButton::Left ? -10 : 10);
                    return;
                case PadButton::Down:
                    // the HUD's buttons: Down from the timeline (once the HUD is shown), on the play button
                    if (overlayVisible && hudFocus < 0 && !e.repeat) {
                        hudFocus = 1;
                    }
                    setOverlay(true);
                    refresh(app.now());
                    return;
                case PadButton::Up:
                    hudFocus = -1;   // back to the timeline
                    setOverlay(true);
                    refresh(app.now());
                    return;
                case PadButton::L2:
                case PadButton::R2:
                    seekBy(e.button == PadButton::L2 ? -60 : 60);
                    return;
                case PadButton::L1:
                case PadButton::R1:
                    if (!e.repeat && isEpisode()) {
                        int target = index + (e.button == PadButton::L1 ? -1 : 1);
                        if (target >= 0 && target < (int) queue.size()) {
                            saveFinal("episode change");
                            startItem(target, true);
                        }
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        openPanel(MENU_MAIN);
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        info->setVisibility(info->isVisible() ? Visibility::Hidden : Visibility::Visible);
                        refresh(app.now());
                    }
                    return;
                case PadButton::Square:
                    if (!e.repeat && !item().localMedia) {   // a local file is nobody's favorite
                        const VodItem &it = item();
                        ContentType t = isEpisode() ? ContentType::Series : ContentType::Movie;
                        const std::string &id = isEpisode() ? it.seriesId : it.id;
                        bool on = app.library().toggleFavorite(t, id);
                        app.favoriteChanged(t, id, on, isEpisode() ? it.seriesName : it.title, it.image);
                        app.saveLibrary();
                        app.toast(tr(on ? "favorites.added" : "favorites.removed"));
                        setOverlay(true);
                    }
                    return;
                default:
                    setOverlay(true);
                    return;
            }
        }

    private:
        enum class Row;
        struct PanelRow;
        struct PanelItem;
        const VodItem &item() const { return queue[(size_t) index]; }

        bool isEpisode() const { return item().type == ContentType::Series; }

        // ------------------------------------------------------------------ playback
        void startItem(int i, bool resume) {
            if (itemOpened) {
                requestSubtitleCheck();   // NG25: the item before (an automatic next, an episode picked)
            }
            itemOpened = true;
            systemPause.userChanged();   // another item: V7's own pause belonged to the one before
            itemGen++;        // NG28: answers for the item before are dropped (never by its index: see openAddon)
            closeTorrent();   // NG27: the item before played a torrent
            if (!playSessionId.empty()) {
                reportServer(mediabrowser::Report::Stop, tracker.position());   // the item before (an automatic next)
            }
            index = i;
            // a download of another (or a deleted) profile keeps its progress in that profile
            const std::string &owner = queue[(size_t) i].profileId;
            if (!owner.empty() && owner != app.library().profileId()) {
                if (previousProfile.empty()) {
                    previousProfile = app.library().profileId();
                }
                app.library().setProfile(owner);
            }
            finished = false;
            countdown.reset();
            showNextPanel(false);
            resolveNext();
            endPanel->setVisibility(Visibility::Hidden);
            pendingSeek = false;
            subtitleWarningShown = false;
            dolbyWarningShown = false;
            faultyNoticeShown = false;
            languagesRecorded = false;
            manualAudio = -1;
            manualSub = -2;
            {
                const auto kept = itemTimings().find(queue[(size_t) i].id);
                subtitleDelay = kept != itemTimings().end() ? kept->second : 0;   // §11.2: this item's own timing
            }
            playbackSpeed = 1;   // every item starts at 1x (Playback opens with speed=1)
            enhance::Control::get().setSpeed(1);
            pickedStream = queue[(size_t) i].pickedStream;   // a stream picked on the details page (this item)
            streamOptions.clear();
            streamOrder.clear();
            addonStates.clear();
            triedUrls.clear();
            triedKeys.clear();
            relinks.reset();
            currentKey.clear();
            fallbacks = 0;
            const Settings &s = app.settings().get();
            // Settings > Internet speed: on a slow connection a film holds more before it plays on (as Maximum stability)
            preset = s.connection == connection::Choice::Slow ? connection::rulesOf(s.connection).films : s.stability;
            recovery.begin(POLICY(preset), s.retryOnStall, false, app.now());
            // exactly the saved position (no seconds subtracted), when resuming an item in progress
            double start = tracker.begin(item(), resume && s.resumeVod, app.now());
            LOG_I("player", "%s %s (%s, %s), %s, stability %s, aspect %s, crop %s, zoom %d%%",
                  isEpisode() ? "episode" : "movie", logId(item().id).c_str(), item().extension.c_str(),
                  !item().streamUrl.empty() || item().localPath.empty() ? "stream" : "local file",
                  start > 0 ? diag::format("resume at %.3fs", start).c_str() : "from the start", stabilityName(preset),
                  display::aspectKey(geometry.aspect), display::cropKey(geometry.crop), geometry.zoom);
            lastActivity = app.now();
            open(start);
            setOverlay(true);
            refresh(app.now());
        }

        void open(double start) {
            Playback &pb = app.playback();
            const Settings &s = app.settings().get();
            const VodItem &cur = item();
            // §8: buffering by source: the console's storage (Local Media, downloads) or the network (a torrent sets
            // its own kind when its stream is ready). NEXT1 P8: a Local Media item that plays an address (a network
            // share's "v7smb://", a .strm file's stream) reads over the network: the network's buffering
            const bool fromStorage = cur.streamUrl.empty() && (!cur.localPath.empty() || cur.localMedia);
            pb.setBufferKind(fromStorage ? bufferpolicy::Kind::Local : bufferpolicy::Kind::Vod, preset);
            pb.applyOptions(substyle::mpvOptions(s.subtitleStyle));
            subtitleLift = 0;
            liftSubtitles();
            // precise absolute seeks for the resume start (mpv 0.34.1 default, set explicitly against configs)
            pb.applyOptions({{"hr-seek", "default"}});
            pb.applyOptions(display::mpvOptions(geometry, (int) theme::SCREEN_W, (int) theme::SCREEN_H));
            const VodItem &it = item();
            std::string container = it.extension.empty() ? "VOD" : it.extension;
            for (auto &c: container) {
                c = (char) toupper((unsigned char) c);
            }
            linkToken.cancel();
            checkToken.cancel();
            cancelSubtitleLoads();
            streamSubtitles.clear();
            streamVideo = stremio::VideoInfo();
            awaitingInfoStart = -1;
            if (it.localPath.empty() && !it.localMedia && app.session().profile.isStalker()) {
                openStalker(start, container);
                video->resetFrameStats();
                return;
            }
            if (it.localPath.empty() && !it.localMedia && app.session().profile.isAddon()) {
                openAddon(start, container);
                video->resetFrameStats();
                return;
            }
            if (serverItem()) {
                // a Jellyfin / Emby file as it is (no transcoding); the token goes in the address (registered secret)
                std::string url = app.sources().mediaServer().streamUrl(app.session().profile, it.id);
                pb.setUserAgent("");
                if (url.empty()) {
                    pb.prepare(container);
                    pb.failBeforeOpen(tr("media.signed_out"), "media server not signed in", false);   // i18n-exempt
                } else {
                    playSessionId = std::to_string(clockx::unixNow()) + "-" + it.id;
                    pb.open(url, container, OPEN_OPTIONS(url, start));
                    reportServer(mediabrowser::Report::Start, start);
                }
                video->resetFrameStats();
                return;
            }
            pb.setUserAgent("");
            // a downloaded copy / a local file plays from the disk (same backend, no provider request)
            std::string url = !it.streamUrl.empty() ? it.streamUrl
                              : !it.localPath.empty() ? it.localPath
                              : isEpisode() ? xtream::seriesUrl(app.session().profile, it.id, it.extension)
                                            : xtream::movieUrl(app.session().profile, it.id, it.extension);
            if (!it.streamUrl.empty()) {
                sources::StreamOption typed;   // an address of the user's own: its HLS variants are chosen like an add-on's
                typed.url = url;
                openHttp(typed, start, container);
            } else {
                pb.open(url, container, OPEN_OPTIONS(url, start));
            }
            video->resetFrameStats();
        }

        // Opens a stream with its own headers. An HLS address: its playlist is read first, so mpv takes the best variant
        // this console plays instead of simply the highest bitrate (which can be a 4K / HEVC one). A playlist that
        // cannot be read opens as it always did.
        void openHttp(const sources::StreamOption &o, double start, const std::string &container) {
            Playback &pb = app.playback();
            checkToken.cancel();   // a playlist still being read belongs to another source: its answer is dropped
            auto openNow = [this, o, start, container](int64_t hlsLimit) {
                Playback &p = app.playback();
                p.setUserAgent(o.userAgent);
                p.setRequestHeaders(o.headers);
                p.setHlsLimit(hlsLimit);
                Playback::OpenOptions opts = OPEN_OPTIONS(o.url, start);
                opts.ownReader = hlsLimit == 0 && !streamfacts::looksLikeHls(o.url);   // UI8A
                opts.fileName = o.filename;
                p.open(o.url, container, opts);
                refresh(app.now());
            };
            if (!streamfacts::looksLikeHls(o.url)) {
                openNow(0);
                return;
            }
            pb.prepare(container);
            checkToken = app.sources().addons().check(o, [this, openNow](const streamfacts::Check &c) {
                int best = c.hls ? streamfacts::bestVariant(c.master, app.reliability().limitMbps(app.now())) : -1;
                if (best >= 0) {
                    const streamfacts::HlsVariant &v = c.master.variants[(size_t) best];
                    LOG_I("player", "HLS: variant %d of %zu: %dx%d, %.1f Mbit/s, codecs '%s'", best + 1,
                          c.master.variants.size(), v.width, v.height, (double) v.bandwidth / 1e6, v.codecs.c_str());
                }
                openNow(best >= 0 ? c.master.variants[(size_t) best].bandwidth : 0);
            });
        }

        static Playback::OpenOptions withReceiveBuffer(Playback::OpenOptions o, const std::string &url) {
            o.extraLoadOptions = receivebuffer::option(url);
            return o;
        }

        Playback::OpenOptions openOptions(double start) {
            // NG25: what an earlier check found in this item's file (read before its tracks are chosen)
            subRecordKnown = subcheck::load(app.subtitleChecks().dir(), subcheck::key(subtitleIdentity()), subRecord);
            if (subRecordKnown) {
                LOG_I("player", "subtitle check (NG25) known for this item: %s", subRecord.summary.c_str());
            }
            hiddenFaultyLang.clear();
            Playback::OpenOptions o;
            o.start = start;
            o.chooseTracks = [this](const std::vector<tracks::Track> &list) { return chooseTracks(list); };
            o.chooseStandby = [this](const std::vector<tracks::Track> &list) { return chooseStandby(list); };
            o.onLoaded = [this]() { onFileLoaded(); };
            return o;
        }

        // ------------------------------------------------------------------ external subtitles
        void cancelSubtitleLoads() {
            for (auto &t: subtitleJobs) {
                t.cancel();
            }
            if (torrentHashStop) {
                torrentHashStop->store(true);   // NG27: its torrent reads end at once
                torrentHashStop.reset();
            }
            torrentHashAt = -1;
            subtitleJobs.clear();
            subtitleGen++;   // a result already on its way is dropped
        }

        // the file is loaded and its tracks chosen
        void onFileLoaded() {
            if (subtitleDelay != 0) {
                app.playback().setSubtitleDelay(subtitleDelay);   // a reconnect keeps this item's timing
            }
            if (playbackSpeed != 1) {
                applySpeed();   // a reconnect keeps the chosen speed
            }
            startExternalSubtitles();
            // NG25: the wanted language's track in the file shows nothing and nothing was rescued for it: said once
            if (!hiddenFaultyLang.empty() && !faultyNoticeShown) {
                bool rescued = false;
                for (const auto &t: subRecord.tracks) {
                    rescued |= !t.file.empty() && tracks::normalizeLanguage(t.lang) == hiddenFaultyLang;
                }
                if (!rescued) {
                    faultyNoticeShown = true;
                    LOG_I("player", "subtitle check (NG25): the '%s' track of this file shows nothing: not chosen",
                          hiddenFaultyLang.c_str());
                    app.toast(tr("subcheck.faulty", {tracks::languageName(hiddenFaultyLang)}));
                }
            }
        }

        // §9: the settings this item plays with: its source's own over the global ones (a download: the source it came
        // from; Local Media has no source and plays with the global settings)
        Settings playSettings() const {
            const VodItem &it = item();
            return it.localMedia ? app.settings().get() : app.sourceSettings(it.profileId);
        }

        // NG25: what identifies this item's file for the subtitle check (never written as it is: subcheck::key)
        std::string subtitleIdentity() const {
            const VodItem &it = item();
            if (!it.localPath.empty()) {
                return "file|" + it.localPath;   // i18n-exempt: a key
            }
            const std::string profile = !it.profileId.empty() ? it.profileId : app.session().profile.id;
            std::string id = profile + "|" + (isEpisode() ? "episode|" : "movie|") + it.id;   // i18n-exempt: a key
            if (app.session().profile.isAddon() && !it.localMedia) {
                id += "|" + currentKey;   // an add-on title's streams are different files
            }
            return id;
        }

        // NG25: the film stops (or the next one starts): a check of its subtitles when one was on without a line
        void requestSubtitleCheck() {
            if (index < 0 || index >= (int) queue.size()) {
                return;
            }
            Playback::Played p = app.playback().played();
            if (p.address.empty() || !subcheck::worthChecking(p.watched, p.fileFormat)) {
                return;
            }
            SubtitleCheckService::Request r;
            r.key = subcheck::key(subtitleIdentity());
            r.address = p.address;
            r.local = p.local;
            r.userAgent = p.userAgent;
            r.headers = p.headers;
            r.watched = p.watched;
            app.subtitleChecks().request(std::move(r));
        }

        // NG25: "Load from USB": the drives' subtitle files are listed on a worker, then offered in the choice picker
        void listDriveSubtitles() {
            driveToken.cancel();
            auto found = std::make_shared<std::vector<subfiles::DriveFile>>();
            driveToken = app.jobs().submit(JobPriority::High, "USB subtitles", [found](const CancelToken &) {   // i18n-exempt: job name
                std::vector<std::string> roots;
                std::vector<int> numbers;
                for (const auto &r: localmedia::detectRoots()) {
                    if (r.usb) {
                        roots.push_back(r.path);
                        numbers.push_back(r.number);
                    }
                }
                *found = subfiles::onDrives(roots, numbers, MAX_DRIVE_SUBTITLES);
            }, guarded([this, found]() {
                if (!panelOpen) {
                    return;
                }
                LOG_I("player", "USB subtitles: %zu file(s) found", found->size());
                if (found->empty()) {
                    app.toast(tr("subcheck.usb_none"));
                    return;
                }
                driveFiles = *found;
                std::vector<std::string> names;
                for (const auto &f: driveFiles) {
                    names.push_back("USB" + std::to_string(f.drive) + "  \xC2\xB7  " + f.name);   // i18n-exempt: a drive and a file name
                }
                app.push(screens::makeChoicePicker(app, tr("subcheck.load_usb"), names, -1, whileAlive([this](int c) {
                    if (c >= 0 && c < (int) driveFiles.size()) {
                        loadDriveSubtitle(driveFiles[(size_t) c]);
                    }
                })));
            }));
        }

        void loadDriveSubtitle(const subfiles::DriveFile &f) {
            extsubs::Candidate c;
            c.origin = extsubs::Origin::Drive;
            c.location = f.path;
            c.lang = f.lang;
            c.label = f.name;
            pickDriveTrack = true;   // the track it becomes is selected (subtitlesAdded)
            LOG_I("player", "USB subtitle picked (lang '%s')", f.lang.c_str());
            loadSubtitles(subtitleGen, extsubs::Origin::Drive, [c]() { return std::vector<extsubs::Candidate>{c}; }, 1);
        }

        // NG25: the tracks automatic choices may take: a film track an earlier check found faulty is left out
        std::vector<tracks::Track> usableTracks(const std::vector<tracks::Track> &list) const {
            if (!subRecordKnown) {
                return list;
            }
            std::vector<tracks::Track> out;
            for (const auto &t: list) {
                if (faultyTrack(t)) {
                    continue;
                }
                out.push_back(t);
            }
            return out;
        }

        bool faultyTrack(const tracks::Track &t) const {
            if (!subRecordKnown || t.kind != tracks::Kind::Subtitle || t.external || t.srcId <= 0) {
                return false;
            }
            const subcheck::TrackRecord *r = subcheck::find(subRecord, t.srcId);
            return r != nullptr && subcheck::broken(r->where);
        }

        // languages worth loading first: a language picked by hand, Settings' subtitle / audio languages, the UI's
        std::vector<std::string> subtitleLanguages() const {
            const Settings s = playSettings();   // §9: the item's source's own preferences
            return extsubs::languageOrder(manualSubLang, s.subtitleLanguage, s.audioLanguage, s.language);
        }

        void startExternalSubtitles() {
            cancelSubtitleLoads();
            const int gen = subtitleGen;
            const VodItem &it = item();
            if (subRecordKnown) {
                // NG25: the film's own text, collected from where the file stored it
                std::vector<extsubs::Candidate> rescued;
                for (const auto &t: subRecord.tracks) {
                    if (t.file.empty()) {
                        continue;
                    }
                    extsubs::Candidate c;
                    c.origin = extsubs::Origin::Rescued;
                    c.location = fs::join(app.subtitleChecks().dir(), t.file);
                    c.lang = t.lang;
                    c.label = (t.name.empty() ? tracks::languageName(t.lang) : t.name) + "  \xC2\xB7  "
                              + tr("subcheck.recovered");
                    rescued.push_back(std::move(c));
                }
                if (!rescued.empty()) {
                    loadSubtitles(gen, extsubs::Origin::Rescued, [rescued]() { return rescued; }, rescued.size());
                }
            }
            if (!it.localPath.empty() || !it.sidecarDir.empty()) {
                // subtitle files next to the video (Local Media, a download): the folder is read on the worker. A file
                // on a network share: its subtitle files were copied to sidecarDir before it started (netmedia::Browser)
                const std::string video = !it.localPath.empty() ? it.localPath
                                                                : fs::join(it.sidecarDir, it.sidecarVideoName);
                loadSubtitles(gen, extsubs::Origin::Sidecar, [video]() {
                    std::vector<extsubs::Candidate> list;
                    size_t slash = video.find_last_of('/');
                    if (slash == std::string::npos) {
                        return list;
                    }
                    const std::string dir = slash == 0 ? "/" : video.substr(0, slash);
                    std::vector<std::string> names;
                    for (const auto &e: fs::listDir(dir)) {
                        if (!e.dir) {
                            names.push_back(e.name);
                        }
                    }
                    for (const auto &sc: subfiles::match(video.substr(slash + 1), names)) {
                        extsubs::Candidate c;
                        c.origin = extsubs::Origin::Sidecar;
                        c.location = fs::join(dir, sc.name);
                        c.lang = sc.lang;
                        c.forced = sc.forced;
                        c.sdh = sc.sdh;
                        list.push_back(std::move(c));
                    }
                    return list;
                }, subfiles::MAX_SIDECARS);
                return;   // a local file has no stream or server subtitles
            }
            if (torrentStream) {
                // NG27: subtitle files that came with the torrent's video (complete ones, in the engine's cache)
                std::vector<std::string> files = torrentStream->subtitleFiles();
                const std::string video = streamVideo.filename;
                if (!files.empty()) {
                    loadSubtitles(gen, extsubs::Origin::Sidecar, [files, video]() {
                        std::vector<extsubs::Candidate> list;
                        std::vector<std::string> names;
                        for (const auto &f: files) {
                            size_t slash = f.find_last_of('/');
                            names.push_back(slash == std::string::npos ? f : f.substr(slash + 1));
                        }
                        // the engine chose them for this video (torrent/file_pick.h: beside it or in its Subs
                        // folder, where names like "2_English.srt" do not repeat the video's): every one is taken,
                        // those named like the video first
                        size_t vs = video.find_last_of('/');
                        std::vector<bool> taken(files.size(), false);
                        for (const auto &sc: subfiles::match(vs == std::string::npos ? video : video.substr(vs + 1), names)) {
                            for (size_t i = 0; i < names.size(); i++) {
                                if (taken[i] || names[i] != sc.name) {
                                    continue;
                                }
                                taken[i] = true;
                                extsubs::Candidate c;
                                c.origin = extsubs::Origin::Sidecar;
                                c.location = files[i];
                                c.lang = sc.lang;
                                c.forced = sc.forced;
                                c.sdh = sc.sdh;
                                list.push_back(std::move(c));
                                break;
                            }
                        }
                        for (size_t i = 0; i < files.size(); i++) {
                            if (!taken[i] && subfiles::isSubtitleName(names[i])) {
                                extsubs::Candidate c;
                                c.origin = extsubs::Origin::Sidecar;
                                c.location = files[i];
                                std::string lang = subfiles::languageOfName(names[i]);
                                if (lang.empty()) {
                                    // "2_English.srt", "Turkish.srt": the name's words
                                    std::string word;
                                    for (char ch: names[i].substr(0, names[i].find_last_of('.'))) {
                                        if (ch == '_' || ch == ' ' || ch == '-' || ch == '.') {
                                            lang = lang.empty() ? subfiles::languageOfTag(word) : lang;
                                            word.clear();
                                        } else {
                                            word += ch;
                                        }
                                    }
                                    lang = lang.empty() ? subfiles::languageOfTag(word) : lang;
                                }
                                c.lang = lang;
                                list.push_back(std::move(c));
                            }
                        }
                        return list;
                    }, subfiles::MAX_SIDECARS);
                }
            }
            if (!streamSubtitles.empty()) {
                std::vector<extsubs::Candidate> list;
                for (const auto &l: streamSubtitles) {
                    extsubs::Candidate c;
                    c.origin = extsubs::Origin::Stream;
                    c.location = l.url;
                    c.lang = l.lang;
                    c.label = l.label;
                    list.push_back(std::move(c));
                }
                loadSubtitles(gen, extsubs::Origin::Stream, [list]() { return list; }, MAX_ONLINE_SUBTITLES);
            }
            if (app.session().profile.isAddon() && !it.localMedia && torrentStream && streamVideo.hash.empty()
                && streamVideo.size > 0) {
                // NG27: a torrent: its file's OpenSubtitles hash first (exactly matching subtitles), from the first
                // and last 64 KiB; given up after TORRENT_HASH_SECONDS (then asked without it)
                std::shared_ptr<torrent::Stream> stream = torrentStream;
                int64_t size = streamVideo.size;
                auto result = std::make_shared<std::string>();
                auto stop = std::make_shared<std::atomic<bool>>(false);
                torrentHashStop = stop;
                torrentHashAt = app.now();
                subtitleJobs.push_back(app.jobs().submit(JobPriority::Normal, "torrent video hash",   // i18n-exempt: job name
                        [stream, size, result, stop](const CancelToken &) {
                    size_t n = (size_t) std::min<int64_t>(size, (int64_t) hash::OSDB_CHUNK);
                    std::string head(n, '\0');
                    std::string tail(n, '\0');
                    auto readAll = [&](int64_t from, std::string &into) {
                        for (size_t got = 0; got < into.size();) {
                            int64_t r = stream->read(from + (int64_t) got, &into[got], (int64_t) (into.size() - got),
                                                     stop.get());
                            if (r <= 0) {
                                return false;
                            }
                            got += (size_t) r;
                        }
                        return true;
                    };
                    if (readAll(size - (int64_t) n, tail) && readAll(0, head)) {
                        *result = hash::openSubtitlesHash(size, head, tail);
                    }
                }, guarded([this, gen, result] {
                    if (gen != subtitleGen) {
                        return;
                    }
                    torrentHashAt = -1;
                    torrentHashStop.reset();
                    streamVideo.hash = *result;
                    LOG_I("player", "torrent video hash %s", result->empty() ? "not known (asked without it)" : "known");
                    requestAddonSubtitles(gen);
                })));
            } else if (app.session().profile.isAddon() && !it.localMedia) {
                requestAddonSubtitles(gen);
            }
            if (serverItem()) {
                subtitleJobs.push_back(app.sources().mediaServer().externalSubtitles(
                        app.session().profile, it.id, [this, gen](std::vector<mediabrowser::ExternalSubtitle> &found) {
                    if (gen != subtitleGen || found.empty()) {
                        return;
                    }
                    std::vector<extsubs::Candidate> list;
                    for (const auto &e: found) {
                        extsubs::Candidate c;
                        c.origin = extsubs::Origin::Server;
                        c.location = e.url;
                        c.lang = e.language;
                        c.forced = e.forced;
                        c.sdh = e.hearingImpaired;
                        list.push_back(std::move(c));
                    }
                    loadSubtitles(gen, extsubs::Origin::Server, [list]() { return list; }, MAX_ONLINE_SUBTITLES);
                }));
            }
        }

        // the subtitle add-ons' subtitles for what plays (streamVideo: its file name, size, hash when known)
        void requestAddonSubtitles(int gen) {
            const VodItem &it = item();
            std::string filename = streamVideo.filename;
            subtitleJobs.push_back(app.sources().addons().subtitles(app.session().profile, stremio::contentType(isEpisode()), it.id,
                    streamVideo, [this, gen, filename](std::vector<StremioService::AddonSubtitles> &found) {
                if (gen != subtitleGen) {
                    return;
                }
                std::vector<extsubs::Candidate> list;
                // a file the stream itself offers, or another add-on listed already, is loaded once
                std::set<std::string> seen;
                for (const auto &l: streamSubtitles) {
                    seen.insert(l.url);
                }
                for (auto &a: found) {
                    // per language the best matches only: the rest is never downloaded
                    for (auto &sub: stremio::rankSubtitles(a.subtitles, subtitleLanguages(), filename, 2,
                                                           MAX_ONLINE_SUBTITLES)) {
                        if (!seen.insert(sub.url).second) {
                            continue;
                        }
                        extsubs::Candidate c;
                        c.origin = extsubs::Origin::Addon;
                        c.location = sub.url;
                        c.lang = sub.lang;
                        c.label = a.addon + (sub.release.empty() ? "" : "  \xC2\xB7  " + sub.release);
                        list.push_back(std::move(c));
                    }
                }
                if (!list.empty()) {
                    loadSubtitles(gen, extsubs::Origin::Addon, [list]() { return list; }, MAX_ONLINE_SUBTITLES);
                }
            }));
        }

        // one worker job: the candidates (made on the worker), the best `limit` of them read / downloaded, checked and
        // converted one after the other; the tracks are added on the main thread
        void loadSubtitles(int gen, extsubs::Origin origin, std::function<std::vector<extsubs::Candidate>()> produce,
                           size_t limit) {
            struct Outcome {
                std::vector<extsubs::Loaded> loaded;
                int tried = 0;
            };
            auto out = std::make_shared<Outcome>();
            std::vector<std::string> langs = subtitleLanguages();
            std::string cacheDir = std::string(APP_DATA_DIR) + "cache/subtitles";   // i18n-exempt: a folder
            extsubs::Fetch fetch = subfetch::http();
            std::string kind = extsubs::originName(origin);
            subtitleJobs.push_back(app.jobs().submit(JobPriority::Normal, "external subtitles",   // i18n-exempt: job name
                    [out, produce, langs, limit, cacheDir, fetch, kind](const CancelToken &token) {
                std::vector<extsubs::Candidate> list = extsubs::preferred(produce(), langs, limit);
                for (const auto &c: list) {
                    if (token.canceled()) {
                        return;
                    }
                    out->tried++;
                    extsubs::Loaded l;
                    std::string err;
                    if (extsubs::load(c, cacheDir, fetch, token, l, err)) {
                        out->loaded.push_back(std::move(l));
                    } else if (!token.canceled()) {
                        LOG_W("player", "external subtitle (%s, lang '%s') not used: %s", kind.c_str(), c.lang.c_str(),
                              err.c_str());
                    }
                }
            }, [this, out, gen, kind]() {
                applySubtitles(gen, kind, out->loaded, out->tried);
            }));
        }

        // NG19-FIX1: the files are handed to mpv without the drawing thread waiting for it (Playback::addSubtitleFiles:
        // waiting cost 0.1 - 0.3 s and dropped pictures on the console); the choice below runs once mpv answered
        void applySubtitles(int gen, const std::string &kind, const std::vector<extsubs::Loaded> &loaded, int tried) {
            if (gen != subtitleGen) {
                return;   // another file plays now
            }
            std::vector<Playback::SubtitleFile> files;
            for (const auto &l: loaded) {
                files.push_back({l.path, l.title, l.lang});
            }
            app.playback().addSubtitleFiles(files, [this, gen, kind, loaded, tried](const std::vector<int> &ids) {
                subtitlesAdded(gen, kind, loaded, tried, ids);
            });
        }

        void subtitlesAdded(int gen, const std::string &kind, const std::vector<extsubs::Loaded> &loaded, int tried,
                            const std::vector<int> &ids) {
            if (gen != subtitleGen) {
                return;
            }
            Playback &pb = app.playback();
            int added = 0;
            for (size_t i = 0; i < loaded.size() && i < ids.size(); i++) {
                const extsubs::Loaded &l = loaded[i];
                if (ids[i] > 0) {
                    added++;
                    LOG_I("player", "external subtitle (%s): lang '%s'%s, %s, %s%s, %zu bytes", kind.c_str(), l.lang.c_str(),
                          l.languageGuessed ? " (from its text)" : "", l.format.c_str(), l.charset.c_str(),
                          l.converted ? " converted to UTF-8" : "", l.bytes);
                }
            }
            LOG_I("player", "external subtitles (%s): %d of %d added", kind.c_str(), added, tried);
            if (kind == extsubs::originName(extsubs::Origin::Drive) && pickDriveTrack) {
                pickDriveTrack = false;
                if (added == 0 || ids.empty() || ids[0] <= 0) {
                    app.toast(tr("subcheck.usb_failed"));
                    return;
                }
                // picked by hand: kept for this item like a track chosen in the menu
                manualSub = ids[0];
                manualSubLang = tracks::normalizeLanguage(loaded[0].lang);
                pb.selectSubtitleAsync(ids[0]);
                app.toast(tr("subcheck.usb_loaded"));
                if (panelOpen && panelLevel == MENU_SUBTITLES) {
                    showMenu(MENU_SUBTITLES, panelList->selected());
                }
                refresh(app.now());
                return;
            }
            if (added == 0) {
                return;
            }
            const tracks::Track *current = tracks::selected(pb.trackList(), tracks::Kind::Subtitle);
            if (manualSub < 0) {
                // no track picked by hand for this item: the automatic choice sees the new tracks too
                int sid = chooseTracks(pb.trackList()).second;
                bool inside = false;   // a track of the film itself: an HLS film already has the right one (or none)
                for (const auto &t: pb.trackList()) {
                    inside |= t.kind == tracks::Kind::Subtitle && t.id == sid && !t.external;
                }
                if (sid != (current ? current->id : 0) && !(inside && pb.switchesByReopening())) {
                    pb.selectSubtitleAsync(sid);
                }
            } else if (manualSub > 0 && current == nullptr) {
                // an external track picked by hand before a reconnect: the files are added again in the same order,
                // so it has its id again once they are back
                for (const auto &t: pb.trackList()) {
                    if (t.kind == tracks::Kind::Subtitle && t.id == manualSub) {
                        pb.selectSubtitleAsync(manualSub);
                        break;
                    }
                }
            }
            if (panelOpen && panelLevel == MENU_SUBTITLES) {
                showMenu(MENU_SUBTITLES, panelList->selected());
            }
            refresh(app.now());
        }

        // Stremio add-ons: every add-on's streams for the title, asked for every open (addresses can expire); they
        // arrive one add-on after the other (StremioService::streams). Playback starts once all answered, as soon as
        // the stream wanted is there (the one playing before a reconnect, picked by hand, or remembered for the
        // title); 1.1.0: when nothing is remembered (or it is gone) the source sheet opens instead of an automatic
        // choice (WANTED_WAIT when the remembered stream's add-on is slow); later answers still reach the sheet.
        void openAddon(double start, const std::string &container) {
            Playback &pb = app.playback();
            pb.prepare(container);
            linkToken.cancel();
            // NG28: the item is recognised by its start, not by its index: the series' details arriving meanwhile
            // rebuild the queue (the index of the episode playing changes), and NG27-FIX1 then dropped every answer:
            // nothing started until the open timeout (console, NG27-FIX1: 25 s lost, then a reconnect)
            const unsigned at = itemGen;
            std::string id = item().id;
            addonContainer = container;
            addonStartPos = start;
            addonStarted = false;
            pendingStart = false;
            firstOptionAt = -1;
            streamsDone = false;
            sheetFeed = std::make_shared<screens::SourceFeed>();
            linkToken = app.sources().addons().streams(app.session().profile, isEpisode(), id,
                                                       [this, at, id](const StremioService::StreamsUpdate &u) {
                if (itemGen != at || item().id != id) {
                    return;   // another item started meanwhile
                }
                onAddonStreams(u);
                // UI8A: another try (a reconnect, a source that did not open) asks again: addresses can expire
            }, currentKey.empty() && triedUrls.empty() ? StremioService::Asking::Normal : StremioService::Asking::Fresh);
        }

        size_t optionByKey(const std::string &key) const {
            for (size_t i = 0; i < streamOptions.size() && !key.empty(); i++) {
                if (optionKey(streamOptions[i]) == key) {
                    return i;
                }
            }
            return streamOptions.size();
        }

        void onAddonStreams(const StremioService::StreamsUpdate &u) {
            // the stream playing keeps its place across updates (an earlier add-on answering later moves indices)
            std::string playing = addonStarted && streamChosen < streamOptions.size() ? streamOptions[streamChosen].url : "";
            streamOptions = u.options;
            addonStates = u.addons;
            streamsDone = u.done;
            sheetFeed->publish(u);   // NATIVE6: an open source sheet lists it at once
            streamOrder = streamchoice::order(streamOptions, screens::sourceContext(app, tracker.duration() > 0
                                                                                         ? tracker.duration()
                                                                                         : item().durationHint,
                                                                                    item().id));
            if (addonStarted) {
                for (size_t i = 0; i < streamOptions.size(); i++) {
                    if (streamOptions[i].url == playing) {
                        streamChosen = i;
                    }
                }
                if (panelOpen) {
                    refresh(app.now());
                }
                return;
            }
            if (streamOptions.empty()) {
                if (u.done) {
                    // every add-on that was asked failed: its reason; otherwise nothing playable for the title
                    bool allFailed = !u.addons.empty();
                    for (const auto &a: u.addons) {
                        allFailed &= a.state == StremioService::AddonState::State::Failed;
                    }
                    std::string message = allFailed ? u.addons[0].message : tr("stremio.no_stream");
                    LOG_W("player", "no add-on stream: %zu add-ons asked, %s", u.addons.size(),
                          allFailed ? "all failed" : "nothing playable");
                    app.playback().failBeforeOpen(message, "add-on stream failed", true);   // i18n-exempt: technical value
                    refresh(app.now());
                }
                return;
            }
            if (firstOptionAt < 0) {
                firstOptionAt = app.now();
            }
            if (choosing) {
                return;   // the source sheet is open: it lists the new streams itself (sheetFeed)
            }
            const bool wanted = wantedStream() < streamOptions.size();
            if (!wanted && wantedMayCome(u)) {
                pendingStart = true;   // its add-on has not answered yet: that answer, or WANTED_WAIT (tick), decides
                return;
            }
            startAddonStream(wanted ? "the wanted stream arrived" : u.done ? "all add-ons answered" : "update");   // i18n-exempt
        }

        // 1.1.0 (owner): the stream that starts without asking: the one playing before a reconnect, the one picked on
        // the details page, else the one this title continues from (the stream that played for it; an episode: the
        // series' release). streamOptions.size(): none of them is there (the viewer picks in the source sheet)
        size_t wantedStream() const {
            return streamchoice::wanted(streamOptions, currentKey, pickedStream, app.streamPrefs().item(item().id),
                                        isEpisode() ? app.streamPrefs().series(item().seriesId) : nullptr);
        }

        // the stream wanted can still arrive: the add-on it came from has not answered yet (a season pack: any add-on)
        bool wantedMayCome(const StremioService::StreamsUpdate &u) const {
            if (u.done) {
                return false;
            }
            if (!currentKey.empty() || !pickedStream.empty()) {
                return true;
            }
            const VodItem &it = item();
            const streamchoice::Remembered *ri = app.streamPrefs().item(it.id);
            const streamchoice::Remembered *rs = isEpisode() ? app.streamPrefs().series(it.seriesId) : nullptr;
            if (!streamchoice::remembersAny(ri, rs)) {
                return false;
            }
            if (rs != nullptr && !rs->torrent.empty()) {
                return true;
            }
            auto answered = [&u](const std::string &addon) {
                for (const auto &a: u.addons) {
                    if (a.id == addon && a.state != StremioService::AddonState::State::Asking) {
                        return true;
                    }
                }
                return false;
            };
            return (ri != nullptr && !answered(ri->addon))
                   || (rs != nullptr && !rs->bingeGroup.empty() && !answered(rs->addon));
        }

        // plays the stream chosen now: the one playing before a reconnect, the one picked by hand, the remembered one or
        // the series' release; else the source sheet opens (1.1.0: no automatic choice)
        void startAddonStream(const char *why) {
            pendingStart = false;
            if (streamOptions.empty() || addonStarted) {
                return;
            }
            const size_t c = wantedStream();
            if (c >= streamOptions.size()) {
                if (!currentKey.empty() || !pickedStream.empty()) {
                    app.toast(tr("source.choose_again"));   // the stream chosen for this playback is no longer offered
                    currentKey.clear();
                }
                chooseSource(why, false);   // 1.1.0: nothing remembered for this title (or it is gone): the viewer picks
                return;
            }
            streamChosen = c;
            LOG_I("player", "add-on streams: %zu from %zu add-ons (%s), starting stream %zu", streamOptions.size(),
                  addonStates.size(), why, c + 1);
            playOption(addonStartPos, addonContainer);
        }

        // 1.1.0 (owner): the stream this title continued from never showed a picture: the source sheet opens again
        // (once per item; never after a stream was picked by hand: then the retry rules apply, Options > Source stays)
        bool tryNextSource(const char *why) {
            if (!pickedStream.empty() || fallbacks >= 1 || streamOptions.empty() || choosing) {
                return false;
            }
            fallbacks++;
            if (streamChosen < streamOptions.size()) {
                app.reliability().failed(streamOptions[streamChosen].addonId);
            }
            LOG_I("player", "add-on stream %zu could not be opened (%s): the viewer picks another", streamChosen + 1, why);
            app.toast(tr("source.choose_again"));
            app.playback().stop();
            closeTorrent();
            currentKey.clear();
            chooseSource(why, true);
            return true;
        }

        // 1.1.0 (owner): the source sheet over the player, the title's streams in the account's order as they arrive.
        // A pick plays (and is remembered once it shows a picture); Back leaves the player
        void chooseSource(const char *why, bool again) {
            choosing = true;
            pendingStart = false;
            setOverlay(false);
            refresh(app.now());
            StremioService::StreamsUpdate u;
            u.options = streamOptions;
            u.addons = addonStates;
            u.done = streamsDone;
            LOG_I("player", "add-on streams: %zu from %zu add-ons (%s): the source sheet opens%s", streamOptions.size(),
                  addonStates.size(), why, again ? " again" : "");
            std::weak_ptr<bool> w = sheetToken;
            screens::showSourceSheet(app, item().title.empty() ? item().seriesName : item().title, item().id, u,
                                     item().durationHint, [this, w](const std::string &key, const std::string &url) {
                if (w.lock()) {
                    pickedFromSheet(key, url);
                }
            }, "", sheetFeed, [this, w]() {
                if (w.lock()) {
                    choosing = false;
                    exit();   // as Back while the player loads
                }
            });
        }

        void pickedFromSheet(const std::string &key, const std::string &url) {
            choosing = false;
            size_t c = streamOptions.size();
            for (size_t i = 0; i < streamOptions.size() && c == streamOptions.size(); i++) {
                if (optionKey(streamOptions[i]) == key && streamOptions[i].url == url) {
                    c = i;
                }
            }
            if (c >= streamOptions.size()) {
                c = optionByKey(key);   // the list changed meanwhile: the same stream by its key
            }
            if (c >= streamOptions.size()) {
                chooseSource("the stream picked is no longer listed", true);   // i18n-exempt: log reason
                return;
            }
            pickedStream = key;
            streamChosen = c;
            currentKey.clear();
            if (!addonStarted) {
                recovery.begin(POLICY(preset), app.settings().get().retryOnStall, false, app.now());
                LOG_I("player", "add-on streams: %zu from %zu add-ons, stream %zu picked", streamOptions.size(),
                      addonStates.size(), c + 1);
                playOption(addonStartPos, addonContainer);
                return;
            }
            cancelSubtitleLoads();   // picked again after a stream that could not be opened: from where it stood
            recovery.begin(POLICY(preset), app.settings().get().retryOnStall, false, app.now());
            playOption(tracker.position(), addonContainer);
            video->resetFrameStats();
        }

        // plays streamOptions[streamChosen] from `start`
        void playOption(double start, const std::string &container) {
            const sources::StreamOption o = streamOptions[streamChosen];   // a copy: later answers rebuild the list
            addonStarted = true;
            currentKey = optionKey(o);
            triedUrls.insert(o.url);
            triedKeys.insert(currentKey);
            startedAt = -1;
            stalls = 0;
            flow.begin(app.now());
            streamSubtitles = o.subtitles;
            streamVideo = {o.filename, o.videoSize, o.videoHash};
            verifyPending = true;
            clipCheckPending = true;
            clipCheckSince = -1;
            statusClipPlaying = false;
            LOG_I("player", "add-on stream %zu of %zu from add-on %s%s%s", streamChosen + 1, streamOptions.size(),
                  o.addonId.c_str(), pickedStream.empty() ? "" : " (picked by hand)", o.isTorrent() ? " (torrent)" : "");
            closeTorrent();
            if (o.isTorrent()) {
                openTorrent(o, start, container);
            } else {
                openHttp(o, start, container);
            }
            refresh(app.now());
        }

        // ------------------------------------------------------------------ NG27: torrents (torrent/engine.h)
        // The engine prepares the file (metadata from peers, the start and the file's ends); mpv opens "v7t://<id>"
        // once it is Ready, and reads through the engine from then on. Before the first torrent ever, the viewer reads
        // what peer-to-peer sharing means and allows it (Settings > Storage turns the rows' choices).
        static constexpr double TORRENT_NO_PEERS_SECONDS = 60;    // no peer at all this long: another source
        static constexpr double TORRENT_NO_DATA_SECONDS = 90;     // peers, but nothing of the file arrives
        static constexpr double TORRENT_HASH_SECONDS = 8;         // the video hash's reads, at most
        static constexpr const char *TORRENT_RESUME_SECONDS = "8";  // NG28: mpv's cache-pause-wait for a torrent
        static constexpr double TORRENT_SLOW_START = 60;          // NG28: seconds still needed before it plays ...
        static constexpr double TORRENT_SLOW_LOOK = 15;           // ... judged after this long, held this long

        void openTorrent(const sources::StreamOption &o, double start, const std::string &container) {
            Playback &pb = app.playback();
            pb.prepare(container);
            torrentWaiting = true;
            torrentStart = start;
            torrentContainer = container;
            torrentPrefetched = false;
            torrentRated = false;
            torrentLastDone = -1;
            torrentProgressAt = app.now();
            torrentPhase = -1;
            if (!app.settings().get().torrentsAllowed) {
                if (torrentsDeclined) {
                    torrentDeclined();
                    return;
                }
                askTorrentConsent(o, start, container);
                return;
            }
            torrent::Want want;
            want.fileIdx = o.torrent.fileIdx;
            want.filename = !o.torrent.filename.empty() ? o.torrent.filename : o.filename;
            if (isEpisode()) {
                want.season = item().season;
                want.episode = item().episode;
            }
            std::string err;
            torrentStream = app.torrents().open(o.torrent, want, err);
            if (!torrentStream) {
                torrentWaiting = false;
                LOG_W("player", "torrent: the engine could not start: %s", err.c_str());
                pb.failBeforeOpen(tr("torrent.error.engine"), err, false);
                return;
            }
            LOG_I("player", "torrent stream %d: preparing (file %d, %s)", torrentStream->id(), want.fileIdx,
                  isEpisode() ? "episode" : "film");   // i18n-exempt: log text
            torrentOpenedAt = app.now();
            torrentSlowSince = -1;
        }

        void askTorrentConsent(const sources::StreamOption &o, double start, const std::string &container) {
            torrentAsking = true;
            const int gen = ++torrentConsentGen;
            app.push(screens::makeDialog(app, tr("torrent.notice.title"), tr("torrent.notice.text"),
                                         {tr("common.cancel"), tr("torrent.notice.allow")},
                                         [this, gen, o, start, container](int c) {
                if (gen != torrentConsentGen || !torrentAsking) {
                    return;   // another source or item meanwhile
                }
                torrentAsking = false;
                if (c == 1) {
                    app.settings().get().torrentsAllowed = true;
                    std::string err;
                    if (!app.settings().save(&err)) {
                        LOG_W("player", "settings not saved: %s", err.c_str());
                    }
                    LOG_I("player", "torrents allowed by the viewer");   // i18n-exempt: log text
                    openTorrent(o, start, container);
                } else {
                    torrentsDeclined = true;
                    LOG_I("player", "torrents not allowed: another source");   // i18n-exempt: log text
                    torrentDeclined();
                }
                refresh(app.now());
            }));
        }

        // torrents are not allowed: the source sheet again for a remembered stream (tryNextSource), else a message
        void torrentDeclined() {
            torrentWaiting = false;
            if (!tryNextSource("torrents not allowed")) {   // i18n-exempt: log reason
                app.playback().failBeforeOpen(tr("torrent.declined"), "torrents not allowed", false);   // i18n-exempt
            }
        }

        void closeTorrent() {
            torrentWaiting = false;
            torrentAsking = false;
            torrentConsentGen++;
            if (torrentStream) {
                torrent::Progress p = torrentStream->progress();
                LOG_I("player", "torrent stream %d closed: %.1f MiB downloaded, %.1f MiB uploaded",
                      torrentStream->id(), (double) p.downloaded / 1048576.0, (double) p.uploaded / 1048576.0);
                torrentStream->close();
                torrentStream.reset();
            }
        }

        static std::string torrentErrorText(torrent::Error e) {
            switch (e) {
                case torrent::Error::NoVideo:
                    return tr("torrent.error.no_video");
                case torrent::Error::EpisodeMissing:
                    return tr("torrent.error.episode_missing");
                case torrent::Error::DiskFull:
                    return tr("torrent.error.disk_full");
                case torrent::Error::Storage:
                    return tr("torrent.error.storage");
                case torrent::Error::BadTorrent:
                    return tr("torrent.error.bad");
                default:
                    return tr("torrent.error.engine");
            }
        }

        // while the torrent prepares: true (supervise() waits); false once mpv has it or it failed
        bool pollTorrent(double now) {
            if (torrentHashAt >= 0 && now - torrentHashAt > TORRENT_HASH_SECONDS && torrentHashStop) {
                torrentHashStop->store(true);   // its pieces do not come: the add-ons are asked without the hash
                torrentHashAt = -1;
            }
            if (!torrentWaiting) {
                return false;
            }
            if (torrentAsking || !torrentStream) {
                return true;
            }
            torrent::Progress p = torrentStream->progress();
            if (p.fileDone > torrentLastDone || (int) p.phase != torrentPhase) {
                torrentLastDone = p.fileDone;
                torrentProgressAt = now;
                if ((int) p.phase != torrentPhase) {
                    LOG_I("player", "torrent stream %d: phase %d, %d peers (%d seeds)", torrentStream->id(),
                          (int) p.phase, p.peers, p.seeds);
                }
                torrentPhase = (int) p.phase;
            }
            if (p.fileSize > 0) {
                double runtime = item().durationHint;
                if (!torrentRated && runtime > 60) {
                    torrentStream->setBytesPerSecond((double) p.fileSize / runtime);
                    torrentRated = true;
                }
                if (!torrentPrefetched && torrentStart > 1 && runtime > 60) {
                    // the resume position's estimated place: its pieces come before mpv asks for them
                    torrentStream->prefetch((int64_t) ((double) p.fileSize * std::min(0.98, torrentStart / runtime)));
                }
                torrentPrefetched = true;
            }
            // NG28: a start that would take minutes (large pieces from one slow peer: console, NG27-FIX1, a 5.7 GB file
            // in 16 MiB pieces, one peer, not ready after 67 s): the next source, when there is one, once the time
            // still needed at the speed of the last TORRENT_SLOW_LOOK seconds stays above TORRENT_SLOW_START
            if (p.phase == torrent::Phase::Buffering && p.readyMissing > 0 && now - torrentOpenedAt > TORRENT_SLOW_LOOK) {
                const double need = p.downBps > 0 ? (double) p.readyMissing / (double) p.downBps : 1e9;
                if (need > TORRENT_SLOW_START) {
                    if (torrentSlowSince < 0) {
                        torrentSlowSince = now;
                    } else if (now - torrentSlowSince > TORRENT_SLOW_LOOK) {
                        LOG_I("player", "torrent stream %d: %.1f MiB still needed before it plays at %.1f Mbit/s "
                                        "(%d peers): about %.0f s", torrentStream->id(),
                              (double) p.readyMissing / 1048576.0, (double) p.downBps * 8 / 1e6, p.peers, need);
                        torrentSlowSince = -1;
                        if (tryNextSource("too slow to start")) {   // i18n-exempt: log reason
                            return true;
                        }
                        torrentOpenedAt = now + 1e6;   // no other source: wait as before, not asked again
                    }
                } else {
                    torrentSlowSince = -1;
                }
            }
            std::string failure;
            if (p.phase == torrent::Phase::Failed) {
                failure = torrentErrorText(p.error);
            } else if (p.phase != torrent::Phase::Ready && p.secondsWithoutPeers > TORRENT_NO_PEERS_SECONDS) {
                failure = tr("torrent.error.no_peers");
            } else if (p.phase != torrent::Phase::Ready && now - torrentProgressAt > TORRENT_NO_DATA_SECONDS) {
                failure = tr("torrent.error.stalled");
            }
            if (!failure.empty()) {
                LOG_W("player", "torrent stream %d failed: error %d, %d peers, %.0fs without peers (%s)",
                      torrentStream->id(), (int) p.error, p.peers, p.secondsWithoutPeers, p.detail.c_str());
                closeTorrent();
                if (!tryNextSource("torrent failed")) {   // i18n-exempt: log reason
                    app.playback().failBeforeOpen(failure, "torrent", false);   // i18n-exempt: technical value
                }
                return true;
            }
            if (p.phase != torrent::Phase::Ready) {
                return true;
            }
            torrentWaiting = false;
            streamVideo = {p.fileName, p.fileSize, ""};
            LOG_I("player", "torrent stream %d ready: %.1f of %.1f MiB there, %d peers", torrentStream->id(),
                  (double) p.fileDone / 1048576.0, (double) p.fileSize / 1048576.0, p.peers);
            Playback &pb = app.playback();
            pb.setUserAgent("");
            pb.setRequestHeaders({});
            pb.setHlsLimit(0);
            Playback::OpenOptions options = openOptions(torrentStart);
            // NG28: a swarm delivers in bursts and often below the film's rate (console, NG27-FIX1: 8.7-16 Mbit/s for a
            // 10.2 Mbit/s episode). After a pause for data mpv resumed with 3 s in hand (Balanced) and paused again
            // seconds later, each restart a burst of dropped frames (27 in one session, all right after resuming):
            // with 8 s in hand there are about a third as many restarts
            options.extraLoadOptions = std::string("cache-pause-wait=") + TORRENT_RESUME_SECONDS;   // i18n-exempt: mpv option
            pb.setBufferKind(bufferpolicy::Kind::Torrent, preset);   // §8 (the same 8 s at its start)
            pb.open(torrent::bridge::addressOf(torrentStream->id()), torrentContainer, options);
            return false;
        }

        // NG28: a reconnect of a torrent that plays (a stall, an error of mpv's): the engine keeps the stream, its peers
        // and its pieces, and mpv opens it again at the position (NG27-FIX1 closed it and opened the torrent anew: the
        // peers were lost, the stall got longer). false: not a torrent playing (the caller opens as before).
        bool reopenTorrent(double position) {
            if (!addonStarted || !torrentStream || streamChosen >= streamOptions.size()
                || !streamOptions[streamChosen].isTorrent()) {
                return false;
            }
            torrent::Progress p = torrentStream->progress();
            if (p.phase == torrent::Phase::Failed) {
                return false;
            }
            LOG_I("player", "torrent stream %d kept: opened again at %.3fs (%d peers, %.1f MiB there)",
                  torrentStream->id(), position, p.peers, (double) p.fileDone / 1048576.0);
            app.playback().prepare(torrentContainer);
            torrentWaiting = true;
            torrentStart = position;
            torrentPrefetched = false;   // the position's pieces first
            torrentProgressAt = app.now();
            pollTorrent(app.now());
            refresh(app.now());
            return true;
        }

        // the centre's line while a torrent prepares
        std::string torrentStatusText() const {
            if (torrentAsking || !torrentStream) {
                return tr("player.opening");
            }
            torrent::Progress p = torrentStream->progress();
            std::string phase;
            switch (p.phase) {
                case torrent::Phase::Checking:
                    phase = tr("torrent.phase.checking");
                    break;
                case torrent::Phase::Buffering:
                case torrent::Phase::Ready:
                    phase = tr("torrent.phase.buffering", {std::to_string((int) (p.startReady * 100))});
                    break;
                default:
                    phase = tr("torrent.phase.metadata");
                    break;
            }
            std::string line = phase + "  \xC2\xB7  " + i18n::count("torrent.peers", p.peers);
            if (p.downBps > 0) {
                line += "  \xC2\xB7  " + tr("torrent.speed", {dl::formatBytes(p.downBps)});
            }
            return line;
        }

        // Options > Source: another of the title's streams, from the current position
        void switchStream(size_t c) {
            if (c >= streamOptions.size() || c == streamChosen) {
                return;
            }
            Playback &pb = app.playback();
            double at = pb.queryPosition();
            if (at < 0) {
                at = tracker.position();
            }
            pickedStream = optionKey(streamOptions[c]);
            streamChosen = c;
            currentKey.clear();
            // another file: its track ids say nothing about the previous file's, so tracks picked by hand are chosen
            // again by their language (a subtitle turned off by hand stays off)
            manualAudio = -1;
            if (manualSub > 0) {
                manualSub = -2;
            }
            cancelSubtitleLoads();
            recovery.begin(POLICY(preset), app.settings().get().retryOnStall, false, app.now());
            std::string container = item().extension.empty() ? "VOD" : item().extension;
            for (auto &ch: container) {
                ch = (char) toupper((unsigned char) ch);
            }
            playOption(at, container);
            video->resetFrameStats();
        }

        // Options > Audio / Subtitles: a track of the film itself (not a subtitle file). mpv cannot change to it while an
        // HLS film plays (Playback::switchesByReopening), so the film is opened again where it is; chooseTracks() takes
        // the new track before anything is read. false: nothing was opened, mpv can change to it.
        bool reopenForTrack(tracks::Kind kind, int id) {
            Playback &pb = app.playback();
            const tracks::Track *current = tracks::selected(pb.trackList(), kind);
            if (!pb.switchesByReopening() || id <= 0 || (current != nullptr && current->id == id)) {
                return false;
            }
            for (const auto &t: pb.trackList()) {
                if (t.kind == kind && t.id == id && t.external) {
                    return false;
                }
            }
            double at = pb.queryPosition();
            if (at < 0) {
                at = tracker.position();
            }
            LOG_I("player", "another track of an HLS film: opened again at %.3fs", at);
            closePanel();
            cancelSubtitleLoads();
            recovery.begin(POLICY(preset), app.settings().get().retryOnStall, false, app.now());
            if (addonStarted && streamChosen < streamOptions.size()) {
                std::string container = item().extension.empty() ? "VOD" : item().extension;
                for (auto &ch: container) {
                    ch = (char) toupper((unsigned char) ch);
                }
                playOption(at, container);   // the same source, without asking the add-ons again
                video->resetFrameStats();
            } else {
                open(at);
            }
            refresh(app.now());
            return true;
        }

        // the Source row's value: what is known about the stream playing (app/source_info.h)
        std::string sourceLine(size_t i) {
            const sources::StreamOption &o = streamOptions[i];
            bool several = false;
            for (const auto &other: streamOptions) {
                several |= other.addonId != o.addonId;
            }
            sourceinfo::Info info = sourceinfo::describe(o, screens::sourceContext(app, tracker.duration()),
                                                         screens::measuredStream(app, item().id, o), several);
            return several && !o.addon.empty() ? o.addon + "  \xC2\xB7  " + info.title : info.title;
        }

        // Stalker: the portal creates the address (single-use play token) for every open
        void openStalker(double start, const std::string &container) {
            Playback &pb = app.playback();
            pb.prepare(container);
            const VodItem &it = item();
            const unsigned at = itemGen;   // NG28: as openAddon (the queue may be rebuilt meanwhile)
            std::string id = it.id;
            auto done = [this, at, id, start, container](const sources::LinkOutcome &r) {
                if (itemGen != at || item().id != id) {
                    return;   // another item started meanwhile
                }
                Playback &p = app.playback();
                if (!r.ok) {
                    p.failBeforeOpen(r.message, "create_link failed", true);   // i18n-exempt: technical value
                    refresh(app.now());
                    return;
                }
                p.setUserAgent(r.userAgent);
                p.open(r.url, container, OPEN_OPTIONS(r.url, start));
                refresh(app.now());
            };
            if (!isEpisode()) {
                linkToken = app.stalker().resolveMovie(app.session().profile, it.id, done);
                return;
            }
            std::string cmd = it.cmd;
            int series = it.linkSeries;
            if (cmd.empty()) {
                // an entry point without the episode list (Continue Watching right after start): take the command
                // from the series' episodes, asking for them once
                if (auto info = app.vod().seriesInfo(it.seriesId)) {
                    for (const auto &season: info->seasons) {
                        for (const auto &ep: season.episodes) {
                            if (ep.id == it.id) {
                                cmd = ep.cmd;
                                series = ep.linkSeries;
                            }
                        }
                    }
                }
            }
            if (cmd.empty()) {
                if (awaitingInfoFor != it.seriesId) {
                    awaitingInfoFor = it.seriesId;
                    app.vod().requestSeriesInfo(app.session().profile, it.seriesId);
                    awaitingInfoStart = start;
                    awaitingInfoGen = app.vod().generation();
                    LOG_I("player", "episode %s: waiting for the series' episode list (play command)", logId(it.id).c_str());
                    return;
                }
                pb.failBeforeOpen(tr("stalker.link.unknown"), "episode play command unknown", false);   // i18n-exempt: technical value
                return;
            }
            linkToken = app.stalker().resolveEpisode(app.session().profile, cmd, series, done);
        }

        // Stalker: the episode list asked for by openStalker() arrived (or failed)
        void retryAwaitingInfo() {
            if (awaitingInfoStart < 0 || app.vod().generation() == awaitingInfoGen) {
                return;
            }
            awaitingInfoGen = app.vod().generation();
            const VodItem &it = item();
            if (app.vod().seriesInfo(it.seriesId)) {
                double start = awaitingInfoStart;
                awaitingInfoStart = -1;
                open(start);
            } else if (!app.vod().detailError("s" + it.seriesId).empty()) {
                awaitingInfoStart = -1;
                app.playback().failBeforeOpen(app.vod().detailError("s" + it.seriesId), "series info failed", true);   // i18n-exempt: technical value
            }
        }

        // automatic choice from Settings; a choice made in the Options panel wins for this playback
        std::pair<int, int> chooseTracks(const std::vector<tracks::Track> &list) {
            const Settings s = playSettings();   // §9: the item's source's own preferences
            int aid = -1;
            if (manualAudio > 0) {
                aid = manualAudio;
            } else if (!manualAudioLang.empty()) {
                aid = tracks::chooseAudio(list, manualAudioLang);
            } else {
                aid = tracks::chooseAudio(list, s.audioLanguage);
            }
            std::string audioLang;
            for (const auto &t: list) {
                if (t.kind == tracks::Kind::Audio && t.id == aid) {
                    audioLang = tracks::effectiveLanguage(t);
                }
            }
            int sid;
            const std::vector<tracks::Track> usable = usableTracks(list);   // NG25
            if (manualSub >= 0) {
                sid = manualSub;
            } else if (manualSubLang == "off") {
                sid = 0;
            } else if (!manualSubLang.empty()) {
                sid = tracks::chooseSubtitle(usable, tracks::SubtitleMode::Always, manualSubLang, audioLang);
                noteFaultyChoice(list, usable, tracks::chooseSubtitle(list, tracks::SubtitleMode::Always, manualSubLang,
                                                                      audioLang), sid);
            } else {
                std::string subLang = s.subtitleLanguage.empty() ? s.audioLanguage : s.subtitleLanguage;
                sid = tracks::chooseSubtitle(usable, s.subtitleMode, subLang, audioLang);
                noteFaultyChoice(list, usable, tracks::chooseSubtitle(list, s.subtitleMode, subLang, audioLang), sid);
            }
            LOG_I("player", "tracks chosen: audio %d (%s), subtitle %d", aid, audioLang.c_str(), sid);
            return {aid, sid};
        }

        // NG25: the choice without the faulty tracks differs from the one with them: the language the viewer wanted has
        // no working track in the file (told once the file is loaded, unless a rescued copy of it arrives)
        void noteFaultyChoice(const std::vector<tracks::Track> &list, const std::vector<tracks::Track> &usable, int wanted,
                              int chosen) {
            if (wanted <= 0 || wanted == chosen || usable.size() == list.size()) {
                return;
            }
            for (const auto &t: list) {
                if (t.kind == tracks::Kind::Subtitle && t.id == wanted && faultyTrack(t)) {
                    hiddenFaultyLang = tracks::normalizeLanguage(tracks::effectiveLanguage(t));
                    LOG_I("player", "subtitle check (NG25): track %d (lang '%s') is faulty in this file: %d chosen instead",
                          wanted, t.lang.c_str(), chosen);
                }
            }
        }

        // NG22: with subtitles off, the track the viewer would most likely turn on (Playback::OpenOptions::chooseStandby):
        // the language picked for this playback, else Settings' subtitle (or audio) language, else the UI's
        int chooseStandby(const std::vector<tracks::Track> &list) {
            const Settings s = playSettings();   // §9: the item's source's own preferences
            std::string lang = !manualSubLang.empty() && manualSubLang != "off" ? manualSubLang
                               : !s.subtitleLanguage.empty() ? s.subtitleLanguage : s.audioLanguage;
            if (lang.empty()) {
                lang = i18n::trackLanguage(i18n::language());   // §10: the menu language's track code
            }
            return tracks::chooseSubtitle(usableTracks(list), tracks::SubtitleMode::Always, lang, "");
        }

        void supervise(double now) {
            if (choosing) {
                return;   // the viewer reads the source list: nothing is opened again or given up behind it
            }
            if (pollTorrent(now)) {
                return;   // NG27: the torrent is still preparing (its own time limits; nothing for the recovery yet)
            }
            Playback &pb = app.playback();
            stability::Observation o;
            o.hadFrame = pb.started();
            switch (pb.state()) {
                case PlaybackState::Error:
                    o.phase = stability::Phase::Failed;
                    o.failKind = pb.failKind();
                    break;
                case PlaybackState::Ended: {
                    double d = tracker.duration();
                    if (pb.started() && (d <= 0 || tracker.position() >= d - END_MARGIN)) {
                        reachedEnd();
                        return;
                    }
                    o.phase = stability::Phase::Ended;   // the connection ended early: reconnect where we were
                    break;
                }
                case PlaybackState::Paused:
                    o.phase = stability::Phase::Running;
                    break;
                case PlaybackState::Buffering:
                case PlaybackState::Playing:
                    if (pb.started()) {
                        o.phase = stability::Phase::Running;
                        o.sinceProgress = pendingSeek ? 0 : pb.sinceProgress(now);
                        o.pausedForCache = pb.pausedForCache();
                        o.dataArriving = pb.info().cacheSpeed > 0;
                        break;
                    }
                    o.phase = stability::Phase::Opening;
                    o.sinceOpen = pb.openSeconds(now);
                    break;
                default:
                    o.phase = stability::Phase::Opening;
                    o.sinceOpen = pb.openSeconds(now);
                    break;
            }
            // patience.h: what arrives is not interrupted, however slowly it comes
            const bool played = !currentKey.empty() && playedKey == currentKey;
            if (o.phase == stability::Phase::Opening && o.sinceOpen < flowOpen) {
                flow.begin(now);        // another open
            }
            flowOpen = o.phase == stability::Phase::Opening ? o.sinceOpen : patience::NEVER;
            flow.sample(pb.info().cache.cacheEnd, pb.info().cache.totalBytes, now);
            o.dataArriving = flow.arriving(now);
            o.sinceOpen = patience::opening(o.sinceOpen, flow, POLICY(preset), now);
            // an add-on stream that never showed a picture: the next source first (the retry rules after that)
            if (addonStarted && !o.hadFrame && !finished && !played) {
                bool failedOpen = o.phase == stability::Phase::Failed || o.phase == stability::Phase::Ended
                                  || (o.phase == stability::Phase::Opening
                                      && o.sinceOpen > POLICY(preset).openTimeout);
                // i18n-exempt-begin: log reasons
                const char *why = o.phase == stability::Phase::Opening ? "no picture in time"
                                  : o.phase == stability::Phase::Ended ? "stream ended" : "playback error";
                // i18n-exempt-end
                if (failedOpen && tryNextSource(why)) {
                    return;
                }
            }
            if (addonStarted && !finished) {
                // data arrives but too slowly, twice, not right after a seek: lighter streams rank higher for a while
                bool stalled = o.phase == stability::Phase::Running && o.pausedForCache;
                if (stalled && !wasStalled && startedAt >= 0 && now - startedAt > 10 && now - lastSeekAt > 10
                    && ++stalls >= 2 && pb.info().cacheSpeed > 0) {
                    app.reliability().stalled((double) pb.info().cacheSpeed * 8 / 1e6, now);
                    LOG_I("player", "the connection cannot keep up: %.1f Mbit/s arriving",
                          (double) pb.info().cacheSpeed * 8 / 1e6);
                }
                wasStalled = stalled;
                // a link refused or gone while it played has expired: ask the add-ons for a fresh one, same position
                bool lost = pb.error() == PlaybackError::Http403 || pb.error() == PlaybackError::HttpClient;
                if (o.phase == stability::Phase::Failed && o.hadFrame
                    && relinks.allow(lost, startedAt < 0 ? 0 : now - startedAt)) {
                    LOG_I("player", "the stream's link was refused or is gone: asking for a fresh one at %.3fs",
                          tracker.position());
                    recovery.begin(POLICY(preset), app.settings().get().retryOnStall, false, now);
                    open(tracker.position());
                    return;
                }
            }
            stability::Status before = recovery.status();
            stability::Action action = recovery.update(o, now);
            stability::Status after = recovery.status();
            if (after != before) {
                LOG_I("player", "status %s -> %s (attempt %d/%d%s%s)", statusName(before), statusName(after),
                      recovery.attempts(), recovery.maxAttempts(), recovery.reason().empty() ? "" : ", ",
                      recovery.reason().c_str());
                if (after == stability::Status::Failed) {
                    saveProgress(true);
                    if (addonStarted && tryNextSource("retries used up")) {   // log reason i18n-exempt
                        return;   // another source, from the same position
                    }
                }
            }
            if ((recovery.waitingToReopen() || after == stability::Status::Failed) && pb.state() != PlaybackState::Idle
                && pb.state() != PlaybackState::Error && pb.state() != PlaybackState::Ended) {
                pb.stop();
            }
            if (action != stability::Action::None) {
                LOG_I("player", "reconnecting at %.3fs (attempt %d/%d)", tracker.position(), recovery.attempts(),
                      recovery.maxAttempts());
                if (!reopenTorrent(tracker.position())) {
                    open(tracker.position());
                }
            }
        }

        void reachedEnd() {
            finished = true;
            Playback &pb = app.playback();
            if (statusClipPlaying) {
                // NG21: the end of an add-on's status clip: nothing watched, no next episode started by itself
                LOG_I("player", "%s: the add-on's status clip ended; progress left as it was", logId(item().id).c_str());
                pb.stop();
                showEndPanel();
                return;
            }
            bool before = tracker.progressionCommitted();
            tracker.record(app.now(), -1, true);   // completed: watched; the series' next episode with it
            logProgression("end of file", before);   // log reason i18n-exempt
            reportStremio(StremioAccount::Moment::Finished, tracker.duration());
            app.saveLibrary();
            LOG_I("player", "%s finished", logId(item().id).c_str());
            pb.stop();
            const bool wasShown = countdown.visible();
            logEndOfFile(wasShown);
            // the Next Episode card after the end (also when the end came before its window: a reported duration
            // longer than the media, or no duration at all): Auto-play ON counts its 7 s, OFF waits for Play now
            if (countdown.endOfFile(nextIdx >= 0, autoPlay(), app.now())) {
                centre->setVisibility(Visibility::Hidden);
                setOverlay(false);
                showNextPanel(true);
                layoutNextActions();
                refresh(app.now());
                return;
            }
            showEndPanel();
        }

        // the end panel: Up next (after Watch credits / Cancel), or the series' last episode / a movie's end
        void showEndPanel() {
            showNextPanel(false);
            bool next = isEpisode() && nextIdx >= 0;   // the provider's next episode (never a guess)
            endTitle->setText(tr(next ? "player.up_next" : isEpisode() ? "player.last_episode" : "player.the_end"));
            if (next) {
                const VodItem &n = queue[(size_t) nextIdx];
                endText->setText(fmt::episodeCode(n.season, n.episode) + "  " + episodeTitle(n));
                endHints->setHints({{A::Confirm, tr("player.play_next")}, {A::Back, tr("common.back")}});
            } else {
                endText->setText(isEpisode() ? item().seriesName : item().title);
                endHints->setHints({{A::Confirm, tr("player.watch_again")}, {A::Back, tr("common.back")}});
            }
            endPanel->setVisibility(Visibility::Visible);
            centre->setVisibility(Visibility::Hidden);
            setOverlay(false);
            openingPage->leave();
            glass->setShown(false);
            endTitle->setWeight(ui::titleCovers(endTitle->getText()) ? ui::Weight::Title : ui::Weight::SemiBold);
        }

        void endInput(const InputEvent &e) {
            if (e.repeat) {
                return;
            }
            if (countdown.afterEnd()) {
                // the card after the end: Play now, or Cancel (the Up next panel stays: Play next / Back)
                if (e.button == PadButton::Cross && countdown.playNow()) {
                    startNext("play now after the end of file");   // log reason i18n-exempt
                } else if (e.button == PadButton::Circle && countdown.cancel()) {
                    LOG_I("player", "next episode card after the end: cancelled");
                    showEndPanel();
                }
                return;
            }
            if (e.button == PadButton::Circle) {
                exit();
            } else if (e.button == PadButton::Cross) {
                if (isEpisode() && nextIdx >= 0) {
                    playNext();
                } else {
                    app.library().resetProgress(isEpisode() ? ContentType::Series : ContentType::Movie, item().id);
                    startItem(index, false);
                }
            }
        }

        void playNext() {
            if (nextIdx >= 0 && nextIdx < (int) queue.size()) {
                startItem(nextIdx, true);
            }
        }

        // ------------------------------------------------------------------ Continue Watching completion (45 s)
        // every frame: the last 45 s latch the episode as complete for Continue Watching (app/playback_progress.h:
        // the record that completes an episode commits the series' progression in the same step, on every path)
        void updateCompletion(double now) {
            if (!isEpisode() || item().localMedia) {
                return;
            }
            Playback &pb = app.playback();
            double duration = tracker.duration() > 0 ? tracker.duration() : pb.duration();
            PlaybackProgress::Update u = tracker.update(now, duration);
            switch (u.change) {
                case autonext::CompletionLatch::Change::Latched:
                    LOG_I("player", "episode %s complete for Continue Watching (%.1f s left)", logId(item().id).c_str(),
                          duration - tracker.position());
                    app.saveLibraryInBackground();
                    break;
                case autonext::CompletionLatch::Change::Released:
                    LOG_I("player", "episode %s in progress again (seeked back)", logId(item().id).c_str());
                    break;
                default:
                    break;
            }
            if (u.committed) {
                bool latchedNow = u.change == autonext::CompletionLatch::Change::Latched;
                logProgression(latchedNow ? "last 45 s" : "next episode known", false);   // log reason i18n-exempt
                if (!latchedNow) {
                    app.saveLibraryInBackground();   // the catalog arrived after the episode was complete
                }
            }
        }

        // the log line of a progression commit made by the last record / update (`before`: committed already then):
        // the provider's next episode is the series' Continue Watching entry at 0 s, or it stays where it is. Without
        // a valid next episode nothing is created (final episode, offline and not downloaded, unknown).
        void logProgression(const char *why, bool before) {
            if (before || !tracker.progressionCommitted() || nextIdx < 0 || nextIdx >= (int) queue.size()) {
                return;
            }
            const VodItem &n = queue[(size_t) nextIdx];
            if (tracker.lastUpNext() == autonext::UpNext::Moved) {
                LOG_I("player", "continue watching -> next episode %s (S%02dE%02d) at 0 s (%s)", logId(n.id).c_str(), n.season,
                      n.episode, why);
            } else {
                const HistoryEntry *cur = app.library().seriesContinueEntry(n.seriesId);
                LOG_I("player", "continue watching stays at %s (S%02dE%02d: later or in progress) (%s)",
                      cur ? logId(cur->id).c_str() : "-", cur ? cur->season : 0, cur ? cur->episode : 0, why);
            }
        }

        // ------------------------------------------------------------------ next-episode countdown
        // once per item: the episode after this one (app/auto_next.h), from the catalog already in memory
        void resolveNext() {
            nextIdx = -1;
            nextPictures.clear();
            setNextPicture(nullptr);
            if (!isEpisode()) {
                return;
            }
            std::shared_ptr<const SeriesInfo> info = screens::episodeCatalog(app, item());
            nextIdx = autonext::nextIndex(queue, index, info.get(), app.session().offline);
            if (info && nextIdx < 0 && !app.session().offline && catalogNext(*info) && rebuildQueue()) {
                // the catalog came into memory after this queue was built without it (Continue Watching while the
                // series' details were on their way): the same queue every entry point builds, now
                nextIdx = autonext::nextIndex(queue, index, info.get(), app.session().offline);
            }
            tracker.setContext(queue, index, nextIdx, info);
            // no catalog in memory (e.g. Continue Watching right after start): ask once, online only; the queue is
            // completed when it arrives (completeQueue). Another profile's download keeps its own queue.
            catalogWanted = false;
            const VodItem &cur = item();
            if (!info && !app.session().offline && (cur.profileId.empty() || cur.profileId == app.session().profile.id)) {
                catalogWanted = true;
                vodGen = app.vod().generation();
                // asked by askCatalog() when the episode has its reserve
            }
            if (nextIdx >= 0) {
                const VodItem &n = queue[(size_t) nextIdx];
                nextText->setText(episodeTitle(n));
                nextLine->setText(tr("detail.season_number", {std::to_string(n.season)}) + "  \xC2\xB7  " + tr("episode.code_short", {std::to_string(n.season), std::to_string(n.episode)}));
                nextNumber->setText(std::to_string(n.episode));
                nextPictures = autonext::cardPictures(n, info.get(), ui2::artOf(app, ui2::ArtBook::series(n.seriesId)));
                nextPicture = 0;
                nextPictureWanted = false;
                LOG_I("player", "next episode: %s (S%02dE%02d%s, %s)", logId(n.id).c_str(), n.season, n.episode,
                      n.localPath.empty() ? "" : ", downloaded", info ? "catalog" : "queue order");
            } else {
                LOG_I("player", "next episode: none - no Next Episode card for this episode (%s)",
                      autonext::noNextReason(queue, index, info.get(), app.session().offline));
            }
            endApproachLogged = false;
            nextShownSeconds = -1;
            layoutNextActions();   // "Watch credits" again (after the end it reads "Cancel")
        }

        // the catalog names an episode after this one (whether or not the queue has it)
        bool catalogNext(const SeriesInfo &info) const {
            int s = 0, e = 0, ns = 0, ne = 0;
            return seriesplan::locate(info, item().id, s, e) && seriesplan::nextEpisode(info, s, e, ns, ne);
        }

        // the queue of the playing episode as every entry point builds it (screens::seriesEpisodeQueue); false when
        // it would not list the playing episode or list nothing more
        bool rebuildQueue() {
            int position = 0;
            std::vector<VodItem> q = screens::seriesEpisodeQueue(app, item(), position);
            if (position < 0 || position >= (int) q.size() || q[(size_t) position].id != item().id
                || q.size() <= queue.size()) {
                return false;
            }
            queue = std::move(q);
            index = position;   // the current item is unchanged (the tracker keeps its own copy)
            LOG_I("player", "series details in memory: %d episodes in the queue", (int) queue.size());
            return true;
        }

        // the series' catalog arrived while this episode plays: the same queue the other entry points build
        // UI7: a series' details can be half a megabyte from a server that takes ten seconds for them (UI6A's console log:
        // they and the episode opened together, and the first picture came after 19 s). They are only for what follows
        // this episode: asked once it plays with a reserve, or a minute after its first picture, or near its end
        void askCatalog(double t) {
            const VodItem &cur = item();
            if (!catalogWanted || finished || catalogRequested == cur.seriesId || app.session().offline) {
                return;
            }
            const Playback &pb = app.playback();
            const StreamInfo &si = pb.info();
            const bool storage = cur.streamUrl.empty() && (!cur.localPath.empty() || cur.localMedia);
            if (pb.state() != PlaybackState::Playing && pb.state() != PlaybackState::Paused) {
                catalogSince = -1;
                return;
            }
            if (catalogSince < 0) {
                catalogSince = t;
            }
            const double left = si.duration > 0 ? si.duration - si.position : 1e9;
            if (!storage && si.cacheSeconds < CATALOG_RESERVE && t - catalogSince < CATALOG_LATEST && left > CATALOG_NEAR_END) {
                return;
            }
            catalogRequested = cur.seriesId;
            LOG_I("player", "series details not in memory: requesting them once for the next episode (%.0f s ahead)", si.cacheSeconds);
            app.vod().requestSeriesInfo(app.session().profile, cur.seriesId);
        }

        void completeQueue() {
            if (!catalogWanted || finished || app.vod().generation() == vodGen) {
                return;
            }
            vodGen = app.vod().generation();
            if (!screens::episodeCatalog(app, item())) {
                return;   // not (yet) there; a failed request is not repeated
            }
            int position = 0;
            std::vector<VodItem> q = screens::seriesEpisodeQueue(app, item(), position);
            catalogWanted = false;
            if (position < 0 || position >= (int) q.size() || q[(size_t) position].id != item().id) {
                return;
            }
            queue = std::move(q);
            index = position;   // the current item is unchanged (the tracker keeps its own copy)
            LOG_I("player", "series details arrived: %d episodes in the queue", (int) queue.size());
            resolveNext();
            refresh(app.now());
        }

        bool autoPlay() const {
            return app.settings().get().autoPlayNextEpisode;
        }

        // i18n-exempt-begin: log values
        const char *durationSource() const {
            return app.playback().duration() > 0 ? "mpv" : tracker.duration() > 0 ? "provider hint" : "unknown";
        }

        // once per episode, ~48 s before the reported end: the state the card depends on (no URL, no credentials)
        void logEndApproach(const autonext::Frame &f, double position, double duration) {
            if (endApproachLogged || !isEpisode() || f.remaining < 0 || f.remaining > f.showRemaining + 3) {
                return;
            }
            endApproachLogged = true;
            const char *card = nextIdx < 0 ? "none (no next episode)" : !f.running ? "held (playback not running normally)"
                               : f.autoPlay ? "due (auto-play)" : "due (manual, auto-play off)";
            LOG_I("player", "end approach: position %.2f of %.2f s (duration from %s), %.2f s left, state %d, recovery %s, "
                            "options panel %s, next %s, auto-play %s -> card %s", position, duration, durationSource(),
                  f.remaining, (int) app.playback().state(), statusName(recovery.status()), panelOpen ? "open" : "closed",
                  nextIdx >= 0 ? logId(queue[(size_t) nextIdx].id).c_str() : "none", f.autoPlay ? "on" : "off", card);
        }

        // the end of file: how far from the reported duration it came, and what the card does
        void logEndOfFile(bool cardWasShown) {
            double duration = tracker.duration();
            double position = tracker.position();
            const char *card;
            if (nextIdx < 0) {
                card = "none: no next episode";
            } else if (countdown.phase() == autonext::Phase::Cancelled) {
                card = "none: watch credits was chosen (Up next panel)";
            } else if (cardWasShown) {
                card = autoPlay() ? "was shown, its count continues after the end" : "was shown, stays (manual)";
            } else {
                card = autoPlay() ? "shown after the end (the end came before the card's window), 7 s countdown"
                                  : "shown after the end (manual, auto-play off)";
            }
            LOG_I("player", "end of file at %.2f s, reported duration %.2f s (from %s, %.2f s short), next %s, auto-play "
                            "%s: card %s", position, duration, durationSource(), duration > 0 ? duration - position : -1.0,
                  nextIdx >= 0 ? logId(queue[(size_t) nextIdx].id).c_str() : "none", autoPlay() ? "on" : "off", card);
        }
        // i18n-exempt-end

        // the Next Episode card's frame: true = start the next episode now
        bool updateCountdown() {
            Playback &pb = app.playback();
            autonext::Frame f;
            f.hasNext = nextIdx >= 0;
            f.autoPlay = autoPlay();
            f.showRemaining = clampNextCardSeconds(app.settings().get().nextCardSeconds);
            f.running = !panelOpen && pb.started() && recovery.status() == stability::Status::Playing
                        && (pb.state() == PlaybackState::Playing || pb.state() == PlaybackState::Paused);
            f.paused = pb.state() == PlaybackState::Paused;
            f.now = app.now();
            double duration = tracker.duration() > 0 ? tracker.duration() : pb.duration();
            double position = pendingSeek ? seekTarget : pb.position();
            f.remaining = duration > 0 && position >= 0 ? std::max(0.0, duration - position) : -1;
            if (!finished) {
                logEndApproach(f, position, duration);
            }
            // the card's picture: asked for a little before the card, once; what the details page showed is there at once
            if (f.hasNext && (countdown.visible() || (f.running && f.remaining >= 0 && f.remaining <= f.showRemaining + 60))) {
                loadNextPicture();
            }
            // UI8A: its sources too, some minutes before the end: the next episode then opens without that wait
            if (f.hasNext && f.running && f.remaining >= 0 && f.remaining <= f.showRemaining + 150
                && nextIdx < (int) queue.size()) {
                const VodItem &n = queue[(size_t) nextIdx];
                if (n.localPath.empty() && n.streamUrl.empty() && !n.localMedia) {
                    app.sources().addons().restingOn(app.session().profile, n.type == ContentType::Series, n.id, app.now());
                }
            }
            bool wasVisible = countdown.visible();
            if (countdown.update(f)) {
                LOG_I("player", "next episode card: countdown finished (%.1f s left in the file)", f.remaining);
                return true;
            }
            if (countdown.visible()) {
                if (!wasVisible) {
                    LOG_I("player", "next episode card shown: %.1f s left, %s", f.remaining,
                          f.autoPlay ? "7 s countdown" : "manual (auto-play off)");   // i18n-exempt: log value
                    showNextPanel(true);
                    refresh(app.now());
                }
                // auto-play OFF: a manual card - no seconds, no bar
                const bool counting = countdown.counting();
                nextCount->setVisibility(counting ? Visibility::Visible : Visibility::Hidden);
                nextTrack->setVisibility(counting ? Visibility::Visible : Visibility::Hidden);
                if (counting && countdown.seconds() != nextShownSeconds) {
                    nextShownSeconds = countdown.seconds();   // the number changes once per second, not per frame
                    nextCount->setText(tr("player.next_seconds", {std::to_string(nextShownSeconds)}));
                }
                // the thin bar fills smoothly over the card's 7 seconds; the card rises into its place
                namespace H = ui2::hud;
                double t = std::min(1.0, (f.now - nextShownAt) / H::NEXT_RISE_SECONDS);
                float ease = (float) (1 - (1 - t) * (1 - t) * (1 - t));
                nextFill->setSize(std::round(nextTrack->getSize().x * countdown.fraction()), 4);
                nextPanel->setPosition(nextPanel->getPosition().x, std::round(H::NEXT_Y + H::NEXT_RISE * (1 - ease)));
            } else if (wasVisible) {
                showNextPanel(false);   // seeked back / stopped running normally: the normal controls are back
                refresh(app.now());
            }
            return false;
        }

        // the countdown ran out or Cross: the current episode is complete, then the next one starts
        void advance(const char *why) {
            if (nextIdx < 0) {
                return;
            }
            finished = true;
            bool before = tracker.progressionCommitted();
            tracker.record(app.now(), -1, true);   // completed, as at the natural end; the next episode with it
            logProgression(why, before);
            reportStremio(StremioAccount::Moment::Finished, tracker.duration());
            app.saveLibrary();
            showNextPanel(false);
            startNext(why);
        }

        // the one transition: the player's normal item start (also used by L1 / R1 and Series Detail's choice)
        void startNext(const char *why) {
            int target = nextIdx;
            if (target < 0 || target >= (int) queue.size()) {
                return;
            }
            LOG_I("player", "next episode (%s): %s -> %s", why, logId(item().id).c_str(), logId(queue[(size_t) target].id).c_str());
            if (panelOpen) {
                closePanel();
            }
            startItem(target, true);
        }

        // the next episode's own picture; one that cannot be loaded gives way to the next best, and without any the card
        // shows the episode's number as it is
        void loadNextPicture() {
            if (nextArt->hasPicture() || nextCover->hasPicture() || !app.images().enabled()) {
                return;
            }
            while (nextPicture < nextPictures.size()) {
                const std::string &url = nextPictures[nextPicture];
                const ImageKind kind = nextUpright ? ImageKind::PosterGrid : ImageKind::Wide;
                if (const std::shared_ptr<ImageSet> set = app.images().get(kind, url)) {
                    if (nextUpright || !autonext::upright(set->source.x, set->source.y)) {
                        setNextPicture(set);
                        redraw();
                        return;
                    }
                    nextUpright = true;             // a cover: asked for again at a cover's size (from the disk)
                    nextPictureWanted = false;
                    continue;
                }
                if (!nextPictureWanted) {
                    nextPictureWanted = true;
                    app.images().want({ImageRequest{kind, url}});
                    return;
                }
                if (!app.images().failed(kind, url)) {
                    return;   // on its way
                }
                nextPicture++;
                nextUpright = nextPictureWanted = false;
            }
        }

        void setNextPicture(const std::shared_ptr<ImageSet> &set) {
            const bool tall = set != nullptr && nextUpright;
            nextArt->set("", tall ? nullptr : set, true);
            nextCover->set("", tall ? set : nullptr, true);
            if (set == nullptr) {
                nextUpright = false;
            }
            layoutNextCard(tall);
        }

        void showNextPanel(bool shown) {
            if (!shown) {
                nextShownSeconds = -1;
            } else if (!nextPanel->isVisible()) {
                nextShownAt = app.now();   // it rises from here
                nextPanel->setPosition(nextPanel->getPosition().x, ui2::hud::NEXT_Y + ui2::hud::NEXT_RISE);
            }
            nextPanel->setVisibility(shown ? Visibility::Visible : Visibility::Hidden);
        }

        // the next episode's card: Play now, Watch credits, as the device in use names its keys
        void layoutNextActions() {
            nextKeys->setHints({{A::PlayNow, tr("player.next_play_now")},
                                {A::WatchCredits, tr(countdown.afterEnd() ? "common.cancel" : "player.watch_credits")}});
        }

        void onInputDeviceChanged() override {
            layoutNextActions();
        }

        void exit() {
            if (!finished) {
                saveFinal("stop");
            }
            if (onExit) {
                onExit(item().id);
            }
            app.pop();
        }

        void seekBy(double seconds) {
            Playback &pb = app.playback();
            if (!pb.started() || !pb.info().seekable) {
                setOverlay(true);
                return;
            }
            double base = pendingSeek ? seekTarget : pb.position();
            double max = tracker.duration() > 0 ? tracker.duration() - 3 : base + seconds;
            seekTarget = std::max(0.0, std::min(base + seconds, max));
            pendingSeek = true;
            tracker.seekPending(seekTarget);
            seekCommitAt = app.now() + SEEK_COMMIT_DELAY;
            setOverlay(true);
            refresh(app.now());
        }

        // periodic progress of the current item; toDisk: also write history.json
        void saveProgress(bool toDisk) {
            bool before = tracker.progressionCommitted();
            bool wrote = tracker.record(app.now());
            logProgression("periodic sample", before);   // log reason i18n-exempt
            if (app.playback().state() == PlaybackState::Playing) {
                reportStremio(StremioAccount::Moment::Playing, tracker.position());
            }
            if (wrote && toDisk) {
                // every DISK_EVERY s while playing: the small files only, written in the background (no serialization
                // of history.json, no fsync on the render thread): a Local Media film's local-resume.json, a source's
                // movie / episode its playing.json (LibraryStore::PLAYING_FILE: a close without notice keeps it)
                app.saveLibraryInBackground(true);
                reportServer(mediabrowser::Report::Progress, tracker.position());
            }
        }

        // stop / pause / next episode / app exit: the position mpv has right now, written to disk at once.
        // ends: the playback of this item ends (not a pause)
        void saveFinal(const char *why, bool ends = true) {
            double now = app.playback().queryPosition();
            bool before = tracker.progressionCommitted();
            if (!statusClipPlaying && tracker.record(app.now(), now)) {   // NG21: never a status clip's position   // a final position in the last 45 s commits the progression too
                logProgression(why, before);
                app.saveLibrary();
                LOG_I("player", "%s: progress saved at %.3fs of %.0fs", why, tracker.position(), tracker.duration());
            }
            reportServer(ends ? mediabrowser::Report::Stop : mediabrowser::Report::Progress, tracker.position());
            if (!statusClipPlaying) {
                reportStremio(ends ? StremioAccount::Moment::Stopped : StremioAccount::Moment::Paused,
                              now > 0 ? now : tracker.position());
            }
        }

        // NG27-FIX1: a title of the Stremio source: its position goes to the Stremio account too (stremio-core's
        // player rules, app/stremio_account.h); nothing when not signed in. Once per playback of an item after its
        // end / stop (an automatic next episode after the end reports nothing more for it).
        void reportStremio(StremioAccount::Moment moment, double position) {
            const VodItem &it = item();
            if (statusClipPlaying || it.localMedia || !app.session().profile.isStremioSource()) {
                return;
            }
            if (it.id != stremioItem) {
                stremioItem = it.id;
                stremioEnded = false;
            }
            if (stremioEnded) {
                return;
            }
            const bool episode = isEpisode();
            StremioAccount::Title t;
            t.id = episode ? it.seriesId : it.id;
            t.type = episode ? "series" : "movie";   // i18n-exempt: Stremio types
            t.name = episode ? it.seriesName : it.title;
            t.poster = it.image;
            t.videoId = it.id;
            std::string next;
            if (episode && nextIdx >= 0 && nextIdx < (int) queue.size()) {
                next = queue[(size_t) nextIdx].id;
            }
            if (moment == StremioAccount::Moment::Stopped || moment == StremioAccount::Moment::Finished) {
                stremioEnded = true;
            }
            app.stremio().progress(t, moment, position, tracker.duration(), next, app.now());
        }

        // a movie / episode streamed from the signed-in Jellyfin / Emby server (not a download, not a local file)
        bool serverItem() const {
            return item().localPath.empty() && !item().localMedia && app.session().profile.isMediaServer();
        }

        // the server keeps the position too (other clients resume there; it marks the item played near its end)
        void reportServer(mediabrowser::Report what, double position) {
            if (!serverItem() || playSessionId.empty()) {
                return;
            }
            bool paused = app.playback().state() == PlaybackState::Paused;
            app.sources().mediaServer().report(app.session().profile, what, item().id, playSessionId, position, paused);
            if (what == mediabrowser::Report::Stop) {
                playSessionId.clear();   // one Stop per playback
            }
        }

        // ------------------------------------------------------------------ overlay
        // ------------------------------------------------------------------ the picture's bands (V7 Final r2)
        void buildOverlay() {
            namespace H = ui2::hud;
            top = bands[0] = ui2::appear(this, FloatRect(0, 0, theme::SCREEN_W, H::CLOCK_H), theme::none(), 0, -12);
            ui::fade(top, FloatRect(0, 0, theme::SCREEN_W, H::CLOCK_H), theme::overlay(), ui::Edge::Top);
            clock = ui::label(top, "", theme::BODY, 0, H::CLOCK_Y, ui::Weight::SemiBold, theme::textStrong());
            clock->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            bottom = bands[1] = ui2::appear(this, FloatRect(0, H::Y, theme::SCREEN_W, H::H), theme::none(), 0, 16);
            auto *shade = ui::box(bottom, FloatRect(0, -H::SHADE_UP, theme::SCREEN_W, H::H + H::SHADE_UP), theme::none(), 0);
            screens::hudShade(shade, H::H + H::SHADE_UP, H::SOLID, false);
            title = ui::label(bottom, "", theme::HEADING, layout::SAFE_X, H::TITLE_Y, ui::Weight::SemiBold, theme::textStrong());
            title->setMaxWidth(H::TITLE_W);
            chips = ui::label(bottom, "", theme::LABEL, layout::SAFE_X, H::LINE_Y, ui::Weight::Regular, theme::textSecondary());
            chips->setMaxWidth(H::TITLE_W);
            timeLabel = ui::label(bottom, "", theme::BODY, 0, H::TIME_Y, ui::Weight::SemiBold, theme::textStrong());
            durationLabel = ui::label(bottom, "", theme::BODY, 0, H::TIME_Y, ui::Weight::Regular, theme::textSecondary());
            durationLabel->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
            barTrack = ui::box(bottom, FloatRect(layout::SAFE_X, H::BAR_Y, theme::CONTENT_W, H::BAR_H), theme::progressTrack(), 0);
            Color held = theme::textPrimary();
            held.a = 80;
            for (int i = 0; i < bufferstate::MAX_BAR_RANGES; i++) {
                auto *r = ui::box(barTrack, FloatRect(0, 0, H::BAR_H, H::BAR_H), held, 0);
                ui2::show(r, false);
                barBuffered.push_back(r);
            }
            barFill = ui::box(barTrack, FloatRect(0, 0, 1, H::BAR_H), theme::accent(), 0);
            barMark = ui2::slash(bottom, layout::SAFE_X, H::MARK_Y);
            seekTag = ui::box(bottom, FloatRect(0, H::SEEK_Y, H::SEEK_W, H::SEEK_H), theme::focus(), theme::corner());
            seekText = ui::label(seekTag, "", theme::BODY, 0, ui::Label::centerOffset(theme::BODY, H::SEEK_H), ui::Weight::SemiBold, theme::textStrong());
            seekText->setAlign(ui::Align::Center, H::SEEK_W);
            ui2::show(seekTag, false);
            const ui::Pict picts[HUD_CONTROLS] = {ui::Pict::Replay10, ui::Pict::Play, ui::Pict::Forward10, ui::Pict::Audio, ui::Pict::Subtitles, ui::Pict::Picture};
            for (int i = 0; i < HUD_CONTROLS; i++) {
                HudControl &c = controls[i];
                c.box = ui::box(bottom, FloatRect(H::CTL_X + (float) i * (H::CTL_W + H::CTL_GAP), H::CTL_Y, H::CTL_W, H::CTL_H), theme::none(), theme::corner());
                const float size = i == 1 ? 34 : i < 3 ? 32 : 28;
                c.icon = new ui::Pictogram(picts[i], size, theme::textPrimary());
                c.icon->setPosition(i < 3 ? (H::CTL_W - size) / 2 : H::CTL_PAD, (H::CTL_H - size) / 2);
                c.box->add(c.icon);
                if (i >= 3) {
                    c.label = ui::label(c.box, "", theme::LABEL, H::CTL_PAD + 28 + 12, ui::Label::centerOffset(theme::LABEL, H::CTL_H), ui::Weight::SemiBold);
                    c.label->setMaxWidth(H::CTL_TEXT);
                }
            }
            pauseIcon = new ui::Pictogram(ui::Pict::Pause, 34, theme::textPrimary());
            pauseIcon->setPosition((H::CTL_W - 34) / 2, (H::CTL_H - 34) / 2);
            controls[1].box->add(pauseIcon);
            hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setShortcuts({A::Info, A::Favorite, A::PreviousEpisode, A::SeekMinute});
            hints->setPosition(layout::SAFE_X, ui2::hints::Y - H::Y);
            bottom->add(hints);
            glass = new ui2::Glass(this);
            openingPage = new ui2::Opening(this);
            openKeys = new ui::HintBar();
            openKeys->setOwner(this);
            openKeys->setPosition(layout::SAFE_X, ui2::hints::Y);
            openingPage->add(openKeys);
            openKeys->setHints({{A::Back, tr("common.cancel")}});
            refreshControls();
        }

        void buildCentre() {
            namespace H = ui2::hud;
            const float w = H::ERROR_W - 2 * H::ERROR_PAD;
            centre = ui2::appear(this, FloatRect(H::ERROR_X, H::ERROR_Y, H::ERROR_W, 250), theme::surface(), 0, 24);
            centreTitle = ui::label(centre, "", theme::HEADING, H::ERROR_PAD, 40, ui::Weight::SemiBold, theme::textStrong());
            centreTitle->setMaxWidth(w);
            centreTitle->setMaxLines(3);
            centreText = ui::label(centre, "", theme::BODY, H::ERROR_PAD, 0, ui::Weight::Regular, theme::textSecondary());
            centreText->setMaxWidth(w);
            centreText->setMaxLines(3);
            centreHints = new ui::HintBar();
            centreHints->setOwner(this);
            centreHints->setSize(w, layout::HINTS_H);
            centreHints->setPosition(H::ERROR_PAD, 184);
            centre->add(centreHints);
            ui2::show(centre, false);

            endPanel = ui2::appear(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), theme::background(), 0, 24, 0.3);
            endPanel->setCornersRadius(0);
            endTitle = ui::label(endPanel, "", ui2::opening::TITLE, layout::SAFE_X, H::END_TITLE_Y, ui::Weight::Title, theme::textStrong());
            endText = ui::label(endPanel, "", theme::BODY, layout::SAFE_X, H::END_TEXT_Y, ui::Weight::Regular, theme::textSecondary());
            endText->setMaxWidth(theme::CONTENT_W);
            endHints = new ui::HintBar();
            endHints->setOwner(this);
            endHints->setSize(theme::CONTENT_W, layout::HINTS_H);
            endHints->setPosition(layout::SAFE_X, ui2::hints::Y);
            endPanel->add(endHints);
            ui2::show(endPanel, false);
        }

        void buildPanel() {
            namespace H = ui2::hud;
            panel = panelIn = ui2::appear(this, FloatRect(H::MENU_X, 0, H::MENU_W, 100), theme::surface(), 0, 20);
            panelTitle = ui::label(panel, "", theme::BODY, H::MENU_PAD + ui2::ROW_TEXT_X, 16 + ui::Label::centerOffset(theme::BODY, H::MENU_TITLE_H),
                                   ui::Weight::SemiBold, theme::textSecondary());
            panelTitle->setMaxWidth(H::MENU_W - 2 * (H::MENU_PAD + ui2::ROW_TEXT_X));
            panelList = new ui::ListView(FloatRect(H::MENU_PAD, 16 + H::MENU_TITLE_H, H::MENU_W - 2 * H::MENU_PAD + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP,
                                                   H::MENU_ROWS * (H::MENU_ROW + H::MENU_GAP) - H::MENU_GAP), H::MENU_ROW, H::MENU_GAP, this);
            panel->add(panelList);
            panelKeys = new ui::HintBar();
            panelKeys->setOwner(this);
            panelKeys->setSize(H::MENU_W - 2 * (H::MENU_PAD + ui2::ROW_TEXT_X), layout::HINTS_H);
            panel->add(panelKeys);
            ui2::show(panel, false);
        }

        // the next episode: its picture, title, what the buttons do, the seconds left on a line at the card's edge
        void buildNextPanel() {
            namespace H = ui2::hud;
            nextPanel = ui2::appear(this, FloatRect(H::NEXT_X, H::NEXT_Y, H::NEXT_W, H::NEXT_H), theme::surface(), 44, 0);
            nextArt = new ui2::Tile(nextPanel, FloatRect(H::NEXT_ART_X, H::NEXT_ART_Y, H::NEXT_ART_W, H::NEXT_ART_H));
            nextCover = new ui2::Tile(nextPanel, FloatRect(0, 0, H::TALL_ART_W, H::TALL_H));
            nextNumber = ui::label(nextPanel, "", ui2::opening::TITLE, H::NEXT_ART_X,
                                   H::NEXT_ART_Y + ui::Label::centerOffset(ui2::opening::TITLE, H::NEXT_ART_H), ui::Weight::Title, theme::textMuted());
            nextNumber->setAlign(ui::Align::Center, H::NEXT_ART_W);
            nextEyebrow = ui::label(nextPanel, tr("player.next_eyebrow"), theme::CAPTION, 0, 0, ui::Weight::SemiBold, theme::accentText());
            nextText = ui::label(nextPanel, "", theme::BODY, 0, 0, ui::Weight::SemiBold, theme::textStrong());
            nextLine = ui::label(nextPanel, "", theme::CAPTION, 0, 0, ui::Weight::Regular, theme::textSecondary());
            nextKeys = new ui::HintBar();
            nextKeys->setOwner(this);
            nextPanel->add(nextKeys);
            nextCount = ui::label(nextPanel, "", theme::LABEL, 0, 0, ui::Weight::Regular, theme::textSecondary());
            nextTrack = ui::box(nextPanel, FloatRect(0, H::NEXT_H - 4, H::NEXT_W, 4), theme::progressTrack(), 0);
            nextFill = ui::box(nextTrack, FloatRect(0, 0, 1, 4), theme::accent(), 0);
            layoutNextCard(false);
            layoutNextActions();
            ui2::show(nextPanel, false);
        }

        // The card has two shapes, after its picture's own: a still from the episode (wide) above the keys, or a cover
        // (upright) as tall as the card. A cover is never cut to a wide strip and enlarged
        void layoutNextCard(bool tall) {
            namespace H = ui2::hud;
            const float w = tall ? H::TALL_W : H::NEXT_W, h = tall ? H::TALL_H : H::NEXT_H;
            const float x = tall ? H::TALL_TEXT_X : H::NEXT_TEXT_X, room = w - x - 24;
            nextPanel->setSize(w, h);
            nextPanel->setPosition(tall ? H::TALL_X : H::NEXT_X, nextPanel->getPosition().y);
            ui2::show(nextArt, !tall);
            ui2::show(nextCover, tall);
            ui2::show(nextNumber, !tall && !nextArt->hasPicture());
            nextEyebrow->setPosition(x, tall ? 24 : 18);
            nextEyebrow->setMaxWidth(tall ? room - 80 : room);      // the seconds beside it
            nextText->setPosition(x, tall ? 62 : 48);
            nextText->setMaxWidth(room);
            nextLine->setPosition(x, tall ? 106 : 86);
            nextLine->setMaxWidth(room);
            nextKeys->setSize(tall ? room : w - 24 - 100, layout::HINTS_H);
            nextKeys->setPosition(tall ? x : 24, tall ? 176 : 134);
            nextCount->setPosition(0, tall ? 23 : 138);
            nextCount->setAlign(ui::Align::Right, w - 24);
            const float line = tall ? H::TALL_ART_W : 0;            // the seconds' line: beside the cover
            nextTrack->setPosition(line, h - 4);
            nextTrack->setSize(w - line, 4);
        }

        // a video larger than 1080p plays with its own picture and frame rate: nothing to choose for it
        bool locked(Row row) const {
            return (row == Row::EnhanceMenu || row == Row::EnhancePicture || row == Row::EnhanceSmooth || row == Row::EnhanceCompare)
                   && enhance::Control::get().largeOriginalNow();
        }

        // the options' row: its name; what is in use beside it, or under it where that is a line of its own
        PanelRow makePanelRow(float w, float h) {
            PanelRow r;
            r.bg = new ui::RowFrame(w, h);
            r.name = ui::label(r.bg, "", theme::BODY, ui2::ROW_TEXT_X, 0);
            r.detail = ui::label(r.bg, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, h), ui::Weight::Regular, theme::textSecondary());
            r.under = ui::label(r.bg, "", theme::CAPTION, ui2::ROW_TEXT_X, 32, ui::Weight::Regular, theme::textMuted());
            r.under->setMaxWidth(w - ui2::ROW_TEXT_X - ui2::hud::MENU_MARK);
            r.check = new ui::Pictogram(ui::Pict::Check, 26, theme::accentText());
            r.check->setPosition(w - 50, (h - 26) / 2);
            r.bg->add(r.check);
            r.chevron = new ui::Pictogram(ui::Pict::ChevronRight, 22, theme::textMuted());
            r.chevron->setPosition(w - 46, (h - 22) / 2);
            r.bg->add(r.chevron);
            return r;
        }

        void bindPanelRow(PanelRow &r, const PanelItem &pi, const std::string &name, const std::string &detail, bool checked, bool focused) {
            const float w = r.bg->getSize().x, h = r.bg->getSize().y;
            const ui::OptionKind kind = optionKind(pi.row);
            const bool menu = kind == ui::OptionKind::Menu, note = pi.row == Row::SubtitleNote, off = locked(pi.row);
            const bool track = pi.row == Row::AudioTrack || pi.row == Row::SubtitleTrack;
            // every value ends at one line; the mark after it (it opens something, it is chosen) has a column of its own
            const float right = w - ui2::hud::MENU_MARK, room = right - ui2::ROW_TEXT_X;
            r.name->setCharSize(note ? theme::CAPTION : theme::BODY);
            r.name->setMaxLines(note ? 2 : 1);
            const bool strong = (focused || checked) && !off;
            r.name->setWeight(strong ? ui::Weight::SemiBold : ui::Weight::Regular);
            r.name->setColor(note || off ? theme::textMuted() : strong ? theme::textStrong() : theme::textPrimary());
            r.detail->setColor(off ? theme::textMuted() : focused ? theme::textPrimary() : theme::textSecondary());
            r.name->setMaxWidth(room);
            r.name->setText(name);
            r.detail->setMaxWidth(room);
            r.detail->setText(detail);
            // a track's description that does not fit beside its language stands under it; other values are cut
            const bool below = track && !detail.empty() && r.name->width() + 24 + r.detail->width() > room;
            r.under->setText(below ? detail : "");
            if (below || note) {
                r.detail->setText("");
            } else if (!detail.empty()) {
                r.name->setMaxWidth(std::max(room * 0.45f, room - 24 - r.detail->width()));
                r.detail->setMaxWidth(room - 24 - r.name->width());
            }
            r.detail->setPosition(std::round(right - r.detail->width()), r.detail->getPosition().y);
            r.name->setPosition(ui2::ROW_TEXT_X, below ? 1 : note ? std::round((h - r.name->height()) / 2) : ui::Label::centerOffset(theme::BODY, h));
            ui2::show(r.check, checked);
            ui2::show(r.chevron, !checked && !off && (menu || kind == ui::OptionKind::Choice));
            r.chevron->setColor(focused ? theme::textPrimary() : theme::textMuted());
            r.bg->setState(focused);
        }

        // the bar's buttons: the focused one (the play button turns light), the one whose menu is open
        void refreshControls() {
            namespace H = ui2::hud;
            const bool paused = app.playback().state() == PlaybackState::Paused;
            ui2::show(controls[1].icon, paused);
            ui2::show(pauseIcon, !paused);
            const auto &list = app.playback().trackList();
            const tracks::Track *a = tracks::selected(list, tracks::Kind::Audio), *s = tracks::selected(list, tracks::Kind::Subtitle);
            const std::string names[3] = {a ? tracks::label(*a, ordinalOf(*a)) : tr("options.audio"),
                                          s ? tracks::label(*s, ordinalOf(*s)) : tr("options.subtitles"), tr("options.video")};
            float x = theme::SCREEN_W - H::CTL_X;
            for (int i = HUD_CONTROLS - 1; i >= 0; i--) {
                HudControl &c = controls[i];
                const bool on = hudFocus == i && !panelOpen, open = panelOpen && i >= 3 && controlMenu(i) == panelOrigin;
                const Color ink = on ? theme::textOnLight() : theme::textPrimary();
                c.box->setFillColor(on ? theme::plate() : open ? theme::focus() : theme::none());
                c.icon->setColor(ink);
                if (i == 1) {
                    pauseIcon->setColor(ink);
                }
                if (i >= 3) {
                    c.label->setText(names[i - 3]);
                    c.label->setColor(ink);
                    const float w = H::CTL_PAD + 28 + 12 + std::ceil(c.label->width()) + H::CTL_PAD;
                    x -= w;
                    c.box->setSize(w, H::CTL_H);
                    c.box->setPosition(x, H::CTL_Y);
                    x -= H::CTL_GAP;
                }
            }
        }

        // the title's lines and the time line
        void refreshHud(double position, double duration, const std::string &state) {
            namespace H = ui2::hud;
            const VodItem &it = item();
            const std::string dot = "  \xC2\xB7  ";
            title->setText(isEpisode() ? episodeTitle(it) : it.title);
            std::string text = isEpisode() ? it.seriesName + dot + tr("episode.code_short", {std::to_string(it.season), std::to_string(it.episode)})
                                           : it.year > 0 ? std::to_string(it.year) : "";
            chips->setText(text + (text.empty() || state.empty() ? "" : dot) + state);
            durationLabel->setText(duration > 0 ? "/ " + fmt::clock(duration) : "");
            timeLabel->setText(fmt::clock(position, duration >= 3600 && position >= 3600));
            timeLabel->setPosition(std::round(layout::SAFE_RIGHT - durationLabel->width() - (duration > 0 ? 10 : 0) - timeLabel->width()), H::TIME_Y);
            const float x = std::round(barTrack->getSize().x * (float) progress::fraction(position, duration));
            barFill->setSize(std::max(1.0f, x), H::BAR_H);
            for (RectangleShape *b: barBuffered) {
                b->setSize(b->getSize().x, H::BAR_H);
            }
            const bool here = hudFocus < 0 && !panelOpen;        // Left / Right move along the line
            barMark->setScale(here ? H::MARK_W / ui2::SLASH_W : 1, here ? H::MARK_H / ui2::SLASH_H : 1);
            barMark->setFillColor(here ? theme::textStrong() : theme::accent());
            barMark->setPosition(layout::SAFE_X + x - 4, here ? H::MARK_Y : H::MARK_Y + 3);
            ui2::show(seekTag, pendingSeek);
            if (pendingSeek) {
                seekText->setText(timeLabel->getText());
                seekTag->setPosition(std::min(std::max(layout::SAFE_X, layout::SAFE_X + x - H::SEEK_W / 2), layout::SAFE_RIGHT - H::SEEK_W), H::SEEK_Y);
            }
        }

        // what stands over (or instead of) the picture: opening, waiting, a failure
        void refreshState(stability::Status rs) {
            namespace H = ui2::hud;
            const VodItem &it = item();
            const bool opens = !finished && !choosing && rs == stability::Status::Opening;
            const bool waits = !finished && !choosing && (rs == stability::Status::Buffering || rs == stability::Status::Reconnecting);
            const bool fails = !finished && !choosing && (rs == stability::Status::Refused || rs == stability::Status::Failed);
            if (opens) {
                const std::string key = it.localMedia ? "" : isEpisode() ? ui2::ArtBook::series(it.seriesId) : ui2::ArtBook::movie(it.id);
                openingPage->set(app, key, isEpisode() ? it.seriesName : it.title,
                                 isEpisode() ? tr("episode.code_short", {std::to_string(it.season), std::to_string(it.episode)}) + "  \xC2\xB7  " + episodeTitle(it)
                                             : it.year > 0 ? std::to_string(it.year) : "");
                openingPage->setStatus(centreText->getText(), addonStarted && streamChosen < streamOptions.size() ? sourceLine(streamChosen) : "");
            } else {
                openingPage->leave();
            }
            waitingSince = !waits ? -1 : waitingSince < 0 ? app.now() : waitingSince;
            glass->setShown(waits);
            if (waits) {
                ui2::fillGlass(glass, app.playback(), app.now() - waitingSince, flow.quiet(app.now()),
                               rs == stability::Status::Buffering ? "" : centreTitle->getText() + "  \xC2\xB7  " + centreText->getText());
            }
            ui2::show(centre, fails);
            if (fails) {
                centre->setFillColor(theme::surface());
                float y = 40 + centreTitle->height() + 14;
                centreText->setPosition(H::ERROR_PAD, y);
                y += centreText->getText().empty() ? 0 : centreText->height() + 28;
                centreHints->setPosition(H::ERROR_PAD, y);
                centre->setSize(H::ERROR_W, y + layout::HINTS_H + 34);
            }
            showBands();
        }

        // the bands are not drawn under the opening page
        void showBands() {
            const bool on = overlayVisible && !panelOpen && !openingPage->isShown();   // the options stand alone
            for (ui2::Appear *b: bands) {
                b->setShown(on);
            }
            liftSubtitles();
        }

        // the subtitles stand above the controls while those are shown (mpv sub-pos; the viewer's own position otherwise)
        void liftSubtitles() {
            if (openingPage == nullptr) {
                return;
            }
            const int own = substyle::positionPercent(substyle::clamp(app.settings().get().subtitleStyle)[substyle::Position]);
            const int lift = overlayVisible && !panelOpen ? std::max(0, own - ui2::hud::SUBTITLE_LOWEST) : 0;
            if (lift != subtitleLift) {
                subtitleLift = lift;
                app.playback().applyOptions({{"sub-pos", std::to_string(own - lift)}});   // i18n-exempt: mpv option
            }
        }

        ui2::Opening *openingPage = nullptr;     // null: before the page is built
        patience::Flow flow;                      // when data last came
        double flowOpen = patience::NEVER;
        std::string playedKey;                    // the add-on stream that showed a picture
        ui2::Appear *bands[2] = {};               // top, bottom
        ui::HintBar *openKeys = nullptr;
        ui2::Glass *glass = nullptr;
        ui2::Appear *panelIn = nullptr;           // the options panel, and its keys
        ui::HintBar *panelKeys = nullptr;
        double waitingSince = -1;
        ConvexShape *barMark = nullptr;
        RectangleShape *seekTag = nullptr;
        ui::Label *seekText = nullptr, *nextNumber = nullptr, *nextLine = nullptr, *nextEyebrow = nullptr;
        ui::HintBar *nextKeys = nullptr;
        int subtitleLift = 0;

        void buildInfo() {
            info = infoPanel.build(this, layout::SAFE_X, ui2::hud::INFO_Y);
            ui2::show(info, app.settings().get().showTechnicalInfo);
        }

        // the menu a track button opens
        static int controlMenu(int control) {
            return control == 3 ? MENU_AUDIO : control == 4 ? MENU_SUBTITLES : MENU_VIDEO;
        }

        // Cross on a HUD button
        void pressControl(int control) {
            switch (control) {
                case 0:
                    seekBy(-10);
                    return;
                case 2:
                    seekBy(10);
                    return;
                case 1:
                    togglePause();
                    return;
                default:
                    openPanel(controlMenu(control));
                    return;
            }
        }

        void togglePause() {
            Playback &pb = app.playback();
            if (pb.state() == PlaybackState::Playing || pb.state() == PlaybackState::Paused) {
                bool pause = pb.state() == PlaybackState::Playing;
                systemPause.userChanged();
                if (pause) {
                    saveFinal("pause", false);   // the exact paused position (the playback goes on)
                }
                pb.setPaused(pause);
                setOverlay(true);
            } else {
                setOverlay(!overlayVisible);
            }
            refresh(app.now());
        }

        void setOverlay(bool show) {
            if (!show) {
                hudFocus = -1;   // the HUD comes back on the timeline (Left / Right seek)
            }
            overlayVisible = show;
            showBands();
        }

        void refresh(double now) {
            Playback &pb = app.playback();
            const VodItem &it = item();
            const StreamInfo &si = pb.info();
            std::string copy = tr(it.localMedia ? "player.local_file" : "player.offline_copy");
            clock->setText(clockx::localTime());
            // the title, then one line: "S1 E2 · Episode", the resolution, the state ("1080p · Paused")
            std::vector<std::string> line;
            if (isEpisode()) {
                title->setText(it.seriesName);
                line.push_back(tr("episode.code_short", {std::to_string(it.season), std::to_string(it.episode)})
                               + "  \xC2\xB7  " + episodeTitle(it));
            } else {
                title->setText(it.title);
            }

            double duration = tracker.duration() > 0 ? tracker.duration() : pb.duration();
            double position = pendingSeek ? seekTarget : (pb.started() ? pb.position() : tracker.position());
            const float w = barTrack->getSize().x;
            // §8.3: buffered ranges (not for the console's own files: all of a local file is there)
            {
                std::vector<bufferstate::Range> held;
                if (pb.buffering().kind() != bufferpolicy::Kind::Local && pb.started()) {
                    held = bufferstate::barRanges(si.cache, duration, position);
                }
                for (size_t i = 0; i < barBuffered.size(); i++) {
                    if (i >= held.size()) {
                        barBuffered[i]->setVisibility(Visibility::Hidden);
                        continue;
                    }
                    const float x0 = std::round(w * (float) held[i].start);
                    const float x1 = std::round(w * (float) held[i].end);
                    barBuffered[i]->setPosition(x0, 0);
                    barBuffered[i]->setSize(std::max(ui2::hud::BAR_H + 1, x1 - x0), ui2::hud::BAR_H);
                    barBuffered[i]->setVisibility(Visibility::Visible);
                }
            }
            const bool hours = duration >= 3600;
            std::string time = fmt::clock(position, hours && position >= 3600);
            if (pendingSeek) {
                time = "\xE2\x86\x92 " + time;   // arrow: target of the pending seek
            }
            timeLabel->setText(time);
            durationLabel->setText(duration > 0 ? fmt::clock(duration) : "");
            std::string res = fmt::resolution(si.width, si.height);
            if (!res.empty()) {
                line.push_back(res);
            }
            if (!it.localPath.empty()) {
                line.push_back(copy);
            }
            if (pb.state() == PlaybackState::Paused) {
                line.push_back(tr("player.paused"));
            }
            std::string lineText;
            for (const auto &l: line) {
                lineText += (lineText.empty() ? "" : "  \xC2\xB7  ") + l;
            }
            chips->setText(lineText);
            std::string state;
            for (size_t i = isEpisode() ? 1 : 0; i < line.size(); i++) {
                state += (state.empty() ? "" : "  \xC2\xB7  ") + line[i];
            }
            refreshHud(position, duration, state);
            refreshControls();
            // the everyday controls only (L2 / R2 still seek a minute)
            // (Triangle still shows the technical info; it is also in Options > Technical info)
            // while the next-episode countdown is shown, Cross / Circle are its Play now / Cancel
            const bool counting = countdown.visible();
            screens::Hints h;
            if (panelOpen) {
                // the popover's keys (design-references/playback-subtitles.webp: "Select", "Close subtitles")
                h.push_back({A::Confirm, tr("common.select")});
                h.push_back({A::Back, panelLevel != panelOrigin ? tr("common.back")
                                      : tr(panelOrigin == MENU_AUDIO ? "player.close_audio"
                                           : panelOrigin == MENU_SUBTITLES ? "player.close_subtitles"
                                           : panelOrigin == MENU_VIDEO ? "player.close_video" : "player.close_options")});
            } else if (hudFocus >= 0 && !counting) {
                // a button of the HUD has the focus: Cross presses it, Up goes back to the timeline (seeking)
                h.push_back({A::Confirm, tr("common.select")});
                h.push_back({A::Options, tr("player.options")});
                h.push_back({A::Back, tr("common.back")});
            } else {
                if (counting) {
                    h.push_back({A::PlayNow, tr("player.next_play_now")});
                } else {
                    h.push_back({A::PlayPause, tr(pb.state() == PlaybackState::Paused ? "common.play" : "player.pause")});
                }
                h.push_back({A::Seek, tr("player.seek_10")});
                h.push_back({A::Options, tr("player.options")});
                if (isEpisode()) {
                    h.push_back({A::NextEpisode, tr("player.next_episode")});
                }
                h.push_back(counting ? ui::Hint{A::WatchCredits, tr(countdown.afterEnd() ? "common.cancel" : "player.watch_credits")}
                                     : ui::Hint{A::Back, tr("common.back")});
            }
            hints->setHints(h);
            if (panelOpen) {
                panelKeys->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr(panelLevel != panelOrigin ? "common.back" : "common.close")}});
            }

            stability::Status rs = recovery.status();
            // the state of the playback, in words (refreshState shows them where they belong)
            centreTitle->setColor(rs == stability::Status::Failed ? theme::danger() : theme::textPrimary());
            int secondsLeft = (int) std::ceil(recovery.secondsLeft(now));
            std::string attempt = tr("player.attempt_of", {std::to_string(recovery.attempts()),
                                                           std::to_string(recovery.maxAttempts())});
            if (rs == stability::Status::Opening) {
                centreTitle->setText(isEpisode() ? it.seriesName : it.title);
                centreText->setText(torrentWaiting ? torrentStatusText()
                                    : tracker.position() > 1 ? tr("player.resuming_at", {fmt::clock(tracker.position())})
                                                             : tr("player.opening"));
            } else if (rs == stability::Status::Reconnecting) {
                centreTitle->setText(tr("player.reconnecting"));
                centreText->setText(secondsLeft > 0 ? tr("player.next_attempt", {std::to_string(secondsLeft), attempt})
                                                    : tr("player.attempt", {attempt}));
            } else if (rs == stability::Status::Refused) {
                centreTitle->setText(tr("player.http_403"));
                centreText->setText(tr("player.retrying_in", {std::to_string(secondsLeft), attempt}));
                centreHints->setHints({{A::Confirm, tr("player.retry_now")}, {A::Back, tr("common.cancel")}});
            } else if (rs == stability::Status::Failed) {
                bool stopped = pb.state() == PlaybackState::Error;
                centreTitle->setText(stopped && !pb.errorMessage().empty() ? pb.errorMessage() : tr("player.title_unavailable"));
                centreText->setText(recovery.attempts() > 0 ? tr("player.gave_up", {std::to_string(recovery.attempts())}) : "");
                centreHints->setHints({{A::Confirm, tr("player.retry")}, {A::Back, tr("common.back")}});
            }
            refreshState(rs);

            if (rs == stability::Status::Failed && info->isVisible()) {
                info->setVisibility(Visibility::Hidden);   // it stood over the failure's text
            }
            if (info->isVisible()) {
                infoPanel.set(screens::playbackBrief(app.playback()));
                return;                      // every counter is in the log and in Validation's report
            }
        }

        int countTracks(tracks::Kind kind) {
            int n = 0;
            for (const auto &t: app.playback().trackList()) {
                n += t.kind == kind;
            }
            return n;
        }

        // ------------------------------------------------------------------ options panel
        // the track's position among the tracks of its kind (labels "Track 2" for untagged tracks)
        int ordinalOf(const tracks::Track &track) {
            int n = 0;
            for (const auto &t: app.playback().trackList()) {
                if (t.kind == track.kind) {
                    n++;
                    if (t.id == track.id) {
                        return n;
                    }
                }
            }
            return track.id;
        }

        enum class Row {
            AudioMenu,
            SubtitleMenu,
            VideoMenu,
            SubtitleStyleMenu,
            SubtitlePreset,   // NG16-FIX1: level 4, the subtitle style (Settings > Subtitles has the same rows)
            SubtitleField,    // trackId = the substyle::Field
            SubtitleReset,
            SubtitleNote,     // what the playing subtitle allows (ASS and images: size and position only)
            TechInfo,
            EnhanceMenu,
            EnhancePicture, // level 5: the Settings values, applied at once and kept
            EnhanceSmooth,
            EnhanceCompare, // the untouched picture for a moment (not kept)
            SourceMenu,     // a Stremio title with several streams: which one plays
            AudioTrack,     // level 1
            SubtitleTrack,  // level 2 (id 0 = off)
            SubtitleDelay,  // level 2: timing of this item's subtitles
            SubtitleDelayReset, // level 2 (§11.2): back to 0.00 (shown while the timing is moved)
            PlaybackSpeed,  // level 0 (§12): this item's speed, pitch kept
            SubtitleDrive,  // level 2 (NG25): a subtitle file from a USB drive
            AudioDialogue,  // level 1 (NG21): the Settings values, applied at once and kept
            AudioNight,
            AudioDelay,
            Aspect,         // level 3: video geometry
            Crop,
            Zoom,
            PositionX,
            PositionY,
            ResetGeometry,
            DisplayDefault, // the current aspect / crop / zoom become the Settings defaults
            BackRow
        };

        // the Options panel's menus (panelLevel)
        enum Menu {
            MENU_MAIN = 0,
            MENU_AUDIO = 1,
            MENU_SUBTITLES = 2,
            MENU_VIDEO = 3,
            MENU_SUBTITLE_STYLE = 4,
            MENU_ENHANCE = 5
        };

        struct PanelItem {
            Row row;
            int trackId = 0;
        };

        // the panel is as tall as its rows (up to MENU_ROWS, then the list scrolls); its bottom stays above the times
        void layoutPopover() {
            namespace H = ui2::hud;
            const int n = std::max(1, std::min((int) panelItems.size(), H::MENU_ROWS));
            const float keysAt = 16 + H::MENU_TITLE_H + (float) n * (H::MENU_ROW + H::MENU_GAP) + 8, tall = keysAt + H::MENU_KEYS_H + 12;
            panelKeys->setPosition(H::MENU_PAD + ui2::ROW_TEXT_X, keysAt + std::round((H::MENU_KEYS_H - layout::HINTS_H) / 2));
            panel->setSize(H::MENU_W, tall);
            panel->setPosition(H::MENU_X, H::MENU_BOTTOM - tall);
        }

        int count() override { return (int) panelItems.size(); }

        C2DObject *createRow(float w, float h) override {
            panelRows.push_back(makePanelRow(w, h));
            return panelRows.back().bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            const PanelItem &pi = panelItems[(size_t) i];
            std::string name, detail, value;   // value: a setting's current choice, shown at the row's end
            bool checked = false;
            const Settings &s = app.settings().get();
            const auto &list = app.playback().trackList();
            switch (pi.row) {
                case Row::AudioMenu: {
                    const tracks::Track *a = tracks::selected(list, tracks::Kind::Audio);
                    name = tr("options.audio");
                    detail = a ? tracks::label(*a, ordinalOf(*a)) + "  \xC2\xB7  " + tracks::details(*a)
                               : list.empty() ? tr("options.available_later") : "-";
                    break;
                }
                case Row::SubtitleMenu: {
                    const tracks::Track *sub = tracks::selected(list, tracks::Kind::Subtitle);
                    name = tr("options.subtitles");
                    detail = sub ? tracks::label(*sub, ordinalOf(*sub)) : countTracks(tracks::Kind::Subtitle) > 0
                                                                          ? tr("common.off") : tr("options.no_subtitles");
                    break;
                }
                case Row::VideoMenu:
                    name = tr("options.video");
                    detail = geometryText();
                    detail = detail.substr(0, detail.find("  \xC2\xB7  "));     // the shape; the rest is one step away
                    break;
                case Row::SubtitleStyleMenu:
                    name = tr("options.subtitle_style");
                    {
                        const int p = substyle::presetOf(s.subtitleStyle);
                        detail = panelLevel == MENU_SUBTITLES ? "" : tr(p < 0 ? "subtitle.preset.custom" : substyle::presetKey(p));
                    }
                    break;
                case Row::Aspect:
                    name = tr("geometry.aspect");
                    value = screens::aspectName(geometry.aspect);
                    detail = tr("geometry.aspect_desc");
                    break;
                case Row::Crop:
                    name = tr("geometry.crop");
                    value = screens::cropName(geometry.crop);
                    detail = tr("geometry.crop_desc");
                    break;
                case Row::Zoom:
                    name = tr("geometry.zoom");
                    value = screens::zoomName(geometry.zoom);
                    break;
                case Row::PositionX:
                    name = tr("geometry.pos_x");
                    value = screens::positionName(geometry.posX, true);
                    detail = tr("geometry.position_desc");
                    break;
                case Row::PositionY:
                    name = tr("geometry.pos_y");
                    value = screens::positionName(geometry.posY, false);
                    detail = tr("geometry.position_desc");
                    break;
                case Row::ResetGeometry:
                    name = tr("geometry.reset");
                    detail = tr("geometry.reset_desc");
                    break;
                case Row::SubtitlePreset: {
                    const int p = substyle::presetOf(s.subtitleStyle);
                    name = tr("subtitle.preset");
                    value = tr(p < 0 ? "subtitle.preset.custom" : substyle::presetKey(p));
                    break;
                }
                case Row::SubtitleField: {
                    const auto field = (substyle::Field) pi.trackId;
                    name = tr(substyle::fieldKey(field));
                    value = tr(substyle::optionKey(field, s.subtitleStyle[field]));
                    break;
                }
                case Row::SubtitleReset:
                    name = tr("subtitle.reset");
                    break;
                case Row::SubtitleDelayReset:
                    name = tr("subtitle.timing_reset");
                    break;
                case Row::SubtitleNote:
                    name = tr(pi.trackId == 1 ? "subtitle.note.ass" : "subtitle.note.image");
                    break;
                case Row::SubtitleDrive:
                    name = tr("subcheck.load_usb");
                    break;
                case Row::SubtitleDelay:
                    name = tr("subtitle.timing");
                    value = delayText(subtitleDelay);
                    detail = tr("subtitle.timing_desc");
                    break;
                case Row::AudioDialogue:
                    name = tr("settings.dialogue");
                    value = tr(s.dialogueEnhancement ? "common.on" : "common.off");
                    break;
                case Row::AudioNight:
                    name = tr("settings.night");
                    value = tr(s.nightMode ? "common.on" : "common.off");
                    break;
                case Row::AudioDelay:
                    name = tr("settings.audio_delay");
                    value = screens::audioDelayText(audiofx::clampDelay(s.audioDelayMs));
                    break;
                case Row::PlaybackSpeed:
                    name = tr("player.speed");
                    value = speedText(playbackSpeed);
                    detail = playbackSpeed != 1 && edition::has(edition::Feature::PictureRestoration)
                             ? tr(speedProcessingKey()) : "";
                    break;
                case Row::SourceMenu:
                    name = tr("source.stream") + "  " + std::to_string(streamChosen + 1) + " / "
                           + std::to_string(streamOptions.size());
                    detail = streamChosen < streamOptions.size() ? sourceLine(streamChosen) : "";
                    break;
                case Row::TechInfo:
                    name = tr("options.tech_info");
                    detail = tr(info->isVisible() ? "options.shown" : "options.hidden");
                    break;
                case Row::EnhanceMenu: {
                    enhance::Stats e = enhance::Control::get().stats();
                    name = tr("options.enhance");
                    detail = e.bypass ? tr("enhance.compare_on")
                                      : tr(s.pictureRestoration ? "settings.picture" : "enhance.picture.original")
                                        + (s.motionSmoothing == 0 ? "" : "  \xC2\xB7  "
                                           + tr(enhance::smoothKey(enhance::clampSmooth(s.motionSmoothing))));
                    break;
                }
                case Row::EnhancePicture:
                    name = tr("settings.picture");
                    value = tr(enhance::pictureKey(enhance::clampPicture(s.pictureRestoration)));
                    detail = screens::processingInfo();   // what really runs, not only what is set
                    break;
                case Row::EnhanceSmooth:
                    name = tr("enhance.smooth.label");
                    value = tr(enhance::smoothKey(enhance::clampSmooth(s.motionSmoothing)));
                    detail = screens::smoothingInfo(app.playback().info());
                    break;
                case Row::EnhanceCompare:
                    name = tr("enhance.compare");
                    detail = tr(enhance::Control::get().stats().bypass ? "enhance.compare_on" : "enhance.compare_off");
                    break;
                case Row::DisplayDefault: {
                    const display::Geometry d = s.defaultGeometry();
                    bool same = d.aspect == geometry.aspect && d.crop == geometry.crop && d.zoom == geometry.zoom;
                    name = tr("options.display_default");
                    checked = same;   // already the default: the check at the row's end
                    break;
                }
                case Row::AudioTrack:
                case Row::SubtitleTrack: {
                    if (pi.trackId == 0) {
                        name = tr("common.off");
                        checked = tracks::selected(list, tracks::Kind::Subtitle) == nullptr;
                        break;
                    }
                    int ordinal = 0;
                    tracks::Kind kind = pi.row == Row::AudioTrack ? tracks::Kind::Audio : tracks::Kind::Subtitle;
                    for (const auto &t: list) {
                        if (t.kind != kind) {
                            continue;
                        }
                        ordinal++;
                        if (t.id == pi.trackId) {
                            name = tracks::label(t, ordinal);
                            detail = faultyTrack(t) ? tr("subcheck.track_faulty") : tracks::details(t);   // NG25
                            checked = t.selected;
                        }
                    }
                    break;
                }
                default:
                    name = tr("common.back");
                    break;
            }
            // the popover is narrow: the value is in the row's name; help texts are left out
            switch (pi.row) {
                case Row::Aspect:
                case Row::Crop:
                case Row::PositionX:
                case Row::PositionY:
                case Row::ResetGeometry:
                case Row::SubtitleDelay:
                case Row::AudioDelay:
                case Row::EnhancePicture:
                case Row::EnhanceSmooth:
                case Row::DisplayDefault:
                    detail.clear();
                    break;
                default:
                    break;
            }
            if (!value.empty()) {
                detail = value;
            }
            if (locked(pi.row)) {
                detail = tr("ui2.enhance.off_4k");
            }
            for (auto &r: panelRows) {
                if (r.bg == obj) {
                    bindPanelRow(r, pi, name, detail, checked, focused);
                }
            }
        }

        // Options: the main menu; a track button: its own menu (Circle there closes the popover)
        void openPanel(int level) {
            panelOrigin = level;
            panelReturnFocus = hudFocus;
            panelOpen = true;
            showMenu(level);
            panel->setVisibility(Visibility::Visible);
            setOverlay(true);   // the popover stands on the HUD
            refresh(app.now());
        }

        void closePanel() {
            panelOpen = false;
            panelIn->setShown(false);
            setOverlay(true);
            hudFocus = panelReturnFocus;   // back on the button that opened it
            refresh(app.now());
        }

        // Circle / Left in a menu: the menu before, or close the popover in the menu it opened with
        void menuBack() {
            if (panelLevel == panelOrigin) {
                closePanel();
            } else if (panelLevel == MENU_SUBTITLE_STYLE) {
                showMenu(MENU_SUBTITLES, 1 << 20);   // on its row, the last one (NG26: its only way in)
            } else {
                // back on the row that opened the menu (NG26: found by what it is, not by a fixed place)
                const Row from = panelLevel == MENU_AUDIO ? Row::AudioMenu : panelLevel == MENU_SUBTITLES ? Row::SubtitleMenu
                               : panelLevel == MENU_VIDEO ? Row::VideoMenu : Row::EnhanceMenu;
                const std::vector<Row> rows = mainRows();
                const auto at = std::find(rows.begin(), rows.end(), from);
                showMenu(MENU_MAIN, at == rows.end() ? 0 : (int) (at - rows.begin()));
            }
        }

        // NG26: the Options menu: what plays (audio, subtitles, the picture's shape), Premium's processing, the stream
        // (when there are several), the technical information last. The subtitle style is in Subtitles (its last row).
        std::vector<Row> mainRows() const {
            std::vector<Row> rows = {Row::AudioMenu, Row::SubtitleMenu, Row::VideoMenu};
            if (edition::has(edition::Feature::PictureRestoration)) {   // NG25: Premium only
                rows.push_back(Row::EnhanceMenu);
            }
            if (streamOptions.size() > 1) {
                rows.push_back(Row::SourceMenu);
            }
            rows.push_back(Row::PlaybackSpeed);   // §12: films and episodes (Live TV's player has no speed)
            rows.push_back(Row::TechInfo);
            return rows;
        }

        void showMenu(int level, int selectRow = 0) {
            if (panelOpen && panelIn->isShown() && level != panelLevel) {
                panelIn->again();       // another menu stands in it
            }
            panelLevel = level;
            panelItems.clear();
            if (level == MENU_MAIN) {
                panelTitle->setText(tr("options.title"));
                for (Row r: mainRows()) {
                    panelItems.push_back({r, 0});
                }
            } else if (level == MENU_SUBTITLE_STYLE) {
                panelTitle->setText(tr("options.subtitle_style"));
                // NG16-FIX1: the playing subtitle's limits first, then the preset, the ten attributes, Reset
                const tracks::Track *sub = tracks::selected(app.playback().trackList(), tracks::Kind::Subtitle);
                const substyle::Override o = sub ? substyle::overrideFor(sub->codec) : substyle::Override::All;
                if (o != substyle::Override::All) {
                    panelItems.push_back({Row::SubtitleNote, o == substyle::Override::SizeAndPosition ? 1 : 2});
                }
                panelItems.push_back({Row::SubtitlePreset, 0});
                for (int f = 0; f < substyle::FIELDS; f++) {
                    panelItems.push_back({Row::SubtitleField, f});
                }
                panelItems.push_back({Row::SubtitleReset, 0});
            } else if (level == MENU_ENHANCE) {
                panelTitle->setText(tr("options.enhance"));
                for (Row r: {Row::EnhancePicture, Row::EnhanceSmooth, Row::EnhanceCompare}) {
                    panelItems.push_back({r, 0});
                }
            } else if (level == MENU_VIDEO) {
                panelTitle->setText(tr("options.video"));
                for (Row r: {Row::Aspect, Row::Crop, Row::Zoom, Row::PositionX, Row::PositionY, Row::ResetGeometry,
                             Row::DisplayDefault}) {
                    panelItems.push_back({r, 0});
                }
            } else {
                tracks::Kind kind = level == MENU_AUDIO ? tracks::Kind::Audio : tracks::Kind::Subtitle;
                panelTitle->setText(tr(level == MENU_AUDIO ? "options.audio" : "options.subtitles"));
                if (kind == tracks::Kind::Subtitle) {
                    panelItems.push_back({Row::SubtitleTrack, 0});
                }
                int selectedIndex = -1;
                for (const auto &t: app.playback().trackList()) {
                    if (t.kind == kind) {
                        if (t.selected) {
                            selectedIndex = (int) panelItems.size();
                        }
                        panelItems.push_back({kind == tracks::Kind::Audio ? Row::AudioTrack : Row::SubtitleTrack, t.id});
                    }
                }
                if (kind == tracks::Kind::Subtitle) {
                    panelItems.push_back({Row::SubtitleDrive, 0});   // NG25
                }
                if (kind == tracks::Kind::Subtitle && countTracks(tracks::Kind::Subtitle) > 0) {
                    panelItems.push_back({Row::SubtitleDelay, 0});
                    if (subtitleDelay != 0) {
                        panelItems.push_back({Row::SubtitleDelayReset, 0});
                    }
                }
                if (kind == tracks::Kind::Audio) {
                    for (Row r: {Row::AudioDialogue, Row::AudioNight, Row::AudioDelay}) {
                        if (r == Row::AudioDelay || edition::has(r == Row::AudioDialogue
                                                                 ? edition::Feature::DialogueEnhancement
                                                                 : edition::Feature::NightMode)) {   // NG25
                            panelItems.push_back({r, 0});
                        }
                    }
                }
                if (kind == tracks::Kind::Subtitle) {
                    panelItems.push_back({Row::SubtitleStyleMenu, 0});   // "Subtitle style >" (the design's last row)
                }
                if (panelItems.empty()) {
                    panelItems.push_back({Row::BackRow, 0});
                }
                if (selectRow == 0 && selectedIndex >= 0) {
                    selectRow = selectedIndex;
                }
                selectRow = std::min(selectRow, (int) panelItems.size() - 1);
            }
            selectRow = std::max(0, std::min(selectRow, (int) panelItems.size() - 1));
            panelList->setSelected(selectRow);
            panelList->reload();
            layoutPopover();
            if (panelOpen) {
                refresh(app.now());   // the hints: "Back" in a sub-menu, "Close ..." in the first one
            }
        }

        void panelInput(const InputEvent &e) {
            switch (e.button) {
                case PadButton::Up:
                    panelList->moveSelection(-1);
                    return;
                case PadButton::Down:
                    panelList->moveSelection(1);
                    return;
                case PadButton::Circle:
                case PadButton::Options:
                    if (e.repeat) {
                        return;
                    }
                    if (e.button == PadButton::Options) {
                        closePanel();
                    } else {
                        menuBack();   // the menu before, on the row that opened this one; or close
                    }
                    return;
                case PadButton::Left:
                case PadButton::Right:
                case PadButton::Cross: {
                    // the D-pad only navigates (ui/option_input.h): Left = the previous menu, Right = open a menu row;
                    // values change with Cross only (3+ values: the shared picker; On / Off, 2 values: in place)
                    const PanelItem &pi = panelItems[(size_t) panelList->selected()];
                    if (locked(pi.row) && e.button != PadButton::Left) {
                        return;
                    }
                    switch (ui::optionCommand(e, optionKind(pi.row), choiceCount(pi.row))) {
                        case ui::OptionCommand::Back:
                            if (panelLevel != panelOrigin) {
                                menuBack();
                            }
                            return;
                        case ui::OptionCommand::OpenPicker:
                            openPicker(pi.row, pi.trackId);
                            return;
                        case ui::OptionCommand::Toggle:
                        case ui::OptionCommand::Cycle:
                        case ui::OptionCommand::Activate:
                            activate(pi, 1, true);
                            return;
                        default:
                            return;
                    }
                }
                default:
                    return;
            }
        }

        static ui::OptionKind optionKind(Row row) {
            switch (row) {
                case Row::AudioMenu:
                case Row::SubtitleMenu:
                case Row::VideoMenu:
                case Row::SubtitleStyleMenu:
                case Row::EnhanceMenu:
                case Row::SourceMenu:   // always the source sheet (as a two-value choice it did nothing)
                    return ui::OptionKind::Menu;
                case Row::Aspect:
                case Row::Crop:
                case Row::Zoom:
                case Row::PositionX:
                case Row::PositionY:
                case Row::SubtitlePreset:
                case Row::SubtitleField:
                case Row::SubtitleDelay:
                case Row::PlaybackSpeed:
                case Row::AudioDelay:
                case Row::EnhancePicture:
                case Row::EnhanceSmooth:
                    return ui::OptionKind::Choice;
                case Row::TechInfo:
                case Row::EnhanceCompare:
                case Row::AudioDialogue:
                case Row::AudioNight:
                    return ui::OptionKind::Toggle;
                default:
                    return ui::OptionKind::Action;   // tracks, Reset, Set as default, Back
            }
        }

        int choiceCount(Row row) const {
            switch (row) {
                case Row::Aspect:
                    return display::ASPECT_COUNT;
                case Row::Crop:
                    return display::CROP_COUNT;
                case Row::Zoom:
                    return (int) display::zoomSteps().size();
                case Row::PositionX:
                case Row::PositionY:
                    return 2 * display::POSITION_STEPS + 1;
                case Row::SubtitlePreset:
                    return substyle::PRESETS;
                case Row::SubtitleField:
                    return 3;   // every attribute has 3+ values: the picker (its own count comes from substyle)
                case Row::EnhancePicture:
                    return enhance::PICTURES;
                case Row::EnhanceSmooth:
                    return enhance::SMOOTHS;
                case Row::SubtitleDelay:
                    return 3;   // the timing adjuster (opened like a picker)
                case Row::PlaybackSpeed:
                    return SPEED_COUNT;
                case Row::AudioDelay:
                    return (int) audiofx::delayChoices().size();
                default:
                    return 0;
            }
        }

        // rows with 3+ values open the shared choice picker over the darkened, still playing video; false: not one
        bool openPicker(Row row, int arg = 0) {
            std::vector<std::string> names;
            int current = 0;
            std::string title;
            switch (row) {
                case Row::Aspect:
                    title = tr("geometry.aspect");
                    for (int i = 0; i < display::ASPECT_COUNT; i++) {
                        names.push_back(screens::aspectName((display::Aspect) i));
                    }
                    current = (int) geometry.aspect;
                    break;
                case Row::Crop:
                    title = tr("geometry.crop");
                    for (int i = 0; i < display::CROP_COUNT; i++) {
                        names.push_back(screens::cropName((display::Crop) i));
                    }
                    current = (int) geometry.crop;
                    break;
                case Row::Zoom: {
                    title = tr("geometry.zoom");
                    const auto &steps = display::zoomSteps();
                    current = -1;
                    for (size_t i = 0; i < steps.size(); i++) {
                        names.push_back(screens::zoomName(steps[i]));
                        if (steps[i] == geometry.zoom) {
                            current = (int) i;
                        }
                    }
                    break;
                }
                case Row::PositionX:
                case Row::PositionY: {
                    const bool horizontal = row == Row::PositionX;
                    title = tr(horizontal ? "geometry.pos_x" : "geometry.pos_y");
                    for (int p = -display::POSITION_STEPS; p <= display::POSITION_STEPS; p++) {
                        names.push_back(screens::positionName(p, horizontal));
                    }
                    current = (horizontal ? geometry.posX : geometry.posY) + display::POSITION_STEPS;
                    break;
                }
                case Row::SubtitlePreset:
                    title = tr("subtitle.preset");
                    for (int p = 0; p < substyle::PRESETS; p++) {
                        names.push_back(tr(substyle::presetKey(p)));
                    }
                    current = substyle::presetOf(app.settings().get().subtitleStyle);   // -1: Custom, none checked
                    break;
                case Row::SubtitleField: {
                    const auto field = (substyle::Field) arg;
                    title = tr(substyle::fieldKey(field));
                    for (int v = 0; v < substyle::count(field); v++) {
                        names.push_back(tr(substyle::optionKey(field, v)));
                    }
                    current = substyle::clamp(app.settings().get().subtitleStyle)[field];
                    break;
                }
                case Row::EnhancePicture:
                    title = tr("settings.picture");
                    for (int i = 0; i < enhance::PICTURES; i++) {
                        names.push_back(tr(enhance::pictureKey((enhance::Picture) i)));
                    }
                    current = app.settings().get().pictureRestoration;
                    break;
                case Row::EnhanceSmooth:
                    title = tr("settings.smooth");
                    for (int i = 0; i < enhance::SMOOTHS; i++) {
                        names.push_back(tr(enhance::smoothKey((enhance::Smooth) i)));
                    }
                    current = app.settings().get().motionSmoothing;
                    break;
                case Row::SourceMenu: {
                    StremioService::StreamsUpdate u;
                    u.options = streamOptions;
                    u.done = streamsDone;   // NATIVE6: "Looking for sources…" only while add-ons still answer
                    std::string playing = streamChosen < streamOptions.size() ? optionKey(streamOptions[streamChosen]) : "-";
                    std::weak_ptr<bool> w = sheetToken;
                    screens::showSourceSheet(app, item().title.empty() ? item().seriesName : item().title, item().id, u,
                                             tracker.duration(),
                                             [this, w](const std::string &, const std::string &url) {
                        if (!w.lock()) {
                            return;
                        }
                        closePanel();
                        for (size_t i = 0; i < streamOptions.size(); i++) {
                            if (streamOptions[i].url == url) {
                                switchStream(i);
                                return;
                            }
                        }
                    }, playing, sheetFeed);
                    return true;
                }
                case Row::SubtitleDelay: {
                    std::weak_ptr<bool> w = sheetToken;
                    const int row = panelList->selected();
                    app.push(screens::makeTimingAdjuster(app, tr("subtitle.timing"), subtitleDelay, delayText,
                                                         [this, w, row](double seconds) {
                        if (w.lock()) {
                            setSubtitleTiming(seconds);
                            showMenu(MENU_SUBTITLES, row);   // the value, and the reset row appears / goes
                        }
                    }));
                    return true;
                }
                case Row::PlaybackSpeed:
                    title = tr("player.speed");
                    for (int i = 0; i < SPEED_COUNT; i++) {
                        names.push_back(speedText(SPEEDS[i]));
                    }
                    current = playersteps::speedIndex(playbackSpeed);
                    break;
                case Row::AudioDelay: {
                    title = tr("settings.audio_delay");
                    const std::vector<int> &c = audiofx::delayChoices();
                    const int v = audiofx::clampDelay(app.settings().get().audioDelayMs);
                    for (size_t i = 0; i < c.size(); i++) {
                        names.push_back(screens::audioDelayText(c[i]));
                        if (c[i] == v) {
                            current = (int) i;
                        }
                    }
                    break;
                }
                default:
                    return false;
            }
            app.push(screens::makeChoicePicker(app, title, names, current, whileAlive([this, row, arg](int c) {
                if (c >= 0 && panelOpen) {
                    applyPicked(row, c, arg);
                }
            })));
            return true;
        }

        // a value chosen in the picker: applied at once like a Left / Right step (no reload)
        void applyPicked(Row row, int c, int arg = 0) {
            Settings &s = app.settings().get();
            switch (row) {
                case Row::Aspect:
                    geometry.aspect = (display::Aspect) std::min(std::max(c, 0), display::ASPECT_COUNT - 1);
                    applyGeometry();
                    break;
                case Row::Crop:
                    geometry.crop = (display::Crop) std::min(std::max(c, 0), display::CROP_COUNT - 1);
                    applyGeometry();
                    break;
                case Row::Zoom: {
                    const auto &steps = display::zoomSteps();
                    geometry.zoom = steps[(size_t) std::min(std::max(c, 0), (int) steps.size() - 1)];
                    applyGeometry();
                    break;
                }
                case Row::PositionX:
                case Row::PositionY: {
                    int p = std::min(std::max(c - display::POSITION_STEPS, -display::POSITION_STEPS), display::POSITION_STEPS);
                    (row == Row::PositionX ? geometry.posX : geometry.posY) = p;
                    applyGeometry();
                    break;
                }
                case Row::EnhancePicture:
                case Row::EnhanceSmooth: {
                    (row == Row::EnhancePicture ? s.pictureRestoration : s.motionSmoothing) = c;
                    s.pictureRestoration = (int) enhance::clampPicture(s.pictureRestoration);
                    s.motionSmoothing = (int) enhance::clampSmooth(s.motionSmoothing);
                    std::string err;
                    if (!app.settings().save(&err)) {
                        LOG_E("settings", "save failed: %s", err.c_str());
                    }
                    enhance::Control::get().setBypass(false);   // a new choice is meant to be seen
                    app.applyEnhancement();
                    break;
                }
                case Row::PlaybackSpeed:
                    playbackSpeed = SPEEDS[std::min(std::max(c, 0), SPEED_COUNT - 1)];
                    applySpeed();
                    break;
                case Row::AudioDelay: {
                    const std::vector<int> &steps = audiofx::delayChoices();
                    s.audioDelayMs = steps[(size_t) std::min(std::max(c, 0), (int) steps.size() - 1)];
                    std::string err;
                    if (!app.settings().save(&err)) {
                        LOG_E("settings", "save failed: %s", err.c_str());
                    }
                    app.applyAudio();
                    break;
                }
                case Row::SubtitlePreset:
                case Row::SubtitleField:
                    if (row == Row::SubtitlePreset) {
                        s.subtitleStyle = substyle::preset(c);
                    } else {
                        s.subtitleStyle[(substyle::Field) arg] = c;
                    }
                    applySubtitleStyle();
                    break;
                default:
                    return;
            }
            panelList->reload();
            refresh(app.now());
        }

        // delta: -1 Left, 1 Right / Cross. cross: Cross cycles (wraps) where Left / Right stop at the ends
        void activate(const PanelItem &pi, int delta, bool cross) {
            Settings &s = app.settings().get();
            Playback &pb = app.playback();
            bool appearance = false;
            switch (pi.row) {
                case Row::SourceMenu:
                    openPicker(Row::SourceMenu);
                    return;
                case Row::AudioMenu:
                    if (delta > 0) {
                        showMenu(MENU_AUDIO);
                    }
                    return;
                case Row::SubtitleMenu:
                    if (delta > 0) {
                        showMenu(MENU_SUBTITLES);
                    }
                    return;
                case Row::VideoMenu:
                    if (delta > 0) {
                        showMenu(MENU_VIDEO);
                    }
                    return;
                case Row::SubtitleStyleMenu:
                    if (delta > 0) {
                        showMenu(MENU_SUBTITLE_STYLE);
                    }
                    return;
                case Row::EnhanceMenu:
                    if (delta > 0) {
                        showMenu(MENU_ENHANCE);
                    }
                    return;
                case Row::EnhanceCompare: {
                    bool original = !enhance::Control::get().stats().bypass;
                    enhance::Control::get().setBypass(original);
                    app.toast(tr(original ? "enhance.compare_on" : "enhance.compare_off"));
                    break;
                }
                // geometry: applied at once, without a reload (position, pause state and tracks stay)
                case Row::Aspect:
                    geometry.aspect = display::stepAspect(geometry.aspect, delta);
                    applyGeometry();
                    break;
                case Row::Crop:
                    geometry.crop = display::stepCrop(geometry.crop, delta);
                    applyGeometry();
                    break;
                case Row::Zoom: {
                    const auto &steps = display::zoomSteps();
                    geometry.zoom = cross && geometry.zoom == steps.back() ? steps.front()
                                                                           : display::stepZoom(geometry.zoom, delta);
                    applyGeometry();
                    break;
                }
                case Row::PositionX:
                case Row::PositionY: {
                    int &p = pi.row == Row::PositionX ? geometry.posX : geometry.posY;
                    p = cross && p == display::POSITION_STEPS ? -display::POSITION_STEPS
                                                              : display::stepPosition(p, delta);
                    applyGeometry();
                    break;
                }
                case Row::ResetGeometry:
                    if (delta < 0) {
                        return;
                    }
                    geometry = display::defaults();
                    applyGeometry();
                    app.toast(tr("geometry.reset_done"));
                    break;
                case Row::DisplayDefault:
                    if (delta < 0) {
                        return;
                    }
                    s.videoAspect = geometry.aspect;
                    s.videoCrop = geometry.crop;
                    s.zoomPercent = geometry.zoom;
                    {
                        std::string err;
                        if (!app.settings().save(&err)) {
                            LOG_E("settings", "save failed: %s", err.c_str());
                        }
                    }
                    app.toast(tr("options.display_saved"), ToastKind::Success);
                    break;
                case Row::SubtitlePreset:   // (Cross opens the picker: a step only from other paths)
                    s.subtitleStyle = substyle::preset((substyle::presetOf(s.subtitleStyle) + 1) % substyle::PRESETS);
                    appearance = true;
                    break;
                case Row::SubtitleField: {
                    const auto field = (substyle::Field) pi.trackId;
                    s.subtitleStyle[field] = (s.subtitleStyle[field] + 1) % substyle::count(field);
                    appearance = true;
                    break;
                }
                case Row::SubtitleDelayReset:
                    if (delta < 0) {
                        return;
                    }
                    setSubtitleTiming(0);
                    showMenu(MENU_SUBTITLES, panelList->selected() - 1);   // the row goes: back on Timing
                    return;
                case Row::SubtitleReset:
                    if (delta < 0) {
                        return;
                    }
                    s.subtitleStyle = substyle::defaults();
                    appearance = true;
                    app.toast(tr("subtitle.reset_done"));
                    break;
                case Row::SubtitleNote:
                    return;
                case Row::SubtitleDrive:
                    if (delta >= 0) {
                        listDriveSubtitles();
                    }
                    return;
                case Row::TechInfo:
                    info->setVisibility(info->isVisible() ? Visibility::Hidden : Visibility::Visible);
                    break;
                case Row::AudioDialogue:
                case Row::AudioNight: {
                    Settings &set = app.settings().get();
                    bool &flag = pi.row == Row::AudioDialogue ? set.dialogueEnhancement : set.nightMode;
                    flag = !flag;
                    std::string err;
                    if (!app.settings().save(&err)) {
                        LOG_E("settings", "save failed: %s", err.c_str());
                    }
                    app.applyAudio();
                    break;
                }
                case Row::AudioTrack:
                    if (delta < 0) {
                        return;
                    }
                    manualAudio = pi.trackId;
                    for (const auto &t: pb.trackList()) {
                        if (t.kind == tracks::Kind::Audio && t.id == pi.trackId) {
                            manualAudioLang = tracks::effectiveLanguage(t);
                        }
                    }
                    if (reopenForTrack(tracks::Kind::Audio, pi.trackId)) {
                        return;
                    }
                    pb.selectAudio(pi.trackId);
                    break;
                case Row::SubtitleTrack:
                    if (delta < 0) {
                        return;
                    }
                    manualSub = pi.trackId;
                    manualSubLang = "off";
                    for (const auto &t: pb.trackList()) {
                        if (t.kind == tracks::Kind::Subtitle && t.id == pi.trackId) {
                            manualSubLang = tracks::effectiveLanguage(t);
                        }
                    }
                    if (reopenForTrack(tracks::Kind::Subtitle, pi.trackId)) {
                        return;
                    }
                    pb.selectSubtitle(pi.trackId);
                    break;
                default:
                    menuBack();   // the Back row of an empty menu
                    return;
            }
            if (appearance) {
                applySubtitleStyle();
                return;
            }
            panelList->reload();
            refresh(app.now());
        }

        // NG16-FIX1: the subtitle style, kept and applied at once (mpv properties: no reload)
        void applySubtitleStyle() {
            Settings &s = app.settings().get();
            s.subtitleStyle = substyle::clamp(s.subtitleStyle);
            app.playback().applyOptions(substyle::mpvOptions(s.subtitleStyle));
            subtitleLift = 0;
            liftSubtitles();
            std::string err;
            if (!app.settings().save(&err)) {
                LOG_E("settings", "save failed: %s", err.c_str());
            }
            panelList->reload();
            refresh(app.now());
        }

        // the video geometry of this playback (mpv properties at runtime: no reload, no seek, tracks untouched)
        void applyGeometry() {
            LOG_I("player", "geometry: aspect %s, crop %s, zoom %d%%, position %d/%d", display::aspectKey(geometry.aspect),
                  display::cropKey(geometry.crop), geometry.zoom, geometry.posX, geometry.posY);
            app.playback().applyOptions(display::mpvOptions(geometry, (int) theme::SCREEN_W, (int) theme::SCREEN_H));
        }

        // "Auto / Source  ·  None  ·  100%" (+ the position when it is not centred)
        std::string geometryText() const {
            std::string text = screens::geometrySummary(geometry);
            if (geometry.posX != 0) {
                text += "  \xC2\xB7  " + screens::positionName(geometry.posX, true);
            }
            if (geometry.posY != 0) {
                text += "  \xC2\xB7  " + screens::positionName(geometry.posY, false);
            }
            return text;
        }

        struct PanelRow {
            ui::RowFrame *bg;
            ui::Pictogram *check;
            ui::Label *name;
            ui::Label *detail;
            ui::Pictogram *chevron;
            ui::Label *under = nullptr;      // a second line under the name
        };

        struct HudControl {
            RectangleShape *box = nullptr;
            ui::Pictogram *icon = nullptr;
            ui::Label *label = nullptr;   // the track buttons' names
        };

        static const int HUD_CONTROLS = 6;   // back 10 s, play / pause, forward 10 s, Audio, Subtitles, Video
        HudControl controls[HUD_CONTROLS];
        ui::Pictogram *pauseIcon = nullptr;
        ui::Label *durationLabel = nullptr;
        int hudFocus = -1;            // -1: the timeline (Left / Right seek); else the focused HUD button
        int panelOrigin = 0;          // the menu the popover opened with
        int panelReturnFocus = -1;

        std::vector<VodItem> queue;
        int index;
        bool resumeOnStart;
        std::function<void(const std::string &)> onExit;
        PlaybackProgress tracker;   // every record of the item and the series' progression (app/playback_progress.h)
        StabilityPreset preset = StabilityPreset::Balanced;
        stability::Recovery recovery;
        bool pendingSeek = false;
        double seekTarget = 0;
        double seekCommitAt = 0;
        std::string stremioItem;   // reportStremio: the item it reported last, and whether its playback ended
        bool stremioEnded = false;
        bool finished = false;
        sysui::FilmPause systemPause;   // paused by V7 for the system's interface (onSystemUi)
        std::string playSessionId;   // media servers: this playback's id in the progress reports ("" = none open)
        autonext::Countdown countdown;
        double nextShownAt = 0;                 // the card's slide-in start
        ui2::Tile *nextArt = nullptr, *nextCover = nullptr;   // the card's picture (wide; upright), from nextPictures (best first)
        bool nextUpright = false;               // the picture being asked for is a cover
        std::vector<std::string> nextPictures;
        size_t nextPicture = 0;
        bool nextPictureWanted = false;
        int nextIdx = -1;                  // queue index of the next episode (-1: none / not an episode)
        static constexpr double CATALOG_RESERVE = 20, CATALOG_LATEST = 60, CATALOG_NEAR_END = 240;   // s
        double catalogSince = -1;          // the episode plays since
        bool catalogWanted = false;        // waiting for the series' catalog to complete the queue
        unsigned vodGen = 0;
        std::string catalogRequested;      // asked once per series while the player is open
        CancelToken linkToken;             // Stalker: the create_link request of the current open
        double awaitingInfoStart = -1;     // Stalker: open() waits for the episode list (resume position)
        unsigned awaitingInfoGen = 0;
        std::string awaitingInfoFor;
        int nextShownSeconds = -1;
        RectangleShape *nextPanel = nullptr;
        ui::Label *nextText = nullptr;
        ui::Label *nextCount = nullptr;
        RectangleShape *nextFill = nullptr;
        RectangleShape *nextTrack = nullptr;
        bool endApproachLogged = false;    // the "end approach" diagnostics line, once per episode
        bool overlayVisible = true;
        double lastActivity = 0;
        bool wasPlaying = false;
        double lastRefresh = 0;
        bool subtitleWarningShown = false;
        bool dolbyWarningShown = false;   // NATIVE5
        bool languagesRecorded = false;
        // track choices made in the Options panel (this playback); languages carry over to the next episode
        int manualAudio = -1;
        int manualSub = -2;
        std::string manualAudioLang;
        std::string manualSubLang;
        // external subtitles of the playing file (player/external_subtitles.h)
        int subtitleGen = 0;                                  // every open / cancel: late results are dropped
        std::vector<CancelToken> subtitleJobs;
        std::vector<sources::SubtitleLink> streamSubtitles;   // offered with the resolved stream (Stremio)
        stremio::VideoInfo streamVideo;                        // the resolved stream's file (Stremio behaviorHints)
        std::shared_ptr<std::atomic<bool>> torrentHashStop;     // NG27: ends the torrent hash job's reads
        double torrentHashAt = -1;                             // NG27: when it started (-1 = none)
        std::vector<sources::StreamOption> streamOptions;      // a Stremio title's playable streams (all add-ons)
        std::vector<size_t> streamOrder;                       // their automatic order (stream_choice::order)
        std::vector<StremioService::AddonState> addonStates;   // the add-ons asked for this title
        size_t streamChosen = 0;
        std::string pickedStream;                              // its key when picked by hand (this item)
        std::string currentKey;                                // the stream this open plays (a reconnect keeps it)
        std::shared_ptr<bool> sheetToken = std::make_shared<bool>(true);   // the source sheet's callback is dropped with it
        // NATIVE6: the item's streams as add-ons answer, for an open source sheet (a new one for every item's request)
        std::shared_ptr<screens::SourceFeed> sheetFeed = std::make_shared<screens::SourceFeed>();
        streamchoice::Relinks relinks;                         // fresh links asked for while this item played
        CancelToken checkToken;                                // the HLS playlist read before an open
        double startedAt = -1;                                 // when the stream open now showed its first picture
        int stalls = 0;                                        // times it waited for data since then
        bool wasStalled = false;
        double lastSeekAt = -100;
        std::set<std::string> triedKeys;                       // the same streams by what they say (links change)
        std::set<std::string> triedUrls;                       // streams opened for this item (automatic fallbacks)
        int fallbacks = 0;                                     // 1.1.0: source sheets opened again for this item
        bool choosing = false;                                 // 1.1.0: the source sheet is open to start the item
        // 1.1.0: how long the stream remembered for the title is waited for after the first stream arrived, while its
        // add-on has not answered (then the source sheet opens; the add-ons' own time limit is 15 s)
        static constexpr double WANTED_WAIT = 6.0;
        static constexpr double CHOSEN_WAIT = 13.0;            // below every preset's time limit for an open (15 s)
        bool addonStarted = false;                             // a stream of this open was started
        bool pendingStart = false;                             // waiting for the grace period
        bool streamsDone = false;                              // every add-on answered
        double firstOptionAt = -1;                             // when the first playable stream arrived
        double addonStartPos = 0;                              // where this open starts
        std::string addonContainer;
        bool verifyPending = false;                            // measure the stream once its picture shows
        bool clipCheckPending = false;                         // NG21: is it an add-on's status clip? (its duration)
        double clipCheckSince = -1;
        bool statusClipPlaying = false;                        // NG21: the stream playing is an add-on's status clip
        double subtitleDelay = 0;                             // Options > Subtitles > Timing, this item only
        double playbackSpeed = 1;                             // Options > Playback speed (§12), this item only

        // §11.2: this item's subtitle timing (mpv sub-delay; + later, - earlier), kept for the item while V7 runs
        void setSubtitleTiming(double seconds) {
            subtitleDelay = seconds;
            app.playback().setSubtitleDelay(subtitleDelay);
            if (subtitleDelay == 0) {
                itemTimings().erase(item().id);
            } else {
                itemTimings()[item().id] = subtitleDelay;
            }
            LOG_I("player", "subtitle timing %+.2f s", subtitleDelay);
        }

        // §12: mpv's speed (the pitch kept by mpv's scaletempo after V7's chain: build/v7-next-work/evidence/
        // speed-pitch, 440 Hz at 0.5x to 2x on the console's mpv). The picture processing follows the speed in screen
        // time and keeps what stays within its 1x load (enhance::restoreAtSpeed / smoothAtSpeed, pipeline.h)
        void applySpeed() {
            const int res = app.playback().setSpeed(playbackSpeed);
            enhance::Control::get().setSpeed(playbackSpeed);
            LOG_I("player", "playback speed %.2fx: %d; picture processing %s", playbackSpeed, res,
                  playbackSpeed != 1 ? "follows the speed" : "as set");
        }

        // the speed row's note (Premium): what the processing keeps at this speed for this video's picture rate
        const char *speedProcessingKey() const {
            const double fps = enhance::Control::get().stats().sourceFps;
            const bool smooth = enhance::smoothAtSpeed(fps, playbackSpeed);
            const bool restore = enhance::restoreAtSpeed(fps, playbackSpeed);
            return smooth && restore ? "player.speed_processing_kept"
                                     : restore ? "player.speed_smoothing_paused" : "player.speed_processing";
        }
        // NG25 (player/subtitle_check.h): what an earlier check found in this item's file
        subcheck::Record subRecord;
        bool subRecordKnown = false;
        std::string hiddenFaultyLang;                          // the wanted language's track is faulty (this open)
        bool faultyNoticeShown = false;                        // said once per item
        bool itemOpened = false;                               // an item was started (a check of it is due at the next)
        std::vector<subfiles::DriveFile> driveFiles;           // NG25: "Load from USB": the files listed
        CancelToken driveToken;
        bool pickDriveTrack = false;                           // the next USB file added is selected
        static constexpr size_t MAX_DRIVE_SUBTITLES = 200;
        display::Geometry geometry;   // this playback's (starts as the Settings defaults, centred)
        std::string previousProfile;   // library profile before a download of another profile was played

        VideoTexture *video;
        RectangleShape *top;
        RectangleShape *bottom;
        RectangleShape *barTrack;
        std::vector<RectangleShape *> barBuffered;   // §8.3: the buffered ranges (children of barTrack)
        RectangleShape *barFill;
        RectangleShape *centre;
        RectangleShape *endPanel;
        RectangleShape *info;
        RectangleShape *panel;
        ui::Label *title;
        ui::Label *clock;
        ui::Label *timeLabel;
        ui::Label *chips;
        // NG27: the torrent playing or preparing (closed on another source / item and on leaving)
        std::shared_ptr<torrent::Stream> torrentStream;
        bool torrentWaiting = false;      // prepared by the engine, mpv not opened yet
        bool torrentAsking = false;       // the peer-to-peer notice is open
        bool torrentsDeclined = false;    // the viewer said no to it: torrents are passed over in this player
        int torrentConsentGen = 0;
        unsigned itemGen = 0;   // NG28: bumps with every item started (startItem)
        double torrentOpenedAt = 0;      // NG28: when the torrent stream started preparing
        double torrentSlowSince = -1;    // NG28: since when its start looks too slow (-1: not)
        double torrentStart = 0;
        std::string torrentContainer;
        bool torrentPrefetched = false, torrentRated = false;
        int64_t torrentLastDone = -1;
        double torrentProgressAt = 0;
        int torrentPhase = -1;
        ui::Label *centreTitle;
        ui::Label *centreText;
        ui::HintBar *centreHints;
        ui::Label *endTitle;
        ui::Label *endText;
        ui::HintBar *endHints;
        screens::InfoPanel infoPanel;
        ui::Label *panelTitle;
        ui::HintBar *hints;
        ui::ListView *panelList;
        std::vector<PanelItem> panelItems;
        std::vector<PanelRow> panelRows;
        int panelLevel = 0;
        bool panelOpen = false;
    };
}

namespace screens {
    Screen *makeVodPlayer(App &app, const std::vector<VodItem> &queue, int index, bool resume,
                          std::function<void(const std::string &)> onExit) {
        if (queue.empty()) {
            return makeSection(app, tr("player.title"), tr("player.nothing"));
        }
        int i = std::min(std::max(index, 0), (int) queue.size() - 1);
        return new VodPlayerScreen(app, queue, i, resume, std::move(onExit));
    }
}
