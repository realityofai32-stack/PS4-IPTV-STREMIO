// Settings > Appearance > Theme: every theme of V7 Player (ui/looks.h) with a page of the app drawn in it.
//
//   Themes
//   ┌───────────────────────────────┐  Midnight            its name, what it is for, its colours
//   │ a small page: menu, pictures, │  Deep navy with ...
//   │ buttons, a list, a switch     │
//   │                               │  Colour  ▇ ▇ ▇ ▇ ▇ ▇
//   └───────────────────────────────┘
//   [V7] [Black] [Midnight] [Aurora] [Ember] [Cinema] [Neon] [Graphite] ...
//
// Left / Right: the page above crosses over to that theme at once (nothing of the app changes yet). Up: the theme's
// colours (UI7: one choice a theme, src/ui/tones.h); every theme keeps its own. Cross, from
// anywhere: applied and saved. The page's pictures are the viewer's own last watched titles; without any, the letters'
// tiles.

#include <algorithm>

#include "common.h"
#include "../i18n/i18n.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../ui2/geometry.h"
#include "../ui2/motion.h"
#include "../ui2/living.h"
#include "../ui2/moves.h"
#include "../ui2/parts.h"
#include "../ui2/shapes.h"
#include "../ui2/title_art.h"
#include "../ui2/ui2.h"

using namespace c2d;
using i18n::tr;
using palette::Accent;
using palette::Look;
using palette::Rgba;

namespace {

    namespace T = ui2::themes;

