#include "common.h"
#include "../app/stream_texts.h"
#include "../app/stremio_account.h"
#include "../iptv/stremio_watched.h"
#include "../app/edition.h"
#include "../app/source_info.h"
#include "../app/auto_next.h"
#include "../app/offline.h"
#include "../app/stream_choice.h"
#include "../downloads/download_model.h"
#include "../torrent/magnet.h"
#include "../player/enhance/presets.h"
#include "../player/hwdec/broker.h"
#include "../iptv/stream_quality.h"
#include "../core/utf8.h"
#include "../iptv/m3u.h"
#include "../platform/clock.h"
#include "../platform/log.h"

#include "../ui2/parts.h"
#include "../ui2/ui2.h"

#include <cmath>

using namespace c2d;

namespace screens {

    namespace {
        std::vector<Section> &sectionsNow() {
            static std::vector<Section> v;
            return v;
        }

        bool isTab(Section s) {
            return s == Section::Home || s == Section::Discover || s == Section::Live || s == Section::Movies
                   || s == Section::Series || s == Section::Local;
        }

    }

    void setNavSections(const std::vector<Section> &sections) {
        sectionsNow() = sections;
    }

    const std::vector<Section> &navSections() {
        return sectionsNow();
    }

    SectionEntry sectionEntry(Section s) {
        switch (s) {
            case Section::Home:
                return {tr("nav.home"), ui::Pict::Home};
            case Section::Discover:
                return {tr("nav.discover"), ui::Pict::Discover};
            case Section::Live:
                return {tr("home.live_tv"), ui::Pict::LiveTv};
            case Section::Movies:
                return {tr("home.movies"), ui::Pict::Movies};
            case Section::Series:
                return {tr("home.series"), ui::Pict::Series};
            case Section::Local:
                return {tr("home.local_media"), ui::Pict::Folder};
            default:
                return {"", ui::Pict::None};
        }
    }

    std::vector<Section> tabSections() {
        std::vector<Section> out;
        for (Section s: sectionsNow()) {
            if (isTab(s)) {
                out.push_back(s);
            }
        }
        return out;
    }

    Screen *sectionPage(App &app, Section section) {
        switch (section) {
            case Section::Discover:
                return makeDiscover(app);
            case Section::Live:
                return makeLive(app);
            case Section::Movies:
                return makeMovies(app);
            case Section::Series:
                return makeSeries(app);
            case Section::Local:
                return makeLocalMedia(app);
            default:
                return nullptr;
        }
    }

    std::vector<Section> destinations() {
        std::vector<Section> out = tabSections();
        if (out.empty()) {
            return out;   // outside a source: no navigation
        }
        for (Section s: {Section::Search, Section::Favorites, Section::Downloads, Section::Settings}) {
            out.push_back(s);
        }
        // NEXT3 §11 (owner): the source is the menu's last place, reachable with L1 / R1 too (the active source changes when
        // one is chosen in the selector Cross opens)
        out.push_back(Section::Source);
        return out;
    }

    Screen *destinationPage(App &app, Section section) {
        switch (section) {
            case Section::Search:
                return makeSearch(app);
            case Section::Favorites:
                return makeFavorites(app);
            case Section::Downloads:
                return makeDownloads(app);
            case Section::Settings:
                return makeSettings(app);
            default:
                return sectionPage(app, section);
        }
    }

    ui::Label *header(C2DObject *parent, const std::string &title, const std::string &subtitle, Section section) {
        // a place of the menu has its strip; a page opened from one (its own top section is none) has not
        const auto *page = dynamic_cast<const Screen *>(parent);
        const bool place = page != nullptr && page->navSection() != 0 && !sectionsNow().empty();
        ui2::PageHeader *h = ui2::pageHeader(parent, place ? section : Section::None, title);
        if (!subtitle.empty()) {
            h->setSubtitle(subtitle);
        }
        return h->title();
    }

    HeaderContext::HeaderContext(C2DObject *parent) : head(ui2::PageHeader::of(parent)) {}

    void HeaderContext::set(const std::string &lead, const std::string &rest) {
        head->setSubtitle(lead + (lead.empty() || rest.empty() ? "" : "   \xC2\xB7   ") + rest);
    }

    ui::Label *headerStatus(C2DObject *parent) {
        // at the right end of the line under the title
        auto *s = ui::label(parent, "", theme::LABEL, 0, ui2::header::SUBTITLE_Y + 4, ui::Weight::Regular, theme::textMuted());
        s->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
        s->setMaxWidth(500);
        return s;
    }

