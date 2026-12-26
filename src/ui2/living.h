// The page's ground while the app runs (UI7): the pictures of ui2/ground.h, each slowly becoming the next, and, in the
// theme lit by the title in focus, the last title's light becoming the next one's.
//
// The first picture is there at once; the others are painted behind, one after another, once the app has come to rest.
// While it moves a frame costs one more picture on the graphics side, and the page is drawn some twenty times a second
// where nothing else moves: the light changes by less than a level from one to the next. It rests while a film plays, when
// nobody has pressed a button for minutes, and where the viewer turned the app's movements off.
// UI thread only (the painting itself is the class's own thread).

#ifndef PS4IPTV_UI2_LIVING_H
#define PS4IPTV_UI2_LIVING_H

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "cross2d/c2d.h"
#include "ground.h"
#include "moves.h"
#include "../images/corners.h"
#include "../ui/theme.h"

namespace ui2 {

    class Living {
    public:
        static Living &get();

        struct Now {
            c2d::Texture *first = nullptr, *second = nullptr;
            float part = 0;             // how much of the second lies over the first
        };

        // what a page draws in this pass
        Now now();

        // every pass; still: nothing of the ground moves. True: the page is to be drawn again
        bool tick(double t, bool still);

        // the title in focus has these colours (nothing happens in the other themes)
        void light(const images::Corners &corners);

        // of a picture of the image loader; false: there is none (yet)
        template<class Set> bool lightOf(const Set &set) {
            if (!litByTitles() || set == nullptr || set->variants.empty()) {
                return false;
            }
            light(set->corners);
            return true;
        }

        static bool litByTitles() { return theme::look().light == palette::Light::Cover; }

    private:
        void fit();                     // to the theme that is worn

        void paint(const palette::Look &look, int from, int to);

        void stopPainting();

        std::shared_ptr<c2d::Texture> take();       // the next painted picture, nullptr: none yet

        std::vector<std::shared_ptr<c2d::Texture>> keys;
        int of = -1;                    // theme::worn().stamp
        double wornAt = 0, last = 0, round = 0, asked = 0;
        bool seen = false;              // drawn since the last time a drawing was asked for

        std::thread painter;
        std::atomic<bool> stop{false}, busy{false};
        std::mutex lock;                // of `painted`
        std::vector<std::vector<uint8_t>> painted;
        size_t taken = 0;

        images::Corners wanted{}, shown{};
        double wantedAt = 0;
        Glide comes{1};
        bool coming = false;
    };
}

#endif // PS4IPTV_UI2_LIVING_H
