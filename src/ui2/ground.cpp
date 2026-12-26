#include <algorithm>
#include <cmath>
#include <functional>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "ground.h"

using palette::Light;

namespace ui2 {
    namespace ground {

        namespace {

            const float TURN = 6.2831853f, WIDE = 16.0f / 9;

            float clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

            float ease(float a, float b, float v) {     // 0 at a, 1 at b
                const float t = clamp01((v - a) / (b - a));
                return t * t * (3 - 2 * t);
            }

            float round(float d) { return d > 3 ? 0 : std::exp(-d * d); }       // a soft light, 1 in its middle

            float away(float x, float y) { return std::sqrt(x * x + y * y); }

            Colour of(palette::Rgba c) { return {(float) c.r, (float) c.g, (float) c.b}; }

            Colour mix(const Colour &a, const Colour &b, float k) {
                k = clamp01(k);
                return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k};
            }

            // 0 .. 1, the same for the same numbers everywhere
            float chance(int x, int y, unsigned seed) {
                unsigned h = (unsigned) x * 374761393u + (unsigned) y * 668265263u + seed * 2246822519u;
                h = (h ^ (h >> 13)) * 1274126177u;
                h ^= h >> 16;
                return (float) (h & 0xFFFFFF) / 16777216.0f;
            }

            // gradient noise, about -1 .. 1: slow changes without a pattern
            float noise(float x, float y, unsigned seed) {
                const float fx = std::floor(x), fy = std::floor(y);
                const int i = (int) fx, j = (int) fy;
                const float u = x - fx, v = y - fy;
                auto corner = [&](int di, int dj) {
                    const float turn = chance(i + di, j + dj, seed) * TURN;
                    return std::cos(turn) * (u - (float) di) + std::sin(turn) * (v - (float) dj);
                };
                auto smooth = [](float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
                const float su = smooth(u), sv = smooth(v);
                const float top = corner(0, 0) * (1 - su) + corner(1, 0) * su, low = corner(0, 1) * (1 - su) + corner(1, 1) * su;
                return (top * (1 - sv) + low * sv) * 1.5f;
            }

            float linear(float v) {
                v = std::max(0.0f, v) / 255;
                return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
            }

            // -1 .. 1, small values more often; another pattern for each colour
            float grainAt(int x, int y, int channel) {
                auto one = [](float px, float py) {
                    const float v = 52.9829189f * std::fmod(0.06711056f * px + 0.00583715f * py, 1.0f);
                    return v - std::floor(v);
                };
                const auto fx = (float) (x + 37 * channel), fy = (float) (y + 71 * channel);
                return one(fx, fy) - one(fx + 113, fy + 59);
            }
        }

        Shade::Shade(const palette::Look &look, float phase, float edge)
                : light(look.light), cs(std::cos(phase * TURN)), sn(std::sin(phase * TURN)), soft(std::max(0.002f, edge)), ground(of(look.background)),
                  a(of(look.inks[0])), b(of(look.inks[1])), c(of(look.inks[2])), d(of(look.inks[3])) {
            // what the theme's words can stand on, with room for the dither
            double least = 1;
            const std::pair<palette::Rgba, double> words[] = {{look.textPrimary, 7}, {look.textSecondary, 4.5}, {look.textMuted, 3}, {look.accent.accent, 3}};
            for (const auto &w: words) {
                least = std::min(least, (palette::luminance(w.first) + 0.05) / w.second - 0.05);
            }
            most = (float) std::min(0.11, least) * 0.9f;
            knee = most * 0.6f;
        }

        float Shade::detail() const { return light == Light::Rim || light == Light::Evening ? 0.0037f : 0.015f; }

        Colour Shade::at(float x, float y) const {
            Colour o = draw(x * WIDE, y);
            auto light = [&o] { return 0.2126f * linear(o.r) + 0.7152f * linear(o.g) + 0.0722f * linear(o.b); };
            const float bright = light();
            if (bright > knee) {
                const float to = knee + (most - knee) * (1 - std::exp((knee - bright) / (most - knee)));
                float now = bright;
                for (int i = 0; i < 3 && now > to; i++) {       // sRGB is no exact power: nearer each time
                    const float k = std::pow(to / now, 1 / 2.2f);
                    o = {o.r * k, o.g * k, o.b * k};
                    now = light();
                }
            }
            return o;
        }

