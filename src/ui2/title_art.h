// The landscape picture of a film or series. An IMDb title of a Stremio source: the address is known at once
// (art_book.h, imdbPicture). Any other: from the title's details, those in memory, else what was learned from them before
// (ui2::art()). A page asks for the details of the focused title once it has rested there, and, one after the other, for
// those of the cards that need a picture; one request at a time (VodLibrary: glance).

#ifndef PS4IPTV_UI2_TITLE_ART_H
#define PS4IPTV_UI2_TITLE_ART_H

#include <deque>
#include <set>
#include <string>
#include <vector>

class App;

namespace ui2 {

    // `key`: ArtBook::movie(id) / series(id). "" = unknown or none. small: for a card
    std::string artOf(App &app, const std::string &key, bool small = false);

    class DetailAsker {
    public:
        // details that say more than a picture's address (plot, genre) are wanted: ask although the address is known
        explicit DetailAsker(App &a, bool textToo = false, double seconds = 0.5) : every(seconds), app(a), text(textToo) {}

        void rest(const std::string &key, double now, double seconds = 0.35);   // the focus came to `key` ("" = nothing)

        void pictures(const std::vector<std::string> &keys);     // cards on this page whose picture is not known

        bool coming(const std::string &key) const;              // the title's details are on their way

        void tick(double now);

    private:
        void ask(const std::string &key);

        bool allowed() const;

        static constexpr size_t LATER_MOST = 12;
        static constexpr double QUICK = 1.5;     // s

        std::deque<std::string> later;
        double next = 0;
        double every;                            // s between two of `later`
        App &app;
        bool text;
        std::string waiting;
        double due = 0;
    };
}

#endif // PS4IPTV_UI2_TITLE_ART_H
