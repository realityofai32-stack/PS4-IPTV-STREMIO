#include <SDL2/SDL.h>

#include <chrono>
#include <thread>

#include "app.h"
#include "favorite_titles.h"
#include "../ui2/living.h"
#include "../ui2/measure.h"
#include "../ui2/motion.h"
#include "../ui2/parts.h"
#include "../ui2/side_menu.h"
#include "../ui2/flight.h"
#include "../ui2/smooth.h"
#include "../ui2/pictures_ahead.h"
#include "../ui2/ui2.h"
#if V7_NATIVE
#include "../native/screen.h"
#endif
#if V7_SMART_AUDIO
#include "../player/smart_audio.h"
#endif
#include "edition.h"
#include "home_nav.h"
#include "shutdown_screens.h"
#include "build_info.h"
#include "screens.h"
#include "../screens/common.h"
#include "user_groups.h"
#include "../i18n/i18n.h"
#include "../iptv/m3u.h"
#include "../iptv/xtream.h"
#include "../media/user_playlists.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../ui/components.h"
#include "../platform/fs.h"
#include "../platform/input_actions.h"
#include "../platform/log.h"
#include "../platform/termination.h"
#include "../platform/startup_state.h"
#include "../platform/system_info.h"
#include "../player/hwdec/broker.h"
#include "../player/tp_output.h"
#include "../player/hwdec/crash_steps.h"
#include "../player/loop_watch.h"
#include "../player/hwdec/depth.h"
#include "../player/gpu/console_check.h"
#ifdef PS4IPTV_HWDEC_VALIDATED
#include "../player/hwdec/validated/runtime.h"
#endif
#include "../player/subtitle_font.h"
#include "../player/subtitle_font_cache.h"
#include "torrent_download.h"
#include "../torrent/engine.h"
#include "../torrent/magnet.h"
#include "../torrent/mpv_bridge.h"
#include "../ui/text.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

namespace {
    // NG27: Settings' torrent rows as the engine's configuration (<data>/torrents/)
    torrent::EngineConfig torrentConfig(const Settings &s) {
        torrent::EngineConfig c;
        c.root = APP_DATA_DIR "torrents/";   // i18n-exempt: a folder
        c.cacheLimitBytes = (int64_t) s.torrentCacheGiB << 30;
        c.uploadLimitKiB = s.torrentUploadKiB;
        c.dht = s.torrentDht;
        c.keepSharing = s.torrentKeepSharing;
        c.userAgent = http::userAgent();
        return c;
    }
}

using namespace c2d;

namespace {
    const double KEEPALIVE_REDRAW = 1.0;   // idle screens are redrawn at most once per second
    const double IDLE_SLEEP_MS = 8;
    const double CLOCK_CHECK_AT = 10.0;    // seconds after startup: one clock comparison in the log
    const int SPLASH_LAYER = 100;          // the loading screen stays above the screens and the toast
    const double SPLASH_FADE = 0.3;        // s: the loading screen's fade over the first screen
    const double GPU_AUTO_CHECK_AFTER = 4.0;   // NATIVE6: s after the start: this console's automatic check (if any)
}

Session::Session() {
    static unsigned next = 0;
    serial = ++next;
}

Screen::Screen(App &a, bool isModal) : RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H)),
                                       app(a), modal(isModal) {
    setFillColor(isModal ? theme::scrim() : theme::none());
}

Screen::~Screen() {
    *alive = false;
}

void Screen::redraw() {
    app.requestRedraw();
}

void Screen::arrive(float dx, float dy, double seconds, bool still) {
    entrance.begin(dx, dy, seconds);
    stillFrame = still;
    app.requestRedraw();
}

void Screen::onDraw(Transform &transform, bool draw) {
    if (!draw || !entrance.running()) {
        RectangleShape::onDraw(transform, draw);
        return;
    }
    entrance.step(app.now());
    ui2::Layer l = entrance.layer();
    l.still = stillFrame;
    const ui2::LayerScope scope(l);
    RectangleShape::onDraw(transform, draw);
}

////////////////////////////////////////////////////////////////////////////////////////////////////

static std::string enhanceMarker() {
    return fs::join(APP_DATA_DIR, "video_processing.txt");   // i18n-exempt: a file name
}

static std::string gpuMarker() {
    return fs::join(APP_DATA_DIR, "gpu_drawing.txt");   // i18n-exempt: a file name
}

// 1.0.1: this console's check of the graphics processor (player/gpu/gpu_gate.h): its result, and its marker while it
// runs (the record of a check during which the app ended)
std::string App::gpuCheckFile() {
    return fs::join(APP_DATA_DIR, "gpu_check.txt");   // i18n-exempt: a file name
}

std::string App::gpuCheckMarker() {
    return fs::join(APP_DATA_DIR, "gpu_check_running.txt");   // i18n-exempt: a file name
}

// Motion smoothing on the graphics processor. One for the whole run and never destroyed: the processing's threads may
// still use it while the app ends.
static gpu::Painter *gpuPainter() {
    static gpu::Painter *painter = [] {
        gpu::Painter *p = gpu::systemDevice() ? new gpu::Painter(*gpu::systemDevice()) : nullptr;
        if (p != nullptr) {   // NG11: frames the GPU uses where they are (enabled while the drawing is open)
            p->setFramePool(&gpu::FramePool::shared());
            gpu::useFramePoolForPictures();
            // NG13-FIX1: the decoder's log says what held direct memory when it found too little
            hwdec::memoryNote = [] { return gpu::FramePool::shared().memoryNote(gpu::systemDevice()); };
        }
        return p;
    }();
    return painter;
}

std::string App::depthFile() {
    return fs::join(APP_DATA_DIR, "decoder_depth.txt");   // i18n-exempt: a file name
}

