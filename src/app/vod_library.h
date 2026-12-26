// Movies and Series catalogs, loaded lazily (never at sign-in).
//
// open*(): the first time a section is opened, the saved copy (dataDir/cache/<profile>/) is loaded and
// shown at once; when it is older than REFRESH_AFTER, or missing, the provider list is fetched in the
// background and replaces it. Detail responses (get_vod_info / get_series_info) are fetched only when a
// detail screen asks, de-duplicated, and kept in small LRU caches.
//
// Screens hold indices into the catalogs: when generation() changes they must rebuild their views.

#ifndef PS4IPTV_APP_VOD_LIBRARY_H
#define PS4IPTV_APP_VOD_LIBRARY_H

#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "source_service.h"
#include "../images/lru_cache.h"
#include "../iptv/catalog.h"

enum class CatalogStatus {
    NotLoaded,
    Loading,      // nothing to show yet
    Ready,
    Failed        // nothing to show, message says why
};

struct SectionStatus {
    CatalogStatus status = CatalogStatus::NotLoaded;
    bool refreshing = false;   // a provider refresh is running while the saved list is shown
    bool fromCache = false;    // the list shown is the saved copy
    int64_t savedAt = 0;
    std::string message;       // user-facing problem ("" when fine)
    // provider refreshes finished so far and how the last one ended (the browser toasts the outcome)
    unsigned refreshes = 0;
    bool lastRefreshOk = false;
    std::string lastRefreshError;
};

class VodLibrary {

public:

    static const int64_t REFRESH_AFTER = 6 * 3600;   // seconds (Xtream; see SourceService::refreshAfter)

    VodLibrary(SourceService &sources, std::string dataDir);

    // a new sign-in: forget the previous profile's catalogs and details
    void reset();

    // run on the main thread when a movie's / series' details arrived (media servers: the server's saved positions
    // become Resume - App)
    std::function<void(const iptv::MovieInfo &)> onMovieInfo;
    std::function<void(const iptv::SeriesInfo &)> onSeriesInfo;

    // offline mode (the provider could not be reached at sign-in): only the saved lists are shown, no provider
    // request is made (refreshes and detail requests report the offline state)
    void setOffline(bool offline);

    // UI3B: a stream opens or plays. The newer copy of a list that is already shown waits until it ended: a provider's
    // list is one answer of many megabytes (UI3A's console log: 38.7 s), beside the stream on the same connection and
    // account. One that is on its way is stopped and asked again after it (one answer; a portal's many pages go on).
    // First lists, and what the viewer asks for, are never held back
    void setPlaying(bool playing);

    bool offline() const { return offlineMode; }

    // Settings > Internet speed: x the age at which a saved list is renewed by itself
    void setListsAge(int times) { listsAge = times; }

    void openMovies(const iptv::Profile &profile);

    void openSeries(const iptv::Profile &profile);

    // provider refresh now (Triangle in the browser), keeps the current list until it succeeds
    void refreshMovies(const iptv::Profile &profile);

    void refreshSeries(const iptv::Profile &profile);

    const iptv::MovieCatalog &movies() const { return *movieCatalog; }

    const iptv::SeriesCatalog &series() const { return *seriesCatalog; }

    const SectionStatus &movieStatus() const { return movieState; }

    const SectionStatus &seriesStatus() const { return seriesState; }

    // NG28: a Stremio category's next page, when it has one (the browser asks as the selection nears the category's
    // end: the titles arrive before they are reached). categoryId "": the first category with more (the "All" row).
    // At most one page at a time per section; after a failure not again for MORE_RETRY seconds. false: nothing asked.
    bool loadMore(const iptv::Profile &profile, bool movies, const std::string &categoryId);

    // NG28: the category has more titles at its source ("" : any category)
    bool hasMore(bool movies, const std::string &categoryId) const;

    // NG28: a page of the section is being read
    bool loadingMore(bool movies) const { return (movies ? moviePaging : seriesPaging).busy; }

    static constexpr double MORE_RETRY = 10;

    // titles the section's list lacks (app/favorite_titles.h) join it, on the worker. false: not now (the list is
    // being read, or a page of it)
    bool join(std::vector<iptv::Movie> titles);

    bool join(std::vector<iptv::Series> titles);

    // changes whenever the section's list is another one
    unsigned listVersion(bool movies) const { return (movies ? moviePaging : seriesPaging).version; }

