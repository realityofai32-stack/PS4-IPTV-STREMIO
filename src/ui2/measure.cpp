#ifdef PS4IPTV_ENGINEERING   // a consumer release has no test tool (NG26)
#include <algorithm>
#include <cmath>

#include "measure.h"
#include "ui2.h"
#include "../app/app.h"
#include "../app/diagnostics_export.h"
#include "../i18n/i18n.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../platform/system_info.h"
#include "../player/subtitle_probe.h"
#include "../screens/common.h"
#include "build_info.h"
#if V7_NATIVE
#include "../native/gl_shim.h"
#include "../native/screen.h"
#endif

namespace ui2 {

    // i18n-exempt-begin: the report's text
    namespace {
        const double SETTLE = 1.2;   // between two steps: pages built, pictures loaded

        // sixty streams of four add-ons, as such lists are: long names, many languages, some that say nothing
        StremioService::StreamsUpdate sources() {
            StremioService::StreamsUpdate u;
            const char *addons[] = {"Atlas", "Orion Streams", "Collection", "Open Archive"};
            const char *names[] = {"4K WEB-DL HEVC 10bit HDR10 DDP5.1 Atmos \xF0\x9F\x92\xBE 14.2 GB",
                                   "1080p BluRay REMUX H264 TrueHD 7.1 \xF0\x9F\x92\xBE 31.8 GB",
                                   "1080p WEB-DL H264 DDP5.1 \xF0\x9F\x92\xBE 5.6 GB", "720p HDTV x264 AAC2.0 \xF0\x9F\x92\xBE 1.4 GB",
                                   "4K UHD BluRay HEVC 10bit DV HDR10 TrueHD Atmos 7.1 \xF0\x9F\x92\xBE 58.3 GB", "Stream"};
            for (int i = 0; i < 60; i++) {
                sources::StreamOption o;
                o.addon = addons[i / 15];
                o.addonId = "measure." + std::to_string(i / 15);
                o.name = std::string(addons[i / 15]) + " " + std::to_string(i + 1);
                o.description = names[i % 6];
                if (i % 6 != 5) {
                    o.filename = "Measurement.Title.2024.Extended.Edition." + std::to_string(i + 1)
                                 + ".TUR.ENG.FRA.GER.SPA.ITA.JPN-GROUP.mkv";
                }
                o.url = "http://127.0.0.1/measure/" + std::to_string(i);
                for (const char *l: {"tur", "eng", "fra", "deu"}) {
                    if (i % 3 != 0) o.subtitles.push_back({"", "", l});
                }
                u.options.push_back(o);
            }
            u.done = true;
            return u;
        }

        // pressed for 60 ms every `period` seconds, one of `buttons` after the other
        std::function<PadButton(double)> taps(std::vector<PadButton> buttons, double period) {
            return [buttons, period](double t) {
                const auto n = (size_t) (t / period);
                return n < buttons.size() && t - (double) n * period < 0.06 ? buttons[n] : PadButton::Count;
            };
        }

        // held one after the other, with a short pause
        std::function<PadButton(double)> holds(std::vector<std::pair<PadButton, double>> parts) {
            return [parts](double t) {
                for (const auto &p: parts) {
                    if (t < p.second) {
                        return t < p.second - 0.05 ? p.first : PadButton::Count;
                    }
                    t -= p.second;
                }
                return PadButton::Count;
            };
        }

        double lengthOf(const std::vector<std::pair<PadButton, double>> &parts) {
            double s = 0;
            for (const auto &p: parts) s += p.second;
            return s;
        }

        std::vector<PadButton> repeated(const std::vector<PadButton> &b, int times) {
            std::vector<PadButton> out;
            for (int i = 0; i < times; i++) out.insert(out.end(), b.begin(), b.end());
            return out;
        }
    }

    Measure::Measure(App &a) : app(a), keys((size_t) PadButton::Count) {
        plan();
        LOG_I("ui2", "interface measurement: %zu steps", steps.size());
        app.toast(i18n::tr("ui2.measure.title"));
    }

    Measure::~Measure() = default;

