// Application: renderer, frame loop with on-demand redraw, navigation stack and services.

#ifndef PS4IPTV_APP_APP_H
#define PS4IPTV_APP_APP_H

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "crash_guard.h"
#include "home_nav.h"
#include "m3u_service.h"
#include "source_service.h"
#include "stremio_account.h"
#include "link_desk.h"
#include "stremio_sync_policy.h"
#include "stalker_service.h"
#include "subtitle_check_service.h"
#include "screen.h"
#include "vod_library.h"
#include "xtream_service.h"
#include "../images/image_loader.h"
#include "../downloads/curl_transport.h"
#include "../downloads/download_manager.h"
#include "../iptv/catalog.h"
#include "../iptv/epg.h"
#include "../iptv/models.h"
#include "../network/jobs.h"
#include "../platform/input.h"
#include "../platform/keyboard.h"
#include "../platform/startup_state.h"
#include "../player/enhance/presets.h"
#include "../player/enhance/refresh.h"
#include "../player/gpu/gpu_gate.h"
#include "../player/gpu/painter.h"
#include "../player/gpu/warm_up.h"
#include "../player/playback.h"
#include "../storage/library_store.h"
#include "../storage/profile_store.h"
#include "../storage/smb_store.h"
#include "../storage/settings_store.h"
#include "../storage/stream_prefs.h"
#include "../ui/splash.h"

#ifndef APP_DATA_DIR   // the PC preview build (tests/ui-preview) uses its own folder
#if V7_NATIVE_TEST_TITLE
#define APP_DATA_DIR "/data/V7NATIVE/"   // the native test title: never writes to V7 Player's (native/first_start.h)
#else
#define APP_DATA_DIR "/data/PS4IPTV/"
#endif
#endif

namespace ui {
    class Label;
}

namespace torrent {
    class Engine;
}

namespace ui2 {
    class Appear;
    class SideMenu;
    class Flight;
    class Measure;
    class PicturesAhead;
}

// state of the signed-in profile (source)
struct Session {
    Session();

    unsigned serial;                             // differs for every sign-in: late callbacks check it
    bool connected = false;
    // the provider could not be reached at sign-in and the user continued with saved lists and downloads
    bool offline = false;
    iptv::Profile profile;
    iptv::AccountInfo account;
    bool httpsWarning = false;
    std::vector<iptv::Category> categories[3];   // indexed by iptv::ContentType
    bool categoriesLoaded[3] = {false, false, false};
    iptv::LiveCatalog live;
    bool liveLoaded = false;
    std::string liveNotice;                      // e.g. "showing the saved list"
    std::string learnedLiveFormat;               // Auto format: "ts"/"m3u8" that played after a fallback
    std::set<std::string> seenLanguages;         // track languages met in played files (offered in Settings)

    // the channel list changed (playlist refresh, the user playlists' groups): screens holding indices into `live`
    // rebuild
    unsigned liveGeneration = 0;
    // the user playlists changed while a live player held indices: their groups are rebuilt once it closes
    bool userGroupsPending = false;
    // live player screens open: they hold indices into `live`, so a refreshed playlist waits until they close
    int livePlayers = 0;
    // programme guide answers of this sign-in (the live player's guide panel asks one channel at a time)
    epg::Cache guide;
    // playlist sources
    m3u::Info playlist;                          // what the current list is (Playlist Info)
    bool playlistRefreshing = false;
    std::shared_ptr<iptv::LiveCatalog> pendingLive;   // refreshed list waiting for livePlayers == 0
    m3u::Info pendingPlaylist;
};

enum class ToastKind {
    Info,
    Success,
    Error
};

class App : public c2d::C2DRenderer {

public:

    App();

    // the hardware decoder step the previous run ended in ("" = none; hwdec/broker.h CRASH GUARD)
    const std::string &hwdecCrashStepAtStart() const { return hwdecCrashStep; }

    ~App() override;

    void run();

    void quit() { running = false; }

    // the renderer (SDL / OpenGL ES) could not start: the app shows nothing and exits (main.cpp)
    bool startupFailed() const { return failed; }

    // navigation (changes take effect between frames)
    void push(Screen *screen);

    void pop();

    void replaceAll(Screen *screen);

    Screen *top() const { return stack.empty() ? nullptr : stack.back(); }

    // §15 / NEXT2 §5: L1 (dir -1) / R1 (+1) on a top-level page (Screen::navSection: the tabs' pages and the icon
    // pages): the pages above Home close and the neighbouring destination opens. False when the top screen is not one.
    bool switchSection(int dir, bool repeat = false);

