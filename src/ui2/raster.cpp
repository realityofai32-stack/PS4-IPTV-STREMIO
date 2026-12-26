#include <algorithm>
#include <cmath>

#include "raster.h"

namespace ui2 {
    namespace raster {

        namespace {
            const float PI = 3.14159265f;
            const float FAR_AWAY = 1e6f;

            float toSegment(float x, float y, Point a, Point b) {
                const float dx = b.x - a.x, dy = b.y - a.y, px = x - a.x, py = y - a.y;
                const float l = dx * dx + dy * dy;
                const float t = l > 0 ? std::min(1.0f, std::max(0.0f, (px * dx + py * dy) / l)) : 0;
                return std::hypot(px - t * dx, py - t * dy);
            }

            float toBox(float x, float y, float bx, float by, float bw, float bh, float r) {
                r = std::min(r, std::min(bw, bh) / 2);
                const float dx = std::fabs(x - bx - bw / 2) - bw / 2 + r, dy = std::fabs(y - by - bh / 2) - bh / 2 + r;
                return std::min(std::max(dx, dy), 0.0f) + std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) - r;
            }

            bool near(float a, float b) { return std::fabs(a - b) < 0.02f; }
        }

        Canvas::Canvas(int width, int height)
                : w(std::max(1, width)), h(std::max(1, height)), away((size_t) w * (size_t) h, FAR_AWAY) {}

        template<typename Distance>
        void Canvas::add(float x0, float y0, float x1, float y1, Distance distance) {
            const int l = std::max(0, (int) std::floor(x0 - 1)), r = std::min(w, (int) std::ceil(x1 + 1));
            const int t = std::max(0, (int) std::floor(y0 - 1)), b = std::min(h, (int) std::ceil(y1 + 1));
            for (int y = t; y < b; y++) {
                for (int x = l; x < r; x++) {
                    float &d = away[(size_t) y * (size_t) w + (size_t) x];
                    d = std::min(d, distance((float) x + 0.5f, (float) y + 0.5f));
                }
            }
        }

        void Canvas::stroke(Point a, Point b, float width) {
            const float r = width / 2;
            add(std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::max(a.x, b.x) + r, std::max(a.y, b.y) + r,
                [=](float x, float y) { return toSegment(x, y, a, b) - r; });
        }

        void Canvas::arc(Point c, float radius, float fromDeg, float toDeg, float width) {
            const float r = width / 2, half = (toDeg - fromDeg) / 2 * PI / 180, middle = (fromDeg + toDeg) / 2 * PI / 180;
            const float cm = std::cos(middle), sm = std::sin(middle);
            const Point end = {radius * std::cos(half), radius * std::sin(half)};   // in the arc's own frame, its middle at 3 o'clock
            add(c.x - radius - r, c.y - radius - r, c.x + radius + r, c.y + radius + r, [=](float x, float y) {
                const float px = x - c.x, py = y - c.y;
                const float along = px * cm + py * sm, across = std::fabs(py * cm - px * sm);
                const bool inside = half >= PI || std::atan2(across, along) <= half;
                return (inside ? std::fabs(std::hypot(px, py) - radius) : std::hypot(along - end.x, across - end.y)) - r;
            });
        }

        void Canvas::ring(Point c, float radius, float width) { arc(c, radius, 0, 360, width); }

        void Canvas::fill(const std::vector<Point> &p, float rounding) {
            if (p.size() < 3) {
                return;
            }
            float x0 = p[0].x, x1 = x0, y0 = p[0].y, y1 = y0;
            for (const Point &q: p) {
                x0 = std::min(x0, q.x), x1 = std::max(x1, q.x), y0 = std::min(y0, q.y), y1 = std::max(y1, q.y);
            }
            add(x0 - rounding, y0 - rounding, x1 + rounding, y1 + rounding, [&](float x, float y) {
                float d = FAR_AWAY;
                bool in = false;
                for (size_t i = 0, k = p.size() - 1; i < p.size(); k = i++) {
                    d = std::min(d, toSegment(x, y, p[k], p[i]));
                    if ((p[i].y > y) != (p[k].y > y) && x < (p[k].x - p[i].x) * (y - p[i].y) / (p[k].y - p[i].y) + p[i].x) {
                        in = !in;
                    }
                }
                return (in ? -d : d) - rounding;
            });
        }