    // a page of the app in small, in any theme's colours
    class Preview : public RectangleShape {
    public:
        Preview(C2DObject *parent, float x, float y) : RectangleShape(FloatRect(x, y, T::PAGE_W, T::PAGE_H)) {
            setFillColor(theme::none());
            box(FloatRect(0, 0, T::PAGE_W, T::PAGE_H), [](const Look &l) { return l.background; });
            for (RectangleShape *&g: grounds) {         // its light: the one before and the one now
                g = new RectangleShape(FloatRect(0, 0, T::PAGE_W, T::PAGE_H));
                g->setCornersRadius(theme::RADIUS_SMALL);
                g->setCornerPointCount(8);
                g->setFillColor(theme::untinted());
                add(g);
                ui2::show(g, false);
            }
            // the menu's strip
            stripLine = box(FloatRect(T::STRIP, 0, 1, T::PAGE_H), [](const Look &l) { return l.divider; }, Flat);
            const ui::Pict icons[] = {ui::Pict::Home, ui::Pict::Compass, ui::Pict::LiveTv, ui::Pict::Movies, ui::Pict::Series, ui::Pict::Sliders};
            for (int i = 0; i < 6; i++) {
                const float iy = 116 + (float) i * 58 + (i == 5 ? 90 : 0);
                if (i == 0) {
                    slash(18, iy - 4, 0.9f);
                }
                auto *p = new ui::Pictogram(icons[i], 24, theme::textMuted());
                p->setPosition(38, iy);
                add(p);
                paint([p](const Color &c) { p->setColor(c); }, i == 0 ? Of([](const Look &l) { return l.textStrong; }) : Of([](const Look &l) { return l.textMuted; }));
            }
            heading = text(tr("nav.home"), theme::HEADING, 116, 26, ui::Weight::Title, [](const Look &l) { return l.textPrimary; }, 400);
            // the open title (its cover beside its name when it has no wide picture, as on Home) and the shut ones
            ui2::slants(box(FloatRect(116, 96, 492, 277), [](const Look &l) { return l.surface; }, Round), Vector2f(492, 277), bands);
            for (Shape *b: bands) {
                paint([b](const Color &c) { b->setFillColor(c); }, [](const Look &l) { return l.surfaceElevated; });
            }
            coverTile = box(FloatRect(132, 112, 163, 245), [](const Look &l) { return l.monogram[2]; }, Round);
            cover = new RectangleShape(FloatRect(132, 112, 163, 245));
            cover->setCornerPointCount(8);
            cover->setFillColor(theme::untinted());
            add(cover);
            ui2::show(cover, false);
            beside = text("", theme::HEADING, 319, 122, ui::Weight::Title, [](const Look &l) { return l.textStrong; }, 272);
            beside->setMaxLines(3);
            picture(FloatRect(116, 96, 492, 277), 0);
            ui2::show(letterTiles[0], false);
            ring = new RectangleShape(FloatRect(112, 92, 500, 285));        // the focused one
            ring->setCornerPointCount(8);
            ring->setFillColor(theme::none());
            ring->setOutlineThickness(3);
            add(ring);
            paint([this](const Color &c) { ring->setOutlineColor(c); }, [](const Look &l) { return l.accent.accent; });
            for (int i = 0; i < 3; i++) {
                picture(FloatRect(624 + (float) i * 160, 96, 148, 222), i + 1);
                box(FloatRect(624 + (float) i * 160, 334, 148, 4), [](const Look &) { return palette::PROGRESS_TRACK; }, Flat);
                bar(FloatRect(624 + (float) i * 160, 334, 34 + 38 * (float) i, 4));
            }
            slash(116 + ui2::SLASH_OVER / 2, 396, 1);
            title = text("", theme::BODY, 144, 390, ui::Weight::SemiBold, [](const Look &l) { return l.textStrong; }, 460);
            text(tr("home.recently_watched"), theme::CAPTION, 144, 428, ui::Weight::Regular, [](const Look &l) { return l.textSecondary; }, 460);
            // a focused button, one at rest
            box(FloatRect(116, 480, 190, 56), [](const Look &l) { return l.plate; }, Round);
            text(tr("common.play"), theme::BUTTON_TEXT, 116, 480 + ui::Label::centerOffset(theme::BUTTON_TEXT, 56), ui::Weight::SemiBold,
                 [](const Look &l) { return l.textOnLight; }, 180, 190);
            box(FloatRect(320, 480, 190, 56), [](const Look &l) { return l.surfaceElevated; }, Round);
            text(tr("home.favorites"), theme::BUTTON_TEXT, 320, 480 + ui::Label::centerOffset(theme::BUTTON_TEXT, 56), ui::Weight::SemiBold,
                 [](const Look &l) { return l.textPrimary; }, 180, 190);
            // a list: the focused row, two at rest, a switch
            const char *const names[] = {"settings.picture", "settings.smooth", "settings.images"};
            for (int i = 0; i < 3; i++) {
                const float y0 = 362 + (float) i * 62;
                box(FloatRect(624, y0, 468, 58), i == 0 ? Of([](const Look &l) { return l.accent.focus; }) : Of([](const Look &l) { return l.surface; }), Round);
                if (i == 0) {
                    slash(640, y0 + 14, 1);
                }
                text(tr(names[i]), theme::LABEL, 664, y0 + ui::Label::centerOffset(theme::LABEL, 58), i == 0 ? ui::Weight::SemiBold : ui::Weight::Regular,
                     i == 0 ? Of([](const Look &l) { return l.textStrong; }) : Of([](const Look &l) { return l.textPrimary; }), 340);
                const bool on = i != 1;
                box(FloatRect(1020, y0 + 14, 56, 30), on ? Of([](const Look &l) { return l.accent.accent; }) : Of([](const Look &l) { return l.switchOff; }), Pill);
                box(FloatRect(on ? 1050 : 1024, y0 + 18, 22, 22), on ? Of([](const Look &l) { return l.accent.onAccent; }) : Of([](const Look &l) { return l.switchKnobOff; }), Pill);
            }
            // what plays on
            box(FloatRect(116, 572, 976, 6), [](const Look &) { return palette::PROGRESS_TRACK; }, Flat);
            bar(FloatRect(116, 572, 420, 6));
            text("42:10", theme::CAPTION, 116, 586, ui::Weight::Regular, [](const Look &l) { return l.accent.text; }, 200);   // i18n-exempt: a sample time
            parent->add(this);
        }

