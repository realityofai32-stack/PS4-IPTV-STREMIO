// V7's shared parts (V7 Final r2): page header with the menu strip, poster tiles, wide cards, landscape
// scenes, the focus ring. Pictures are drawn from textures the image loader holds; a part keeps what it shows alive.

#ifndef PS4IPTV_UI2_PARTS_H
#define PS4IPTV_UI2_PARTS_H

#include <memory>
#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "geometry.h"
#include "motion.h"
#include "moves.h"
#include "../images/image_loader.h"
#include "../platform/input_actions.h"
#include "../ui/components.h"
#include "../ui/pictogram.h"
#include "../ui/text.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

namespace iptv {
    enum class SourceType;
}

namespace screens {
    enum class Section;
}

namespace ui2 {

    void show(c2d::C2DObject *o, bool on);

    c2d::Color faded(c2d::Color c, float opacity);   // 0..1 of the colour's own alpha

    // the part of a picture that fills w x h, at `anchor` (0 left / top .. 1), drawn in `shape` (its size is set)
    void cover(c2d::RectangleShape *shape, const c2d::Vector2i &image, float w, float h, float anchorX = 0.5f,
               float anchorY = 0.5f);

    ui::Label *titleLabel(c2d::C2DObject *parent, unsigned size, float x, float width, int lines);

    // a page's own name: in the theme's title face where it has one of its own (V7's pages are named in Inter)
    ui::Weight headingWeight(const std::string &text);

    void setTitleText(ui::Label *label, const std::string &text);   // the title's face, or Inter when it lacks a letter

    ui::Pict sourceIcon(iptv::SourceType type);

    // the section's icon in the menu and its strip
    ui::Pict sectionIcon(screens::Section section);

    // the focus ring: 3 px, 4 px outside what it marks
    class Ring : public c2d::RectangleShape {
    public:
        explicit Ring(c2d::C2DObject *parent);

        void around(float x, float y, float w, float h);

        // the focus was (dx, dy) from here a moment ago: the ring comes from there
        void from(float dx, float dy);

        void onUpdate() override;

        void onDraw(c2d::Transform &transform, bool draw) override;

    private:
        void place();

        c2d::Vector2f at, off;
        double last = -1;
        Glide light{1};
        bool seen = false;
    };

    // the closed menu at the left edge: the V7 mark, the places' icons, the slash at the page's own
    // (it comes from where it was on the page before)
    class MenuStrip : public Still {
    public:
        explicit MenuStrip(screens::Section current);

        void onUpdate() override;

        void onDraw(c2d::Transform &transform, bool draw) override;

    private:
        c2d::Shape *mark = nullptr;
        float place = 0;
        Glide way;
    };

    // title at the left, the source's name and the clock at the right; pages of a section have the strip as well
    class PageHeader : public c2d::RectangleShape {
    public:
        PageHeader(c2d::C2DObject *parent, const std::string &title, screens::Section section);

        ~PageHeader() override;

        void setClock(const std::string &time) { clock->setText(time); }

        ui::Label *title() const { return name; }

        void setSubtitle(const std::string &text);

        void setNotice(const std::string &text, bool warning = true);   // left of the source's name

        void setLift(float y);          // the page moved up by y: its title goes with it, the status leaves

        float titleRight() const { return header::X + name->width(); }

        bool strip() const { return hasStrip; }

        static std::vector<PageHeader *> &all();

        static PageHeader *of(const c2d::C2DObject *page);

    private:
        const c2d::C2DObject *page;
        ui::Label *clock, *name, *source = nullptr, *subtitle = nullptr, *notice = nullptr;
        ui::Pictogram *icon = nullptr;
        c2d::RectangleShape *status;
        float statusLeft = 0;
        bool hasStrip;
    };

    // the line between the menu strip and the page: it goes out towards the picture's upper and lower edge
    c2d::RectangleShape *hairline(c2d::C2DObject *parent, float x);

    // a poster or picture filling its rectangle; without one: the title on a raised surface, with the slash
    class Tile : public c2d::RectangleShape {
    public:
        Tile(c2d::C2DObject *parent, const c2d::FloatRect &rect, unsigned textSize = theme::LABEL);

        // `plain`: without a picture nothing is written on the tile (its picture is on its way)
        void set(const std::string &title, const std::shared_ptr<c2d::Texture> &texture, const c2d::Vector2i &size, bool plain = false);

        void set(const std::string &title, const std::shared_ptr<ImageSet> &image, bool plain = false);

        void setDim(bool dim);

        void place(const c2d::FloatRect &rect);     // another place and size; its picture fills it again

        void setOpacity(float o);

