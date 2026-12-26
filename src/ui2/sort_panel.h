// The order of a list, chosen in one place (Films, Series): every order the list's data allows is one row with its
// direction beside it. Cross chooses it, Left / Right (or Cross once more) turns the direction; the posters beside the
// panel follow at once, the panel stays until it is closed. Below: refreshing the list, and what is known about it.

#ifndef PS4IPTV_UI2_SORT_PANEL_H
#define PS4IPTV_UI2_SORT_PANEL_H

#include <functional>
#include <string>
#include <vector>

#include "moves.h"
#include "sort_orders.h"
#include "../platform/input.h"
#include "../ui/components.h"
#include "../ui/widgets.h"

namespace ui2 {

    class SortPanel : public Appear, public ui::ListView::Adapter {
    public:
        struct Actions {
            std::function<void(iptv::SortMode)> sort;
            std::function<void()> refresh, info, closed;
        };

        SortPanel(c2d::C2DObject *parent, const std::string &title, Actions actions);

        void open(const iptv::SortSupport &support, iptv::ContentType type, iptv::SortMode current);

        void close();

        bool isOpen() const { return opened; }

        void handle(const InputEvent &e);

        int count() override { return (int) orders.size() + 2; }

        c2d::C2DObject *createRow(float w, float h) override;

        void bindRow(c2d::C2DObject *row, int index, bool selected, bool focused) override;

    private:
        struct Row {
            ui::RowFrame *frame;
            ui::Label *name, *way, *check;
            c2d::RectangleShape *rule;
        };

        int wayOf(int order) const;     // 0 / 1; -1: the list is not in this order

        void choose(int order, bool turn);

        Actions actions;
        std::vector<Order> orders;
        iptv::SortMode mode = iptv::SortMode::Provider;
        std::vector<Row> rows;
        ui::ListView *list = nullptr;
        bool opened = false;
    };
}

#endif // PS4IPTV_UI2_SORT_PANEL_H