        void Canvas::box(float bx, float by, float bw, float bh, float radius) {
            add(bx, by, bx + bw, by + bh, [=](float x, float y) { return toBox(x, y, bx, by, bw, bh, radius); });
        }

        void Canvas::hollow(float bx, float by, float bw, float bh, float radius, float width) {
            add(bx, by, bx + bw, by + bh, [=](float x, float y) {
                const float inner = bw > 2 * width && bh > 2 * width
                                    ? toBox(x, y, bx + width, by + width, bw - 2 * width, bh - 2 * width, std::max(0.0f, radius - width))
                                    : FAR_AWAY;
                return std::max(toBox(x, y, bx, by, bw, bh, radius), -inner);
            });
        }

        std::vector<uint8_t> Canvas::coverage() const {
            std::vector<uint8_t> out(away.size());
            for (size_t i = 0; i < away.size(); i++) {
                out[i] = (uint8_t) std::lround(std::min(1.0f, std::max(0.0f, 0.5f - away[i])) * 255);
            }
            return out;
        }

        float crisp(float at, float size, float width) {
            const float middle = size / 2, off = at - middle;
            float base = std::fabs(width / 2 - middle);
            base -= std::floor(base);   // 0 or 0.5 for whole widths and sizes
            const float moved = std::max(0.0f, std::round(std::fabs(off) - base) + base);
            return std::fabs(off) < 0.01f ? middle : middle + (off < 0 ? -moved : moved);   // the middle line stays there
        }

        Rounded rounded(const Point *p, int n) {
            Rounded b;
            if (p == nullptr || n < 8) {
                return b;
            }
            // a box: from the right side's upper end over the top, the left, the bottom (c2d::RectangleShape::getPoint)
            if (n % 4 == 0) {
                const int k = n / 4;
                const float right = p[0].x, top = p[k].y, left = p[2 * k - 1].x, bottom = p[3 * k].y, r = p[0].y - top;
                if (r > 0.1f && right - left > 0.5f && bottom - top > 0.5f && near(p[k - 1].x, right - r) && near(p[k - 1].y, top)
                    && near(p[k].x, left + r) && near(p[2 * k - 1].y, top + r) && near(p[2 * k].x, left)
                    && near(p[2 * k].y, bottom - r) && near(p[3 * k - 1].x, left + r) && near(p[3 * k - 1].y, bottom)
                    && near(p[3 * k].x, right - r) && near(p[4 * k - 1].x, right) && near(p[4 * k - 1].y, bottom - r)) {
                    // every point between them on its corner's quarter circle
                    const Point middle[4] = {{right - r, top + r}, {left + r, top + r}, {left + r, bottom - r}, {right - r, bottom - r}};
                    bool round = true;
                    for (int i = 0; i < n && round; i++) {
                        round = near(std::hypot(p[i].x - middle[i / k].x, p[i].y - middle[i / k].y), r);
                    }
                    if (round) {
                        b = {left, top, right - left, bottom - top, r, true};
                        return b;
                    }
                }
            }
            // a circle: from 12 o'clock (c2d::CircleShape::getPoint): every point as far from the middle
            float x = 0, y = 0;
            for (int i = 0; i < n; i++) {
                x += p[i].x, y += p[i].y;
            }
            x /= (float) n, y /= (float) n;
            const float r = std::hypot(p[0].x - x, p[0].y - y);
            for (int i = 1; i < n; i++) {
                if (std::fabs(std::hypot(p[i].x - x, p[i].y - y) - r) > 0.02f + r * 0.002f) {
                    return b;
                }
            }
            if (r > 0.5f) {
                b = {x - r, y - r, 2 * r, 2 * r, r, true};
            }
            return b;
        }

        int maskSide(float radius, float width) { return 2 * (int) std::ceil(std::max(radius, width)) + 2; }