    std::shared_ptr<const iptv::SeriesInfo> episodeCatalog(App &app, const VodItem &episode) {
        if (episode.type != iptv::ContentType::Series || episode.seriesId.empty()) {
            return nullptr;
        }
        if (!episode.profileId.empty() && episode.profileId != app.session().profile.id) {
            return nullptr;   // another profile's download: the signed-in provider's ids mean something else
        }
        std::shared_ptr<const iptv::SeriesInfo> info = app.vod().seriesInfo(episode.seriesId);
        if (info) {
            noteStremioSeries(app, *info);   // NATIVE6: the episode reaching its end is marked in the account
        }
        return info;
    }

    void noteStremioSeries(App &app, const iptv::SeriesInfo &info) {
        if (app.session().profile.isStremioSource() && !info.seriesId.empty()) {
            app.stremio().setSeriesVideos(info.seriesId, stremiowatched::watchedOrder(info));
        }
    }

    std::vector<VodItem> seriesEpisodeQueue(App &app, const VodItem &episode, int &position) {
        const std::string owner = episode.profileId.empty() ? app.session().profile.id : episode.profileId;
        std::vector<VodItem> downloaded;
        for (const dl::Item &d: offline::seriesEpisodes(app.downloads(), owner, episode.seriesId)) {
            downloaded.push_back(offline::itemFor(app.downloads(), d));
        }
        std::shared_ptr<const iptv::SeriesInfo> info = episodeCatalog(app, episode);
        std::vector<VodItem> q = autonext::episodeQueue(episode, info.get(), downloaded, app.session().offline, position);
        for (size_t i = 0; i < q.size(); i++) {
            if ((int) i != position && q[i].localPath.empty()) {
                offline::preferLocal(app.downloads(), q[i], owner);   // a downloaded copy plays from the disk
            }
        }
        return q;
    }

    Screen *playSeriesEpisode(App &app, const VodItem &episode, bool resume,
                              std::function<void(const std::string &)> onExit) {
        int position = 0;
        std::vector<VodItem> q = seriesEpisodeQueue(app, episode, position);
        return makeVodPlayer(app, q, position, resume, std::move(onExit));
    }

    void layoutButtons(ui::Button *const *buttons, int count, float x, float y, float room) {
        namespace D = layout::buttons;
        float total = 0;
        for (int i = 0; i < count; i++) {
            total += buttons[i]->fitWidth(D::MIN_W, D::MAX_W) + (i > 0 ? D::GAP : 0);
        }
        const float gaps = D::GAP * (float) std::max(0, count - 1);
        // too wide together (long translations): each gives up its share and its caption gets smaller
        const float scale = total > room ? (room - gaps) / (total - gaps) : 1;
        for (int i = 0; i < count; i++) {
            if (scale < 1) {
                buttons[i]->setWidth(std::floor(buttons[i]->getSize().x * scale));
            }
            buttons[i]->setPosition(x, y);
            x += buttons[i]->getSize().x + D::GAP;
        }
    }

    void hudShade(C2DObject *parent, float height, float solid, bool top) {
        const Color c = theme::overlay();
        const float w = theme::SCREEN_W;
        if (top) {
            ui::box(parent, FloatRect(0, 0, w, solid), c, 0);
            ui::fade(parent, FloatRect(0, solid, w, height - solid), c, ui::Edge::Top);
        } else {
            ui::fade(parent, FloatRect(0, 0, w, height - solid), c, ui::Edge::Bottom);
            ui::box(parent, FloatRect(0, height - solid, w, solid), c, 0);
        }
    }

    ui::HintBar *hintBar(C2DObject *parent, const Hints &hints, bool rule) {
        // no hairline; beside the menu strip on the pages that have it, over what scrolls below them
        const ui2::PageHeader *head = ui2::PageHeader::of(parent);
        const bool strip = head != nullptr && head->strip();
        if (rule) {
            const float left = strip ? ui2::menu::STRIP_W : 0;
            parent->add(new ui::Ground(FloatRect(left, layout::HINTS_RULE_Y, theme::SCREEN_W - left, theme::SCREEN_H - layout::HINTS_RULE_Y)));
        }
        auto *bar = new ui::HintBar();
        bar->setOwner(parent);
        if (strip) {
            bar->setPosition(ui2::header::X, bar->getPosition().y);
            bar->setSize(ui2::header::W, bar->getSize().y);
            bar->setHidden([](const ui::Hint &h) {   // the strip shows the places; Circle leads to the start as ever
                return h.action == A::Tabs || h.text.empty()
                       || (h.action == A::Back && (h.text == tr("common.back") || h.text == tr("common.exit")));
            });
        }
        bar->setHints(hints);
        parent->add(bar);
        return bar;
    }

