#include "opening.h"
#include "title_art.h"
#include "../app/app.h"

using namespace c2d;

namespace ui2 {

    namespace O = opening;

    Opening::Opening(C2DObject *parent) : Appear(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), 0, 0) {
        setFillColor(theme::none());
        ui::background(this);
        scene = new Scene(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), FloatRect(), false);
        ui::groundFade(this, FloatRect(0, O::SHADE_Y, theme::SCREEN_W, theme::SCREEN_H - O::SHADE_Y), ui::Edge::Bottom);
        title = titleLabel(this, O::TITLE, O::X, O::TITLE_W, 2);
        line = ui::label(this, "", theme::BODY, O::X, O::LINE_Y, ui::Weight::SemiBold, theme::textSecondary());
        line->setMaxWidth(O::TITLE_W);
        sweep = new Sweep(this, O::X, O::SWEEP_Y, O::SWEEP_W);
        status = ui::label(this, "", theme::LABEL, O::X, O::STATUS_Y, ui::Weight::Regular, theme::textStrong());
        status->setMaxWidth(O::STATUS_W);
        source = ui::label(this, "", theme::LABEL, 0, O::STATUS_Y, ui::Weight::Regular, theme::textSecondary());
        source->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
        source->setMaxWidth(O::SOURCE_W);
        parent->add(this);
        show(this, false);
    }

    void Opening::set(App &app, const std::string &key, const std::string &name, const std::string &text) {
        if (shown != key + '\n' + text || !isVisible()) {
            shown = key + '\n' + text;
            wanted = key;
            named = name;
            setTitleText(title, name);
            title->setPosition(O::X, O::TITLE_BOTTOM - title->height());
            line->setText(text);
        }
        picture(app);
        setShown(true);
    }

    void Opening::picture(App &app) {
        const std::string address = artOf(app, wanted);
        const std::shared_ptr<ImageSet> art = address.empty() ? nullptr : app.images().get(ImageKind::Backdrop, address);
        if (art == nullptr && !address.empty() && address != asked && !app.images().failed(ImageKind::Backdrop, address)) {
            asked = address;        // one small file; it fades in whenever it comes
            app.images().want(std::vector<ImageRequest>{{ImageKind::Backdrop, address}});
        }
        scene->set(wanted, named, art, nullptr, false, app.now());
    }

    void Opening::setStatus(const std::string &text, const std::string &from) {
        status->setText(text);
        source->setText(from);
    }

    bool Opening::tick(double now) {
        if (!isVisible() && !shown.empty()) {
            scene->set("", "", nullptr, nullptr, false, 0);
            shown.clear();
            asked.clear();
        }
        return isVisible() && ((int) scene->tick(now) | (int) sweep->tick(now)) != 0;
    }

    void Opening::leave() {
        setShown(false);
    }
}