    Measure::Native Measure::native() {
        Native n;
#if V7_NATIVE
        const ::native::ScreenStats &s = ::native::screen::stats();
        const ::native::glshim::Stats &g = ::native::glshim::stats();
        n.samples = s.gpuSamples;
        n.gpuMs = s.gpuTotalMs;
        n.worstMs = s.gpuWorstMs;
        n.settleMs = s.settleMs;
        n.presents = s.presents;
        n.uploads = g.uploads;
        n.uploadedBytes = g.uploadedBytes;
        n.refused = g.refusedTextures;
        n.textures = g.textures;
        n.textureBytes = g.textureBytes;
#endif
        return n;
    }

    void Measure::plan() {
        using B = PadButton;
        App *a = &app;
        const bool connected = app.session().connected || app.session().offline;
        const std::vector<screens::Section> tabs = connected ? screens::tabSections() : std::vector<screens::Section>();
        const bool films = std::find(tabs.begin(), tabs.end(), screens::Section::Movies) != tabs.end();
        auto add = [&](const std::string &name, double seconds, std::function<void()> setUp,
                       std::function<PadButton(double)> held, std::function<void(double)> run = nullptr) {
            Step s;
            s.name = name;
            s.seconds = seconds;
            s.setUp = [a, setUp, connected] {
                a->replaceAll(connected ? screens::makeHome(*a) : a->firstScreen());
                if (setUp) setUp();
            };
            s.held = std::move(held);
            s.run = std::move(run);
            steps.push_back(s);
        };
        auto picker = [a] {
            screens::showSourceSheet(*a, "Measurement", "measure", sources(), 7200,
                                     [](const std::string &, const std::string &) {}, "-");
        };
        add("still page", 2, nullptr, holds({}));
        if (connected) {
            const int n = std::max(0, (int) screens::destinations().size() - 2);   // not the source selector
            std::vector<B> walk((size_t) n, B::R1);
            walk.insert(walk.end(), (size_t) n, B::L1);
            add("sections: R1 to the last, L1 back", 0.7 * (double) walk.size(), nullptr, taps(walk, 0.7));
            add("navigation: opened, held Down/Up, closed", 4 * 3.2, nullptr, [](double t) {
                const double c = std::fmod(t, 3.2);
                return c < 0.06 ? B::Left : c < 0.4 ? B::Count : c < 1.5 ? B::Down : c < 1.6 ? B::Count
                       : c < 2.7 ? B::Up : c < 2.8 ? B::Count : c < 2.86 ? B::Circle : B::Count;
            });
        }
        if (films) {
            const std::vector<std::pair<B, double>> grid = {{B::Right, 0.12}, {B::Down, 6}, {B::Up, 6}};
            add("films: held Down, held Up", lengthOf(grid), [a] { a->push(screens::makeMovies(*a)); }, holds(grid));
            steps.back().settle = 6;   // the source's list and the first posters
        }
        if (connected) {
            const std::vector<std::pair<B, double>> rails = {{B::Right, 3}, {B::Left, 3}, {B::Down, 0.6}, {B::Right, 3}, {B::Left, 3}};
            add("home: held Right, held Left, the next row", lengthOf(rails), nullptr, holds(rails));
        }
        if (films) {
            const std::vector<std::pair<B, double>> rows = {{B::Down, 4}, {B::Up, 4}, {B::Right, 3}};
            add("discover: held Down, Up, Right", lengthOf(rows), [a] { a->push(screens::makeDiscover(*a)); }, holds(rows));
            steps.back().settle = 6;
            // the page of the focused film, twelve times, with the pictures' way there and back
            add("12 x: a film's page opened and closed", 12 * 1.6, [a] { a->push(screens::makeMovies(*a)); }, [](double t) {
                const double c = std::fmod(t, 1.6);
                return c < 0.06 ? B::Cross : c >= 0.8 && c < 0.86 ? B::Circle : B::Count;
            });
            steps.back().settle = 6;
        }
        if (std::find(tabs.begin(), tabs.end(), screens::Section::Live) != tabs.end()) {
            const std::vector<std::pair<B, double>> channels = {{B::Down, 5}, {B::Up, 5}};
            add("live TV: held Down, held Up", lengthOf(channels), [a] { a->push(screens::makeLive(*a)); }, holds(channels));
            steps.back().settle = 3;
        }
        {
            const std::vector<std::pair<B, double>> rows = {{B::Right, 0.3}, {B::Down, 3}, {B::Up, 3}};
            add("settings: held Down, held Up", lengthOf(rows), [a] { a->push(screens::makeSettings(*a)); }, holds(rows));
        }
        const std::vector<std::pair<B, double>> list = {{B::Down, 5}, {B::Up, 5}};
        add("60 sources: held Down, held Up", lengthOf(list), picker, holds(list));
        const std::vector<B> jumps = repeated({B::R1, B::R1, B::R1, B::L1, B::L1, B::L1, B::R2, B::R2, B::L2, B::L2}, 3);
        add("60 sources: add-ons (L1 R1), quality (L2 R2)", 0.25 * (double) jumps.size(), picker, taps(jumps, 0.25));
        const std::vector<std::pair<B, double>> panel = {{B::Down, 0.1}, {B::Right, 0.3}, {B::Down, 1.5}, {B::Up, 1.5}, {B::Left, 0.2}};
        add("60 sources: the details", lengthOf(panel), picker, holds(panel));
        add("100 x: the source list opened and closed", 100 * 0.24, nullptr, holds({}), [this, a, picker](double t) {
            const int want = std::min(200, (int) (t / 0.12));
            if (opened < want) {
                if (opened % 2 == 0) {
                    picker();
                } else {
                    a->pop();
                }
                opened++;
            }
        });
        if (connected) {
            add("100 x: the side menu opened and closed", 100 * 0.24, nullptr, [](double t) {
                const double c = std::fmod(t, 0.24);
                return c < 0.04 ? B::Left : c >= 0.12 && c < 0.16 ? B::Circle : B::Count;
            });
        }
    }

