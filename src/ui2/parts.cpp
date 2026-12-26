#include <cmath>

#include "living.h"
#include "parts.h"
#include "../iptv/models.h"
#include "shapes.h"
#include "smooth.h"
#include "ui2.h"
#include "../platform/clock.h"
#include "../screens/common.h"
#include "../ui/image_fit.h"

using namespace c2d;

namespace ui2 {

    void show(C2DObject *o, bool on) { o->setVisibility(on ? Visibility::Visible : Visibility::Hidden); }

    Color faded(Color c, float opacity) {
        c.a = (uint8_t) std::lround((float) c.a * std::max(0.0f, std::min(1.0f, opacity)));
        return c;
    }

    void cover(RectangleShape *shape, const Vector2i &image, float w, float h, float anchorX, float anchorY) {
        fit::Options o;
        o.anchorX = anchorX;
        o.anchorY = anchorY;
        const fit::Placement p = fit::place(fit::Mode::Cover, (float) image.x, (float) image.y, w, h, o);
        if (p.valid) {
            shape->setTextureRect(ui::texelRect(p.src));
        }
        shape->setSize(w, h);
    }

    ui::Label *titleLabel(C2DObject *parent, unsigned size, float x, float width, int lines) {
        auto *l = ui::label(parent, "", size, x, 0, ui::Weight::Title, theme::textStrong());
        l->setMaxWidth(width);
        l->setMaxLines(lines);
        return l;
    }

    ui::Weight headingWeight(const std::string &text) {
        return theme::look().face != palette::Face::V7 && ui::titleCovers(text) ? ui::Weight::Title : ui::Weight::SemiBold;
    }

    void setTitleText(ui::Label *label, const std::string &text) {
        if (text != label->getText()) {
            label->setWeight(ui::titleCovers(text) ? ui::Weight::Title : ui::Weight::SemiBold);
            label->setText(text);
        }
    }

    ui::Pict sectionIcon(screens::Section s) {
        using screens::Section;
        switch (s) {
            case Section::Search:
                return ui::Pict::Search;
            case Section::Favorites:
                return ui::Pict::Star;
            case Section::Downloads:
                return ui::Pict::Download;
            case Section::Settings:
                return ui::Pict::Sliders;
            case Section::Source:
                return ui::Pict::Source;
            case Section::Discover:
                return ui::Pict::Compass;
            default:
                return screens::sectionEntry(s).icon;
        }
    }

    ui::Pict sourceIcon(iptv::SourceType type) {
        switch (type) {
            case iptv::SourceType::Stremio: return ui::Pict::Source;
            case iptv::SourceType::Jellyfin: return ui::Pict::Net;
            case iptv::SourceType::Stalker: return ui::Pict::Disc;
            case iptv::SourceType::M3u: return ui::Pict::List;
            default: return ui::Pict::LiveTv;
        }
    }