        // crosses over to a theme; animate false: at once
        void set(const Look &l, bool animate) {
            const double now = clockx::monotonic();
            moving = false;
            for (Part &p: parts) {
                moving |= p.tint.go(theme::color(p.of(l)), now, animate);
                p.draw(p.tint.value(now));
            }
            for (RectangleShape *r: rounded) {
                r->setCornersRadius(l.corner);
            }
            cover->setCornersRadius(l.corner);
            ring->setCornersRadius(l.corner > 0 ? l.corner + 3 : 0);
            ui2::show(stripLine, !l.lit());
            face = l.face;
            faces();
            std::swap(grounds[0], grounds[1]);
            light[0] = light[1];
            light[1] = l.lit() ? ui::groundPicture(l, (int) T::PAGE_W / 2, (int) T::PAGE_H / 2) : nullptr;
            for (int i = 0; i < 2; i++) {
                grounds[i]->setTexture(light[i].get(), true);
                ui2::show(grounds[i], light[i] != nullptr);
            }
            comes.snap(0);
            comes.go(1, now, ui2::PANEL, animate);
            moving |= !comes.settled(now);
            lights(now);
            for (int i = 0; i < T::PICTURES; i++) {
                letterTiles[i]->setCornersRadius(l.corner);
                pictures[i]->setCornersRadius(l.corner);
            }
            if (moving) {
                ui::keepMoving();
            }
        }

        void setPicture(int i, const std::shared_ptr<ImageSet> &set) {
            if (set == nullptr || set->variants.empty()) {
                return;
            }
            held[i] = set;
            const ImageVariant &v = set->at(0);
            RectangleShape *p = i == 0 && coverTile->isVisible() ? cover : pictures[i];
            p->setTexture(v.texture.get(), true);
            ui2::cover(p, v.size, p->getSize().x, p->getSize().y);
            ui2::show(p, true);
        }

        // wide: the first picture is the title's landscape one; else its cover stands beside its name
        void setTitle(const std::string &t, bool wide) {
            name = t;
            faces();
            title->setText(t);
            beside->setText(wide ? "" : t);
            for (Shape *b: bands) {
                ui2::show(b, wide);
            }
            ui2::show(coverTile, !wide);
        }

        void onUpdate() override {
            if (moving) {
                const double now = clockx::monotonic();
                moving = !comes.settled(now);
                lights(now);
                for (Part &p: parts) {
                    moving |= !p.tint.settled(now);
                    p.draw(p.tint.value(now));
                }
                ui::keepMoving();
            }
            RectangleShape::onUpdate();
        }

    private:
        // the titles in the shown theme's face
        void faces() {
            heading->setWeight(ui::titleFace((int) face));
            beside->setWeight(ui::titleCovers(name, (int) face) ? ui::titleFace((int) face) : ui::Weight::SemiBold);
        }

        using Of = std::function<Rgba(const Look &)>;
        enum Corner { Page, Round, Flat, Pill };

        struct Part {
            std::function<void(const Color &)> draw;
            Of of;
            ui2::Tint tint;
        };

        void lights(double now) {
            const float t = comes.value(now);
            grounds[0]->setFillColor(ui2::faded(theme::untinted(), 1 - t));
            grounds[1]->setFillColor(ui2::faded(theme::untinted(), t));
        }

        void paint(std::function<void(const Color &)> draw, Of of) {
            Part p;
            p.draw = std::move(draw);
            p.of = std::move(of);
            parts.push_back(std::move(p));
        }

        RectangleShape *box(const FloatRect &r, Of of, Corner corner = Page) {
            auto *b = new RectangleShape(r);
            b->setCornerPointCount(8);
            if (corner == Page) {
                b->setCornersRadius(theme::RADIUS_SMALL);
            } else if (corner == Pill) {
                b->setCornersRadius(std::min(r.width, r.height) / 2 - 0.5f);
            } else if (corner == Round) {
                rounded.push_back(b);
            }
            add(b);
            paint([b](const Color &c) { b->setFillColor(c); }, std::move(of));
            return b;
        }

