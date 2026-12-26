// One FFmpeg filter instance (mpv makes a new one after every seek): the pictures of a video on their way through the
// processing, without holding up mpv's thread.
//
//   mpv's thread     push() and pull(): hands pictures over and takes finished ones. It decides what is done with
//                    each picture, and is the only one that creates, shares or releases FFmpeg's frames. It waits only
//                    when the queue is full (or at the end) and its oldest picture is not ready.
//   the feeder       one thread for the pictures in order: NG18 Picture Restoration (measured here, restored by the
//                    graphics processor: restoration.h) and the small copies for the motion search
//   the pool         the pairs, several at once, each on one thread (task_pool.h). The oldest comes first.
//
// Both run below the app's other threads. A pair never depends on another one, so what is shown does not depend on
// which thread was faster.
//
// Closing (a seek, the end of playback) stops running pairs after a few rows of blocks.

#ifndef PS4IPTV_PLAYER_ENHANCE_SESSION_H
#define PS4IPTV_PLAYER_ENHANCE_SESSION_H

#include <condition_variable>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <deque>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <vector>

#include "pipeline.h"
#include "pull_clock.h"
#include "repeats.h"
#include "select_budget.h"
#include "task_pool.h"
#include "v7video_bridge.h"

namespace enhance {

    // Includes the source picture held for the next pair. Network and decoder buffers are separate. With 6, up to five
    // pairs are made at the same time, one for each worker of the shared pool, and a pair has five source intervals
    // (200 ms at 25 fps; NG5 had 4: 120 ms). Pair times on the console had p95 88 and p99 106 ms with Match screen. A
    // simulation misses fewer deadlines with 6. Not measured on a console yet.
    constexpr int LIVE_LOOKAHEAD = 6;

    // NATIVE6: groups on their way for a film, beyond the pool's threads. NATIVE5-FIX6's console run (play-restore-60,
    // 1080p24 -> 60 with restoration): the room (threads + 2 = 7 groups, 292 ms at 24 fps) was full (queue 5.0, ready
    // 0.5); a pair took p50 155 ms, p95 228, worst 452 (about 100 ms of it waiting for the GPU, 82 % busy plus the
    // compositor's 7 %); and 14-20 of about 440 made pictures missed their time after waiting ~10 ms. Two more groups
    // (375 ms) start every pair 83 ms earlier against the same deadlines: a GPU below 100 % on average can then catch up
    // after a busy moment. Films without restoration keep NATIVE5's room (they pass: play-film-all 0-6 missed of 3380).
    constexpr int FILM_ROOM_EXTRA = 2;
    constexpr int FILM_RESTORE_ROOM_EXTRA = 4;

    // NATIVE6 A/B (console_test_screen.cpp): NATIVE5-FIX5's room for restored films (threads + 2) and its 24-slot frame
    // pool; the product: false
    inline std::atomic<bool> &fix5LookaheadFlag() {
        static std::atomic<bool> on{false};
        return on;
    }

    inline void setFix5Lookahead(bool on) { fix5LookaheadFlag().store(on); }

    inline bool fix5Lookahead() { return fix5LookaheadFlag().load(); }

    // UI6: the room in time, not in groups. The UI5A console run (film-24, 1080p24 -> 60): the graphics processor 49 %
    // and the workers 14 % busy, a pair p50 66 ms, but its worst 310-406 ms (hard scenes; with either engine), and the 7
    // groups are 292 ms: 21 pictures missed, all in such moments. Half a second holds every pair measured there. Only
    // after the first pictures (a start and a seek wait as before), only for sources of film rates up to 1080p.
    constexpr double FILM_ROOM_SECONDS = 0.5;
    constexpr int FILM_ROOM_MOST = 18;

    // the room of a film's queue (groups, the held source included) after its first pictures; fps: the source's pictures
    // a second on the screen (0: not known)
    inline int filmRoom(int threads, bool restoring, double fps) {
        const int groups = threads + (restoring && !fix5Lookahead() ? FILM_RESTORE_ROOM_EXTRA : FILM_ROOM_EXTRA);
        if (fix5Lookahead() || !(fps > 0)) return groups;
        return std::max(groups, std::min(FILM_ROOM_MOST, (int) std::ceil(FILM_ROOM_SECONDS * fps) + 1));
    }

    // Makes everything that lives as long as the app (the pool's threads, the shared work memory). Called before the
    // filter is switched on: it then starts in the same way before playback and during it. Again: nothing happens.
    // false: no threads could be made (the processing still works, on mpv's thread).
    bool prepareProcessing();

    // It was called in this run of the app.
    bool processingPrepared();

    class VideoSession {
    public:
        // frames is copied. usable: the format is 8-bit 4:2:0 (the size is checked here)
        VideoSession(const V7VideoFrames &frames, int width, int height, bool usable, TaskPool &pool);

        ~VideoSession();

        VideoSession(const VideoSession &) = delete;

        VideoSession &operator=(const VideoSession &) = delete;

