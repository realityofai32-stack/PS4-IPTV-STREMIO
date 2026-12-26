#include <algorithm>
#include <cmath>

#include "splash.h"
#include "theme.h"
#include "../ui2/geometry.h"
#include "../ui2/motion.h"

using namespace c2d;

namespace ui {

    MeshShape::MeshShape() : array(Triangles) {
    }

    void MeshShape::set(const brandart::Mesh &mesh, float opacity) {
        array.resize(mesh.size());
        std::vector<Vertex> &v = *array.getVertices();
        bool translucent = false;
        for (size_t i = 0; i < mesh.size(); i++) {
            const brandart::Vertex &m = mesh[i];
            auto a = (uint8_t) std::lround(std::max(0.0f, std::min(1.0f, opacity)) * m.c.a);
            translucent |= a < 255;
            v[i] = Vertex({m.x, m.y}, Color(m.c.r, m.c.g, m.c.b, a), {0, 0});
        }
        // libcross2d's GL path turns blending on for a whole array only when its FIRST vertex is translucent
        // (gl_renderer.cpp): one unit less on that vertex keeps every soft edge and glow blended
        if (translucent && !v.empty() && v[0].color.a == 255) {
            v[0].color.a = 254;
        }
        array.update();
    }

    void MeshShape::onDraw(Transform &transform, bool draw) {
        if (draw && array.getVertexCount() > 0) {
            Transform combined = transform * getTransform();
            c2d_renderer->draw(&array, combined, nullptr);
        }
        C2DObject::onDraw(transform, draw);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Splash::Splash(const palette::Accent &accent) : colors(brandart::colorsOf(accent)) {
        brandart::splash::background(background, colors);
        brandart::splash::logo(logo, colors);
        // drawing order of brandart::splash::frame: page, light, monogram, dots
        backgroundShape = new MeshShape();
        wavesShape = new MeshShape();
        logoShape = new MeshShape();
        dotsShape = new MeshShape();
        add(backgroundShape);
        add(wavesShape);
        add(logoShape);
        add(dotsShape);
    }

    void Splash::tick(double now) {
        if (gone) {
            return;
        }
        if (start < 0) {
            start = now;
        }
        float opacity = 1.0f;
        if (fadeFrom >= 0) {
            double u = fadeLength > 0 ? (now - fadeFrom) / fadeLength : 1.0;
            if (u >= 1.0) {
                gone = true;
                setVisibility(Visibility::Hidden);
                return;
            }
            u = std::max(0.0, u);
            opacity = (float) (1.0 - u * u * (3.0 - 2.0 * u));   // smoothstep
        }
        if (opacity != stillOpacity) {
            backgroundShape->set(background, opacity);
            logoShape->set(logo, opacity);
            stillOpacity = opacity;
        }
        const double t = now - start;
        if (plain) {
            tickPlain(t, opacity);
            return;
        }
        brandart::Mesh m;
        brandart::splash::waves(m, colors, t);
        wavesShape->set(m, opacity);
        m.clear();
        brandart::splash::dots(m, colors, t);
        dotsShape->set(m, opacity);
    }

    void Splash::setPlain() {
        const Color c = theme::background(), a = theme::accent();
        plain = true;
        ink = {a.r, a.g, a.b, 255};
        background.clear();
        brandart::addRect(background, 0, 0, theme::SCREEN_W, theme::SCREEN_H, {c.r, c.g, c.b, 255}, {c.r, c.g, c.b, 255});
        stillOpacity = -1;
    }

    void Splash::tickPlain(double t, float opacity) {
        namespace B = ui2::boot;
        namespace S = brandart::splash;
        const float u = ui2::ease((float) (t / B::MOVE));
        const float full = B::LOGO_W / (S::LOGO_H * brandart::ASPECT), k = 1 + (full - 1) * u;
        const float cy = S::LOGO_CY + (B::LOGO_CY - S::LOGO_CY) * u;
        logoShape->setScale(k, k);
        logoShape->setPosition(S::W / 2 * (1 - k), cy - S::LOGO_CY * k);
        brandart::Mesh m;
        auto dim = [](palette::Rgba c, float o) {
            c.a = (uint8_t) std::lround(o * 255);
            return c;
        };
        brandart::addRect(m, B::LINE_X, B::LINE_Y, B::LINE_W, 2, dim(ink, 0.2f * u), dim(ink, 0.2f * u));
        const double way = std::fmod(t, 3.0) / 1.5;         // as ui2::Sweep: there and back in 3 s
        const auto w = (float) (way < 1 ? way : 2 - way);
        const float x = B::LINE_X + w * w * (3 - 2 * w) * (B::LINE_W - ui2::SLASH_W), lean = ui2::SLASH_LEAN * ui2::SLASH_H / 2;
        const float top = B::LINE_Y + 1 - ui2::SLASH_H / 2, bottom = top + ui2::SLASH_H;
        const palette::Rgba c = dim(ink, u);
        const brandart::Vertex q[4] = {{x + lean, top, c}, {x + ui2::SLASH_W + lean, top, c}, {x + ui2::SLASH_W - lean, bottom, c}, {x - lean, bottom, c}};
        for (int i: {0, 1, 2, 0, 2, 3}) {
            m.push_back(q[i]);
        }
        dotsShape->set(m, opacity);
    }

    void Splash::fadeOut(double now, double seconds) {
        if (fadeFrom < 0) {
            fadeFrom = now;
            fadeLength = seconds;
        }
    }
}