    // details: request (no-op when cached or in flight), then read
    //
    // UI7: `glance`: nobody opened the title, a page would like its picture or a line of text. A provider's answer can be
    // half a megabyte and take ten seconds (UI6A's console log: 550 KB in 10.8 s, beside a stream that got 0.6 Mbit/s):
    // one at a time, a newer one stops the older, and none lives on when a stream opens. Asked for again when wanted
    void requestMovieInfo(const iptv::Profile &profile, const std::string &streamId, bool glance = false);

    std::shared_ptr<const iptv::MovieInfo> movieInfo(const std::string &streamId);

    void requestSeriesInfo(const iptv::Profile &profile, const std::string &seriesId, bool force = false, bool glance = false);

    // the request for "m<id>" / "s<id>" is on its way
    bool asking(const std::string &key) const { return inFlight.count(key) != 0; }

    bool glancing() const { return !glanceKey.empty(); }

    // seconds the last details took to arrive (0: none yet): how much a glance costs here
    double detailSeconds() const { return lastDetailSeconds; }

    std::shared_ptr<const iptv::SeriesInfo> seriesInfo(const std::string &seriesId);

    // "" unless the last detail request for the id failed
    std::string detailError(const std::string &key) const;

    // changes whenever a catalog or a detail arrives
    unsigned generation() const { return gen; }

    // entries read so far by the first download of a paged (Stalker) list, 0 otherwise
    int loadingProgress(const iptv::Profile &profile, bool movies) const { return xtream.progress(profile, movies); }

private:

    template<typename Catalog>
    void open(const iptv::Profile &profile, bool movies);

    // byItself: a newer copy of a list that is shown, not asked for by anybody
    void refresh(const iptv::Profile &profile, bool movies, bool byItself = false);

    void store(std::shared_ptr<iptv::MovieCatalog> c) {
        movieCatalog = std::move(c);
        moviePaging.version++;
    }

    void store(std::shared_ptr<iptv::SeriesCatalog> c) {
        seriesCatalog = std::move(c);
        seriesPaging.version++;
    }

    // NG28: where the catalog's categories go on (a new catalog brings its own)
    struct Paging {
        std::vector<sources::PageCursor> next;   // categories with more pages, in the catalog's order
        bool busy = false;
        unsigned version = 0;                    // bumps whenever the catalog is replaced
        double retryAt = 0;                      // after a failed page (monotonic seconds)
        int pages = 0, added = 0;                // read since the catalog was loaded (log)
    };

    void setPaging(bool movies, std::vector<sources::PageCursor> more);

    template<typename Catalog>
    void more(const iptv::Profile &profile, bool movies, const sources::PageCursor &cursor);

    // the list as it may be replaced by a copy of itself with more in it; null: not now
    template<typename Catalog>
    std::function<void(sources::MoreOutcome<Catalog> &)> joining(bool movies);

    SourceService &xtream;   // routes to the Xtream or the Stalker service by the profile's source type
    std::string dir;
    std::shared_ptr<iptv::MovieCatalog> movieCatalog = std::make_shared<iptv::MovieCatalog>();
    std::shared_ptr<iptv::SeriesCatalog> seriesCatalog = std::make_shared<iptv::SeriesCatalog>();
    SectionStatus movieState;
    SectionStatus seriesState;
    Paging moviePaging, seriesPaging;
    images::LruCache<std::shared_ptr<const iptv::MovieInfo>> movieInfos{64, 4ll * 1024 * 1024};
    images::LruCache<std::shared_ptr<const iptv::SeriesInfo>> seriesInfos{12, 8ll * 1024 * 1024};
    bool mayAsk(const std::string &key, bool glance);     // false: not now. Stops the glance that has to give way

    void stopGlance();

    std::set<std::string> inFlight;                       // "m<id>" / "s<id>"
    std::string glanceKey;                                // of them the one asked for in passing ("" = none), its job
    CancelToken glanceToken;
    double lastDetailSeconds = 0;
    std::unordered_map<std::string, std::string> errors;  // same keys
    std::shared_ptr<int> epoch = std::make_shared<int>(0);  // bumps on reset(): late callbacks are dropped
    unsigned gen = 0;
    bool offlineMode = false;
    int listsAge = 1;
    bool playing = false;
    // a section's list on its way (reset() stops it: a source that was left kept its download for 38.7 s), whether it is
    // a refresh by itself, and one that waits for the end of the playback
    CancelToken loading[2];
    bool byItself[2] = {false, false};
    std::unique_ptr<iptv::Profile> waiting[2];
};

#endif // PS4IPTV_APP_VOD_LIBRARY_H