    // NEXT1-FIX1: the destination before (dir -1) / after (+1) the top page's (Screen::navSection) opens; Favorites
    // and Downloads call it past the ends of their own tabs. False when the top page is no destination or at an end.
    bool stepDestination(int dir);

    // every shape on its way to the screen: V7's have soft edges (ui2/smooth.h)
    void draw(c2d::VertexArray *shape, const c2d::Transform &transform, c2d::Texture *texture) override;
    void drawShape(c2d::VertexArray *shape, const c2d::Transform &transform, c2d::Texture *texture);

    // V7's side menu over the page on top (Left at the page's edge, Up on Home)
    void openSideMenu();

    // every screen is built again, back in Settings (the interface's measurement ended)
    void applyInterface();

#ifdef PS4IPTV_ENGINEERING
    // Settings > Advanced of an engineering build: ui2/measure.h
    void startInterfaceMeasurement();
#endif

    // onboarding, connect to the active profile, or the profile list
    Screen *firstScreen();

    // drawing
    void requestRedraw() { dirty = true; }

    void requestRedrawAt(double when);

    void toast(const std::string &message, ToastKind kind = ToastKind::Info);

    // services
    JobSystem &jobs() { return jobSystem; }

    ProfileStore &profiles() { return profileStore; }

    // NEXT1 P8: the saved network shares (SMB / NAS) of Local Media
    SmbStore &shares() { return smbStore; }

    SettingsStore &settings() { return settingsStore; }

    // §9: the settings a source plays with, its own over the global ones; "" = the signed-in source. Local files
    // (no source) play with the global settings: pass a profile id that is not a source's, or use settings().get()
    Settings sourceSettings(const std::string &profileId = "") {
        return settingsStore.get().forSource(profileId.empty() ? currentSession.profile.id : profileId);
    }

    XtreamService &xtream() { return xtreamService; }

    // sign-in, Live TV, Movies / Series of the source's type (Xtream or Stalker / MAG)
    SourceService &sources() { return sourceService; }

    StalkerService &stalker() { return stalkerService; }

    // NG27-FIX1: the Stremio source's account, add-ons and library (app/stremio_account.h)
    StremioAccount &stremio() { return stremioAccount; }

    // NEXT4 §9: the one place the Stremio account is asked (app/stremio_sync_policy.h): at most one request at a
    // time (a second caller waits for the same answer), automatic ones paced and backing off after failures. The
    // answer is applied here (add-ons, library, a session ended elsewhere) before `done` runs (main thread). `done`
    // also runs when nothing was asked (not signed in / fresh enough): asked = false then.
    struct StremioSyncResult {
        bool asked = false;        // a request was made for this call (or joined)
        bool signedIn = false;     // the Stremio source has a session
        bool ok = false;           // the account answered (asked) / the saved data is the account's (not asked)
        bool signedOut = false;    // the account ended the session: signed out here too
        int added = 0, removed = 0;
        size_t addons = 0, library = 0;
        std::string message;       // user-facing, when asked and !ok
    };

    void syncStremio(stremiosync::Reason reason, std::function<void(const StremioSyncResult &)> done = {});

    // the saved add-ons as the user is told about them (Stremio account screen)
    stremiosync::Freshness stremioFreshness() const;

    // a movie / series was added to / removed from Favorites: with the Stremio source signed in, its account's
    // library follows (no-op otherwise)
    // name and poster as the page showed them: the title need not be in any loaded list
    void favoriteChanged(iptv::ContentType type, const std::string &id, bool on, const std::string &name,
                         const std::string &poster);

    linkdesk::Desk &downloadLinks() { return linkDesk; }

    M3uService &m3u() { return m3uService; }

    // Movies / Series catalogs (lazy) and their detail caches
    VodLibrary &vod() { return vodLibrary; }

    Session &session() { return currentSession; }

    // a new sign-in starts: forgets the current source's session (pending playlist refreshes are dropped)
    void resetSession();

    // playlist sources: replaces the channel list now, or once no live player holds indices into it
    void setPlaylist(std::shared_ptr<iptv::LiveCatalog> catalog, const m3u::Info &info);

    // playlist sources: downloads the playlist again in the background. The list on screen is replaced only
    // by a valid new playlist; on failure it stays (manual: the outcome is toasted).
    void refreshPlaylist(bool manual);

    // stores a playlist source's channel count / status after a load (Profiles shows it)
    void notePlaylistLoaded(const std::string &profileId, int channels);

    // the user's playlists shown as Live TV groups (app/user_groups.h) are (re)built into the session's channel
    // list: after it loaded and after every change of a playlist / their order / visibility. Waits while a live
    // player holds indices into the list.
    void applyUserGroups();

