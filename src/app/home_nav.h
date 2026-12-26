// The top navigation's shoulder buttons (host-testable). Next cycle §15: L1 / R1 (keyboard: Shift+Tab / Tab) on the
// page of a tab (Home, Discover, Live TV, Movies, Series, Local Media) open the tab before / after it at once
// (sectionStep, App::switchSection); the ends stop (no wrap).

#ifndef PS4IPTV_APP_HOME_NAV_H
#define PS4IPTV_APP_HOME_NAV_H

#include <algorithm>
#include <vector>

namespace homenav {

    // §15: L1 (dir -1) / R1 (+1) on a section's own page: the index in `tabs` (the navigation's tabs, in order) of
    // the section to open; -1: the first / last tab (nothing further that way); -2: `here` is not a tab
    template<typename T>
    int sectionStep(const std::vector<T> &tabs, T here, int dir) {
        for (size_t i = 0; i < tabs.size(); i++) {
            if (tabs[i] == here) {
                const long to = (long) i + (dir < 0 ? -1 : 1);
                return to < 0 || to >= (long) tabs.size() ? -1 : (int) to;
            }
        }
        return -2;
    }

    // NEXT1-FIX1 (owner, console run of NEXT1): L1 / R1 needed a press per page and reached Home ... Local Media only.
    // The destinations are every page of the top navigation in its order: the tabs, then Search, Favorites,
    // Downloads, Settings (screens::destinations; the source chip is a chooser, not a page). A press on a tab's page
    // opens the neighbouring destination at once, as before. Held, the button walks the navigation's highlight on
    // without building a page per step (a Movies or Series page reads its catalog), at the controller's repeat rate,
    // and the destination under the highlight opens when the button is let go. The ends stop (no wrap). The icon
    // pages keep their own L1 / R1 (Search's filters, Favorites' and Downloads' tabs, Settings' categories); at the
    // first / last of their own tabs Favorites and Downloads hand the press on to the neighbouring destination.
    class ShoulderWalk {
    public:
        // a press was taken: `index` = the destination just opened, `dir` = its button's direction
        void start(int index, int dir) {
            active = true;
            dirHeld = dir < 0 ? -1 : 1;
            opened = target = index;
        }
        // a repeat of the held button: the highlight's next destination (clamped to 0 .. count - 1); false when
        // no walk runs or the repeat is of the other button
        bool step(int dir, int count) {
            if (!active || count <= 0 || (dir < 0 ? -1 : 1) != dirHeld) {
                return false;
            }
            target = std::min(std::max(target + dirHeld, 0), count - 1);
            return true;
        }
        // the button was let go: the destination to open (-1: none, the highlight stayed on the open page)
        int release() {
            if (!active) {
                return -1;
            }
            active = false;
            return target != opened ? target : -1;
        }
        void cancel() { active = false; }
        bool walking() const { return active; }
        int highlighted() const { return active ? target : -1; }
        int direction() const { return dirHeld; }

    private:
        bool active = false;
        int dirHeld = 1, opened = -1, target = -1;
    };
}

#endif // PS4IPTV_APP_HOME_NAV_H
