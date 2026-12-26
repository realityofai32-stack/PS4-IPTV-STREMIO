// NG28-FIX1: the source selector (screens::makeSourceSwitcher), opened from the source chip in Home's navigation.
//
//                                                  ┌──────────────────────────────────────┐
//                                                  │ Switch source                        │
//                                                  │ Favorites and history stay with each │
//                                                  │ (E)  Ev                            ✓ │
//                                                  │      Xtream · tv.example.com         │
//                                                  │ (S)  Stremio                         │
//                                                  │      Stremio · Signed in as …        │
//                                                  │ (⚙)  Manage sources                  │
//                                                  └──────────────────────────────────────┘
//
// A narrow glass sheet over Home (Home stays below it, nothing reloads while it is open). The list is
// app/source_switch.h: every saved source the user opens, the Stremio account as ONE source, never its add-ons.
// X on the active source closes the sheet; on another one it becomes the active source and opens through the
// connect screen (the previous session's late answers are ignored, its requests cancelled), which offers to go back
// to this one if it cannot be opened. The last row opens Settings > Sources (add, edit, delete).

#include "common.h"
#include "../app/source_switch.h"
#include "../platform/log.h"

#include "../ui2/parts.h"

using namespace c2d;

namespace {

    class SourceSwitcher : public Screen, public ui::ListView::Adapter {
    public:
        explicit SourceSwitcher(App &a) : Screen(a, true) {
            load();
            namespace M = ui2::modal;
            auto *panel = ui::box(this, FloatRect(M::MENU_X, 0, theme::SCREEN_W - M::MENU_X, theme::SCREEN_H), theme::surface(), 0);
            auto *head = ui::label(panel, tr("switch.title"), theme::HEADING, M::MENU_TEXT_X, 58, ui::Weight::SemiBold, theme::textStrong());
            head->setMaxWidth(M::MENU_W - 48);
            auto *more = ui::label(panel, tr("switch.note"), theme::LABEL, M::MENU_TEXT_X, 112, ui::Weight::Regular, theme::textSecondary());
            more->setMaxWidth(M::MENU_W - 72);
            more->setMaxLines(3);
            const float top = 112 + more->height() + 26;
            list = new ui::ListView(FloatRect(24, top, M::MENU_W + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP,
                                              std::floor((layout::CONTENT_BOTTOM - top) / 104) * 104 - 6), 98, 6, this);
            panel->add(list);
            auto *bar = new ui::HintBar();
            bar->setOwner(this);
            bar->setSize(M::MENU_W, layout::HINTS_H);
            bar->setPosition(M::MENU_TEXT_X, ui2::hints::Y);
            bar->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}});
            panel->add(bar);
            list->setFocused(true);
            list->setSelected(sourceswitch::activeIndex(entries));
        }

        const char *name() const override { return "source-switcher"; }

        Arrival arrival() const override { return Arrival::Panel; }      // at the right edge

        int count() override { return (int) entries.size() + 1; }   // + Manage sources

        C2DObject *createRow(float w, float h) override {
            return new ui2::ManageRow(w, h);
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            auto *row = static_cast<ui2::ManageRow *>(obj);
            if (i >= (int) entries.size()) {
                row->set(ui2::sectionIcon(screens::Section::Settings), tr("switch.manage"), tr("switch.manage_detail"), "", focused);
            } else {
                const sourceswitch::Entry &e = entries[(size_t) i];
                row->set(ui2::sourceIcon(e.type), e.name, detailOf(e), e.active ? "\xE2\x9C\x93" : "", focused);
                row->setStateColor(theme::accentText());
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down:
                    list->moveSelection(e.button == PadButton::Up ? -1 : 1);
                    break;
                case PadButton::Cross:
                    if (!e.repeat) {
                        choose(list->selected());
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        app.pop();
                    }
                    return;
                default:
                    return;
            }
            redraw();
        }

    private:
        struct Row {
            ui::RowFrame *bg;
            CircleShape *mark;
            ui::Label *letters, *title, *detail, *check;
            ui::Pictogram *gear;
        };

        void load() {
            const iptv::Profile *active = app.profiles().active();
            activeId = active ? active->id : "";
            entries = sourceswitch::entries(app.profiles().profiles(), activeId);
        }

        // the kind of source; the Stremio source: the account and its add-ons in one (no account name: it may be an
        // e-mail address, and the sheet is shown on a TV)
        static std::string detailOf(const sourceswitch::Entry &e) {
            if (e.stremio) {
                return tr(e.signedIn ? "switch.stremio_account" : "switch.stremio_console");
            }
            return screens::sourceTypeName(e.type);
        }

        void choose(int i) {
            if (i >= (int) entries.size()) {
                app.replaceAll(screens::makeProfiles(app));   // add, edit or delete sources
                return;
            }
            const std::string id = entries[(size_t) i].id;
            switch (sourceswitch::choose(entries, activeId, id)) {
                case sourceswitch::Action::Stay:
                    app.pop();
                    return;
                case sourceswitch::Action::Gone:
                    break;
                case sourceswitch::Action::Switch: {
                    const iptv::Profile *p = app.profiles().find(id);
                    if (!p || !sourceswitch::listed(*p)) {
                        break;   // deleted or changed meanwhile: the list is read again
                    }
                    LOG_I("source", "switching the active source from Home (%s)", iptv::sourceTypeKey(p->type));
                    const iptv::Profile next = *p;
                    const std::string previous = activeId;
                    app.profiles().setActive(next.id);
                    app.profiles().save();
                    app.replaceAll(screens::makeConnect(app, next, previous));
                    return;
                }
            }
            load();
            list->reload();
            list->setSelected(std::min(list->selected(), count() - 1));
            redraw();
        }

        std::vector<sourceswitch::Entry> entries;
        std::string activeId;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {
    Screen *makeSourceSwitcher(App &app) {
        return new SourceSwitcher(app);
    }
}