        void bar(const FloatRect &r) { box(r, [](const Look &l) { return l.accent.accent; }, Flat); }

        void slash(float x, float y, float scale) {
            auto *s = ui2::slash(this, x, y);
            s->setScale(scale, scale);
            paint([s](const Color &c) { s->setFillColor(c); }, [](const Look &l) { return l.accent.accent; });
        }

        ui::Label *text(const std::string &t, unsigned size, float x, float y, ui::Weight weight, Of of, float room, float centred = 0) {
            auto *l = ui::label(this, t, size, x, y, weight, theme::textPrimary());
            l->setMaxWidth(room);
            if (centred > 0) {
                l->setAlign(ui::Align::Center, centred);
            }
            paint([l](const Color &c) { l->setColor(c); }, std::move(of));
            return l;
        }

        void picture(const FloatRect &r, int i) {
            letterTiles[i] = box(r, [i](const Look &l) { return l.monogram[(i * 3) % 8]; }, Flat);
            letterTiles[i]->setCornerPointCount(8);
            pictures[i] = new RectangleShape(r);
            pictures[i]->setCornerPointCount(8);
            pictures[i]->setFillColor(theme::untinted());
            add(pictures[i]);
            ui2::show(pictures[i], false);
        }

        std::vector<Part> parts;
        std::vector<RectangleShape *> rounded;
        RectangleShape *letterTiles[T::PICTURES] = {}, *pictures[T::PICTURES] = {};
        Shape *bands[2] = {};
        RectangleShape *coverTile = nullptr, *cover = nullptr, *grounds[2] = {}, *ring = nullptr;
        std::shared_ptr<Texture> light[2];
        ui2::Glide comes{1};
        std::shared_ptr<ImageSet> held[T::PICTURES];
        ui::Label *title = nullptr, *beside = nullptr, *heading = nullptr;
        RectangleShape *stripLine = nullptr;
        palette::Face face = palette::Face::V7;
        std::string name;
        bool moving = false;
    };

