// Runs the real App on the PC, offscreen, with a scripted virtual controller, and writes the frames it draws.
// Script (one command per line):  wait <s> | press <button> [times] | down <button> | up <button> | shot <name> | quit
#include <SDL2/SDL.h>
#include "../../src/player/enhance/pipeline.h"
#include "../../src/app/screens.h"
#include <SDL2/SDL_opengles2.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <sys/stat.h>

#include "app/app.h"
#include "platform/clock.h"
#include "platform/log.h"
#include <chrono>

// every call of clockx::monotonic() comes here first (the preview's linker: --wrap): "slow" shows movements frame by frame
static double (*previewClock)(double) = nullptr;
extern "C" double __real__ZN6clockx9monotonicEv();
extern "C" double __wrap__ZN6clockx9monotonicEv() {
    const double s = __real__ZN6clockx9monotonicEv();
    return previewClock != nullptr ? previewClock(s) : s;
}
#include "platform/startup_state.h"

namespace {
    struct Step { std::string cmd, arg; double n = 0; };
    std::vector<Step> steps;
    size_t at = 0;
    double started = 0;
    int pressPhase = 0, pressesLeft = 0;
    SDL_Joystick *pad = nullptr;
    App *app = nullptr;
    std::string outDir;

    double clockNow() { return (double) SDL_GetPerformanceCounter() / (double) SDL_GetPerformanceFrequency(); }

    // SDL indices of the PS4 pad (src/platform/input.cpp)
    int button(const std::string &n) {
        static const struct { const char *n; int b; } B[] = {{"up", 11}, {"down", 12}, {"left", 13}, {"right", 14},
            {"x", 0}, {"o", 1}, {"square", 2}, {"triangle", 3}, {"l1", 9}, {"r1", 10}, {"l2", 15}, {"r2", 16},
            {"options", 4}, {"r3", 8}};
        for (auto &b: B) if (n == b.n) return b.b;
        fprintf(stderr, "unknown button %s\n", n.c_str());
        exit(2);
    }

    int burst = 0;
    double slowBy = 1, slowFrom = 0, slowAt = 0;      // app time slowAt at real time slowFrom

    double slowClock(double real) { return slowAt + (real - slowFrom) / slowBy; }

    void slower(double times) {
        const double real = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        slowAt = slowBy == 1 && slowFrom == 0 ? real : slowClock(real);
        slowFrom = real;
        slowBy = times < 1 ? 1 : times;
        previewClock = slowClock;
    }

    void shot(const std::string &name) {
        const int w = 1920, h = 1080;
        std::vector<unsigned char> px((size_t) w * h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::ofstream f(outDir + name + ".ppm", std::ios::binary);
        f << "P6\n" << w << " " << h << "\n255\n";
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) f.write((const char *) &px[((size_t) y * w + x) * 4], 3);
        printf("shot %s\n", name.c_str());
        fflush(stdout);
    }

