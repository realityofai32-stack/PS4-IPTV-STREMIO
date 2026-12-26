// Base class for full screens and modal overlays.

#ifndef PS4IPTV_APP_SCREEN_H
#define PS4IPTV_APP_SCREEN_H

#include <functional>
#include <memory>

#include "cross2d/c2d.h"
#include "../platform/input.h"
#include "../platform/keyboard_logic.h"
#include "../images/image_loader.h"
#include "../ui2/layer.h"

class App;

class Screen : public c2d::RectangleShape {

public:

    explicit Screen(App &app, bool modal = false);

    ~Screen() override;

    virtual const char *name() const = 0;

    virtual void onEnter() {}

    virtual void onResume() {}   // top again after the screen above was closed

    virtual void onPause() {}    // another screen opened above

    virtual void onAppExit() {}  // the app is closing (every screen on the stack, top first)

    // the system's interface came over V7 (PS button: home screen, quick menu, power menu; V7 in the background) or
    // left it (every screen on the stack, top first). A close or "Turn off PS4" can follow at any moment and ends the
    // process without notice: write what must survive now (app/system_ui_pause.h)
    virtual void onSystemUi(bool over) { (void) over; }

    // §15: a section's own page on the navigation's tab row (screens::Section as int: Home, Discover, Live TV, Movies,
    // Series, Local Media); 0 = none. Sub-pages, details, players and the icon pages (Search, Favorites, Downloads,
    // Settings) return 0 (the icon pages are destinations: navSection).
    virtual int topSection() const { return 0; }

    // NEXT1-FIX1: the navigation destination this page is (screens::Section as int): the tabs' pages (topSection)
    // and the icon pages' first screens (Search, Favorites, Downloads, Settings); 0 = none. NEXT2 §5: on every such
    // page L1 / R1 open the previous / next destination before the page sees them, and a held L1 / R1 walks the
    // navigation (App::switchSection); the page's own tabs, filters and categories are L2 / R2.
    virtual int navSection() const { return topSection(); }

    // the user switched between the controller and the keyboard (actions::tracker()): hint bars redraw themselves;
    // screens with key names inside their texts (screens::keyName) set them again
    virtual void onInputDeviceChanged() {}

    virtual void handleInput(const InputEvent &event) = 0;

    // A physical keyboard key. Text entry screens take characters and editing keys and return true; anything a
    // screen does not take is turned into the matching controller button (App::onKey): arrows move, Enter is
    // Cross, Escape / Backspace are Circle, Page Up / Down are L2 / R2.
    virtual bool handleKey(const kbd::Event &event) {
        (void) event;
        return false;
    }

    // every logic frame while this screen is on top
    virtual void tick(double now) { (void) now; }

    // true while an animation needs continuous redraws
    virtual bool animating() const { return false; }

    // pictures this page will probably need next, most likely first (ui2/pictures_ahead.h): asked while it rests
    virtual void likely(std::vector<ImageLoader::Likely> &out) const { (void) out; }

    // keeps receiving tick() while a modal screen (the choice picker) is on top of it: the video player's playback
    // supervision, progress and video frames go on behind the darkened picker
    virtual bool ticksUnderModal() const { return false; }

    bool isModal() const { return modal; }

    bool arriving() const { return entrance.running(); }

    // Left does nothing here (the focus is in the page's first column): it opens the side menu
    virtual bool atLeftEdge() const { return false; }

    // the side menu opens over the page
    virtual void onMenu() {}

    // a modal screen that covers the whole picture: the pages below it are not drawn (a player goes on: its video is
    // what keeps mpv running)
    virtual bool coversBelow() const { return false; }

    // how the page comes in (ui2/layer.h): from below by default (a dialog); a panel from its side; None: it has
    // movements of its own (the players)
    enum class Arrival { Page, Rise, Panel, None };

    virtual Arrival arrival() const { return modal ? Arrival::Rise : Arrival::Page; }

    void arrive(float dx, float dy, double seconds, bool stillFrame);

    void onDraw(c2d::Transform &transform, bool draw) override;

protected:

    // wraps a job completion callback so it does nothing once this screen is gone
    template<typename F>
    std::function<void()> guarded(F f) {
        std::weak_ptr<bool> w = alive;
        return [w, f]() {
            if (w.lock()) {
                f();
            }
        };
    }

    // the same for menu / dialog choices (onChoice(index))
    template<typename F>
    std::function<void(int)> whileAlive(F f) {
        std::weak_ptr<bool> w = alive;
        return [w, f](int choice) {
            if (w.lock()) {
                f(choice);
            }
        };
    }

    void redraw();

    App &app;

private:

    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    bool modal;
    ui2::Entrance entrance;
    bool stillFrame = false;
};

#endif // PS4IPTV_APP_SCREEN_H
