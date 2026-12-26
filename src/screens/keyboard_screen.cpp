// Modal on-screen keyboard (custom; SceImeDialog is not used).

#include "common.h"
#include "../ui/keyboard_model.h"
#include "../ui2/geometry.h"

using namespace c2d;

namespace {

    const float PANEL_W = 1440;
    const float PANEL_H = 820;
    const float KEY_UNIT = 100;
    const float KEY_GAP = 10;
    const float KEY_H = 74;

    // V7's dialog (ui2/geometry.h keys)
    float kb(float then, float now) { return now; }

    Color focusedKey() { return theme::plate(); }

    class KeyboardScreen : public Screen {

    public:

        KeyboardScreen(App &a, const std::string &title, const std::string &initial, bool isPassword,
                       std::function<void(const std::string &)> done)
                : Screen(a, true), model(initial, 512), password(isPassword), onDone(std::move(done)) {
            const float PANEL_W = kb(::PANEL_W, 1300), PANEL_H = kb(::PANEL_H, 740), KEY_UNIT = kb(::KEY_UNIT, 89), KEY_GAP = kb(::KEY_GAP, 8), KEY_H = kb(::KEY_H, 72);
            float px = (theme::SCREEN_W - PANEL_W) / 2;
            float py = kb((theme::SCREEN_H - PANEL_H) / 2 - 20, 200);
            auto *panel = ui::box(this, FloatRect(px, py, PANEL_W, PANEL_H), theme::surface(), 24);
            ui::label(panel, title, theme::HEADING, kb(60, 70), kb(40, 44), ui::Weight::SemiBold);

            auto *field = ui::box(panel, FloatRect(kb(60, 70), 104, PANEL_W - kb(120, 140), kb(84, 72)), theme::background(), theme::RADIUS_SMALL);
            field->setOutlineColor(theme::accent());
            field->setOutlineThickness(kb(2, 0));
            preview = ui::label(field, "", theme::HEADING, 24, ui::Label::centerOffset(theme::HEADING, kb(84, 72)));
            preview->setMaxWidth(PANEL_W - 120 - 48);

            float gridW = KeyboardModel::COLUMNS * KEY_UNIT + (KeyboardModel::COLUMNS - 1) * KEY_GAP;
            float gx = (PANEL_W - gridW) / 2;
            float gy = kb(220, 212);
            const auto &rows = model.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                std::vector<KeyView> line;
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const Key &k = rows[(size_t) r][(size_t) c];
                    float x = gx + (float) model.keyStart(r, c) * (KEY_UNIT + KEY_GAP);
                    float w = (float) k.span * KEY_UNIT + (float) (k.span - 1) * KEY_GAP;
                    KeyView v;
                    v.bg = ui::box(panel, FloatRect(x, gy + (float) r * (KEY_H + KEY_GAP), w, KEY_H),
                                   theme::surfaceElevated(), 12);
                    bool special = k.action != KeyAction::Char;
                    v.label = ui::label(v.bg, "", special ? theme::LABEL : theme::BODY, 0,
                                        ui::Label::centerOffset(special ? theme::LABEL : theme::BODY, KEY_H),
                                        ui::Weight::SemiBold);
                    v.label->setAlign(ui::Align::Center, w);
                    if (special) {
                        // translated key names ("BÜYÜK HARF") may be longer than the English ones
                        v.label->setText(model.label(k));
                        if (v.label->width() > w - 16) {
                            v.label->setCharSize(theme::CAPTION - 2);
                            v.label->setPosition(0, ui::Label::centerOffset(theme::CAPTION - 2, KEY_H));
                        }
                        v.label->setMaxWidth(w - 12);
                    }
                    line.push_back(v);
                }
                keys.push_back(line);
            }
            below = app.top();              // as under a dialog: the page's hints give way, nothing is painted over it
            ui::HintBar::cover(below, true);
            screens::hintBar(this, {{A::Type, tr("keyboard.hint_type")},
                                    {A::TextBackspace, tr("keyboard.hint_backspace")},
                                    {A::TextSpace, tr("keyboard.hint_space")}, {A::TextShift, tr("keyboard.hint_shift")},
                                    {A::TextDone, tr("keyboard.hint_done")}, {A::Back, tr("common.cancel")}}, false);
            refresh();
        }

        ~KeyboardScreen() override { ui::HintBar::cover(below, false); }

        const C2DObject *below = nullptr;

        const char *name() const override { return "keyboard"; }

        // physical keyboard: types into the field; Enter confirms, Escape cancels, arrows move the on-screen focus
        bool handleKey(const kbd::Event &k) override {
            switch (model.applyKey(k)) {
                case KeyboardModel::KeyResult::Ok:
                    finish(true);
                    return true;
                case KeyboardModel::KeyResult::Cancel:
                    finish(false);
                    return true;
                case KeyboardModel::KeyResult::Unhandled:
                    return false;
                default:
                    refresh();
                    return true;
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                    model.move(0, -1);
                    break;
                case PadButton::Down:
                    model.move(0, 1);
                    break;
                case PadButton::Left:
                    model.move(-1, 0);
                    break;
                case PadButton::Right:
                    model.move(1, 0);
                    break;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    switch (model.press()) {
                        case KeyboardModel::Result::Ok:
                            finish(true);
                            return;
                        case KeyboardModel::Result::Cancel:
                            finish(false);
                            return;
                        default:
                            break;
                    }
                    break;
                case PadButton::Square:
                    model.backspace();
                    break;
                case PadButton::Triangle:
                    model.space();
                    break;
                case PadButton::L2:
                    if (!e.repeat) {
                        model.toggleShift();
                    }
                    break;
                case PadButton::R2:
                case PadButton::Options:
                    if (!e.repeat) {
                        finish(true);
                    }
                    return;
                case PadButton::Circle:
                    finish(false);
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:

        struct KeyView {
            RectangleShape *bg;
            ui::Label *label;
        };

        void finish(bool ok) {
            // pop first: if the callback opens another screen, it must land above the caller
            app.pop();
            if (ok && onDone) {
                onDone(model.text());
            }
        }

        void refresh() {
            std::string shown = password ? screens::mask(model.text()) : model.text();
            preview->setText(shown + "|");
            const auto &rows = model.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const Key &k = rows[(size_t) r][(size_t) c];
                    KeyView &v = keys[(size_t) r][(size_t) c];
                    bool focused = r == model.focusRow() && c == model.focusCol();
                    bool active = k.action == KeyAction::Shift && model.shift();
                    v.label->setText(model.label(k));
                    Color bg = focused ? focusedKey() : active ? theme::accentMuted()
                                                                  : k.action == KeyAction::Ok ? theme::accentMuted()
                                                                  : k.action == KeyAction::Char ? theme::surfaceElevated()
                                                                  : theme::cardHover();
                    v.bg->setFillColor(bg);
                    v.bg->setOutlineThickness(0);
                    v.label->setColor(focused ? theme::textOnLight() : theme::textPrimary());
                }
            }
        }

        KeyboardModel model;
        bool password;
        std::function<void(const std::string &)> onDone;
        ui::Label *preview = nullptr;
        std::vector<std::vector<KeyView>> keys;
    };

    class DialogScreen : public Screen {

    public:

        DialogScreen(App &a, const std::string &title, const std::string &message,
                     const std::vector<std::string> &buttons, std::function<void(int)> choice, bool destructive)
                : Screen(a, true), onChoice(std::move(choice)) {
            build(title, message, buttons, destructive);
        }

        ~DialogScreen() override { ui::HintBar::cover(below, false); }

        const char *name() const override { return "dialog"; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Left && focus > 0) {
                focus--;
            } else if (e.button == PadButton::Right && focus + 1 < (int) btns.size()) {
                focus++;
            } else if (e.button == PadButton::Cross && !e.repeat) {
                int chosen = focus;
                auto cb = onChoice;
                app.pop();
                if (cb) {
                    cb(chosen);
                }
                return;
            } else if (e.button == PadButton::Circle) {
                auto cb = onChoice;
                app.pop();
                if (cb) {
                    cb(-1);
                }
                return;
            }
            refresh();
        }

    private:

        void build(const std::string &title, const std::string &message, const std::vector<std::string> &buttons, bool destructive) {
            namespace M = ui2::modal;
            auto *head = new ui::Label(title, theme::TITLE, ui::Weight::SemiBold, theme::textStrong());
            auto *text = new ui::Label(message, theme::BODY, ui::Weight::Regular, theme::textSecondary());
            for (const std::string &b: buttons) {
                btns.push_back(new ui::Button(b, FloatRect(0, 0, 160, M::BUTTON_H)));
            }
            float across = -M::BUTTON_GAP;
            for (auto *b: btns) {
                across += b->fitWidth(140, 1200) + M::BUTTON_GAP;
            }
            const float w = std::min(1500.0f, std::max({M::DIALOG_W, across + 2 * M::PAD, message.size() > 260 ? M::DIALOG_W + 200 : 0}));
            head->setMaxWidth(w - 2 * M::PAD);
            head->setMaxLines(2);
            text->setMaxWidth(w - 2 * M::PAD);
            text->setMaxLines(9);
            const float textY = 52 + head->height() + 16, textH = message.empty() ? 0 : text->height() + 24;
            const float buttonsY = textY + textH + 20, h = buttonsY + M::BUTTON_H + 52;
            auto *panel = ui::box(this, FloatRect(std::round((theme::SCREEN_W - w) / 2), std::round((theme::SCREEN_H - h) / 2), w, h),
                                  theme::surface(), theme::corner());
            head->setPosition(M::PAD, 52);
            text->setPosition(M::PAD, textY);
            panel->add(head);
            panel->add(text);
            float x = M::PAD;
            for (size_t i = 0; i < btns.size(); i++) {
                btns[i]->setDanger(destructive && i == btns.size() - 1);
                btns[i]->setPosition(x, buttonsY);
                x += btns[i]->getSize().x + M::BUTTON_GAP;
                panel->add(btns[i]);
            }
            below = app.top();                  // its hints give way to the dialog's: nothing is painted over the page
            ui::HintBar::cover(below, true);
            screens::hintBar(this, {{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}}, false);
            refresh();
        }

        const C2DObject *below = nullptr;

        void refresh() {
            for (size_t i = 0; i < btns.size(); i++) {
                btns[i]->setFocused((int) i == focus);
            }
        }

        std::function<void(int)> onChoice;
        std::vector<ui::Button *> btns;
        int focus = 0;
    };
}

