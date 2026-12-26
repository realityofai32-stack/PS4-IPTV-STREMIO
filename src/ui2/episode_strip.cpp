#include "episode_strip.h"

#include <algorithm>
#include <cmath>

#include "../platform/clock.h"

using namespace c2d;

namespace ui2 {

    namespace E = episodes;

    EpisodeStrip::EpisodeStrip(C2DObject *parent, ImageLoader &loader)
            : RectangleShape(FloatRect(0, E::Y, theme::SCREEN_W, E::TALL_H + 90)), images(loader) {
        setFillColor(theme::none());
        for (int i = 0; i < CARDS; i++) {
            Card c;
            c.root = ui::box(this, FloatRect(0, 0, E::SHUT, E::TALL_H + 90), theme::none(), 0);
            c.ground = ui::box(c.root, FloatRect(0, 0, E::SHUT, E::H), theme::card(), theme::corner());
            slants(c.ground, {E::SHUT, E::H}, c.slants);
            c.number = titleLabel(c.root, type::PAGE, 24, 250, 1);
            c.number->setColor(theme::textMuted());
            c.number->setPosition(24, 30);
            c.picture = new Tile(c.root, FloatRect(0, 0, E::SHUT, E::H));
            c.bar = line(c.root, 0, E::H - 5, E::SHUT, 5, true);
            c.text = ui::box(c.root, FloatRect(0, 0, 1, 1), theme::none(), 0);
            c.title = ui::label(c.text, "", theme::BODY, 0, 12, ui::Weight::SemiBold, theme::textStrong());
            c.plot = ui::label(c.text, "", theme::CAPTION, 0, 50, ui::Weight::Regular, theme::textSecondary());
            c.plot->setMaxLines(3);
            c.state = ui::label(c.text, "", theme::CAPTION, 0, 136, ui::Weight::Regular, theme::textMuted());
            c.name = ui::label(c.root, "", theme::LABEL, 0, E::H + 14, ui::Weight::SemiBold, theme::textSecondary());
            c.note = ui::label(c.root, "", theme::CAPTION, 0, E::H + 46, ui::Weight::Regular, theme::textMuted());
            c.ring = new Ring(c.root);
            dress(c);
            show(c.root, false);
            cards.push_back(c);
        }
        parent->add(this);
    }

    float EpisodeStrip::aspectOf(int index) const {
        const std::string &url = index >= 0 && index < (int) episodes.size() ? episodes[(size_t) index].image : std::string();
        if (url.empty()) {
            return 0;
        }
        std::shared_ptr<ImageSet> art = images.get(ImageKind::Wide, url);
        if (art == nullptr) {
            art = images.get(ImageKind::PosterGrid, url);
        }
        return art != nullptr && art->source.x > 0 && art->source.y > 0 ? (float) art->source.x / (float) art->source.y : 0;
    }

    bool EpisodeStrip::reframe() {
        if (settled) {
            return false;
        }
        std::vector<float> known;       // of the episodes around: the middle one decides
        for (int k = std::max(0, first - 2); k < std::min((int) episodes.size(), first + CARDS - 2); k++) {
            const float a = aspectOf(k);
            if (a > 0) {
                known.push_back(a);
            }
        }
        if (known.empty()) {
            return false;               // the frame stays: the series' last season's, or the wide one
        }
        std::nth_element(known.begin(), known.begin() + (long) (known.size() / 2), known.end());
        settled = known.size() >= 3 || known.size() == episodes.size();
        const E::Frame f = E::frameFor(known[known.size() / 2]);
        if (f.tall == frame.tall && std::abs(f.w - frame.w) < 12) {
            return false;               // nearly that shape: nothing moves for it
        }
        frame = f;
        return true;
    }

    void EpisodeStrip::dress(Card &c) {
        const float extra = frame.h - E::H;
        c.bar->setPosition(0, frame.h - 5);
        c.bar->setSize(frame.w, 5);
        c.plot->setMaxLines(frame.tall ? 4 : 3);
        c.state->setPosition(0, 136 + extra);
        c.name->setPosition(0, frame.h + (frame.tall ? 10 : 14));
        c.note->setPosition(0, frame.h + (frame.tall ? 38 : 46));
        c.name->setMaxWidth(frame.w);
        c.note->setMaxWidth(frame.w);
        for (Shape *s: c.slants) {
            show(s, !frame.tall);
        }
    }

    void EpisodeStrip::set(std::vector<Episode> list, int at, bool on, double now, bool fresh) {
        episodes = std::move(list);
        for (Card &c: cards) {
            if (c.index >= (int) episodes.size() || fresh) {
                c.index = -1;
            } else if (c.index >= 0) {
                bind(c, c.index);
            }
        }
        if (fresh) {
            first = 0;
        }
        open = std::max(0, std::min(at, (int) episodes.size() - 1));
        focused = on;
        if (fresh) {
            settled = false;    // another season
        }
        if (reframe()) {
            fresh = true;       // at its place at once in the other frame
            for (Card &c: cards) {
                dress(c);
                c.index = -1;
            }
        }
        arrange(now, !fresh);
    }

    void EpisodeStrip::setOpen(int at, bool on, double now) {
        const bool far = std::abs(at - open) > 1;
        open = std::max(0, std::min(at, (int) episodes.size() - 1));
        focused = on;
        arrange(now, !far);
    }

