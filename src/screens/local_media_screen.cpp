// Local Media: the console's own storage as a simple media browser (media/local_media.h). The first level lists the
// storage that can be opened right now (internal /data, USB drives); folders and playable files follow, folders
// first. A file plays in the movie player (same backend, tracks, subtitles, subtitle style, aspect / crop / zoom,
// Options panel), outside every source: nothing goes to history, Continue Watching, favorites or search.
//
// An optical disc the app can read (localmedia::probeDiscs; whether a data disc is visible to an app at all is up to
// the console) is listed after the USB drives and browsed the same way; a protected Blu-ray movie is not opened (it
// plays only in the console's own Blu-ray player).
//
// Cross opens a folder / plays a file, Circle goes one folder up (from the storage list: back), Triangle reads the
// folder again (a USB drive plugged in meanwhile appears in the storage list). When no USB drive can be opened, the
// storage list says whether nothing is mounted or a drive is there but not readable (Cross on that row scans again);
// every scan logs each path's access (localmedia::probeRoots).
//
// NEXT1 P8: network shares (SMB2 / SMB3: a Windows shared folder, a NAS) follow the storage: one row per saved server
// and "Add network share" (screens/network_share_screen.cpp). A server without a share lists its shares first. Every
// network request runs on a worker (media/network_media.h) while the list says it is connecting; Circle while it
// waits goes back and the request is cancelled. A file plays through "v7smb://" (smb/mpv_bridge.h) with the network's
// buffering, keeps its position under the same identity as on a drive, and its subtitle files are loaded. Options on
// a server's row: edit or remove it.

#include "common.h"
#include "../core/format.h"
#include "../downloads/download_model.h"
#include "../media/local_media.h"
#include "../media/network_media.h"
#include "../platform/clock.h"
#include "../smb/mpv_bridge.h"
#include "../storage/smb_store.h"
#include "../platform/log.h"
#include "../platform/system_info.h"

#include "../ui2/parts.h"

using namespace c2d;

namespace {

    class LocalMediaScreen : public Screen, public ui::ListView::Adapter {
    public:
        explicit LocalMediaScreen(App &a) : Screen(a), formats(localmedia::ffmpegFormats()) {
            ui::background(this);
            screens::header(this, tr("localmedia.title"), "", screens::Section::Local);
            context = new screens::HeaderContext(this);
            namespace N = ui2::local;
            list = new ui::ListView(FloatRect(ui2::header::X, N::Y, N::W, N::H), N::ROW, N::ROW_GAP, this);
            empty = new ui::EmptyState(FloatRect(ui2::header::X, 360, ui2::header::W, 300));
            empty->setIcon(ui::Pict::Folder);
            add(list);
            add(empty);
            hints = screens::hintBar(this, {});
            LOG_I("localmedia", "%d playable extensions from the playback backend", (int) formats.size());
            showRoots();
        }

        ~LocalMediaScreen() override {
            netJob.cancel();
            if (net != nullptr) {
                auto b = net;
                app.jobs().submit(JobPriority::Low, "smb-close", [b](const CancelToken &) { b->close(); }, nullptr);   // i18n-exempt
            }
        }

        const char *name() const override { return "local-media"; }

        int topSection() const override { return (int) screens::Section::Local; }   // §15: L1 / R1 switch sections here
        bool atLeftEdge() const override { return true; }

