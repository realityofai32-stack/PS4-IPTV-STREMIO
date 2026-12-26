// What is on a channel now (the new Live TV page): the session's guide cache (iptv/epg.h) that the player's guide panel
// fills too, and the same request for one channel. A page asks for the focused channel once the focus has rested.

#ifndef PS4IPTV_UI2_CHANNEL_GUIDE_H
#define PS4IPTV_UI2_CHANNEL_GUIDE_H

#include <memory>
#include <string>

#include "parts.h"
#include "../iptv/epg.h"

class App;

namespace ui2 {

    // the title of the programme on air when the cache has it, else "" (never asks)
    std::string onAir(App &app, const iptv::LiveChannel &channel);

    // asks the source for the channel's guide when it has one and the cached answer is due; one request at a time
    void askGuide(App &app, const iptv::LiveChannel &channel);

    // beside the channel list: the channel's programme picture or identity, what is on, how long, what comes next
    class ChannelPane : public c2d::RectangleShape {
    public:
        ChannelPane(c2d::C2DObject *parent, App &app);

        void set(const iptv::LiveChannel *channel, const std::string &group);     // nullptr: nothing focused

        void refresh(double now);

        bool tick(double now);      // the minute changed or an answer came: drawn again

    private:
        App &app;
        iptv::LiveChannel channel;
        bool shown = false;
        std::string group;
        Identity *stage;
        ui::Label *who, *title, *left, *about;
        ui::ProgressBar *bar;
        struct Next {
            ui::Label *time, *title;
        } next[2];
        double last = -1;
        epg::Cache::State state = epg::Cache::State::Missing;
    };
}

#endif // PS4IPTV_UI2_CHANNEL_GUIDE_H