App::App() : C2DRenderer({theme::SCREEN_W, theme::SCREEN_H}),
             profileStore(APP_DATA_DIR), smbStore(APP_DATA_DIR), settingsStore(APP_DATA_DIR), xtreamService(jobSystem),
             stalkerService(jobSystem, APP_DATA_DIR), xmltvService(jobSystem, APP_DATA_DIR),
             mediaService(jobSystem, APP_VERSION), stremioService(jobSystem),
             sourceService(xtreamService, stalkerService, xmltvService, mediaService, stremioService),
             m3uService(jobSystem),
             vodLibrary(sourceService, APP_DATA_DIR),
             libraryStore(APP_DATA_DIR), imageLoader(jobSystem, APP_DATA_DIR "cache/images") {
    startup::Tracker &st = startup::tracker();
#if V7_NATIVE
    LOG_I("app", "renderer: %s", available ? "OK (V7's own: graphics processor + video output, no OpenGL)" : "FAILED");
#else
    LOG_I("app", "renderer: %s", available ? "OK (SDL2 + OpenGL ES 2 / Piglet)" : "FAILED");
#endif
    if (!available) {
        // without a GL context every texture, shader and mpv render context would call into nothing: stop here,
        // tell the user through the system (it needs no renderer) and leave the details in the log
        st.stage(startup::RENDERER_FAILED);
        failed = true;
        running = false;
#if V7_NATIVE
        LOG_E("app", "the video output could not start (graphics driver / video output, see the 'native' lines above)");
#else
        LOG_E("app", "the video output could not start (SDL / OpenGL ES, see the sdl lines above): %s",
              SDL_GetError());
#endif
        // i18n-exempt-begin: the language setting is not loaded yet; the system notification is English
        sysinfo::notify("V7 Player could not start its video output. Details: " APP_DATA_DIR "logs/log.txt");
        // i18n-exempt-end
        return;
    }
    romfsPath = getIo()->getRomFsPath();
    getInput()->setRepeatDelay(0);  // repeat/acceleration is handled by InputManager

    // the settings first: the loading screen is drawn with the accent saved in them (V7 Blue when none is)
    st.stage(startup::STORAGE);
    std::string warning;
    std::string err;
    if (!fs::ensureDir(APP_DATA_DIR, &err)) {
        LOG_E("storage", "%s", err.c_str());
    }
    profileStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    warning.clear();
    // NG27-FIX1: builds before kept one source per Stremio add-on: they become the one Stremio source
    stremioAccount.migrate(profileStore);
    settingsStore.setBuild(BUILD_CHECKPOINT_ID);   // NG15: crash guards hold for this build only
    settingsStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    // the UI language is Settings > Language (English unless the user chose otherwise), before any screen exists
    i18n::setLanguage(i18n::fromCode(settingsStore.get().language));
    LOG_I("app", "UI language: %s", i18n::code(i18n::language()));
    applyTheme(false);    // before any screen exists: every shape is built with the saved theme
    {
        std::string shareWarning;
        smbStore.load(&shareWarning);
        if (!shareWarning.empty()) {
            LOG_W("storage", "%s", shareWarning.c_str());
        }
        LOG_I("storage", "%d network share(s) saved", (int) smbStore.servers().size());
    }
    LOG_I("storage", "%d profile(s), active '%s'", (int) profileStore.profiles().size(),
          profileStore.activeId().c_str());

    // the loading screen, until the first screen exists (ui/splash.h): above everything, no input, no text
    splash = new ui::Splash(theme::accentPreset());
    add(splash);
    ui2::load(APP_DATA_DIR);
    picturesAhead.reset(new ui2::PicturesAhead(*this));
    splash->setPlain();
    splash->setLayer(SPLASH_LAYER);
    splashShownAt = now();
    splashFrame(true);

    st.stage(startup::FONTS);
    clockx::init();
    LOG_I("clock", "startup: %s", clockx::clockReport().c_str());
    if (!ui::loadFonts(romfsPath + "assets/fonts/")) {
        LOG_E("app", "UI fonts missing from the package");
    }
    splashFrame(false);
    st.stage(startup::NETWORK);
    http::globalInit(romfsPath + "assets/cacert.pem", std::string("PS4IPTV/") + APP_VERSION);
    splashFrame(false);
    st.stage(startup::JOBS);
    jobSystem.setWorkerExitHook(http::releaseThreadResources);
    // NG28: 6 (was 4): up to 3 image loads, and the first pages of several catalogs at once, never all blocked by one kind
    jobSystem.start(6);

    // media servers: a position the server keeps (another client, an earlier session) becomes this console's Resume
    // when the console has none of its own - a local position is never replaced
    vodLibrary.onMovieInfo = [this](const iptv::MovieInfo &mi) {
        ui2::art().note(currentSession.profile.id, ui2::ArtBook::movie(mi.streamId), mi.backdrop);
        if (currentSession.profile.isStremioSource() && libraryStore.isFavorite(iptv::ContentType::Movie, mi.streamId)
            && favtitles::named(mi.name, mi.streamId)) {
            favoriteTitles.known.insert({"m" + mi.streamId, {mi.name, mi.coverBig}});
        }
        const iptv::Movie *m = vodLibrary.movies().find(mi.streamId);
        if (!currentSession.profile.isMediaServer() || mi.resumeSeconds < 30 || m == nullptr
            || libraryStore.progressOf(iptv::ContentType::Movie, mi.streamId) != nullptr) {
            return;
        }
        HistoryEntry e;
        e.type = iptv::ContentType::Movie;
        e.id = mi.streamId;
        e.name = m->title;
        e.icon = m->icon;
        e.extension = m->extension;
        e.position = mi.resumeSeconds;
        e.duration = mi.durationSeconds;
        libraryStore.updateProgress(e);
        saveLibrary();
        LOG_I("mediaserver", "resume position taken from the server for a movie");
    };
    vodLibrary.onSeriesInfo = [this](const iptv::SeriesInfo &si) {
        ui2::art().note(currentSession.profile.id, ui2::ArtBook::series(si.seriesId), si.series.backdrop);
        if (currentSession.profile.isStremioSource() && libraryStore.isFavorite(iptv::ContentType::Series, si.seriesId)
            && favtitles::named(si.series.name, si.seriesId)) {
            favoriteTitles.known.insert({"s" + si.seriesId, {si.series.name, si.series.cover}});
        }
        if (!currentSession.profile.isMediaServer()) {
            return;
        }
        int taken = 0;
        for (const auto &season: si.seasons) {
            for (const auto &ep: season.episodes) {
                if (ep.resumeSeconds < 30 || libraryStore.progressOf(iptv::ContentType::Series, ep.id) != nullptr) {
                    continue;
                }
                HistoryEntry e;
                e.type = iptv::ContentType::Series;
                e.id = ep.id;
                e.name = ep.title;
                e.icon = si.series.cover;
                e.extension = ep.extension;
                e.position = ep.resumeSeconds;
                e.duration = ep.durationSeconds;
                e.seriesId = si.seriesId;
                e.seriesName = si.series.name;
                e.season = ep.season;
                e.episode = ep.number;
                libraryStore.updateProgress(e);
                taken++;
            }
        }
        if (taken > 0) {
            saveLibrary();
            LOG_I("mediaserver", "resume positions taken from the server for %d episode(s)", taken);
        }
    };

    // a USB / Bluetooth keyboard next to the controller (optional: without the module, controller only). A start
    // that crashed inside the system keyboard library skips it from then on (crash guard)
    splashFrame(false);
    st.stage(startup::KEYBOARD);
    if (!st.skipped(startup::KEYBOARD)) {
        keyboard.init();
    }
    applyKeyboardLayout();
    splashFrame(false);
    st.stage(startup::LIBRARY);
    warning.clear();
    libraryStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    streamPrefsStore.load();
    // NG16-FIX1: the crash guards (app/crash_guard.h). A marker found now means the previous run ended while that work
    // ran; how it ended (the previous run's lifecycle trace) decides what it means: nothing (another build's run, a
    // close, a fault that run had already handled), a point, a pause for this start and the next, or - after the
    // third pause of a build - off for the rest of the build. Nothing is ever held off by an earlier build.
    {
        Settings &set = settingsStore.get();
        const std::string build = settingsStore.currentBuild();
        if (set.guardBuild != build) {
            set.hwGuard = set.extGuard = set.gpuGuard = set.fxGuard = crashguard::Feature();
            set.guardBuild = build;
        }
        const crashguard::Feature hwBefore = set.hwGuard, extBefore = set.extGuard, gpuBefore = set.gpuGuard,
                fxBefore = set.fxGuard;
        crashguard::Trace previous;
        {
            std::vector<std::string> names;
            for (const fs::Entry &e: fs::listDir(APP_DATA_DIR "logs")) {   // i18n-exempt: log text
                names.push_back(e.name);
            }
            const unsigned run = exitflow::runNumber();
            const std::string name = crashguard::previousTrace(build, run == 0 ? 1000000u : run, names.data(),
                                                               names.size());
            if (!name.empty()) {
                std::string bytes;
                fs::readFile(fs::join(APP_DATA_DIR "logs", name), bytes, 8u * 1024 * 1024, nullptr);   // i18n-exempt: log text
                previous = crashguard::readTrace(bytes);
            }
            LOG_I("app", "crash guards: previous run of this build %s (%s, last label 0x%x)",
                  name.empty() ? "none" : name.c_str(),
                  previous.end == crashguard::End::OtherBuild ? "none" : previous.end == crashguard::End::Exited
                  ? "closed" : previous.end == crashguard::End::Crashed ? "crashed" : "ended without a record",
                  previous.context);
        }
        set.hwGuard.off = set.extGuard.off = false;   // NATIVE6: hardware decoding is never off for good
        bool hwOn = crashguard::beginStart(set.hwGuard);
        bool extOn = crashguard::beginStart(set.extGuard);
        bool gpuOn = crashguard::beginStart(set.gpuGuard);
        fxAllowed = crashguard::beginStart(set.fxGuard);
        auto report = [](const char *what, const crashguard::Judgement &j, const crashguard::Feature &f) {
            LOG_W("app", "crash guard, %s: %s -> %s (points %d, quiet ends %d, pauses %d of %d)", what, j.reason.c_str(),
                  crashguard::verdictName(j.verdict), f.points, f.quiet, f.pauses, crashguard::MAX_PAUSES);
        };
        // video processing, and its drawing on the graphics processor (its own marker: if both are there only the
        // drawing is judged)
        if (fs::exists(gpuMarker())) {
            fs::removeFile(gpuMarker());
            fs::removeFile(enhanceMarker());
            const crashguard::Judgement j = crashguard::judge(set.gpuGuard, previous, crashguard::Work::Session,
                                                              {exitflow::GpuDrawing, exitflow::GpuSteady, 0});
            report("drawing on the graphics processor", j, set.gpuGuard);   // i18n-exempt: log text
            gpuVerdict = j.verdict;
            gpuOn = gpuOn && j.verdict != crashguard::Verdict::Paused && j.verdict != crashguard::Verdict::OffForBuild;
        } else if (fs::exists(enhanceMarker())) {
            fs::removeFile(enhanceMarker());
            const crashguard::Judgement j = crashguard::judge(set.fxGuard, previous, crashguard::Work::Session,
                                                              {exitflow::Processing, exitflow::ProcessingSteady, 0});
            report("video processing", j, set.fxGuard);   // i18n-exempt: log text
            fxVerdict = j.verdict;
            fxAllowed = fxAllowed && j.verdict != crashguard::Verdict::Paused
                        && j.verdict != crashguard::Verdict::OffForBuild;
        }
        // PS4 hardware decoding (PS4IPTV_HWDEC builds): its marker holds the native step (hwdec/validated/platform.c)
        hwdec::Broker &hw = hwdec::Broker::get();
#ifdef PS4IPTV_HWDEC
        hw.setBuilt(true);
#endif
        std::string marker = fs::join(APP_DATA_DIR, "hwdec_session.txt");
        hw.setMarkerPath(marker);
        const std::string extendedMarker = marker + ".extended";   // i18n-exempt: a file name
        const bool extendedWasOpen = fs::exists(extendedMarker);
        if (extendedWasOpen) {
            fs::removeFile(extendedMarker);
        }
        if (fs::exists(marker)) {
            std::string step;
            fs::readFile(marker, step, 4096, nullptr);
            while (!step.empty() && (step.back() == '\n' || step.back() == '\r')) {
                step.pop_back();
            }
            hwdecCrashStep = step.empty() ? "(no step recorded)" : step;   // i18n-exempt: diagnostic text
            fs::removeFile(marker);
            // that run's log is kept: two more starts would rotate it away (HWDEC-1-FIX1's crash log was lost so)
            std::string current = diag::fileStatus().path;
            size_t slash = current.find_last_of('/');
            std::string kept;
            if (slash != std::string::npos
                && fs::readFile(current.substr(0, slash + 1) + "log.prev.txt", kept, 32u * 1024 * 1024, nullptr)) {
                fs::writeFileReplace(current.substr(0, slash + 1) + "log.hwdec-crash.txt", kept, nullptr);   // i18n-exempt: a file name
            }
            const crashguard::Work work = crashguard::workOf(step, HWDEC_STEP_LOG_START, "HW3 active");   // i18n-exempt: marker text
            const crashguard::Bits bits{exitflow::HardwareSession, exitflow::HardwareSteady, exitflow::HardwareStopped};
            LOG_W("app", "the previous run ended during hardware decoder work, at: %s", hwdecCrashStep.c_str());
            const crashguard::Judgement j = crashguard::judgeHardware(set.hwGuard, previous, work, bits);   // NATIVE6
            report("hardware decoding", j, set.hwGuard);   // i18n-exempt: log text
            hwdecVerdict = j.verdict;
            hwOn = hwOn && j.verdict != crashguard::Verdict::Paused && j.verdict != crashguard::Verdict::OffForBuild;
            if (extendedWasOpen) {
                const crashguard::Judgement x = crashguard::judgeHardware(
                        set.extGuard, previous, work,
                        {exitflow::ExtendedSession, exitflow::HardwareSteady, exitflow::HardwareStopped});
                report("extended hardware decoding", x, set.extGuard);   // i18n-exempt: log text
                extOn = extOn && x.verdict != crashguard::Verdict::Paused
                        && x.verdict != crashguard::Verdict::OffForBuild;
            }
        }
        set.hwDecode = hwOn;
        set.hwDecodeExtended = extOn;
        set.gpuDrawing = gpuOn;
        // 1.0.1: where the graphics processor may be opened (player/gpu/gpu_gate.h). A marker of this console's check
        // means the previous run ended while it ran (a crash, or the console was switched off): that is its result.
        // NATIVE6: unless that run was closing or closed from the system menu (its lifecycle trace): then the marker
        // means nothing and the check runs again by itself; an ended check is run once more at most (AUTO_ATTEMPTS)
        {
            const gpugate::Console console = gpuConsole();
            std::string text;
            if (fs::readFile(gpuCheckFile(), text, gpugate::Record::FILE_MAX, nullptr)) {
                gpuRecord = gpugate::Record::parse(text);
            }
            if (fs::exists(gpuCheckMarker())) {
                std::string was;
                fs::readFile(gpuCheckMarker(), was, gpugate::Record::FILE_MAX, nullptr);
                const bool closing = previous.end == crashguard::End::Exited
                                     || (previous.end == crashguard::End::Silent && previous.labelled
                                         && (previous.context & crashguard::SYSTEM_UI) != 0);
                if (closing) {
                    LOG_W("gpu", "NATIVE6: the check's marker of a run that was closing (or closed from the system menu): "
                                 "not this console's result");
                } else if (gpugate::adoptMarker(was, console, build, gpuRecord)) {
                    gpuCheckEndedAtStart = true;
                    std::string err;
                    if (!fs::writeFileAtomic(gpuCheckFile(), gpuRecord.text(), &err)) {
                        LOG_E("gpu", "the check's result not saved: %s", err.c_str());
                    }
                }
                LOG_W("gpu", "1.0.1: the previous run ended during this console's graphics processor check (%s)",
                      gpuCheckEndedAtStart ? "kept as its result: off" : "another build or console: ignored");
                fs::removeFile(gpuCheckMarker());
            }
            applyGpuGate();
        }
        if (set.hwGuard != hwBefore || set.extGuard != extBefore || set.gpuGuard != gpuBefore
            || set.fxGuard != fxBefore) {
            std::string err;
            if (!settingsStore.save(&err)) {
                LOG_E("storage", "settings not saved: %s", err.c_str());
            }
        }
        hw.setExtended(set.hwDecodeExtended);
        // more than one picture at once in the extended mode: only with this console's own test result
        std::string record;
        fs::readFile(depthFile(), record, 4096);
        const hwdec::DepthRecord parsed = hwdec::DepthRecord::parse(record);
        const unsigned depth = hwdec::provenDepth(parsed, sysinfo::firmwareVersion(), sysinfo::proConsole());
        const int references = hwdec::provenReferences(parsed, sysinfo::firmwareVersion(), sysinfo::proConsole());
        hw.setExtendedDepth(depth, references);
        // NG19-FIX1: below this depth the extended mode is slower than software (hwdec_core.h)
        hw.setExtendedFloor(hwdec::MIN_EXTENDED_DEPTH);
        LOG_I("app", "extended hardware decoding: depth %u for up to %d references (%s); below depth %u software decodes",
              depth, references,
              record.empty() ? "no test result on this console" : depth > 1 ? "proven by the console test"
                                                                           : "from the console test, or it is not valid",
              hwdec::MIN_EXTENDED_DEPTH);
        hw.setEnabled(set.hwDecode);
        screens::setGpuNote([this] { return gpuOffNote(); });   // 1.0.1
        player.setHardwareDecoding(hw.usable());
        auto state = [](const crashguard::Feature &f, bool on) {
            return on ? "on" : f.off ? "off for this build (crash guard)" : "paused (crash guard)";   // i18n-exempt: log text
        };
        LOG_I("app", "hardware decoding: %s; extended mode %s; graphics processor drawing %s; video processing %s",
              !hw.status().built ? "not in this build" : state(set.hwGuard, set.hwDecode),
              state(set.extGuard, set.hwDecodeExtended), state(set.gpuGuard, set.gpuDrawing),
              state(set.fxGuard, fxAllowed));
    }
    // the Stremio add-ons work together: every saved one is asked (app/stremio_service.h)
    stremioService.setCollection([this]() { return profileStore.profiles(); });
    // NEXT4 §9: a title's sources: the account's add-ons pulled again when the last pull is old (App::syncStremio)
    stremioService.setOnTitleStreams([this]() { syncStremio(stremiosync::Reason::TitleOpened); });
    // NG27-FIX1: the Stremio source's add-ons, its account's library, the manifests it reads (app/stremio_account.h)
    stremioService.setSource([this](const iptv::Profile &source) {
        stremioAccount.open(source.id);
        std::vector<StremioService::Member> out;
        for (const hub::Addon *a: stremioAccount.data().activeAddons(StremioService::MAX_ADDONS)) {
            StremioService::Member m;
            m.profileId = source.id;
            m.name = a->name.empty() ? m3u::displayUrl(a->url) : a->name;
            m.manifestUrl = a->url;
            m.key = source.id + "-" + hub::addonKey(a->url);
            m.manifestJson = a->manifestJson;
            out.push_back(std::move(m));
        }
        return out;
    }, [this](std::vector<iptv::Movie> &movies, std::vector<iptv::Series> &series) {
        hub::libraryMovies(stremioAccount.data(), StremioService::libraryCategory("movie"), movies);   // i18n-exempt: a Stremio type
        hub::librarySeries(stremioAccount.data(), StremioService::libraryCategory("series"), series);   // i18n-exempt: a Stremio type
    }, [this](const std::string &url, const std::string &manifestJson) {
        if (stremioAccount.data().setManifest(url, manifestJson)) {
            stremioAccount.save();
        }
    });
    // 1.1.0: Movies / Series in the account's catalog order, without the catalogs it hides, under its names for them
    stremioService.setBoardOrder([this](const iptv::Profile &source) {
        stremioAccount.open(source.id);
        return stremioAccount.data().boardLooks();
    });
    imageLoader.setEnabled(settingsStore.get().loadImages);
    applyConnection();
    ui::setSmoothScrolling(settingsStore.get().smoothScrolling);

    // offline downloads: libcurl transport (like the API), files under <data>/downloads/
    splashFrame(false);
    st.stage(startup::DOWNLOADS);
    downloadTransport.reset(new dl::CurlTransport(http::userAgent(), http::caBundle()));
    // NG27: the torrent engine: nothing starts (no socket, no thread) before the first torrent plays or downloads
    torrentEngine.reset(new torrent::Engine(torrentConfig(settingsStore.get())));
    torrent::bridge::setResolver([this](int id) { return torrentEngine->find(id); });
    {
        dl::ManagerConfig dc;
        dc.root = APP_DATA_DIR "downloads/";
        dc.transport = downloadTransport.get();
        dc.clock = [] { return clockx::monotonic(); };
        dc.wallClock = [] { return clockx::unixNow(); };
        dc.buildUrl = [](const dl::Credentials &c, dl::Kind kind, const std::string &id, const std::string &ext) {
            iptv::Profile p;
            p.id = c.profileId;
            p.server = c.server;
            p.username = c.username;
            p.password = c.password;
            return kind == dl::Kind::Episode ? xtream::seriesUrl(p, id, ext) : xtream::movieUrl(p, id, ext);
        };
#ifdef __PS4__
        dc.probeLargeFiles = true;
#endif
        // NG27: torrent downloads (app/torrent_download.h), in their own folder beside the partial files
        const std::string torrentRoot = APP_DATA_DIR "downloads/temp/torrents/";   // i18n-exempt: a folder
        dc.torrentTransfer = [this, torrentRoot](const dl::TorrentJob &job) {
            return torrentdl::run(*torrentEngine, torrentRoot, job, downloadManager->completedPath(job.item),
                                  [] { return clockx::monotonic(); },
                                  [](double s) { std::this_thread::sleep_for(std::chrono::milliseconds((int) (s * 1000))); });
        };
        dc.resolveLink = [this](const dl::Item &it, const std::shared_ptr<std::atomic<bool>> &cancel) {
            return linkDesk.resolve(it, cancel);
        };
        dc.torrentDiscard = [this, torrentRoot](const dl::Item &it) {
            torrent::Ref r;
            if (torrent::parseMagnet(it.torrent, r) && r.valid()) {
                torrentEngine->discard(r, torrentRoot);
            }
        };
        downloadManager.reset(new dl::DownloadManager(dc));
        warning.clear();
        bool listRead = downloadManager->load(settingsStore.get().resumeDownloadsOnStart, &warning);
        if (!warning.empty()) {
            LOG_W("downloads", "%s", warning.c_str());
        }
        if (listRead && warning.empty()) {
            // torrent folders of downloads that are gone (a crash between a delete and its folder's removal)
            std::vector<std::string> hashes;
            for (const auto &it: downloadManager->items()) {
                torrent::Ref r;
                if (it.isTorrent() && torrent::parseMagnet(it.torrent, r)) {
                    hashes.push_back(torrent::torrentKey(r));
                }
            }
            torrentdl::sweepOrphans(torrentRoot, hashes);
        }
        downloadManager->setAutoRetry(settingsStore.get().retryDownloads);
        syncDownloadProfiles();
        int64_t free = downloadManager->freeBytes();
        LOG_I("downloads", "storage %s: %s free", dc.root.c_str(),
              free >= 0 ? (std::to_string(free / (1024 * 1024)) + " MiB").c_str() : "unknown");
        downloadManager->startWorker();
    }


    // the proven pPlay playback backend; created once, like pPlay's Player (needs the GL context)
    std::string mpvDir = std::string(APP_DATA_DIR) + "mpv";
    fs::ensureDir(mpvDir);
    // Text subtitles are drawn by libass, which has no system fonts on the PS4: mpv 0.34.1 passes
    // <config-dir>/subfont.ttf to libass as the default font (sub/ass_mp.c), like pPlay's data dir does.
    // The subtitle font (Inter SemiBold + Arabic / Persian / Hebrew, third_party/fonts-subtitles) is copied there:
    // libass 0.14 without fontconfig cannot fall back to a second font reliably (GitHub issue #1).
    splashFrame(false);
    st.stage(startup::SUBTITLE_FONT);
    if (!st.skipped(startup::SUBTITLE_FONT)) {
        subfont::Result sf = subfont::install(romfsPath + "assets/fonts/", mpvDir, APP_VERSION);
        if (sf.installed) {
            LOG_I("app", "subtitle font installed: %s", sf.source.c_str());
        } else if (!sf.ok) {
            LOG_W("app", "subtitle font not installed: %s", sf.error.c_str());
        }
        // NG26-FIX2: libass opens this file on the drawing thread when a text subtitle first shows; its bytes are
        // read now on a thread of their own and served to FreeType from memory (player/subtitle_font_cache.h).
        // So are the fonts folder's, which libass read from disk on mpv's core thread for every new track
        if (sf.ok) {
            subfontcache::preloadInBackground(fs::join(mpvDir, "subfont.ttf"), 8u * 1024 * 1024,   // i18n-exempt: a file name
                                              fs::join(mpvDir, "fonts"), 16u * 1024 * 1024);   // i18n-exempt: a folder name
        }
    }
    // mpv + FFmpeg + the mpv OpenGL render context. A start that crashed in here skips it from then on: the app
    // opens without playback (every player shows "Player initialization failed") instead of not opening at all
    splashFrame(false);
    st.stage(startup::PLAYER);
    if (st.skipped(startup::PLAYER)) {
        LOG_W("app", "playback backend not started (crash guard)");
    } else if (!player.init(mpvDir, http::caBundle())) {
        LOG_E("app", "%s", player.initError().c_str());
    }
    forceContinuousRedraw = fs::exists(std::string(APP_DATA_DIR) + "force_redraw");
    if (forceContinuousRedraw) {
        LOG_W("app", "force_redraw present: drawing every frame");
    }

    splashFrame(false);
    st.stage(startup::SCREENS);
    screenLayer = new RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
    screenLayer->setFillColor(theme::none());
    add(screenLayer);

    flight = new ui2::Flight();       // over the pages: a picture on its way back to its card
    add(flight);
    sideMenu = new ui2::SideMenu();   // above the pages, below the messages
    add(sideMenu);

    toastBox = ui2::appear(this, FloatRect(0, 0, 900, 76), theme::surfaceElevated(), 0, -20);
    // at the top: the bottom belongs to the hints, and in the players to the progress bar
    toastBox->setOrigin(Origin::Top);
    toastBox->setPosition(theme::SCREEN_W / 2, 44.0f);
    toastText = ui::label(toastBox, "", theme::BODY, 0, ui::Label::centerOffset(theme::BODY, 76),
                          ui::Weight::SemiBold);
    toastText->setAlign(ui::Align::Center, 900);
    toastText->setMaxWidth(860);
    toastText->setMaxLines(3);   // NG16-FIX1: whole sentences, never cut with an ellipsis
    toastBox->setVisibility(Visibility::Hidden);

    // first screen: onboarding, or the active profile. The text rendering test never opens by itself in a
    // release: only a Debug build configured with PS4IPTV_TEXT_TEST_AT_START (CMake refuses it otherwise).
#if defined(PS4IPTV_DEBUG) && defined(PS4IPTV_TEXT_TEST_AT_START)
    push(screens::makeTextTest(*this, true));
#else
    push(firstScreen());
#endif
    applyNavigation();
    // NG16-FIX1: only what changed for the user is told: a pause (it comes back by itself) or off for this build
    // (repeated failures). A point counted, or a marker that meant nothing, is only in the log.
    auto tell = [this](crashguard::Verdict v, const char *paused, const char *off) {
        if (v == crashguard::Verdict::Paused) {
            toast(i18n::tr(paused), ToastKind::Info);
        } else if (v == crashguard::Verdict::OffForBuild) {
            toast(i18n::tr(off), ToastKind::Error);
        }
    };
    tell(fxVerdict, "enhance.paused_after_stop", "enhance.off_for_version");
    tell(gpuVerdict, "gpu.paused_after_stop", "gpu.off_for_version");
    tell(hwdecVerdict, "hwdec.paused_after_stop", "hwdec.off_for_version");   // last: the one shown if several
    if (gpuCheckEndedAtStart) {   // 1.0.1; NATIVE6: checked once more by itself, or off in this version
        toast(i18n::tr(gpuGateDecision.autoCheck ? "settings.gpu.check_ended" : "settings.gpu.check_ended_final"),
              ToastKind::Error);
    }
    // the first screen exists: the loading screen fades out over it (App::run), never held back for its own sake
    splash->fadeOut(now(), SPLASH_FADE);
    LOG_I("app", "startup took %.2f s after the settings (%s accent)", now() - splashShownAt,
          theme::accentPreset().key);
}