    class ThemesScreen : public Screen {
    public:
        explicit ThemesScreen(App &a) : Screen(a), at(theme::lookIndex()) {
            ui::background(this);
            screens::header(this, tr("theme.title"), "", screens::Section::Settings);
            preview = new Preview(this, T::PAGE_X, T::PAGE_Y);
            frame = new RectangleShape(FloatRect(T::PAGE_X, T::PAGE_Y, T::PAGE_W, T::PAGE_H));     // a dark page on a dark ground keeps its edge
            frame->setCornersRadius(theme::RADIUS_SMALL);
            frame->setCornerPointCount(8);
            frame->setFillColor(theme::none());
            frame->setOutlineColor(theme::divider());
            frame->setOutlineThickness(1);
            add(frame);
            title = ui::label(this, "", theme::TITLE, T::INFO_X, T::INFO_Y, ui::Weight::Title, theme::textStrong());
            title->setMaxWidth(T::INFO_W);
            state = ui::label(this, "", theme::LABEL, T::INFO_X, T::INFO_Y + 70, ui::Weight::SemiBold, theme::accentText());
            state->setMaxWidth(T::INFO_W);
            words = ui::label(this, "", theme::LABEL, T::INFO_X, T::INFO_Y + 126, ui::Weight::Regular, theme::textSecondary());
            words->setMaxWidth(T::INFO_W);
            words->setMaxLines(6);
            {       // its colours
                const float y = T::COLOUR_Y;
                caption = ui::label(this, "", theme::LABEL, T::INFO_X, y - T::CAPTION_UP, ui::Weight::SemiBold, theme::textSecondary());
                caption->setMaxWidth(T::INFO_W);
                for (int i = 0; i < T::COLOURS; i++) {
                    const float x = std::round(T::INFO_X + (float) i * T::SWATCH_STEP);
                    Swatch s;
                    s.ring = ui::box(this, FloatRect(x - 5, y - 5, T::SWATCH + 10, T::SWATCH + 10), theme::none(), theme::RADIUS_SMALL + 3);
                    s.ring->setOutlineThickness(3);
                    s.fill = ui::box(this, FloatRect(x, y, T::SWATCH, T::SWATCH), theme::none(), theme::RADIUS_SMALL);
                    swatches.push_back(s);
                }
            }
            // the row of themes: cut at the page's left edge, going on to the right one of the screen
            auto *cut = new ui::ClipPanel(FloatRect(T::PAGE_X - T::ROOM, T::CARD_Y - T::ROOM, theme::SCREEN_W - T::PAGE_X + T::ROOM, T::NAME_Y + 40 - T::CARD_Y + T::ROOM));
            add(cut);
            row = ui::box(cut, FloatRect(T::ROOM - T::PAGE_X, T::ROOM - T::CARD_Y, 1, 1), theme::none(), 0);
            ring = ui::box(row, FloatRect(0, 0, T::CARD_W + 8, T::CARD_H + 8), theme::none(), theme::RADIUS_SMALL + 4);
            ring->setOutlineColor(theme::textStrong());
            ring->setOutlineThickness(3);
            screens::hintBar(this, {{A::Navigate, tr("theme.hint_look")}, {A::Confirm, tr("settings.hint_apply")}, {A::Back, tr("common.back")}});
            const Settings &set = app.settings().get();
            for (int i = 0; i < palette::LOOK_COUNT; i++) {        // what was chosen for each before
                const auto it = set.themeColours.find(palette::LOOKS[i].key);
                if (it != set.themeColours.end()) {
                    kept[i] = it->second;
                    chosen[i] = palette::LOOKS[i].neutral() ? std::max(0, palette::accentIndex(it->second.accent.c_str()))
                                                            : palette::toneIndex(it->second.tone.c_str()) + 1;
                }
            }
            chosen[at] = worn();
            std::copy(chosen, chosen + palette::LOOK_COUNT, drawn);
            for (int i = 0; i < palette::LOOK_COUNT; i++) {
                card(i);
            }
            askPictures();
            choose(at, false);
        }

        const char *name() const override { return "themes"; }

        void tick(double now) override {
            for (int i = 0; i < T::PICTURES; i++) {
                if (!wanted[i].url.empty()) {
                    if (const auto set = app.images().get(wanted[i].kind, wanted[i].url)) {
                        preview->setPicture(i, set);
                        if (i == 0) {
                            lit = set->corners;
                            ui2::Living::get().light(lit);      // the page itself too, when this theme is worn
                            for (int k = 0; k < palette::LOOK_COUNT; k++) {
                                if (palette::LOOKS[k].light == palette::Light::Cover) {
                                    card(k);
                                }
                            }
                            if (palette::LOOKS[at].light == palette::Light::Cover) {
                                dress(true);
                            }
                        }
                        wanted[i].url.clear();
                        redraw();
                    } else if (app.images().failed(wanted[i].kind, wanted[i].url)) {
                        wanted[i].url.clear();
                    }
                }
            }
            if (!slide.settled(now) || !roll.settled(now)) {
                placeRing(now);
                ui::keepMoving();
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Left:
                case PadButton::Right: {
                    const int step = e.button == PadButton::Left ? -1 : 1;
                    if (zone == 0) {
                        if (chosen[at] + step >= 0 && chosen[at] + step < colourCount(at)) {
                            chosen[at] += step;
                            dress(true);
                            redraw();
                        }
                    } else if (at + step >= 0 && at + step < palette::LOOK_COUNT) {
                        choose(at + step, true);
                        redraw();
                    }
                    return;
                }
                case PadButton::Up:
                case PadButton::Down: {
                    const int to = zone + (e.button == PadButton::Up ? -1 : 1);     // the row of themes is the lowest
                    if (to >= 0 && to <= 1) {
                        zone = to;
                        colours();
                        redraw();
                    }
                    return;
                }
                case PadButton::Cross:
                    if (!e.repeat) {
                        apply();
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        app.pop();
                    }
                    return;
                default:
                    return;
            }
        }

