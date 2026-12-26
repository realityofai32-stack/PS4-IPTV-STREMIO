// Favorites of the Stremio source that no loaded list has (host-testable, no networking).
//
// 2026-12-26 (owner's console): three series were favorites, the page said 3 and showed one. A favorite is saved as an
// id, and every page shows it through the loaded lists; a title found by search or opened from the history is often in
// none of them (the lists open with each catalog's first page). It was counted, and could be neither seen nor opened.
// So such titles join the list in memory, as the account's library titles do when a list is loaded: under Library, at
// the end, where they move no other title (screens hold places). Nothing about it is saved.
#ifndef PS4IPTV_APP_FAVORITE_TITLES_H
#define PS4IPTV_APP_FAVORITE_TITLES_H

#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../iptv/catalog.h"

namespace favtitles {

    inline iptv::Movie title(const iptv::Movie *, const std::string &id, const std::string &name, const std::string &poster) {
        iptv::Movie m;
        m.streamId = id;
        m.name = m.title = name;
        m.icon = poster;
        return m;
    }

    inline iptv::Series title(const iptv::Series *, const std::string &id, const std::string &name, const std::string &poster) {
        iptv::Series s;
        s.seriesId = id;
        s.name = s.title = name;
        s.cover = poster;
        return s;
    }

    inline std::string &posterOf(iptv::Movie &m) { return m.icon; }

    inline std::string &posterOf(iptv::Series &s) { return s.cover; }

    // a name that says something: an add-on's title without one gets its id as its name
    inline bool named(const std::string &name, const std::string &id) { return !name.empty() && name != id; }

    // the favorites the list does not have, or has without a name
    template<typename T>
    std::vector<std::string> lacking(const iptv::ItemCatalog<T> &list, const std::set<std::string> &favorites) {
        std::vector<std::string> out;
        for (const auto &id: favorites) {
            const T *t = list.find(id);
            if (t == nullptr || !named(t->title, id)) {
                out.push_back(id);
            }
        }
        return out;
    }

    template<typename T>
    struct Joined {
        std::vector<iptv::Category> categories;
        std::vector<T> items;
        std::vector<std::string> library;     // the library's titles, for ItemCatalog::shareCategory
        int changed = 0;
    };

    // the list with these titles in it: a new one at the end, in the library's category; one it has without a name gets
    // its name and poster where it is
    template<typename T>
    Joined<T> join(const iptv::ItemCatalog<T> &list, const std::vector<T> &titles, const iptv::Category &library, size_t most) {
        Joined<T> out;
        out.items = list.items();
        out.categories = list.categories();
        std::unordered_set<std::string> in;
        for (T t: titles) {
            const std::string id = iptv::itemId(t);
            const int at = list.indexOf(id);
            if (id.empty() || (at < 0 && out.items.size() >= most) || !in.insert(id).second) {
                continue;
            }
            out.library.push_back(id);
            if (at < 0) {
                t.categoryId = library.id;
                out.items.push_back(std::move(t));
            } else if (!named(out.items[(size_t) at].title, id)) {
                T &there = out.items[(size_t) at];
                there.name = t.name;
                there.title = t.title;
                if (posterOf(there).empty()) {
                    posterOf(there) = posterOf(t);
                }
            } else {
                continue;
            }
            out.changed++;
        }
        bool has = false;
        for (const auto &c: out.categories) {
            has |= c.id == library.id;
        }
        if (!has) {
            out.categories.insert(out.categories.begin(), library);
        }
        for (int i: list.inCategory(library.id)) {
            const std::string &id = iptv::itemId(list.items()[(size_t) i]);
            if (in.insert(id).second) {
                out.library.push_back(id);
            }
        }
        return out;
    }
}

#endif // PS4IPTV_APP_FAVORITE_TITLES_H
