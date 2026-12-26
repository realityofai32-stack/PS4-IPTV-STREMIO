// Waiting for the stream while the picture stands: V7's monogram in the middle, filled like a glass. How full it is, is
// what is known: the seconds in hand of the seconds the player waits for (nothing is made up, and no percentage is
// written). While neither is known the level stays low and only its surface moves.

#ifndef PS4IPTV_UI2_GLASS_H
#define PS4IPTV_UI2_GLASS_H

#include <string>

#include "moves.h"
#include "../ui/text.h"

class Playback;

namespace ui2 {

    class Liquid;

    class Glass : public Appear {
    public:
        explicit Glass(c2d::C2DObject *parent);

        // `held` / `wanted`: seconds; wanted <= 0: not known
        void set(double held, double wanted, const std::string &text);

        bool tick(double now);      // true while shown

    private:
        Liquid *liquid;
        ui::Label *line;
        c2d::RectangleShape *plate;
        float level = 0, target = 0;
        double last = -1;
    };

    // the seconds in hand, the seconds awaited, and why it takes long: the measured rates once both are known and the
    // connection is the slower one, or that nothing arrives. `quiet`: s since data last came
    void fillGlass(Glass *glass, const Playback &pb, double waited, double quiet, const std::string &instead = "");

    // how full: 0..1 (host-tested)
    float glassLevel(double held, double wanted);
}

#endif // PS4IPTV_UI2_GLASS_H