        int count() override { return (int) rows.size(); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h);
            r.icon = ui::box(r.bg, FloatRect(ui2::ROW_TEXT_X + 4, (h - 36) / 2, 36, 36), theme::none(), 0);
            r.chevron = new ui::Pictogram(ui::Pict::ChevronRight, 26, theme::textMuted());
            r.chevron->setPosition(w - 56, (h - 26) / 2);
            r.bg->add(r.chevron);
            r.name = ui::label(r.bg, "", theme::BODY, 116, 0, ui::Weight::SemiBold);
            r.name->setMaxWidth(w - 116 - 90);
            r.meta = ui::label(r.bg, "", theme::LABEL, 116, 50, ui::Weight::Regular, theme::textMuted());
            r.meta->setMaxWidth(w - 116 - 90);
            views.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            for (auto &v: views) {
                if (v.bg != obj) {
                    continue;
                }
                bindItem(v, rows[(size_t) i], focused);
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
                case PadButton::L2:
                    list->moveSelection(-list->pageSize());
                    return;
                case PadButton::R2:
                    list->moveSelection(list->pageSize());
                    return;
                case PadButton::Cross:
                    if (!e.repeat && !rows.empty()) {
                        openRow(list->selected());
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        if (net == nullptr && root == nullptr && !rows.empty()
                            && rows[(size_t) list->selected()].server >= 0) {
                            serverMenu(rows[(size_t) list->selected()].server);
                        } else {
                            askAddress();
                        }
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        if (net != nullptr) {
                            netReload(list->selected());
                        } else if (root == nullptr) {
                            showRoots();
                        } else {
                            showFolder(folder, list->selected());
                        }
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        up();
                    }
                    return;
                default:
                    return;
            }
        }

    private:
        struct Item {
            std::string kind;      // "USB" / folder / file type, short
            std::string name;
            std::string meta;
            std::string path;
            bool directory = false;
            int root = -1;         // storage list: index into `roots`
            int server = -1;       // storage list: index into `servers` (a network share)
            bool addServer = false;   // storage list: "Add network share"
            bool share = false;    // a server's share list: `name` is the share
        };

        struct Row {
            ui::RowFrame *bg;
            ui::Label *kind;
            ui::Label *name;
            ui::Label *meta;
            RectangleShape *icon = nullptr;      // holds `pict`
            ui::Pictogram *pict = nullptr, *chevron = nullptr;
        };

        void bindItem(Row &v, const Item &it, bool focused) {
            const bool storage = it.root >= 0 && it.root < (int) roots.size();
            const bool opens = it.directory || it.share, dead = !opens && !it.addServer && it.path.empty();
            const ui::Pict pict = it.addServer ? ui::Pict::Plus : it.server >= 0 || it.share ? ui::Pict::Net
                                  : storage ? (roots[(size_t) it.root].usb ? ui::Pict::Usb : ui::Pict::Disc)
                                  : dead ? ui::Pict::Info : it.directory ? ui::Pict::Folder
                                  : localmedia::isStreamLink(it.name) ? ui::Pict::Link : ui::Pict::Film;
            if (v.pict == nullptr || v.pict->kind() != pict) {
                if (v.pict != nullptr) {
                    v.icon->remove(v.pict);
                    delete v.pict;
                }
                v.pict = new ui::Pictogram(pict, 36, theme::textSecondary());
                v.icon->add(v.pict);
            }
            v.pict->setColor(focused ? theme::textStrong() : theme::textSecondary());
            v.name->setText(it.name);
            v.name->setColor(focused ? theme::textStrong() : dead ? theme::textSecondary() : theme::textPrimary());
            // "MP4 · 3.4 GB"; a storage: where it is mounted
            const bool file = !opens && !dead && !it.addServer;
            v.meta->setText(storage ? it.path : file && !it.meta.empty() ? it.kind + "  \xC2\xB7  " + it.meta : !it.meta.empty() ? it.meta : it.kind);
            v.name->setPosition(120, v.meta->getText().empty() ? ui::Label::centerOffset(theme::BODY, ui2::local::ROW) : 12);
            ui2::show(v.chevron, opens);
            v.bg->setState(focused);
        }

        std::string rootName(const localmedia::Root &r) const {
            return r.usb ? tr("localmedia.usb", {std::to_string(r.number)})
                         : r.disc ? tr("localmedia.disc") : tr("localmedia.internal");
        }