    std::string keyName(actions::Action action) {
        const actions::Binding &b = actions::binding(action);
        if (actions::tracker().active() == actions::Device::Keyboard && actions::hasKeyboard(action)) {
            return actions::keyLabel(b.keys[0], tr("keys.space"));
        }
        if (b.dpad) {
            return tr("buttons.dpad");
        }
        switch (b.pad) {
            case PadButton::Cross:
                return tr("buttons.cross");
            case PadButton::Circle:
                return tr("buttons.circle");
            case PadButton::Square:
                return tr("buttons.square");
            case PadButton::Triangle:
                return tr("buttons.triangle");
            case PadButton::Options:
                return tr("buttons.options");
            case PadButton::L1:
                return b.pad2 == PadButton::R1 ? "L1 / R1" : "L1";
            case PadButton::R1:
                return "R1";
            case PadButton::L2:
                return b.pad2 == PadButton::R2 ? "L2 / R2" : "L2";
            case PadButton::R2:
                return "R2";
            default:
                return "";
        }
    }

    std::string aspectName(display::Aspect aspect) {
        return aspect == display::Aspect::Source ? tr("geometry.aspect_source") : display::aspectLabel(aspect);
    }

    std::string cropName(display::Crop crop) {
        return crop == display::Crop::None ? tr("geometry.crop_none")
                                           : crop == display::Crop::Fill ? tr("geometry.crop_fill")
                                                                         : display::cropLabel(crop);
    }

    std::string zoomName(int percent) {
        return tr("geometry.zoom_value", {std::to_string(display::clampZoom(percent))});
    }

    std::string positionName(int step, bool horizontal) {
        step = display::clampPosition(step);
        if (step == 0) {
            return tr("geometry.centered");
        }
        std::string amount = std::to_string(std::abs(step) * 100 / display::POSITION_STEPS);
        const char *key = horizontal ? (step < 0 ? "geometry.left" : "geometry.right")
                                     : (step < 0 ? "geometry.up" : "geometry.down");
        return tr(key, {amount});
    }

    std::string geometrySummary(const display::Geometry &g) {
        const std::string sep = "  \xC2\xB7  ";
        return aspectName(g.aspect) + sep + cropName(g.crop) + sep + zoomName(g.zoom);
    }

    std::string hostOf(const std::string &server) {
        size_t s = server.find("://");
        return s == std::string::npos ? server : server.substr(s + 3);
    }

    std::string sourceTypeName(iptv::SourceType type) {
        return tr(type == iptv::SourceType::M3u ? "source.type_m3u_short"
                  : type == iptv::SourceType::Stalker ? "source.type_stalker_short"
                  : type == iptv::SourceType::Jellyfin ? "source.type_jellyfin_short"
                  : type == iptv::SourceType::Stremio ? "source.type_stremio_short" : "source.type_xtream");
    }

    std::string sourceLocation(const iptv::Profile &p) {
        if (p.isStremioSource()) {   // NG27-FIX1: the account (its add-ons are in the source's own file)
            return p.stremioSignedIn() ? tr("stremio.signed_in_as", {p.username}) : tr("stremio.no_account");
        }
        return p.isPlaylist() || p.isAddon() ? m3u::displayUrl(p.playlistUrl) : hostOf(p.server);
    }

    std::string mask(const std::string &secret) {
        std::string out;
        size_t n = utf8::length(secret);
        for (size_t i = 0; i < n; i++) {
            out += "\xE2\x80\xA2";  // bullet
        }
        return out;
    }

    std::string accountSummary(const iptv::AccountInfo &a) {
        // the provider's status word is shown as sent; only the app's own words are translated
        std::string s = a.status.empty() ? i18n::tr("account.active") : a.status;
        if (a.trial) {
            s = i18n::tr("account.trial", {s});
        }
        s += "  \xE2\x80\xA2  " + (a.expiresAt > 0 ? i18n::tr("account.expires", {clockx::localDate(a.expiresAt)})
                                                   : i18n::tr("account.no_expiry"));
        if (a.maxConnections > 0) {
            s += "  \xE2\x80\xA2  " + i18n::tr("account.connections", {std::to_string(a.activeConnections),
                                                                        std::to_string(a.maxConnections)});
        }
        return s;
    }