    LibraryStore &library() { return libraryStore; }

    // the stream that played last per title / series (Stremio add-ons; app/stream_choice.h)
    StreamPrefs &streamPrefs() { return streamPrefsStore; }

    // what went wrong with the add-ons' streams lately (this app run only; app/stream_choice.h)
    streamchoice::Reliability &reliability() { return streamReliability; }

    Playback &playback() { return player; }

    // NATIVE6: NATIVE5-FIX6's "Retry hardware decoding" setting is gone: the crash guard brings hardware decoding back
    // by itself (crashguard::judgeHardware)

    // NG25: subtitle checks after a film stopped (app/subtitle_check_service.h)
    SubtitleCheckService &subtitleChecks() { return subtitleCheck; }

    ImageLoader &images() { return imageLoader; }

    // offline downloads (one transfer at a time on its own thread)
    dl::DownloadManager &downloads() { return *downloadManager; }

    // gives the download manager the current profiles (credentials stay in memory); call after every change
    // of the profile list
    void syncDownloadProfiles();

    // NG27: the torrent engine (torrent/engine.h; started by its first stream) and Settings' torrent rows applied to it
    torrent::Engine &torrents() { return *torrentEngine; }
    void applyTorrentSettings();

    // a video player opened / closed: active downloads pause meanwhile (playback stability first)
    void setPlaybackActive(bool active, bool live = false);

    // the video processing of the settings, now and for later videos; its crash marker while a player is open
    // the result of the console test's decoder pictures (player/hwdec/depth.h)
    static std::string depthFile();

    void applyEnhancement();

    // Settings > Internet speed, for the pictures and the lists (films take it at their next start)
    void applyConnection();

    // NG21: Settings' audio processing and audio delay, now and for later files (Playback::setAudioOptions)
    void applyAudio();

#if V7_NATIVE
    void applyHdrOutput();   // the native HDR10 output, automatic (NATIVE5: no setting)
    void setHdrOutput(int mode);   // 0 never, 1 automatic, 2 always (Validation steps only)
#endif

    void applyGpuDrawing(bool wanted);
    // gpu: motion smoothing draws on the graphics processor (the setting does not count here); gpuMotion: it searches
    // the motion there as well (NG9; as in playback, where it does whenever it draws)
    // NG18-FIX2: capture puts the processing in the chain even when nothing is processed (a capture step's "before")
    void setDiagnosticPlayback(bool active, int picture = 0, int smooth = 0, bool live = false, bool gpu = false,
                               bool gpuMotion = true, bool broadcast = false, bool capture = false);
    // NATIVE5-FIX4: a Validation step smooths a source larger than 1080p (the 4K 60 FPS steps); the step that checks
    // the setting's default sets it off. Taken by the next setDiagnosticPlayback(true, ...)
    void setDiagnosticLargeSmoothing(bool on) { diagLargeSmoothing = on; }

    // of the drawing on the graphics processor that runs, or of the last one
    gpu::PainterStats gpuDrawing() const;

    // NATIVE6: times the graphics processor's drawing was opened (each with its warm-up) since the start (Validation)
    uint64_t gpuDrawingOpens() const { return gpuOpens; }

    // ... and of its motion search
    gpu::MotionStats gpuMotion() const;

    gpu::RestoreStats gpuRestore() const;   // NG18 Picture Restoration on the graphics processor

    // ---- 1.0.1: the graphics processor on this console (player/gpu/gpu_gate.h, player/gpu/console_check.h)

    const gpugate::Decision &gpuGate() const { return gpuGateDecision; }

    gpugate::Console gpuConsole() const;

    bool gpuCheckRunning() const { return gpuChecking; }

    // changes whenever the decision or the check's state changes (Settings reloads its row)
    unsigned gpuGateGeneration() const { return gpuGateGen; }

    // NATIVE6: starts this console's check (the app's own choice: tickGpuAutoCheck; Validation's engineering step).
    // false: not now (a video plays, a check runs, this console needs none, or its marker could not be written)
    bool startGpuCheck();

    // NATIVE6: the parts the processor does although the drawing passed (localized, "" when none)
    std::string gpuPartsText() const;

    // localized, for the technical details: why the graphics processor does not draw now ("" when nothing holds it)
    std::string gpuOffNote() const;

    // localized, for Settings > About > Graphics processor (NATIVE6: a status row, nothing to choose)
    std::string gpuStatusText() const;

    std::string gpuStatusDescription() const;

    // applies Settings > Language and rebuilds the screens, so every label is in the new language
    void applyLanguage(bool rebuildScreens);