        void showRoots() {
            root = nullptr;
            folder.clear();
            positions.clear();
            roots.clear();
            rows.clear();
            std::vector<localmedia::Probe> probes = localmedia::probeRoots();
            roots = localmedia::rootsFrom(probes);
            std::vector<localmedia::Probe> discProbes = localmedia::probeDiscs();
            for (const auto &d: localmedia::discsFrom(discProbes)) {
                roots.push_back(d);   // after the USB drives (the USB detection itself is unchanged)
            }
            for (size_t i = 0; i < roots.size(); i++) {
                Item it;
                it.kind = roots[i].usb ? "USB" : roots[i].disc ? tr("localmedia.kind_disc")   // i18n-exempt: USB is a proper name
                                                               : tr("localmedia.kind_storage");
                it.name = rootName(roots[i]);
                it.path = roots[i].path;
                it.directory = true;
                it.root = (int) i;
                rows.push_back(it);
            }
            // USB drives that cannot be opened: one row under the storage list saying why (Cross scans again). With
            // no storage at all the empty-state panel says it instead (noStorage).
            localmedia::UsbHint hint = localmedia::usbHint(probes);
            if (hint != localmedia::UsbHint::None && !roots.empty()) {
                Item it;
                it.kind = "USB";   // i18n-exempt: proper name
                it.name = tr(hint == localmedia::UsbHint::Denied ? "localmedia.usb_denied" : "localmedia.usb_none");
                it.meta = tr(hint == localmedia::UsbHint::Denied ? "localmedia.usb_denied_meta"
                                                                 : "localmedia.usb_none_meta");
                rows.push_back(it);
            }
            // NEXT1 P8: the saved network shares, then "Add network share"
            servers = app.shares().servers();
            for (size_t i = 0; i < servers.size(); i++) {
                Item it;
                it.kind = tr("localmedia.kind_network");
                it.name = servers[i].title();
                it.meta = smb::hostLabel(servers[i]) + (servers[i].share.empty() ? "" : " \xC2\xB7 " + servers[i].share);
                it.directory = true;
                it.server = (int) i;
                rows.push_back(it);
            }
            {
                Item it;
                it.kind = "+";   // i18n-exempt: a symbol
                it.name = tr("smb.add");
                it.meta = tr("smb.add_meta");
                it.addServer = true;
                rows.push_back(it);
            }
            // what the app sees: "missing" (nothing mounted there / not visible) vs "denied" (no permission)
            LOG_I("localmedia", "%d storage location(s) available; %s; %s", (int) roots.size(),
                  localmedia::probeSummary(probes).c_str(), localmedia::probeSummary(discProbes).c_str());
            if (hint != localmedia::UsbHint::None) {
                LOG_I("localmedia", "%s; %s; %s", localmedia::mountSummary(localmedia::mountPoints("", "/")).c_str(),
                      localmedia::mountSummary(localmedia::mountPoints("", "/mnt")).c_str(),
                      sysinfo::fileSystemView().c_str());
            }
            context->set("", "");
            context->set("", tr("ui2.local_places"));
            noStorage = false;   // the network rows are always there: no storage is said by the USB row instead
            if (roots.empty()) {
                Item it;
                it.kind = "USB";   // i18n-exempt: proper name
                it.name = tr("localmedia.no_storage");
                it.meta = tr("localmedia.usb_none_meta");
                rows.insert(rows.begin(), it);
            }
            showNoStorage();
            list->setSelected(0);
            list->reload();
            setHints();
        }

        // folder: a normalized path inside the open root
        void showFolder(const std::string &path, int select = 0) {
            localmedia::Listing l = localmedia::list(*root, path, formats);
            folder = path;
            noStorage = false;
            rows.clear();
            if (l.ok) {
                for (const auto &e: l.entries) {
                    Item it;
                    it.name = e.name;
                    it.path = e.path;
                    it.directory = e.directory;
                    if (e.directory) {
                        it.kind = tr("localmedia.kind_folder");
                    } else {
                        std::string ext = localmedia::extensionOf(e.name);
                        for (char &c: ext) {
                            c = (char) std::toupper((unsigned char) c);
                        }
                        it.kind = ext;
                        it.meta = e.size >= 0 ? dl::formatBytes(e.size) : "";
                        if (localmedia::isStreamLink(e.name)) {
                            it.kind = tr("localmedia.kind_link");   // a stream address, not a file to measure
                            it.meta.clear();
                        }
                    }
                    rows.push_back(it);
                }
            }
            // "USB 1  ·  Movies / Action"
            std::string rootPath;
            localmedia::normalize(root->path, rootPath);
            std::string inside = path.size() > rootPath.size() ? path.substr(rootPath.size() + 1) : "";
            for (size_t i = 0; i < inside.size(); i++) {
                if (inside[i] == '/') {
                    inside.replace(i, 1, " / ");
                    i += 2;
                }
            }
            context->set(rootName(*root), inside);
            if (!l.ok) {
                LOG_W("localmedia", "folder could not be opened: errno %d", l.error);
                empty->set(tr("localmedia.unreadable"), tr("localmedia.unreadable_text"));
            } else if (rows.empty()) {
                empty->set(tr("localmedia.empty"), tr("localmedia.empty_text"));
            } else {
                empty->set("", "");
            }
            list->setSelected(std::min(std::max(0, select), std::max(0, (int) rows.size() - 1)));
            list->reload();
            setHints();
        }