        void setProgress(float fraction);

        void setMarks(bool watched, bool downloaded);

        bool hasPicture() const { return shown != nullptr; }

        void onUpdate() override;

    private:
        void colour();

        c2d::RectangleShape *image;
        ui::Label *text;
        c2d::Shape *mark;
        ui::ProgressBar *bar = nullptr;
        c2d::RectangleShape *watchedMark = nullptr, *savedMark = nullptr;
        std::shared_ptr<c2d::Texture> shown;
        c2d::Vector2i shownSize;
        std::string current;
        bool dim = false, glows = false, bare = false;
        Glide bright{1};
        Glide comes{1};         // its picture came after the title was shown: it fades in over the plain tile
        float opacity = 1;
    };

    // a small channel logo's ground: light under a dark logo, else the plain tile (after LogoView::set)
    void logoGround(ui::LogoView *view, const std::shared_ptr<ImageSet> &logo);

    // V7's slant as two quiet bands over a plain surface of this size
    void slants(c2d::C2DObject *parent, const c2d::Vector2f &box, c2d::Shape *out[2]);

    // who a channel is, without a programme picture: its logo on a plain surface with two slanted bands, or its name
    class Identity : public c2d::RectangleShape {
    public:
        // `inner`: where the logo or name stands (in `rect`; empty: all of it)
        Identity(c2d::C2DObject *parent, const c2d::FloatRect &rect, const c2d::FloatRect &inner = c2d::FloatRect());

        void set(const std::string &name, const std::shared_ptr<ImageSet> &logo);

    private:
        c2d::FloatRect area;
        c2d::RectangleShape *plate, *image;
        ui::Label *text;
        std::shared_ptr<c2d::Texture> shown;
    };

    // Home's wide card: 308 x 174 picture, name and one line under it
    class WideCard : public c2d::RectangleShape {
    public:
        static constexpr float W = 308, H = 174, PITCH = 326;

        WideCard(c2d::C2DObject *parent, float x, float y);

        void setText(const std::string &title, const std::string &note, float progress);

        // The landscape picture if there is one (it fades in). A title without: as Home's open card shows it, its poster
        // as high as the card (ImageKind::PosterSmall, made for this place) and the words beside it, so that the frame
        // ends where the picture does. `coming`: the landscape picture is on its way: the card waits for it, no other
        // picture stands in
        void setPicture(const std::string &title, const std::shared_ptr<ImageSet> &wide, const std::shared_ptr<ImageSet> &poster,
                        bool coming);

        void setChannel(const std::string &name, const std::shared_ptr<ImageSet> &logo);

        void setFocused(bool on);

        static constexpr float POSTER_W = 116;

    private:
        void place(bool beside);         // the words beside the poster, or under the card

        Tile *picture, *poster;
        c2d::RectangleShape *ground;
        Identity *identity = nullptr;
        ui::Label *title, *note, *innerTitle, *innerNote;
        ui::ProgressBar *bar = nullptr;
    };

    // A title's landscape picture, its left and lower edges melting into the page. The next title's fades in over it, or it
    // fades out when the next one has none yet: never an empty frame, never a jump. The title's poster, framed, only on
    // a page that gives it a place (posterRect) and only once it is certain that there is no landscape picture
    class Scene : public c2d::RectangleShape {
    public:
        Scene(c2d::C2DObject *parent, const c2d::FloatRect &rect, const c2d::FloatRect &posterRect = c2d::FloatRect(), bool edges = true);

        // `key`: the title. The picture that shows a title stays until another title comes
        void set(const std::string &key, const std::string &title, const std::shared_ptr<ImageSet> &backdrop,
                 const std::shared_ptr<ImageSet> &posterImage, bool posterWanted, double now);

        bool tick(double now);          // true: something moved

        // a picture on its way out of its card is there from the first moment: the page's texts come in around it
        void onDraw(c2d::Transform &transform, bool draw) override;

        bool moving(double now) const { return !fade.settled(now) || !flight.settled(now) || !gone.settled(now) || !framed.settled(now); }

        // the picture shown grows from `from` (in this scene's coordinates) into its place
        void flyFrom(const c2d::FloatRect &from, double now, double seconds);

        bool landscape() const { return shown != nullptr; }

        const std::shared_ptr<c2d::Texture> &picture() const { return shown; }

        const c2d::Vector2i &pictureSize() const { return size; }

    private:
        void shade(const c2d::FloatRect &r);

        void leave(double now);         // the picture shown becomes the one that goes

        static constexpr double COMES = 0.32, GOES = 0.26;      // seconds

