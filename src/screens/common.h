// Shared screen building blocks.

#ifndef PS4IPTV_SCREENS_COMMON_H
#define PS4IPTV_SCREENS_COMMON_H

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../app/app.h"
#include "../app/screens.h"
#include "../downloads/download_model.h"
#include "../i18n/i18n.h"
#include "../ui/components.h"
#include "../ui/text.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

// every screen text comes from the localization tables (src/i18n): tr("key"), tr("key", {args})
using i18n::tr;

// hints and shortcuts name actions: {A::Confirm, tr("common.open")} (platform/input_actions.h)
using A = actions::Action;

namespace ui2 {
    class PageHeader;
}

namespace screens {

    // control hints name actions (platform/input_actions.h), drawn for the active device (DS4 glyphs / key caps)
    using Hints = std::vector<ui::Hint>;

    // ---- the V7 design's navigation on every page (design-references/)
    enum class Section {
        None,        // pages outside a source (profiles, source editors): the V7 symbol and the hairline only
        Home,
        Discover,
        Live,
        Movies,
        Series,
        Local,
        Search,
        Favorites,
        Downloads,
        Settings,
        Source       // NEXT3 §11: the source chip at the navigation's right end: a destination of L1 / R1 that opens
                     // no page (Home focuses the chip; Cross opens the source selector), never a page's own section
    };

    // Home lists the sections the signed-in source has (in its navigation's order); every other page draws the same
    // navigation with its own section marked. Without a source (or Section::None): the V7 symbol and the hairline.
    void setNavSections(const std::vector<Section> &sections);

    const std::vector<Section> &navSections();

    // a section's tab caption and line icon
    struct SectionEntry {
        std::string text;
        ui::Pict icon;
    };

    SectionEntry sectionEntry(Section section);

    // §15: the navigation's tabs in their order (Home, Discover, Live TV, Movies, Series, Local Media: the ones the
    // signed-in source has), and a tab's own page (nullptr for Home: it is under every page)
    std::vector<Section> tabSections();
    Screen *sectionPage(App &app, Section section);

    // NEXT1-FIX1: every page of the top navigation in its order: the tabs, then Search, Favorites, Downloads,
    // Settings (the side menu's order: ui2::SideMenu), then the source.
    std::vector<Section> destinations();

    // a destination's first screen (Home: none, it is under every other page)
    Screen *destinationPage(App &app, Section section);

    // the page's header (ui2::PageHeader): the title, a line under it. A place of the menu has the menu's strip beside it.
    // Returns the title.
    ui::Label *header(c2d::C2DObject *parent, const std::string &title, const std::string &subtitle = "",
                      Section section = Section::None);

    // the page's own line under its title: "All movies  ·  64 movies" or "0 B downloaded  ·  347 GB free"
    class HeaderContext {
    public:
        explicit HeaderContext(c2d::C2DObject *parent);

        void set(const std::string &lead, const std::string &rest = "");

    private:
        ui2::PageHeader *head;
    };

    // a status on the page line, right-aligned at the safe edge ("Refreshing...", "Saved list")
    ui::Label *headerStatus(c2d::C2DObject *parent);

    // ---- series episode playback: the one setup every entry point uses (Series Detail, Continue Watching / the
    // Home hero, Downloads), so the player always has the same episode context (app/auto_next.h episodeQueue)

    // the series' catalog in memory (VodLibrary::seriesInfo), when it may describe this episode: it belongs to the
    // signed-in profile (a download of another profile has its own provider). nullptr otherwise.
    std::shared_ptr<const iptv::SeriesInfo> episodeCatalog(App &app, const VodItem &episode);

    // NATIVE6: the Stremio source's series details are known: the account's watched episodes can be read and written
    // (StremioAccount::setSeriesVideos)
    void noteStremioSeries(App &app, const iptv::SeriesInfo &info);

    // the player's queue for a series episode: the catalog order when the catalog is in memory (downloaded copies
    // play from the disk), else the series' downloads, else the episode alone. position: the episode's index.
    std::vector<VodItem> seriesEpisodeQueue(App &app, const VodItem &episode, int &position);

    // plays a series episode (resume: from its saved position) with that queue
    Screen *playSeriesEpisode(App &app, const VodItem &episode, bool resume,
                              std::function<void(const std::string &)> onExit = nullptr);

    // ---- the players' technical information

