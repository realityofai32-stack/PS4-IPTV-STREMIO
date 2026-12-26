#include <cmath>
#include <system_error>

#include "living.h"
#include "motion.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../ui/components.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

using namespace c2d;

namespace ui2 {

    namespace {
        const double FIRST = 1.5;               // s after a theme is worn: the page has come
        const double BETWEEN = 0.045;           // between two drawings while only the light moves
        const double RESTS = 0.15;              // the focus stays on a title before its light is painted
        const double CROSS = 0.9;               // from one title's light to the next

        bool same(const images::Corners &a, const images::Corners &b) {
            for (size_t i = 0; i < a.size(); i++) {
                if (a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b || a[i].a != b[i].a) {
                    return false;
                }
            }
            return true;
        }

        palette::Look litBy(const images::Corners &corners) {
            palette::Look l = theme::look();
            if (l.light == palette::Light::Cover && corners[0].a != 0) {
                std::copy(corners.begin(), corners.end(), l.inks);
            }
            return l;
        }
    }

    Living &Living::get() {
        static auto *one = new Living();        // never given back: the renderer is gone before statics are
        return *one;
    }

    void Living::fit() {
        if (of == theme::worn().stamp) {
            return;
        }
        of = theme::worn().stamp;
        stopPainting();
        keys.clear();
        coming = false;
        round = 0;
        wornAt = clockx::monotonic();
        if (theme::look().lit()) {
            shown = wanted;
            keys.push_back(ui::groundPicture(litBy(shown), ground::W, ground::H));
        }
    }

    Living::Now Living::now() {
        fit();
        seen = true;
        Now n;
        if (keys.empty()) {
            return n;
        }
        n.first = keys[0].get();
        if (theme::look().light == palette::Light::Cover) {
            if (coming && keys.size() == 2) {
                n.second = keys[1].get();
                n.part = comes.value(clockx::monotonic());
            }
        } else if ((int) keys.size() == ground::KEYS) {
            const double at = round * ground::KEYS;
            const int i = (int) at % ground::KEYS;
            n.first = keys[(size_t) i].get();
            n.second = keys[(size_t) ((i + 1) % ground::KEYS)].get();
            n.part = (float) (at - std::floor(at));
        }
        if (n.first == nullptr || n.second == nullptr) {
            n.second = nullptr;
            n.part = 0;
        }
        return n;
    }

    void Living::light(const images::Corners &corners) {
        if (corners[0].a != 0 && !same(corners, wanted)) {
            wanted = corners;
            wantedAt = clockx::monotonic();
        }
    }

    bool Living::tick(double t, bool still) {
        fit();
        const double passed = std::max(0.0, std::min(0.2, t - last));       // it goes on where it was after a film
        last = t;
        if (!theme::look().lit() || keys.empty() || keys[0] == nullptr) {
            return false;
        }
        const bool moves = ui::smoothScrolling();
        if (theme::look().light == palette::Light::Cover) {
            if (coming) {
                if (keys.size() == 1) {
                    std::shared_ptr<Texture> next = take();
                    if (next == nullptr) {
                        coming = busy;          // it could not be painted: the light stays
                        return false;
                    }
                    keys.push_back(std::move(next));
                    comes.snap(0);
                    comes.go(1, t, CROSS, moves);
                }
                if (comes.settled(t)) {
                    keys.erase(keys.begin());
                    coming = false;
                }
                return true;
            }
            if (!still && !same(wanted, shown) && t - wantedAt >= RESTS) {
                shown = wanted;
                paint(litBy(shown), 0, 1);
                coming = busy;
            }
            return false;
        }
        if (still || !moves || !ground::moves(theme::look().light) || t - wornAt < FIRST) {
            return false;
        }
        if ((int) keys.size() < ground::KEYS) {
            if (keys.size() == 1 && !painter.joinable()) {
                paint(theme::look(), 1, ground::KEYS);
            }
            if (std::shared_ptr<Texture> next = take()) {       // one a pass
                keys.push_back(std::move(next));
            }
            return false;
        }
        round = std::fmod(round + passed / ground::ROUND, 1.0);
        if (!seen || t - asked < BETWEEN) {
            return false;               // no page is in sight, or it is too early
        }
        asked = t;
        seen = false;
        return true;
    }

    void Living::paint(const palette::Look &look, int from, int to) {
        stopPainting();
        busy = true;
        try {
            painter = std::thread([this, look, from, to]() {
                for (int k = from; k < to && !stop; k++) {
                    std::vector<uint8_t> px((size_t) ground::W * ground::H * 4);
                    ground::paint(look, ground::W, ground::H, px.data(), ground::W * 4, (float) k / ground::KEYS, &stop);
                    if (!stop) {
                        std::lock_guard<std::mutex> hold(lock);
                        painted.push_back(std::move(px));
                    }
                }
                busy = false;
            });
        } catch (const std::system_error &) {
            busy = false;               // no thread for it: the ground stays as it is
        }
    }

    void Living::stopPainting() {
        if (painter.joinable()) {
            stop = true;
            painter.join();
            stop = false;
        }
        busy = false;
        painted.clear();
        taken = 0;
    }

    std::shared_ptr<Texture> Living::take() {
        std::vector<uint8_t> px;
        {
            std::lock_guard<std::mutex> hold(lock);
            if (taken >= painted.size()) {
                return nullptr;
            }
            px = std::move(painted[taken++]);
        }
        return ui::groundPicture(px, ground::W, ground::H);
    }
}
