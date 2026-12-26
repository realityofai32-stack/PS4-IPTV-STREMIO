#include <algorithm>
#include <cmath>

#include "geometry.h"
#include "glass.h"
#include "parts.h"
#include "shapes.h"
#include "smooth.h"
#include "../i18n/i18n.h"
#include "../player/playback.h"
#include "../ui/brand_art.h"
#include "../ui/widgets.h"

using namespace c2d;

namespace ui2 {

    namespace G = glass;

    float glassLevel(double held, double wanted) {
        return wanted <= 0 || held < 0 ? G::LOW : (float) std::max((double) G::LOW, std::min(1.0, held / wanted));
    }

    namespace {
        // the monogram as one mask, `more` px larger on every side
        Ink *monogram(const std::string &key, float more, const Color &colour) {
            const float s = G::MARK_W / brandart::GRID_W;
            return new Ink(key, (int) G::MARK_W + 2 * G::EDGE, (int) G::MARK_H + 2 * G::EDGE, [s, more](raster::Canvas &c) {
                for (const auto &piece: brandart::monogram()) {
                    std::vector<raster::Point> p;
                    for (const brandart::Point &q: piece) {
                        p.push_back({q.x * s + G::EDGE, q.y * s + G::EDGE});
                    }
                    c.fill(p, 0.6f + more);     // a little over: pieces that touch leave no seam
                }
            }, colour);
        }
    }

    // the mask's part below a moving surface
    class Liquid : public Transformable {
    public:
        explicit Liquid(Texture *mask) : texture(mask), array(Triangles, COLUMNS * 6) {}

        void set(float level, double now) {
            const float w = G::MARK_W + 2 * G::EDGE, h = G::MARK_H + 2 * G::EDGE;
            const float surface = G::EDGE + G::MARK_H * (1 - level);
            const float swing = G::WAVE * std::min(1.0f, 4 * std::min(level, 1 - level));      // full or empty: it lies still
            const auto top = [&](float x) {
                return std::max(0.0f, surface + swing * (float) (std::sin(x * 0.045 + now * 2.1) * 0.65 + std::sin(x * 0.021 - now * 1.3) * 0.35));
            };
            const Color below = theme::accent(), above = theme::accentPreset().glow.a ? Color(theme::accentPreset().glow.r, theme::accentPreset().glow.g, theme::accentPreset().glow.b, 254) : below;
            std::vector<Vertex> &v = *array.getVertices();
            for (int i = 0; i < COLUMNS; i++) {
                const float x0 = w * (float) i / COLUMNS, x1 = w * (float) (i + 1) / COLUMNS, y0 = top(x0), y1 = top(x1);
                const Vertex a({x0, y0}, above, {x0 / w, y0 / h}), b({x1, y1}, above, {x1 / w, y1 / h}),
                        c({x1, h}, below, {x1 / w, 1}), d({x0, h}, below, {x0 / w, 1});
                Vertex *o = &v[(size_t) i * 6];
                o[0] = a, o[1] = b, o[2] = c, o[3] = a, o[4] = c, o[5] = d;
            }
            array.update();
        }

    protected:
        void onDraw(Transform &transform, bool draw) override {
            if (draw && texture != nullptr) {
                Transform combined = transform * getTransform();
                c2d_renderer->draw(&array, combined, texture);
            }
            C2DObject::onDraw(transform, draw);
        }

    private:
        static constexpr int COLUMNS = 56;
        Texture *texture;
        VertexArray array;
    };

    Glass::Glass(C2DObject *parent) : Appear(FloatRect(G::X, G::Y, G::W, G::H), 0, 0) {
        setFillColor(theme::none());
        const float x = std::round((G::W - G::MARK_W) / 2) - G::EDGE;
        // a dark rim, then the empty glass: seen over a bright picture and a dark one
        Ink *rim = monogram("glass rim", 3, theme::withAlpha(theme::background(), 150));
        Ink *empty = monogram("glass", 0, theme::withAlpha(theme::textStrong(), 64));
        for (Ink *i: {rim, empty}) {
            i->setPosition(x, 0);
            add(i);
        }
        liquid = new Liquid(empty->getTexture());
        liquid->setPosition(x, 0);
        add(liquid);
        plate = ui::box(this, FloatRect(0, G::TEXT_Y, 1, G::TEXT_H), theme::withAlpha(theme::background(), 170), theme::corner());
        line = ui::label(this, "", theme::LABEL, 0, G::TEXT_Y + ui::Label::centerOffset(theme::LABEL, G::TEXT_H), ui::Weight::SemiBold, theme::textStrong());
        line->setAlign(ui::Align::Center, G::W);
        line->setMaxWidth(G::W - 2 * G::TEXT_PAD);
        parent->add(this);
        show(this, false);
    }

    void Glass::set(double held, double wanted, const std::string &text) {
        target = glassLevel(held, wanted);
        if (text != line->getText()) {
            line->setText(text);
            const float w = std::round(std::min(line->width(), G::W - 2 * G::TEXT_PAD) + 2 * G::TEXT_PAD);
            plate->setSize(w, G::TEXT_H);
            plate->setPosition(std::round((G::W - w) / 2), G::TEXT_Y);
        }
        show(plate, !text.empty());
    }

    bool Glass::tick(double now) {
        if (!isVisible()) {
            last = -1;
            return false;
        }
        const double dt = last < 0 ? 0 : std::min(0.1, now - last);
        level = last < 0 ? G::LOW : level + (target - level) * (float) (1 - std::exp(-dt * 5));
        last = now;
        liquid->set(level, now);
        ui::keepMoving();
        return true;
    }

    void fillGlass(Glass *glass, const Playback &pb, double waited, double quiet, const std::string &instead) {
        const auto &b = pb.buffering();
        const auto &cache = pb.info().cache;
        std::string text = instead;
        const auto one = [](double bits) {
            const long tenths = std::lround(bits / 1e5);
            return tenths >= 200 ? std::to_string((tenths + 5) / 10) : std::to_string(tenths / 10) + i18n::tr("format.decimal_point") + std::to_string(tenths % 10);
        };
        if (text.empty() && waited >= G::SAYS_AFTER) {
            if (quiet >= G::NOTHING_AFTER && cache.inputRate <= 0) {
                text = i18n::tr("ui2.wait.nothing");
            } else if (b.inputBits() > 0 && b.mediaBits() > 0 && b.ratio() < 1) {
                text = i18n::tr("ui2.wait.rate", {one(b.inputBits()), one(b.mediaBits())});
            }
        }
        glass->set(cache.known ? cache.cacheDuration : -1, b.wait(), text);
    }
}
