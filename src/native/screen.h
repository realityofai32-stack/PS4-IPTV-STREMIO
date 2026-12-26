// SPDX-License-Identifier: GPL-3.0-only
// V7 native video path: the whole picture. The app draws its interface through gl_shim.h, the player hands over the
// decoded picture where the decoder left it (no copy), and present() lets the graphics processor make one display
// buffer of both (ui.cl, compose.cl). NATIVE4: the main thread sends the work and goes on; a thread of its own waits for
// the graphics processor and for the picture's time and hands it to the output. Two pictures may wait while
// another is made, so neither a busy graphics processor nor a slow pass of the app costs a refresh by itself (NATIVE3's
// console run: play-restore-60 lost 13 pictures a second that way, NEXT4 with its swap queue none). These functions: the
// main thread only.
#ifndef V7_NATIVE_SCREEN_H
#define V7_NATIVE_SCREEN_H

#include <cstdint>
#include <functional>
#include <string>

#include "compose_tables.h"
#include "ui_raster.h"

namespace native {

    // a decoded 4:2:0 picture and where it goes
    struct VideoPicture {
        const uint8_t *plane[3] = {nullptr, nullptr, nullptr};   // Y, Cb (or CbCr), Cr: the first pixel to show
        uint32_t pitch[3] = {0, 0, 0};                           // bytes
        uint32_t format = 0;                                     // NF_* (compose_tables.h)
        int width = 0, height = 0;                               // what is shown of it, in its own pixels
        int x = 0, y = 0, w = 0, h = 0;                          // where on the screen
        Source colour;
        uint64_t serial = 0;                                     // another one for every other picture

        // mpv's subtitles and messages: premultiplied B G R A, at (textX, textY) on the screen; nullptr: none
        const uint32_t *text = nullptr;
        int textX = 0, textY = 0, textW = 0, textH = 0, textPitch = 0;   // pitch: pixels
        uint32_t textSerial = 0;
    };

    // When PQ and HLG pictures switch the output to HDR10. Automatic: the system says the connected screen takes
    // BT.2020 PQ (asked again before every film); On: whatever it says.
    enum class HdrMode { Off, Automatic, On };

    struct ScreenStats {
        uint64_t presents = 0, repeats = 0, videoPictures = 0, copied = 0, failures = 0;
        uint64_t missed = 0;                // vertical blanks that passed while a picture was due and not yet made
        uint64_t roomWaits = 0;             // passes that had to wait for the picture before the last one to be shown
        uint64_t caughtUp = 0;              // NATIVE5: late video pictures left out after a full queue (catchUp)
        uint64_t steadied = 0;              // UI10: pictures close to a refresh, kept in their rhythm (steady.h)
        double roomWaitMs = 0, settleMs = 0;
        uint64_t gpuSamples = 0;
        double gpuTotalMs = 0, gpuWorstMs = 0, waitTotalMs = 0, waitWorstMs = 0;
        bool hdr = false;                   // the output is in HDR10 now
        uint64_t hdrSwitches = 0, hdrRefused = 0;
        std::string colour;                 // how the last video picture is converted
        int width = 0, height = 0;
        double hz = 0;
    };

    // How much later than mpv asks every picture of a film is shown: a refresh more for the graphics processor and for the
    // app's slow passes. The sound is as much later (Playback adds it to mpv's audio-delay), so they stay together.
    constexpr double PICTURES_LATER = 0.0167;

    namespace screen {

        // Video output, graphics processor, buffers, and the GL subset on top. Again after a failure: no.
        bool open(int width, int height, std::string &error);

        bool isOpen();

        // everything waited for, buffers given back to the system's output, and the output closed. Before the process
        // ends: NATIVE2 ended with CE-34878-0 with the output still open
        void close();

        // The picture behind the interface from now on. Its memory has to stay valid until settleVideo() says so.
        void setVideo(const VideoPicture &picture);

        // Returns when nothing sent reads a picture older than `oldestKept` any more (VideoPicture::serial).
        void settleVideo(uint64_t oldestKept);

        // No picture from now on; when it returns nothing sent reads one.
        void clearVideo();

        // The app is drawing its video now: what was drawn before is behind it (the whole screen is the video's).
        void drawVideo();

        // Before the app draws: if the pass before ended with a video over the whole screen, what is drawn before this
        // pass's drawVideo() is not kept (a page of text behind a film cost the console 8 ms of every picture).
        void beginDrawing();

        // the pass before left out what it drew and no video came after all: the app has to draw once more
        bool drawAgain();

        // When the next present() shows something new: not before `until` (seconds(), 0: at once), and `shown` runs on
        // the main thread afterwards, with the time it was on the screen.
        void atTime(double until, std::function<void(double)> shown);

        // Runs over and over while the next present() waits for something; true: what the app waits for is there.
        void whileWaiting(std::function<bool()> idle);

        // Makes the picture. Without a video: returns when it is on the screen (as a swap with an interval of 1). With
        // one: when the app should make its next pass (a new video picture, or about a refresh later).
        void present();

        double seconds();   // the clock of atTime()

        double refreshHz();   // the output's vertical blanks, measured (0: not yet)

        void setHdr(HdrMode mode);

        HdrMode hdr();

        enum class HdrScreen { Unknown, No, Yes };   // what the system says of the connected screen

        HdrScreen hdrScreen();

        bool hdrWanted();   // an HDR picture would be shown as HDR10 now (the mode, the screen, no refusal so far)

        // An HDR picture comes soon: the output switches now, while the film is still held, not in its first second.
        void expectHdr();

        bool hdrSettled();   // nothing expected, or the output has switched (or will not)

        // memory the graphics processor reads where it is (the app's heap, the frame pool); other pictures are copied
        void readable(const void *memory, size_t bytes);

        const ScreenStats &stats();

        std::string summary();   // a line for the log and the reports
    }
}

#endif
