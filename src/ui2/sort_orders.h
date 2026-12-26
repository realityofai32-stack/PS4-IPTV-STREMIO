// The orders a list can have, as rows of the order panel (sort_panel.h). Host-tested.

#ifndef PS4IPTV_UI2_SORT_ORDERS_H
#define PS4IPTV_UI2_SORT_ORDERS_H

#include <string>
#include <vector>

#include "../i18n/i18n.h"
#include "../iptv/sorting.h"

namespace ui2 {

    // one row: an order in one or both directions
    struct Order {
        std::string name;
        iptv::SortMode modes[2] = {iptv::SortMode::Provider, iptv::SortMode::Provider};
        std::string ways[2];        // empty: this order has no direction
        bool turns() const { return modes[0] != modes[1]; }
    };

    inline std::vector<Order> ordersOf(const iptv::SortSupport &support, iptv::ContentType type) {
        using i18n::tr;
        using iptv::SortMode;
        const auto order = [](const std::string &name, SortMode a, const std::string &way = "", SortMode b = SortMode::Count, const std::string &other = "") {
            Order o;
            o.name = name;
            o.modes[0] = a;
            o.modes[1] = b == SortMode::Count ? a : b;
            o.ways[0] = way;
            o.ways[1] = other;
            return o;
        };
        std::vector<Order> out = {order(tr("sort.provider"), SortMode::Provider),
                                  order(tr("ui2.sort.name"), SortMode::TitleAZ, tr("sort.az"), SortMode::TitleZA, tr("sort.za"))};
        if (support.supports(SortMode::AddedNewest)) {
            out.push_back(order(tr(type == iptv::ContentType::Series ? "ui2.sort.updated" : "ui2.sort.added"),
                                SortMode::AddedNewest, tr("ui2.sort.newest"), SortMode::AddedOldest, tr("ui2.sort.oldest")));
        }
        if (support.supports(SortMode::YearNewest)) {
            out.push_back(order(tr("ui2.sort.year"), SortMode::YearNewest, tr("ui2.sort.newest"), SortMode::YearOldest, tr("ui2.sort.oldest")));
        }
        if (support.supports(SortMode::RatingHigh)) {
            out.push_back(order(tr("ui2.sort.rating"), SortMode::RatingHigh, tr("ui2.sort.highest")));
        }
        if (support.supports(SortMode::RecentlyWatched)) {
            out.push_back(order(tr("sort.recently_watched"), SortMode::RecentlyWatched));
        }
        return out;
    }
}

#endif // PS4IPTV_UI2_SORT_ORDERS_H
