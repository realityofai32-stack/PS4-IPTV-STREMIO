// V7 Player design-system components, built on libcross2d shapes and ui::Label like ui/widgets.h:
//   BrandMark           the V7 monogram (vector, any size)
//   ProgressBar         thin rounded track + accent fill
//   EmptyState          short title + one-line explanation (+ optional action hint), centred or left-aligned
//   fade()              an eased (smoothstep) gradient: no visible band where it starts or ends
//   RowFrame            a list row on the background: the slash at its left when focused
//
// Texts are passed in already localized (the ui layer never looks up strings). Colours come from theme::.

#ifndef PS4IPTV_UI_COMPONENTS_H
#define PS4IPTV_UI_COMPONENTS_H

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "brand_art.h"
#include "pictogram.h"
#include "image_fit.h"
#include "text.h"
#include "theme.h"

namespace ui {

    // a fit:: source rectangle as the texture rectangle of a shape: edges rounded to whole texels, never empty
    inline c2d::IntRect texelRect(const fit::Rect &src) {
        int x0 = (int) std::lround(src.x);
        int y0 = (int) std::lround(src.y);
        int x1 = (int) std::lround(src.x + src.w);
        int y1 = (int) std::lround(src.y + src.h);
        return {x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
    }

    // The V7 monogram (V7 Player): the same geometry and accent gradient as the loading screen and the package icon
    // (ui/brand_art.h), with soft edges; `height` is the drawn height, the width is height * ASPECT.
    class BrandMark : public c2d::RectangleShape {
    public:
        static constexpr float ASPECT = brandart::ASPECT;   // width / height

        explicit BrandMark(float height);
    };

    class ProgressBar : public c2d::RectangleShape {
    public:
        // onImage: a darker track that stays visible over artwork
        ProgressBar(const c2d::FloatRect &rect, bool onImage = false);

        // 0..1; values above 0 always show a sliver (the item has been started)
        void setFraction(float fraction);

    private:
        c2d::RectangleShape *fill;
    };

    // The edge of a fade that carries the full colour; the alpha eases to 0 towards the opposite edge.
    enum class Edge {
        Top,
        Bottom,
        Left,
        Right
    };

    // Four gradient segments following smoothstep: the slope is flat at both ends, so the fade has no visible
    // start or end line over artwork or video (a single linear ramp shows a band at both ends on the TV).
    c2d::RectangleShape *fade(c2d::C2DObject *parent, const c2d::FloatRect &rect, const c2d::Color &color,
                              Edge solid);

    // The page's ground (ui2/ground.h) in a box: over what stands there, the page shows again. A flat theme: its colour.
    class Ground : public c2d::RectangleShape {
    public:
        explicit Ground(const c2d::FloatRect &rect);

        // solid only at that edge, easing to nothing at the other
        Ground(const c2d::FloatRect &rect, Edge solid);

        void setOpacity(float o) { opacity = o; }

        static void drawIn(c2d::Transform &transform, float w, float h, float opacity, const Edge *solid);

        // one picture of it; share: how much of it is drawn where the ground's own opacity is a
        static void drawPart(c2d::Transform &transform, float w, float h, float opacity, const Edge *solid, c2d::Texture *t,
                             const std::function<float(float)> &share);

    protected:
        void onDraw(c2d::Transform &transform, bool draw) override;

    private:
        bool eased = false;
        Edge edge = Edge::Top;
        float opacity = 1;
    };

    // fade() to the page's own ground, whatever the theme
    c2d::RectangleShape *groundFade(c2d::C2DObject *parent, const c2d::FloatRect &rect, Edge solid, float opacity = 1);

    // a theme's ground as a picture of w x h (its own size; nullptr without memory)
    std::shared_ptr<c2d::Texture> groundPicture(const palette::Look &look, int w, int h);

    // the same of pixels painted before (ui2/ground.h, w * 4 bytes a row)
    std::shared_ptr<c2d::Texture> groundPicture(const std::vector<uint8_t> &rgba, int w, int h);

    // moves / resizes / recolours a fade() in place (its four segments follow)
    void refade(c2d::RectangleShape *fade, const c2d::FloatRect &rect, const c2d::Color &color, Edge solid);

    // A list row on the page's background. Focused: the plate and the slash at its left. In a ListView the list's own plate
    // does that and follows the focus (carry). Children (texts, tiles) are added by the owner.
    class RowFrame : public c2d::RectangleShape {
    public:
        RowFrame(float width, float height);

        void setState(bool focused);

        void carry() { carried = true; }

    private:
        c2d::Shape *mark;
        bool carried = false;
    };

    class EmptyState : public c2d::RectangleShape {
    public:
        // leftAligned: texts start at the box's left edge and the block sits at its top (search instructions)
        explicit EmptyState(const c2d::FloatRect &rect, bool leftAligned = false);

        // an empty title hides the whole state
        void set(const std::string &title, const std::string &message, const std::string &action = "");

        void setIcon(Pict kind);    // an icon above the title, everything at the left

    private:
        Pictogram *icon = nullptr;
        Label *title;
        Label *message;
        Label *action;
        bool left;
    };

}

#endif // PS4IPTV_UI_COMPONENTS_H
