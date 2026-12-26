#include <algorithm>
#include <cmath>

#include "components.h"
#include "scroll_math.h"
#include "widgets.h"
#include "../i18n/i18n.h"
#include "../core/utf8.h"
#include "../platform/clock.h"
#include "../ui2/geometry.h"
#include "../ui2/parts.h"
#include "../ui2/shapes.h"
#include "../ui2/smooth.h"

using namespace c2d;

namespace ui {

    RectangleShape *box(C2DObject *parent, const FloatRect &rect, const Color &color, float radius) {
        auto *r = new RectangleShape(rect);
        r->setFillColor(color);
        if (radius * 2 < std::min(rect.width, rect.height)) {   // nearly square; pills stay round
            radius = std::min(radius, theme::corner());
        }
        if (radius > 0) {
            r->setCornersRadius(radius);
            r->setCornerPointCount(8);
        }
        if (parent) {
            parent->add(r);
        }
        return r;
    }

    Label *label(C2DObject *parent, const std::string &text, unsigned size, float x, float y, Weight weight,
                 Color color) {
        auto *l = new Label(text, size, weight, color);
        l->setPosition(x, y);
        if (parent) {
            parent->add(l);
        }
        return l;
    }

    C2DObject *background(C2DObject *parent) {
        // a flat colour, or the theme's lights: dithered, a few levels of a plain gradient show as bands on a TV
        auto *g = new Ground(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
        if (parent) {
            parent->add(g);
        }
        return g;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    namespace {
        // the symbol of a round key, exactly in its middle, with soft edges
        void padSymbol(RectangleShape *key, Glyph glyph, float s) {
            const int side = (int) std::ceil(s);
            const float c = (float) side / 2, w = std::max(2.0f, std::round(s * 0.072f)), r = s * 0.2f;
            const Color colour = glyph == Glyph::Cross ? theme::padCross() : glyph == Glyph::Circle ? theme::padCircle()
                                 : glyph == Glyph::Square ? theme::padSquare() : theme::padTriangle();
            key->add(new ui2::Ink("pad " + std::to_string((int) glyph) + " " + std::to_string(side), side, side, [=](ui2::raster::Canvas &out) {   // i18n-exempt: a texture key
                if (glyph == Glyph::Cross) {
                    const float a = r * 0.86f;
                    out.stroke({c - a, c - a}, {c + a, c + a}, w);
                    out.stroke({c - a, c + a}, {c + a, c - a}, w);
                } else if (glyph == Glyph::Circle) {
                    out.ring({c, c}, r, w);
                } else if (glyph == Glyph::Square) {
                    const float a = std::round(r * 0.92f + w / 2);   // both edges of its lines between pixels
                    out.hollow(c - a, c - a, 2 * a, 2 * a, 1, w);
                } else {
                    // its centre of gravity in the key's middle
                    const float h = r * 1.2f, b = h * 0.866f;
                    const ui2::raster::Point p[3] = {{c, c - h}, {c + b, c + h / 2}, {c - b, c + h / 2}};
                    for (int i = 0; i < 3; i++) {
                        out.stroke(p[i], p[(i + 1) % 3], w);
                    }
                }
            }, colour));
        }

        // a named key: flat, its name as large as the hint's text (22 of 28)
        void namedKey(RectangleShape *key, const std::string &name, float s) {
            const unsigned ts = (unsigned) std::round(s * 0.78f);
            auto *l = new Label(name, ts, Weight::SemiBold, theme::textPrimary());
            const float w = std::max(std::round(s * 1.5f), std::round(l->width()) + 18);
            key->setSize(w, s);
            key->add(box(nullptr, FloatRect(0, 0, w, s), theme::keyName(), 4));
            l->setAlign(Align::Center, w);
            l->setPosition(0, Label::centerOffset(ts, s));
            key->add(l);
        }
    }

    ButtonGlyph::ButtonGlyph(Glyph glyph, float s) : RectangleShape(FloatRect(0, 0, s, s)) {
        setFillColor(theme::none());
        const Color fg = theme::textPrimary();
        // V7 design: a dark cap with a quiet edge, the symbol in its DualShock colour
        auto *cap = new CircleShape(s / 2.0f - 1);
        cap->setPosition(1, 1);
        cap->setFillColor(theme::surfaceElevated());
        cap->setOutlineColor(theme::divider());
        cap->setOutlineThickness(1);
        cap->setPointCount(24);
        add(cap);
        const float c = s / 2.0f;
        if ((glyph == Glyph::Cross || glyph == Glyph::Circle || glyph == Glyph::Square || glyph == Glyph::Triangle)) {
            padSymbol(this, glyph, s);
            return;
        }
        switch (glyph) {
            case Glyph::DPadLeft:
            case Glyph::DPadRight: {
                // the arrow head of one d-pad direction (filled, in the text colour)
                const float r = s * 0.19f;
                const float dir = glyph == Glyph::DPadLeft ? -1.0f : 1.0f;
                auto *head = new ConvexShape(3);
                head->setPoint(0, Vector2f(c + dir * r, c));
                head->setPoint(1, Vector2f(c - dir * r * 0.75f, c - r));
                head->setPoint(2, Vector2f(c - dir * r * 0.75f, c + r));
                head->setFillColor(fg);
                add(head);
                break;
            }
            default: {
                // shoulder / options buttons: a text pill instead of a round cap
                remove(cap);
                delete cap;
                const char *txt = glyph == Glyph::L1 ? "L1" : glyph == Glyph::R1 ? "R1" : glyph == Glyph::L2 ? "L2"
                                  : glyph == Glyph::R2 ? "R2" : glyph == Glyph::R3 ? "R3" : glyph == Glyph::DPad ? "D-PAD"
                                  : "OPTIONS";
                namedKey(this, txt, s);
                break;
            }
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    KeyCap::KeyCap(const std::string &text, float s) : RectangleShape(FloatRect(0, 0, s, s)) {
        setFillColor(theme::none());
        namedKey(this, text, s);
    }

    namespace {
        Glyph glyphOf(PadButton b) {
            switch (b) {
                case PadButton::Cross:
                    return Glyph::Cross;
                case PadButton::Circle:
                    return Glyph::Circle;
                case PadButton::Square:
                    return Glyph::Square;
                case PadButton::Triangle:
                    return Glyph::Triangle;
                case PadButton::L1:
                    return Glyph::L1;
                case PadButton::R1:
                    return Glyph::R1;
                case PadButton::L2:
                    return Glyph::L2;
                case PadButton::R2:
                    return Glyph::R2;
                case PadButton::Options:
                    return Glyph::Options;
                case PadButton::R3:
                    return Glyph::R3;
                case PadButton::Left:
                    return Glyph::DPadLeft;
                case PadButton::Right:
                    return Glyph::DPadRight;
                default:
                    return Glyph::DPad;
            }
        }

        std::vector<HintBar *> &bars() {
            static std::vector<HintBar *> list;
            return list;
        }
    }

    float actionGlyph(C2DObject *parent, actions::Action action, float x, float y, float size,
                      actions::Device device) {
        const actions::Binding &b = actions::binding(action);
        float start = x;
        if (device == actions::Device::Keyboard) {
            if (!actions::hasKeyboard(action)) {
                return 0;
            }
            for (int i = 0; i < 2; i++) {
                if (b.keys[i].kind == actions::KeyKind::None) {
                    continue;
                }
                if (x > start) {
                    x += 6;
                }
                auto *k = new KeyCap(actions::keyLabel(b.keys[i], i18n::tr("keys.space")), size);
                k->setPosition(x, y);
                parent->add(k);
                x += k->getSize().x;
            }
            return x - start;
        }
        auto *g = new ButtonGlyph(b.dpad ? Glyph::DPad : glyphOf(b.pad), size);
        g->setPosition(x, y);
        parent->add(g);
        x += g->getSize().x;
        if (!b.dpad && b.pad2 != PadButton::Count) {
            auto *g2 = new ButtonGlyph(glyphOf(b.pad2), size);
            g2->setPosition(x + 6, y);
            parent->add(g2);
            x += 6 + g2->getSize().x;
        }
        return x - start;
    }

    HintBar::HintBar() : RectangleShape(FloatRect(theme::SAFE_X, theme::SCREEN_H - theme::SAFE_Y - 40,
                                                  theme::SCREEN_W - 2 * theme::SAFE_X, 40)) {
        setFillColor(theme::none());
        bars().push_back(this);
    }

    HintBar::~HintBar() {
        auto &list = bars();
        list.erase(std::remove(list.begin(), list.end(), this), list.end());
    }

    void HintBar::setHints(const std::vector<Hint> &hints) {
        if (hints == current && drawnFor == actions::tracker().active() && (!hints.empty() || getChilds().empty())) {
            return;
        }
        current = hints;
        rebuild();
    }

    void HintBar::setShortcuts(const std::vector<actions::Action> &shortcuts) {
        extra = shortcuts;
    }

    std::vector<actions::Action> HintBar::declared(const C2DObject *owner) {
        std::vector<actions::Action> out;
        if (owner == nullptr) {
            return out;
        }
        for (HintBar *b: bars()) {
            if (b->ownerScreen != owner) {
                continue;
            }
            for (const Hint &h: b->current) {
                out.push_back(h.action);
            }
            out.insert(out.end(), b->extra.begin(), b->extra.end());
        }
        return out;
    }

    void HintBar::cover(const C2DObject *owner, bool covered) {
        for (HintBar *b: bars()) {
            if (b->ownerScreen == owner && owner != nullptr) {
                b->coveredBy = std::max(0, b->coveredBy + (covered ? 1 : -1));
            }
        }
    }

    void HintBar::onDraw(Transform &transform, bool draw) {
        RectangleShape::onDraw(transform, draw && coveredBy == 0);
    }

    void HintBar::refreshAll() {
        for (HintBar *b: bars()) {
            if (b->drawnFor != actions::tracker().active()) {
                b->rebuild();
            }
        }
    }

    void HintBar::rebuild() {
        drawnFor = actions::tracker().active();
        // regular spacing first; a compact layout when the hints do not fit (longer translations)
        const struct {
            unsigned size;
            float gap;
        } layouts[] = {{theme::LABEL, 34}, {20, 20}};
        for (const auto &layout: layouts) {
            for (auto *child: getChilds()) {
                remove(child);
                delete child;
            }
            float x = 0;
            bool any = false;
            for (const auto &h: current) {
                if (unseen && unseen(h)) {
                    continue;
                }
                float w = actionGlyph(this, h.action, x, (getSize().y - GLYPH) / 2, GLYPH, drawnFor);
                if (w <= 0) {
                    continue;   // no key for it on this device: not shown
                }
                any = true;
                x += w + 12;
                auto *l = label(this, h.text, layout.size, x, Label::centerOffset(layout.size, 40), Weight::Regular,
                                theme::textSecondary());
                x += l->width() + layout.gap;
            }
            width = any ? x - layout.gap : 0;
            if (width <= getSize().x) {
                break;
            }
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Button::Button(const std::string &text, const FloatRect &rect) : RectangleShape(rect) {
        setCornersRadius(theme::corner());
        setCornerPointCount(8);
        caption = new Label(text, theme::BUTTON_TEXT, Weight::SemiBold, theme::textPrimary());
        caption->setAlign(Align::Center, rect.width);
        add(caption);
        fit();
        refresh();
    }

    void Button::setIcon(Pict kind) {
        if (icon && icon->kind() == kind) {
            return;
        }
        if (icon) {
            remove(icon);
            delete icon;
            icon = nullptr;
        }
        if (kind != Pict::None) {
            icon = new Pictogram(kind, iconSize(), theme::textPrimary());
            add(icon);
        }
        fit();
        refresh();
    }

    float Button::iconSize() const {
        return std::round(std::min(26.0f, getSize().y * 0.36f));
    }

    float Button::iconWidth() const {
        return icon != nullptr ? std::round(icon->inkWidth()) : iconSize();
    }

    // NG16-FIX1: one text size in every language: a longer caption (a translation, "Resume offline 1:02:15") makes the
    // button wider instead of its text smaller or shortened
    void Button::fit() {
        const float iconW = icon ? iconWidth() + ICON_GAP : 0;
        caption->setMaxWidth(0);
        const unsigned size = theme::BUTTON_TEXT;
        caption->setCharSize(size);
        if (caption->width() > getSize().x - 32 - iconW) {
            setSize(std::ceil(caption->width() + 32 + iconW), getSize().y);
        }
        const float room = getSize().x - 32 - iconW;
        caption->setMaxWidth(room);
        const float y = Label::centerOffset(size, getSize().y);
        if (!icon) {
            caption->setAlign(Align::Center, getSize().x);
            caption->setPosition(0, y);
            return;
        }
        // the icon and the caption centred together
        const float total = iconW + std::min(room, caption->width());
        const float x = std::round((getSize().x - total) / 2);
        icon->setPosition(x - (std::round(icon->inkLeft())), std::round((getSize().y - iconSize()) / 2));
        caption->setAlign(Align::Left, 0);
        caption->setPosition(x + iconW, y);
    }

    void Button::setFocused(bool f) {
        focused = f;
        refresh();
    }

    void Button::setEnabled(bool e) {
        enabled = e;
        refresh();
    }

    void Button::setText(const std::string &text) {
        if (text != caption->getText()) {
            caption->setText(text);
            fit();
        }
    }

    void Button::setWidth(float w) {
        if (w == getSize().x) {
            return;
        }
        setSize(w, getSize().y);
        fit();
    }

    float Button::fitWidth(float minWidth, float maxWidth) {
        caption->setMaxWidth(0);
        caption->setCharSize(theme::BUTTON_TEXT);
        const float iconW = icon ? iconWidth() + ICON_GAP : 0;
        float w = std::round(std::min(maxWidth, std::max(minWidth, caption->width() + iconW + 2 * PADDING)));
        setWidth(w);
        fit();   // also when the width stays: the caption was measured at its full size
        return w;
    }

    void Button::setDanger(bool d) {
        if (d != danger) {
            danger = d;
            refresh();
        }
    }

    void Button::refresh() {
        // the focused one is light with dark text; no edge, no ring
        const Color text = !enabled ? theme::textMuted() : focused ? theme::textOnLight() : danger ? theme::danger() : theme::textPrimary();
        const Color fill = !enabled || !focused ? theme::surfaceElevated() : danger ? theme::danger() : theme::plate();
        const double now = clockx::monotonic();
        const bool a = fillTint.go(fill, now, smoothScrolling()), b = textTint.go(text, now, smoothScrolling());
        tinting = a || b;
        if (tinting) {
            keepMoving();
        }
        setFillColor(fillTint.value(now));
        caption->setColor(textTint.value(now));
        if (icon) {
            icon->setColor(textTint.value(now));
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    void Button::onUpdate() {
        if (tinting) {
            const double now = clockx::monotonic();
            tinting = !fillTint.settled(now) || !textTint.settled(now);
            setFillColor(fillTint.value(now));
            caption->setColor(textTint.value(now));
            if (icon) {
                icon->setColor(textTint.value(now));
            }
            keepMoving();
        }
        RectangleShape::onUpdate();
    }

    Monogram::Monogram(float size, unsigned fontSize) : RectangleShape(FloatRect(0, 0, size, size)) {
        setCornersRadius(size * 0.18f);
        setCornerPointCount(8);
        letters = new Label("", fontSize, Weight::SemiBold, theme::textStrong());
        letters->setAlign(Align::Center, size);
        letters->setPosition(0, Label::centerOffset(fontSize, size));
        add(letters);
        setFillColor(theme::surfaceElevated());
    }

    std::string Monogram::initials(const std::string &name) {
        std::u32string s = utf8::decode(name);
        std::vector<std::u32string> words;
        std::u32string w;
        for (char32_t c: s) {
            bool sep = c == U' ' || c == U'|' || c == U'-' || c == U'_' || c == U'.' || c == U'(' || c == U')'
                       || c == U'[' || c == U']';
            if (sep) {
                if (!w.empty()) {
                    words.push_back(w);
                }
                w.clear();
            } else {
                w.push_back(c);
            }
        }
        if (!w.empty()) {
            words.push_back(w);
        }
        // drop a country/provider prefix such as "TR:" or "UK:"
        if (words.size() > 1 && words[0].size() <= 4 && words[0].back() == U':') {
            words.erase(words.begin());
        }
        std::string out;
        for (size_t i = 0; i < words.size() && i < 2; i++) {
            char32_t c = words[i][0];
            if (c == U':') {
                continue;
            }
            if (c >= 'a' && c <= 'z') {
                c -= 32;
            }
            out += utf8::encode(c);
        }
        return out.empty() ? "?" : out;
    }

    Color Monogram::color(const std::string &name) {
        uint32_t h = 2166136261u;
        for (unsigned char c: name) {
            h = (h ^ c) * 16777619u;
        }
        return theme::monogram(h);
    }

    void Monogram::setName(const std::string &name) {
        if (name == current) {
            return;
        }
        current = name;
        letters->setText(initials(name));
        setFillColor(color(name));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    LogoView::LogoView(const FloatRect &rect, unsigned initialsSize, float pad, float upscale)
            : RectangleShape(rect), padding(pad), maxUpscale(upscale) {
        setCornersRadius(std::min(rect.width, rect.height) * 0.16f);
        setCornerPointCount(8);
        setFillColor(theme::logoTile());
        image = new RectangleShape(FloatRect(0, 0, 1, 1));
        image->setFillColor(theme::untinted());
        image->setVisibility(Visibility::Hidden);
        add(image);
        initials = new Label("", initialsSize, Weight::SemiBold, theme::textStrong());
        initials->setAlign(Align::Center, rect.width);
        initials->setMaxWidth(rect.width - 8);
        initials->setPosition(0, Label::centerOffset(initialsSize, rect.height));
        add(initials);
    }

    void LogoView::set(const std::string &name, const std::shared_ptr<Texture> &texture, const Vector2i &size) {
        bool hasImage = texture != nullptr && size.x > 0 && size.y > 0;
        if (name == currentName && hasImage == showingImage && (!hasImage || texture == shown)) {
            return;   // unchanged: rows are rebound on every move, keep that free
        }
        currentName = name;
        showingImage = hasImage;
        if (!hasImage) {
            // the hidden image shape still points at `shown`, which stays referenced until replaced
            image->setVisibility(Visibility::Hidden);
            initials->setText(Monogram::initials(name));
            initials->setVisibility(Visibility::Visible);
            setFillColor(Monogram::color(name));
            return;
        }
        if (texture != shown) {
            image->setTexture(texture.get(), true);
            image->setTextureRect(IntRect(0, 0, size.x, size.y));
            shown = texture;   // the previous texture is released only now
        }
        // Logo: the whole logo inside the padding, centred, enlarged at most maxUpscale - never cropped
        fit::Options o;
        o.padding = padding;
        o.maxUpscale = maxUpscale;
        fit::Placement p = fit::place(fit::Mode::Logo, (float) size.x, (float) size.y, getSize().x, getSize().y, o);
        const fit::Rect d = fit::pixelSnap(p.dst);
        image->setSize(d.w, d.h);
        image->setPosition(d.x, d.y);
        image->setVisibility(p.valid ? Visibility::Visible : Visibility::Hidden);
        initials->setVisibility(Visibility::Hidden);
        setFillColor(theme::logoTile());
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ScrollBar::ScrollBar(float x, float y, float height) : RectangleShape(FloatRect(x, y, WIDTH, height)) {
        // three pixels, square, in the middle of its place
        setFillColor(theme::none());
        box(this, FloatRect(2, 0, 3, height), theme::scrollTrack(), 0);
        thumb = box(this, FloatRect(2, 0, 3, WIDTH * 8), theme::scrollThumb(), 0);
        setVisibility(Visibility::Hidden);
    }

    void ScrollBar::setRange(int total, int visible, int first) {
        scroll::Thumb t = scroll::thumb(getSize().y, total, visible, first, 48);
        setVisibility(t.visible ? Visibility::Visible : Visibility::Hidden);
        if (t.visible) {
            thumb->setSize(3.0f, std::round(t.length));
            thumb->setPosition(2.0f, std::round(t.offset));
        }
    }

    void ScrollBar::setActive(bool a) {
        active = a;
        thumb->setFillColor(active ? theme::scrollThumb() : theme::scrollThumbIdle());
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Spinner::Spinner(float size) : RectangleShape(FloatRect(0, 0, size * 3.6f, size)) {
        setFillColor(theme::none());
        for (int i = 0; i < 3; i++) {
            dots[i] = new CircleShape(size / 2.0f);
            dots[i]->setPointCount(16);
            dots[i]->setPosition((float) i * size * 1.3f, 0);
            dots[i]->setFillColor(theme::textMuted());
            add(dots[i]);
        }
    }

    bool Spinner::tick(double now) {
        int p = (int) (now / 0.12) % 6;  // ~8 visual steps per second: cheap redraws
        if (p == phase) {
            return false;
        }
        phase = p;
        for (int i = 0; i < 3; i++) {
            bool lit = (p % 3) == i;
            dots[i]->setFillColor(lit ? theme::accent() : theme::textMuted());
        }
        return true;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////
    // Smooth scrolling and its clip region
    //
    // libcross2d has no clipping. Its GL2 renderer issues each object's draw call immediately (no batching), so
    // a GL scissor rectangle set before a list's children are drawn and removed after them clips exactly those
    // children. The scissor is used only while a list is gliding (a row is partially outside the list); a list
    // at rest draws exactly as before, unclipped.

    namespace {
        bool g_smooth = true;
        double g_scrollingUntil = 0;

        double clockNow() {
            return clockx::monotonic();
        }

#if defined(__PS4__) || defined(V7_UI_PREVIEW)
        struct Scissor {
            GLint x, y, w, h;
        };
        std::vector<Scissor> g_scissors;

        // screen rectangle in UI coordinates (= framebuffer pixels: the renderer's projection is the drawable size)
        void pushClip(const FloatRect &r) {
            GLint vp[4] = {0, 0, (GLint) theme::SCREEN_W, (GLint) theme::SCREEN_H};
            glGetIntegerv(GL_VIEWPORT, vp);
            Scissor s{(GLint) std::floor(r.left), (GLint) vp[3] - (GLint) std::ceil(r.top + r.height),
                      (GLint) std::ceil(r.width), (GLint) std::ceil(r.height)};
            if (!g_scissors.empty()) {
                // nested lists: the intersection
                const Scissor &o = g_scissors.back();
                GLint x2 = std::min(s.x + s.w, o.x + o.w);
                GLint y2 = std::min(s.y + s.h, o.y + o.h);
                s.x = std::max(s.x, o.x);
                s.y = std::max(s.y, o.y);
                s.w = std::max(0, x2 - s.x);
                s.h = std::max(0, y2 - s.y);
            }
            g_scissors.push_back(s);
            glEnable(GL_SCISSOR_TEST);
            glScissor(s.x, s.y, s.w, s.h);
        }

        void popClip() {
            if (g_scissors.empty()) {
                return;
            }
            g_scissors.pop_back();
            if (g_scissors.empty()) {
                glDisable(GL_SCISSOR_TEST);   // the renderer and mpv never see a scissor left behind
            } else {
                const Scissor &s = g_scissors.back();
                glScissor(s.x, s.y, s.w, s.h);
            }
        }
#else
        void pushClip(const FloatRect &) {}

        void popClip() {}
#endif

        // the list / grid area on screen, from the draw transform
        FloatRect screenRect(const Transform &combined, float w, float h, float marginX) {
            Vector2f a = combined.transformPoint(-marginX, 0);
            Vector2f b = combined.transformPoint(w + marginX, h);
            const ui2::Layer &l = ui2::Layer::current();   // the page it is in is on its way in
            a = {a.x + l.dx, a.y + l.dy};
            b = {b.x + l.dx, b.y + l.dy};
            return {std::min(a.x, b.x), std::min(a.y, b.y), std::fabs(b.x - a.x), std::fabs(b.y - a.y)};
        }

        // focus borders and the poster lift reach a little outside the cells: kept visible at the sides
        const float CLIP_MARGIN_X = 12;
    }

    void ClipPanel::onDraw(Transform &transform, bool draw) {
        if (draw) pushClip(screenRect(transform * getTransform(),getSize().x,getSize().y,0));
        RectangleShape::onDraw(transform,draw);
        if (draw) popClip();
    }

    void setSmoothScrolling(bool on) {
        g_smooth = on;
    }

    bool smoothScrolling() {
        return g_smooth;
    }

    bool scrolling(double now) {
        return now < g_scrollingUntil;
    }

    void keepMoving() { g_scrollingUntil = clockNow() + 0.05; }

    // pictures that arrive while the rows glide bind the cells again; the movement goes on
    bool GridView::keepsGliding(int count, int before, bool animate) {
        const bool same = count == countSeen && firstRow == before;
        countSeen = count;
        return !animate && g_smooth && same && !smooth.settled((float) firstRow);
    }

    bool ListView::keepsGliding(int count, int before, bool animate) {
        const bool same = count == countSeen && first == before;
        countSeen = count;
        return !animate && g_smooth && same && !smooth.settled((float) first);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    GridView::GridView(const FloatRect &rect, float cellW, float cellH, int columns, int visibleRows, Adapter *a,
                       int peekRows)
            : RectangleShape(rect), adapter(a), cols(std::max(1, columns)), rows(std::max(1, visibleRows)),
              peek(std::max(0, peekRows)) {
        setFillColor(theme::none());
        float usableW = rect.width - ScrollBar::WIDTH - ScrollBar::GAP;
        gapX = cols > 1 ? std::max(0.0f, (usableW - (float) cols * cellW) / (float) (cols - 1)) : 0;
        float gapY = rows > 1 ? std::max(0.0f, (rect.height - (float) rows * cellH) / (float) (rows - 1)) : 0;
        cellWidth = cellW;
        cellHeight = cellH;
        pitchY = cellH + gapY;
        extent = (float) rows * cellH + (float) (rows - 1) * gapY;
        // one extra row: while gliding, a row enters as another leaves (after the peek rows)
        for (int r = 0; r <= rows + peek; r++) {
            for (int c = 0; c < cols; c++) {
                C2DObject *cell = adapter->createCell(cellW, cellH);
                add(cell);
                cells.push_back(cell);
            }
        }
        bar = new ScrollBar(rect.width - ScrollBar::WIDTH, 0, rect.height);
        add(bar);
        binder.resize((int) cells.size());
        reload();
    }

    void GridView::reload() {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(sel, 0), count - 1);
        layout(false);
    }

    void GridView::setSelected(int index) {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(index, 0), count - 1);
        layout(false);   // a jump: no glide from unrelated content
    }

    bool GridView::navigate(int dx, int dy) {
        int target = scroll::gridMove(sel, dx, dy, cols, adapter->count());
        if (target < 0 || target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    bool GridView::page(int pages) {
        int target = scroll::gridPage(sel, pages, rows, cols, adapter->count());
        if (target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    void GridView::setFocused(bool f) {
        if (f != focus) {
            focus = f;
            bar->setActive(focus);
            layout(false);
        }
    }

    void GridView::layout(bool animate) {
        int count = adapter->count();
        int totalRows = count == 0 ? 0 : (count - 1) / cols + 1;
        // keep one row of context above/below while scrolling (selection in the middle row of three)
        const int before = firstRow;
        firstRow = scroll::firstVisible(sel / cols, firstRow, rows, totalRows, rows >= 3 ? 1 : 0);
        float maxPos = (float) std::max(0, totalRows - rows);
        if (!keepsGliding(count, before, animate)) {
            if (!animate || !g_smooth) {
                smooth.snap((float) firstRow);
            } else {
                smooth.pos = std::min(std::max(smooth.pos, 0.0f), maxPos);
            }
        }
        binder.invalidate();   // data, selection or focus changed: every shown cell binds again
        place();
        bar->setRange(totalRows, rows, firstRow);
        placeRing(animate && g_smooth);
    }

    void GridView::setRing(ui2::Ring *r, float w, float h) {
        ring = r;
        ringSize = {w, h};
        ringAt = {-1, -1};
        placeRing(false);
    }

    void GridView::placeRing(bool animate) {
        if (ring == nullptr) {
            return;
        }
        const bool on = focus && adapter->count() > 0;
        ui2::show(ring, on);
        const Vector2f at((float) (sel % cols) * (cellWidth + gapX), (float) (sel / cols) * pitchY);   // in the whole grid
        if (on && animate && ringAt.x >= 0) {
            ring->from(ringAt.x - at.x, ringAt.y - at.y);
        }
        ringAt = on ? at : Vector2f(-1, -1);
        ring->around(std::round(at.x), std::round(at.y - smooth.pos * pitchY), ringSize.x, ringSize.y);
    }

    // positions and binds the cells for the drawn position smooth.pos: a cell is bound whenever it is shown for an
    // item it was not bound to (scroll::SlotBinder) - also a cell that becomes visible frames after the row offset
    // changed (the top row while gliding up)
    void GridView::place() {
        int count = adapter->count();
        int base = (int) std::floor(smooth.pos);
        float frac = smooth.pos - (float) base;
        const int drawn = rows + peek;
        const float drawnExtent = extent + (float) peek * pitchY;
        for (int r = 0; r <= drawn; r++) {
            float y = ((float) r - frac) * pitchY;
            bool rowShown = scroll::slotShown(r, drawn, frac, pitchY, cellHeight, drawnExtent);
            for (int c = 0; c < cols; c++) {
                int i = r * cols + c;
                int index = (base + r) * cols + c;
                C2DObject *cell = cells[(size_t) i];
                ((Transformable *) cell)->setPosition(std::round((float) c * (cellWidth + gapX)), std::round(y));
                if (rowShown && index < count) {
                    cell->setVisibility(Visibility::Visible);
                    if (binder.needsBind(i, index)) {
                        adapter->bindCell(cell, index, focus && index == sel);
                    }
                } else {
                    cell->setVisibility(Visibility::Hidden);
                }
            }
        }
    }

    void GridView::onUpdate() {
        double now = clockNow();
        if (!smooth.settled((float) firstRow)) {
            smooth.step((float) firstRow, lastUpdate < 0 ? 1.0 / 60 : now - lastUpdate);
            place();
            placeRing(false);
            g_scrollingUntil = now + 0.05;   // keep drawing frames until settled
        }
        lastUpdate = now;
        RectangleShape::onUpdate();
    }

    void GridView::onDraw(Transform &transform, bool draw) {
        bool gliding = draw && isVisible() && !smooth.settled((float) firstRow);
        if (gliding) {
            // the peek rows glide with the others (the page's bottom fade hides where they end)
            pushClip(screenRect(transform * getTransform(), getSize().x, extent + (float) peek * pitchY, CLIP_MARGIN_X));
        }
        RectangleShape::onDraw(transform, draw);
        if (gliding) {
            popClip();
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ListView::ListView(const FloatRect &rect, float rowHeight, float spacing, Adapter *a)
            : RectangleShape(rect), adapter(a) {
        setFillColor(theme::none());
        visibleRows = std::max(1, (int) ((rect.height + spacing) / (rowHeight + spacing)));
        rowH = rowHeight;
        pitch = rowHeight + spacing;
        extent = (float) visibleRows * rowHeight + (float) (visibleRows - 1) * spacing;
        // below the rows
        plate = box(this, FloatRect(0, 0, rowWidth(rect.width), rowHeight), theme::none(), theme::corner());
        plate->setCornerPointCount(4);
        plateMark = ui2::slash(plate, ui2::ROW_SLASH_X, std::round((rowHeight - ui2::SLASH_H) / 2));
        plateMark->setFillColor(theme::none());
        bool framed = true;
        // one extra row: while gliding, a row enters as another leaves
        for (int i = 0; i <= visibleRows; i++) {
            C2DObject *row = adapter->createRow(rowWidth(rect.width), rowHeight);
            add(row);
            rows.push_back(row);
            auto *frame = dynamic_cast<RowFrame *>(row);
            framed = framed && frame != nullptr;
            if (frame != nullptr && plate != nullptr) {
                frame->carry();
            }
        }
        if (plate != nullptr && !framed) {   // rows with a focus of their own
            remove(plate);
            delete plate;
            plate = nullptr;
        }
        // the bar spans exactly the rows, not the leftover space below the last one
        bar = new ScrollBar(rect.width - ScrollBar::WIDTH, 0, extent);
        add(bar);
        binder.resize((int) rows.size());
        reload();
    }

    void ListView::reload() {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(sel, 0), count - 1);
        layout(false);
    }

    void ListView::setSelected(int index) {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(index, 0), count - 1);
        layout(false);
    }

    bool ListView::moveSelection(int delta) {
        int count = adapter->count();
        if (count == 0) {
            return false;
        }
        int target = std::min(std::max(sel + delta, 0), count - 1);
        if (target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    void ListView::setFocused(bool f) {
        if (f != focus) {
            focus = f;
            bar->setActive(focus);
            layout(false);
        }
    }

    void ListView::layout(bool animate) {
        int count = adapter->count();
        // keep one row of context above/below the selection while scrolling
        const int before = first;
        first = scroll::firstVisible(sel, first, visibleRows, count, visibleRows >= 5 ? 1 : 0);
        float maxPos = (float) std::max(0, count - visibleRows);
        const bool keeps = keepsGliding(count, before, animate) || (!animate && count == countSeen && sel == plateSel);
        if (!keeps || smooth.settled((float) first)) {
            if (!animate || !g_smooth) {
                smooth.snap((float) first);
            } else {
                smooth.pos = std::min(std::max(smooth.pos, 0.0f), maxPos);
            }
        }
        binder.invalidate();   // data, selection or focus changed: every shown row binds again
        place();
        bar->setRange(count, visibleRows, first);
        if (plate != nullptr) {
            const double now = clockNow();
            const bool was = plateOn.target() > 0, on = focus && count > 0;
            plateOn.go(on ? 1 : 0, now, ui2::FAST, g_smooth && lastUpdate >= 0);
            if (!was || !g_smooth || (!animate && sel != plateSel)) {
                plateAt.snap((float) sel);
            }
            plateSel = sel;
            stepPlate(now, 0);
        }
    }

    void ListView::stepPlate(double now, double dt) {
        const bool moves = !plateAt.settled((float) sel) || !plateOn.settled(now);
        plateAt.step((float) sel, dt, ui2::Follow::FOCUS);
        const float o = plateOn.value(now);
        plate->setPosition(0, std::round((plateAt.pos - smooth.pos) * pitch));
        plate->setFillColor(ui2::faded(theme::focus(), o));
        plateMark->setFillColor(ui2::faded(theme::accent(), o));
        plate->setVisibility(o > 0 ? Visibility::Visible : Visibility::Hidden);
        if (moves) {
            g_scrollingUntil = now + 0.05;
        }
    }

    void ListView::place() {
        int count = adapter->count();
        int base = (int) std::floor(smooth.pos);
        float frac = smooth.pos - (float) base;
        for (int i = 0; i <= visibleRows; i++) {
            int index = base + i;
            auto *row = rows[(size_t) i];
            float y = ((float) i - frac) * pitch;
            ((Transformable *) row)->setPosition(0, std::round(y));
            bool shown = scroll::slotShown(i, visibleRows, frac, pitch, rowH, extent);
            if (shown && index < count) {
                row->setVisibility(Visibility::Visible);
                if (binder.needsBind(i, index)) {   // shown for another item than it was bound to (scroll::SlotBinder)
                    adapter->bindRow(row, index, index == sel, focus && index == sel);
                }
            } else {
                row->setVisibility(Visibility::Hidden);
            }
        }
    }

    void ListView::onUpdate() {
        double now = clockNow();
        if (!smooth.settled((float) first)) {
            smooth.step((float) first, lastUpdate < 0 ? 1.0 / 60 : now - lastUpdate);
            place();
            g_scrollingUntil = now + 0.05;
        }
        if (plate != nullptr && (plate->isVisible() || !plateOn.settled(now))) {
            stepPlate(now, lastUpdate < 0 ? 0 : now - lastUpdate);
        }
        lastUpdate = now;
        RectangleShape::onUpdate();
    }

    void ListView::onDraw(Transform &transform, bool draw) {
        bool gliding = draw && isVisible() && !smooth.settled((float) first);
        if (gliding) {
            pushClip(screenRect(transform * getTransform(), getSize().x, extent, CLIP_MARGIN_X));
        }
        RectangleShape::onDraw(transform, draw);
        if (gliding) {
            popClip();
        }
    }
}
