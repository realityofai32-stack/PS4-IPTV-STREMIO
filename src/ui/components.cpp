#include <algorithm>
#include <cstring>
#include <type_traits>
#include <cmath>

#include "components.h"
#include "icon_shapes.h"
#include "splash.h"
#include "../ui2/ground.h"
#include "../ui2/living.h"
#include "../ui2/shapes.h"

using namespace c2d;

namespace ui {

    ////////////////////////////////////////////////////////////////////////////////////////////////

    BrandMark::BrandMark(float h) : RectangleShape(FloatRect(0, 0, std::round(h * ASPECT), h)) {
        setFillColor(theme::none());
        auto *shape = new MeshShape();
        brandart::Mesh mesh;
        // soft edges a little under a pixel wide: crisp at header size, no stair-steps on the slanted strokes
        brandart::addMonogram(mesh, 0, 0, h, brandart::colorsOf(theme::accentPreset()), 0.9f);
        shape->set(mesh);
        add(shape);
    }

    ProgressBar::ProgressBar(const FloatRect &rect, bool onImage) : RectangleShape(rect) {
        float r = rect.height / 2;
        setCornersRadius(r);
        setCornerPointCount(6);
        setFillColor(onImage ? theme::progressTrackOnImage() : theme::progressTrack());
        fill = new RectangleShape(FloatRect(0, 0, rect.height, rect.height));
        fill->setCornersRadius(r);
        fill->setCornerPointCount(6);
        fill->setFillColor(theme::accent());
        add(fill);
        setFraction(0);
    }

