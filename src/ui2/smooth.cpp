#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

#include "smooth.h"
#include "../ui/theme.h"

using namespace c2d;

namespace ui2 {

    namespace {
        // never given back: the renderer is gone before statics are
        std::map<std::string, C2DTexture *> &masks() {
            static auto *all = new std::map<std::string, C2DTexture *>();
            return *all;
        }

        std::set<const Texture *> &inks() {   // drawn one texel a pixel: always at a whole pixel
            static auto *all = new std::set<const Texture *>();
            return *all;
        }

        C2DTexture *upload(int w, int h, const std::vector<uint8_t> &c) {
            auto *t = new C2DTexture(Vector2f((float) w, (float) h), Texture::Format::RGBA8);
            void *pixels = nullptr;
            int pitch = 0;
            if (!t->available || t->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr || pitch < w * 4) {
                delete t;
                return nullptr;
            }
            for (int y = 0; y < h; y++) {
                uint8_t *row = (uint8_t *) pixels + (size_t) y * (size_t) pitch;
                for (int x = 0; x < w; x++) {
                    row[4 * x] = row[4 * x + 1] = row[4 * x + 2] = 255;
                    row[4 * x + 3] = c[(size_t) y * (size_t) w + (size_t) x];
                }
            }
            t->unlock();
            free(t->pixels);   // never locked again (as images/image_loader.cpp)
            t->pixels = nullptr;
            glBindTexture(GL_TEXTURE_2D, t->texID);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            return t;
        }

        C2DTexture *mask(const std::string &key, int w, int h, const std::function<void(raster::Canvas &)> &paint) {
            const auto known = masks().find(key);
            if (known != masks().end()) {
                return known->second;
            }
            raster::Canvas canvas(w, h);
            paint(canvas);
            C2DTexture *t = upload(w, h, canvas.coverage());
            if (t != nullptr) {
                masks()[key] = t;   // without memory for it: asked again next time
            }
            return t;
        }

        // A lit theme's focus (ui/looks.h) is not one colour: a row and a button are lit from their left, the ring and
        // other lines in the accent go over to its light at the lower right. Told by the colour they are asked in.
        struct Lit {
            bool is = false, across = false;
            Color from, to;
        };

        bool same(const Color &a, const Color &b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

        Lit litOf(const Color &c, bool outline) {
            Lit l;
            const palette::Look &look = theme::look();
            if (!look.lit()) {
                return l;
            }
            if (outline) {
                l = {same(c, theme::accent()), true, theme::accent(), theme::color(theme::accentPreset().glow)};
            } else if (same(c, theme::focus())) {
                l = {true, false, theme::color(look.focusLit), theme::focus()};
            } else if (same(c, theme::plate())) {
                l = {true, false, theme::color(look.plateLit), theme::plate()};
            }
            return l;
        }

        Color between(const Color &a, const Color &b, float t, uint8_t alpha) {
            auto at = [t](uint8_t x, uint8_t y) { return (uint8_t) std::lround((float) x + ((float) y - (float) x) * t); };
            return {at(a.r, b.r), at(a.g, b.g), at(a.b, b.b), alpha};
        }

        float quarter(float v) { return std::round(v * 4) / 4; }
    }

    Ink::Ink(const std::string &key, int w, int h, const std::function<void(raster::Canvas &)> &paint, Color color)
            : RectangleShape(FloatRect(0, 0, (float) w, (float) h)) {
        C2DTexture *t = mask("ink " + key, w, h, paint);
        if (t == nullptr) {
            setFillColor(theme::none());
            setVisibility(Visibility::Hidden);
            return;
        }
        inks().insert(t);
        setTexture(t, true);
        setFillColor(color);
    }

    bool Ink::known(const std::string &key) { return masks().count("ink " + key) > 0; }

    namespace smooth {

        namespace {
            const int MOST = 64;   // corners of a shape looked at

            // the last filled box: its outline follows at once and lies over the fill's soft corners
            raster::Rounded filled;

            VertexArray &scratch() {
                static auto *v = new VertexArray(Triangles);
                return *v;
            }