    private:
        static float cardX(int i) { return T::PAGE_X + (float) i * (T::CARD_W + T::CARD_GAP); }

        void placeRing(double now) {
            const float x = std::round(slide.value(now));
            ring->setPosition(x - 4, T::CARD_Y - 4);
            row->setPosition(T::ROOM - T::PAGE_X - std::round(roll.value(now)), T::ROOM - T::CARD_Y);
        }

        // how far the row has moved for theme i: it and the one after it on both sides are seen whole
        static float rolled(int i, float before) {
            const float width = cardX(palette::LOOK_COUNT - 1) + T::CARD_W - T::PAGE_X, most = std::max(0.0f, width - (layout::SAFE_RIGHT - T::PAGE_X));
            const float left = cardX(std::max(0, i - 1)) - T::PAGE_X, right = cardX(std::min(palette::LOOK_COUNT - 1, i + 1)) + T::CARD_W - layout::SAFE_RIGHT;
            return std::max(0.0f, std::min(most, std::min(left, std::max(right, before))));
        }

        // a theme in its own colours: its ground, three tiles, its accent and its plate
        void card(int i) {
            if (cards[i] != nullptr) {
                row->remove(cards[i]);
                delete cards[i];
            }
            const Look l = lookOf(i);
            auto *c = cards[i] = ui::box(row, FloatRect(cardX(i), T::CARD_Y, T::CARD_W, T::CARD_H), theme::color(l.background), theme::RADIUS_SMALL);
            if (l.lit() && (small[i] = ui::groundPicture(l, (int) T::CARD_W, (int) T::CARD_H)) != nullptr) {
                c->setFillColor(theme::untinted());
                c->setTexture(small[i].get(), true);
            }
            auto part = [&](float x, float y, float w, float h, Rgba colour, float corner) {
                auto *b = new RectangleShape(FloatRect(x, y, w, h));
                b->setFillColor(theme::color(colour));
                if (corner > 0) {
                    b->setCornersRadius(corner);
                    b->setCornerPointCount(8);
                }
                c->add(b);
            };
            const float round = std::min(6.0f, l.corner);
            if (!l.lit()) {
                part(0, 0, 26, T::CARD_H, l.surface, 0);
            }
            auto *s = ui2::slash(c, 13, 16);
            s->setScale(0.7f, 0.7f);
            s->setFillColor(theme::color(l.accent.accent));
            for (int k = 0; k < 3; k++) {
                part(40 + (float) k * 50, 16, 42, 46, k == 0 ? l.cardHover : l.monogram[k * 3], round);
            }
            part(40, 76, 62, 14, l.plate, std::min(4.0f, l.corner));
            part(112, 80, 72, 6, l.surfaceElevated, 0);
            part(112, 80, 44, 6, l.accent.accent, 0);
            if (contrastsLittle(l)) {
                c->setOutlineColor(theme::divider());
                c->setOutlineThickness(1);
            }
            if (names[i] != nullptr) {
                return;
            }
            names[i] = ui::label(row, tr(l.nameKey), theme::CAPTION, cardX(i), T::NAME_Y, ui::Weight::Regular, theme::textSecondary());
            names[i]->setAlign(ui::Align::Center, T::CARD_W);
            names[i]->setMaxWidth(T::CARD_W + T::CARD_GAP - 6);
        }

        static bool contrastsLittle(const Look &l) { return palette::contrast(l.background, theme::look().background) < 1.25; }