        void openRow(int i) {
            if (i < 0 || i >= (int) rows.size()) {
                return;
            }
            const Item it = rows[(size_t) i];
            if (net != nullptr) {
                netOpen(i, it);
                return;
            }
            if (root == nullptr && it.addServer) {
                editServer(smb::Server());
                return;
            }
            if (root == nullptr && it.server >= 0 && it.server < (int) servers.size()) {
                serverRow = i;
                net = std::make_shared<netmedia::Browser>(servers[(size_t) it.server]);
                netShare = servers[(size_t) it.server].share;
                netFolder.clear();
                positions.clear();
                app.shares().touch(servers[(size_t) it.server].id, clockx::unixNow());
                LOG_I("localmedia", "network share %d of %d opened", it.server + 1, (int) servers.size());
                netReload(0);
                return;
            }
            if (root == nullptr) {
                if (it.root < 0 || it.root >= (int) roots.size()) {
                    showRoots();   // the "no USB drive" row: look again
                    list->setSelected(i);
                    return;
                }
                if (roots[(size_t) it.root].disc && localmedia::protectedBluray(roots[(size_t) it.root])) {
                    LOG_I("localmedia", "protected Blu-ray movie disc: not opened");
                    app.toast(tr("localmedia.disc_protected"), ToastKind::Error);
                    return;
                }
                rootIndex = it.root;
                root = &roots[(size_t) rootIndex];
                std::string start;
                localmedia::normalize(root->path, start);
                showFolder(start);
                return;
            }
            if (!localmedia::within(*root, it.path)) {
                return;   // never outside the open storage
            }
            if (it.directory) {
                positions.push_back(i);
                showFolder(it.path);
                return;
            }
            play(it);
        }

        void up() {
            if (net != nullptr) {
                netUp();
                return;
            }
            if (root == nullptr) {
                app.pop();
                return;
            }
            std::string rootPath;
            localmedia::normalize(root->path, rootPath);
            if (folder == rootPath) {
                int at = rootIndex;
                showRoots();
                list->setSelected(at);
                return;
            }
            std::string parent = folder.substr(0, folder.rfind('/'));
            if (parent.empty() || !localmedia::within(*root, parent)) {
                parent = rootPath;
            }
            int select = positions.empty() ? 0 : positions.back();
            if (!positions.empty()) {
                positions.pop_back();
            }
            showFolder(parent, select);
        }

        // Open a stream address: typed with the V7 keyboard (or a USB keyboard), played in the movie player like a file
        // here (no history); the last one is offered again while this screen is open, never saved
        void askAddress() {
            // the keyboard is modal over this screen (it stays below it), like every other text field
            app.push(screens::makeKeyboard(app, tr("localmedia.open_address"), lastAddress, false,
                                           [this](const std::string &text) { playAddress(text); }));
        }

        void playAddress(const std::string &text) {
            std::string url, error;
            if (!localmedia::parseStreamLink(text, url, error)) {
                LOG_W("localmedia", "typed stream address not played: %s", error.c_str());
                app.toast(tr("localmedia.address_invalid"), ToastKind::Error);
                return;
            }
            lastAddress = url;
            screens::VodItem v;
            v.type = iptv::ContentType::Movie;
            v.id = "local:address";   // i18n-exempt: technical value (a local id: never logged)
            v.localMedia = true;
            v.streamUrl = url;
            v.title = screens::hostOf(url);
            LOG_I("localmedia", "playing a typed stream address");
            app.push(screens::makeVodPlayer(app, {v}, 0, false));
        }