    FieldRow::FieldRow(const FloatRect &rect, const std::string &caption) : RectangleShape(rect) {
        // the caption over the field
        namespace F = ui2::form;
        setFillColor(theme::none());
        captionLabel = ui::label(this, caption, theme::LABEL, 0, 0, ui::Weight::Regular, theme::textSecondary());
        field = ui::box(this, FloatRect(0, F::CAPTION_H, rect.width, F::FIELD_H), theme::surface(), theme::corner());
        field->setOutlineColor(theme::accent());
        valueLabel = ui::label(field, "", theme::BODY, 24, ui::Label::centerOffset(theme::BODY, F::FIELD_H));
        valueLabel->setMaxWidth(rect.width - 60);
    }

    void FieldRow::setValue(const std::string &value, bool placeholder) {
        valueLabel->setText(value);
        valueLabel->setColor(placeholder ? theme::textMuted() : theme::textPrimary());
    }

    void FieldRow::setCaption(const std::string &caption) {
        captionLabel->setText(caption);
    }

    void FieldRow::setFocused(bool focused) {
        field->setFillColor(focused ? theme::focus() : theme::surface());
        field->setOutlineThickness(focused ? theme::ROW_FOCUS_BORDER : 0);
        captionLabel->setColor(focused ? theme::textStrong() : theme::textSecondary());
    }
}

namespace screens {

    std::string languageCode(const std::string &iso) {
        return sourceinfo::languageCode(iso);
    }

    streamchoice::Context sourceContext(App &app, double runtimeSeconds, const std::string &itemId) {
        const Settings st = app.sourceSettings();   // §9: the signed-in source's own preferences
        streamchoice::Context c;
        c.audioLanguage = st.audioLanguage;
        if (st.subtitleMode != tracks::SubtitleMode::Off) {
            c.subtitleLanguage = st.subtitleLanguage.empty() ? st.audioLanguage : st.subtitleLanguage;
        }
        c.subtitlesAlways = st.subtitleMode == tracks::SubtitleMode::Always;
        c.runtimeSeconds = runtimeSeconds;
        c.preference = st.sourcePreference;
        c.reliability = &app.reliability();
        c.now = app.now();
        if (!itemId.empty()) {
            App *a = &app;
            c.measured = [a, itemId](const sources::StreamOption &o) { return measuredStream(*a, itemId, o); };
        }
        return c;
    }

    bool downloadable(const sources::StreamOption &o) {
        return o.isTorrent() || linkdesk::savable(o);
    }

    bool anyDownloadable(const std::vector<sources::StreamOption> &options) {
        return std::any_of(options.begin(), options.end(), downloadable);
    }

    dl::Item sourceDownload(App &app, dl::Item base, const sources::StreamOption &o, double runtimeSeconds) {
        const sourceinfo::Info info = sourceinfo::describe(o, sourceContext(app, runtimeSeconds), nullptr, true);
        base.sourceLabel = info.title.substr(0, 300);
        base.sourceDetail = info.detail.substr(0, 300);
        base.profileId = iptv::ADDON_LIBRARY_ID;
        base.profileName = app.session().profile.name;
        std::string file = o.filename;
        if (o.isTorrent()) {
            base.torrent = torrent::canonicalMagnet(o.torrent, true);
            base.torrentFile = o.torrent.fileIdx;
            base.torrentName = !o.torrent.filename.empty() ? o.torrent.filename : o.filename;
            file = base.torrentName;
        } else {
            base.link = linkdesk::markOf(o);
            app.downloadLinks().keep(dl::makeKey(base.profileId, base.kind, base.contentId), base.link, linkdesk::linkOf(o));
            if (file.rfind('.') == std::string::npos) {
                file = o.url.substr(0, o.url.find_first_of("?#"));
                file = file.substr(file.rfind('/') + 1);
            }
        }
        // the container the file name says (mpv reads the file's own format either way)
        const size_t dot = file.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : dl::sanitizeExtension(file.substr(dot + 1));
        base.extension = (o.isTorrent() ? !ext.empty() : linkdesk::isVideoExtension(ext)) ? ext : "mkv";
        return base;
    }

    void withTorrentConsent(App &app, std::function<void()> go) {
        if (app.settings().get().torrentsAllowed) {
            go();
            return;
        }
        App *a = &app;
        app.push(makeDialog(app, tr("torrent.notice.title"), tr("torrent.notice.text"),
                            {tr("common.cancel"), tr("torrent.notice.allow")}, [a, go](int c) {
            if (c != 1) {
                return;
            }
            a->settings().get().torrentsAllowed = true;
            std::string err;
            if (!a->settings().save(&err)) {
                LOG_W("ui", "settings not saved: %s", err.c_str());
            }
            LOG_I("ui", "torrents allowed by the viewer");   // i18n-exempt: log text
            go();
        }));
    }