void App::splashFrame(bool force) {
    if (splash == nullptr) {
        return;
    }
    double t = now();
    if (!force && t - splashDrawnAt < 1.0 / 30) {
        return;
    }
    splash->tick(t);
    ui2::prepareGlyphs(0.004);
    inDrawPass = true;   // no app logic inside this frame: the app is still being built
    C2DRenderer::flip(true, false);
    inDrawPass = false;
    splashDrawnAt = t;
}

Screen *App::firstScreen() {
    if (profileStore.profiles().empty()) {
        return screens::makeOnboarding(*this);
    } else if (profileStore.active() != nullptr) {
        return screens::makeConnect(*this, *profileStore.active());
    }
    return screens::makeProfiles(*this);
}

void App::applyTorrentSettings() {
    if (torrentEngine) {
        torrentEngine->configure(torrentConfig(settingsStore.get()));
    }
}

App::~App() {
    LOG_I("app", "shutting down");
    if (failed) {
        return;   // nothing was started (main.cpp does not delete a failed App; kept safe anyway)
    }
    ui2::saveArt();
    ui2::picturesAtOnce();   // from here on, while the renderer is there
    exitflow::boundary(exitflow::Stage::StopMpv,true);
    player.stop();
    player.answerHooks();   // nothing reads mpv's events from here on: a film that was just opening ends now
#ifdef PS4IPTV_HWDEC_VALIDATED
    // Stop and reach idle BEFORE screens release their video FBOs. Keep the
    // Playback object/client alive for the screen destructors that reference it.
    if (player.backend() && player.backend()->getHandle()) v7hw::quiesce(player.backend()->getHandle());
#endif
    exitflow::boundary(exitflow::Stage::StopMpv,false);
    exitflow::boundary(exitflow::Stage::DestroyScreens,true);
    for (auto *s: appshutdown::takeScreens(stack,graveyard,pendingOps)) {
        screenLayer->remove(s);
        delete s;
    }
    exitflow::boundary(exitflow::Stage::DestroyScreens,false);
    player.shutdown();
    exitflow::boundary(exitflow::Stage::NativeCleanup,true);
    hwdec::Broker::get().shutdown();   // after mpv: no stream holds the hardware decoder any more
    exitflow::boundary(exitflow::Stage::NativeCleanup,false);
    exitflow::boundary(exitflow::Stage::StopDownloads,true);
    if (downloadManager) {
        downloadManager->shutdown();     // the active transfer stops where it is (resumed next start)
        downloadManager->stopWorker();   // a torrent download closes its torrent first (resume data)
    }
    if (torrentEngine) {
        torrentEngine->shutdown();   // resume data written; trackers told (1 s at most each)
    }
    exitflow::boundary(exitflow::Stage::StopDownloads,false);
    exitflow::boundary(exitflow::Stage::StopJobs,true);   // NG17-FIX3: a report copy that started ends first
    jobSystem.stop();
    exitflow::boundary(exitflow::Stage::StopJobs,false);
#ifdef PS4IPTV_HWDEC_VALIDATED
    exitflow::boundary(exitflow::Stage::JoinWorkers,true);
    v7hw::stopServices();
    exitflow::boundary(exitflow::Stage::JoinWorkers,false);
#endif
    for (auto *s: graveyard) {
        delete s;
    }
    graveyard.clear();
    exitflow::boundary(exitflow::Stage::NetworkShutdown,true);
    http::globalShutdown();
    exitflow::boundary(exitflow::Stage::NetworkShutdown,false);
}

void App::saveLibrary() {
    std::string err;
    if (!libraryStore.save(&err)) {
        LOG_E("storage", "library save failed: %s", err.c_str());
        toast(i18n::tr("library.save_failed"), ToastKind::Error);
    }
}

void App::saveLibraryInBackground(bool localOnly) {
    auto snap = std::make_shared<LibraryStore::Snapshot>();
    if (!libraryStore.snapshot(*snap, localOnly)) {
        return;   // nothing changed
    }
    auto failed = std::make_shared<std::string>();
    LibraryStore *store = &libraryStore;
    jobSystem.submit(JobPriority::High, "library-save", [store, snap, failed](const CancelToken &) {   // i18n-exempt
        std::string err;
        if (!store->write(*snap, &err)) {
            *failed = err.empty() ? "write failed" : err;   // i18n-exempt: log detail
        }
    }, [this, failed]() {
        if (!failed->empty()) {
            LOG_E("storage", "library save failed: %s", failed->c_str());
            toast(i18n::tr("library.save_failed"), ToastKind::Error);
        }
    });
}

void App::resetSession() {
    playlistToken.cancel();
    xmltvService.reset();
    currentSession = Session();
}

void App::setPlaylist(std::shared_ptr<iptv::LiveCatalog> catalog, const m3u::Info &info) {
    currentSession.pendingLive = std::move(catalog);
    currentSession.pendingPlaylist = info;
    applyPendingPlaylist();
}

void App::applyPendingPlaylist() {
    Session &s = currentSession;
    if (s.livePlayers > 0) {
        return;
    }
    if (!s.pendingLive) {
        if (s.userGroupsPending) {
            applyUserGroups();   // the playlists changed while a live player was open
        }
        return;
    }
    s.live = std::move(*s.pendingLive);
    s.pendingLive.reset();
    s.playlist = s.pendingPlaylist;
    s.categories[0] = s.live.categories();
    s.categoriesLoaded[0] = true;
    s.liveLoaded = true;
    s.liveGeneration++;
    applyUserGroups();   // the new list gets the user's playlists as groups again
    requestRedraw();
}

void App::applyUserGroups() {
    Session &s = currentSession;
    if (!s.liveLoaded || !s.profile.hasLive()) {
        return;
    }
    if (s.livePlayers > 0) {
        s.userGroupsPending = true;   // a live player holds indices into the list: after it closes
        return;
    }
    s.userGroupsPending = false;
    const Settings &st = settingsStore.get();
    std::vector<userpl::Summary> disk = userpl::list(m3u::LOCAL_PLAYLIST_DIR);
    std::vector<usergroups::Playlist> shown;
    for (const auto &file: usergroups::shownFiles(st.playlistOrder, st.hiddenPlaylists, disk)) {
        userpl::Playlist p;
        std::string err;
        if (userpl::load(fs::join(m3u::LOCAL_PLAYLIST_DIR, file), p, err)) {
            shown.push_back({file, p.title, std::move(p.entries)});
        }
    }
    bool had = s.live.categories().size() != s.live.providerCategories().size();
    if (shown.empty() && !had) {
        return;   // no group before, none now: the list (and every index into it) stays as it is
    }
    usergroups::Overlay o = usergroups::build(s.live, s.profile.id, shown);
    LOG_I("playlists", "Live TV groups: %zu playlist(s), %d channel(s) of the source, %d added, %d skipped",
          o.groups.size(), o.referenced, o.added, o.skipped);
    s.live.setUserGroups(std::move(o.extra), std::move(o.groups));
    s.liveGeneration++;
    requestRedraw();
}

void App::notePlaylistLoaded(const std::string &profileId, int channels) {
    const iptv::Profile *p = profileStore.find(profileId);
    if (p == nullptr) {
        return;
    }
    iptv::Profile copy = *p;
    copy.playlistChannels = channels;
    profileStore.upsert(copy, clockx::unixNow());
    profileStore.setLastStatus(profileId, i18n::count("m3u.status_channels", channels), clockx::unixNow());
    std::string err;
    if (!profileStore.save(&err)) {
        LOG_E("profiles", "save failed: %s", err.c_str());
    }
}