    void step() {
        if (started == 0) started = clockNow();
        if (at >= steps.size()) { app->quit(); return; }
        Step &s = steps[at];
        double t = clockNow() - started;
        bool done = false;
        if (s.cmd == "wait") {
            done = t >= s.n;
        } else if (s.cmd == "press") {
            if (pressPhase == 0 && pressesLeft == 0) pressesLeft = s.n > 0 ? (int) s.n : 1;
            if (pressPhase == 0) { SDL_JoystickSetVirtualButton(pad, button(s.arg), 1); pressPhase = 1; started = clockNow(); }
            else if (pressPhase == 1 && t > 0.06) { SDL_JoystickSetVirtualButton(pad, button(s.arg), 0); pressPhase = 2; started = clockNow(); }
            else if (pressPhase == 2 && t > 0.25) { pressPhase = 0; started = clockNow(); done = --pressesLeft == 0; }
        } else if (s.cmd == "down" || s.cmd == "up") {   // NEXT1-FIX1: a button held (down) and let go (up)
            SDL_JoystickSetVirtualButton(pad, button(s.arg), s.cmd == "down" ? 1 : 0);
            done = true;
        } else if (s.cmd == "open") {   // pages that only some builds have in their menus
#ifdef PS4IPTV_CONSOLE_TEST
            if (s.arg == "console-test") app->push(screens::makeConsoleTest(*app));
#endif
#ifdef PS4IPTV_ENGINEERING
            if (s.arg == "ui-measure") app->startInterfaceMeasurement();
#endif
            if (s.arg == "settings") app->push(screens::makeSettings(*app));
            if (s.arg == "downloads") app->push(screens::makeDownloads(*app));
            if (s.arg == "favorites") app->push(screens::makeFavorites(*app));
            if (s.arg == "local") app->push(screens::makeLocalMedia(*app));
            if (s.arg == "profiles") app->push(screens::makeProfiles(*app));
            if (s.arg == "connect" && app->profiles().active()) app->replaceAll(screens::makeConnect(*app, *app->profiles().active()));
            if (s.arg == "connect-refused" && app->profiles().active()) {
                iptv::Profile p = *app->profiles().active();
                p.id = "refused";
                p.server = "http://127.0.0.1:9";      // nothing listens there: the failure and its buttons
                app->replaceAll(screens::makeConnect(*app, p));
            }
            if (s.arg == "add-source") app->push(screens::makeSourceChooser(*app));
            if (s.arg == "onboarding") app->push(screens::makeOnboarding(*app));
            if (s.arg == "switcher") app->push(screens::makeSourceSwitcher(*app));
            if (s.arg == "playlists") app->push(screens::makeMyPlaylists(*app));
            if (s.arg == "search") app->push(screens::makeSearch(*app));
            if (s.arg == "stremio") screens::openStremio(*app);   // NG27-FIX1: the source chooser's Stremio card
            done = true;
        } else if (s.cmd == "where") {   // NEXT1-FIX1: the top screen, printed (never fails)
            const auto *screen = app->top();
            printf("where %s: %s\n", s.arg.c_str(), screen ? screen->name() : "(none)");
            fflush(stdout);
            done = true;
        } else if (s.cmd == "expect") {
            const auto *screen = app->top();
            const char *actual = screen ? screen->name() : "(none)";
            if (s.arg != actual) {
                fprintf(stderr, "expected screen %s, got %s\n", s.arg.c_str(), actual);
                exit(1);
            }
            printf("reached %s\n", actual);
            fflush(stdout);
            done = true;
        } else if (s.cmd == "slow") {   // slow <times>: the app's clock runs that much slower from now (1: as usual)
            slower(atof(s.arg.c_str()));
            done = true;
        } else if (s.cmd == "burst") {   // burst <name> <pictures>: one picture after another (with slow: a movement)
            shot(s.arg + "-" + std::to_string(++burst));
            done = burst >= (s.n > 0 ? (int) s.n : 8);
            burst = done ? 0 : burst;
        } else if (s.cmd == "shot") {
            shot(s.arg);
            done = true;
        } else if (s.cmd == "quit") {
            at = steps.size();
            return;
        }
        if (done) { at++; started = 0; }
    }
}

// native_host.cpp (v7_ui_preview_native only): the console's native drawing in place of OpenGL
void v7_preview_native_start() __attribute__((weak));
void v7_preview_next() __attribute__((weak));

extern "C" void v7_preview_swap(SDL_Window *w) {
    if (app != nullptr) step();
    static int early = 0;
    if (app == nullptr && getenv("PREVIEW_BOOT") != nullptr) {   // the loading screen, frame by frame (no script runs yet)
        shot("boot-" + std::to_string(++early));
    }
    if (v7_preview_next) v7_preview_next();
    SDL_GL_SwapWindow(w);
    SDL_Delay(8);
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: v7_ui_preview <script> <output dir>/\n"); return 2; }
    outDir = argv[2];
    std::ifstream f(argv[1]);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        Step s;
        in >> s.cmd;
        if (s.cmd.empty() || s.cmd[0] == '#') continue;
        if (s.cmd == "wait") in >> s.n; else { in >> s.arg; in >> s.n; }
        steps.push_back(s);
    }
    mkdir(APP_DATA_DIR, 0755);
    mkdir(APP_DATA_DIR "logs", 0755);
    std::ofstream(APP_DATA_DIR "force_redraw") << "1";   // every frame is drawn: the script runs per frame
    diag::init(APP_DATA_DIR "logs/");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    startup::tracker().begin(APP_DATA_DIR "logs/", "preview");
    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    int dev = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 20, 0);
    if (dev < 0) { fprintf(stderr, "virtual pad: %s\n", SDL_GetError()); return 1; }
    pad = SDL_JoystickOpen(dev);
    if (v7_preview_native_start) v7_preview_native_start();
    App *a = new App();
    if (const char *hz = getenv("PREVIEW_HZ")) {   // the preview has no screen whose refresh rate could be measured
        enhance::Control::get().setScreenHz(atof(hz));
    }
    if (a->startupFailed()) { fprintf(stderr, "renderer failed\n"); return 1; }
    app = a;
    a->run();
    app = nullptr;
    diag::shutdown();
    _Exit(0);   // previews only: teardown order is covered by tests/v7-hwdec-player-*
}