    namespace {
        std::map<std::string, quality::Verified> &measuredStreams() {
            static std::map<std::string, quality::Verified> streams;   // this app run only
            return streams;
        }

        // per source and title: add-ons often give every title's streams the same names ("1080p"), and a value
        // measured for one title must never be shown for another
        std::string measuredKey(App &app, const std::string &itemId, const sources::StreamOption &o) {
            return app.session().profile.id + "\x1F" + itemId + "\x1F" + streamchoice::pickKey(o);
        }
    }

    const quality::Verified *measuredStream(App &app, const std::string &itemId, const sources::StreamOption &o) {
        auto it = measuredStreams().find(measuredKey(app, itemId, o));
        return it == measuredStreams().end() ? nullptr : &it->second;
    }

    void setMeasuredStream(App &app, const std::string &itemId, const sources::StreamOption &o,
                           const quality::Verified &v) {
        auto &known = measuredStreams();
        if (known.size() >= 200) {
            known.erase(known.begin());
        }
        known[measuredKey(app, itemId, o)] = v;
    }

    std::string sourcesSummary(App &app, const StremioService::StreamsUpdate &u, double runtimeSeconds) {
        if (u.options.empty()) {
            if (!u.done) {
                return tr("detail.sources_searching");
            }
            return u.addons.empty() ? tr("detail.sources_no_addon")
                                    : tr("detail.sources_none", {std::to_string(u.addons.size())});
        }
        const Settings s = app.sourceSettings();
        std::string subPref = s.subtitleLanguage.empty() ? s.audioLanguage : s.subtitleLanguage;
        streamchoice::Context context = sourceContext(app, runtimeSeconds);
        // 1.1.0: "best" = the console's suggestion (the Recommended mark), never moved by the viewer's languages
        streamchoice::Context console = context;
        console.audioLanguage.clear();
        console.subtitleLanguage.clear();
        std::vector<size_t> order = streamchoice::rank(u.options, console);
        int withStreams = 0;
        for (const auto &a: u.addons) {
            withStreams += a.state == StremioService::AddonState::State::Streams ? 1 : 0;
        }
        std::vector<std::string> parts;
        parts.push_back(withStreams > 1 ? tr("detail.sources_from", {i18n::count("detail.sources_count",
                                                                                   (long long) u.options.size()),
                                                                      std::to_string(withStreams)})
                                        : i18n::count("detail.sources_count", (long long) u.options.size()));
        sourceinfo::Info best = sourceinfo::describe(u.options[order[0]], context, nullptr, false);
        std::string q = best.trust == streamfacts::Trust::Unknown ? std::string() : best.title;
        if (!q.empty()) {
            parts.push_back(tr("detail.sources_best", {q}));
        }
        // the preferred languages, when some stream has them (the Turkish dub / Turkish subtitles question)
        std::string audioPref = tracks::normalizeLanguage(s.audioLanguage);
        std::string subsPref = tracks::normalizeLanguage(subPref);
        bool dub = false, subs = false;
        for (const auto &o: u.options) {
            quality::Advertised a = streamtexts::parse(o.name, o.description, o.filename);
            dub |= !audioPref.empty() && std::find(a.languages.begin(), a.languages.end(), audioPref) != a.languages.end();
            subs |= !subsPref.empty() && std::find(a.subtitleLanguages.begin(), a.subtitleLanguages.end(), subsPref)
                                         != a.subtitleLanguages.end();
            for (const auto &sl: o.subtitles) {
                subs |= !subsPref.empty() && tracks::normalizeLanguage(sl.lang) == subsPref;
            }
        }
        if (dub) {
            parts.push_back(tr("source.dub", {languageCode(audioPref)}));
        }
        if (subs) {
            parts.push_back(tr("source.subs", {languageCode(subsPref)}));
        }
        if (!u.done) {
            parts.push_back(tr("detail.sources_more"));
        }
        std::string line;
        for (const auto &p: parts) {
            line += (line.empty() ? "" : "  \xC2\xB7  ") + p;
        }
        return line;
    }

}

namespace screens {

    static std::function<std::string()> gpuNote;

    void setGpuNote(std::function<std::string()> note) {
        gpuNote = std::move(note);
    }

