// SPDX-License-Identifier: GPL-3.0-or-later
// NEXT1 P8: adding / editing a network share of Local Media (SMB2 / SMB3: Windows shared folders, Samba, Synology,
// QNAP, TrueNAS...). Four fields - a name, the address, a user name and a password - as the source form
// (profile_screens.cpp), each typed with the V7 keyboard. The address takes what a PC shows: "nas.local",
// "192.168.1.20", "NAS/Movies" (the V7 keyboard has no backslash; "\\NAS\Movies" and "smb://nas/Movies" are read
// too); a share in it opens that share directly, none
// lists the server's shares. No user name: a guest connection.
//
// Test signs in on a worker (smb::testServer) and says what it found or why it could not; Save keeps the server
// (SmbStore) after a test that passed, or tests first. The password is masked on screen, registered with redact:: and
// never logged; the log names the server only by its id.
#include "common.h"

#include "../core/url.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../smb/smb_client.h"
#include "../storage/smb_store.h"

#include "../ui2/parts.h"

using namespace c2d;

namespace {

    class NetworkShareEditScreen : public Screen {
    public:
        NetworkShareEditScreen(App &a, const smb::Server &s, std::function<void(const std::string &)> saved)
                : Screen(a), server(s), onSaved(std::move(saved)) {
            isNew = s.id.empty();
            if (!isNew) {
                address = s.share.empty() ? smb::hostLabel(s) : smb::hostLabel(s) + "/" + s.share;   // typable: the keyboard has no backslash
            }
            ui::background(this);
            screens::header(this, tr(isNew ? "smb.add_title" : "smb.edit_title"), tr("smb.subtitle"));
            static const char *const CAPTIONS[FIELDS] = {"smb.name", "smb.address", "profile.username",
                                                         "profile.password"};
            for (int i = 0; i < FIELDS; i++) {
                fields[i] = new screens::FieldRow(FloatRect(theme::SAFE_X, (176.0f + (float) i * 124), 1100.0f, 104.0f),
                                                  tr(CAPTIONS[i]));
                add(fields[i]);
            }
            const char *labels[] = {"profile.test", "smb.save", "common.cancel"};
            float x = theme::SAFE_X;
            for (int i = 0; i < 3; i++) {
                float w = i == 2 ? 220.0f : 340.0f;
                buttons[i] = new ui::Button(tr(labels[i]), FloatRect(x, (200.0f + (float) FIELDS * 124), w, 68.0f));
                buttons[i]->fitWidth(160, 420);
                w = buttons[i]->getSize().x - 12;      // 12 between them
                add(buttons[i]);
                x += w + 24;
            }
            status = ui::box(this, FloatRect((1290.0f - 40), (176.0f - 36), 664, 544),
                              theme::none(), theme::RADIUS);
            statusTitle = ui::label(status, tr("profile.connection"), theme::HEADING, 40, 36, ui::Weight::SemiBold);
            statusBody = ui::label(status, "", theme::BODY, 40, 100, ui::Weight::Regular, theme::textSecondary());
            statusBody->setMaxWidth(534.0f);
            statusBody->setMaxLines(11);
            spinner = new ui::Spinner(18);
            spinner->setPosition(40, 110);
            spinner->setVisibility(Visibility::Hidden);
            status->add(spinner);
            screens::hintBar(this, {{A::Confirm, tr("profile.hint_edit")}, {A::Back, tr("common.cancel")}});
            setStatus(tr("smb.status_new"), theme::textSecondary());
            refresh();
        }

        ~NetworkShareEditScreen() override {
            job.cancel();
        }

        const char *name() const override { return "network-share-edit"; }

        bool animating() const override { return false; }

        void tick(double now) override {
            if (testing && spinner->tick(now)) {
                redraw();
            }
        }