void App::refreshPlaylist(bool manual) {
    Session &s = currentSession;
    if (!s.profile.isPlaylist() || !s.connected) {
        return;
    }
    if (s.playlistRefreshing) {
        if (manual) {
            toast(i18n::tr("m3u.refresh_running"));
        }
        return;
    }
    s.playlistRefreshing = true;
    s.liveGeneration++;   // screens show that a refresh is running
    unsigned serial = s.serial;
    std::string profileId = s.profile.id;
    LOG_I("m3u", "refreshing the playlist (%s)", manual ? "requested" : "saved copy is old");
    playlistToken = m3uService.load(s.profile, APP_DATA_DIR, M3uService::Source::Network, true,
                                    [this, serial, profileId, manual](M3uService::Outcome &o) {
        Session &cur = currentSession;
        if (cur.serial != serial) {
            return;   // signed in to another source meanwhile
        }
        cur.playlistRefreshing = false;
        if (o.ok) {
            int n = (int) o.catalog->channels().size();
            cur.liveNotice.clear();
            setPlaylist(o.catalog, o.info);
            notePlaylistLoaded(profileId, n);
            if (manual) {
                toast(i18n::count("m3u.refreshed", n), ToastKind::Success);
            }
        } else {
            // the current list stays
            cur.liveNotice = i18n::tr("m3u.refresh_failed_notice", {o.message});
            cur.liveGeneration++;
            if (manual) {
                toast(i18n::tr("m3u.refresh_failed", {o.message}), ToastKind::Error);
            }
        }
        requestRedraw();
    });
}

void App::syncDownloadProfiles() {
    std::vector<dl::Credentials> creds;
    for (const auto &p: profileStore.profiles()) {
        if (!p.supportsDownloads()) {
            continue;   // downloads come from Xtream sources only (playlists have no movies, portals single-use links)
        }
        dl::Credentials c;
        c.profileId = p.id;
        c.name = p.name;
        c.server = p.server;
        c.username = p.username;
        c.password = p.password;
        creds.push_back(c);
    }
    downloadManager->setProfiles(creds);
}

void App::setPlaybackActive(bool active, bool live) {
    livePlayback = active && live;
    if (active) {
        ui2::pictures().flush();   // before the first picture of a film, never beside it
    }
    downloadManager->setPlaybackActive(active);
    vodLibrary.setPlaying(active);
#if V7_NATIVE
    applyHdrOutput();
#endif
    applyEnhancement();
    applyAudio();
}

#if V7_NATIVE
// NATIVE5: no setting; HDR pictures switch the output to HDR10 when the screen reports that it takes it (no report or
// a refusal: tone mapped to SDR by the compositor)
void App::applyHdrOutput() { setHdrOutput(1); }

void App::setHdrOutput(int mode) {
    native::screen::setHdr(mode == 2 ? native::HdrMode::On : mode == 1 ? native::HdrMode::Automatic : native::HdrMode::Off);
    hdrWanted = native::screen::hdrWanted();
    player.outputChanged();
}
#endif

void App::applyAudio() {
    const Settings &s = settingsStore.get();
    // NG25: Lite plays without the Premium sound features (the saved choices stay as they are)
    const edition::Effective ed = edition::effective(s.pictureRestoration, s.motionSmoothing, s.dialogueEnhancement,
                                                     s.nightMode);
    audiofx::Options o;
    o.dialogue = ed.dialogue;
    o.night = ed.night;
    player.setAudioOptions(o, s.audioDelayMs);
    // NEXT4 §5 EXPERIMENTAL: the true-peak stage at the sound output (off: the old path, untouched)
    tpout::global().setEnabled(s.truePeakLimiter);
#if V7_SMART_AUDIO
    smartaudio::Matcher::get().init(std::string(APP_DATA_DIR) + "smart_audio.txt");   // i18n-exempt: file name
    player.setSmartAudio(s.smartAudioMatching);
#endif
}

void App::setDiagnosticPlayback(bool active, int picture, int smooth, bool live, bool gpu, bool gpuMotion,
                                 bool broadcast, bool capture) {
    downloadManager->setPlaybackActive(active);
    hwdec::Broker::get().setMarkerPath(fs::join(APP_DATA_DIR,
                                              active ? "hwdec_diagnostic.txt" : "hwdec_session.txt"));
    if (active) {
        // Console validation has its own durable journal, including when playback crashes.
        auto wanted = enhance::make(enhance::clampPicture(picture), enhance::clampSmooth(smooth));
        wanted.live = live;
        wanted.sports = broadcast;   // NG18: Validation steps measured with NG17's Picture Sports
        enhance::Control::get().setSettings(wanted);
        enhance::Control::get().setLargeSmoothing(diagLargeSmoothing);   // NATIVE5-FIX4: as the step asks
        applyGpuDrawing(false);   // every test starts anew: compared first, with its own numbers
        gpuMotionWanted = gpuMotion;
        // only what is tested, never the setting (NG18: restoration needs it as well). NATIVE6: not for a video larger
        // than 1080p that plays as it is (the main loop follows the picture size once it is known)
        diagnosticActive = true;
        diagnosticGpu = gpu && (wanted.smooth != enhance::Smooth::Off || wanted.restore);
        largeOriginalApplied = enhance::Control::get().largeOriginalNow();
        sizePendingApplied = !enhance::Control::get().sourceSizeChecked();
        applyGpuDrawing(diagnosticGpu && !largeOriginalApplied && !sizePendingApplied);
        // NG18-FIX2: a capture step with both off still goes through the processing (each picture passed on as
        // decoded), or there is nothing to capture ("0 pictures")
        player.setEnhancement(wanted.any() || capture, false, wanted.restoreAlways || capture);
        // NG21: no audio option of the user's in a test (its NG21 steps set their own); every other step plays its
        // sound as NG20-FIX2 did, apart from V7's limiter on a surround mixdown (the default for everyone)
        player.setAudioMeter(false);
        player.setAudioOptions(audiofx::Options(), 0);
        tpout::global().setEnabled(false);   // NEXT4: tests measure the sound path they were made for
#if V7_NATIVE
        setHdrOutput(0);   // only the steps that ask for it
#endif
    } else {
        diagnosticActive = false;   // NATIVE6
        diagnosticGpu = false;
#if V7_NATIVE
        applyHdrOutput();
#endif
        gpuMotionWanted = true;   // from the next open (applyEnhancement() closes the drawing: no playback now)
        applyEnhancement();
        player.setAudioMeter(false);
        applyAudio();   // NG21: a test's audio options end with it
    }
}

void App::applyConnection() {
    const connection::Rules rules = connection::rulesOf(settingsStore.get().connection);
    imageLoader.setConnection(rules);
    vodLibrary.setListsAge(rules.listsAge);
}

void App::applyEnhancement() {
    const Settings &s = settingsStore.get();
    // NG25: Lite runs picture restoration and motion smoothing Off (the saved choices stay as they are)
    const edition::Effective ed = edition::effective(s.pictureRestoration, s.motionSmoothing, s.dialogueEnhancement,
                                                     s.nightMode);
    enhance::Settings e = enhance::make(enhance::clampPicture(ed.picture), enhance::clampSmooth(ed.smooth));
    e.live = livePlayback;
    enhance::Control::get().setSettings(e);
#if V7_NATIVE
    // NATIVE6 (owner's product decision 2026-12-19): a source larger than 1080p is never smoothed or restored; it plays
    // at its own rate (a 4K50/60 source at its 50/60). NATIVE5-FIX4's setting is gone, and an old saved "on" means
    // nothing. Only Validation's engineering steps allow it (setDiagnosticPlayback)
    enhance::Control::get().setLargeSmoothing(false);
#else
    enhance::Control::get().setLargeSmoothing(false);  // the interface says so for every 4K video
#endif
    // NATIVE6: the video playing is larger than 1080p and plays as it is: no processing at all, so neither the
    // graphics processor's drawing (its warm-up and comparisons cost the 4K decoder: NATIVE5-FIX6's play-4k-film-default
    // ran 11 made-up pairs and 81 submissions while playing Original) nor the processing's crash marker. Known once the
    // file's picture size is (Playback); the main loop applies this again when it changes (largeOriginalApplied)
    largeOriginalApplied = enhance::Control::get().largeOriginalNow();
    sizePendingApplied = !enhance::Control::get().sourceSizeChecked();
    // A marker left by a run that did not end normally turns the processing off at the next start. If it cannot be
    // written there is no such guard, so nothing is processed.
    bool wanted = e.any() && downloadManager->playbackActive() && fxAllowed   // fxAllowed: NG16-FIX1 crash guard
                  && !largeOriginalApplied;
    if (wanted && !enhanceMarked) {
        std::string what = diag::format("restoration %d, smoothing %d\n", ed.picture, ed.smooth);   // i18n-exempt: diagnostic text
        enhanceMarked = fs::writeFileReplace(enhanceMarker(), what, nullptr);
        enhanceMarkedAt = now();
        if (!enhanceMarked) {
            LOG_W("app", "video processing not used: its crash marker could not be written");
        }
    }
    // NG18: Picture Restoration runs on the graphics processor too: it opens the painter without motion smoothing
    // NATIVE6: not opened anew before the opening video's size is known (one open stays: the next episode keeps it)
    applyGpuDrawing(wanted && enhanceMarked && s.gpuDrawing && (e.smooth != enhance::Smooth::Off || e.restore)
                    && (!sizePendingApplied || gpuMarked));
    // NATIVE5: when only Picture Restoration Auto asks for processing, a source it leaves alone (4K, deep, HDR) gets none
    player.setEnhancement(wanted && enhanceMarked, e.restore && !e.restoreAlways && e.smooth == enhance::Smooth::Off,
                          e.restoreAlways);
    if (!wanted && enhanceMarked) {
        fs::removeFile(enhanceMarker());
        enhanceMarked = false;
        if (now() - enhanceMarkedAt >= 10) {
            guardSucceeded(settingsStore.get().fxGuard, "video processing");   // i18n-exempt: log text
        }
    }
}

// ---- 1.0.1: the graphics processor on this console

gpugate::Console App::gpuConsole() const {
    return {sysinfo::firmwareVersion(), sysinfo::proConsole()};
}

void App::applyGpuGate() {
    const gpugate::Console console = gpuConsole();
    gpuGateDecision = gpugate::decide(console, gpuRecord, settingsStore.currentBuild(), gpuChecking);
    const std::string line = gpugate::describe(console, gpuGateDecision);
    gpugate::setPermission(gpuGateDecision.open, "graphics processor " + line);   // i18n-exempt: diagnostic text
    gpuGateGen++;
    LOG_I("gpu", "1.0.1 graphics processor %s", line.c_str());
}

void App::tickGpuAutoCheck(double t) {
    // NATIVE6: once per start at most, a few seconds after the first screen, while nothing plays
    if (gpuAutoTried || !gpuGateDecision.autoCheck || gpuChecking || gpuAutoAt <= 0 || t < gpuAutoAt
        || downloadManager->playbackActive() || gpuMarked) {
        return;
    }
    gpuAutoTried = true;
    startGpuCheck();
}

bool App::startGpuCheck() {
    if (gpuChecking || !gpuGateDecision.canCheck || downloadManager->playbackActive() || gpuMarked) {
        return false;
    }
    gpu::Painter *painter = gpuPainter();
    const gpugate::Console console = gpuConsole();
    // what stays when the app ends while it runs (read at the next start); NATIVE6: the how-manyth attempt
    const std::string buildId = settingsStore.currentBuild();
    const gpugate::Record ended = gpugate::endedRecord(console, buildId, gpugate::nextAttempt(gpuRecord, console, buildId));
    std::string err;
    if (painter == nullptr || !gpugate::matches(ended, console, ended.build)
        || !fs::writeFileAtomic(gpuCheckMarker(), ended.text(), &err)) {
        LOG_E("gpu", "1.0.1 console check not started: %s", painter == nullptr ? "no graphics processor in this build"
                                                                               : err.c_str());
        return false;   // NATIVE6: nothing for the viewer to do; the graphics processor stays off
    }
    gpuChecking = true;
    applyGpuGate();
    LOG_W("gpu", "NATIVE6 console check started by the app (attempt %d of at most %d)", ended.attempts,
          gpugate::AUTO_ATTEMPTS);
    const std::string build = ended.build, file = gpuCheckFile(), marker = gpuCheckMarker();
    auto result = std::make_shared<gpugate::Record>();
    jobSystem.submit(JobPriority::High, "gpu-check", [painter, console, build, file, marker, result](const CancelToken &t) {   // i18n-exempt: a job name
        const std::shared_ptr<std::atomic<bool>> stop = t.shared();   // the app ending cancels it (JobSystem::stop)
        const gpu::consolecheck::Outcome o = gpu::consolecheck::run(*painter, *stop);
        LOG_W("gpu", "1.0.1 console check %s", gpu::consolecheck::describe(o).c_str());
        if (!o.passed && o.problem == gpugate::Problem::Incomplete && stop->load()) {
            gpugate::setPermission(false, "graphics processor closed: the check was stopped");   // i18n-exempt: diagnostic text
            fs::removeFile(marker);   // the app ends normally: no result
            return;
        }
        *result = gpu::consolecheck::record(o, build, console);
        if (!o.passed) {   // closed at once, before the main thread hears of it
            gpugate::setPermission(false, "graphics processor closed: this console's check failed");   // i18n-exempt: diagnostic text
        }
        std::string error;
        if (!fs::writeFileAtomic(file, result->text(), &error)) {
            LOG_E("gpu", "the check's result not saved: %s", error.c_str());
        }
        fs::removeFile(marker);
    }, [this, result] { finishGpuCheck(*result); });
    return true;
}

// NATIVE6: the parts that run on the processor although the drawing passed ("motion search, Picture Restoration")
std::string App::gpuPartsText() const {
    std::string parts;
    if (!gpuGateDecision.motion) {
        parts = i18n::tr("settings.gpu.part.motion");
    }
    if (!gpuGateDecision.restoration) {
        parts += (parts.empty() ? "" : ", ") + i18n::tr("settings.gpu.part.restoration");
    }
    return parts;
}