    // 1.0.1: "  ·  graphics processor off: not tested on system software 12.50 (Settings > Video > ...)"
    static std::string gpuWhy() {
        const std::string why = gpuNote ? gpuNote() : std::string();
        return why.empty() ? why : "  \xC2\xB7  " + why;
    }

    std::string colourInfo(const StreamInfo &si) {
        if (si.colourSummary.empty()) {
            return "-";
        }
        const std::string from = si.colourFrom;
        std::string text;
        switch ((colourplan::Kind) si.colourKind) {
            case colourplan::Kind::Native:
                text = si.transfer == "pq" ? tr("colour.hdr10") : tr("colour.sdr");   // i18n-exempt: mpv's transfer names
                break;
            case colourplan::Kind::Convert:
                text = tr("colour.sdr");
                break;
            case colourplan::Kind::Hdr10:
                text = tr("colour.hdr10") + (from.empty() ? "" : " (" + from + ")");
                break;
            case colourplan::Kind::Mapped:
                // NG20-FIX1: HDR10 with metadata is mapped as well (for its own peak)
                text = si.transfer == "hlg" ? tr("colour.hlg")   // i18n-exempt: mpv's transfer names
                     : si.transfer == "pq" ? tr("colour.hdr10") + (from.empty() ? "" : " (" + from + ")")   // i18n-exempt: as above
                     : from.empty() ? tr("colour.sdr") : tr("colour.mapped", {from});
                break;
            case colourplan::Kind::Approx:
                text = tr("colour.approx", {from.empty() ? "?" : from});
                break;
        }
        return text;
    }

    static std::string idleText(enhance::Idle idle) {
        switch (idle) {
            case enhance::Idle::Format: return tr("enhance.idle.format");
            case enhance::Idle::Interlaced: return tr("enhance.idle.interlaced");
            case enhance::Idle::AlreadySmooth: return tr("enhance.idle.smooth");
            case enhance::Idle::NeedsGpu: return tr("enhance.idle.needs_gpu") + gpuWhy();
            case enhance::Idle::Memory: return tr("enhance.idle.memory");
            case enhance::Idle::Unavailable: return tr("enhance.idle.unavailable");
            case enhance::Idle::Large: return tr("enhance.idle.large");
            case enhance::Idle::Paused: return tr("enhance.compare_on");
            case enhance::Idle::None: break;
        }
        return std::string();
    }

    static std::string qualityText(enhance::Quality q) {
        return tr(q == enhance::Quality::High ? "enhance.quality.high"
                                              : q == enhance::Quality::Medium ? "enhance.quality.medium"
                                                                              : "enhance.quality.low");
    }