    // NG20: how the picture's colours are drawn (player/colour_plan.h): "As decoded (SDR)", "HDR10 → SDR, tone mapped
    // (1000 nit)", "HLG → SDR (BT.709)", "BT.2020 → BT.709", "... → BT.709, approximate"; "-" before the picture
    std::string colourInfo(const StreamInfo &si);

    // 1.0.1: why the graphics processor does not draw now, in the viewer's language ("" when nothing holds it); set by
    // App at start (App::gpuOffNote), added to "above 720p this needs the graphics processor" and to restoration's
    // "needs the graphics processor"
    void setGpuNote(std::function<std::string()> note);

    // V7's own video processing: what really runs now (not only what is set), its time per picture and its limit
    std::string processingInfo();

    // motion smoothing: the measured rates, the pictures really made and repeated, the delay, or why it does nothing
    std::string smoothingInfo(const StreamInfo &si);

    // NG21: "In sync", "+75 ms (sound later)", "−50 ms (sound earlier)"
    std::string audioDelayText(int ms);

    // "8.4 Mbit/s" ("-" when not known)
    std::string bitrateText(double bitsPerSecond);

    // the players' information panel: only what a viewer looks for, each a few words long
    std::vector<std::pair<std::string, std::string>> playbackBrief(const Playback &pb);

    class InfoPanel {
    public:
        // x, y: its top left corner; it starts hidden
        c2d::RectangleShape *build(c2d::C2DObject *parent, float x, float y);

        void set(const std::vector<std::pair<std::string, std::string>> &rows);

        c2d::RectangleShape *box = nullptr;

    private:
        static constexpr int ROWS = 12;   // §8.4: two buffering rows
        ui::Label *names[ROWS] = {};
        ui::Label *values[ROWS] = {};
        int shown = 0;
    };

    // ---- Stremio add-ons: what the add-ons offer for a title (app/stremio_service.h streams)

    // what the automatic order looks at: the language settings, the preferred sources, what went wrong lately
    // (runtimeSeconds: the title's, 0 = unknown)
    // itemId: what was measured for its streams counts too (NEXT1-FIX1 §3: confirmed audio / subtitles); "" = not
    streamchoice::Context sourceContext(App &app, double runtimeSeconds, const std::string &itemId = "");

    // NG27: a torrent, 1.2.0: or a direct link to a file (not an adaptive stream of pieces)
    bool downloadable(const sources::StreamOption &o);

    bool anyDownloadable(const std::vector<sources::StreamOption> &options);

    // NG27: a download of `base` (kind, content id, titles, poster, series fields) from the stream `o`, kept in the
    // add-ons' library (their progress and history go on with it)
    // §4: the stream's description (quality, size, add-on) is kept with the download (dl::Item::sourceLabel)
    // 1.2.0: a direct link's address is kept in memory for its first transfer (App::downloadLinks)
    dl::Item sourceDownload(App &app, dl::Item base, const sources::StreamOption &o, double runtimeSeconds = 0);

    // NG27: runs `go` once torrents are allowed: at once, or after the peer-to-peer notice was accepted (Settings >
    // Storage > Torrents remembers it); nothing when the viewer declines
    void withTorrentConsent(App &app, std::function<void()> go);

    // what the player measured when this stream played in this app run (nullptr: it did not play yet)
    const quality::Verified *measuredStream(App &app, const std::string &itemId, const sources::StreamOption &o);

    void setMeasuredStream(App &app, const std::string &itemId, const sources::StreamOption &o,
                           const quality::Verified &v);

    // a short display code of a language: "tur" -> "TR", "eng" -> "EN", "mul" -> "MULTI"
    std::string languageCode(const std::string &iso);

    // the details page's line: "Looking for sources…", "6 sources from 2 add-ons · best 1080p H.264 · TR dub ·
    // TR subtitles", "No playable source (2 add-ons asked)"
    std::string sourcesSummary(App &app, const StremioService::StreamsUpdate &u, double runtimeSeconds = 0);

    // NATIVE6: a title's streams while they keep arriving (StremioService::streams answers add-on by add-on). Its owner
    // (a details page, the player) publishes every update; the open source sheet listens and shows each at once, the
    // focused row kept (before, the sheet kept the list it was opened with: the add-ons answering later never reached
    // it). At most one listener; main thread only. Closing the sheet stops listening; the owner's request goes on.
    class SourceFeed {
    public:
        void publish(const StremioService::StreamsUpdate &u) {
            latest = u;
            if (listener) {
                listener(latest);
            }
        }

