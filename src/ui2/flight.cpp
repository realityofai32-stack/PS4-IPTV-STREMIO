#include "flight.h"
#include "../ui/scroll_math.h"

using namespace c2d;

namespace ui2 {

    namespace {
        // the first visible part of a kind on a page, and where it stands on the screen (pages do not scale)
        template<typename T>
        T *find(C2DObject *in, Vector2f at, Vector2f &place) {
            for (C2DObject *o: in->getChilds()) {
                if (o == nullptr || !o->isVisible()) {
                    continue;
                }
                const Vector2f here(at.x + o->getPosition().x, at.y + o->getPosition().y);
                if (T *t = dynamic_cast<T *>(o)) {
                    place = here;
                    return t;
                }
                if (T *t = find<T>(o, here, place)) {
                    return t;
                }
            }
            return nullptr;
        }

        // where a page's card or picture stands: the card with the focus, else the page's own picture
        FloatRect placeOf(C2DObject *page) {
            Vector2f p;
            const PageHeader *head = find<PageHeader>(page, Vector2f(), p);
            if (head != nullptr && head->strip()) {     // a page of cards
                if (Ring *r = find<Ring>(page, Vector2f(), p)) {
                    return FloatRect(p.x + 4, p.y + 4, r->getSize().x - 8, r->getSize().y - 8);
                }
                return FloatRect();
            }
            Scene *s = find<Scene>(page, Vector2f(), p);
            return s != nullptr && s->landscape() ? FloatRect(p.x, p.y, s->getSize().x, s->getSize().y) : FloatRect();
        }

        bool there(const FloatRect &r) {
            return r.width > 1 && r.height > 1;
        }
    }

    Flight::Flight() : RectangleShape(FloatRect(0, 0, 1, 1)) {
        setFillColor(theme::untinted());
        show(this, false);
    }

    void Flight::leave(C2DObject *from, bool goesBack, double) {
        stop();
        if (from == nullptr || !ui::smoothScrolling()) {
            return;
        }
        back = goesBack;
        start = placeOf(from);
        wanted = there(start);
        if (wanted && back) {
            Vector2f p;
            Scene *s = find<Scene>(from, Vector2f(), p);
            texture = s != nullptr ? s->picture() : nullptr;
            size = s != nullptr ? s->pictureSize() : Vector2i();
            wanted = texture != nullptr;
        }
    }

    void Flight::arrive(C2DObject *page, double now) {
        if (!wanted) {
            return;
        }
        wanted = false;
        if (page == nullptr) {
            stop();
        } else if (!back) {
            Vector2f p;
            Scene *s = find<Scene>(page, Vector2f(), p);
            if (s != nullptr && s->landscape()) {
                s->flyFrom(FloatRect(start.left - p.x, start.top - p.y, start.width, start.height), now, OPEN);
            }
        } else {
            end = placeOf(page);
            if (!there(end)) {
                stop();
                return;
            }
            setTexture(texture.get(), true);
            show(this, true);
            way.snap(0);
            way.go(1, now, BACK);
            tick(now);
        }
    }

    bool Flight::tick(double now) {
        if (texture == nullptr || wanted) {
            return false;
        }
        if (way.settled(now)) {
            stop();
            return true;
        }
        const float t = way.value(now);
        const FloatRect r = between(start, end, t);
        setPosition(r.left, r.top);
        cover(this, size, r.width, r.height, 0.5f, 0.3f);
        setFillColor(faded(theme::untinted(), t < 0.7f ? 1 : (1 - t) / 0.3f));      // the card's own picture takes over
        return true;
    }

    void Flight::stop() {
        wanted = false;
        if (texture != nullptr) {
            setTexture(nullptr);
            texture.reset();
        }
        show(this, false);
    }
}
