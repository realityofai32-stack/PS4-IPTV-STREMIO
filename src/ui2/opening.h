// A film, episode or channel on its way: its picture over the whole screen, the title in the title face, a line that
// runs while something is awaited, and what is awaited (V7 Final r2). No percentage: nobody knows how long it takes.

#ifndef PS4IPTV_UI2_OPENING_H
#define PS4IPTV_UI2_OPENING_H

#include "parts.h"

class App;

namespace ui2 {

    class Opening : public Appear {
    public:
        explicit Opening(c2d::C2DObject *parent);

        // `key`: ArtBook's. Only the landscape picture is ever shown: at once when it is in memory (the page before showed
        // it), else it is loaded and fades in; until then, or without one, the plain page. Called again as long as it is shown
        void set(App &app, const std::string &key, const std::string &title, const std::string &line);

        void setStatus(const std::string &text, const std::string &source);     // what is awaited; the stream asked for

        bool tick(double now);

        void leave();           // it goes over into the film; the picture is given back once it has gone

    private:
        void picture(App &app);

        Scene *scene;
        ui::Label *title, *line, *status, *source;
        Sweep *sweep;
        std::string shown, wanted, named, asked;
    };
}

#endif // PS4IPTV_UI2_OPENING_H