    void Measure::watch(const std::vector<InputEvent> &pressed) {
        for (const InputEvent &e: pressed) {
            if (e.button == PadButton::Circle && !e.repeat) {
                cancelled = true;
            }
        }
    }

    const std::vector<InputEvent> &Measure::next(double now) {
        events.clear();
        if (finished) {
            return events;
        }
        if (cancelled || at >= steps.size()) {
            finish();
            return events;
        }
        Step &s = steps[at];
        if (stage == Stage::SetUp) {
            LOG_I("ui2", "measurement %zu/%zu: %s", at + 1, steps.size(), s.name.c_str());
            s.setUp();
            opened = 0;
            stage = Stage::Settle;
            since = now;
            return events;
        }
        if (stage == Stage::Settle) {
            if (now - since < std::max(SETTLE, s.settle)) {
                return events;
            }
            begin(now);
        }
        const double t = now - since;
        if (t >= s.seconds) {
            end();
            at++;
            stage = Stage::SetUp;
            return events;
        }
        if (s.run) {
            s.run(t);
        }
        const PadButton down = s.held(t);
        for (int b = 0; b < (int) PadButton::Count; b++) {
            const input::KeyEvent k = keys[(size_t) b].update((int) down == b, now, isRepeatable((PadButton) b));
            if (k != input::KeyEvent::None) {
                InputEvent e;
                e.button = (PadButton) b;
                e.repeat = k == input::KeyEvent::Repeat;
                e.repeatCount = keys[(size_t) b].repeatCount();
                events.push_back(e);
                pressedAt = pressedAt < 0 ? now : pressedAt;
            }
        }
        return events;
    }

    void Measure::begin(double now) {
        stage = Stage::Run;
        since = now;
        frames.clear();
        work.clear();
        answers.clear();
        for (auto &k: keys) {
            k = input::KeyRepeater();
        }
        drewBefore = false;
        pressedAt = -1;
        before = native();
    }