    std::string processingInfo() {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.wanted.any() && e.idle == enhance::Idle::Unavailable) {
            return tr("enhance.picture.original") + "  \xC2\xB7  " + idleText(e.idle);
        }
        // NATIVE5 Auto: a source it leaves as it is (4K, 10-bit, HDR), whether or not the filter runs for smoothing
        if (e.wanted.restore && !e.wanted.restoreAlways && !e.restoreSource) {
            return tr("enhance.restore.source");
        }
        if (!e.wanted.any() || !e.running) {
            return tr("enhance.picture.original");
        }
        if (e.idle == enhance::Idle::Paused || e.idle == enhance::Idle::Format) {
            return idleText(e.idle);
        }
        // NG18: what Picture Restoration really does now
        if (!e.wanted.restore) {
            return tr("enhance.picture.original");
        }
        if (e.restoreYielded) {   // NATIVE5 Auto gave way to keep the pictures on time
            return tr("enhance.restore.yielded");
        }
        if (e.restored == 0 && e.clean == 0 && e.unrestored > 0) {
            return tr("enhance.picture.original") + "  \xC2\xB7  " + (tr("enhance.restore.needs_gpu") + gpuWhy());
        }
        if (e.clean > 0 && !e.strength.any()) {   // NG18-FIX1: measured clean now: shown as it is
            return tr("enhance.restore.clean");
        }
        std::string text = tr("enhance.restore.on");
        if (e.restore.count() > 0) {
            text += "  \xC2\xB7  " + tr("enhance.time", {diag::format("%.1f", e.restore.percentile(0.5)),
                                                         diag::format("%.1f", e.restore.percentile(0.95))});
        }
        return text;
    }

    // NATIVE5-FIX1: "  ·  lighter motion engine for N s: why" while the Selection engine stepped down, else empty
    static std::string engineText(const enhance::Stats &e) {
        if (!e.motionLight) {
            return "";
        }
        return "  \xC2\xB7  " + tr("enhance.engine.light", {diag::format("%.0f", std::ceil(e.motionLightLeft))}) + ": "
               + tr(e.motionStep == enhance::EngineStep::Missed ? "enhance.engine.missed" : "enhance.engine.drawing");
    }

    std::string smoothingInfo(const StreamInfo &si) {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.wanted.smooth == enhance::Smooth::Off) {
            return tr("enhance.smooth.off");
        }
        if (e.idle == enhance::Idle::Unavailable) {
            return tr("enhance.smooth.off") + "  \xC2\xB7  " + idleText(e.idle);
        }
        if (!e.running) {
            return "-";
        }
        if (e.idle != enhance::Idle::None) {
            return tr("enhance.smooth.off") + "  \xC2\xB7  " + idleText(e.idle);
        }
        // NG15: always what was asked for, at one quality: never reduced. NATIVE5-FIX1: the motion engine stepped down
        // for a while is said (engineText)
        const std::string mode = tr(enhance::smoothKey(e.wanted.smooth));
        return mode + "  \xC2\xB7  "
               + tr("enhance.smooth.value", {diag::format("%.2f", e.sourceFps > 0 ? e.sourceFps : si.fps),
                                             diag::format("%.1f", e.outputFps), qualityText(e.quality),
                                             std::to_string(e.generated), std::to_string(e.repeated)})
               + engineText(e);
    }

    std::string audioDelayText(int ms) {
        if (ms == 0) {
            return tr("audio.delay_none");
        }
        return tr(ms > 0 ? "audio.delay_later" : "audio.delay_earlier",
                  {std::string(ms > 0 ? "+" : "\xE2\x88\x92") + std::to_string(ms > 0 ? ms : -ms)});
    }

    std::string bitrateText(double bps) {
        return bps > 0 ? diag::format("%.1f Mbit/s", bps / 1e6) : "-";   // i18n-exempt: a unit
    }

    // ---- NG26: the viewer's technical information

    static std::string fpsText(double fps) {
        std::string t = diag::format("%.3f", fps);
        while (!t.empty() && t.back() == '0') {
            t.pop_back();
        }
        if (!t.empty() && t.back() == '.') {
            t.pop_back();
        }
        return t + " fps";   // i18n-exempt: a unit
    }

    // i18n-exempt-begin: codec names are the same in every language
    static std::string videoCodecName(const std::string &c) {
        static const std::pair<const char *, const char *> names[] = {
                {"h264", "H.264"}, {"hevc", "HEVC"}, {"mpeg2video", "MPEG-2"}, {"mpeg1video", "MPEG-1"},
                {"mpeg4", "MPEG-4"}, {"vp8", "VP8"}, {"vp9", "VP9"}, {"av1", "AV1"}, {"vc1", "VC-1"}, {"wmv3", "WMV 9"}};
        for (const auto &n: names) {
            if (c == n.first) {
                return n.second;
            }
        }
        // newer mpv names the codec by its description ("H.264 / AVC / MPEG-4 AVC / ..."): its first part
        const size_t cut = c.find(" / ");
        return cut == std::string::npos ? c : c.substr(0, cut);
    }

    static std::string audioCodecName(const std::string &c) {
        static const std::pair<const char *, const char *> names[] = {
                {"aac", "AAC"}, {"ac3", "AC-3"}, {"eac3", "E-AC-3"}, {"dts", "DTS"}, {"truehd", "TrueHD"},
                {"mp3", "MP3"}, {"mp2", "MPEG audio"}, {"opus", "Opus"}, {"vorbis", "Vorbis"}, {"flac", "FLAC"},
                {"alac", "ALAC"}, {"pcm_s16le", "PCM"}, {"pcm_s24le", "PCM"}};
        // i18n-exempt-end
        for (const auto &n: names) {
            if (c == n.first) {
                return n.second;
            }
        }
        return c;
    }

    // 8-bit pictures say nothing: only a higher depth is worth a word ("yuv420p10" -> "10-bit")
    static std::string bitDepth(const std::string &pixelFormat) {
        for (const char *d: {"16", "12", "10"}) {
            if (pixelFormat.find(std::string("p") + d) != std::string::npos) {
                return tr("info.bit_depth", {d});
            }
        }
        return "";
    }

    std::vector<std::pair<std::string, std::string>> playbackBrief(const Playback &pb) {
        const StreamInfo &si = pb.info();
        const std::string dot = "  \xC2\xB7  ", arrow = " \xE2\x86\x92 ", none = "\xE2\x80\x93";
        std::vector<std::pair<std::string, std::string>> rows;
        const auto row = [&rows, &none](const char *key, const std::string &value) { rows.push_back({tr(key), value.empty() ? none : value}); };
        std::string text;
        if (si.width > 0 && si.height > 0) {
            text = std::to_string(si.width) + " \xC3\x97 " + std::to_string(si.height);
            text += si.videoCodec.empty() ? "" : dot + videoCodecName(si.videoCodec);
        }
        row("info.video", text);
        const enhance::Stats e = enhance::Control::get().stats();
        const double fps = si.containerFps > 0 ? si.containerFps : e.sourceFps > 0 ? e.sourceFps : si.fps;
        text = fps > 0 ? fpsText(std::round(fps * 100) / 100) : "";
        if (edition::has(edition::Feature::MotionSmoothing) && e.running && e.idle == enhance::Idle::None
            && e.wanted.smooth != enhance::Smooth::Off && e.outputFps > 0) {
            text += arrow + fpsText(std::round(e.outputFps));
        }
        row("info.frame_rate", text);
        // i18n-exempt-begin: names of formats
        const std::string depth = bitDepth(si.pixelFormat);
        text = si.videoCodec.empty() ? "" : si.dolbyVision >= 0 ? "Dolby Vision" : si.transfer == "pq" ? "HDR10" : si.transfer == "hlg" ? "HLG" : "SDR";
        // i18n-exempt-end
        row("ui2.info.colour", text + (text.empty() || depth.empty() ? "" : dot + depth));
        text = si.audioCodec.empty() ? "" : audioCodecName(si.audioCodec);
        if (!text.empty() && si.channels > 0) {
            text += dot + tracks::channelsName(si.channels);
            text += si.outputChannels > 0 && si.channels > si.outputChannels ? arrow + tracks::channelsName(si.outputChannels) : "";
        }
        row("info.audio", text);
        const hwdec::Status st = hwdec::Broker::get().status();
        row("info.decoder", si.videoCodec.empty() ? "" : tr(si.ps4HardwareDecoder() && st.active ? "info.decoder_hw_plain" : "info.decoder_sw"));
        // what the video needs, and what the connection brings
        row("info.bitrate_short", si.videoBitrate > 0 ? bitrateText(si.videoBitrate) : "");
        const bufferpolicy::Adaptive &b = pb.buffering();
        if (b.kind() != bufferpolicy::Kind::Local) {
            row("info.network", b.inputBits() >= 50000 ? bitrateText(b.inputBits()) : "");
        }
        row("info.buffer", tr("info.buffer_ahead", {diag::format("%.0f", std::max(0.0, si.cacheSeconds))}));
        return rows;
    }

    RectangleShape *InfoPanel::build(C2DObject *parent, float x, float y) {
        namespace H = ui2::hud;
        box = ui2::appear(parent, FloatRect(x, y, H::INFO_W, 200), theme::surface(), 0, -14);
        ui::label(box, tr("info.title"), theme::BODY, H::INFO_PAD, 16 + ui::Label::centerOffset(theme::BODY, H::INFO_TITLE_H), ui::Weight::SemiBold, theme::textSecondary());
        for (int i = 0; i < ROWS; i++) {
            const float at = 16 + H::INFO_TITLE_H + H::INFO_ROW * (float) i + ui::Label::centerOffset(theme::LABEL, H::INFO_ROW);
            names[i] = ui::label(box, "", theme::LABEL, H::INFO_PAD, at, ui::Weight::Regular, theme::textMuted());
            values[i] = ui::label(box, "", theme::LABEL, 0, at, ui::Weight::SemiBold, theme::textPrimary());
            values[i]->setAlign(ui::Align::Right, H::INFO_W - H::INFO_PAD);
            values[i]->setMaxWidth(H::INFO_W - 2 * H::INFO_PAD - 200);
        }
        ui2::show(box, false);
        return box;
    }

    void InfoPanel::set(const std::vector<std::pair<std::string, std::string>> &rows) {
        shown = std::min(ROWS, (int) rows.size());
        for (int i = 0; i < ROWS; i++) {
            names[i]->setText(i < shown ? rows[(size_t) i].first : "");
            values[i]->setText(i < shown ? rows[(size_t) i].second : "");
        }
        box->setSize(ui2::hud::INFO_W, 16 + ui2::hud::INFO_TITLE_H + ui2::hud::INFO_ROW * (float) shown + 24);
    }
}
