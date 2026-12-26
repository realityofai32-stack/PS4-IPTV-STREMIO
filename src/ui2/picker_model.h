// The source picker's list logic (host-testable): it never sorts, merges or hides anything. The rows come in the
// account's order; this only finds the add-ons' groups in them and where the view goes.

#ifndef PS4IPTV_UI2_PICKER_MODEL_H
#define PS4IPTV_UI2_PICKER_MODEL_H

#include <algorithm>
#include <string>
#include <vector>

#include "../ui/scroll_math.h"

namespace ui2 {

    struct AddonGroup {
        int first = 0, count = 0;   // rows
    };

    // neighbouring rows of one add-on (addons: every row's add-on, in the list's order)
    inline std::vector<AddonGroup> addonGroups(const std::vector<std::string> &addons) {
        std::vector<AddonGroup> out;
        for (size_t i = 0; i < addons.size(); i++) {
            if (out.empty() || addons[i] != addons[i - 1]) {
                out.push_back({(int) i, 0});
            }
            out.back().count++;
        }
        return out;
    }

    inline int groupOf(const std::vector<AddonGroup> &groups, int row) {
        for (size_t g = 0; g < groups.size(); g++) {
            if (row < groups[g].first + groups[g].count) {
                return (int) g;
            }
        }
        return -1;
    }

    // R1 (dir +1): the next add-on's first row. L1 (-1): this add-on's first row, from there the one before's. The ends
    // stay where they are.
    inline int addonStep(const std::vector<AddonGroup> &groups, int row, int dir) {
        const int g = groupOf(groups, row);
        if (g < 0) {
            return row;
        }
        if (dir > 0) {
            return g + 1 < (int) groups.size() ? groups[(size_t) g + 1].first : row;
        }
        return row > groups[(size_t) g].first ? groups[(size_t) g].first : g > 0 ? groups[(size_t) g - 1].first : row;
    }

    // Another add-on answered and the focused row moved from `before` to `now`: the first row on screen so that the
    // focused row stays where the viewer sees it (as far as the list's ends allow)
    inline int keepPlace(int first, int before, int now, int visible, int count) {
        const int last = std::max(0, count - visible);
        const int moved = std::min(std::max(first + now - before, 0), last);
        return scroll::firstVisible(now, moved, visible, count, 0);
    }

    // where an add-on's name stands (in rows, from the list's top) while the list shows rows from `top`: at its first
    // row, held at the top of the view until its last row leaves
    inline float spineRow(const AddonGroup &g, float top) {
        return std::min(std::max(top, (float) g.first), (float) (g.first + g.count - 1));
    }
}

#endif // PS4IPTV_UI2_PICKER_MODEL_H