    void Measure::passed(double from, double now, bool drew) {
        const double present = presentSeconds() - presentBefore;
        presentBefore = presentSeconds();
        if (stage != Stage::Run || finished) {
            drewBefore = false;
            return;
        }
        if (drew) {
            if (drewBefore) {   // only pictures that followed each other: a still page draws none
                frames.add((now - lastDrawn) * 1000);
            }
            work.add(std::max(0.0, now - from - present) * 1000);
            if (pressedAt >= 0) {
                answers.add((now - pressedAt) * 1000);
                pressedAt = -1;
            }
            lastDrawn = now;
        }
        drewBefore = drew;
    }

    void Measure::end() {
        const Native n = native();
        const Step &s = steps[at];
        double hz = 0;
#if V7_NATIVE
        hz = ::native::screen::refreshHz();
#endif
        const double late = 1500.0 / (hz > 0 ? hz : 60);
        const unsigned long long shown = n.samples - before.samples;
        table += s.name + "\n";
        auto line = [this](const char *what, const Times &t) {
            table += diag::format("    %-7s %5zu   avg %7.2f   p95 %7.2f   p99 %7.2f   worst %7.2f ms\n", what, t.count(), t.average(),
                                  t.percentile(0.95), t.percentile(0.99), t.worst());
        };
        line("frame", frames);
        line("work", work);
        line("answer", answers);
        table += diag::format("    late frames %zu; gpu %.2f ms a picture (%llu pictures; worst of the whole run so far %.2f); "
                              "settle %.2f ms; uploads %llu (%.1f MiB)\n    textures %zu -> %zu, %.1f -> %.1f MiB, refused %llu; "
                              "waiting to be given back %zu (%.1f MiB)\n\n",
                              frames.above(late), shown > 0 ? (n.gpuMs - before.gpuMs) / (double) shown : 0.0, shown,
                              n.worstMs, n.settleMs - before.settleMs, n.uploads - before.uploads,
                              (double) (n.uploadedBytes - before.uploadedBytes) / 1048576.0, before.textures, n.textures,
                              (double) before.textureBytes / 1048576.0, (double) n.textureBytes / 1048576.0,
                              n.refused - before.refused, pictures().count(),
                              (double) pictures().stats().pendingBytes / 1048576.0);
        const sysinfo::FreeMemory left = sysinfo::freeMemory();
        table.insert(table.size() - 1, diag::format("    memory: %s; free direct %lld MB, flexible %lld MB\n",
                                                    subprobe::describe(subprobe::heap()).c_str(), left.directMb, left.flexibleMb));
    }

    void Measure::finish() {
        finished = true;
        app.applyInterface();
        std::string text = diag::format("V7 Player interface measurement%s\nbuild %s, firmware %s, %s, language %s\n",
                                        cancelled ? " (ended by the viewer)" : "", BUILD_CHECKPOINT_ID,
                                        sysinfo::firmwareVersion().c_str(), sysinfo::proConsole() ? "PS4 Pro" : "base PS4",
                                        i18n::code(i18n::language()));
#if V7_NATIVE
        text += ::native::screen::summary() + "\n";
#endif
        text += "\nframe: between two pictures drawn one after the other. work: the main thread's part of a pass without its wait\n"
                "for the screen. answer: from a press to its picture on the screen. late: longer than 1.5 refreshes.\n\n" + table;
        LOG_I("ui2", "measurement %s", cancelled ? "ended by the viewer" : "complete");
        std::vector<report::File> files;
        files.push_back({"interface.txt", text});
        fs::writeFileAtomic(fs::join(APP_DATA_DIR, "interface-measurement.txt"), text);
        App *owner = &app;   // the App outlives its jobs
        report::start(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID, "Interface", "", std::move(files), true, {},
                      [owner](const reportstore::Result &r) {
            const bool usb = r.usb == reportstore::Usb::Synced;
            owner->toast(usb ? i18n::tr("diagnostics.copy_log.done", {fs::shownPath(r.usbPath)})
                             : i18n::tr("diagnostics.copy_log.failed", {r.local ? r.name : r.localError}),
                         usb ? ToastKind::Success : ToastKind::Error);
        });
    }
    // i18n-exempt-end
}
#endif
