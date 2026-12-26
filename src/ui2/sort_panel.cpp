#include <algorithm>

#include "geometry.h"
#include "parts.h"
#include "sort_panel.h"
#include "../i18n/i18n.h"

using namespace c2d;
using iptv::SortMode;

namespace ui2 {

    namespace S = sorting;

    SortPanel::SortPanel(C2DObject *parent, const std::string &title, Actions a)
            : Appear(FloatRect(S::X, S::Y, S::W, 100), 0, -14), actions(std::move(a)) {
        setFillColor(theme::surface());
        setCornersRadius(theme::corner());
        setCornerPointCount(4);
        ui::label(this, title, theme::BODY, S::PAD + ROW_TEXT_X, S::PAD + ui::Label::centerOffset(theme::BODY, S::TITLE_H), ui::Weight::SemiBold, theme::textSecondary());
        parent->add(this);
        show(this, false);
    }

    void SortPanel::open(const iptv::SortSupport &support, iptv::ContentType type, SortMode current) {
        orders = ordersOf(support, type);
        mode = current;
        if (list != nullptr) {
            remove(list);
            delete list;
            rows.clear();
        }
        const float h = (float) count() * (S::ROW + S::GAP) - S::GAP;
        // the list keeps the scroll bar's room at its right; the panel ends before it
        list = new ui::ListView(FloatRect(S::PAD, S::PAD + S::TITLE_H, S::W - 2 * S::PAD + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP, h), S::ROW, S::GAP, this);
        add(list);
        setSize(S::W, 2 * S::PAD + S::TITLE_H + h);
        int at = 0;
        for (int i = 0; i < (int) orders.size(); i++) {
            at = wayOf(i) >= 0 ? i : at;
        }
        list->setSelected(at);
        list->setFocused(true);
        opened = true;
        setShown(true);
    }

    void SortPanel::close() {
        if (!opened) {
            return;
        }
        opened = false;
        setShown(false);
        actions.closed();
    }

    int SortPanel::wayOf(int i) const {
        const Order &o = orders[(size_t) i];
        return o.modes[0] == mode ? 0 : o.modes[1] == mode ? 1 : -1;
    }

    void SortPanel::choose(int i, bool turn) {
        const Order &o = orders[(size_t) i];
        const int way = wayOf(i);
        if (way >= 0 && !(turn && o.turns())) {
            return;
        }
        mode = o.modes[way < 0 ? 0 : 1 - way];
        list->reload();
        actions.sort(mode);
    }

    void SortPanel::handle(const InputEvent &e) {
        const int at = list->selected(), n = (int) orders.size();
        switch (e.button) {
            case PadButton::Up:
            case PadButton::Down:
                list->moveSelection(e.button == PadButton::Up ? -1 : 1);
                return;
            case PadButton::Left:
            case PadButton::Right:
                if (!e.repeat && at < n && orders[(size_t) at].turns()) {
                    choose(at, true);
                }
                return;
            case PadButton::Cross:
                if (e.repeat) {
                    return;
                }
                if (at < n) {
                    choose(at, true);
                    return;
                }
                close();
                (at == n ? actions.refresh : actions.info)();
                return;
            case PadButton::Circle:
            case PadButton::Options:
                if (!e.repeat) {
                    close();
                }
                return;
            default:
                return;
        }
    }

    C2DObject *SortPanel::createRow(float w, float h) {
        Row r;
        r.frame = new ui::RowFrame(w, h);
        const float y = ui::Label::centerOffset(theme::BODY, h);
        r.name = ui::label(r.frame, "", theme::BODY, ROW_TEXT_X, y);
        r.way = ui::label(r.frame, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, h) + 1);
        r.way->setAlign(ui::Align::Right, w - S::CHECK);
        r.check = ui::label(r.frame, "\xE2\x9C\x93", theme::BODY, w - S::CHECK + 16, y, ui::Weight::SemiBold, theme::accentText());
        r.rule = ui::box(r.frame, FloatRect(0, -S::GAP / 2 - 1, w, 1), theme::divider(), 0);
        rows.push_back(r);
        return r.frame;
    }

    void SortPanel::bindRow(C2DObject *row, int index, bool, bool focused) {
        for (Row &r: rows) {
            if (r.frame != row) {
                continue;
            }
            const int n = (int) orders.size();
            const bool order = index < n;
            const int way = order ? wayOf(index) : -1;
            const Order *o = order ? &orders[(size_t) index] : nullptr;
            r.frame->setState(focused);
            r.name->setText(order ? o->name : i18n::tr(index == n ? "browse.refresh" : "browse.catalog_info"));
            r.name->setWeight(focused || way >= 0 ? ui::Weight::SemiBold : ui::Weight::Regular);
            r.name->setColor(focused || way >= 0 ? theme::textStrong() : theme::textSecondary());
            const std::string text = order ? o->ways[way < 0 ? 0 : way] : "";
            const bool turns = order && focused && o->turns() && way >= 0;
            r.way->setText(turns ? "\xE2\x80\xB9  " + text + "  \xE2\x80\xBA" : text);
            r.way->setColor(way >= 0 ? theme::textPrimary() : theme::textMuted());
            r.name->setMaxWidth(r.frame->getSize().x - ROW_TEXT_X - S::CHECK - (text.empty() ? 0 : r.way->width() + 20));
            show(r.check, way >= 0);
            show(r.rule, index == n);
        }
    }
}
