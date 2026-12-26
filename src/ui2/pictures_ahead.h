// What the viewer will probably look at next, in that order, for the image loader to fetch while nothing else needs the
// connection (images/ahead.h decides how much, from what this connection really brings):
//   1. what the page on top names itself (Screen::likely): the rows below, the shelf's next titles
//   2. Discover's first shelves, posters and the landscape pictures their titles show under the focus
//   3. the first posters of Films and Series, then more of all of them
// Films' and series' lists are read a moment after Home came to rest, one after the other, so that the next page opens
// with its posters. A source that names a title's landscape picture only in its details (Xtream, portals) is asked for a
// few of them, one every 3 s, where its details come quickly: the addresses are remembered (art_book.h).
// Nothing of this runs while a stream is open, on the loading screen, under a dialog or during a console test.

#ifndef PS4IPTV_UI2_PICTURES_AHEAD_H
#define PS4IPTV_UI2_PICTURES_AHEAD_H

#include <string>
#include <vector>

#include "title_art.h"
#include "../images/image_loader.h"

class Screen;

namespace ui2 {

    class PicturesAhead {
    public:
        explicit PicturesAhead(App &a) : app(a), asker(a, false, 3) {}

        // every frame. moving: something glides or a button was just pressed. playing: a stream is open or opening.
        // allowed: a page of its own is on top (no loading screen, dialog, test)
        void tick(double now, Screen *top, bool moving, bool playing, bool downloading, bool allowed);

    private:
        static constexpr double REST = 0.6;         // s without a movement before a plan is made
        static constexpr double LISTS_AFTER = 2.5;  // s a page stands before the films' and series' lists are read

        static constexpr double REPLAN_AFTER = 5;   // s: 4-6 ms of the main thread each time
        static constexpr double SAVE_EVERY = 20;    // s between two looks at whether the small files must be written

        std::string listsNow() const;

        void readLists(double now);

        void planLists();

        App &app;
        DetailAsker asker;
        std::vector<ImageLoader::Likely> general;   // what does not depend on the page on top
        std::string lists;
        Screen *page = nullptr;
        double pageSince = 0, movedAt = 0, plannedAt = -1, saveAt = 0;
        images::Ahead::Speed plannedSpeed = images::Ahead::Speed::Unknown;
        double replanAt = 0;                        // not again before this for new addresses alone
        size_t known = 0;                           // addresses in the art book when the plan was made
    };
}

#endif // PS4IPTV_UI2_PICTURES_AHEAD_H
