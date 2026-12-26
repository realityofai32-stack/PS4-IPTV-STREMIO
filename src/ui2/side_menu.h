// The side menu: every destination (screens::destinations) in one column, over the page. An opaque
// panel that slides in: what is under it is not drawn, and nothing fades. The App owns it (above the pages, below the
// messages), gives it the buttons while it is open and opens what is chosen.

#ifndef PS4IPTV_UI2_SIDE_MENU_H
#define PS4IPTV_UI2_SIDE_MENU_H

#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "motion.h"
#include "../ui/pictogram.h"
#include "../ui/scroll_math.h"
#include "../ui/text.h"

namespace ui {
    class HintBar;
}

namespace ui2 {

    class SideMenu : public c2d::RectangleShape {
    public:
        struct Entry {
            std::string text;
            ui::Pict icon = ui::Pict::None;
            std::string note;   // beside the name (running downloads)

            bool operator==(const Entry &o) const { return text == o.text && icon == o.icon && note == o.note; }
        };

        SideMenu();

        // the theme or the accent changed: closed, and in the new colours when it opens again
        void recolour();

        // tabs: how many of the entries are sections; sourceLast: the last one is the source selector
        void open(const std::vector<Entry> &entries, int tabs, bool sourceLast, int current, int focused, double now);

        void close(double now, bool atOnce = false);

        bool isOpen() const { return shown; }

        int focused() const { return at; }

        void focus(int index);

        // Up / Down, stopping at the ends
        void step(int delta) { focus(at + delta); }

        // once a pass; true: it moved (draw)
        bool tick(double now);

        bool moving(double now) const;

    private:
        struct Item {
            ui::Pictogram *icon;
            ui::Label *text, *note;
        };

        void make();

        void build(const std::vector<Entry> &entries, int tabs, bool sourceLast);

        void colour(int i);

        float itemY(int i) const;

        std::vector<Entry> built;
        int tabCount = 0;
        bool lastApart = false;
        std::vector<Item> items;
        c2d::RectangleShape *panel, *edge, *plate, *list = nullptr, *foot, *veil, *soft;
        float drawnOpen = -1;
        c2d::Shape *slash;
        ui::HintBar *hints;
        Glide slide;             // 0 closed .. 1 open
        Follow glide;    // the focus plate's y
        double last = -1;
        bool shown = false, visible = false;
        int at = 0, page = -1;
    };
}

#endif // PS4IPTV_UI2_SIDE_MENU_H