    void EpisodeStrip::bind(Card &c, int index) {
        c.index = index;
        const Episode &e = episodes[(size_t) index];
        std::shared_ptr<ImageSet> art = e.image.empty() || !frame.tall ? nullptr : images.get(ImageKind::PosterGrid, e.image);
        if (art == nullptr && !e.image.empty()) {
            art = images.get(ImageKind::Wide, e.image);
        }
        const bool picture = art != nullptr;
        const E::Spot spot = E::placeIn(frame, aspectOf(index));
        c.picture->place(FloatRect(spot.x, spot.y, spot.w, spot.h));
        c.picture->set(e.title, art);
        show(c.picture, picture);
        setTitleText(c.number, e.number);
        show(c.number, !picture);
        const float x = picture ? frame.w + 24 : 150, w = E::OPEN - x - (picture ? 24 : 28);
        c.text->setPosition(x, 0);
        c.title->setMaxWidth(w);
        c.plot->setMaxWidth(w);
        c.state->setMaxWidth(w);
        c.title->setText(e.title);
        c.plot->setText(e.plot);
        c.state->setText(e.state + (e.state.empty() || e.length.empty() ? "" : "  \xC2\xB7  ") + e.length);
        c.state->setColor(e.state.empty() ? theme::textMuted() : theme::accentText());
        c.name->setText(e.title);
        c.note->setText(e.state);
        show(c.bar, e.progress > 0);
        c.bar->setFraction(e.progress);
    }

    void EpisodeStrip::bindImages() {
        if (reframe()) {
            for (Card &c: cards) {
                dress(c);
                c.index = -1;
            }
            arrange(clockx::monotonic(), false);
            return;
        }
        for (Card &c: cards) {
            if (c.index >= 0) {
                bind(c, c.index);
            }
        }
    }

    void EpisodeStrip::arrange(double now, bool animate) {
        const int n = (int) episodes.size();
        animate = animate && ui::smoothScrolling();
        first = std::max(0, std::min(first, n - frame.visible));
        first = open < first ? open : std::max(first, open - frame.visible + 1);
        if (first > 0 && open == first) {
            first--;   // the one before stays in sight
        }
        const auto xOf = [this](int k) {
            return layout::SAFE_X + (float) (k - first) * (frame.w + E::GAP) + (k > open ? E::OPEN - frame.w : 0);
        };
        for (int k = std::max(0, first - 2); k < std::min(n, first + CARDS - 2); k++) {
            Card &c = cards[(size_t) (k % CARDS)];
            const bool comes = c.index != k;
            if (comes) {
                bind(c, k);
            }
            c.x.go(xOf(k), now, PANEL, animate && !comes);
            c.width.go(k == open ? E::OPEN : frame.w, now, PANEL, animate && !comes);
            show(c.ring, focused && k == open);
            c.ground->setFillColor(focused && k == open ? theme::focus() : theme::card());
            c.picture->setDim(k != open);
        }
        for (Card &c: cards) {
            if (c.index >= 0 && (c.index < first - 2 || c.index >= first + CARDS - 2)) {
                c.index = -1;
            }
        }
        place(now);
        moved = true;
    }

    bool EpisodeStrip::moving(double now) const {
        for (const Card &c: cards) {
            if (c.index >= 0 && (!c.x.settled(now) || !c.width.settled(now))) {
                return true;
            }
        }
        return false;
    }

    bool EpisodeStrip::tick(double now) {
        const bool now2 = moving(now), any = now2 || moved;
        if (any) {
            place(now);
        }
        moved = now2;   // once more after the last step
        return any;
    }

    void EpisodeStrip::place(double now) {
        for (Card &c: cards) {
            const float x = std::round(c.x.value(now)), w = std::round(c.width.value(now));
            const bool seen = c.index >= 0 && x < theme::SCREEN_W && x + w > 0;
            show(c.root, seen);
            if (!seen) {
                continue;
            }
            const float o = (w - frame.w) / (E::OPEN - frame.w), text = std::max(0.0f, (o - 0.7f) / 0.3f);
            c.root->setPosition(x, 0);
            c.ground->setSize(w, frame.h);
            c.ring->around(0, 0, w, frame.h);
            for (Shape *b: c.slants) {      // the closed card without a picture; open its words stand there
                b->setFillColor(faded(theme::surfaceElevated(), 1 - std::min(1.0f, o * 2)));
            }
            show(c.text, text > 0);
            c.title->setColor(faded(theme::textStrong(), text));
            c.plot->setColor(faded(theme::textSecondary(), text));
            show(c.name, o < 0.5f);
            show(c.note, o < 0.5f);
        }
    }

    void EpisodeStrip::addImages(std::vector<ImageRequest> &out) const {
        const int n = (int) episodes.size();
        const auto add = [&](int k) {
            if (k >= 0 && k < n && !episodes[(size_t) k].image.empty()) {
                // its shape is known from the wide one; upright pictures are then drawn from a larger one
                const bool upright = frame.tall && images.get(ImageKind::Wide, episodes[(size_t) k].image) != nullptr;
                out.push_back({upright ? ImageKind::PosterGrid : ImageKind::Wide, episodes[(size_t) k].image});
            }
        };
        add(open);
        for (int k = first; k <= first + frame.visible; k++) {
            add(k);
        }
        add(first - 1);
    }
}