    // applies Settings > Appearance > Theme and Accent color; rebuildScreens: every screen is built again (colours are
    // read when shapes are created), back in Settings > Appearance, or on the themes' page over it
    void applyTheme(bool rebuildScreens, bool themesPage = false);

    // Settings > Language > Keyboard layout (physical keyboard); "auto" follows the UI language
    void applyKeyboardLayout();

    // persists favorites/history; logs and toasts on failure
    void saveLibrary();

    // periodic progress during playback: what changed is serialized now, written (with its fsync) by a worker so
    // the video never waits for the disk; a later saveLibrary() is never overtaken (LibraryStore::write)
    // localOnly: only the Local Media positions (a local film's periodic save: never history.json while a film plays)
    void saveLibraryInBackground(bool localOnly = false);

    double now() const;

    const std::string &romfs() const { return romfsPath; }

private:

    void onUpdate() override;

    void logic();

    void applyNavigation();

    void updateVisibility();

    void applyPendingPlaylist();

    void onKey(const kbd::Event &event);

    // startup: one frame of the loading screen between startup stages (at most 30 per second, none when `force` is
    // false and the last one is recent); no app logic runs inside it
    void splashFrame(bool force);

    // first member: constructed right after the renderer base class (SDL / GL), before every other member
    bool membersStage = (startup::tracker().stage(startup::APP_MEMBERS), true);
    bool running = true;
    bool failed = false;
    // NG16-FIX1: what the crash guards decided at this start (app/crash_guard.h), told once the first screen is up
    crashguard::Verdict hwdecVerdict = crashguard::Verdict::Ignored;
    crashguard::Verdict gpuVerdict = crashguard::Verdict::Ignored;
    crashguard::Verdict fxVerdict = crashguard::Verdict::Ignored;
    bool fxAllowed = true;           // video processing may run in this start
    bool enhanceMarked = false;
    double enhanceMarkedAt = 0;
    bool gpuMarked = false;
    double gpuMarkedAt = 0;
    // 1.0.1: the graphics processor's gate on this console, its check, and why the drawing did not open
    gpugate::Decision gpuGateDecision;
    gpugate::Record gpuRecord;            // this console's check (the record file), or none
    bool gpuChecking = false;
    bool gpuCheckEndedAtStart = false;    // the previous run ended during the check: told once the screen is up
    bool gpuAutoTried = false;            // NATIVE6: the automatic check was started (or refused) in this run
    double gpuAutoAt = 0;                 // NATIVE6: when it may start (the first screen up, then a few seconds)
    void tickGpuAutoCheck(double t);
    // NATIVE6: the large-source state applyEnhancement() last saw (a video larger than 1080p playing as it is)
    bool largeOriginalApplied = false;
    bool sizePendingApplied = false;   // NATIVE6: the opening video's size was not known yet when last applied
    uint64_t gpuOpens = 0;             // NATIVE6: the drawing opened (with its warm-up) since the start
    bool diagnosticActive = false;   // NATIVE6: Validation plays (setDiagnosticPlayback), and whether its step draws
    bool diagnosticGpu = false;      // on the graphics processor
    // NATIVE6: the start's Stremio account sync, whichever source opens (a moment after the first screen)
    static constexpr double STREMIO_START_SYNC_AFTER = 2.0;
    bool stremioStartAsked = false;
    double stremioStartAt = 0;
    unsigned gpuGateGen = 0;
    std::string gpuOpenError;             // the last open of the drawing that failed ("" after one that worked)
    static std::string gpuCheckFile();
    static std::string gpuCheckMarker();
    void applyGpuGate();
    void finishGpuCheck(const gpugate::Record &record);
    bool hwSessionSeen = false;      // a hardware session was running at the last look (guard: a good end clears points)
    bool hwSessionExtended = false;
    void guardSucceeded(crashguard::Feature &f, const char *what);   // a good end: points cleared, saved
    // NATIVE6: a hardware session closed normally after `pictures` (crashguard::hardwareSucceeded), saved if changed
    void hardwareSucceeded(crashguard::Feature &f, uint64_t pictures, const char *what);
    bool gpuMotionWanted = true;     // the drawing on the graphics processor searches motion as well
    bool diagLargeSmoothing = true;  // NATIVE5-FIX4 setDiagnosticLargeSmoothing
    bool livePlayback = false;
#if V7_NATIVE
    double nativeHz = 0;
    bool hdrWanted = false;   // native::screen::hdrWanted() as the player knows it
#else
    enhance::RefreshMeter refreshMeter;
#endif
    std::string hwdecCrashStep;    // the native step the previous run ended in ("" = it did not end in such work)
    bool inDrawPass = false;
    bool dirty = true;
    double redrawAt = 0;
    double lastDraw = 0;
    double nextClockTick = 0;   // the navigation clocks (ui2::setClocks)
    bool forceContinuousRedraw = false;
    bool systemUiKnown = false, systemUiOn = false;   // NG17-FIX3: the last look (App::systemUiNow)
    bool systemUiNow(double t);

