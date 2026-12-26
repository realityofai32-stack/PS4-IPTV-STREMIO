#include <cmath>

#include "side_menu.h"
#include "geometry.h"
#include "parts.h"
#include "shapes.h"
#include "../i18n/i18n.h"
#include "../ui/components.h"
#include "../ui/widgets.h"

using namespace c2d;

namespace ui2 {

    SideMenu::SideMenu() : RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H)) {
        setFillColor(theme::none());
        make();
    }

    void SideMenu::recolour() {
        for (C2DObject *c: std::vector<C2DObject *>(getChilds())) {
            remove(c);
            delete c;
        }
        items.clear();
        built.clear();
        list = nullptr;
        drawnOpen = -1;
        shown = visible = false;
        slide.snap(0);
        make();
    }

    // everything in the theme's colours: made again when it changes, the menu itself stays
    void SideMenu::make() {
        // the page's own hints give way to the menu's while it is open
        foot = new ui::Ground(FloatRect(menu::W, layout::HINTS_RULE_Y, theme::SCREEN_W - menu::W,
                                       theme::SCREEN_H - layout::HINTS_RULE_Y));
        add(foot);
        hints = new ui::HintBar();
        hints->setOwner(this);
        hints->setPosition(menu::HINTS_X, ui2::hints::Y);
        add(hints);
        // the page steps back while the menu is open; the menu ends softly, without a hard cut through the page's words
        veil = ui::box(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), theme::none(), 0);
        soft = ui::groundFade(this, FloatRect(0, 0, menu::SOFT, theme::SCREEN_H), ui::Edge::Left, 0);
        remove(hints);
        add(hints);
        panel = new ui::ClipPanel(FloatRect(0, 0, menu::STRIP_W, theme::SCREEN_H));   // grows over the page's strip
        add(panel);
        panel->add(new ui::Ground(FloatRect(0, 0, menu::W, theme::SCREEN_H)));
        edge = hairline(panel, menu::STRIP_W - 1);
        auto *mark = new ui::BrandMark(header::MARK_W / ui::BrandMark::ASPECT);
        mark->setPosition(header::MARK_X, std::round(header::MIDDLE - header::MARK_W / ui::BrandMark::ASPECT / 2));
        panel->add(mark);
        plate = ui::box(panel, FloatRect(menu::PLATE_X, 0, menu::PLATE_W, menu::ITEM_H), theme::focus(), theme::corner());
        slash = ui2::slash(panel, menu::SLASH_X, 0);
        setVisibility(Visibility::Hidden);
    }

    float SideMenu::itemY(int i) const { return menu::itemY(i, tabCount, (int) built.size(), lastApart); }

    void SideMenu::build(const std::vector<Entry> &entries, int tabs, bool sourceLast) {
        built = entries;
        tabCount = tabs;
        lastApart = sourceLast;
        items.clear();
        if (list != nullptr) {
            panel->remove(list);
            delete list;
        }
        list = ui::box(panel, FloatRect(0, 0, menu::W, theme::SCREEN_H), theme::none(), 0);
        for (int i = 0; i < (int) built.size(); i++) {
            const Entry &e = built[(size_t) i];
            const float y = itemY(i);
            Item it;
            it.icon = new ui::Pictogram(e.icon, menu::ICON, theme::textMuted());
            it.icon->setPosition(menu::ICON_X, y + (menu::ITEM_H - menu::ICON) / 2);
            list->add(it.icon);
            const float right = menu::PLATE_X + menu::PLATE_W - 16;
            const float textY = y + ui::Label::centerOffset(theme::BODY, menu::ITEM_H);
            it.note = ui::label(list, e.note, theme::LABEL, 0, y + ui::Label::centerOffset(theme::LABEL, menu::ITEM_H),
                                ui::Weight::Regular, theme::textSecondary());
            it.note->setAlign(ui::Align::Right, right);
            it.text = ui::label(list, e.text, theme::BODY, menu::TEXT_X, textY, ui::Weight::SemiBold, theme::textMuted());
            it.text->setMaxWidth(right - menu::TEXT_X - (e.note.empty() ? 0 : it.note->width() + 16));
            items.push_back(it);
        }
    }

    void SideMenu::colour(int i) {
        if (i < 0 || i >= (int) items.size()) {
            return;
        }
        const Color c = i == at || i == page ? theme::textStrong() : theme::textMuted();
        items[(size_t) i].icon->setColor(c);
        items[(size_t) i].text->setColor(c);
    }

    void SideMenu::open(const std::vector<Entry> &entries, int tabs, bool sourceLast, int current, int focusAt, double now) {
        if (entries != built || tabs != tabCount || sourceLast != lastApart) {
            build(entries, tabs, sourceLast);
        }
        page = current;
        at = std::max(0, std::min(focusAt, (int) items.size() - 1));
        for (int i = 0; i < (int) items.size(); i++) {
            colour(i);
        }
        if (!shown) {
            glide.snap(itemY(at));
        }
        slash->setVisibility(page >= 0 ? Visibility::Visible : Visibility::Hidden);
        slash->setPosition(menu::SLASH_X, itemY(std::max(0, page)) + menu::SLASH_Y);
        hints->setHints({{actions::Action::Confirm, i18n::tr("common.open")},
                         {actions::Action::Tabs, i18n::tr("ui2.menu.switch")},
                         {actions::Action::Back, i18n::tr("common.close")}});
        shown = true;
        foot->setVisibility(Visibility::Visible);
        hints->setVisibility(Visibility::Visible);
        setVisibility(Visibility::Visible);
        visible = true;
        slide.go(1, now, PANEL, ui::smoothScrolling());
        last = now;
        tick(now);
    }

    void SideMenu::close(double now, bool atOnce) {
        shown = false;
        foot->setVisibility(Visibility::Hidden);
        hints->setVisibility(Visibility::Hidden);
        slide.go(0, now, PANEL, !atOnce && ui::smoothScrolling());
        tick(now);
    }

    void SideMenu::focus(int index) {
        const int to = std::max(0, std::min(index, (int) items.size() - 1));
        if (to != at) {
            const int before = at;
            at = to;
            colour(before);
            colour(at);
        }
    }

    bool SideMenu::moving(double now) const {
        return visible && (!slide.settled(now) || !glide.settled(itemY(at)));
    }

    bool SideMenu::tick(double now) {
        if (!visible) {
            return false;
        }
        const float open = slide.value(now);
        const float w = std::round(menu::STRIP_W + (menu::W - menu::STRIP_W) * open);
        const float target = built.empty() ? 0 : itemY(at);
        if (ui::smoothScrolling()) {
            glide.step(target, now - last, Follow::FOCUS, 1.6f * menu::PITCH, 0.3f);
        } else {
            glide.snap(target);
        }
        last = now;
        const float y = std::round(glide.pos);
        const bool moved = w != panel->getSize().x || y != plate->getPosition().y;
        panel->setSize(w, theme::SCREEN_H);
        edge->setPosition(w - 1, 0);
        if (open != drawnOpen) {
            drawnOpen = open;
            veil->setFillColor(theme::withAlpha(theme::background(), (uint8_t) std::lround(150 * open)));
            if (auto *lit = dynamic_cast<ui::Ground *>(soft)) {
                lit->setPosition(w, 0);
                lit->setOpacity(open);
            } else {
                ui::refade(soft, FloatRect(w, 0, menu::SOFT, theme::SCREEN_H), theme::withAlpha(theme::background(), (uint8_t) std::lround(255 * open)), ui::Edge::Left);
            }
        }
        plate->setFillColor(faded(theme::focus(), open));
        plate->setPosition(menu::PLATE_X, y);
        if (!shown && slide.settled(now)) {
            setVisibility(Visibility::Hidden);
            visible = false;
            return true;
        }
        return moved;
    }
}