namespace {

    // Options menus: a list in a panel on the right, over a dimmed screen
    class MenuScreen : public Screen, public ui::ListView::Adapter {

    public:

        MenuScreen(App &a, const std::string &title, std::vector<std::string> opts, int checkedIndex,
                   std::function<void(int)> choice, std::vector<std::string> extra)
                : Screen(a, true), options(std::move(opts)), details(std::move(extra)), checked(checkedIndex),
                  onChoice(std::move(choice)) {
            namespace M = ui2::modal;
            auto *panel = ui::box(this, FloatRect(M::MENU_X, 0, theme::SCREEN_W - M::MENU_X, theme::SCREEN_H), theme::surface(), 0);
            auto *t = ui::label(panel, title, theme::HEADING, M::MENU_TEXT_X, 58, ui::Weight::SemiBold, theme::textStrong());
            t->setMaxWidth(M::MENU_W - 48);
            t->setMaxLines(2);
            list = new ui::ListView(FloatRect(24, M::MENU_LIST_Y, M::MENU_W + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP, 9 * 84 - 6), 78, 6, this);
            panel->add(list);
            auto *hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setPosition(M::MENU_TEXT_X, ui2::hints::Y);
            hints->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.close")}});
            panel->add(hints);
            list->setSelected(checked >= 0 ? checked : 0);
        }