static std::string gpuProblemText(gpugate::Problem p) {
    using gpugate::Problem;
    switch (p) {
        case Problem::Start: return i18n::tr("settings.gpu.problem.start");
        case Problem::Memory: return i18n::tr("settings.gpu.problem.memory");
        case Problem::Wrong: return i18n::tr("settings.gpu.problem.wrong");
        case Problem::Hang: return i18n::tr("settings.gpu.problem.hang");
        case Problem::Refused: return i18n::tr("settings.gpu.problem.refused");
        case Problem::Incomplete: return i18n::tr("settings.gpu.problem.incomplete");
        case Problem::Ended: return i18n::tr("settings.gpu.problem.ended");
        case Problem::None:
        case Problem::Other: break;
    }
    return i18n::tr("settings.gpu.problem.unexpected");
}

void App::finishGpuCheck(const gpugate::Record &record) {
    gpuChecking = false;
    if (record.valid()) {
        gpuRecord = record;
    }
    applyGpuGate();
    // NATIVE6: the result said once (and in Settings > About > Graphics processor)
    // NATIVE6: Lite has neither motion smoothing nor Picture Restoration: their parts are not its business
    const bool lite = !edition::has(edition::Feature::MotionSmoothing);
    if (gpuGateDecision.open && (lite || (gpuGateDecision.motion && gpuGateDecision.restoration))) {
        toast(i18n::tr("settings.gpu.check_passed"), ToastKind::Success);
    } else if (gpuGateDecision.open) {
        toast(i18n::tr("settings.gpu.check_partial", {gpuPartsText()}), ToastKind::Info);
    } else if (record.valid()) {
        toast(i18n::tr("settings.gpu.check_failed", {gpuProblemText(gpuGateDecision.problem)}), ToastKind::Error);
    }
    requestRedraw();
}

std::string App::gpuOffNote() const {
    using gpugate::Why;
    if (gpuChecking) {
        return i18n::tr("enhance.gpu_off.checking");
    }
    const gpugate::Decision &d = gpuGateDecision;
    if (!d.open) {
        switch (d.why) {
            case Why::Firmware: return i18n::tr("enhance.gpu_off.firmware", {gpuConsole().firmware});
            case Why::Pro: return i18n::tr("enhance.gpu_off.pro");
            case Why::CheckFailed:
            case Why::CheckEnded: return i18n::tr("enhance.gpu_off.failed");
            default: return i18n::tr("enhance.gpu_off.unknown");
        }
    }
    const Settings &s = settingsStore.get();
    if (!s.gpuDrawing) {
        return i18n::tr(s.gpuGuard.off ? "enhance.gpu_off.guard_off" : "enhance.gpu_off.guard");
    }
    if (!gpuOpenError.empty()) {
        return i18n::tr("enhance.gpu_off.start", {gpuOpenError});
    }
    const gpu::PainterStats p = gpuDrawing();
    if (p.state == gpu::PainterState::Broken) {
        return i18n::tr("enhance.gpu_off.stopped", {p.reason});
    }
    if (p.state == gpu::PainterState::Slow) {
        return i18n::tr("enhance.gpu_off.slow");
    }
    return std::string();
}

std::string App::gpuStatusText() const {
    if (gpuChecking) {
        return i18n::tr("settings.gpu.checking");
    }
    const gpugate::Decision &d = gpuGateDecision;
    if (d.open) {
        if (!settingsStore.get().gpuDrawing) {
            return i18n::tr("settings.gpu.paused");
        }
        if (d.basis == gpugate::Basis::OwnCheck && (!d.motion || !d.restoration)) {
            return i18n::tr("settings.gpu.on_partial");   // NATIVE6
        }
        return i18n::tr(d.basis == gpugate::Basis::OwnCheck ? "settings.gpu.on_checked" : "settings.gpu.on");
    }
    return i18n::tr(d.autoCheck ? "settings.gpu.pending" : "settings.gpu.off");   // NATIVE6: checked by itself
}

std::string App::gpuStatusDescription() const {
    using gpugate::Why;
    const gpugate::Decision &d = gpuGateDecision;
    const std::string firmware = gpuConsole().firmware;
    // NATIVE6: Lite uses the graphics processor for the HDR and P3 colour conversion only: no text of Premium's
    // motion smoothing or Picture Restoration there (and no part of the check that only they use)
    const bool lite = !edition::has(edition::Feature::MotionSmoothing);
    std::string text = i18n::tr(lite ? "settings.gpu.desc.lite" : "settings.gpu.desc") + "\n\n";
    if (gpuChecking) {
        return text + i18n::tr("settings.gpu.desc.checking");
    }
    if (d.open) {
        text += i18n::tr(d.basis == gpugate::Basis::OwnCheck ? "settings.gpu.desc.checked" : "settings.gpu.desc.tested",
                         {firmware});
        if (!lite && d.basis == gpugate::Basis::OwnCheck && (!d.motion || !d.restoration)) {   // NATIVE6
            text += "\n\n" + i18n::tr("settings.gpu.desc.partial", {gpuPartsText(), d.detail.empty() ? "-" : d.detail});
        }
        const Settings &s = settingsStore.get();
        if (!s.gpuDrawing) {
            text += "\n\n" + i18n::tr(s.gpuGuard.off ? "gpu.off_for_version" : "gpu.paused_after_stop");
        }
        return text;
    }
    switch (d.why) {
        case Why::Firmware:
            return text + i18n::tr(lite ? "settings.gpu.desc.firmware.lite" : "settings.gpu.desc.firmware", {firmware});
        case Why::Pro: return text + i18n::tr(lite ? "settings.gpu.desc.pro.lite" : "settings.gpu.desc.pro");
        case Why::CheckFailed:
            return text + i18n::tr("settings.gpu.desc.failed", {gpuProblemText(d.problem), d.detail.empty() ? "-" : d.detail});
        case Why::CheckEnded:
            return text + i18n::tr(d.autoCheck ? "settings.gpu.desc.ended" : "settings.gpu.desc.ended_final");
        default: return text + i18n::tr("settings.gpu.desc.unknown");
    }
}

gpu::PainterStats App::gpuDrawing() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->stats() : gpu::PainterStats();
}

gpu::MotionStats App::gpuMotion() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->motionStats() : gpu::MotionStats();
}

gpu::RestoreStats App::gpuRestore() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->restoreStats() : gpu::RestoreStats();
}

// Before the processing starts. Again: nothing happens.
void App::applyGpuDrawing(bool wanted) {
    gpu::Painter *painter = gpuPainter();
    if (painter == nullptr || wanted == gpuMarked) {
        return;
    }
    enhance::Control &control = enhance::Control::get();
    if (wanted && gpuChecking) {   // 1.0.1: the console check has the painter (a video meanwhile plays without it)
        LOG_W("gpu", "not used: this console's check runs");
        return;
    }
    if (wanted) {
        // the marker first: without it nothing is sent
        if (!fs::writeFileAtomic(gpuMarker(), "the graphics processor draws pictures\n", nullptr)) {   // i18n-exempt: diagnostic text
            LOG_W("gpu", "not used: its crash marker could not be written");
            return;
        }
        std::string error;
        painter->setMotionSearch(gpuMotionWanted && gpuGateDecision.motion);   // NATIVE6: its own part of the check
#if V7_NATIVE
        painter->setSelection(true);   // NATIVE5: the graphics processor makes the choice of motion smoothing too
#endif
        if (!painter->open(error)) {
            LOG_W("gpu", "not used: %s", error.c_str());
            fs::removeFile(gpuMarker());
            gpuOpenError = error;   // 1.0.1: the technical details say it
            return;
        }
        gpuOpenError.clear();
        gpuMarked = true;
        gpuOpens++;
        gpuMarkedAt = now();
        control.setMaker(painter);
        control.setRestorer(gpuGateDecision.restoration ? painter : nullptr);   // NG18; NATIVE6: its own part of the check
        gpu::warmup::start(*painter);   // NG17-FIX2: its first comparisons while the file opens
        return;
    }
    gpu::warmup::stop();
    control.setRestorer(nullptr);   // NG18: the feeder sees it at its next picture; a restoration under way ends first
    control.setMaker(nullptr);   // pictures that were begun end first
    const bool closed = painter->close();
    const gpu::PainterStats s = painter->stats();
    auto times = [](const enhance::Timings &t) {
        return diag::format("p50 %.2f p95 %.2f worst %.2f", t.percentile(0.5), t.percentile(0.95), t.worst());   // i18n-exempt: log text
    };
    LOG_I("gpu", "drawing ended (%s%s%s): %llu shown, %llu compared, %llu left to the processor, %llu not possible, "
                 "%llu stopped; sources %llu copied, %llu reused; ms: whole %s; work %s; copy in %s; copy out %s; "
                 "NG17-FIX1 ends seen late %s, %llu waited for a place %s; NG18-FIX4 the GPU's own clock %s; "
                 "NATIVE5-FIX1 %s",
          closed ? "closed" : "memory kept", s.reason.empty() ? "" : ": ", s.reason.c_str(),
          (unsigned long long) s.drawn, (unsigned long long) s.compared, (unsigned long long) s.busy,
          (unsigned long long) s.unsupported, (unsigned long long) s.stopped, (unsigned long long) s.copied,
          (unsigned long long) s.reused, times(s.whole).c_str(), times(s.work).c_str(), times(s.upload).c_str(),
          times(s.download).c_str(), times(s.notice).c_str(), (unsigned long long) s.queued.count(),
          times(s.queued).c_str(), times(s.gpu).c_str(), gpu::drawingPrograms(s).c_str());
    const gpu::RestoreStats r = painter->restoreStats();
    if (r.restored > 0 || r.state == gpu::RestoreState::Broken) {
        LOG_I("gpu", "restoration ended (%s%s%s): %llu restored, %llu compared; sources %llu in place, %llu copied; "
                     "%llu written into their frame; %llu stopped, %llu not possible; ms: work %s; whole %s; waited %s; "
                     "the GPU's own clock %s (NG18-FIX2: fine stage %s; colour blotch stage %s)",
              gpu::restoreStateName(r.state), r.reason.empty() ? "" : ": ", r.reason.c_str(),
              (unsigned long long) r.restored, (unsigned long long) r.compared, (unsigned long long) r.inPlace,
              (unsigned long long) r.copied, (unsigned long long) r.direct, (unsigned long long) r.stopped,
              (unsigned long long) r.unsupported, times(r.work).c_str(), times(r.whole).c_str(),
              times(r.queued).c_str(), r.gpu.count() > 0 ? times(r.gpu).c_str() : "not known (no motion search)",
              r.gpuFine.count() > 0 ? times(r.gpuFine).c_str() : "-",
              r.gpuCoarse.count() > 0 ? times(r.gpuCoarse).c_str() : "-");
    }
    const gpu::MotionStats m = painter->motionStats();
    if (painter->motion() != nullptr) {
        LOG_I("gpu", "motion search ended: %s", gpu::motionSummary(m).c_str());
        LOG_I("gpu", "motion search: %s", gpu::motionStages(m).c_str());
    }
    // work that never ended: the marker stays, so the next start leaves the graphics processor alone
    if (closed) {
        fs::removeFile(gpuMarker());
        gpuMarked = false;
        if (s.drawn > 0) {
            guardSucceeded(settingsStore.get().gpuGuard, "drawing on the graphics processor");   // i18n-exempt: log text
        }
    }
}

void App::guardSucceeded(crashguard::Feature &f, const char *what) {
    if (crashguard::succeeded(f)) {
        LOG_I("app", "crash guard, %s: ended normally, its points are cleared", what);
        std::string err;
        if (!settingsStore.save(&err)) {
            LOG_E("storage", "settings not saved: %s", err.c_str());
        }
    }
}

void App::hardwareSucceeded(crashguard::Feature &f, uint64_t pictures, const char *what) {
    if (crashguard::hardwareSucceeded(f, pictures)) {
        LOG_I("app", "crash guard, %s: a session of %llu pictures closed normally (%s)", what,
              (unsigned long long) pictures,
              pictures >= (uint64_t) crashguard::HW_STEADY_PICTURES ? "steady: its failures in a row are cleared"
                                                                   : "short: only its quiet ends are cleared");
        std::string err;
        if (!settingsStore.save(&err)) {
            LOG_E("storage", "settings not saved: %s", err.c_str());
        }
    }
}

void App::applyKeyboardLayout() {
    keyboard.setLayout(kbd::layoutFor(settingsStore.get().keyboardLayout, settingsStore.get().language));
}

void App::applyLanguage(bool rebuildScreens) {
    i18n::setLanguage(i18n::fromCode(settingsStore.get().language));
    applyKeyboardLayout();   // "auto" follows the language
    LOG_I("app", "UI language changed to %s", i18n::code(i18n::language()));
    ui2::restartGlyphs();
    if (rebuildScreens) {
        // every screen builds its labels when it is created: start over at the root, back in Settings
        replaceAll(currentSession.connected || currentSession.offline ? screens::makeHome(*this) : firstScreen());
        push(screens::makeSettings(*this));
    }
}

void App::applyTheme(bool rebuildScreens, bool themesPage) {
    const Settings &set = settingsStore.get();
    const int face = (int) theme::look().face;
    theme::wear(palette::lookIndex(set.theme.c_str()), palette::toneIndex(set.themeTone(set.theme).c_str()),
                set.themeAccent ? theme::OWN_ACCENT : palette::accentIndex(set.accentColor.c_str()));
    ui::setTitleFace((int) theme::look().face);
    if (rebuildScreens && face != (int) theme::look().face) {
        ui2::restartGlyphs();
    }
    setClearColor(theme::background());
    LOG_I("app", "theme: %s, colour: %s, accent: %s", theme::look().key,
          theme::toneIndex() < 0 ? "own" : palette::TONES[theme::toneIndex()].key, theme::accentPreset().key);
    if (sideMenu != nullptr) {          // these outlive the screens
        sideMenu->recolour();
        toastText->setColor(theme::textPrimary());
    }
    if (rebuildScreens) {
        replaceAll(currentSession.connected || currentSession.offline ? screens::makeHome(*this) : firstScreen());
        push(screens::makeSettings(*this, screens::SettingsPage::Appearance));
        if (themesPage) {
            push(screens::makeThemes(*this));
        }
    }
}