    ManageRow::ManageRow(float w, float h) : RowFrame(w, h) {
        name = ui::label(this, "", theme::BODY, ROW_TEXT_X, 0, ui::Weight::SemiBold);
        text = ui::label(this, "", theme::LABEL, ROW_TEXT_X, 50, ui::Weight::Regular, theme::textSecondary());
        state = ui::label(this, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, h), ui::Weight::SemiBold, theme::textSecondary());
        state->setAlign(ui::Align::Right, w - 28);
        state->setMaxWidth(320);
    }

    void ManageRow::set(ui::Pict pict, const std::string &n, const std::string &t, const std::string &s, bool focused) {
        const float w = getSize().x, h = getSize().y, x = pict == ui::Pict::None ? ROW_TEXT_X : 116;
        if (icon == nullptr ? pict != ui::Pict::None : icon->kind() != pict) {
            if (icon != nullptr) {
                remove(icon);
                delete icon;
                icon = nullptr;
            }
            if (pict != ui::Pict::None) {
                icon = new ui::Pictogram(pict, 36, theme::textSecondary());
                icon->setPosition(ROW_TEXT_X + 4, std::round((h - 36) / 2));
                add(icon);
            }
        }
        if (icon != nullptr) {
            icon->setColor(focused ? theme::textStrong() : theme::textSecondary());
        }
        setState(focused);
        state->setText(s);
        state->setColor(theme::textSecondary());
        const float room = w - x - 28 - (s.empty() ? 0 : state->width() + 40);
        name->setMaxWidth(room);
        name->setText(n);
        name->setColor(focused ? theme::textStrong() : theme::textPrimary());
        name->setPosition(x, t.empty() ? ui::Label::centerOffset(theme::BODY, h) : 12);
        text->setMaxWidth(0);
        text->setText(t);
        text->setCharSize(theme::LABEL);
        if (text->width() > room) {
            text->setCharSize(theme::CAPTION);      // whole rather than cut, where it fits so
        }
        text->setMaxWidth(room);
        text->setPosition(x, 50);
    }

    Sweep::Sweep(C2DObject *parent, float x, float y, float width) : RectangleShape(FloatRect(x, y, width, 2)) {
        setFillColor(theme::progressTrack());
        mark = slash(this, 0, 1 - SLASH_H / 2);
        parent->add(this);
    }

    bool Sweep::tick(double now) {
        if (!isVisible()) {
            return false;
        }
        const double t = std::fmod(now, 3.0) / 1.5;                 // there and back in 3 s
        const float x = (float) (t < 1 ? t : 2 - t);
        mark->setPosition(std::round(x * x * (3 - 2 * x) * (getSize().x - SLASH_W)), 1 - SLASH_H / 2);
        return true;
    }

    void orShorter(ui::Label *label, float room, bool chosen, const std::string &shorter) {
        label->setWeight(ui::Weight::SemiBold);
        label->setMaxWidth(0);
        if (label->width() > room) {
            label->setText(shorter);
        }
        label->setMaxWidth(room);
        label->setWeight(chosen ? ui::Weight::SemiBold : ui::Weight::Regular);
    }

    ui::ProgressBar *line(C2DObject *parent, float x, float y, float w, float h, bool onPicture) {
        auto *b = new ui::ProgressBar(FloatRect(x, y, w, h), onPicture);
        b->setCornersRadius(0);
        parent->add(b);
        return b;
    }

    // ------------------------------------------------------------------------------------------------ focus ring
    Ring::Ring(C2DObject *parent) : RectangleShape(FloatRect(0, 0, 1, 1)) {
        setFillColor(theme::none());
        setCornersRadius(theme::corner() > 0 ? theme::corner() + 3 : 0);
        setCornerPointCount(8);
        setOutlineThickness(3);
        setOutlineColor(theme::accent());
        parent->add(this);
        show(this, false);
    }

    void Ring::around(float x, float y, float w, float h) {
        at = {x - 4, y - 4};
        setSize(w + 8, h + 8);
        place();
    }

    void Ring::from(float dx, float dy) {
        // never further behind than one step: a held key does not leave it behind
        off = {std::abs(dx) > std::abs(off.x) || dx * off.x <= 0 ? dx : off.x, std::abs(dy) > std::abs(off.y) || dy * off.y <= 0 ? dy : off.y};
        last = clockx::monotonic();
        place();
        ui::keepMoving();
    }

    void Ring::place() { setPosition(std::round(at.x + off.x), std::round(at.y + off.y)); }

    // a lit theme's ring gives light to the page around it
    void Ring::onDraw(Transform &transform, bool draw) {
        const float power = theme::look().ringLight;
        if (draw && power > 0) {
            const Transform here = transform * getTransform();
            smooth::halo(FloatRect(-3, -3, getSize().x + 6, getSize().y + 6), 10, 30,
                         faded(theme::accent(), power * light.value(clockx::monotonic())), here,
                         [](VertexArray *v, const Transform &t, Texture *x) { c2d_renderer->draw(v, t, x); });
        }
        RectangleShape::onDraw(transform, draw);
    }

    void Ring::onUpdate() {
        const bool on = isVisible();
        if (on && (off.x != 0 || off.y != 0)) {
            const double now = clockx::monotonic();
            const float k = (float) std::exp(-26 * std::max(0.0, std::min(0.05, now - last)));
            last = now;
            off = {off.x * k, off.y * k};
            if (std::abs(off.x) < 0.5f && std::abs(off.y) < 0.5f) {
                off = {0, 0};
            }
            place();
            ui::keepMoving();
        }
        if (on != seen || (on && !light.settled(clockx::monotonic()))) {
            const double now = clockx::monotonic();
            if (on && !seen) {
                light.snap(0.25f);
                light.go(1, now, FAST, ui::smoothScrolling());
            }
            if (!on) {
                off = {0, 0};
            }
            seen = on;
            setOutlineColor(faded(theme::accent(), light.value(now)));
            ui::keepMoving();
        }
        RectangleShape::onUpdate();
    }

    // ------------------------------------------------------------------------------------------------ menu strip
    RectangleShape *hairline(C2DObject *parent, float x) {
        auto *box = ui::box(parent, FloatRect(x, 0, 1, theme::SCREEN_H), theme::none(), 0);
        if (theme::look().lit()) {          // the light goes through under the menu
            return box;
        }
        const float end = 150;
        ui::fade(box, FloatRect(0, header::Y, 1, end), theme::divider(), ui::Edge::Bottom);
        ui::box(box, FloatRect(0, header::Y + end, 1, theme::SCREEN_H - 2 * (header::Y + end)), theme::divider(), 0);
        ui::fade(box, FloatRect(0, theme::SCREEN_H - header::Y - end, 1, end), theme::divider(), ui::Edge::Top);
        return box;
    }

    namespace {
        float shownMark = -1;       // where the last strip on screen had its slash
        const MenuStrip *shownStrip = nullptr;
    }

    MenuStrip::MenuStrip(screens::Section current) : Still(FloatRect(0, 0, menu::STRIP_W, theme::SCREEN_H)) {
        setFillColor(theme::none());
        add(new ui::Ground(FloatRect(0, 0, menu::STRIP_W, theme::SCREEN_H)));      // the page's own ground: the strip is a part of it
        hairline(this, menu::STRIP_W - 1);
        auto *logo = new ui::BrandMark(header::MARK_W / ui::BrandMark::ASPECT);
        logo->setPosition(header::MARK_X, std::round(header::MIDDLE - header::MARK_W / ui::BrandMark::ASPECT / 2));
        add(logo);
        const std::vector<screens::Section> places = screens::destinations();
        const int tabs = (int) screens::tabSections().size();
        const bool apart = !places.empty() && places.back() == screens::Section::Source;
        for (int i = 0; i < (int) places.size(); i++) {
            const bool here = places[(size_t) i] == current;
            const float y = menu::itemY(i, tabs, (int) places.size(), apart);
            auto *icon = new ui::Pictogram(sectionIcon(places[(size_t) i]), menu::ICON, here ? theme::textStrong() : theme::textMuted());
            icon->setPosition(menu::ICON_X, y + (menu::ITEM_H - menu::ICON) / 2);
            add(icon);
            if (here) {
                place = y + menu::SLASH_Y;
                way.snap(place);
                mark = slash(this, menu::SLASH_X, place);
            }
        }
    }

    void MenuStrip::onDraw(Transform &transform, bool draw) {
        if (draw && mark != nullptr && shownStrip != this) {     // on screen again, or for the first time
            const double now = clockx::monotonic();
            way.snap(shownMark >= 0 && Layer::current().still ? shownMark : place);
            way.go(place, now, PANEL, ui::smoothScrolling());
            shownStrip = this;
            shownMark = place;
            mark->setPosition(menu::SLASH_X, std::round(way.value(now)));
            ui::keepMoving();
        }
        Still::onDraw(transform, draw);
    }

    void MenuStrip::onUpdate() {
        if (mark != nullptr && shownStrip == this && mark->getPosition().y != place) {
            mark->setPosition(menu::SLASH_X, std::round(way.value(clockx::monotonic())));
            ui::keepMoving();
        }
        Still::onUpdate();
    }

    // ------------------------------------------------------------------------------------------------ page header
    std::vector<PageHeader *> &PageHeader::all() {
        static std::vector<PageHeader *> v;
        return v;
    }

    PageHeader *PageHeader::of(const C2DObject *page) {
        for (PageHeader *h: all()) {
            if (h->page == page) {
                return h;
            }
        }
        return nullptr;
    }

    PageHeader::PageHeader(C2DObject *parent, const std::string &title, screens::Section section)
            : RectangleShape(FloatRect(0, 0, theme::SCREEN_W, header::Y + header::H)), page(parent), hasStrip(section != screens::Section::None) {
        setFillColor(theme::none());
        auto middle = [](unsigned size) { return header::STATUS_Y + ui::Label::centerOffset(size, header::STATUS_H); };
        status = new Still(FloatRect(0, 0, 1, 1));
        status->setFillColor(theme::none());
        add(status);
        clock = ui::label(status, clockx::localTime(), theme::BODY, 0, middle(theme::BODY), ui::Weight::SemiBold);
        clock->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
        ui::Label widest("00:00", theme::BODY, ui::Weight::SemiBold);
        statusLeft = layout::SAFE_RIGHT - std::ceil(widest.width()) - header::STATUS_GAP;
        if (!sourceName().empty()) {
            source = ui::label(status, sourceName(), theme::LABEL, 0, middle(theme::LABEL), ui::Weight::Regular, theme::textSecondary());
            source->setMaxWidth(420);
            source->setPosition(std::round(statusLeft - source->width()), source->getPosition().y);
            icon = new ui::Pictogram(ui::Pict::Source, 24, theme::textSecondary());
            icon->setPosition(source->getPosition().x - 34, header::STATUS_Y + (header::STATUS_H - 24) / 2);
            status->add(icon);
            statusLeft = icon->getPosition().x - header::STATUS_GAP;
        }
        name = ui::label(this, title, theme::TITLE, hasStrip ? header::X : theme::SAFE_X,
                         header::Y + ui::Label::centerOffset(theme::TITLE, header::H), headingWeight(title), theme::textStrong());
        name->setMaxWidth(std::max(200.0f, statusLeft - name->getPosition().x));
        if (hasStrip) {
            add(new MenuStrip(section));
        }
        parent->add(this);
        all().push_back(this);
    }

    PageHeader::~PageHeader() { all().erase(std::remove(all().begin(), all().end(), this), all().end()); }

    void PageHeader::setSubtitle(const std::string &text) {
        if (subtitle == nullptr) {
            subtitle = ui::label(this, "", theme::BODY, name->getPosition().x, header::SUBTITLE_Y, ui::Weight::Regular,
                                 theme::textSecondary());
            subtitle->setMaxWidth(1100);
        }
        subtitle->setText(text);
    }

    void PageHeader::setNotice(const std::string &text, bool warning) {
        if (notice == nullptr) {
            notice = ui::label(status, "", theme::LABEL, 0, header::STATUS_Y + ui::Label::centerOffset(theme::LABEL, header::STATUS_H));
            notice->setMaxWidth(720);
        }
        notice->setColor(warning ? theme::warning() : theme::textSecondary());
        notice->setText(text);
        notice->setPosition(std::round(statusLeft - notice->width()), notice->getPosition().y);
        name->setMaxWidth(std::max(200.0f, statusLeft - name->getPosition().x - (text.empty() ? 0 : notice->width() + 40)));
    }

    void PageHeader::setLift(float y) {
        name->setPosition(name->getPosition().x, header::Y + ui::Label::centerOffset(theme::TITLE, header::H) - y);
        show(name, y < 160);
        show(status, y < 1);
    }

    // ------------------------------------------------------------------------------------------------ poster tile
    Tile::Tile(C2DObject *parent, const FloatRect &rect, unsigned textSize) : RectangleShape(rect) {
        setFillColor(theme::surfaceElevated());
        setCornersRadius(theme::corner());
        setCornerPointCount(4);
        image = ui::box(this, FloatRect(0, 0, rect.width, rect.height), theme::untinted(), theme::corner());
        image->setCornerPointCount(4);
        show(image, false);
        text = ui::label(this, "", textSize, 16, 18, ui::Weight::SemiBold, theme::textSecondary());
        text->setMaxWidth(std::max(20.0f, rect.width - 32));
        text->setMaxLines(std::max(1, (int) ((rect.height - 80) / text->lineHeight())));
        mark = slash(this, 18, rect.height - 50);
        mark->setFillColor(theme::textMuted());
        parent->add(this);
    }

    void Tile::colour() {
        const double now = clockx::monotonic();
        const auto v = (uint8_t) std::lround(255 * bright.value(now));   // r2: brightness .8 beside the focused one; the picture stays opaque
        const float in = comes.value(now);
        image->setFillColor(faded(Color(v, v, v, 255), opacity * in));
        const bool picture = shown != nullptr && in >= 1;
        setFillColor(picture ? theme::none() : faded(theme::surfaceElevated(), opacity));
        text->setColor(faded(theme::textSecondary(), opacity));
        mark->setFillColor(faded(theme::textMuted(), opacity));
    }

    void Tile::set(const std::string &title, const std::shared_ptr<Texture> &texture, const Vector2i &size, bool plain) {
        const bool has = texture != nullptr && size.x > 0 && size.y > 0;
        if (title == current && (has ? texture == shown : shown == nullptr && plain == bare)) {
            return;
        }
        const bool other = title != current, had = shown != nullptr;
        if (other) {
            bright.snap(dim ? 0.8f : 1);        // a cell that shows another title now
        }
        current = title;
        bare = plain;
        comes.snap(1);
        if (has) {
            if (!other && !had && ui::smoothScrolling()) {
                comes.snap(0);
                comes.go(1, clockx::monotonic(), PANEL);
                glows = true;
                ui::keepMoving();
            }
            image->setTexture(texture.get(), true);
            cover(image, size, getSize().x, getSize().y);
            shown = texture;
            shownSize = size;
        } else {
            image->setTexture(nullptr);
            shown.reset();
            text->setText(title);
        }
        show(image, has);
        show(text, !has && !plain);
        show(mark, !has && !plain && getSize().y >= 200);
        colour();
    }

    void Tile::set(const std::string &title, const std::shared_ptr<ImageSet> &i, bool plain) {
        set(title, i && !i->variants.empty() ? i->at(0).texture : nullptr, i && !i->variants.empty() ? i->at(0).size : Vector2i(), plain);
    }

    void Tile::setDim(bool d) {
        if (d != dim) {
            dim = d;
            bright.go(d ? 0.8f : 1, clockx::monotonic(), FAST, ui::smoothScrolling());
            glows = !bright.settled(clockx::monotonic()) || !comes.settled(clockx::monotonic());
            colour();
            if (glows) {
                ui::keepMoving();
            }
        }
    }

    void Tile::onUpdate() {
        if (glows) {
            const double now = clockx::monotonic();
            glows = !bright.settled(now) || !comes.settled(now);
            colour();
            ui::keepMoving();
        }
        RectangleShape::onUpdate();
    }

    void Tile::place(const FloatRect &r) {
        setPosition(r.left, r.top);
        if (getSize().x != r.width || getSize().y != r.height) {
            setSize(r.width, r.height);
            if (shown != nullptr) {
                cover(image, shownSize, r.width, r.height);
            }
        }
    }

    void Tile::setOpacity(float o) {
        if (o != opacity) {
            opacity = o;
            colour();
        }
    }

    void Tile::setProgress(float fraction) {
        if (bar == nullptr && fraction > 0) {
            bar = line(this, 0, getSize().y - 5, getSize().x, 5, true);
        }
        if (bar != nullptr) {
            show(bar, fraction > 0);
            bar->setFraction(fraction);
        }
    }

    void Tile::setMarks(bool watched, bool downloaded) {
        auto badge = [this](RectangleShape *&b, ui::Pict pict, float right) {
            if (b == nullptr) {
                b = ui::box(this, FloatRect(getSize().x - right, 10, 36, 36), theme::withAlpha(theme::background(), 220), theme::corner());
                auto *i = new ui::Pictogram(pict, 22, theme::textStrong());
                i->setPosition(7, 7);
                b->add(i);
            }
        };
        if (watched) badge(watchedMark, ui::Pict::Check, 46);
        if (downloaded) badge(savedMark, ui::Pict::Download, 46);
        if (watchedMark) show(watchedMark, watched);
        if (savedMark) {
            show(savedMark, downloaded);
            savedMark->setPosition(getSize().x - (watched ? 88 : 46), 10);
        }
    }

    // ------------------------------------------------------------------------------------------------ channel identity
    namespace {
        // a slanted band from `left`, `width` wide at the lower edge, cut at the right edge
        ConvexShape *band(C2DObject *parent, float left, float width, const Vector2f &box) {
            const float lean = SLASH_LEAN * box.y;
            std::vector<Vector2f> in = {{left, box.y}, {left + lean, 0}, {left + width + lean, 0}, {left + width, box.y}}, out;
            for (size_t i = 0; i < in.size(); i++) {
                const Vector2f a = in[i], b = in[(i + 1) % in.size()];
                if (a.x <= box.x) {
                    out.push_back(a);
                }
                if ((a.x <= box.x) != (b.x <= box.x)) {
                    out.push_back({box.x, a.y + (b.y - a.y) * (box.x - a.x) / (b.x - a.x)});
                }
            }
            auto *s = new ConvexShape((unsigned) out.size());
            for (size_t i = 0; i < out.size(); i++) {
                s->setPoint(i, out[i]);
            }
            s->setFillColor(theme::surfaceElevated());
            parent->add(s);
            return s;
        }
    }

    void slants(C2DObject *parent, const Vector2f &box, Shape *out[2]) {
        out[0] = band(parent, box.x * 0.62f, box.x * 0.09f, box);
        out[1] = band(parent, box.x * 0.76f, box.x * 0.3f, box);
    }

    void logoGround(ui::LogoView *view, const std::shared_ptr<ImageSet> &logo) {
        view->setCornersRadius(theme::corner());
        view->setFillColor(logo && !logo->variants.empty() && logo->dark ? theme::plate() : theme::logoTile());
    }

    Identity::Identity(C2DObject *parent, const FloatRect &r, const FloatRect &inner)
            : RectangleShape(r), area(inner.width > 0 ? inner : FloatRect(0, 0, r.width, r.height)) {
        setFillColor(theme::card());
        Shape *bands[2];
        slants(this, {r.width, r.height}, bands);
        plate = ui::box(this, FloatRect(std::round(area.left + area.width * 0.18f), std::round(area.top + area.height * 0.22f),
                                        std::round(area.width * 0.64f), std::round(area.height * 0.56f)), theme::plate(), theme::corner());
        image = ui::box(this, FloatRect(0, 0, 1, 1), theme::untinted(), 0);
        text = titleLabel(this, (unsigned) std::max(40L, std::lround(area.height * 0.2f)), std::round(area.left + area.width * 0.08f), area.width * 0.84f, 2);
        text->setAlign(ui::Align::Center, area.width * 0.84f);
        show(plate, false);
        show(image, false);
        parent->add(this);
    }

    void Identity::set(const std::string &name, const std::shared_ptr<ImageSet> &logo) {
        const ImageVariant *v = logo && !logo->variants.empty() ? &logo->at(1) : nullptr;
        setTitleText(text, name);
        text->setPosition(text->getPosition().x, std::round(area.top + (area.height - text->height()) / 2));
        show(text, v == nullptr);
        show(plate, v != nullptr && logo->dark);
        show(image, v != nullptr);
        if (v == nullptr) {
            image->setTexture(nullptr);
            shown.reset();
        } else if (v->texture != shown) {
            image->setTexture(v->texture.get(), true);
            shown = v->texture;
            fit::Options o;
            o.maxUpscale = 1.15f;      // a small logo stays small and sharp
            const float w = area.width * 0.52f, h = area.height * 0.4f;
            const fit::Placement p = fit::place(fit::Mode::Logo, (float) v->size.x, (float) v->size.y, w, h, o);
            const fit::Rect d = fit::pixelSnap(p.dst);
            image->setTextureRect(ui::texelRect(p.src));
            image->setSize(d.w, d.h);
            image->setPosition(std::round(area.left + (area.width - w) / 2 + d.x), std::round(area.top + (area.height - h) / 2 + d.y));
        }
    }

    // ------------------------------------------------------------------------------------------------ wide card
    WideCard::WideCard(C2DObject *parent, float x, float y) : RectangleShape(FloatRect(x, y, W, H + 70)) {
        setFillColor(theme::none());
        ground = ui::box(this, FloatRect(0, 0, W, H), theme::card(), theme::corner());
        ground->setCornerPointCount(4);
        picture = new Tile(this, FloatRect(0, 0, W, H));
        poster = new Tile(this, FloatRect(0, 0, POSTER_W, H), theme::CAPTION);
        show(poster, false);
        const float at = POSTER_W + 18, room = W - at - 14;
        innerTitle = titleLabel(this, theme::BODY, at, room, 3);
        innerNote = ui::label(this, "", theme::CAPTION, at, 0, ui::Weight::Regular, theme::textMuted());
        innerNote->setMaxWidth(room);
        innerNote->setMaxLines(2);
        title = ui::label(this, "", theme::LABEL, 0, H + 10, ui::Weight::SemiBold, theme::textSecondary());
        note = ui::label(this, "", theme::CAPTION, 0, H + 40, ui::Weight::Regular, theme::textMuted());
        title->setMaxWidth(W);
        note->setMaxWidth(W);
        place(false);
        parent->add(this);
    }

    void WideCard::setText(const std::string &t, const std::string &n, float progress) {
        title->setText(t);
        note->setText(n);
        setTitleText(innerTitle, t);
        innerNote->setText(n);
        const size_t dot = n.find(" \xC2\xB7 ");
        if (dot != std::string::npos && innerNote->height() > innerNote->lineHeight() * 1.5f) {
            innerNote->setText(n.substr(0, dot) + "\n" + n.substr(dot + 4));       // the season, the episode: never cut in the middle
        }
        const float words = innerTitle->height() + 8 + innerNote->height();      // in the middle beside the poster
        innerTitle->setPosition(innerTitle->getPosition().x, std::round((H - words) / 2));
        innerNote->setPosition(innerNote->getPosition().x, std::round((H - words) / 2 + innerTitle->height() + 8));
        if (bar == nullptr && progress > 0) {
            bar = line(this, 0, H - 5, W, 5, true);
        }
        if (bar != nullptr) {
            show(bar, progress > 0);
            bar->setFraction(progress);
        }
    }

    void WideCard::setPicture(const std::string &name, const std::shared_ptr<ImageSet> &wide, const std::shared_ptr<ImageSet> &p, bool coming) {
        const bool landscape = wide && !wide->variants.empty(), alone = !landscape && !coming && p && !p->variants.empty();
        if (alone) {
            poster->set(name, p);
        } else {
            picture->set(name, landscape ? wide : nullptr, coming);
        }
        show(ground, alone);
        show(poster, alone);
        show(picture, !alone);
        place(alone);
        if (identity) show(identity, false);
    }

    void WideCard::place(bool beside) {
        show(innerTitle, beside);
        show(innerNote, beside);
        show(title, !beside);
        show(note, !beside);
    }

    void WideCard::setChannel(const std::string &name, const std::shared_ptr<ImageSet> &logo) {
        if (identity == nullptr) {
            identity = new Identity(this, FloatRect(0, 0, W, H));
        }
        identity->set(name, logo);
        show(identity, true);
        show(picture, false);
        show(poster, false);
        show(ground, false);
        place(false);
    }

    void WideCard::setFocused(bool on) {
        picture->setDim(!on);
        poster->setDim(!on);
        title->setColor(on ? theme::textStrong() : theme::textSecondary());
        note->setColor(on ? theme::textSecondary() : theme::textMuted());
        innerTitle->setColor(on ? theme::textStrong() : theme::textSecondary());
        innerNote->setColor(on ? theme::textSecondary() : theme::textMuted());
    }

    // ------------------------------------------------------------------------------------------------ scene
    namespace {
        const float TOP_SHADE = 250;
    }

    Scene::Scene(C2DObject *parent, const FloatRect &r, const FloatRect &p, bool edges) : RectangleShape(r) {
        setFillColor(theme::none());
        before = ui::box(this, FloatRect(0, 0, r.width, r.height), theme::untinted(), 0);
        image = ui::box(this, FloatRect(0, 0, r.width, r.height), theme::untinted(), 0);
        if (edges) {
            const float top = std::round(r.height * 0.46f);
            shades.push_back(ui::groundFade(this, FloatRect(0, 0, std::round(r.width * 0.5f), r.height), ui::Edge::Left));
            shades.push_back(ui::groundFade(this, FloatRect(0, top, r.width, r.height - top), ui::Edge::Bottom));
            // the source and the clock stand on it: readable over a bright sky too
            shades.push_back(ui::groundFade(this, FloatRect(0, 0, r.width, TOP_SHADE), ui::Edge::Top, 225 / 255.0f));
        }
        if (p.width > 0) {
            poster = new Tile(this, FloatRect(p.left - r.left, p.top - r.top, p.width, p.height), theme::HEADING);
            show(poster, false);
        }
        show(image, false);
        show(before, false);
        for (auto *s: shades) show(s, false);
        parent->add(this);
    }

    void Scene::leave(double now) {
        if (shown == nullptr) {
            return;
        }
        const float o = fade.value(now);
        last = shown;
        before->setTexture(last.get(), true);
        cover(before, size, getSize().x, getSize().y, 0.5f, 0.3f);
        gone.snap(o);
        gone.go(0, now, GOES, ui::smoothScrolling());
        left = -1;
        under = false;
        shown.reset();
        image->setTexture(nullptr);
    }

    void Scene::set(const std::string &key, const std::string &title, const std::shared_ptr<ImageSet> &backdrop,
                    const std::shared_ptr<ImageSet> &posterImage, bool posterWanted, double now) {
        const ImageVariant *v = backdrop && !backdrop->variants.empty() ? &backdrop->at(0) : nullptr;
        const bool other = key != shownKey;
        if (!Living::get().lightOf(backdrop)) {
            Living::get().lightOf(posterImage);
        }
        if (v != nullptr && v->texture != shown && (other || shown == nullptr)) {
            leave(now);
            // the next picture comes over the one before, which stays as it is until it is covered
            under = last != nullptr && gone.value(now) > 0.99f;
            image->setTexture(v->texture.get(), true);
            shown = v->texture;
            size = v->size;
            flight.snap(1);
            flown = 1;
            image->setPosition(0, 0);
            shade(FloatRect(0, 0, getSize().x, getSize().y));
            cover(image, size, getSize().x, getSize().y, 0.5f, 0.3f);
            fade.snap(0);
            fade.go(1, now, COMES, ui::smoothScrolling());
            drawn = -1;
        } else if (v == nullptr && other) {
            leave(now);
        }
        shownKey = key;
        if (poster != nullptr) {
            const bool wanted = shown == nullptr && posterWanted;
            if (wanted) {
                poster->set(title, posterImage);
                if (framed.target() < 1 || other) {
                    framed.snap(0);
                    framed.go(1, now, COMES, ui::smoothScrolling());
                    frame = -1;
                }
            } else {
                framed.snap(0);
            }
            show(poster, wanted);
        }
        tick(now);
    }

    FloatRect between(const FloatRect &a, const FloatRect &b, float t) {
        auto at = [t](float x, float y) { return x + (y - x) * t; };
        return FloatRect(at(a.left, b.left), at(a.top, b.top), at(a.width, b.width), at(a.height, b.height));
    }

    // the picture's edges go over into the page, wherever it is
    void Scene::shade(const FloatRect &r) {
        if (!shades.empty()) {
            const float top = std::round(r.height * 0.46f);
            shades[0]->setPosition(r.left, r.top);
            shades[0]->setSize(std::round(r.width * 0.5f), r.height);
            shades[1]->setPosition(r.left, r.top + top);
            shades[1]->setSize(r.width, r.height - top);
            shades[2]->setPosition(r.left, r.top);
            shades[2]->setSize(r.width, TOP_SHADE * r.height / getSize().y);
        }
    }

    void Scene::flyFrom(const FloatRect &from, double now, double seconds) {
        if (shown != nullptr) {
            origin = from;
            fade.snap(1);
            flight.snap(0);
            flight.go(1, now, seconds);
            flown = -1;
            tick(now);
        }
    }

    void Scene::onDraw(Transform &transform, bool draw) {
        if (draw && flown < 1 && shown != nullptr) {
            const LayerOutside outside;
            RectangleShape::onDraw(transform, draw);
        } else {
            RectangleShape::onDraw(transform, draw);
        }
    }

    bool Scene::tick(double now) {
        const float o = fade.value(now), f = flight.value(now);
        bool moved = false;
        if (f != flown && shown != nullptr) {
            flown = f;
            const FloatRect r = between(origin, FloatRect(0, 0, getSize().x, getSize().y), f);
            image->setPosition(r.left, r.top);
            cover(image, size, r.width, r.height, 0.5f, 0.3f);
            shade(r);
            moved = true;
        }
        if (last != nullptr) {
            const float g = under ? (o < 1 ? 1.0f : 0.0f) : gone.value(now);
            if (g != left) {
                left = g;
                before->setFillColor(faded(theme::untinted(), g));
                moved = true;
            }
            if (g <= 0) {
                before->setTexture(nullptr);
                last.reset();
            }
        }
        if (o != drawn) {
            drawn = o;
            image->setFillColor(faded(theme::untinted(), o));
            moved = true;
        }
        if (poster != nullptr && framed.value(now) != frame) {
            frame = framed.value(now);
            poster->setOpacity(frame);
            moved = true;
        }
        show(image, shown != nullptr);
        show(before, last != nullptr);
        for (auto *s: shades) show(s, shown != nullptr || last != nullptr);
        return moved;
    }

    void showScene(Scene *scene, ImageLoader &images, const std::string &key, const std::string &title, const std::string &backdrop,
                   const std::string &poster, ImageKind posterKind, bool known, double now) {
        const bool coming = !backdrop.empty() && !images.failed(ImageKind::Backdrop, backdrop);
        scene->set(key, title, backdrop.empty() ? nullptr : images.get(ImageKind::Backdrop, backdrop),
                   poster.empty() ? nullptr : images.get(posterKind, poster), known && !coming, now);
    }

    // ------------------------------------------------------------------------------------------------ pager, tabs
    namespace {
        void clear(C2DObject *o) {
            for (C2DObject *c: std::vector<C2DObject *>(o->getChilds())) {
                o->remove(c);
                delete c;
            }
        }

        // the first / second button of a pair; on a keyboard both keys stand at the end
        float key(C2DObject *parent, actions::Action action, bool second, float x, float y) {
            const actions::Device device = actions::tracker().active();
            if (device == actions::Device::Keyboard) {
                return second ? ui::actionGlyph(parent, action, x, y, 32, device) : 0;
            }
            const PadButton b = second ? actions::binding(action).pad2 : actions::binding(action).pad;
            const ui::Glyph g = b == PadButton::L1 ? ui::Glyph::L1 : b == PadButton::R1 ? ui::Glyph::R1
                                : b == PadButton::L2 ? ui::Glyph::L2 : ui::Glyph::R2;
            auto *glyph = new ui::ButtonGlyph(g, 32);
            glyph->setPosition(x, y);
            parent->add(glyph);
            return glyph->getSize().x;
        }
    }

    Pager::Pager(C2DObject *parent, float x, float middle) : RectangleShape(FloatRect(x, middle - 20, 1, 40)) {
        setFillColor(theme::none());
        parent->add(this);
    }

    void Pager::set(const std::string &name, const std::string &count, float maxWidth) {
        const std::string now = name + '\n' + count + (actions::tracker().active() == actions::Device::Keyboard ? "k" : "p");
        if (now == shown) {
            return;
        }
        shown = now;
        clear(this);
        float x = key(this, actions::Action::Page, false, 0, 4);
        x += x > 0 ? 14 : 0;
        auto *n = ui::label(this, name, theme::BODY, x, ui::Label::centerOffset(theme::BODY, 40), ui::Weight::SemiBold, theme::textPrimary());
        n->setMaxWidth(std::max(60.0f, maxWidth - 190));
        x += n->width() + 14;
        if (!count.empty()) {
            auto *c = ui::label(this, count, theme::LABEL, x, ui::Label::centerOffset(theme::LABEL, 40) + 1, ui::Weight::Regular, theme::textMuted());
            x += c->width() + 14;
        }
        key(this, actions::Action::Page, true, x, 4);
    }

    Tabs::Tabs(C2DObject *parent, float x, float y, actions::Action k) : RectangleShape(FloatRect(x, y, 1, 44)), keys(k) {
        setFillColor(theme::none());
        parent->add(this);
    }

    void Tabs::set(const std::vector<Tab> &tabs, int at) {
        const actions::Device device = actions::tracker().active();
        if (tabs != shown || device != drawnFor || band == nullptr) {
            shown = tabs;
            drawnFor = device;
            clear(this);
            views.clear();
            underline = nullptr;
            left = ui::box(this, FloatRect(0, 0, 1, 1), theme::none(), 0);
            const float lead = tabs.size() > 1 ? key(left, keys, false, 0, 3) : 0;
            before = lead > 0 ? lead + 30 : 0;
            auto *clip = new ui::ClipPanel(FloatRect(before - 6, 0, room > 0 ? room - before : theme::SCREEN_W, 47));
            add(clip);
            band = ui::box(clip, FloatRect(6, 0, 1, 1), theme::none(), 0);
            float x = 0;
            for (const Tab &t: tabs) {
                View v;
                v.x = x;
                v.name = ui::label(band, t.name, theme::BODY, x, ui::Label::centerOffset(theme::BODY, 41), ui::Weight::SemiBold);
                x += v.name->width();
                v.count = nullptr;
                if (!t.count.empty()) {
                    x += 10;
                    v.count = ui::label(band, t.count, theme::LABEL, x, ui::Label::centerOffset(theme::LABEL, 41) + 1, ui::Weight::Regular);
                    x += v.count->width();
                }
                v.w = x - v.x;
                views.push_back(v);
                x += 36;
            }
            total = x - 36;
            underline = ui::box(band, FloatRect(0, 41, 1, 3), theme::accent(), 0);
            right = ui::box(this, FloatRect(0, 0, 1, 1), theme::none(), 0);
            if (tabs.size() > 1) {
                const float w = key(right, keys, true, 0, 3);
                const float end = room > 0 ? std::min(before + total + 30, room - w) : before + total + 30;
                right->setPosition(end, 0);
                clip->setSize(end - 10 - (before - 6), 47);
            }
            open = -2;
        }
        if (at != open) {
            const bool known = open >= 0;
            open = at;
            place(known);
        }
    }

    void Tabs::setFocused(int tab) {
        if (tab != focused) {
            focused = tab;
            place(true);
        }
    }

    void Tabs::place(bool animate) {
        for (int i = 0; i < (int) views.size(); i++) {
            const bool on = i == open;
            views[(size_t) i].name->setColor(on || i == focused ? theme::textStrong() : shown[(size_t) i].off ? theme::textMuted() : theme::textSecondary());
            if (views[(size_t) i].count) {
                views[(size_t) i].count->setColor(on ? theme::textSecondary() : theme::textMuted());
            }
        }
        animate = animate && ui::smoothScrolling();
        const double now = clockx::monotonic();
        const bool some = open >= 0 && open < (int) views.size();
        show(underline, some);
        if (some) {
            lineX.go(views[(size_t) open].x, now, PANEL, animate);
            lineW.go(views[(size_t) open].w, now, PANEL, animate);
        }
        float to = 0;
        if (room > 0 && views.size() > 1 && open >= 0 && open < (int) views.size()) {
            const float window = right->getPosition().x - 40 - before;
            const View &v = views[(size_t) open];
            const float most = std::max(0.0f, total - window);
            to = std::max(0.0f, std::min(most, v.x + v.w / 2 - window / 2));
        }
        roll.go(to, now, PANEL, animate);
        draw(now);
        ui::keepMoving();
    }

    void Tabs::draw(double now) {
        band->setPosition(6 - std::round(roll.value(now)), 0);
        underline->setPosition(std::round(lineX.value(now)), 41);
        underline->setSize(std::round(lineW.value(now)), 3);
        rests = lineX.settled(now) && lineW.settled(now) && roll.settled(now);
    }

    void Tabs::onUpdate() {
        if (!rests && underline != nullptr) {
            draw(clockx::monotonic());
            ui::keepMoving();
        }
        RectangleShape::onUpdate();
    }

    // ------------------------------------------------------------------------------------------------ notice, skeleton
    Notice::Notice(C2DObject *parent, float x, float y, float width) : RectangleShape(FloatRect(x, y, width, 300)) {
        setFillColor(theme::none());
        title = ui::label(this, "", theme::HEADING, 0, 84, ui::Weight::SemiBold, theme::textStrong());
        title->setMaxWidth(width);
        text = ui::label(this, "", theme::BODY, 0, 138, ui::Weight::Regular, theme::textSecondary());
        text->setMaxWidth(std::min(width, 980.0f));
        text->setMaxLines(5);
        parent->add(this);
        hide();
    }

    void Notice::set(ui::Pict pict, const std::string &t, const std::string &more) {
        if (icon == nullptr || icon->kind() != pict) {
            if (icon != nullptr) {
                remove(icon);
                delete icon;
            }
            icon = new ui::Pictogram(pict, 56, theme::textMuted());
            icon->setPosition(-icon->inkLeft(), 0);
            add(icon);
        }
        title->setText(t);
        text->setText(more);
        show(this, !t.empty());
    }

    void Notice::setLines(ui::Pict pict, const std::string &all) {
        const size_t end = all.find('\n');
        set(pict, all.substr(0, end), end == std::string::npos ? "" : all.substr(end + 1));
    }

    Skeleton::Skeleton(C2DObject *parent, const std::vector<FloatRect> &shapes)
            : RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H)) {
        setFillColor(theme::none());
        for (const FloatRect &r: shapes) {
            boxes.push_back(ui::box(this, r, theme::surfaceElevated(), theme::corner()));
        }
        parent->add(this);
        show(this, false);
    }

    bool Skeleton::tick(double now) {
        if (!isVisible()) {
            return false;
        }
        const float wave = ui::smoothScrolling() ? 0.5f + 0.5f * (float) std::cos(now * 3.14159) : 0.7f;
        for (auto *b: boxes) {
            b->setFillColor(faded(theme::surfaceElevated(), 0.35f + 0.65f * wave));
        }
        return true;
    }
}
