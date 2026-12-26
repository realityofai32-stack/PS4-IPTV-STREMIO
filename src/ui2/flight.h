// From page to page (V7 Final r2): the picture of the new page grows out of the card that opened it (Scene::flyFrom);
// on the way back a stand-in lands on the card. Only a picture that is in memory at that moment moves: nothing is
// loaded for it and nothing waits for it.

#ifndef PS4IPTV_UI2_FLIGHT_H
#define PS4IPTV_UI2_FLIGHT_H

#include "motion.h"
#include "parts.h"

namespace ui2 {

    class Flight : public c2d::RectangleShape {
    public:
        static constexpr double OPEN = 0.28, BACK = 0.24;       // seconds

        Flight();

        // before the page `from` is left / removed
        void leave(c2d::C2DObject *from, bool back, double now);

        // after the page on top has run once: it knows its picture by then
        void arrive(c2d::C2DObject *page, double now);

        bool tick(double now);

        bool moving(double now) const { return texture != nullptr && !way.settled(now); }

        void stop();

        bool wanting() const { return wanted; }     // between leave and arrive: a picture will move

    private:
        c2d::FloatRect start, end;
        std::shared_ptr<c2d::Texture> texture;      // the stand-in's
        c2d::Vector2i size;
        Glide way{1};
        bool wanted = false, back = false;
    };
}

#endif // PS4IPTV_UI2_FLIGHT_H