        void play(const Item &it) {
            screens::VodItem v;
            v.type = iptv::ContentType::Movie;
            v.id = "local:" + it.path;   // i18n-exempt: technical value (a .strm link: never remembered)
            v.localPath = it.path;
            v.localMedia = true;
            v.extension = localmedia::extensionOf(it.name);
            if (localmedia::isStreamLink(it.name)) {
                // a .strm file: the address it holds plays (read here: a few bytes from the drive)
                std::string error;
                if (!localmedia::readStreamLink(it.path, v.streamUrl, error)) {
                    LOG_W("localmedia", "a .strm file was not played: %s", error.c_str());
                    app.toast(tr("localmedia.strm_invalid"), ToastKind::Error);
                    return;
                }
                v.extension.clear();   // the stream's container is not known yet
            }
            size_t dot = it.name.rfind('.');
            v.title = dot != std::string::npos && dot > 0 ? it.name.substr(0, dot) : it.name;
            if (!v.streamUrl.empty()) {
                LOG_I("localmedia", "playing the address of a .strm file");
                app.push(screens::makeVodPlayer(app, {v}, 0, false));
                return;
            }
            // the file's position is kept for the whole console under its resume id (the same on any USB port)
            const std::string id = localmedia::resumeId(it.path);
            if (!id.empty()) {
                v.id = id;
            }
            startWithResume(v, id.empty());
        }

        // a file of Local Media (a drive's, a network share's): Resume / Start over when it was started before
        void startWithResume(const screens::VodItem &v, bool unremembered) {
            const std::string &id = v.id;
            const HistoryEntry *p = unremembered ? nullptr : app.library().progressOf(iptv::ContentType::Movie, id);
            if (p == nullptr || !progress::inProgress(*p)) {
                LOG_I("localmedia", "starting a %s file%s", v.extension.c_str(), unremembered ? " (not remembered: unreadable)" : "");
                app.push(screens::makeVodPlayer(app, {v}, 0, false));
                return;
            }
            // started before and not finished: Resume / Start over, as for every other movie
            const std::vector<std::string> names = {tr("detail.resume", {fmt::clock(p->position)}), tr("common.start_over")};
            std::weak_ptr<bool> w = alive;
            app.push(screens::makeMenu(app, v.title, names, -1, [this, w, v](int choice) {
                if (!w.lock() || choice < 0 || choice > 1) {
                    return;
                }
                if (choice == 1) {
                    app.library().resetProgress(iptv::ContentType::Movie, v.id);   // the position goes, nothing else
                }
                LOG_I("localmedia", "starting a %s file (%s)", v.extension.c_str(), choice == 0 ? "resume" : "start over");
                app.push(screens::makeVodPlayer(app, {v}, 0, choice == 0));
            }));
        }

        void setHints() {
            if (net != nullptr) {
                hints->setHints({{A::Confirm, tr("localmedia.open_play")}, {A::Options, tr("localmedia.open_address")},
                                 {A::Refresh, tr("localmedia.refresh")}, {A::Back, tr("localmedia.up")}});
                return;
            }
            if (root == nullptr && !rows.empty() && list->selected() < (int) rows.size()
                && rows[(size_t) list->selected()].server >= 0) {
                hints->setHints({{A::Confirm, tr("common.open")}, {A::Tabs, tr("nav.sections")}, {A::Options, tr("smb.options")},
                                 {A::Refresh, tr("localmedia.rescan")}, {A::Back, tr("common.back")}});
                return;
            }
            if (root == nullptr) {
                hints->setHints({{A::Confirm, tr("common.open")}, {A::Tabs, tr("nav.sections")}, {A::Options, tr("localmedia.open_address")},
                                 {A::Refresh, tr("localmedia.rescan")}, {A::Back, tr("common.back")}});
            } else {
                hints->setHints({{A::Confirm, tr("localmedia.open_play")}, {A::Options, tr("localmedia.open_address")},
                                 {A::Refresh, tr("localmedia.refresh")},
                                 {A::Back, tr("localmedia.up")}});
            }
        }