double App::now() const {
    return clockx::monotonic();
}

void App::requestRedrawAt(double when) {
    if (redrawAt <= 0 || when < redrawAt) {
        redrawAt = when;
    }
}

void App::toast(const std::string &message, ToastKind kind) {
    toastText->setText(message);
    const float w = std::round(std::max(280.0f, toastText->width() + 2 * 40));   // as wide as its text
    // one line: the box of 76 px; more: as tall as the text with the same margins
    const float textH = toastText->height();
    const float oneLine = toastText->lineHeight();
    const float h = textH <= oneLine * 1.5f ? 76.0f : std::round(textH + 2 * 20);
    toastText->setPosition(toastText->getPosition().x,
                           h == 76.0f ? ui::Label::centerOffset(theme::BODY, 76) : 20.0f);
    toastBox->setSize(w, h);
    toastBox->setOrigin(Origin::Top);
    toastBox->setPosition(theme::SCREEN_W / 2, 44.0f);
    toastText->setAlign(ui::Align::Center, w);
    toastBox->setFillColor(kind == ToastKind::Error ? theme::dangerSurface() : kind == ToastKind::Success
                                                                         ? theme::successSurface()
                                                                         : theme::surfaceElevated());
    toastBox->setShown(true);        // on its way out: it comes back
    toastUntil = now() + 3.5;
    requestRedraw();
}

void App::push(Screen *screen) {
    pendingOps.emplace_back(0, screen);
    requestRedraw();
}

void App::pop() {
    pendingOps.emplace_back(1, nullptr);
    requestRedraw();
}

void App::replaceAll(Screen *screen) {
    pendingOps.emplace_back(2, screen);
    requestRedraw();
}

void App::applyNavigation() {
    std::vector<std::pair<int, Screen *>> ops;
    ops.swap(pendingOps);
    const int before = top() != nullptr && !top()->isModal() ? top()->navSection() : 0;   // the section left
    for (auto &op: ops) {
        if (op.first == 0) {
            if (top()) {
                top()->onPause();
            }
            flight->leave(top(), false, now());
            comeIn(op.second, op.second, before);
            screenLayer->add(op.second);
            stack.push_back(op.second);
            LOG_V("nav", "push %s", op.second->name());
            op.second->onEnter();
            noConfirmUntil = now() + ui2::OpenGuard::SECONDS;
        } else if (op.first == 1) {
            if (stack.empty()) {
                continue;
            }
            Screen *s = stack.back();
            flight->leave(s, true, now());
            stack.pop_back();
            screenLayer->remove(s);
            graveyard.push_back(s);
            LOG_V("nav", "pop %s", s->name());
            if (top()) {
                top()->onResume();
            }
            if (top() != nullptr && !s->isModal()) {
                comeIn(top(), s, before);
            }
        } else {
            for (auto *s: stack) {
                screenLayer->remove(s);
                graveyard.push_back(s);
            }
            stack.clear();
            screenLayer->add(op.second);
            stack.push_back(op.second);
            LOG_V("nav", "replace all with %s", op.second->name());
            op.second->onEnter();
        }
    }
    if (!ops.empty()) {
        updateVisibility();
    }
}

void App::updateVisibility() {
    bool visible = true;
    for (int i = (int) stack.size() - 1; i >= 0; i--) {
        stack[(size_t) i]->setVisibility(visible ? Visibility::Visible : Visibility::Hidden);
        if (visible && !stack[(size_t) i]->isModal()) {
            visible = false;  // screens below an opaque screen are not drawn
        }
        if (visible && stack[(size_t) i]->coversBelow() && (i == 0 || !stack[(size_t) i - 1]->ticksUnderModal())) {
            visible = false;
        }
    }
}

void App::onUpdate() {
    C2DRenderer::onUpdate();  // libcross2d input polling + children updates (text geometry)
    if (!inDrawPass) {
        logic();
    }
}

void App::logic() {
    loopwatch::mark(loopwatch::INPUT);   // NG13-FIX2: libcross2d's update before this
    double t = now();

    // screens popped during the previous frame are deleted here, outside any of their callbacks
    for (auto *s: graveyard) {
        delete s;
    }
    graveyard.clear();

    if (getInput()->getKeys(0) & EV_QUIT) {
        LOG_I("app", "quit event");
        running = false;
        return;
    }

    // libcross2d opens pads only at startup: pick up a controller connected later
    void *joystick = getInput()->getPlayer(0)->data;
    if (joystick == nullptr) {
        if (ownPad == nullptr && t >= nextPadProbe) {
            nextPadProbe = t + 2.0;
            SDL_JoystickUpdate();
            if (SDL_NumJoysticks() > 0) {
                ownPad = SDL_JoystickOpen(0);
                LOG_I("input", "controller connected after startup: %s", ownPad ? "opened" : SDL_GetError());
            }
        }
        joystick = ownPad;
    }
    if (!clockChecked && t >= CLOCK_CHECK_AT) {
        // on the console the UI clock must follow the process time (wall clock), not the CPU clock
        clockChecked = true;
        LOG_I("clock", "after %.0f s: %s", CLOCK_CHECK_AT, clockx::clockReport().c_str());
    }
    input.update(joystick, t);
    if (shoulderWalk.walking() && !input.held(shoulderButton)) {
        finishShoulderWalk();   // NEXT1-FIX1: the held L1 / R1 was let go: the highlighted destination opens
    }
    const std::vector<InputEvent> *pressed = &input.events();
#ifdef PS4IPTV_ENGINEERING
    if (measurement != nullptr) {   // the measurement presses the buttons; the viewer's Circle ends it
        measurement->watch(*pressed);
        pressed = &measurement->next(t);
    }
#endif
    actions::DeviceTracker &device = actions::tracker();
    const unsigned deviceGen = device.generation();
    for (const auto &e: *pressed) {
        device.controllerInput();   // a real press / repeat: the hints follow the controller
        if (menuInput(e)) {
            requestRedraw();
            continue;
        }
        if ((e.button == PadButton::L1 || e.button == PadButton::R1) && switchSection(e.button == PadButton::L1 ? -1 : 1,
                                                                                         e.repeat)) {
            requestRedraw();
            continue;   // §15: the tab row's L1 / R1, before the page
        }
        if (top()) {
            top()->handleInput(e);
        }
        requestRedraw();
    }
    // the physical keyboard after the controller; both always work. A key that opens / closes a screen (typing on
    // a source field opens its keyboard) holds the keys after it until that screen is on top: they belong to it.
    if (!startup::tracker().started()) {
        startup::tracker().stage(startup::KEYBOARD);   // the first reads of the keyboard library: still its stage
    }
    const std::vector<kbd::Event> &keys = keyboard.poll(t);
    if (!startup::tracker().started()) {
        startup::tracker().stage(startup::MAIN_LOOP);
    }
    for (const auto &k: keys) {
        device.keyboardInput();     // a real key: the hints follow the keyboard
        if (heldKeys.size() < 64) {   // bounded: a screen that never settles cannot make it grow
            heldKeys.push_back(k);
        }
    }
    device.keyboardConnected(keyboard.connected());   // unplugged: back to the controller's hints
    if (device.generation() != deviceGen) {
        LOG_I("input", "hints follow the %s", device.active() == actions::Device::Keyboard ? "keyboard" : "controller");
        ui::HintBar::refreshAll();
        for (auto *s: stack) {
            s->onInputDeviceChanged();
        }
        requestRedraw();
    }
    size_t used = 0;
    while (used < heldKeys.size() && pendingOps.empty()) {
        onKey(heldKeys[used++]);
        requestRedraw();
    }
    heldKeys.erase(heldKeys.begin(), heldKeys.begin() + (long) used);

    loopwatch::mark(loopwatch::SCREENS);
    if (jobSystem.pump() > 0) {
        requestRedraw();
    }
    tickFavoriteTitles(t);
    tickDownloadLinks();
    applyPendingPlaylist();   // a refreshed playlist waiting for the live player to close
    // NG25: a subtitle check reads a film's file only while no stream is open and no download transfers
    subtitleCheck.update(player.state() != PlaybackState::Idle || (downloadManager && downloadManager->playbackActive()),
                         downloadManager && !downloadManager->live().key.empty(), t);
    loopwatch::mark(loopwatch::JOBS);
    if (imageLoader.update(t)) {
        requestRedraw();  // logos became available (at most two new textures per frame)
    }
    loopwatch::mark(loopwatch::IMAGES);
#ifdef PS4IPTV_HWDEC_VALIDATED
    v7hw::pump();
#endif
    loopwatch::mark(loopwatch::NATIVE);
    player.update(t);  // mpv events are drained every frame, whichever screen is on top
    loopwatch::mark(loopwatch::PLAYER);
    if (top()) {
        top()->tick(t);
        // screens visible under modal screens that need their frame logic (the player under the choice picker)
        for (int i = (int) stack.size() - 2; i >= 0 && stack[(size_t) i + 1]->isModal(); i--) {
            if (stack[(size_t) i]->ticksUnderModal()) {
                stack[(size_t) i]->tick(t);
            }
        }
    }
    if (toastBox->isVisible() && t > toastUntil) {
        toastBox->setShown(false);
        requestRedraw();
    }
    if (t >= nextClockTick) {
        nextClockTick = t + 1.0;   // the navigation's clock on every page (drawn at the next redraw, at most 1 s later)
        ui2::setClocks(clockx::localTime());
    }
    applyNavigation();
    tickInterface(t);
    loopwatch::mark(loopwatch::SCREENS);
}

bool App::switchSection(int dir, bool repeat) {
    Screen *s = top();
    if (repeat) {
        // NEXT1-FIX1: a held L1 / R1 walks the navigation's highlight (homenav::ShoulderWalk), whatever page the
        // press opened (an icon page's own L1 / R1 never sees the repeats of a walk); opened when let go
        if (!shoulderWalk.walking()) {
            return s != nullptr && !s->isModal() && s->navSection() != 0;   // taken: never the page's own L1 / R1
        }
        const std::vector<screens::Section> dest = screens::destinations();
        if (s == nullptr || s->isModal() || !pendingOps.empty() || dest.empty()) {
            finishShoulderWalk();
            return false;
        }
        if (shoulderWalk.step(dir, (int) dest.size())) {
            const int at = shoulderWalk.highlighted();
            showSideMenu(at);   // the walk is seen in the side menu
            return true;
        }
        return true;
    }
    // NEXT2 §5 (owner): L1 / R1 are the global navigation on every top-level page, the icon pages too (Search,
    // Favorites, Downloads, Settings), whatever has the focus; their own tabs / filters / categories are L2 / R2
    if (s == nullptr || s->isModal() || s->navSection() == 0 || !pendingOps.empty()) {
        return false;
    }
    stepDestination(dir);   // false at the first / last destination: nothing further (taken: never the page's own)
    return true;
}

bool App::stepDestination(int dir) {
    Screen *s = top();
    if (s == nullptr || s->isModal() || s->navSection() == 0 || !pendingOps.empty()) {
        return false;
    }
    const std::vector<screens::Section> dest = screens::destinations();
    const int to = homenav::sectionStep(dest, (screens::Section) s->navSection(), dir);
    if (to < 0) {
        return false;   // -1: the first / last destination; -2: not one
    }
    const int from = s->navSection();
    if (!openDestination(to)) {
        return false;
    }
    LOG_I("nav", "%s: destination %d -> %d", dir < 0 ? "L1" : "R1", from, (int) dest[(size_t) to]);   // i18n-exempt
    // the press opened the neighbour; held, the repeats walk on from it (App::switchSection)
    const PadButton b = dir < 0 ? PadButton::L1 : PadButton::R1;
    if (input.held(b)) {
        shoulderWalk.start(to, dir);
        shoulderButton = b;
    }
    return true;
}

bool App::openDestination(int index) {
    const std::vector<screens::Section> dest = screens::destinations();
    if (index < 0 || index >= (int) dest.size()) {
        return false;
    }
    int home = -1;
    for (int k = (int) stack.size() - 1; k >= 0; k--) {
        if (stack[(size_t) k]->topSection() == (int) screens::Section::Home) {
            home = k;
            break;
        }
    }
    if (home < 0) {
        return false;
    }
    const screens::Section target = dest[(size_t) index];
    if (target == screens::Section::Source) {
        showSideMenu(index);   // no page: the menu waits on it (Cross opens the source selector)
        return true;
    }
    Screen *page = target == screens::Section::Home ? nullptr : screens::destinationPage(*this, target);
    if (page == nullptr && target != screens::Section::Home) {
        return false;
    }
    for (int k = (int) stack.size() - 1; k > home; k--) {
        pop();
    }
    if (page != nullptr) {
        push(page);
    }
    return true;
}

void App::finishShoulderWalk() {
    if (!shoulderWalk.walking()) {
        return;
    }
    const int to = shoulderWalk.release();
    const std::vector<screens::Section> places = screens::destinations();
    const int seen = sideMenu->focused();
    if (sideMenu->isOpen() && !(seen >= 0 && seen < (int) places.size() && places[(size_t) seen] == screens::Section::Source)) {
        sideMenu->close(now());
    }
    Screen *s = top();
    if (to >= 0 && s != nullptr && !s->isModal() && pendingOps.empty()) {
        const int from = s->navSection();
        if (openDestination(to)) {
            LOG_I("nav", "%s held: destination %d -> %d", shoulderButton == PadButton::L1 ? "L1" : "R1", from,   // i18n-exempt
                  (int) screens::destinations()[(size_t) to]);
        }
    }
    requestRedraw();
}

void App::onKey(const kbd::Event &k) {
    Screen *s = top();
    if (sideMenu->isOpen()) {
        InputEvent m;
        if (actions::route(k, ui::HintBar::declared(sideMenu), m)) {
            menuInput(m);
        }
        return;
    }
    if (s == nullptr || s->handleKey(k)) {
        return;
    }
    // not taken by the screen: the controller button that means the same - a universal key (navigation everywhere)
    // or a shortcut of an action this screen offers (its hint bars), never a hidden one (platform/input_actions.h)
    InputEvent e;
    if (actions::route(k, ui::HintBar::declared(s), e)) {
        if ((e.button == PadButton::L1 || e.button == PadButton::R1) && switchSection(e.button == PadButton::L1 ? -1 : 1)) {
            return;   // §15: Tab / Shift+Tab on a section's page, as L1 / R1
        }
        if (menuInput(e)) {
            return;
        }
        s->handleInput(e);
    }
}