            bool drawBox(raster::Rounded b, float width, bool overFill, const Color &colour, const Sink &sink) {
                const float x1 = std::round(b.x + b.w), y1 = std::round(b.y + b.h);
                b.x = std::round(b.x), b.y = std::round(b.y), b.w = x1 - b.x, b.h = y1 - b.y;
                if (b.w < 1 || b.h < 1) {
                    return true;   // nothing to see
                }
                b.radius = quarter(std::min(b.radius, std::min(b.w, b.h) / 2));
                width = width > 0 ? std::max(1.0f, quarter(width)) + (overFill ? 0.75f : 0) : 0;
                const int side = raster::maskSide(b.radius, width);
                if (side > 512) {
                    return false;
                }
                const std::string key = "box " + std::to_string((int) (b.radius * 4)) + " " + std::to_string((int) (width * 4));
                C2DTexture *t = mask(key, side, side, [&](raster::Canvas &c) {
                    if (width > 0) {
                        c.hollow(0, 0, (float) side, (float) side, b.radius, width);
                    } else {
                        c.box(0, 0, (float) side, (float) side, b.radius);
                    }
                });
                if (t == nullptr) {
                    return false;
                }
                raster::Patch p[9];
                const int n = raster::patches(b, width, p);
                VertexArray &v = scratch();
                std::vector<Vertex> &out = *v.getVertices();
                out.resize((size_t) n * 6);
                const float s = 1 / (float) side;
                const Lit lit = litOf(colour, width > 0);
                auto tone = [&](float x, float y) {
                    if (!lit.is) {
                        return colour;
                    }
                    const float along = (x - b.x) / b.w, down = (y - b.y) / b.h;
                    return between(lit.from, lit.to, lit.across ? (along + down) / 2 : along, colour.a);
                };
                for (int i = 0; i < n; i++) {
                    const Vertex a(Vector2f(p[i].x0, p[i].y0), tone(p[i].x0, p[i].y0), Vector2f(p[i].u0 * s, p[i].v0 * s)),
                            c(Vector2f(p[i].x1, p[i].y0), tone(p[i].x1, p[i].y0), Vector2f(p[i].u1 * s, p[i].v0 * s)),
                            d(Vector2f(p[i].x1, p[i].y1), tone(p[i].x1, p[i].y1), Vector2f(p[i].u1 * s, p[i].v1 * s)),
                            e(Vector2f(p[i].x0, p[i].y1), tone(p[i].x0, p[i].y1), Vector2f(p[i].u0 * s, p[i].v1 * s));
                    Vertex *o = &out[(size_t) i * 6];
                    o[0] = a, o[1] = c, o[2] = d, o[3] = a, o[4] = d, o[5] = e;
                }
                v.update();
                sink(&v, Transform::Identity, t);
                return true;
            }
        }

        bool draw(VertexArray &shape, const Transform &transform, Texture *texture, const Sink &sink) {
            const raster::Rounded before = filled;
            filled.is = false;
            const int count = (int) shape.getVertexCount();
            const PrimitiveType type = shape.getPrimitiveType();
            if ((type != TriangleFan && type != TriangleStrip) || count < 5) {
                return false;
            }
            const float *m = transform.getMatrix();
            const bool upright = m[1] == 0 && m[4] == 0 && m[0] > 0 && m[5] > 0;
            if (texture != nullptr) {
                if (type != TriangleFan || !upright || inks().count(texture) == 0) {
                    return false;
                }
                // an icon between two pixels would be blurred: at the nearest whole one
                const Vector2f at = transform.transformPoint(shape[1].position);
                Transform moved = transform;
                const float dx = std::round(at.x) - at.x, dy = std::round(at.y) - at.y;
                if (dx == 0 && dy == 0) {
                    return false;
                }
                Transform shift;
                shift.translate(dx, dy);
                moved = shift * moved;
                sink(&shape, moved, texture);
                return true;
            }
            raster::Point p[MOST], o[MOST];
            if (type == TriangleFan) {   // the middle, the corners, the first corner again
                const int n = count - 2;
                if (n > MOST || n < 3) {
                    return false;
                }
                for (int i = 0; i < n; i++) {
                    const Vector2f q = transform.transformPoint(shape[(size_t) i + 1].position);
                    p[i] = {q.x, q.y};
                }
                const Color colour = shape[0].color;
                if (upright && n >= 8) {
                    const raster::Rounded b = raster::rounded(p, n);
                    if (b.is) {
                        filled = b;
                        return drawBox(b, 0, false, colour, sink);
                    }
                }
                if (n > 8 || (n == 4 && upright && p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x)) {
                    return false;
                }
                static std::vector<raster::Soft> soft;
                raster::soften(p, n, soft);
                if (soft.empty()) {
                    return false;
                }
                VertexArray &v = scratch();
                std::vector<Vertex> &out = *v.getVertices();
                out.resize(soft.size());
                Color clear = colour;
                clear.a = 0;
                for (size_t i = 0; i < soft.size(); i++) {
                    out[i] = Vertex(Vector2f(soft[i].x, soft[i].y), soft[i].inside ? colour : clear);
                }
                v.update();
                sink(&v, Transform::Identity, nullptr);
                return true;
            }
            // an outline: inner and outer corner in turn, the first pair again
            const int n = count / 2 - 1;
            if (!upright || count % 2 != 0 || n > MOST || n < 8) {
                return false;
            }
            for (int i = 0; i < n; i++) {
                const Vector2f q = transform.transformPoint(shape[(size_t) i * 2].position), r = transform.transformPoint(shape[(size_t) i * 2 + 1].position);
                p[i] = {q.x, q.y};
                o[i] = {r.x, r.y};
            }
            const raster::Rounded in = raster::rounded(p, n);
            if (!in.is) {
                return false;
            }
            float right = o[0].x;
            for (int i = 1; i < n; i++) {
                right = std::max(right, o[i].x);
            }
            const float width = quarter(right - (in.x + in.w));
            if (width < 0.5f) {
                return false;
            }
            const raster::Rounded b = {in.x - width, in.y - width, in.w + 2 * width, in.h + 2 * width, in.radius + width, true};
            const bool over = before.is && std::fabs(before.x - in.x) + std::fabs(before.y - in.y) + std::fabs(before.w - in.w)
                                           + std::fabs(before.h - in.h) < 0.05f;
            return drawBox(b, width, over, shape[0].color, sink);
        }

