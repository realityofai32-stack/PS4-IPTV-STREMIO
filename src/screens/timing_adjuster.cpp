// The subtitle timing adjuster (screens::makeTimingAdjuster, next cycle §11.2): a small card over the playing video.
//
//   ┌───────────────────────────────────────┐
//   │ Subtitle timing                       │
//   │            +2.25 s (later)            │   the value in effect (applied at every press)
//   │ + shows the subtitles later, − earlier │
//   │ [◀▶] −/+ 0.25 s [L1 R1] 5 s [□] 0.00   │
//   │ [X] Done                              │
//   └───────────────────────────────────────┘
// Logic: playersteps::TimingAdjust (host-tested). No user-facing limit: only playersteps::DELAY_SAFETY.

#include "common.h"
#include "../app/player_steps.h"

#include "../ui2/geometry.h"

using namespace c2d;

namespace {

    class TimingAdjusterScreen : public Screen {
    public:
        TimingAdjusterScreen(App &a, const std::string &title, double start, std::function<std::string(double)> fmt,
                             std::function<void(double)> change)
                : Screen(a, true), model(start), format(std::move(fmt)), onChange(std::move(change)) {
            // at the bottom, under the subtitles that move
            auto *panel = ui::box(this, FloatRect(560, 600, 800, 214), theme::surface(), theme::corner());
            auto *head = ui::label(panel, title, theme::BODY, 40, 26, ui::Weight::SemiBold, theme::textStrong());
            head->setMaxWidth(420);
            value = ui::label(panel, "", theme::HEADING, 0, 21, ui::Weight::SemiBold, theme::textStrong());
            value->setAlign(ui::Align::Right, 760);
            auto *text = ui::label(panel, tr("subtitle.timing_help"), theme::CAPTION, 40, 74, ui::Weight::Regular, theme::textMuted());
            text->setMaxWidth(720);
            const screens::Hints lines[2] = {{{A::Change, tr("subtitle.timing_step")}, {A::Tabs, tr("subtitle.timing_big")}},
                                             {{A::Remove, tr("subtitle.timing_zero")}, {A::Confirm, tr("common.close")}}};
            for (int i = 0; i < 2; i++) {
                auto *bar = new ui::HintBar();
                bar->setOwner(this);
                bar->setSize(720, layout::HINTS_H);
                bar->setPosition(40, 112 + (float) i * 44);
                bar->setHints(lines[i]);
                panel->add(bar);
            }
            show();
        }

        const char *name() const override { return "timing-adjuster"; }

        void handleInput(const InputEvent &e) override {
            switch (model.apply(e.button, e.repeat, e.repeatCount)) {
                case playersteps::TimingAdjust::Result::Changed:
                    if (onChange) {
                        onChange(model.value);
                    }
                    show();
                    redraw();
                    return;
                case playersteps::TimingAdjust::Result::Done: {
                    app.pop();
                    return;
                }
                default:
                    return;
            }
        }

    private:
        void show() {
            value->setText(format ? format(model.value) : std::to_string(model.value));
        }

        playersteps::TimingAdjust model;
        std::function<std::string(double)> format;
        std::function<void(double)> onChange;
        ui::Label *value = nullptr;
    };
}

namespace screens {
    Screen *makeTimingAdjuster(App &app, const std::string &title, double seconds,
                               std::function<std::string(double)> format, std::function<void(double)> onChange) {
        return new TimingAdjusterScreen(app, title, seconds, std::move(format), std::move(onChange));
    }
}
