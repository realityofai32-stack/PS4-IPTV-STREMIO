#include <algorithm>

#include "pictures_ahead.h"
#include "geometry.h"
#include "ui2.h"
#include "../app/app.h"
#include "../app/discovery.h"
#include "../platform/clock.h"
#include "../platform/log.h"

using iptv::ContentType;

namespace ui2 {

    namespace {
        // the first posters of a section in the order its page opens with
        template<typename Catalog>
        std::vector<int> firstOf(const Catalog &c, iptv::SortMode mode, size_t most) {
            std::vector<int> all = c.all();
            if (mode != iptv::SortMode::Provider && mode != iptv::SortMode::RecentlyWatched && c.sortSupport().supports(mode)) {
                c.sort(all, mode);
            }
            all.resize(std::min(all.size(), most));
            return all;
        }
    }

    std::string PicturesAhead::listsNow() const {
        const VodLibrary &v = app.vod();
        std::string out = app.session().profile.id + "/" + std::to_string(app.library().generation());
        for (const SectionStatus &s: {v.movieStatus(), v.seriesStatus()}) {
            out += "/" + std::to_string((int) s.status) + "/" + std::to_string(s.refreshes) + "/" + std::to_string(s.savedAt);
        }
        return out + "/" + std::to_string(v.movies().size()) + "/" + std::to_string(v.series().size());
    }

    void PicturesAhead::readLists(double now) {
        VodLibrary &v = app.vod();
        const iptv::Profile &p = app.session().profile;
        // a portal answers page by page, slowly: its lists are read when the viewer opens them
        if (!p.hasVod() || p.isStalker() || now - pageSince < LISTS_AFTER) {
            return;
        }
        if (v.movieStatus().status == CatalogStatus::NotLoaded) {
            v.openMovies(p);
        } else if (v.seriesStatus().status == CatalogStatus::NotLoaded && v.movieStatus().status != CatalogStatus::Loading) {
            v.openSeries(p);
        }
    }

    void PicturesAhead::planLists() {
        const double t0 = clockx::monotonic();
        const VodLibrary &v = app.vod();
        const iptv::Profile &p = app.session().profile;
        const auto &movies = v.movies();
        const auto &series = v.series();
        const auto rows = discovery::build(movies, series, app.library().favorites(ContentType::Movie),
                                           app.library().favorites(ContentType::Series), p.isAddon());
        const std::vector<int> firstMovies = firstOf(movies, app.settings().sortMode(p.id, ContentType::Movie), 210);
        const std::vector<int> firstSeries = firstOf(series, app.settings().sortMode(p.id, ContentType::Series), 210);
        general.clear();
        const auto poster = [&](bool ofSeries, int i) { return ofSeries ? series.items()[(size_t) i].cover : movies.items()[(size_t) i].icon; };
        const auto keyOf = [&](bool ofSeries, int i) {
            return ofSeries ? ArtBook::series(series.items()[(size_t) i].seriesId) : ArtBook::movie(movies.items()[(size_t) i].streamId);
        };
        const auto shelves = [&](size_t fromRow, size_t toRow, size_t from, size_t to, bool landscape) {
            for (size_t r = fromRow; r < std::min(toRow, rows.size()); r++) {
                for (size_t i = from; i < std::min(to, rows[r].items.size()); i++) {
                    const std::string url = landscape ? artOf(app, keyOf(rows[r].series, rows[r].items[i])) : poster(rows[r].series, rows[r].items[i]);
                    if (!url.empty()) {
                        general.push_back({url, landscape});
                    }
                }
            }
        };
        const auto section = [&](bool ofSeries, size_t from, size_t to) {
            const std::vector<int> &l = ofSeries ? firstSeries : firstMovies;
            for (size_t i = from; i < std::min(to, l.size()); i++) {
                general.push_back({poster(ofSeries, l[i]), false});
            }
        };
        const size_t ROW = (size_t) catalog::COLUMNS;
        shelves(0, 2, 0, 9, false);
        shelves(0, 1, 0, 3, true);
        section(false, 0, 3 * ROW);
        section(true, 0, 3 * ROW);
        shelves(2, 6, 0, 9, false);
        shelves(0, 6, 0, 1, true);
        shelves(0, 3, 0, 8, true);
        section(false, 3 * ROW, 12 * ROW);
        section(true, 3 * ROW, 12 * ROW);
        shelves(6, rows.size(), 0, 9, false);
        shelves(0, rows.size(), 9, 24, false);
        shelves(3, rows.size(), 0, 6, true);
        section(false, 12 * ROW, 30 * ROW);
        section(true, 12 * ROW, 30 * ROW);
        // titles whose landscape picture only their details name
        std::vector<std::string> unknown;
        const images::Ahead::Speed s = app.images().aheadState().used();
        if (s == images::Ahead::Speed::Good || s == images::Ahead::Speed::Fast) {
            for (size_t i = 0; i < 6; i++) {
                for (size_t r = 0; r < std::min<size_t>(4, rows.size()); r++) {
                    if (i < rows[r].items.size()) {
                        unknown.push_back(keyOf(rows[r].series, rows[r].items[i]));
                    }
                }
            }
        }
        asker.pictures(unknown);
        LOG_I("images", "pictures ahead: %zu likely next, planned in %.1f ms", general.size(), (clockx::monotonic() - t0) * 1000);
    }

    void PicturesAhead::tick(double now, Screen *top, bool moving, bool playing, bool downloading, bool allowed) {
        using Mode = ImageLoader::AheadMode;
        const Session &s = app.session();
        if (top != page) {
            page = top;
            pageSince = now;
            plannedAt = -1;
        }
        if (moving) {
            movedAt = now;
        }
        const bool open = allowed && connection::rulesOf(app.settings().get().connection).ahead && !playing && s.connected && !s.offline && app.settings().get().loadImages;
        // a list, a title's details or a search somebody waits for has the connection to itself
        app.images().setAhead(playing ? Mode::Quiet : !open || app.jobs().important() > 0 ? Mode::Wait : downloading ? Mode::Gentle : Mode::Free);
        if (!open || moving || now - movedAt < REST) {
            return;
        }
        // the app is often closed from the page it rests on: what was learnt is written while nothing moves
        if (now - movedAt > 3 && now >= saveAt) {
            saveAt = now + SAVE_EVERY;
            saveArt();
        }
        readLists(now);
        const std::string is = listsNow();
        const bool changed = is != lists;
        const auto loading = [](const SectionStatus &st) { return st.status == CatalogStatus::Loading || st.refreshing; };
        if (changed && (loading(app.vod().movieStatus()) || loading(app.vod().seriesStatus()))) {
            app.images().setAhead(Mode::Wait);      // a list is on its way: it comes first
            return;
        }
        const images::Ahead::Speed speed = app.images().aheadState().used();
        // The order does not depend on the connection; only which titles are asked for their landscape picture does
        const auto quick = [](images::Ahead::Speed s) { return s == images::Ahead::Speed::Good || s == images::Ahead::Speed::Fast; };
        const bool quicker = quick(speed) && !quick(plannedSpeed);
        if (changed || quicker || (art().size() >= known + 8 && now >= replanAt)) {
            lists = is;
            known = art().size();
            plannedSpeed = speed;
            replanAt = now + REPLAN_AFTER;
            planLists();
            plannedAt = -1;
        }
        if (plannedAt < movedAt) {
            plannedAt = now;
            std::vector<ImageLoader::Likely> all;
            top->likely(all);
            all.insert(all.end(), general.begin(), general.end());
            app.images().likely(all);
        }
        if (!downloading) {
            asker.tick(now);
        }
    }
}