        bool handleKey(const kbd::Event &k) override {
            if (k.key != kbd::Key::Char || focus >= FIELDS || testing) {
                return false;
            }
            seed = k.text;
            activate();
            return true;
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                    focus = focus >= FIELDS ? FIELDS - 1 : std::max(0, focus - 1);
                    break;
                case PadButton::Down:
                    focus = std::min(focus + 1, FIELDS);
                    break;
                case PadButton::Left:
                    if (focus > FIELDS) focus--;
                    break;
                case PadButton::Right:
                    if (focus >= FIELDS && focus < FIELDS + 2) focus++;
                    break;
                case PadButton::Cross:
                    if (!e.repeat) activate();
                    return;
                case PadButton::Circle:
                    app.pop();
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:
        static constexpr int FIELDS = 4;

        void activate() {
            switch (focus) {
                case 0:
                    edit(tr("smb.name"), server.name, false, [this](const std::string &v) { server.name = url::trim(v); });
                    return;
                case 1:
                    edit(tr("smb.address"), address, false, [this](const std::string &v) { address = v; });
                    return;
                case 2:
                    edit(tr("profile.username"), server.domain.empty() ? server.user : server.domain + "\\" + server.user, false,
                         [this](const std::string &v) {
                             server.user = url::trim(v);
                             server.domain.clear();   // "DOMAIN\\user" typed again sets it (validate)
                         });
                    return;
                case 3:
                    edit(tr("profile.password"), server.password, true, [this](const std::string &v) { server.password = v; });
                    return;
                case FIELDS:
                    test(false);
                    return;
                case FIELDS + 1:
                    test(true);
                    return;
                default:
                    app.pop();
                    return;
            }
        }

        void edit(const std::string &title, const std::string &value, bool secret, std::function<void(const std::string &)> set) {
            const std::string initial = value + seed;
            seed.clear();
            app.push(screens::makeKeyboard(app, title, initial, secret, [this, set](const std::string &v) {
                set(v);
                tested = false;
                refresh();
            }));
        }

        // the form into `server`; "" or the message to show
        std::string validate() {
            smb::Address a;
            if (!smb::parseAddress(address, a)) {
                return tr("smb.error_address");
            }
            server.host = a.host;
            server.port = a.port;
            server.share = a.share;
            if (server.user.empty() && !a.user.empty()) {
                server.user = a.user;   // "smb://user@nas/..." typed: the name goes to its field
            }
            // "WORKGROUP\\user" (Windows' own spelling) or "WORKGROUP/user" (the console keyboard has no backslash)
            const size_t sep = server.user.find_first_of("\\/");
            if (sep != std::string::npos) {
                server.domain = server.user.substr(0, sep);
                server.user = server.user.substr(sep + 1);
            }
            if (server.user.empty()) {
                server.password.clear();   // a guest has none
            }
            return "";
        }

        void test(bool thenSave) {
            if (testing) {
                return;
            }
            const std::string err = validate();
            if (!err.empty()) {
                setStatus(err, theme::danger());
                refresh();
                return;
            }
            if (thenSave && tested) {
                save();
                return;
            }
            testing = true;
            spinner->setVisibility(Visibility::Visible);
            setStatus("", theme::textSecondary());
            statusTitle->setText(tr("smb.connecting"));
            LOG_I("smb", "testing a network share (%s, %s)", server.share.empty() ? "share list" : "one share",
                  server.guest() ? "guest" : "user");
            struct Outcome {
                smb::Result result;
                std::string summary;
            };
            auto out = std::make_shared<Outcome>();
            const smb::Server copy = server;
            std::weak_ptr<bool> w = alive;
            job = app.jobs().submit(JobPriority::High, "smb-test", [out, copy](const CancelToken &t) {   // i18n-exempt: a job name
                out->result = smb::testServer(copy, out->summary, t.shared().get());
            }, [this, w, out, thenSave]() {
                if (!w.lock()) {
                    return;
                }
                testing = false;
                spinner->setVisibility(Visibility::Hidden);
                statusTitle->setText(tr("profile.connection"));
                LOG_I("smb", "network share test: %s%s%s", smb::errorName(out->result.error),
                      out->result.ok() ? ", " : "", out->result.ok() ? out->summary.c_str() : "");
                if (!out->result.ok()) {
                    LOG_W("smb", "network share test failed: %s", out->result.detail.c_str());
                    tested = false;
                    std::string body = tr(smb::errorKey(out->result.error));
                    if (thenSave) {
                        body += "\n\n" + tr("profile.not_saved");
                    }
                    setStatus(body, theme::danger());
                    refresh();
                    return;
                }
                tested = true;
                setStatus(tr("smb.test_ok", {out->summary}), theme::success());
                if (thenSave) {
                    save();
                    return;
                }
                refresh();
            });
            refresh();
        }

        void save() {
            if (server.name.empty()) {
                server.name = server.share.empty() ? server.host : server.share + " (" + server.host + ")";
            }
            const std::string id = app.shares().upsert(server, clockx::unixNow());
            std::string err;
            if (id.empty()) {
                setStatus(tr("smb.full"), theme::danger());
                return;
            }
            if (!app.shares().save(&err)) {
                LOG_E("smb", "network shares not saved: %s", err.c_str());
                setStatus(tr("profile.save_failed"), theme::danger());
                return;
            }
            LOG_I("smb", "network share %s saved", id.c_str());
            app.toast(tr("smb.saved"), ToastKind::Success);
            auto saved = onSaved;
            app.pop();   // this screen is gone after this line
            if (saved) {
                saved(id);
            }
        }

        void setStatus(const std::string &text, const Color &color) {
            statusBody->setText(text);
            statusBody->setColor(color);
        }

        void refresh() {
            fields[0]->setValue(server.name.empty() ? tr("smb.name_placeholder") : server.name, server.name.empty());
            fields[1]->setValue(address.empty() ? "192.168.1.20/Movies" : address, address.empty());   // i18n-exempt: an example
            fields[2]->setValue(server.user.empty() ? tr("smb.user_optional")
                                                    : server.domain.empty() ? server.user : server.domain + "\\" + server.user,
                                server.user.empty());
            fields[3]->setValue(server.password.empty() ? tr("smb.password_optional") : screens::mask(server.password),
                                server.password.empty());
            for (int i = 0; i < FIELDS; i++) {
                fields[i]->setFocused(focus == i);
            }
            for (int i = 0; i < 3; i++) {
                buttons[i]->setFocused(focus == FIELDS + i);
                buttons[i]->setEnabled(!testing || i == 2);
            }
        }

        std::shared_ptr<bool> alive = std::make_shared<bool>(true);
        smb::Server server;
        std::function<void(const std::string &)> onSaved;
        std::string address;
        std::string seed;
        bool isNew = true;
        bool tested = false;
        bool testing = false;
        int focus = 0;
        screens::FieldRow *fields[FIELDS] = {};
        ui::Button *buttons[3] = {};
        RectangleShape *status = nullptr;
        ui::Label *statusTitle = nullptr;
        ui::Label *statusBody = nullptr;
        ui::Spinner *spinner = nullptr;
        CancelToken job;
    };
}

namespace screens {
    Screen *makeNetworkShareEdit(App &app, const smb::Server &server, std::function<void(const std::string &)> onSaved) {
        return new NetworkShareEditScreen(app, server, std::move(onSaved));
    }
}