        bool wantsInput() const;

        void push(void *frame);

        int pull(bool ended, void **frame);   // V7VIDEO_*

        // false: the processor or the system cannot run the processing (it needs AVX on the PS4 build)
        static bool supported();

    private:
        struct Picture;
        struct Pair;

        struct Item {                          // one picture to show
            std::shared_ptr<Picture> source;   // this source picture (filtered) ...
            std::shared_ptr<Pair> pair;        // ... or picture `output` of this pair
            size_t output = 0;
            double time = 0;
            bool substitute = false;           // source frame in an interpolation slot
            bool backlog = false;             // generation skipped to bound outstanding live jobs
            bool last = false;                 // of the items one push() added
            double interval = 0;               // its share of the time (last only), 0 = not known
            std::shared_ptr<Picture> worked;   // the picture whose preparation belongs to it (last only)
            std::shared_ptr<Pair> reportPair;
        };

        const V7VideoFrames frames;
        const int w, h;
        const bool processor, usable;
        TaskPool &pool;
        uint64_t sessionId = 0;

        // mpv's thread only
        Cadence cadence;
        Repeats repeats;                       // UI7: film in a faster stream (repeats.h)
        std::shared_ptr<Picture> compared;     // ... the last source picture that was not left out
        double filmFps = 0;                    // ... logged at each change
        bool restoreSpeedLimited = false;      // §12: restoration paused by the speed (logged at each change)
        int autoRestore = -1;                  // NATIVE5: Auto's last state, logged at each change (-1: none yet)
        bool motionYielding = false;           // NATIVE5-FIX3: 4K's smoothing gave way (logged at each change)
        bool lightEngine = false;              // NATIVE5-FIX1: the motion engine's last state (logged at each change)
        double speed = 1;                      // §12: the playback speed the pictures are planned at (screen time)
        double grid;
        bool memoryFailed = false;
        bool restoreLogged = false;            // NG18: the last "restoration possible" logged
        bool newInput = true, priming = false, pulled = false, delivered = false;
        bool primeRestoring = false;           // NATIVE5: restoration was on at the first input (pull)
        bool liveMiss = false;
        PullClock films;                       // NG28-FIX1: mpv's thread: when a film's picture is needed
        // NATIVE5-FIX2: for the workers: deadline(pts) - pts of the pull clock (NaN: not known)
        std::atomic<double> filmOffset{std::numeric_limits<double>::quiet_NaN()};
        SelectBudget budget;                   // NATIVE5-FIX3: which engine makes a film pair (select_budget.h)
        double gatePixelRate = 0;              // NATIVE5-FIX4: the film gate's prior (mpv's thread)
        bool gateRestoring = false;
        int gateSeen = -1;                     // NATIVE5-FIX4: the gate's state last logged
        uint64_t filmLate = 0, reportedLate = 0;   // film pictures replaced at their time (mpv's thread)
        std::shared_ptr<Pair> firstPair;
        std::shared_ptr<Picture> held;         // shown when the next one is here (motion smoothing)
        std::deque<Item> items;
        int groups = 0, room = 1;
        uint64_t pairNumber = 0;
        int waitLogs = 0;                                    // mpv's thread: lines about long waits so far
        double waited = 0;                     // since the last report
        double secondStart = -1;               // the output rate
        uint64_t second = 0;
        std::vector<std::shared_ptr<Picture>> pictures;   // every one that still has frames: released here,
        std::vector<std::shared_ptr<Pair>> pairs;         // when nobody else uses them

        // shared, with `mutex` (`stop` without it)
        mutable std::mutex mutex;
        std::condition_variable changed;
        std::deque<std::shared_ptr<Picture>> waiting;     // for the feeder
        int jobs = 0;                                     // pairs given to the pool that are not finished
        bool quitting = false;
        Stop stop{false};

        pthread_t feeder{};
        bool feeding = false;

        // the feeder's (NG18 restoration)
        restoration::Adaptive adaptive;
        restoration::Strength lastStrength;
        uint64_t restoreCount = 0, restoreFailures = 0;

        bool ready(const Item &item) const;    // with the mutex

        int ahead() const;                     // groups of `items` that are complete
        int aheadLocked() const;               // ... with `mutex` held

        void collect();

        void accept(const std::shared_ptr<Picture> &p, void *raw);

        // NG11: a new frame like `like`: in the GPU's frame pool when the app can make one there, else the filter's
        enum { FRAME_SOURCE = 0, FRAME_OUTPUT = 1 };   // gpu::FramePool::Kind

        void *makeFrame(void *like, int kind);

        bool takeReport(const Item &item);

        void countOutput(double time, bool generated, bool fullQuality, bool elsewhere, bool substitute, bool sceneCut,
                         bool tooDifferent);

        static void *feed(void *self);

        void prepare(Picture &p);

        void restoreOne(Picture &p, uint64_t sourceKey);

        void finishPicture(const std::shared_ptr<Picture> &p);

        void render(Pair &pair);
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_SESSION_H
