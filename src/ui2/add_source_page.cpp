// Adding a source (V7 Final r2): the kinds of source in a list. It is also the first page of a console without sources;
// there Local Media and the downloads, which need no source, are in the list as well.

#include "parts.h"
#include "../app/app.h"
#include "../screens/common.h"

using namespace c2d;
using namespace iptv;

namespace ui2 {

    namespace {
        class AddSourcePage : public Screen, public ui::ListView::Adapter {
        public:
            AddSourcePage(App &a, bool isFirst) : Screen(a), first(isFirst) {
                ui::background(this);
                const float x = layout::SAFE_X, top = first ? 170 : 50;
                if (first) {
                    auto *mark = new ui::BrandMark(68);
                    mark->setPosition(x, 70);
                    add(mark);
                }
                ui::label(this, tr(first ? "onboarding.welcome" : "source.add_title"), theme::TITLE, x, top, ui::Weight::SemiBold, theme::textStrong());
                auto *text = ui::label(this, tr("ui2.add_source_text"), theme::BODY, x, top + 66, ui::Weight::Regular, theme::textSecondary());
                text->setMaxWidth(layout::SAFE_RIGHT - x);
                using T = SourceType;
                entries = {{Pict::Source, "source.type_stremio_short", "stremio.sign_in_sub", [](App &b) { screens::openStremio(b); }},
                           {Pict::LiveTv, "source.type_xtream", "source.type_xtream_detail", [](App &b) { b.push(screens::makeProfileEdit(b, Profile())); }},
                           {Pict::List, "source.type_m3u", "source.type_m3u_detail", [](App &b) { b.push(screens::makePlaylistEdit(b, of(T::M3u))); }},
                           {Pict::Disc, "source.type_stalker", "source.type_stalker_detail", [](App &b) { b.push(screens::makeProfileEdit(b, of(T::Stalker))); }},
                           {Pict::Net, "source.type_jellyfin", "source.type_jellyfin_detail", [](App &b) { b.push(screens::makeProfileEdit(b, of(T::Jellyfin))); }}};
                if (first) {
                    entries.push_back({Pict::Folder, "home.local_media", "ui2.local_places", [](App &b) { b.push(screens::makeLocalMedia(b)); }});
                    if (!app.downloads().items().empty()) {
                        entries.push_back({Pict::Download, "home.downloads", "", [](App &b) { b.push(screens::makeDownloads(b)); }});
                    }
                }
                list = new ui::ListView(FloatRect(x, first ? 300 : 200, 1240 + 22, 7 * 96 - 4), 92, 4, this);
                add(list);
                list->setFocused(true);
                screens::hintBar(this, {{A::Confirm, tr("common.select")}, {A::Back, tr(first ? "common.exit" : "common.back")}});
            }

            const char *name() const override { return first ? "onboarding" : "source-chooser"; }

            void onResume() override { list->reload(); }

            int count() override { return (int) entries.size(); }

            C2DObject *createRow(float w, float h) override { return new ManageRow(w, h); }

            void bindRow(C2DObject *row, int i, bool, bool focused) override {
                const Entry &e = entries[(size_t) i];
                static_cast<ManageRow *>(row)->set(e.icon, tr(e.name), *e.text ? tr(e.text) : "", "", focused);
            }

            void handleInput(const InputEvent &e) override {
                if (e.button == PadButton::Up || e.button == PadButton::Down) {
                    list->moveSelection(e.button == PadButton::Up ? -1 : 1);
                } else if (e.repeat) {
                    return;
                } else if (e.button == PadButton::Cross) {
                    const auto open = entries[(size_t) list->selected()].open;
                    App &a = app;
                    if (!first) {
                        a.pop();         // as the present chooser: Back in the form leads to the sources
                    }
                    open(a);
                } else if (e.button == PadButton::Circle && !first) {
                    app.pop();
                } else if (e.button == PadButton::Circle) {
                    App &a = app;
                    a.push(screens::makeDialog(a, tr("app.exit_title"), "", {tr("common.cancel"), tr("common.exit")}, [&a](int c) {
                        if (c == 1) {
                            a.quit();
                        }
                    }));
                }
            }

        private:
            using Pict = ui::Pict;

            struct Entry {
                Pict icon;
                const char *name, *text;
                void (*open)(App &);
            };

            static Profile of(SourceType type) {
                Profile p;
                p.type = type;
                return p;
            }

            bool first;
            std::vector<Entry> entries;
            ui::ListView *list;
        };
    }
}

Screen *screens::makeOnboarding(App &app) { return new ui2::AddSourcePage(app, true); }

Screen *screens::makeSourceChooser(App &app) { return new ui2::AddSourcePage(app, false); }
