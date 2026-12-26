// The choice picker (screens::makeChoicePicker): one compact modal list for every multi-value setting.
//
//   ┌─────────────────────────────────┐
//   │ Aspect ratio                    │
//   │ ✓ Auto / Source                 │   current value: check mark
//   │   16:9                          │   focused row: the one strong focus (ui::RowFrame focused)
//   │   4:3                     ▮     │   scroll bar when there are more rows than fit
//   │ [X] Select   [O] Cancel         │   hints for the device in use
//   └─────────────────────────────────┘
// Logic: ui::ChoiceModel (host-tested). The screen below stays visible (modal: darkened by the scrim; the video player
// keeps ticking and drawing under it, App::logic / run).

#include "common.h"
#include "../ui/choice_model.h"

#include "../ui2/parts.h"

using namespace c2d;

namespace {

    class ChoicePickerScreen : public Screen, public ui::ListView::Adapter {
    public:
        ChoicePickerScreen(App &a, const std::string &title, std::vector<std::string> opts, int current,
                           std::function<void(int)> choice)
                : Screen(a, true), options(std::move(opts)), model((int) options.size(), current),
                  onChoice(std::move(choice)) {
            // at the right, as the options menus
            namespace M = ui2::modal;
            card = ui::box(this, FloatRect(M::MENU_X, 0, theme::SCREEN_W - M::MENU_X, theme::SCREEN_H), theme::surface(), 0);
            auto *head = ui::label(card, title, theme::HEADING, M::MENU_TEXT_X, 58, ui::Weight::SemiBold, theme::textStrong());
            head->setMaxWidth(M::MENU_W - 48);
            head->setMaxLines(2);
            list = new ui::ListView(FloatRect(24, M::MENU_LIST_Y, M::MENU_W + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP, 9 * 84 - 6), 78, 6, this);
            card->add(list);
            auto *bar = new ui::HintBar();
            bar->setOwner(this);
            bar->setSize(M::MENU_W, layout::HINTS_H);
            bar->setPosition(M::MENU_TEXT_X, ui2::hints::Y);
            bar->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.cancel")}});
            card->add(bar);
            list->setFocused(true);
            list->setSelected(model.selected());
        }

        const char *name() const override { return "choice-picker"; }

        Arrival arrival() const override { return Arrival::Panel; }      // at the right edge

        int count() override { return (int) options.size(); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h);
            r.check = ui::label(r.bg, "", theme::BODY, 20, ui::Label::centerOffset(theme::BODY, h), ui::Weight::SemiBold,
                                theme::accentText());
            r.name = ui::label(r.bg, "", theme::BODY, 60, ui::Label::centerOffset(theme::BODY, h));
            r.name->setMaxWidth(w - 60 - 24);
            r.check->setPosition(w - 50, r.check->getPosition().y);
            r.name->setPosition(ui2::ROW_TEXT_X, r.name->getPosition().y);
            r.name->setMaxWidth(w - 44 - 70);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                const bool current = model.isCurrent(i);
                r.check->setText(current ? "\xE2\x9C\x93" : "");
                r.name->setText(options[(size_t) i]);
                r.name->setColor(focused || current ? theme::textStrong() : theme::textPrimary());
                r.name->setWeight(focused || current ? ui::Weight::SemiBold : ui::Weight::Regular);
                r.bg->setState(focused);   // only the focused row gets the focus treatment
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (model.apply(e)) {
                case ui::ChoiceModel::Result::Moved:
                    list->setSelected(model.selected());
                    redraw();
                    return;
                case ui::ChoiceModel::Result::Confirmed:
                case ui::ChoiceModel::Result::Cancelled: {
                    int chosen = model.chosen();
                    auto cb = onChoice;
                    app.pop();   // first: the callback may rebuild the screens (language, accent) or open another
                    if (cb) {
                        cb(chosen);
                    }
                    return;
                }
                default:
                    return;
            }
        }

    private:
        struct Row {
            ui::RowFrame *bg;
            ui::Label *check;
            ui::Label *name;
        };

        std::vector<std::string> options;
        ui::ChoiceModel model;
        std::function<void(int)> onChoice;
        RectangleShape *card = nullptr;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {
    Screen *makeChoicePicker(App &app, const std::string &title, const std::vector<std::string> &options, int current,
                             std::function<void(int)> onChoice) {
        return new ChoicePickerScreen(app, title, options, current, std::move(onChoice));
    }
}
