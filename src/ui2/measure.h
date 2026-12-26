// The interface measurement (Settings > Advanced of an engineering build): the real pages go through fixed steps by button
// presses made here at the controller's own rate, and every pass of the main loop is timed. Nothing is played, no source is asked for a stream (the source lists are made here), no setting or saved entry
// changes. The result: one ZIP as every report (console, then USB).
//
// What is measured for each step
//   frame     time between two pictures that were drawn one after the other (waits for the screen are in it)
//   work      of such a pass, what the main thread worked: without the time it waited in present()
//   answer    from a press to the picture that shows its result being on the screen
//   gpu       the graphics processor's time per picture (average and worst; the native path's own clock)
//   settle    waits of the main thread for the graphics processor before texture memory was given back or written
//   uploads, textures, bytes in textures before and after
// "late" counts frames longer than one and a half refreshes. The numbers say what this console did; nothing is judged here.

#ifndef PS4IPTV_UI2_MEASURE_H
#define PS4IPTV_UI2_MEASURE_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "frame_stats.h"
#include "../platform/input.h"

class App;

namespace ui2 {

    class Measure {
    public:
        explicit Measure(App &app);

        ~Measure();

        // the viewer's own presses: Circle ends the measurement, everything else is left out
        void watch(const std::vector<InputEvent> &events);

        // this pass's presses
        const std::vector<InputEvent> &next(double now);

        // a pass ended: it began at `from`; drew: it drew a picture
        void passed(double from, double now, bool drew);

        bool done() const { return finished; }

    private:
        struct Step {
            std::string name;
            double seconds = 0, settle = 0;
            std::function<void()> setUp;
            std::function<PadButton(double)> held;   // the button held down t seconds into the step (Count: none)
            std::function<void(double)> run;         // more than buttons (pages opened and closed)
        };

        struct Native {
            unsigned long long samples = 0, uploads = 0, uploadedBytes = 0, refused = 0, presents = 0;
            double gpuMs = 0, settleMs = 0, worstMs = 0;
            size_t textures = 0, textureBytes = 0;
        };

        static Native native();

        void plan();

        void begin(double now);

        void end();

        void finish();

        App &app;
        std::vector<Step> steps;
        size_t at = 0;
        enum class Stage { SetUp, Settle, Run } stage = Stage::SetUp;
        double since = 0, lastDrawn = -1, pressedAt = -1;
        bool drewBefore = false;
        std::vector<input::KeyRepeater> keys;
        std::vector<InputEvent> events;
        Times frames, work, answers;
        double presentBefore = 0;
        Native before;
        std::string table;
        bool finished = false, cancelled = false;
        int opened = 0;
    };
}

#endif // PS4IPTV_UI2_MEASURE_H