        const StremioService::StreamsUpdate &last() const { return latest; }

        int listen(std::function<void(const StremioService::StreamsUpdate &)> f) {
            listener = std::move(f);
            return ++serial;
        }

        void stop(int id) {
            if (id == serial) {
                listener = nullptr;
            }
        }

    private:
        StremioService::StreamsUpdate latest;
        std::function<void(const StremioService::StreamsUpdate &)> listener;
        int serial = 0;
    };

    // The source sheet (ui2/source_picker.cpp): every stream in the account's order (1.1.0: no Automatic row), with
    // what is known about each and where it comes from. onCancel (1.1.0, the player's first choice): Back was pressed. onPick(key, address) with the chosen stream's key
    // (streamchoice::pickKey; streams can share one) and its address (exact, but only for this answer), "" and "" for
    // Automatic (the item's earlier hand pick is forgotten). playing: the key of the stream playing now (the
    // player; no Automatic row), "" on the details pages.
    void showSourceSheet(App &app, const std::string &title, const std::string &itemId,
                         const StremioService::StreamsUpdate &u, double runtimeSeconds,
                         std::function<void(const std::string &, const std::string &)> onPick,
                         const std::string &playing = "", std::shared_ptr<SourceFeed> feed = nullptr,
                         std::function<void()> onCancel = nullptr);

    // §4: the source sheet for a download: the title's torrents with what is known about each (filter, sort,
    // subtitles), no Automatic row; onPick with exactly the stream the viewer picked (nothing when cancelled)
    void showDownloadSourceSheet(App &app, const std::string &title, const std::string &itemId,
                                 const StremioService::StreamsUpdate &u, double runtimeSeconds,
                                 std::function<void(const sources::StreamOption &)> onPick,
                                 std::shared_ptr<SourceFeed> feed = nullptr);

    // a row of buttons, each as wide as its caption, always inside `room`
    void layoutButtons(ui::Button *const *buttons, int count, float x, float y, float room);

    // the controller hints at the bottom; rule: the hairline above them (pages; false over video)
    ui::HintBar *hintBar(c2d::C2DObject *parent, const Hints &hints, bool rule = true);

    // the key / button that performs an action on the active device, for sentences ("Press {0} to try again"):
    // "X", "Square", "OPTIONS" on the controller; "Enter", "F", "Del" on the keyboard
    std::string keyName(actions::Action action);

    // playback HUD shade over the video, added to `parent` (a HUD band of `height`, at its top or bottom edge):
    // `solid` px of the overlay at the screen edge (behind the text), then an eased fade into the picture. The
    // smoothstep fade is flat at both ends, so neither the join nor the end shows a line over bright video.
    void hudShade(c2d::C2DObject *parent, float height, float solid, bool top);


    std::string hostOf(const std::string &server);

    // "Xtream Codes" / "M3U / M3U8"
    std::string sourceTypeName(iptv::SourceType type);

    // where a source is, safe to show: the Xtream host, or the playlist's host and file name (never the
    // credentials / tokens a playlist URL may contain)
    std::string sourceLocation(const iptv::Profile &profile);

    std::string mask(const std::string &secret);

    // "Active - expires 21 Sep 2027 - 0/1 connections"
    std::string accountSummary(const iptv::AccountInfo &account);

    // video geometry values as shown to the user (Playback Options, Settings, technical info)
    std::string aspectName(display::Aspect aspect);

    std::string cropName(display::Crop crop);

    std::string zoomName(int percent);

    // "Centered", "Left 50%", "Down 25%"
    std::string positionName(int step, bool horizontal);

    // "Auto / Source  ·  None  ·  100%"
    std::string geometrySummary(const display::Geometry &g);

    // a row with a caption on the left and a value on the right, used by forms and settings
    class FieldRow : public c2d::RectangleShape {
    public:
        FieldRow(const c2d::FloatRect &rect, const std::string &caption);

        void setValue(const std::string &value, bool placeholder = false);

        void setCaption(const std::string &caption);

        void setFocused(bool focused);

    private:
        c2d::RectangleShape *field = nullptr;     // the box under the caption
        ui::Label *captionLabel;
        ui::Label *valueLabel;
    };
}

#endif // PS4IPTV_SCREENS_COMMON_H