        // x: 0 .. 16/9, so that a round light is round
        Colour Shade::draw(float x, float y) const {
            Colour o = ground;
            switch (light) {
                case Light::Drift: {        // large lights that go past each other
                    const float wx = x + 0.22f * noise(x * 1.1f + 0.3f * cs + 3, y * 1.3f + 0.3f * sn, 1),
                            wy = y + 0.22f * noise(x * 1.1f + 0.3f * sn, y * 1.3f + 0.3f * cs + 7, 2);
                    o = mix(o, c, 0.75f * round(away(wx - 0.55f, wy - 1.12f) / 0.75f));
                    o = mix(o, a, 0.80f * round(away(wx - 1.72f + 0.06f * cs, wy - 0.10f + 0.05f * sn) / 0.62f));
                    o = mix(o, b, 0.62f * round(away(wx - 1.62f + 0.05f * sn, wy - 1.02f + 0.06f * cs) / 0.52f));
                    o = mix(o, d, 0.32f * round(away(wx - 1.98f, wy - 0.42f) / 0.40f));
                    break;
                }
                case Light::Silk: {         // long folds: a slow rise, a quick fall
                    const float w = noise(x * 0.62f + 0.10f * cs + 2.3f, y * 0.75f + 0.10f * sn + 4.1f, 3) * 0.62f
                                    + noise(x * 1.25f + 0.10f * sn + 9, y * 0.6f + 0.10f * cs, 4) * 0.13f;
                    const float u = (y * 0.92f + x * 0.40f + w) * 1.75f - 0.1f, f = u - std::floor(u);
                    const float k = f < 0.72f ? ease(0, 0.72f, f) : 1 - ease(0.72f, 1, f), sheen = std::pow(k, 2.2f);
                    const float across = ease(0.25f, 1.85f, x + 0.25f * (0.5f - y));
                    const float other = ease(0.2f, 0.8f, 0.5f + 0.75f * noise(x * 0.7f + 5, y * 0.8f + 0.1f * cs + 1, 6));
                    const Colour cloth = mix(mix(a, c, 0.75f * other), b, 0.8f * sheen * (1 - 0.7f * other));
                    o = mix(o, d, 0.55f * across);
                    o = mix(o, cloth, sheen * (0.12f + 0.66f * across));
                    break;
                }
                case Light::Heat: {         // a fire out of the picture, below
                    const float n = noise(x * 1.4f + 0.2f * cs, y * 1.8f + 0.26f * sn + 2, 7) + 0.5f * noise(x * 3.1f + 0.16f * sn, y * 3.3f + 0.2f * cs, 8);
                    const float right = away((x - 1.55f) * 0.62f, y - 1.18f) + 0.16f * n, left = away((x - 0.05f) * 0.75f, (y - 1.25f) * 1.1f) + 0.12f * n;
                    o = mix(o, d, 0.90f * round(right / 0.95f));
                    o = mix(o, b, 0.85f * round(right / 0.62f) + 0.35f * round(left / 0.5f));
                    o = mix(o, a, 0.75f * round(right / 0.40f) + 0.22f * round(left / 0.32f));
                    o = mix(o, c, 0.40f * round(right / 0.22f));
                    break;
                }
                case Light::Beam: {         // the projector, over the last row
                    const float dx = 1.86f - x, dy = y + 0.12f, far = away(dx, dy), turn = std::atan2(dy, dx);
                    const float cone = ease(0.255f, 0.065f, std::fabs(turn - 0.50f - 0.015f * sn)) * round(far / 1.75f);
                    const float dust = 0.85f + 0.3f * noise(far * 2.2f - 0.25f * cs, turn * 7 + 0.25f * sn, 9);
                    o = mix(o, c, 0.8f * round(away(x - 0.9f, (y - 1.15f) * 1.3f) / 0.9f));
                    o = mix(o, a, 0.55f * round(away(x - 1.75f, y - 0.2f) / 0.9f));
                    o = mix(o, b, 0.24f * cone * dust);
                    o = mix(o, b, 0.35f * round(far / 0.30f));
                    break;
                }
                case Light::Rim: {          // light from behind a great round edge
                    const float off = away(x - 1.30f, y - 1.98f) - 1.28f;               // over it: > 0
                    const float along = clamp01((x - 0.45f) / 1.3f + 0.08f * sn);
                    const Colour ink = mix(b, mix(c, a, ease(0.35f, 0.8f, along)), ease(0, 0.5f, along));
                    const float bright = ease(0, 0.35f, along) * (1 - 0.55f * ease(0.75f, 1.1f, along));
                    o = mix(o, c, 0.18f * round(off / 0.55f) * (0.4f + 0.6f * bright));
                    if (off <= 0) {
                        o = mix(o, {ground.r * 0.5f, ground.g * 0.5f, ground.b * 0.5f}, 0.85f * ease(0, -0.12f, off));
                    }
                    o = mix(o, ink, (off > 0 ? 0.55f * std::exp(-off / 0.16f) : 0.9f * std::exp(off / 0.05f)) * 0.85f * bright);
                    o = mix(o, {255, 225, 250}, 0.35f * std::exp(-std::fabs(off) / 0.006f) * bright);
                    break;
                }
                case Light::Evening: {      // the last light behind and on soft hills
                    const float sun = 0.55f * sn;
                    Colour sky = mix(ground, c, ease(0, 0.62f, y));
                    sky = mix(sky, b, 0.85f * ease(0.35f, 0.86f, y));
                    sky = mix(sky, a, 0.80f * ease(0.50f, 0.92f, y) * (0.25f + 0.75f * round((x - 1.25f - sun) / 0.75f)));
                    o = mix(ground, sky, 0.80f);
                    for (int k = 0; k < 4; k++) {
                        const auto n = (float) k;
                        const float top = 0.60f + 0.115f * n + (0.085f - 0.008f * n) * std::sin(x * (1.9f + 0.25f * n) + 1.3f + n * 2.1f)
                                          + 0.03f * std::sin(x * 3.7f + n * 4.4f);
                        const float in = ease(-soft, soft, y - top);
                        if (in > 0) {
                            const Colour lit = mix(mix(b, c, 0.25f + 0.25f * n), a, 0.42f * round((x - 1.3f - sun) / 0.6f) * (1 - 0.2f * n));
                            const Colour hill = mix(lit, mix(c, ground, 0.45f + 0.16f * n), ease(0, 0.8f, clamp01((y - top) / 0.34f)));
                            o = mix(o, mix(hill, ground, 0.30f + 0.13f * n), in);
                        }
                    }
                    break;
                }
                case Light::Planes: {       // light on brushed metal
                    const float s = x * 0.80f + y * 0.55f + 0.10f * noise(x * 0.7f, y * 0.7f + 0.2f, 11);
                    o = mix(o, b, 0.30f * round((s - 0.35f) / 0.30f) + 0.41f * round((s - 1.42f) / 0.36f));
                    o = mix(o, a, 0.40f * round(away(x - 1.7f, y + 0.1f) / 0.8f));
                    o = mix(o, d, 0.55f * ease(0.45f, 1.2f, y));
                    break;
                }
                case Light::Cover: {        // the title's own four corners (images/corners.h), the darkest at the upper left
                    const float u = ease(-0.05f, 1.05f, x / WIDE + 0.10f * noise(x * 1.1f + 0.3f, y * 1.2f, 12)),
                            v = ease(-0.05f, 1.05f, y + 0.12f * noise(x + 4, y * 1.1f + 0.3f, 13));
                    o = mix(mix(a, b, u), mix(c, d, u), v);
                    o = mix(o, ground, 0.74f * (1 - 0.62f * away(u, v * 0.8f)));
                    break;
                }
                default:
                    break;
            }
            return o;
        }