void App::showSideMenu(int focused) {
    const std::vector<screens::Section> dest = screens::destinations();
    std::vector<ui2::SideMenu::Entry> entries;
    int current = -1;
    const int here = top() != nullptr ? top()->navSection() : 0;
    for (size_t i = 0; i < dest.size(); i++) {
        ui2::SideMenu::Entry e;
        e.text = ui2::sectionName(dest[i]);
        e.icon = ui2::sectionIcon(dest[i]);
        if (dest[i] == screens::Section::Downloads) {
            const int running = downloadManager->totals().active;
            e.note = running > 0 ? std::to_string(running) : "";
        }
        current = (int) dest[i] == here ? (int) i : current;
        entries.push_back(e);
    }
    if (entries.empty()) {
        return;
    }
    sideMenu->open(entries, (int) screens::tabSections().size(), dest.back() == screens::Section::Source, current,
                   focused >= 0 ? focused : std::max(0, current), now());
    requestRedraw();
}

void App::openSideMenu() { showSideMenu(-1); }

void App::goFromMenu(int index) {
    const std::vector<screens::Section> dest = screens::destinations();
    if (index < 0 || index >= (int) dest.size() || top() == nullptr) {
        return;
    }
    sideMenu->close(now());
    if (dest[(size_t) index] == screens::Section::Source) {
        // as before: the source selector opens over Home (its Back keeps the source)
        if (top()->topSection() == (int) screens::Section::Home || openDestination(0)) {
            push(screens::makeSourceSwitcher(*this));
        }
        return;
    }
    if ((int) dest[(size_t) index] != top()->navSection()) {
        openDestination(index);
    }
}

bool App::menuInput(const InputEvent &e) {
    lastPress = now();
    if (e.button == PadButton::Cross && !e.repeat && lastPress < noConfirmUntil) {
        return true;   // a second press meant for the page before
    }
    if (!sideMenu->isOpen()) {
        Screen *s = top();
        if (e.button != PadButton::Left || e.repeat || s == nullptr || s->isModal() || s->navSection() == 0
            || !pendingOps.empty() || !s->atLeftEdge()) {
            return false;
        }
        s->onMenu();
        openSideMenu();
        return true;
    }
    switch (e.button) {
        case PadButton::Up:
        case PadButton::Down:
            sideMenu->step(e.button == PadButton::Up ? -1 : 1);
            return true;
        case PadButton::L1:
        case PadButton::R1: {
            if (e.repeat) {
                return !shoulderWalk.walking();   // a held button's walk goes on (switchSection)
            }
            // from the place that is highlighted: at the page's own place, its neighbour, as with the menu closed
            const int dir = e.button == PadButton::L1 ? -1 : 1;
            const int to = sideMenu->focused() + dir;
            if (to >= 0 && to < (int) screens::destinations().size()) {
                if (screens::destinations()[(size_t) to] == screens::Section::Source) {
                    sideMenu->focus(to);
                } else {
                    goFromMenu(to);
                }
                if (input.held(e.button)) {
                    shoulderWalk.start(to, dir);
                    shoulderButton = e.button;
                }
            }
            return true;
        }
        case PadButton::Cross:
            if (!e.repeat) {
                goFromMenu(sideMenu->focused());
            }
            return true;
        case PadButton::Right:
        case PadButton::Circle:
            if (!e.repeat) {
                sideMenu->close(now());
            }
            return true;
        default:
            return true;   // the page below has no focus while the menu is open
    }
}

// a page on its way in (ui2/layer.h). Section to section: from the side the menu's order says; a page opened from
// another from the right, back from the left; with a picture on its way (Flight) the page only appears around it
void App::comeIn(Screen *page, const Screen *cause, int before) {
    const Screen::Arrival how = page->arrival();
    if (!ui::smoothScrolling() || how == Screen::Arrival::None) {
        return;
    }
    if (how == Screen::Arrival::Rise) {
        page->arrive(0, 24, ui2::PANEL, false);
    } else if (how == Screen::Arrival::Panel) {
        page->arrive(120, 0, ui2::PANEL, false);
    } else if (before != 0 && page->navSection() != 0) {
        if (before == page->navSection() && page != cause) {
            return;
        }
        const std::vector<screens::Section> places = screens::destinations();
        const auto at = [&places](int s) { return std::find(places.begin(), places.end(), (screens::Section) s) - places.begin(); };
        page->arrive(at(page->navSection()) < at(before) ? -44.0f : 44.0f, 0, ui2::PANEL, true);
    } else if (flight->wanting()) {
        page->arrive(0, 0, ui2::Flight::OPEN, false);
    } else {
        page->arrive(page == cause ? 44.0f : -44.0f, 0, ui2::PANEL, false);
    }
}

void App::draw(c2d::VertexArray *shape, const c2d::Transform &transform, c2d::Texture *texture) {
    const ui2::Layer &layer = ui2::Layer::current();
    if (shape != nullptr && !layer.plain()) {
        ui2::smooth::shift(*shape, transform, texture, layer, [this](c2d::VertexArray *v, const c2d::Transform &t, c2d::Texture *x) {
            drawShape(v, t, x);
        });
        return;
    }
    drawShape(shape, transform, texture);
}

void App::drawShape(c2d::VertexArray *shape, const c2d::Transform &transform, c2d::Texture *texture) {
    if (shape == nullptr
        || !ui2::smooth::draw(*shape, transform, texture, [this](c2d::VertexArray *v, const c2d::Transform &t, c2d::Texture *x) {
               C2DRenderer::draw(v, t, x);
           })) {
        C2DRenderer::draw(shape, transform, texture);
    }
}

void App::tickInterface(double t) {
    if (sideMenu->isOpen() && (top() == nullptr || top()->isModal() || top()->navSection() == 0)) {
        sideMenu->close(t, true);   // something else came on top
    }
    if (sideMenu->tick(t)) {
        requestRedraw();
    }
    flight->arrive(top(), now());   // the page on top may just have been built: from now, not from this pass's start
    if (flight->tick(now())) {
        requestRedraw();
    }
    const bool moving = sideMenu->moving(t) || flight->moving(t) || ui::scrolling(t) || t - lastPress < 0.1 || (top() != nullptr && top()->animating());
    if (ui2::pictures().tick(t, moving)) {
        const ui2::DeferredFree::Stats &d = ui2::pictures().stats();
        LOG_V("ui2", "pictures given back: %llu in %llu batches", (unsigned long long) d.freed, (unsigned long long) d.batches);
    }
    if (splash != nullptr) {
        ui2::prepareGlyphs(0.003);
    }
    Screen *page = top();
    const bool downloading = downloadManager && !downloadManager->live().key.empty();
    const bool streaming = player.state() != PlaybackState::Idle || (downloadManager && downloadManager->playbackActive());
    // UI7: what the stream leaves of the connection (http.h): all of it is the stream's until it plays with a reserve
    const bool rolling = player.state() == PlaybackState::Playing || player.state() == PlaybackState::Paused;
    http::setLine(!streaming ? http::Line::Free
                  : rolling && player.info().cacheSeconds >= (livePlayback ? 2 : 10) ? http::Line::Shared : http::Line::Needed);
    bool ahead = page != nullptr && splash == nullptr && !page->isModal() && page->navSection() != 0;
#ifdef PS4IPTV_ENGINEERING
    ahead = ahead && measurement == nullptr;
#endif
    picturesAhead->tick(t, page, moving, streaming, downloading, ahead);
    // UI7: a living theme's light; it rests while a film plays and when nobody is there
    if (ui2::Living::get().tick(t, streaming || splash != nullptr || t - lastPress > 300)) {
        requestRedraw();
    }
#ifdef PS4IPTV_ENGINEERING
    if (measurement != nullptr && measurement->done()) {
        measurement.reset();
    }
#endif
}

void App::applyInterface() {
    sideMenu->close(now(), true);
    replaceAll(currentSession.connected || currentSession.offline ? screens::makeHome(*this) : firstScreen());
    push(screens::makeSettings(*this));
}

#ifdef PS4IPTV_ENGINEERING
void App::startInterfaceMeasurement() {
    if (measurement == nullptr) {
        measurement.reset(new ui2::Measure(*this));
    }
}
#endif

static_assert(crashguard::SYSTEM_UI == exitflow::SystemUi, "one label");   // i18n-exempt: a compile-time check

// NG17-FIX3: the system's interface over V7 (PS button: home screen, quick menu; or V7 in the background). Its
// changes are logged; the lifecycle trace carries it as exitflow::SystemUi, so the next start can tell a close from
// the system menu (the process is ended without any signal) from an unexpected end (app/crash_guard.h).
bool App::systemUiNow(double t) {
    const sysinfo::SystemUi ui = sysinfo::systemUi();
    const bool on = ui.known && (ui.overlaid || ui.background);
    if (ui.known != systemUiKnown || on != systemUiOn) {
        LOG_I("lifecycle", "system interface: %s (status rc 0x%08x, overlaid %d, background %d, events %d) at %.1f s",
              !ui.known ? "unknown" : on ? "over V7" : "V7 in front", (unsigned) ui.rc, ui.overlaid, ui.background,
              ui.events, t);
        const bool changed = on != systemUiOn;
        systemUiKnown = ui.known;
        systemUiOn = on;
        if (changed) {
            // the next change can be the end of the process (a close, "Turn off PS4"): the open screens write what
            // must survive (the film's exact position) and pause their work; the log is on disk before going on
            for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                (*it)->onSystemUi(on);
            }
            diag::flush();
            // NEXT4 §9: V7 in front again: what changed in the account meanwhile (stremio-web: window focus).
            // NATIVE6: whichever source is open (a signed-in account only: syncStremio)
            if (!on) {
                const iptv::Profile *source = StremioAccount::findSource(profileStore);
                if (source != nullptr && source->stremioSignedIn()) {
                    syncStremio(stremiosync::Reason::Foreground);
                }
            }
        }
    }
    return on;
}

void App::run() {
    double nextLifecycleContext = 0;
    LOG_I("app", "main loop running");
    startup::tracker().stage(startup::MAIN_LOOP);
    while (running) {
        if (exitflow::requested()) {
            LOG_I("lifecycle","system close request signal=%d; main owns teardown",exitflow::requestedSignal());
            running=false; break;
        }
        [[maybe_unused]] const double passFrom = now();
        loopwatch::beginPass();   // NG13-FIX2: where a long pass spends its time (player/loop_watch.h)
        c2d::Renderer::flip(false, true);  // input + logic only, no GPU work
        if (!running) {
            break;
        }
        double t = now();
        if (t >= nextLifecycleContext) {
            nextLifecycleContext = t + 0.25;   // labels the lifecycle trace (platform/termination.h); written on change
            // NG16-FIX1: and the work the crash guards judge at the next start (app/crash_guard.h)
            const hwdec::Status hs = hwdec::Broker::get().status();
            const bool stopped = hs.lastReason == hwdec::Reason::Disabled && settingsStore.get().hwDecode;
            const bool session = hs.active && !stopped;
            if (hwSessionSeen && !hs.active && !stopped && hs.sessionPictures > 0) {
                // NATIVE6: a steady session (300 pictures) clears hardware decoding's failures in a row
                hardwareSucceeded(settingsStore.get().hwGuard, hs.sessionPictures, "hardware decoding");   // i18n-exempt: log text
                if (hwSessionExtended) {
                    hardwareSucceeded(settingsStore.get().extGuard, hs.sessionPictures, "extended hardware decoding");   // i18n-exempt: log text
                }
            }
            hwSessionSeen = session;
            hwSessionExtended = session && hs.extended;
            exitflow::context((settingsStore.get().hwDecode ? exitflow::HardwareSetting : 0u)
                              | (hs.loaded ? exitflow::NativeModules : 0u)
                              | (downloadManager->playbackActive() ? exitflow::VideoPlayer : 0u)
                              | (session ? exitflow::HardwareSession : 0u)
                              | (session && hs.sessionPictures >= 300 ? exitflow::HardwareSteady : 0u)
                              | (stopped ? exitflow::HardwareStopped : 0u)
                              | (session && hs.extended ? exitflow::ExtendedSession : 0u)
                              | (enhanceMarked ? exitflow::Processing : 0u)
                              | (enhanceMarked && t - enhanceMarkedAt >= 10 ? exitflow::ProcessingSteady : 0u)
                              | (gpuMarked ? exitflow::GpuDrawing : 0u)
                              | (gpuMarked && t - gpuMarkedAt >= 10 ? exitflow::GpuSteady : 0u)
                              | (systemUiNow(t) ? exitflow::SystemUi : 0u));
        }
        if (splash != nullptr) {
            splash->tick(t);
            if (splash->finished()) {
                delete splash;   // leaves the renderer's children
                splash = nullptr;
                requestRedraw();
                gpuAutoAt = t + GPU_AUTO_CHECK_AFTER;   // NATIVE6
                stremioStartAt = t + STREMIO_START_SYNC_AFTER;   // NATIVE6
            }
        }
        tickGpuAutoCheck(t);   // NATIVE6: this console's graphics processor check, by itself
        // NATIVE6: the video turned out larger than 1080p (or went back to Original): the processing and the drawing go
        // (Validation's steps as the product: only those that allow 4K smoothing keep the drawing for it)
        if (enhance::Control::get().largeOriginalNow() != largeOriginalApplied
            || enhance::Control::get().sourceSizeChecked() == sizePendingApplied) {
            if (diagnosticActive) {
                largeOriginalApplied = enhance::Control::get().largeOriginalNow();
                sizePendingApplied = !enhance::Control::get().sourceSizeChecked();
                applyGpuDrawing(diagnosticGpu && !largeOriginalApplied && (!sizePendingApplied || gpuMarked));
            } else {
                applyEnhancement();
            }
        }
        // NATIVE6: a signed-in Stremio account is synced at every start, whichever source opens (the Stremio
        // source's own opening asks it already: then this one joins or is skipped by stremiosync::decide)
        if (!stremioStartAsked && stremioStartAt > 0 && t >= stremioStartAt) {
            stremioStartAsked = true;
            const iptv::Profile *source = StremioAccount::findSource(profileStore);
            if (source != nullptr && source->stremioSignedIn()) {
                syncStremio(stremiosync::Reason::Startup);
            }
        }
        bool timed = redrawAt > 0 && t >= redrawAt;
        bool animating = splash != nullptr || ui::scrolling(t);
        animating = animating || sideMenu->moving(t) || flight->moving(t);
        for (int i = (int) stack.size() - 1; i >= 0 && !animating; i--) {
            animating = stack[(size_t) i]->animating();   // the top screen and those visible under modal ones
            animating = animating || stack[(size_t) i]->arriving();
            if (!stack[(size_t) i]->isModal()) {
                break;
            }
        }
        if (dirty || timed || animating || forceContinuousRedraw || t - lastDraw > KEEPALIVE_REDRAW) {
            dirty = false;
            if (timed) {
                redrawAt = 0;
            }
            inDrawPass = true;
            C2DRenderer::flip(true, false);  // draw + swap
#ifdef PS4IPTV_HWDEC_VALIDATED
            v7hw::afterSwap();
#endif
#if V7_NATIVE
            // the output counts its own vertical blanks; the app's passes are no longer one for each of them
            if (const double hz = native::screen::refreshHz(); hz > 0 && hz != nativeHz) {
                nativeHz = hz;
#else
            if (refreshMeter.swapped(now())) {
                const double hz = refreshMeter.hz();
#endif
                LOG_I("app", "screen refresh rate (measured): %.2f Hz", hz);
                enhance::Control::get().setScreenHz(hz);
#ifdef PS4IPTV_HWDEC_VALIDATED
                v7hw::setRefreshHz(hz);
#endif
            }
#if V7_NATIVE
            if (native::screen::drawAgain()) {
                requestRedraw();
            }
            if (const bool wanted = native::screen::hdrWanted(); wanted != hdrWanted) {   // the output refused HDR10
                hdrWanted = wanted;
                player.outputChanged();
            }
#endif
            inDrawPass = false;
            loopwatch::endPass();
            lastDraw = t;
#ifdef PS4IPTV_ENGINEERING
            if (measurement != nullptr) {
                measurement->passed(passFrom, now(), true);
            }
#endif
            startup::tracker().firstFrame();   // once: startup complete (the crash guard's state file says so)
        } else {
            SDL_Delay((Uint32) IDLE_SLEEP_MS);
#ifdef PS4IPTV_ENGINEERING
            if (measurement != nullptr) {
                measurement->passed(passFrom, now(), false);
            }
#endif
        }
    }
    LOG_I("app", "main loop ended");
    exitflow::boundary(exitflow::Stage::SaveProgress,true);
    // a movie / episode still open keeps its exact position (written synchronously)
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        (*it)->onAppExit();
    }
    saveLibrary();
    exitflow::boundary(exitflow::Stage::SaveProgress,false);
}