        void halo(const FloatRect &box, float radius, float reach, const Color &colour, const Transform &transform, const Sink &sink) {
            if (colour.a == 0 || reach < 2 || box.width < 1 || box.height < 1) {
                return;
            }
            const int r = (int) std::lround(radius), far = (int) std::lround(reach), corner = r + far, side = 2 * corner + 2;
            const std::string key = "halo " + std::to_string(r) + " " + std::to_string(far);
            C2DTexture *t = nullptr;
            const auto known = masks().find(key);
            if (known != masks().end()) {
                t = known->second;
            } else {
                std::vector<uint8_t> c((size_t) side * (size_t) side);
                for (int y = 0; y < side; y++) {
                    for (int x = 0; x < side; x++) {        // how far outside the box; nothing inside it
                        const float middle = (float) side / 2, half = middle - (float) far - radius;
                        const float dx = std::max(0.0f, std::fabs((float) x + 0.5f - middle) - half), dy = std::max(0.0f, std::fabs((float) y + 0.5f - middle) - half);
                        const float d = std::hypot(dx, dy) - radius;
                        const float u = std::max(0.0f, 1 - d / reach);
                        c[(size_t) y * (size_t) side + (size_t) x] = d <= 0 ? 0 : (uint8_t) std::lround(255 * u * u * std::min(1.0f, d));
                    }
                }
                t = upload(side, side, c);
                if (t == nullptr) {
                    return;
                }
                masks()[key] = t;
            }
            const float x[4] = {box.left - (float) far, box.left + (float) r, box.left + box.width - (float) r, box.left + box.width + (float) far};
            const float y[4] = {box.top - (float) far, box.top + (float) r, box.top + box.height - (float) r, box.top + box.height + (float) far};
            const float s = 1 / (float) side, u[4] = {0, (float) corner * s, (float) (corner + 2) * s, 1};
            VertexArray &v = scratch();
            std::vector<Vertex> &out = *v.getVertices();
            out.clear();
            for (int j = 0; j < 3; j++) {
                for (int i = 0; i < 3; i++) {
                    if (i == 1 && j == 1) {
                        continue;
                    }
                    const Vertex a({x[i], y[j]}, colour, {u[i], u[j]}), b({x[i + 1], y[j]}, colour, {u[i + 1], u[j]}),
                            c({x[i + 1], y[j + 1]}, colour, {u[i + 1], u[j + 1]}), d({x[i], y[j + 1]}, colour, {u[i], u[j + 1]});
                    for (const Vertex *q: {&a, &b, &c, &a, &c, &d}) {
                        out.push_back(*q);
                    }
                }
            }
            v.update();
            sink(&v, transform, t);
        }

        void shift(VertexArray &shape, const Transform &transform, Texture *texture, const Layer &layer, const Sink &sink) {
            const size_t n = shape.getVertexCount();
            if (n == 0 || layer.alpha <= 0) {
                return;
            }
            static std::vector<VertexArray *> copies;       // one for each kind: triangles, a fan, a strip
            VertexArray *v = nullptr;
            for (VertexArray *c: copies) {
                v = c->getPrimitiveType() == shape.getPrimitiveType() ? c : v;
            }
            if (v == nullptr) {
                v = new VertexArray(shape.getPrimitiveType());
                copies.push_back(v);
            }
            std::vector<Vertex> &out = *v->getVertices();
            out.assign(shape.getVertices()->begin(), shape.getVertices()->end());
            if (layer.alpha < 1) {
                for (Vertex &x: out) {
                    x.color.a = (uint8_t) ((float) x.color.a * layer.alpha);
                }
            }
            v->update();
            Transform moved;
            if (layer.dx != 0 || layer.dy != 0) {
                Vector2f a = transform.transformPoint(out[0].position), b = a;
                for (const Vertex &x: out) {
                    const Vector2f p = transform.transformPoint(x.position);
                    a = {std::min(a.x, p.x), std::min(a.y, p.y)};
                    b = {std::max(b.x, p.x), std::max(b.y, p.y)};
                }
                if (b.x - a.x < theme::SCREEN_W - 1 || b.y - a.y < theme::SCREEN_H - 1) {
                    moved.translate(layer.dx, layer.dy);
                }
            }
            sink(v, moved * transform, texture);
        }
    }
}