        // the storage list with no location: "Connect a USB drive and press {key}"
        void showNoStorage() {
            empty->set(noStorage ? tr("localmedia.no_storage") : "",
                       noStorage ? tr("localmedia.no_storage_text", {screens::keyName(A::Refresh)}) : "");
        }

        void onInputDeviceChanged() override {
            if (noStorage) {
                showNoStorage();
            }
        }

        // ---- NEXT1 P8: network shares ----

        void serverMenu(int index) {
            if (index < 0 || index >= (int) servers.size()) {
                return;
            }
            const smb::Server s = servers[(size_t) index];
            std::weak_ptr<bool> w = alive;
            app.push(screens::makeMenu(app, s.title(), {tr("smb.edit"), tr("smb.remove"), tr("localmedia.open_address")}, -1,
                                       [this, w, s](int choice) {
                if (!w.lock()) {
                    return;
                }
                if (choice == 0) {
                    editServer(s);
                } else if (choice == 1) {
                    app.push(screens::makeDialog(app, tr("smb.remove"), tr("smb.remove_confirm", {s.title()}),
                                                 {tr("smb.remove"), tr("common.cancel")}, [this, w, s](int c) {
                        if (!w.lock() || c != 0) {
                            return;
                        }
                        app.shares().remove(s.id);
                        std::string err;
                        if (!app.shares().save(&err)) {
                            LOG_E("smb", "network shares not saved: %s", err.c_str());
                        }
                        LOG_I("smb", "network share %s removed", s.id.c_str());
                        app.toast(tr("smb.removed"), ToastKind::Info);
                        showRoots();
                    }, true));
                } else if (choice == 2) {
                    askAddress();
                }
            }));
        }

        void editServer(const smb::Server &s) {
            std::weak_ptr<bool> w = alive;
            app.push(screens::makeNetworkShareEdit(app, s, [this, w](const std::string &id) {
                if (!w.lock()) {
                    return;
                }
                showRoots();
                for (size_t i = 0; i < rows.size(); i++) {
                    if (rows[i].server >= 0 && servers[(size_t) rows[i].server].id == id) {
                        list->setSelected((int) i);
                    }
                }
            }));
        }

        // the header: "NAS  ·  Movies / Action"
        void netContext() {
            std::string inside = netShare;
            if (!netFolder.empty()) {
                std::string f = netFolder;
                for (size_t i = 0; i < f.size(); i++) {
                    if (f[i] == '/') {
                        f.replace(i, 1, " / ");
                        i += 2;
                    }
                }
                inside += " / " + f;
            }
            context->set(net->server().title(), inside);
        }

        void netWaiting() {
            rows.clear();
            empty->set(tr("smb.connecting"), "");
            list->setSelected(0);
            list->reload();
            netContext();
            setHints();
        }

        void netFailed(const smb::Result &r) {
            LOG_W("localmedia", "network share: %s (%s)", smb::errorName(r.error), r.detail.c_str());
            rows.clear();
            empty->set(tr(smb::errorKey(r.error)), tr("smb.error_hint", {screens::keyName(A::Refresh)}));
            list->setSelected(0);
            list->reload();
            setHints();
        }

