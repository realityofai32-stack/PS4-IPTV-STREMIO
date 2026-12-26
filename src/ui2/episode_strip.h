// A season's episodes in a line (V7 Final r2, the series page): the chosen one is open and shows its plot, the others
// their picture and name. Four whole cards; the same movement as Home's Continue Watching. The frames have the shape of
// the season's pictures: wide stills, or the posters an IPTV panel sends (more, narrower cards then).

#ifndef PS4IPTV_UI2_EPISODE_STRIP_H
#define PS4IPTV_UI2_EPISODE_STRIP_H

#include "parts.h"

namespace ui2 {

    class EpisodeStrip : public c2d::RectangleShape {
    public:
        struct Episode {
            std::string title;          // "4. Sekiz Katlı Çit"
            std::string number;         // where there is no picture
            std::string plot;
            std::string state;          // "20 min left", "Watched", "Downloading 42 %"
            std::string length;         // "57 min"
            std::string image;          // address, "" = none
            float progress = 0;
        };

        EpisodeStrip(c2d::C2DObject *parent, ImageLoader &images);

        // the season's episodes (another season: `fresh`, everything at its place at once)
        void set(std::vector<Episode> list, int open, bool focused, double now, bool fresh);

        void setOpen(int open, bool focused, double now);

        void bindImages();

        bool tick(double now);          // true: something moved

        bool moving(double now) const;

        // the pictures on screen and one to each side, the open episode's first
        void addImages(std::vector<ImageRequest> &out) const;

        int visible() const { return frame.visible; }

    private:
        struct Card {
            c2d::RectangleShape *root, *ground, *text;
            c2d::Shape *slants[2] = {};
            Tile *picture;
            ui::Label *number, *title, *plot, *state, *name, *note;
            ui::ProgressBar *bar;
            Ring *ring;
            int index = -1;
            Glide x, width;
        };

        void bind(Card &c, int index);

        void arrange(double now, bool animate);

        void place(double now);

        float aspectOf(int index) const;        // its picture's, 0 = not here yet

        bool reframe();                         // true: the pictures that are here want another frame

        void dress(Card &c);                    // the card in the season's frame

        static constexpr int CARDS = 12;  // the whole ones (four wide, up to eight upright), two behind each edge
        ImageLoader &images;
        std::vector<Episode> episodes;
        std::vector<Card> cards;
        int open = 0, first = 0;
        bool focused = false, moved = false;
        episodes::Frame frame;
        bool settled = false;                   // enough of the season's pictures were seen: its frame no longer changes
    };
}

#endif // PS4IPTV_UI2_EPISODE_STRIP_H