        void choose(int i, bool animate) {
            at = i;
            const double now = clockx::monotonic();
            const bool moves = animate && ui::smoothScrolling();
            slide.go(cardX(i), now, ui2::PANEL, moves);
            roll.go(rolled(i, roll.target()), now, ui2::PANEL, moves);
            placeRing(now);
            const Look &l = palette::LOOKS[i];
            title->setWeight(ui::titleCovers(tr(l.nameKey), (int) l.face) ? ui::titleFace((int) l.face) : ui::Weight::SemiBold);
            title->setText(tr(l.nameKey));
            words->setText(tr(l.descKey));
            dress(moves);
            for (int k = 0; k < palette::LOOK_COUNT; k++) {
                names[k]->setColor(k == i ? theme::textStrong() : k == theme::lookIndex() ? theme::accentText() : theme::textMuted());
                names[k]->setWeight(k == i ? ui::Weight::SemiBold : ui::Weight::Regular);
            }
        }

        // the colours of a theme (ui/tones.h): the first is its own, the others an accent or a tone
        static int colourCount(int i) { return palette::LOOKS[i].neutral() ? palette::ACCENT_COUNT : 1 + palette::TONE_COUNT; }

        static int worn() { return theme::look().neutral() ? std::max(0, theme::accentIndex()) : theme::toneIndex() + 1; }

        Look lookOf(int i) const {
            Look l = palette::dressed(i, chosen[i] - 1, chosen[i] > 0 ? chosen[i] : theme::OWN_ACCENT);
            if (l.light == palette::Light::Cover && lit[0].a != 0) {        // by the title on the small page
                std::copy(lit.begin(), lit.end(), l.inks);
            }
            return l;
        }

        // the shown theme in the colour chosen for it: on the page and on its card
        void dress(bool animate) {
            preview->set(lookOf(at), animate);
            const bool used = at == theme::lookIndex() && chosen[at] == worn();
            state->setText(used ? tr("theme.in_use") : "");
            words->setPosition(T::INFO_X, T::INFO_Y + (used ? 126 : 78));
            if (drawn[at] != chosen[at]) {
                drawn[at] = chosen[at];
                card(at);
            }
            colours();
        }

        void colours() {
            const bool neutral = palette::LOOKS[at].neutral();
            const int c = chosen[at];
            caption->setText(tr("theme.colour") + ": " + tr(neutral ? palette::ACCENTS[c].nameKey : c == 0 ? "appearance.accent.own" : palette::TONES[c - 1].nameKey));
            caption->setColor(zone == 0 ? theme::textStrong() : theme::textSecondary());
            for (int i = 0; i < (int) swatches.size(); i++) {
                const Swatch &s = swatches[(size_t) i];
                const bool there = i < colourCount(at);
                ui2::show(s.fill, there);
                if (there) {
                    s.fill->setFillColor(theme::color(neutral ? palette::ACCENTS[i].accent : toneSwatch(i - 1)));
                }
                s.ring->setOutlineColor(zone == 0 ? theme::textStrong() : theme::textMuted());
                ui2::show(s.ring, i == c);
            }
            ring->setOutlineColor(zone == 1 ? theme::textStrong() : theme::textMuted());
        }

        // a colour to choose by: the theme's strongest light (its raised surface without any), well seen on the page
        Rgba toneSwatch(int tone) const {
            const Look &base = palette::LOOKS[at];
            if (tone == palette::OWN_TONE) {
                const palette::tones::Lch c = palette::tones::lch(base.surfaceElevated);
                return palette::tones::asBright(palette::rgb(112, 112, 112), c.c < 0.02 ? c.c : 0.11, c.h);
            }
            const float hue = palette::TONES[tone].hue;
            return palette::tones::asBright(palette::rgb(112, 112, 112), hue < 0 ? 0 : 0.13, hue < 0 ? 0 : hue);
        }