        // the share list (no share chosen) or the folder, from the server; select: the row to land on
        void netReload(int select) {
            netJob.cancel();
            netWaiting();
            const int gen = ++netGen;
            std::weak_ptr<bool> w = alive;
            auto b = net;
            if (netShare.empty()) {
                struct Out {
                    smb::Result r;
                    std::vector<smb::ShareInfo> shares;
                };
                auto out = std::make_shared<Out>();
                netJob = app.jobs().submit(JobPriority::High, "smb-shares", [b, out](const CancelToken &t) {   // i18n-exempt: a job name
                    out->r = b->shares(out->shares, t.shared().get());
                }, [this, w, out, gen, select]() {
                    if (!w.lock() || gen != netGen || net == nullptr) {
                        return;
                    }
                    if (!out->r.ok()) {
                        netFailed(out->r);
                        return;
                    }
                    rows.clear();
                    for (const auto &sh: out->shares) {
                        Item it;
                        it.kind = tr("localmedia.kind_share");
                        it.name = sh.name;
                        it.meta = sh.remark;
                        it.directory = true;
                        it.share = true;
                        rows.push_back(it);
                    }
                    empty->set(rows.empty() ? tr("smb.no_shares") : "", "");
                    list->setSelected(std::min(std::max(0, select), std::max(0, (int) rows.size() - 1)));
                    list->reload();
                    setHints();
                });
                return;
            }
            struct Out {
                smb::Result r;
                localmedia::Listing listing;
                std::vector<std::string> names;
            };
            auto out = std::make_shared<Out>();
            const std::string share = netShare, folderPath = netFolder;
            const localmedia::Formats fm = formats;   // a copy: the work may outlive the screen
            netJob = app.jobs().submit(JobPriority::High, "smb-list", [b, out, share, folderPath, fm](const CancelToken &t) {   // i18n-exempt: a job name
                out->r = b->list(share, folderPath, fm, out->listing, &out->names, t.shared().get());
            }, [this, w, out, gen, select]() {
                if (!w.lock() || gen != netGen || net == nullptr) {
                    return;
                }
                if (!out->r.ok()) {
                    netFailed(out->r);
                    return;
                }
                netNames = out->names;
                rows.clear();
                for (const auto &e: out->listing.entries) {
                    Item it;
                    it.name = e.name;
                    it.path = e.path;
                    it.directory = e.directory;
                    if (e.directory) {
                        it.kind = tr("localmedia.kind_folder");
                    } else {
                        std::string ext = localmedia::extensionOf(e.name);
                        for (char &c: ext) {
                            c = (char) std::toupper((unsigned char) c);
                        }
                        it.kind = ext;
                        it.meta = e.size >= 0 ? dl::formatBytes(e.size) : "";
                    }
                    rows.push_back(it);
                }
                empty->set(rows.empty() ? tr("localmedia.empty") : "", rows.empty() ? tr("localmedia.empty_text") : "");
                list->setSelected(std::min(std::max(0, select), std::max(0, (int) rows.size() - 1)));
                list->reload();
                setHints();
            });
        }

        void netOpen(int i, const Item &it) {
            if (it.share) {
                positions.push_back(i);
                netShare = it.name;
                netFolder.clear();
                netReload(0);
                return;
            }
            if (it.directory) {
                std::string clean;
                if (!smb::normalizePath(it.path, clean)) {
                    return;   // never outside the share
                }
                positions.push_back(i);
                netFolder = clean;
                netReload(0);
                return;
            }
            netPlay(it);
        }

        void netUp() {
            netJob.cancel();
            preparing = false;   // a file being opened: given up with its request
            const int select = positions.empty() ? 0 : positions.back();
            if (!positions.empty()) {
                positions.pop_back();
            }
            if (!netFolder.empty()) {
                netFolder = smb::parent(netFolder);
                netReload(select);
                return;
            }
            if (!netShare.empty() && net->server().share.empty()) {
                netShare.clear();   // back to the server's share list
                netReload(select);
                return;
            }
            leaveNetwork();
        }

        void leaveNetwork() {
            netJob.cancel();
            netGen++;
            auto b = net;
            net.reset();
            netShare.clear();
            netFolder.clear();
            netNames.clear();
            positions.clear();
            if (b != nullptr) {
                // the connection closes on a worker: a socket that hangs never holds the screen
                app.jobs().submit(JobPriority::Low, "smb-close", [b](const CancelToken &) { b->close(); }, nullptr);   // i18n-exempt
            }
            const int at = serverRow;
            showRoots();
            list->setSelected(std::min(at, std::max(0, (int) rows.size() - 1)));
            setHints();
        }