    void ProgressBar::setFraction(float f) {
        float w = getSize().x;
        float h = getSize().y;
        fill->setVisibility(f > 0.0005f ? Visibility::Visible : Visibility::Hidden);
        fill->setSize(std::max(h, std::round(w * std::min(1.0f, std::max(0.0f, f)))), h);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    RectangleShape *fade(C2DObject *parent, const FloatRect &rect, const Color &color, Edge solid) {
        auto *box = new RectangleShape(rect);
        box->setFillColor(theme::none());
        for (int i = 0; i < 4; i++) {
            box->add(new GradientRectangle(FloatRect(0, 0, 1, 1)));
        }
        refade(box, rect, color, solid);
        if (parent) {
            parent->add(box);
        }
        return box;
    }

    void refade(RectangleShape *box, const FloatRect &rect, const Color &color, Edge solid) {
        box->setPosition(rect.left, rect.top);
        box->setSize(rect.width, rect.height);
        // smoothstep at 0, 1/4, 1/2, 3/4, 1 (u = 0 at the transparent edge, 1 at the solid edge)
        const float steps[5] = {0.0f, 0.15625f, 0.5f, 0.84375f, 1.0f};
        const bool vertical = solid == Edge::Top || solid == Edge::Bottom;
        const float len = vertical ? rect.height : rect.width;
        int i = 0;
        for (C2DObject *child: box->getChilds()) {
            auto *g = dynamic_cast<GradientRectangle *>(child);
            if (!g || i >= 4) {
                continue;
            }
            // segment i runs from the transparent side towards the solid side
            float a0 = steps[i];
            float a1 = steps[i + 1];
            float from = len * (float) i / 4;
            float to = len * (float) (i + 1) / 4;
            bool reversed = solid == Edge::Top || solid == Edge::Left;   // solid side at the origin
            float start = reversed ? len - to : from;
            float size = to - from;
            FloatRect r = vertical ? FloatRect(0, start, rect.width, size) : FloatRect(start, 0, size, rect.height);
            g->setPosition(r.left, r.top);
            g->setSize(r.width, r.height);
            Color c0 = theme::withAlpha(color, (uint8_t) std::lround((float) color.a * (reversed ? a1 : a0)));
            Color c1 = theme::withAlpha(color, (uint8_t) std::lround((float) color.a * (reversed ? a0 : a1)));
            // libcross2d decides blending from vertex0 only. An opaque first
            // endpoint must not disable blending for the translucent remainder.
            if (c0.a == 255 && c1.a < 255) c0.a = 254;
            g->setColor(c0, c1, vertical ? GradientRectangle::Down : GradientRectangle::Right);
            i++;
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    namespace {
        // a picture of w x h whose pixels `fill` writes
        template<class F> std::shared_ptr<Texture> pictureOf(int w, int h, F fill) {
            auto *t = new C2DTexture(Vector2f((float) w, (float) h), Texture::Format::RGBA8);
            void *pixels = nullptr;
            int pitch = 0;
            if (!t->available || t->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr || pitch < w * 4) {
                delete t;
                return nullptr;
            }
            fill((uint8_t *) pixels, pitch);
            t->unlock();
            free(t->pixels);   // never locked again (as images/image_loader.cpp)
            t->pixels = nullptr;
            glBindTexture(GL_TEXTURE_2D, t->texID);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            return std::shared_ptr<Texture>(t);
        }
    }

    std::shared_ptr<Texture> groundPicture(const palette::Look &look, int w, int h) {
        return pictureOf(w, h, [&](uint8_t *pixels, int pitch) { ui2::ground::paint(look, w, h, pixels, pitch); });
    }

    std::shared_ptr<Texture> groundPicture(const std::vector<uint8_t> &rgba, int w, int h) {
        return pictureOf(w, h, [&](uint8_t *pixels, int pitch) {
            for (int y = 0; y < h; y++) {
                std::memcpy(pixels + (size_t) y * (size_t) pitch, &rgba[(size_t) y * (size_t) w * 4], (size_t) w * 4);
            }
        });
    }

    Ground::Ground(const FloatRect &rect) : RectangleShape(rect) {
        setFillColor(theme::look().lit() ? theme::none() : theme::background());
    }

    Ground::Ground(const FloatRect &rect, Edge solid) : RectangleShape(rect), eased(true), edge(solid) { setFillColor(theme::none()); }

    void Ground::drawIn(Transform &transform, float w, float h, float opacity, const Edge *solid) {
        if (w <= 0 || h <= 0 || opacity <= 0) {
            return;
        }
        const ui2::Living::Now ground = ui2::Living::get().now();
        if (ground.second != nullptr && ground.part > 0) {
            // two pictures as one: what lies below shows through both exactly as through one, and where the second has
            // become the first nothing jumps
            drawPart(transform, w, h, opacity, solid, ground.first, [&](float a) { return a >= 1 ? 1 : a * (1 - ground.part) / (1 - a * ground.part); });
            drawPart(transform, w, h, opacity, solid, ground.second, [&](float a) { return a * ground.part; });
        } else {
            drawPart(transform, w, h, opacity, solid, ground.first, [](float a) { return a; });
        }
    }

    void Ground::drawPart(Transform &transform, float w, float h, float opacity, const Edge *solid, Texture *t, const std::function<float(float)> &share) {
        static auto *v = new VertexArray(Triangles);
        // smoothstep at 0, 1/4, 1/2, 3/4, 1, as fade()
        const float steps[5] = {0.0f, 0.15625f, 0.5f, 0.84375f, 1.0f};
        const int parts = solid == nullptr ? 1 : 4;
        const bool vertical = solid == nullptr || *solid == Edge::Top || *solid == Edge::Bottom;
        const bool reversed = solid != nullptr && (*solid == Edge::Top || *solid == Edge::Left);
        std::vector<Vertex> &out = *v->getVertices();
        out.resize((size_t) parts * 6);
        const Color c = t != nullptr ? theme::untinted() : theme::background();
        for (int i = 0; i < parts; i++) {
            const float a = (float) i / (float) parts, b = (float) (i + 1) / (float) parts;
            const float oa = solid == nullptr ? 1 : steps[reversed ? 4 - i : i], ob = solid == nullptr ? 1 : steps[reversed ? 3 - i : i + 1];
            Color ca = c, cb = c;
            ca.a = (uint8_t) std::lround(255 * share(opacity * oa));
            cb.a = (uint8_t) std::lround(255 * share(opacity * ob));
            if (ca.a == 255 && cb.a < 255) {
                ca.a = 254;     // libcross2d decides on blending by the first corner
            }
            auto corner = [&](float x, float y, const Color &colour) {
                const Vector2f at = transform.transformPoint({x, y});
                return Vertex(Vector2f(x, y), colour, Vector2f(at.x / theme::SCREEN_W, at.y / theme::SCREEN_H));
            };
            const Vertex p = vertical ? corner(0, h * a, ca) : corner(w * a, 0, ca), q = vertical ? corner(w, h * a, ca) : corner(w * a, h, ca),
                    r = vertical ? corner(w, h * b, cb) : corner(w * b, h, cb), s = vertical ? corner(0, h * b, cb) : corner(w * b, 0, cb);
            Vertex *o = &out[(size_t) i * 6];
            o[0] = p, o[1] = q, o[2] = r, o[3] = p, o[4] = r, o[5] = s;
        }
        v->update();
        c2d_renderer->draw(v, transform, t);
    }

    void Ground::onDraw(Transform &transform, bool draw) {
        if (draw && theme::look().lit()) {
            Transform combined = transform * getTransform();
            drawIn(combined, getSize().x, getSize().y, opacity, eased ? &edge : nullptr);
        }
        RectangleShape::onDraw(transform, draw);
    }

    RectangleShape *groundFade(C2DObject *parent, const FloatRect &rect, Edge solid, float opacity) {
        if (!theme::look().lit()) {
            return fade(parent, rect, theme::withAlpha(theme::background(), (uint8_t) std::lround(255 * opacity)), solid);
        }
        auto *g = new Ground(rect, solid);
        g->setOpacity(opacity);
        parent->add(g);
        return g;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    RowFrame::RowFrame(float w, float h) : RectangleShape(FloatRect(0, 0, w, h)) {
        setCornersRadius(theme::corner());
        setCornerPointCount(4);
        mark = ui2::slash(this, ui2::ROW_SLASH_X, std::round((h - ui2::SLASH_H) / 2));
        setState(false);
    }

    void RowFrame::setState(bool focused) {
        setFillColor(focused && !carried ? theme::focus() : theme::none());
        mark->setVisibility(focused && !carried ? Visibility::Visible : Visibility::Hidden);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    EmptyState::EmptyState(const FloatRect &rect, bool leftAligned) : RectangleShape(rect), left(leftAligned) {
        setFillColor(theme::none());
        const float pad = left ? 0 : 40;
        title = new Label("", theme::HEADING, Weight::SemiBold, theme::textPrimary());
        title->setMaxWidth(rect.width - pad);
        add(title);
        message = new Label("", theme::BODY, Weight::Regular, theme::textSecondary());
        message->setMaxWidth(std::min(rect.width - pad, 1100.0f));
        message->setMaxLines(4);
        add(message);
        action = new Label("", theme::LABEL, Weight::SemiBold, theme::accentText());
        action->setMaxWidth(rect.width - pad);
        add(action);
        if (!left) {
            title->setAlign(Align::Center, rect.width);
            message->setAlign(Align::Center, rect.width);
            action->setAlign(Align::Center, rect.width);
        }
        setVisibility(Visibility::Hidden);
    }

    void EmptyState::setIcon(Pict kind) {
        if (icon != nullptr) {
            remove(icon);
            delete icon;
        }
        icon = new Pictogram(kind, 56, theme::textMuted());
        add(icon);
        for (Label *l: {title, message, action}) {
            l->setAlign(Align::Left, 0);
        }
        title->setColor(theme::textStrong());
        message->setMaxWidth(std::min(getSize().x, 980.0f));
    }

    void EmptyState::set(const std::string &t, const std::string &m, const std::string &a) {
        if (t.empty()) {
            setVisibility(Visibility::Hidden);
            return;
        }
        title->setText(t);
        message->setText(m);
        action->setText(a);
        float h = title->height() + (m.empty() ? 0 : 16 + message->height()) + (a.empty() ? 0 : 24 + action->height());
        float y = left ? 0 : std::round(std::max(0.0f, (getSize().y - h) / 2));
        if (icon != nullptr) {
            y = 84;
        }
        title->setPosition(0, y);
        y += title->height() + 16;
        message->setPosition(0, y);
        y += m.empty() ? 0 : message->height() + 24;
        action->setPosition(0, y);
        setVisibility(Visibility::Visible);
    }
}