        c2d::RectangleShape *image, *before;
        std::vector<c2d::RectangleShape *> shades;
        Tile *poster = nullptr;
        std::shared_ptr<c2d::Texture> shown, last;
        std::string shownKey;
        Glide fade{1}, flight{1}, gone{0}, framed{0};
        c2d::FloatRect origin;
        c2d::Vector2i size;
        float drawn = -1, flown = 1, left = -1, frame = -1;
        bool under = false;             // the picture that goes stays whole below the one that comes
    };

    // the rectangle at `t` (0..1) of the way
    c2d::FloatRect between(const c2d::FloatRect &a, const c2d::FloatRect &b, float t);

    // a title's own picture: the backdrop once it is there, the poster when the title has none (`known`: its details are
    // in, or cannot come), nothing while that is open
    void showScene(Scene *scene, ImageLoader &images, const std::string &key, const std::string &title, const std::string &backdrop,
                   const std::string &poster, ImageKind posterKind, bool known, double now);

    // what a list's keys step through, beside a page's title: [L2] name count [R2]
    class Pager : public c2d::RectangleShape {
    public:
        Pager(c2d::C2DObject *parent, float x, float middleY);

        void set(const std::string &name, const std::string &count, float maxWidth);

    private:
        std::string shown;
    };

    // tabs in a line: names with counts, the open one underlined; [L2] and [R2] at the ends when there is more than one
    class Tabs : public c2d::RectangleShape {
    public:
        struct Tab {
            std::string name, count;
            bool off = false;               // nothing in it

            bool operator==(const Tab &o) const { return name == o.name && count == o.count && off == o.off; }
        };

        Tabs(c2d::C2DObject *parent, float x, float y, actions::Action keys = actions::Action::Page);

        void set(const std::vector<Tab> &tabs, int open);

        // seasons: a long line scrolls so that the open tab is whole inside `width`
        void setWidth(float width) { room = width; }

        void setFocused(int tab);           // -1: none of the tabs has the focus

        float width() const { return total; }

        void onUpdate() override;

    private:
        void place(bool animate);

        void draw(double now);

        struct View {
            ui::Label *name, *count;
            float x, w;
        };

        std::vector<Tab> shown;
        std::vector<View> views;
        actions::Action keys;
        actions::Device drawnFor = actions::Device::Controller;
        c2d::RectangleShape *left = nullptr, *right = nullptr, *band = nullptr, *underline = nullptr;
        Glide lineX, lineW, roll;
        int open = -1, focused = -1;
        float room = 0, total = 0, before = 0;
        bool rests = true;
    };

    // an empty, failed or unavailable page: icon, title, explanation
    class Notice : public c2d::RectangleShape {
    public:
        explicit Notice(c2d::C2DObject *parent, float x = header::X, float y = 360, float width = header::W);

        void set(ui::Pict icon, const std::string &title, const std::string &text);

        // a page's state text: the first line is the title
        void setLines(ui::Pict icon, const std::string &text);

        void hide() { show(this, false); }

    private:
        ui::Pictogram *icon = nullptr;
        ui::Label *title, *text;
    };

    // where pictures and lines will be, breathing while they load
    class Skeleton : public c2d::RectangleShape {
    public:
        Skeleton(c2d::C2DObject *parent, const std::vector<c2d::FloatRect> &shapes);

        bool tick(double now);     // true while shown

    private:
        std::vector<c2d::RectangleShape *> boxes;
    };

    // a row of a management page: an icon (or none), the name, what it is, its state at the right
    class ManageRow : public ui::RowFrame {
    public:
        ManageRow(float w, float h);

        void set(ui::Pict icon, const std::string &name, const std::string &text, const std::string &state, bool focused);

        void setNameColor(const c2d::Color &c) { name->setColor(c); }

        void setStateColor(const c2d::Color &c) { state->setColor(c); }

    private:
        ui::Pictogram *icon = nullptr;
        ui::Label *name, *text, *state;
    };

    // something runs and nobody knows how long: a thin line with the slash going to and fro (never a made-up percentage)
    class Sweep : public c2d::RectangleShape {
    public:
        Sweep(c2d::C2DObject *parent, float x, float y, float width);

        bool tick(double now);     // true while shown

    private:
        c2d::Shape *mark;
    };

    // a name wider than `room` says it shorter (measured as when it is chosen: it does not change with the focus)
    void orShorter(ui::Label *label, float room, bool chosen, const std::string &shorter);

    // a thin line of progress, square ends (cards, details)
    ui::ProgressBar *line(c2d::C2DObject *parent, float x, float y, float w, float h = 4, bool onPicture = false);
}

#endif // PS4IPTV_UI2_PARTS_H