        void netPlay(const Item &it) {
            if (preparing) {
                return;
            }
            preparing = true;
            app.toast(tr("smb.opening"), ToastKind::Info);
            struct Out {
                netmedia::Browser::Prepared p;
            };
            auto out = std::make_shared<Out>();
            auto b = net;
            const std::string share = netShare, path = it.path;
            const std::vector<std::string> names = netNames;
            std::weak_ptr<bool> w = alive;
            netJob = app.jobs().submit(JobPriority::High, "smb-open", [b, out, share, path, names](const CancelToken &t) {   // i18n-exempt: a job name
                out->p = b->prepare(share, path, names, APP_DATA_DIR "cache/network-subtitles", t.shared().get());   // i18n-exempt: a folder
            }, [this, w, out, it, share]() {
                if (!w.lock()) {
                    return;
                }
                preparing = false;
                if (net == nullptr) {
                    return;
                }
                const netmedia::Browser::Prepared &p = out->p;
                if (!p.result.ok()) {
                    LOG_W("localmedia", "a network file was not opened: %s (%s)", smb::errorName(p.result.error),
                          p.result.detail.c_str());
                    app.toast(tr(smb::errorKey(p.result.error)), ToastKind::Error);
                    return;
                }
                screens::VodItem v;
                v.type = iptv::ContentType::Movie;
                v.localMedia = true;
                v.streamUrl = smb::bridge::registerFile(net->server(), share, it.path);
                v.extension = localmedia::extensionOf(it.name);
                const size_t dot = it.name.rfind('.');
                v.title = dot != std::string::npos && dot > 0 ? it.name.substr(0, dot) : it.name;
                v.id = p.resumeId.empty() ? "local:address" : p.resumeId;   // i18n-exempt: technical value
                v.sidecarDir = p.sidecarDir;
                v.sidecarVideoName = it.name;
                LOG_I("localmedia", "playing a network %s file (%d subtitle file(s))", v.extension.c_str(), p.subtitles);
                startWithResume(v, p.resumeId.empty());
            });
        }

        std::shared_ptr<netmedia::Browser> net;   // the open server (nullptr: storage / drives)
        std::vector<smb::Server> servers;        // the saved servers, as listed
        std::string netShare;                    // the open share ("" = the server's share list)
        std::string netFolder;                   // inside the share ("" = its top)
        std::vector<std::string> netNames;       // the open folder's file names (subtitles matched among them)
        int netGen = 0;                          // answers of an older request are dropped
        int serverRow = 0;
        bool preparing = false;
        CancelToken netJob;

        std::shared_ptr<bool> alive = std::make_shared<bool>(true);   // menus answered after the screen closed do nothing
        bool noStorage = false;
        std::string lastAddress;   // the last address typed (this screen only)
        localmedia::Formats formats;
        std::vector<localmedia::Root> roots;
        const localmedia::Root *root = nullptr;
        int rootIndex = 0;
        std::string folder;
        std::vector<int> positions;   // selected row of every folder above, to come back to it
        std::vector<Item> rows;
        std::vector<Row> views;
        screens::HeaderContext *context;
        ui::ListView *list;
        ui::EmptyState *empty;
        ui::HintBar *hints;
    };
}

namespace screens {
    Screen *makeLocalMedia(App &app) {
        return new LocalMediaScreen(app);
    }
}

#ifdef PS4IPTV_HWDEC_VALIDATED
// Settings > Advanced: the clips bundled with a hardware decoding checkpoint. They play in the normal player.
void screens::showTestClips(App &app) {
    App *a = &app;
    const std::vector<std::string> names = {"1080p24", "1080p30", "1080p50", "1080p60",
                                            tr("diagnostics.test_clips.software"), tr("common.cancel")};
    app.push(screens::makeDialog(app, tr("diagnostics.test_clips"), tr("diagnostics.test_clips.desc"), names,
                                 [a, names](int choice) {
        // i18n-exempt-begin: the package's file names, never shown
        static const char *files[] = {"01 Movie 1080p24 AAC.mp4", "02 High bitrate 1080p30 AAC.mp4",
                                      "03 Sports stress 1080p50 AAC.mp4", "04 Sports stress 1080p60 AAC.mp4",
                                      "05 Software fallback refs8.mp4"};
        // i18n-exempt-end
        if (choice < 0 || choice >= 5) {
            return;
        }
        screens::VodItem v;
        v.type = iptv::ContentType::Movie;
        v.localPath = std::string("/app0/assets/hw-validation/")+files[choice];   // i18n-exempt: immutable package path
        v.id = "local:" + v.localPath;   // i18n-exempt: technical value
        v.localMedia = true;
        v.extension = "mp4";   // i18n-exempt: technical value
        v.title = names[(size_t) choice];
        a->push(screens::makeVodPlayer(*a, {v}, 0, false));
    }));
}
#endif