        int patches(const Rounded &b, float width, Patch out[9]) {
            const float side = (float) maskSide(b.radius, width), corner = (side - 2) / 2;
            const float cx = std::min(corner, b.w / 2), cy = std::min(corner, b.h / 2);   // on screen and in the mask
            const float middle = side / 2, line = width > 0 ? std::min(std::ceil(width), corner) : 0;
            const float x[4] = {b.x, b.x + cx, b.x + b.w - cx, b.x + b.w}, y[4] = {b.y, b.y + cy, b.y + b.h - cy, b.y + b.h};
            int n = 0;
            auto put = [&](float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
                if (x1 > x0 && y1 > y0) {
                    out[n++] = {x0, y0, x1, y1, u0, v0, u1, v1};
                }
            };
            put(x[0], y[0], x[1], y[1], 0, 0, cx, cy);
            put(x[2], y[0], x[3], y[1], side - cx, 0, side, cy);
            put(x[0], y[2], x[1], y[3], 0, side - cy, cx, side);
            put(x[2], y[2], x[3], y[3], side - cx, side - cy, side, side);
            // the sides: one column / row of the mask's middle, stretched along them
            const float across = width > 0 ? std::min(line, b.h / 2) : cy, along = width > 0 ? std::min(line, b.w / 2) : cx;
            put(x[1], y[0], x[2], y[0] + across, middle, 0, middle, across);
            put(x[1], y[3] - across, x[2], y[3], middle, side - across, middle, side);
            put(x[0], y[1], x[0] + along, y[2], 0, middle, along, middle);
            put(x[3] - along, y[1], x[3], y[2], side - along, middle, side, middle);
            if (width <= 0) {
                put(x[1], y[1], x[2], y[2], middle, middle, middle, middle);
            }
            return n;
        }

        void soften(const Point *p, int n, std::vector<Soft> &out) {
            out.clear();
            if (n < 3 || n > 16) {
                return;
            }
            float area = 0;
            for (int i = 0; i < n; i++) {
                const Point &a = p[i], &b = p[(i + 1) % n];
                area += a.x * b.y - b.x * a.y;
            }
            if (std::fabs(area) < 0.01f) {
                return;
            }
            const float turn = area > 0 ? 1.0f : -1.0f;
            struct Edge {
                float nx, ny, at, soft;   // outward normal, its distance from the origin, half the soft band's width
            } e[16];
            for (int i = 0; i < n; i++) {
                const Point &a = p[i], &b = p[(i + 1) % n];
                const float dx = b.x - a.x, dy = b.y - a.y, l = std::max(1e-6f, std::hypot(dx, dy));
                e[i].nx = turn * dy / l;
                e[i].ny = -turn * dx / l;
                e[i].at = e[i].nx * a.x + e[i].ny * a.y;
                const bool upright = std::fabs(dx) < 0.001f || std::fabs(dy) < 0.001f;
                e[i].soft = upright && std::fabs(e[i].at - std::round(e[i].at)) < 0.01f ? 0 : 0.5f;
            }
            Point in[16], outside[16];
            for (int i = 0; i < n; i++) {
                const Edge &a = e[(i + n - 1) % n], &b = e[i];
                const float cross = a.nx * b.ny - a.ny * b.nx;
                for (float s: {-1.0f, 1.0f}) {
                    Point &q = s < 0 ? in[i] : outside[i];
                    if (std::fabs(cross) < 0.05f) {   // almost one line
                        q = {p[i].x + s * b.nx * b.soft, p[i].y + s * b.ny * b.soft};
                        continue;
                    }
                    const float ca = a.at + s * a.soft, cb = b.at + s * b.soft;
                    q = {(ca * b.ny - cb * a.ny) / cross, (a.nx * cb - b.nx * ca) / cross};
                    const float dx = q.x - p[i].x, dy = q.y - p[i].y, d = std::hypot(dx, dy);
                    if (d > 2) {   // a sharp point: not drawn out for ever
                        q = {p[i].x + dx * 2 / d, p[i].y + dy * 2 / d};
                    }
                }
            }
            for (int i = 0; i < n; i++) {   // the soft band first: its first corner is transparent (the renderer then blends)
                const int k = (i + 1) % n;
                if (e[i].soft > 0) {
                    for (const Soft &c: {Soft{outside[i].x, outside[i].y, false}, Soft{outside[k].x, outside[k].y, false}, Soft{in[k].x, in[k].y, true},
                                         Soft{outside[i].x, outside[i].y, false}, Soft{in[k].x, in[k].y, true}, Soft{in[i].x, in[i].y, true}}) {
                        out.push_back(c);
                    }
                }
            }
            for (int i = 1; i + 1 < n; i++) {
                for (const Point &c: {in[0], in[i], in[i + 1]}) {
                    out.push_back({c.x, c.y, true});
                }
            }
        }
    }
}