        void paint(const palette::Look &look, int w, int h, uint8_t *pixels, int pitch, float phase, const std::atomic<bool> *stop) {
            const Shade shade(look, phase, 0.7f / (float) h);
            // the light is worked out this many pixels apart, between them in straight lines
            const int CELL = std::max(1, std::min(8, (int) std::lround(shade.detail() * (float) h)));
            const int across = (w + CELL - 1) / CELL + 1, down = (h + CELL - 1) / CELL + 1;
            std::vector<Colour> cells((size_t) across * (size_t) down);
            auto lights = [&](int from, int to) {
                for (int j = from; j < to && (stop == nullptr || !*stop); j++) {
                    for (int i = 0; i < across; i++) {
                        cells[(size_t) j * (size_t) across + (size_t) i] = shade.at((float) (i * CELL) / (float) w, (float) (j * CELL) / (float) h);
                    }
                }
            };
            // the dither repeats after 64 pixels each way: worked out once
            static constexpr int TILE = 64;
            static const float STILL[3] = {0, 0, 0};    // a flat page stays one colour
            static const std::vector<float> grain = [] {
                std::vector<float> all((size_t) (TILE * TILE * 3));
                for (int y = 0; y < TILE; y++) {
                    for (int x = 0; x < TILE; x++) {
                        for (int c = 0; c < 3; c++) {
                            all[(size_t) ((y * TILE + x) * 3 + c)] = grainAt(x, y, c);
                        }
                    }
                }
                // no light added or taken away: the values keep their order and get an even spread about nothing
                // (as many above as below, the small ones more often)
                std::vector<std::pair<float, size_t>> order((size_t) (TILE * TILE));
                for (size_t c = 0; c < 3; c++) {
                    for (size_t i = 0; i < order.size(); i++) order[i] = {all[i * 3 + c], i};
                    std::sort(order.begin(), order.end());
                    for (size_t i = 0; i < order.size(); i++) {
                        const float u = ((float) i + 0.5f) / (float) order.size();
                        all[order[i].second * 3 + c] = u < 0.5f ? std::sqrt(2 * u) - 1 : 1 - std::sqrt(2 - 2 * u);
                    }
                }
                return all;
            }();
            auto rows = [&](int from, int to) {
                std::vector<Colour> row((size_t) across);
                for (int y = from; y < to && (stop == nullptr || !*stop); y++) {
                    const float v = (float) (y % CELL) / CELL;
                    const Colour *a = &cells[(size_t) (y / CELL) * (size_t) across], *b = a + across;
                    for (int i = 0; i < across; i++) {
                        row[(size_t) i] = {a[i].r + (b[i].r - a[i].r) * v, a[i].g + (b[i].g - a[i].g) * v, a[i].b + (b[i].b - a[i].b) * v};
                    }
                    uint8_t *out = pixels + (size_t) y * (size_t) pitch;
                    for (int x = 0; x < w; x++, out += 4) {
                        const float u = (float) (x % CELL) / CELL;
                        const Colour &l = row[(size_t) (x / CELL)], &r = row[(size_t) (x / CELL) + 1];
                        const float *n = look.lit() ? &grain[(size_t) (((y % TILE) * TILE + x % TILE) * 3)] : STILL;
                        auto level = [](float value, float grainHere) {
                            return (uint8_t) std::max(0.0f, std::min(255.0f, value + 0.5f + grainHere));
                        };
                        const Colour c = {l.r + (r.r - l.r) * u, l.g + (r.g - l.g) * u, l.b + (r.b - l.b) * u};
                        out[0] = level(c.r, n[0]);
                        out[1] = level(c.g, n[1]);
                        out[2] = level(c.b, n[2]);
                        out[3] = 255;
                    }
                }
            };
            // a whole page is shared by four when somebody waits for it: a theme is there at once when it is chosen and when
            // the app starts. The pictures of its movement (stop is given) are made one by one behind
            const int SHARES = w * h > 200000 && stop == nullptr ? 4 : 1;
            auto share = [SHARES](int count, const std::function<void(int, int)> &part) {
                std::vector<std::thread> others;
                int from = 0;
                for (int k = 1; k < SHARES; k++) {
                    const int to = count * k / SHARES;
                    try {
                        others.emplace_back(part, from, to);
                    } catch (const std::system_error &) {
                        part(from, to);         // no thread for it
                    }
                    from = to;
                }
                part(from, count);
                for (std::thread &t: others) {
                    t.join();
                }
            };
            share(down, lights);
            share(h, rows);
        }
    }
}