void App::favoriteChanged(iptv::ContentType type, const std::string &id, bool on, const std::string &name,
                          const std::string &poster) {
    if (!currentSession.profile.isStremioSource() || type == iptv::ContentType::Live) {
        return;
    }
    const bool movie = type == iptv::ContentType::Movie;
    if (favtitles::named(name, id)) {
        favoriteTitles.known[(movie ? "m" : "s") + id] = {name, poster};
    }
    const std::pair<std::string, std::string> title = titleKnown(type, id);
    StremioAccount::Title t;
    t.id = id;
    t.videoId = id;
    t.type = movie ? "movie" : "series";   // i18n-exempt: Stremio types
    t.name = title.first;
    t.poster = title.second;
    stremioAccount.favorite(t, on);
}

std::pair<std::string, std::string> App::titleKnown(iptv::ContentType type, const std::string &id) const {
    const bool movie = type == iptv::ContentType::Movie;
    auto at = favoriteTitles.known.find((movie ? "m" : "s") + id);
    if (at != favoriteTitles.known.end()) {
        return at->second;
    }
    if (movie) {
        const iptv::Movie *m = vodLibrary.movies().find(id);
        if (m != nullptr && favtitles::named(m->title, id)) {
            return {m->title, m->icon};
        }
    } else {
        const iptv::Series *s = vodLibrary.series().find(id);
        if (s != nullptr && favtitles::named(s->title, id)) {
            return {s->title, s->cover};
        }
    }
    const stremio_api::LibraryItem *i = stremioAccount.data().item(id);
    if (i != nullptr && favtitles::named(i->name, id)) {
        return {i->name, i->poster};
    }
    for (const HistoryEntry &h: libraryStore.history()) {
        if (h.type == type && (movie ? h.id : h.seriesId) == id && favtitles::named(movie ? h.name : h.seriesName, id)) {
            return {movie ? h.name : h.seriesName, h.icon};
        }
    }
    return {};
}

// true: something is still to be asked for
template<typename T>
bool App::showFavorites(const iptv::ItemCatalog<T> &list, iptv::ContentType type) {
    const bool movie = type == iptv::ContentType::Movie;
    std::vector<T> titles;
    std::string what = std::to_string(vodLibrary.listVersion(movie));
    bool more = false;
    for (const std::string &id: favtitles::lacking(list, libraryStore.favorites(type))) {
        const std::pair<std::string, std::string> title = titleKnown(type, id);
        if (!title.first.empty()) {
            titles.push_back(favtitles::title((const T *) nullptr, id, title.first, title.second));
            what += " " + id;
            continue;
        }
        const std::string key = (movie ? "m" : "s") + id;
        if (favoriteTitles.asked[key] >= 2 || favoriteTitles.asked.size() > 60 || vodLibrary.offline()) {
            continue;
        }
        more = true;
        if (vodLibrary.asking(key) || vodLibrary.glancing()) {
            continue;       // one at a time, and never in the way of what a page asked for
        }
        favoriteTitles.asked[key]++;
        if (movie) {
            vodLibrary.requestMovieInfo(currentSession.profile, id, true);
        } else {
            vodLibrary.requestSeriesInfo(currentSession.profile, id, false, true);
        }
    }
    if (!titles.empty() && what != favoriteTitles.joined[movie ? 0 : 1]) {
        if (!vodLibrary.join(std::move(titles))) {
            return true;
        }
        favoriteTitles.joined[movie ? 0 : 1] = what;
    }
    return more;
}

void App::tickDownloadLinks() {
    dl::Item item;
    if (!linkDesk.take(item)) {
        return;
    }
    const iptv::Profile *source = StremioAccount::findSource(profileStore);
    if (source == nullptr) {
        linkDesk.answer(item.key, dl::Link());
        return;
    }
    LOG_I("downloads", "%s: the add-ons are asked for its address", item.fileName.c_str());
    downloadLinkToken.cancel();
    auto done = std::make_shared<bool>(false);
    downloadLinkToken = stremioService.streams(*source, item.kind == dl::Kind::Episode, item.contentId,
                                               [this, item, done](const StremioService::StreamsUpdate &u) {
        if (*done || !linkDesk.waiting(item.key)) {
            return;
        }
        const sources::StreamOption *found = nullptr;
        int best = 0;
        for (const auto &o: u.options) {
            const int m = linkdesk::savable(o) ? linkdesk::match(item.link, o) : 0;
            if (m > best) {
                best = m;
                found = &o;
            }
        }
        if (best == 2 || (u.done && found != nullptr)) {
            *done = true;
            linkDesk.answer(item.key, linkdesk::linkOf(*found));
        } else if (u.done) {
            *done = true;
            dl::Link none;
            none.gone = !u.addons.empty() && u.tally.failed == 0;     // an add-on that did not answer may have it
            linkDesk.answer(item.key, none);
        }
    }, StremioService::Asking::Fresh);
}

void App::tickFavoriteTitles(double t) {
    if (t < favoriteTitles.at) {
        return;
    }
    favoriteTitles.at = t + 0.5;
    if (!currentSession.profile.isStremioSource() || libraryStore.profileId() != iptv::ADDON_LIBRARY_ID
        || player.state() != PlaybackState::Idle
        || (favoriteTitles.vodSeen == vodLibrary.generation() && favoriteTitles.librarySeen == libraryStore.generation())) {
        return;
    }
    const unsigned vod = vodLibrary.generation(), library = libraryStore.generation();
    bool more = false;
    for (const bool movies: {true, false}) {
        const SectionStatus &st = movies ? vodLibrary.movieStatus() : vodLibrary.seriesStatus();
        if (st.status == CatalogStatus::Ready) {
            more |= movies ? showFavorites(vodLibrary.movies(), iptv::ContentType::Movie)
                           : showFavorites(vodLibrary.series(), iptv::ContentType::Series);
        }
    }
    std::vector<std::pair<iptv::ContentType, std::string>> nameless;
    for (const auto &i: stremioAccount.data().library) {
        if (i.name.empty() && stremio_api::inLibrary(i) && (i.type == "movie" || i.type == "series")) {   // i18n-exempt: Stremio types
            nameless.push_back({i.type == "movie" ? iptv::ContentType::Movie : iptv::ContentType::Series, i.id});   // i18n-exempt
        }
    }
    for (const auto &n: nameless) {
        const std::pair<std::string, std::string> title = titleKnown(n.first, n.second);
        stremioAccount.complete(n.second, title.first, title.second);
    }
    if (!more) {
        favoriteTitles.vodSeen = vod;
        favoriteTitles.librarySeen = library;
    }
}

// ------------------------------------------------------------------ NEXT4 §9: the Stremio account, asked in one place
void App::syncStremio(stremiosync::Reason reason, std::function<void(const StremioSyncResult &)> done) {
    const iptv::Profile *source = StremioAccount::findSource(profileStore);
    if (source == nullptr || !source->stremioSignedIn()) {
        if (source != nullptr && !stremioUnsignedLogged) {
            stremioUnsignedLogged = true;   // once a run: the add-ons saved here are all V7 has
            LOG_I("stremio", "account: the Stremio source is not signed in: add-ons installed, removed or reconfigured "
                             "on another device cannot reach V7 (sign in under Stremio account)");
        }
        if (done) {
            StremioSyncResult r;
            r.ok = false;
            done(r);
        }
        return;
    }
    const double t = clockx::monotonic();
    const stremiosync::Decision d = stremiosync::decide(stremioSyncState, reason, t);
    if (d == stremiosync::Decision::Skip) {
        if (done) {
            StremioSyncResult r;
            r.signedIn = true;
            r.ok = stremioSyncState.failures == 0;
            done(r);
        }
        return;
    }
    if (done) {
        stremioSyncWaiters.push_back(std::move(done));
    }
    if (d == stremiosync::Decision::Join) {
        LOG_I("stremio", "account: %s: waits for the request on its way", stremiosync::reasonName(reason));
        return;
    }
    stremiosync::started(stremioSyncState, t);
    LOG_I("stremio", "account: asked (%s; last success %s)", stremiosync::reasonName(reason),
          stremioSyncState.lastSuccess < 0 ? "none in this run"
                                           : diag::format("%.0f s ago", t - stremioSyncState.lastSuccess).c_str());
    stremioAccount.open(source->id);
    const std::string sourceId = source->id;
    stremioSyncToken = stremioAccount.sync(source->password, [this, sourceId, reason](const StremioAccount::SyncOutcome &o) {
        finishStremioSync(sourceId, reason, o);
    });
}

void App::finishStremioSync(const std::string &sourceId, stremiosync::Reason reason,
                            const StremioAccount::SyncOutcome &o) {
    stremiosync::finished(stremioSyncState, o.ok, clockx::monotonic());
    StremioSyncResult r;
    r.asked = true;
    r.signedIn = true;
    r.ok = o.ok;
    r.signedOut = o.signedOut;
    r.message = o.message;
    r.addons = o.addons.size();
    r.library = o.library.size();
    const iptv::Profile *found = profileStore.find(sourceId);
    if (found != nullptr) {
        iptv::Profile profile = *found;
        stremioAccount.open(sourceId);
        stremioAccount.applySync(o, clockx::unixNow(), &r.added, &r.removed);
        if (o.signedOut) {
            // the session ended elsewhere: the add-ons added on this console still work
            stremioAccount.signOut(profile);
            profileStore.upsert(profile, clockx::unixNow());
            profileStore.save();
        } else {
            stremioAccount.setSession(profile.password);   // failed: the saved data, changes are sent next time
            if (o.ok && !o.email.empty() && o.email != profile.username) {
                profile.username = o.email;
                profileStore.upsert(profile, clockx::unixNow());
                profileStore.save();
            }
            if (o.ok && currentSession.profile.id == sourceId && libraryStore.profileId() == iptv::ADDON_LIBRARY_ID) {
                stremioAccount.applyLibrary(libraryStore);
            }
        }
    }
    LOG_I("stremio", "account (%s): %s; %d add-ons added, %d removed; %s", stremiosync::reasonName(reason),
          o.ok ? "answered" : o.signedOut ? "session ended" : "no answer, the saved add-ons are used",
          r.added, r.removed,
          o.ok ? "fresh" : diag::format("next automatic try in %.0f s or more",
                                         stremiosync::backoff(stremioSyncState.failures)).c_str());
    // a change in the background (not the source's opening, not the user's sync, which say it themselves)
    if (o.ok && (r.added > 0 || r.removed > 0) && reason != stremiosync::Reason::Startup
        && reason != stremiosync::Reason::Manual && reason != stremiosync::Reason::SignedIn
        && currentSession.profile.id == sourceId) {
        toast(i18n::tr("stremio.addons_changed", {std::to_string(r.added), std::to_string(r.removed)}), ToastKind::Info);
    }
    std::vector<std::function<void(const StremioSyncResult &)>> waiters;
    waiters.swap(stremioSyncWaiters);
    for (auto &w: waiters) {
        w(r);
    }
}

stremiosync::Freshness App::stremioFreshness() const {
    return stremiosync::freshness(stremioSyncState, stremioAccount.data().syncedAt, clockx::unixNow());
}