    std::string romfsPath;
    JobSystem jobSystem;
    ProfileStore profileStore;
    SmbStore smbStore;
    SettingsStore settingsStore;
    XtreamService xtreamService;
    StalkerService stalkerService;
    XmltvService xmltvService;
    MediaBrowserService mediaService;
    StremioService stremioService;
    StremioAccount stremioAccount{jobSystem, APP_DATA_DIR};
    stremiosync::State stremioSyncState;
    std::vector<std::function<void(const StremioSyncResult &)>> stremioSyncWaiters;
    CancelToken stremioSyncToken;
    bool stremioUnsignedLogged = false;
    // the Stremio source's favorites no loaded list has are shown too (app/favorite_titles.h)
    struct FavoriteTitles {
        std::map<std::string, std::pair<std::string, std::string>> known;   // "m<id>" / "s<id>" -> name, poster (this run)
        std::map<std::string, int> asked;       // their details, asked for when nothing here knows the name
        std::string joined[2];                  // what joined which list last: never tried twice
        unsigned vodSeen = 0, librarySeen = 0;
        double at = 0;
    } favoriteTitles;

    void tickFavoriteTitles(double t);

    // the address of a download from an add-on's direct link (app/link_desk.h): the add-ons are asked again
    void tickDownloadLinks();

    CancelToken downloadLinkToken;

    template<typename T>
    bool showFavorites(const iptv::ItemCatalog<T> &list, iptv::ContentType type);

    std::pair<std::string, std::string> titleKnown(iptv::ContentType type, const std::string &id) const;

    void finishStremioSync(const std::string &sourceId, stremiosync::Reason reason,
                           const StremioAccount::SyncOutcome &o);
    SourceService sourceService;
    M3uService m3uService;
    CancelToken playlistToken;
    VodLibrary vodLibrary;
    LibraryStore libraryStore;
    StreamPrefs streamPrefsStore{APP_DATA_DIR};
    streamchoice::Reliability streamReliability;
    Playback player;
    SubtitleCheckService subtitleCheck{jobSystem, APP_DATA_DIR, [this](const std::string &m) { toast(m); }};
    ImageLoader imageLoader;
    std::unique_ptr<dl::CurlTransport> downloadTransport;
    linkdesk::Desk linkDesk;            // before the manager: its worker asks here
    std::unique_ptr<dl::DownloadManager> downloadManager;
    std::unique_ptr<torrent::Engine> torrentEngine;
    Session currentSession;
    InputManager input;
    homenav::ShoulderWalk shoulderWalk;   // NEXT1-FIX1: a held L1 / R1
    PadButton shoulderButton = PadButton::R1;
    bool openDestination(int index);      // pages above Home close, the destination's page opens
    void finishShoulderWalk();
    PhysicalKeyboard keyboard;
    std::vector<kbd::Event> heldKeys;   // keys waiting for the screen a previous key opened
    void *ownPad = nullptr;          // pad opened by us when libcross2d had none at startup
    double nextPadProbe = 0;
    bool clockChecked = false;

    ui::Splash *splash = nullptr;       // the loading screen, from the settings until the first screen (ui/splash.h)
    double splashShownAt = 0;
    double splashDrawnAt = 0;

    c2d::RectangleShape *screenLayer = nullptr;
    ui2::Appear *toastBox = nullptr;
    ui2::SideMenu *sideMenu = nullptr;
    ui2::Flight *flight = nullptr;
#ifdef PS4IPTV_ENGINEERING
    std::unique_ptr<ui2::Measure> measurement;
#endif
    std::unique_ptr<ui2::PicturesAhead> picturesAhead;
    double noConfirmUntil = 0;           // ui2::OpenGuard: a page just opened
    double lastPress = 0;
    bool menuInput(const InputEvent &e);      // true: the button was V7's, no page sees it
    void showSideMenu(int focused);
    void comeIn(Screen *page, const Screen *cause, int before);     // ui2/layer.h
    void goFromMenu(int index);
    void tickInterface(double t);
    ui::Label *toastText = nullptr;
    double toastUntil = 0;

    std::vector<Screen *> stack;
    std::vector<std::pair<int, Screen *>> pendingOps;  // 0 push, 1 pop, 2 replaceAll
    std::vector<Screen *> graveyard;
};

#endif // PS4IPTV_APP_APP_H