        const char *name() const override { return "menu"; }

        Arrival arrival() const override { return Arrival::Panel; }

        int count() override { return (int) options.size(); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h);
            r.check = ui::label(r.bg, "", theme::BODY, 20, ui::Label::centerOffset(theme::BODY, h), ui::Weight::SemiBold,
                                theme::accentText());
            r.name = ui::label(r.bg, "", theme::BODY, 56, ui::Label::centerOffset(theme::BODY, h));
            r.name->setMaxWidth(w - 56 - 24);
            r.detail = ui::label(r.bg, "", theme::CAPTION, 56, ui::Label::centerOffset(theme::BODY, h) + 22,
                                 ui::Weight::Regular, theme::textMuted());
            r.detail->setMaxWidth(w - 56 - 24);
            r.check->setPosition(w - 44, r.check->getPosition().y);
            r.name->setMaxWidth(w - 44 - 60);
            r.detail->setMaxWidth(w - 44 - 60);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            bool hasDetail = i < (int) details.size() && !details[(size_t) i].empty();
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                r.check->setText(i == checked ? "\xE2\x9C\x93" : "");
                r.name->setText(options[(size_t) i]);
                r.name->setPosition(56, ui::Label::centerOffset(theme::BODY, 84) - (hasDetail ? 12 : 0));
                r.name->setPosition(ui2::ROW_TEXT_X, ui::Label::centerOffset(theme::BODY, 78) - (hasDetail ? 15 : 0));
                r.detail->setPosition(ui2::ROW_TEXT_X, r.detail->getPosition().y);
                r.detail->setText(hasDetail ? details[(size_t) i] : "");
                r.name->setColor(focused ? theme::textStrong() : theme::textPrimary());
                r.name->setWeight(focused ? ui::Weight::SemiBold : ui::Weight::Regular);
                r.bg->setState(focused);
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    return;
                case PadButton::Down:
                    list->moveSelection(1);
                    return;
                case PadButton::Cross:
                case PadButton::Circle:
                case PadButton::Options: {
                    if (e.repeat) {
                        return;
                    }
                    int chosen = e.button == PadButton::Cross ? list->selected() : -1;
                    auto cb = onChoice;
                    app.pop();   // first: a callback may open another screen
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
            ui::Label *detail;
        };

        std::vector<std::string> options;
        std::vector<std::string> details;
        int checked;
        std::function<void(int)> onChoice;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {

    Screen *makeMenu(App &app, const std::string &title, const std::vector<std::string> &options, int checked,
                     std::function<void(int)> onChoice, const std::vector<std::string> &details) {
        return new MenuScreen(app, title, options, checked, std::move(onChoice), details);
    }

    Screen *makeKeyboard(App &app, const std::string &title, const std::string &initial, bool password,
                         std::function<void(const std::string &)> onDone) {
        return new KeyboardScreen(app, title, initial, password, std::move(onDone));
    }

    Screen *makeDialog(App &app, const std::string &title, const std::string &message,
                       const std::vector<std::string> &buttons, std::function<void(int)> onChoice, bool destructive) {
        return new DialogScreen(app, title, message, buttons, std::move(onChoice), destructive);
    }
}