        // the viewer's last films and series: the first one with a wide picture (or the first), three covers
        void askPictures() {
            struct Seen {
                std::string key, title, cover;
            };
            std::vector<Seen> seen;
            for (const HistoryEntry &h: app.library().history()) {
                const bool series = !h.seriesId.empty();
                Seen s{series ? ui2::ArtBook::series(h.seriesId) : ui2::ArtBook::movie(h.id), series ? h.seriesName : h.name, h.icon};
                if (h.type != iptv::ContentType::Live && !h.icon.empty()
                    && std::none_of(seen.begin(), seen.end(), [&](const Seen &o) { return o.key == s.key; })) {
                    seen.push_back(std::move(s));
                    if (seen.size() == 12) {
                        break;
                    }
                }
            }
            size_t first = 0;
            std::string wide;
            for (size_t i = 0; i < seen.size() && wide.empty(); i++) {
                wide = ui2::artOf(app, seen[i].key);
                first = wide.empty() ? 0 : i;
            }
            if (seen.empty()) {
                preview->setTitle("V7 Player", true);   // i18n-exempt: a product name
                return;
            }
            preview->setTitle(seen[first].title, !wide.empty());
            wanted[0] = wide.empty() ? ImageRequest{ImageKind::PosterGrid, seen[first].cover} : ImageRequest{ImageKind::Stage, wide};
            int covers = 1;
            for (size_t i = 0; i < seen.size() && covers < T::PICTURES; i++) {
                if (i != first) {
                    wanted[covers++] = {ImageKind::PosterGrid, seen[i].cover};
                }
            }
            if (app.images().enabled()) {
                app.images().want(std::vector<ImageRequest>(wanted, wanted + covers));
            }
        }

        void apply() {
            Settings &s = app.settings().get();
            if (at == theme::lookIndex() && chosen[at] == worn()) {
                app.pop();
                return;
            }
            const bool neutral = palette::LOOKS[at].neutral();
            s.theme = palette::LOOKS[at].key;
            s.themeAccent = !neutral || chosen[at] == 0;
            if (!s.themeAccent) {
                s.accentColor = palette::ACCENTS[chosen[at]].key;
            }
            for (int i = 0; i < palette::LOOK_COUNT; i++) {        // the colours tried on the other themes stay theirs too
                Settings::ThemeColours &c = kept[i];
                if (palette::LOOKS[i].neutral()) {
                    c.accent = chosen[i] == 0 ? "" : palette::ACCENTS[chosen[i]].key;
                } else {
                    c.tone = chosen[i] == 0 ? "" : palette::TONES[chosen[i] - 1].key;
                }
                if (c.accent.empty() && c.tone.empty()) {
                    s.themeColours.erase(palette::LOOKS[i].key);
                } else {
                    s.themeColours[palette::LOOKS[i].key] = c;
                }
            }
            std::string err;
            if (!app.settings().save(&err)) {
                LOG_E("settings", "save failed: %s", err.c_str());
                app.toast(tr("settings.save_failed"), ToastKind::Error);
            }
            App &a = app;
            const std::string done = tr("theme.applied", {tr(palette::LOOKS[at].nameKey)});
            a.applyTheme(true, true);      // every screen is built again, this page on top: nothing of this one is used after
            a.toast(done, ToastKind::Success);
        }

        int at;
        Preview *preview;
        RectangleShape *frame, *ring, *row;
        std::shared_ptr<Texture> small[palette::LOOK_COUNT];
        ui2::Glide roll{0};
        ui::Label *title, *state, *words;
        ui::Label *names[palette::LOOK_COUNT] = {};
        struct Swatch {
            RectangleShape *ring, *fill;
        };
        ui::Label *caption = nullptr;
        std::vector<Swatch> swatches;
        int zone = 1;               // where the focus is: 0 the theme's colours, 1 the themes
        int chosen[palette::LOOK_COUNT] = {}, drawn[palette::LOOK_COUNT] = {};      // a place in the row of colours
        Settings::ThemeColours kept[palette::LOOK_COUNT];
        images::Corners lit{};      // of the first picture
        RectangleShape *cards[palette::LOOK_COUNT] = {};
        ImageRequest wanted[T::PICTURES] = {};
        ui2::Glide slide{cardX(theme::lookIndex())};
    };
}

namespace screens {
    Screen *makeThemes(App &app) {
        return new ThemesScreen(app);
    }
}
