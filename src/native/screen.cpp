// SPDX-License-Identifier: GPL-3.0-only
#include "screen.h"
#include "steady.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include "../platform/log.h"
#include "../platform/termination.h"
#include "../platform/thread_tuning.h"
#include "../player/gpu/device.h"
#include "../player/gpu/frame_pool.h"
#include "../player/gpu/pm4.h"
#include "gl_shim.h"
#include "native_kernels.h"
#include "system.h"
#include "video_out.h"

namespace native::screen {

    namespace {
        constexpr double GPU_TIMEOUT = 5;          // seconds for one picture: after it nothing is sent any more
        constexpr double HDR_EXPECTED = 3;         // seconds an announced HDR picture may take (expectHdr)
        constexpr double HDR_HOLD = 2;             // seconds without an HDR picture before the output goes back
        constexpr size_t MIB = 1u << 20;
        // Pictures on their way: two waiting for the screen and one being made, with the one on the screen the four
        // display buffers. Each has its own commands, lists, tables and interface layer.
        constexpr int SLOTS = 4;
        constexpr int PRESENTER_PRIORITY = 460;    // before the app, decoding and sound (480): it mostly sleeps
        constexpr double PASS_SECONDS = 0.021;     // with a video: the app's next pass, without a new picture before
        // NATIVE5 catch-up: after this many passes in a row that had to wait for room, a video picture whose time has
        // passed while a newer one is made is not shown; at most once in CATCH_UP_GAP seconds
        constexpr int CATCH_UP_AFTER = 3;
        constexpr double CATCH_UP_GAP = 2;

        uint64_t address(const void *p) { return (uint64_t) (uintptr_t) p; }

        std::string hex(int rc) { return diag::format("0x%08x", (unsigned) rc); }

        // ---- lists of work, one for each slot: checked, sent, waited for ---------------------------------------------
        class Runner {
        public:
            bool open(gpu::Device &d, std::string &error) {
                device = &d;
                state.assign(STATE_WORDS, 0);
                const int rc = system::defaultState(state.data(), STATE_WORDS);
                unsigned packets = 0;
                const std::string wrong = pm4::walk(state.data(), STATE_WORDS,
                                                    [&](uint32_t, const uint32_t *, size_t, uint32_t) {
                                                        packets++;
                                                        return std::string();
                                                    });
                if (rc != (int) STATE_WORDS || !wrong.empty() || packets == 0) {
                    error = diag::format("the driver's default state is not usable (%d, %u packets) %s", rc, packets, wrong.c_str());
                    return false;
                }
                if (!device->map(true, CONTROL_BYTES, control, error)) {
                    return false;
                }
                memset(control.data, 0, CONTROL_BYTES);
                memcpy(control.data, nativekernels::CODE, nativekernels::CODE_BYTES);
                system::fence();
                return true;
            }

            // `use`: a slot whose last work has ended
            void begin(int use) {
                slot = use;
                broken.clear();
                argumentsUsed = 0;
                commands.start(word(at(slot) + COMMANDS_AT), COMMAND_WORDS, false);
                for (uint32_t w: state) {
                    commands.put(w);
                }
                commands.registers(pm4::RESOURCE_LIMITS, {0});
                commands.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});
                commands.registers(pm4::TMPRING_SIZE, {0});
                commands.registers(pm4::START_X, {0, 0, 0});
                commands.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS);
                commands.clock(address(control.data + at(slot) + RESULTS_AT + 256));
            }

            template<typename Args>
            void dispatch(const nativekernels::Kernel &kernel, const Args &args, uint32_t groupsX, uint32_t groupsY) {
                if (sizeof(args) > ARGUMENT_SLOT || argumentsUsed + ARGUMENT_SLOT > ARGUMENT_BYTES || groupsX == 0 || groupsY == 0
                    || kernel.argumentRegister + 2 > kernel.userRegisters || kernel.userRegisters > 16) {
                    broken = std::string("bad work for ") + kernel.name;
                    return;
                }
                uint8_t *place = control.data + at(slot) + ARGUMENTS_AT + argumentsUsed;
                argumentsUsed += ARGUMENT_SLOT;
                memset(place, 0, ARGUMENT_SLOT);
                memcpy(place, &args, sizeof(args));
                uint32_t user[16] = {};
                user[kernel.argumentRegister] = (uint32_t) address(place);
                user[kernel.argumentRegister + 1] = (uint32_t) (address(place) >> 32);
                const uint64_t code = address(control.data) + kernel.start;
                commands.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
                commands.registers(pm4::PGM_RSRC1, {kernel.rsrc1, kernel.rsrc2});
                commands.registers(pm4::NUM_THREAD_X, {64, 1, 1});
                commands.registers(pm4::USER_DATA_0, user, kernel.userRegisters);
                commands.packet(pm4::DISPATCH_DIRECT, {groupsX, groupsY, 1, 1}, true);
                commands.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
                commands.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
            }

            bool send(std::string &error) {
                if (device->stuck.load()) {
                    error = "earlier work never ended: nothing more is sent";
                    return false;
                }
                uint8_t *const results = control.data + at(slot) + RESULTS_AT;
                commands.clock(address(results + 512));
                commands.label(address(results), ++serial);
                while (!commands.overflow() && commands.size() % 8 != 0) {
                    commands.put(0x80000000u);
                }
                if (broken.empty() && commands.overflow()) {
                    broken = "the commands do not fit";
                }
                uint32_t *const list = word(at(slot) + COMMANDS_AT);
                if (broken.empty()) {
                    broken = pm4::checkOwn(list + STATE_WORDS, commands.size() - STATE_WORDS);
                }
                if (!broken.empty()) {
                    error = "not sent: " + broken;
                    return false;
                }
                __atomic_store_n(reinterpret_cast<uint32_t *>(results), 0u, __ATOMIC_RELEASE);
                memset(results + 256, 0, 8);
                memset(results + 512, 0, 8);
                system::fence();
                expected[slot] = serial;
                sent[slot] = system::seconds();
                const int rc = device->submit(list, (uint32_t) commands.size() * 4);
                if (rc != 0) {
                    error = "sceGnmSubmitCommandBuffers: " + hex(rc);
                    return false;
                }
                if (const int done = system::submitDone(); done != 0) {
                    // the work itself was accepted: it is waited for as any other
                    LOG_E("native", "sceGnmSubmitDone: %s", hex(done).c_str());
                }
                return true;
            }

            // any thread, for a slot that was sent
            bool done(int of) const {
                return __atomic_load_n(reinterpret_cast<uint32_t *>(control.data + at(of) + RESULTS_AT), __ATOMIC_ACQUIRE) == expected[of];
            }

            // until the slot's work has ended; `look` runs between the looks. One thread at a time.
            template<typename Look>
            bool await(int of, Look look, std::string &error) {
                for (int looks = 0; !done(of); looks++) {
                    // (the clock may jump while the console rests: also a number of looks)
                    if (device->stuck.load() || (system::seconds() - sent[of] > GPU_TIMEOUT && looks > 1000)) {
                        device->stuck.store(true);
                        error = "the graphics processor did not finish in time";
                        return false;
                    }
                    look();
                    system::sleep(100);
                }
                waitSeconds = system::seconds() - sent[of];
                uint64_t stamps[2];
                memcpy(&stamps[0], control.data + at(of) + RESULTS_AT + 256, 8);
                memcpy(&stamps[1], control.data + at(of) + RESULTS_AT + 512, 8);
                ticks = stamps[1] > stamps[0] ? stamps[1] - stamps[0] : 0;
                learnClock(stamps[1]);
                return true;
            }

            // of the last await(), for its thread: the graphics processor's own time (ms, 0 until its clock's rate is known)
            double gpuMs() const { return clockHz > 0 ? (double) ticks / clockHz * 1000 : 0; }

            double waitedMs() const { return waitSeconds * 1000; }

        private:
            static constexpr uint32_t STATE_WORDS = 256;
            // the code, then for every slot its commands, arguments and results
            static constexpr size_t CODE_SPACE = 128 * 1024, SLOT_BYTES = 128 * 1024, COMMANDS_AT = 0, COMMAND_WORDS = 8 * 1024,
                    ARGUMENTS_AT = 64 * 1024, ARGUMENT_BYTES = 16 * 1024, ARGUMENT_SLOT = 256, RESULTS_AT = 96 * 1024,
                    CONTROL_BYTES = 2 * MIB;
            static_assert(nativekernels::CODE_BYTES <= CODE_SPACE, "the code fits");
            static_assert(CODE_SPACE + SLOTS * SLOT_BYTES <= CONTROL_BYTES, "the slots fit");

            static constexpr size_t at(int slot) { return CODE_SPACE + (size_t) slot * SLOT_BYTES; }

            gpu::Device *device = nullptr;
            gpu::Memory control;
            pm4::Commands commands;
            std::vector<uint32_t> state;
            std::string broken;
            size_t argumentsUsed = 0;
            int slot = 0;
            uint32_t serial = 0, expected[SLOTS] = {};
            double sent[SLOTS] = {};
            uint64_t ticks = 0, firstTick = 0;
            double waitSeconds = 0, clockHz = 0, firstSeconds = 0;

            uint32_t *word(size_t at) { return reinterpret_cast<uint32_t *>(control.data + at); }

            void learnClock(uint64_t now) {   // from two pictures at least a second apart
                if (clockHz > 0 || now == 0) {
                    return;
                }
                const double t = system::seconds();
                if (firstTick == 0) {
                    firstTick = now;
                    firstSeconds = t;
                } else if (t - firstSeconds > 1) {
                    const double hz = (double) (now - firstTick) / (t - firstSeconds);
                    if (hz >= 1e6 && hz <= 2e9) {
                        clockHz = hz;
                    } else {
                        firstTick = 0;
                    }
                }
            }
        };

        // ---- texture memory: pieces of 32 MiB blocks of the graphics processor's own memory -----------------------------
        void settle();

        class Textures : public TextureMemory {
        public:
            static constexpr size_t BLOCK = 32 * MIB, UNIT = 4096, LIMIT = 768 * MIB;
            gpu::Device *device = nullptr;

            void *take(size_t bytes) override {
                bytes = (bytes + UNIT - 1) & ~(UNIT - 1);
                for (Block &b: blocks) {
                    if (void *p = from(b, bytes)) {
                        return p;
                    }
                }
                const size_t size = std::max(BLOCK, (bytes + 2 * MIB - 1) & ~(2 * MIB - 1));
                if (mapped + size > LIMIT) {
                    return nullptr;
                }
                Block b;
                std::string error;
                if (!device->map(true, size, b.memory, error)) {
                    LOG_E("native", "texture memory: %s (%zu MiB in use)", error.c_str(), mapped / MIB);
                    return nullptr;
                }
                mapped += size;
                b.free[0] = size;
                blocks.push_back(b);
                return from(blocks.back(), bytes);
            }

            void give(void *p) override {
                auto *at = static_cast<uint8_t *>(p);
                for (Block &b: blocks) {
                    if (at < b.memory.data || at >= b.memory.data + b.memory.bytes) {
                        continue;
                    }
                    const size_t offset = (size_t) (at - b.memory.data);
                    const auto used = b.used.find(offset);
                    if (used == b.used.end()) {
                        return;
                    }
                    auto piece = b.free.emplace(offset, used->second).first;
                    b.used.erase(used);
                    const auto next = std::next(piece);
                    if (next != b.free.end() && piece->first + piece->second == next->first) {
                        piece->second += next->second;
                        b.free.erase(next);
                    }
                    if (piece != b.free.begin()) {
                        const auto before = std::prev(piece);
                        if (before->first + before->second == piece->first) {
                            before->second += piece->second;
                            b.free.erase(piece);
                        }
                    }
                    return;
                }
            }

            void settle() override { screen::settle(); }

            size_t bytes() const { return mapped; }

        private:
            struct Block {
                gpu::Memory memory;
                std::map<size_t, size_t> free, used;   // offset -> bytes
            };
            std::vector<Block> blocks;
            size_t mapped = 0;

            static void *from(Block &b, size_t bytes) {
                for (auto it = b.free.begin(); it != b.free.end(); ++it) {
                    if (it->second < bytes) {
                        continue;
                    }
                    const size_t offset = it->first, rest = it->second - bytes;
                    b.free.erase(it);
                    if (rest > 0) {
                        b.free[offset + bytes] = rest;
                    }
                    b.used[offset] = bytes;
                    return b.memory.data + offset;
                }
                return nullptr;
            }
        };

        struct Group {
            int id = -1, first = 0;
            uint32_t voFormat = 0, outFormat = 0;
            gpu::Memory memory[SLOTS];
        };

        // what one picture on its way needs for itself
        struct Slot {
            gpu::Memory layer, lists, tables, staging;
            std::string tableKey;
            uint64_t stagedSerial = 0;
            const uint8_t *stagedPlane[3] = {nullptr, nullptr, nullptr};
        };

        struct Job {
            uint64_t number = 0;         // 1, 2, 3, ...
            int slot = 0, buffer = 0;
            uint64_t video = 0;          // the picture it reads (0: none)
            double until = 0;
            double period = 0;           // s between two refreshes, as measured (0: not yet)
            std::function<void(double)> shown;
            bool skip = false;           // NATIVE5 catch-up: made, never handed to the screen (catchUp)
            // the presenter's answer
            bool ok = false;
            double gpuMs = 0, waitedMs = 0, shownAt = 0;
            uint64_t missed = 0;
            bool steadied = false;
            std::string error;
        };

        // a copy of mpv's text: mpv draws the next one into the same memory
        struct TextCopy {
            gpu::Memory memory;
            uint32_t serial = 0;
            bool valid = false;
            uint64_t lastJob = 0;        // the last picture that reads it
        };

        struct State {
            bool open = false, closed = false, failed = false;
            int width = 0, height = 0, pitch = 0;
            gpu::Device *device = nullptr;
            Runner runner;
            Textures textures;
            VideoOut output;
            Group sdr{-1, 0, VO_A8R8G8B8_SRGB, NO_ARGB8, {}}, pq{-1, SLOTS, VO_A2R10G10B10_BT2020_PQ, NO_A2RGB10, {}};
            int last = -1;               // the buffer given away last
            int64_t flips = 0;           // the presenter's; the main thread's only while nothing is on its way
            Slot slots[SLOTS];
            TextCopy texts[SLOTS];
            uint64_t sentJobs = 0;                  // the main thread's
            std::atomic<uint64_t> endedJobs{0};     // shown, or failed
            std::thread presenter;
            std::mutex lock;             // the three below
            std::condition_variable news;
            std::deque<Job> waiting, ended;
            bool stop = false;
            std::vector<std::pair<uint64_t, uint64_t>> reading;   // of the sent ones not known to have ended: number, video
            bool hasVideo = false, videoDrawn = false, videoLast = false, again = false;
            VideoPicture video;
            double lastSent = -1;        // when the graphics processor got work last
            HdrMode hdrMode = HdrMode::Off;
            bool hdrOn = false, hdrFailed = false;
            double lastHdrPicture = -1, hdrExpected = -1;
            HdrScreen hdrScreen = HdrScreen::Unknown;
            std::string tablesOf;        // the colours `tableWords` are for
            std::vector<uint32_t> tableWords;
            uint64_t lastHash = 0, lastInterface = 0;   // of the picture sent last, and of the interface in it
            bool lastValid = false;
            double until = 0;
            std::function<void(double)> shown;
            std::function<bool()> idle;
            uint64_t rateCount = 0, rateTime = 0;
            double rateHz = 0;
            struct Range { const uint8_t *from, *to; };
            std::vector<Range> ranges;
            ScreenStats stats;
            int errorsLogged = 0;
            int roomRun = 0;             // NATIVE5: passes in a row that waited for room
            double lastCatchUp = -1;
            SteadyRhythm steady;         // the presenter's
        } s;

        constexpr size_t PRIMITIVE_BYTES = 8 * MIB, BIN_BYTES = 4 * MIB;
        constexpr size_t TABLE_BYTES = NC_WORDS * 4;

        void problem(const std::string &text) {
            s.stats.failures++;
            if (s.errorsLogged++ < 20) {
                LOG_E("native", "%s", text.c_str());
            }
        }

        bool registerGroup(Group &g, std::string &error) {
            if (g.id >= 0) {
                return true;
            }
            void *addresses[SLOTS];
            const size_t bytes = ((size_t) s.pitch * (size_t) s.height * 4 + 2 * MIB - 1) & ~(2 * MIB - 1);
            for (int i = 0; i < SLOTS; i++) {
                if (g.memory[i].data == nullptr && !s.device->map(true, bytes, g.memory[i], error)) {
                    return false;
                }
                memset(g.memory[i].data, 0, bytes);
                addresses[i] = g.memory[i].data;
            }
            system::fence();
            const int rc = s.output.registerBuffers(g.first, addresses, SLOTS, g.voFormat, (uint32_t) s.width, (uint32_t) s.height,
                                                    (uint32_t) s.pitch);
            if (rc < 0) {
                error = "sceVideoOutRegisterBuffers: " + hex(rc);
                return false;
            }
            g.id = rc;
            return true;
        }

        // one after the other: with at most two pictures waiting for the screen the next one is free
        int nextBuffer(const Group &g) {
            return s.last >= g.first && s.last < g.first + SLOTS ? g.first + (s.last - g.first + 1) % SLOTS : g.first;
        }

        // hands a buffer to the output and returns when it is on the screen
        bool flip(int index, std::string &error) {
            const int rc = s.output.flip(index, ++s.flips);
            if (rc < 0) {
                error = "sceVideoOutSubmitFlip: " + hex(rc);
                return false;
            }
            if (!s.output.waitFlip(s.flips, 1)) {
                error = "a picture was not shown within a second";
                return false;
            }
            return true;
        }

        // ---- the presenter: waits for the graphics processor, then for the picture's time, then for the screen --------
        void process(Job &j) {
            VblankStatus v;
            uint64_t dueBlank = 0;
            bool due = false;
            if (j.video != 0 && !j.skip) {   // UI10: close to a refresh, its predecessors' rhythm decides (steady.h)
                const double since = s.output.vblank(v) == 0 ? VideoOut::sinceBlank(v) : -1;
                const uint64_t before = s.steady.count();
                j.until = s.steady.adjust(j.until, since >= 0 && since < 0.1 ? system::seconds() - since : 0, v.count, j.period);
                j.steadied = s.steady.count() != before;
            }
            const auto look = [&] {   // the vertical blanks from when the picture should have been handed over
                if (!due && system::seconds() >= j.until) {
                    due = s.output.vblank(v) == 0;
                    dueBlank = v.count;
                }
            };
            look();
            if (!s.runner.await(j.slot, look, j.error)) {
                j.error = "a picture was not made: " + j.error;
                return;
            }
            j.gpuMs = s.runner.gpuMs();
            j.waitedMs = s.runner.waitedMs();
            if (j.skip) {   // NATIVE5 catch-up: made (its slot is free again), not shown
                j.ok = true;
                return;
            }
            while (!exitflow::requested()) {
                const double left = j.until - system::seconds();
                if (left <= 0) {
                    break;
                }
                system::sleep((unsigned) (std::min(left, 0.001) * 1e6));
            }
            look();
            if (due && s.output.vblank(v) == 0 && v.count > dueBlank) {
                j.missed = v.count - dueBlank;
            }
            j.ok = flip(j.buffer, j.error);
            j.shownAt = system::seconds();
            if (j.video != 0) {
                if (j.ok && s.output.vblank(v) == 0) {
                    s.steady.shown(v.count);
                } else {
                    s.steady.reset();
                }
            }
        }

        void finish(Job &&j) {
            const uint64_t number = j.number;
            {
                std::lock_guard<std::mutex> hold(s.lock);
                s.ended.push_back(std::move(j));
            }
            s.endedJobs.store(number, std::memory_order_release);
        }

        void presenterLoop() {
            threads::setCurrent(PRESENTER_PRIORITY);
            LOG_I("native", "presenter: %s", threads::describe().c_str());
            while (true) {
                Job j;
                {
                    std::unique_lock<std::mutex> hold(s.lock);
                    s.news.wait(hold, [] { return s.stop || !s.waiting.empty(); });
                    if (s.waiting.empty()) {
                        return;
                    }
                    j = std::move(s.waiting.front());
                    s.waiting.pop_front();
                }
                process(j);
                finish(std::move(j));
            }
        }

        uint64_t unshown() { return s.sentJobs - s.endedJobs.load(std::memory_order_acquire); }

        // NATIVE5 (NATIVE4 console, play-gpu-live): one picture late at the start (the film began while the GPU checks
        // ran) and every later one stayed a refresh late, as long as the video lasted: with as many pictures as
        // refreshes a full queue never empties itself (21.5 ms after mpv's target instead of 0.5 - 16.5). When passes
        // keep waiting for room, the oldest picture still waiting for the presenter is left out if its time has passed:
        // one picture less, once, and the rest on time again. Never an interface picture, never two within
        // CATCH_UP_GAP seconds; counted (ScreenStats::caughtUp) and logged.
        void catchUp(double now) {
            if (s.lastCatchUp >= 0 && now - s.lastCatchUp < CATCH_UP_GAP) {
                return;
            }
            std::lock_guard<std::mutex> hold(s.lock);
            for (Job &j: s.waiting) {
                if (j.skip) {
                    continue;
                }
                if (j.video == 0 || j.until <= 0 || j.until >= now || &j == &s.waiting.back()) {
                    return;   // the oldest is not a late video picture, or there is no newer one behind it
                }
                j.skip = true;
                s.lastCatchUp = now;
                s.roomRun = 0;
                s.stats.caughtUp++;
                LOG_I("native", "presenter: a full queue for %d passes: a picture %.1f ms past its time is left out to "
                      "catch up (%llu so far)", CATCH_UP_AFTER, (now - j.until) * 1000, (unsigned long long) s.stats.caughtUp);
                return;
            }
        }

        // what the presenter finished: its numbers, and who wanted to know
        void deliver() {
            std::deque<Job> ended;
            {
                std::lock_guard<std::mutex> hold(s.lock);
                ended.swap(s.ended);
            }
            for (Job &j: ended) {
                if (j.waitedMs > 0) {
                    s.stats.waitTotalMs += j.waitedMs;
                    s.stats.waitWorstMs = std::max(s.stats.waitWorstMs, j.waitedMs);
                }
                if (j.gpuMs > 0) {
                    s.stats.gpuSamples++;
                    s.stats.gpuTotalMs += j.gpuMs;
                    s.stats.gpuWorstMs = std::max(s.stats.gpuWorstMs, j.gpuMs);
                }
                s.stats.missed += j.missed;
                s.stats.steadied += j.steadied;
                if (!j.ok) {
                    problem(j.error);
                    s.lastValid = false;
                    continue;
                }
                if (j.skip) {
                    continue;   // counted when it was chosen (catchUp)
                }
                s.stats.presents++;
                if (j.shown) {
                    j.shown(j.shownAt);
                }
            }
        }

        bool idle() {   // a short rest of the main thread while it waits; true: what the app waits for is there
            const bool wake = s.idle && s.idle();
            if (!wake) {
                system::sleep(250);
            }
            return wake;
        }

        // until at most `left` pictures wait for the screen
        void drain(uint64_t left) {
            while (unshown() > left) {   // (the presenter gives up on its own: GPU_TIMEOUT, the flip's second)
                if (idle()) {
                    system::sleep(250);
                }
            }
            deliver();
        }

        // forgets what the graphics processor has read; what is left may still be read
        void readingNow() {
            const uint64_t ended = s.endedJobs.load(std::memory_order_acquire);
            s.reading.erase(std::remove_if(s.reading.begin(), s.reading.end(), [&](const std::pair<uint64_t, uint64_t> &j) {
                return j.first <= ended || s.runner.done((int) (j.first % SLOTS));
            }), s.reading.end());
        }

        template<typename Wanted>
        void settleWhere(Wanted wanted) {
            const double start = system::seconds();
            bool waited = false;
            while (true) {
                readingNow();
                if (std::none_of(s.reading.begin(), s.reading.end(), wanted)) {
                    break;
                }
                waited = true;
                system::sleep(100);
            }
            if (waited) {
                s.stats.settleMs += (system::seconds() - start) * 1000;
            }
        }

        // nothing sent is still being worked on
        void settle() { settleWhere([](const std::pair<uint64_t, uint64_t> &) { return true; }); }

        // until the next vertical blank, as long as a swap would have taken; with a video until the app's next pass
        void waitPass(bool video) {
            const double start = system::seconds();
            VblankStatus v;
            const bool known = s.output.vblank(v) == 0;
            const uint64_t from = v.count;
            while (true) {
                if (idle()) {
                    return;
                }
                const double waited = system::seconds() - start;
                if (video ? waited >= PASS_SECONDS : !known ? waited >= 0.016 : waited >= 0.1) {
                    return;
                }
                if (!video && known && s.output.vblank(v) == 0 && v.count > from) {
                    return;
                }
            }
        }

        void measureRate() {
            VblankStatus v;
            if (s.output.vblank(v) != 0 || v.processTime == 0) {
                return;
            }
            if (s.rateCount == 0 || v.count < s.rateCount || v.processTime <= s.rateTime) {
                s.rateCount = v.count;
                s.rateTime = v.processTime;
                return;
            }
            const double t = (double) (v.processTime - s.rateTime) * 1e-6;
            if (t < 2) {
                return;
            }
            const double hz = (double) (v.count - s.rateCount) / t;
            s.rateCount = v.count;
            s.rateTime = v.processTime;
            if (hz < 20 || hz > 130) {
                return;   // the console rested, or the output was off
            }
            double rate = hz;
            for (double usual: {24000 / 1001.0, 50.0, 60000 / 1001.0, 120000 / 1001.0}) {
                if (std::fabs(hz / usual - 1) < 0.004) {
                    rate = usual;
                }
            }
            s.rateHz = rate;
        }

        // SDR <-> HDR10: the output shows black meanwhile. The refresh rate is left to the system: NATIVE2's console
        // refused every request that named one, also the rate it already had.
        void switchOutput(bool hdr) {
            drain(0);
            Group &from = s.hdrOn ? s.pq : s.sdr;
            std::string error;
            const int black = nextBuffer(from);
            memset(from.memory[black - from.first].data, 0, (size_t) s.pitch * (size_t) s.height * 4);
            system::fence();
            s.last = black;
            if (!flip(black, error)) {
                problem(error);
            }
            const double start = system::seconds();
            const int rc = s.output.configure(hdr ? COLORIMETRY_BT2020_PQ : COLORIMETRY_ANY, REFRESH_ANY);
            const double ms = (system::seconds() - start) * 1000;
            if (rc == 0 && hdr && !registerGroup(s.pq, error)) {
                LOG_E("native", "HDR buffers: %s", error.c_str());
                s.output.configure(COLORIMETRY_ANY, REFRESH_ANY);
            } else if (rc == 0) {
                s.hdrOn = hdr;
                s.stats.hdr = hdr;
                s.stats.hdrSwitches++;
                LOG_I("native", "output: %s (%.0f ms)", hdr ? "HDR10 (BT.2020 PQ)" : "SDR", ms);
                s.lastValid = false;
                s.rateCount = 0;   // measured again
                return;
            }
            LOG_E("native", "output: %s refused (0x%08x)", hdr ? "HDR10" : "SDR", (unsigned) rc);
            s.stats.hdrRefused++;
            s.hdrFailed = true;   // not asked again in this run
        }

        bool readableHere(const uint8_t *from, size_t bytes) {
            for (const State::Range &r: s.ranges) {
                if (from >= r.from && from + bytes <= r.to) {
                    return true;
                }
            }
            return gpu::FramePool::shared().holds(from, bytes);
        }

        // the planes where the graphics processor can read them: where they are, or a copy
        bool planesOf(Slot &slot, const VideoPicture &v, const uint8_t *out[3]) {
            const int planes = (v.format & NF_INTERLEAVED) ? 2 : 3;
            const size_t sample = (v.format & NF_WIDE) ? 2 : 1;
            size_t bytes[3] = {}, total = 0;
            bool direct = true;
            for (int i = 0; i < planes; i++) {
                const int rows = i == 0 ? v.height : (v.height + 1) / 2;
                const size_t columns = (size_t) (i == 0 ? v.width : (v.width + 1) / 2) * sample * ((v.format & NF_INTERLEAVED) && i > 0 ? 2 : 1);
                bytes[i] = (size_t) v.pitch[i] * (size_t) (rows - 1) + columns + 4;
                direct = direct && readableHere(v.plane[i], bytes[i]);
                total += (bytes[i] + 255) & ~(size_t) 255;
                out[i] = v.plane[i];
            }
            out[2] = planes == 2 ? out[1] : out[2];
            if (direct) {
                return true;
            }
            if (slot.stagedSerial == v.serial && slot.stagedPlane[0] != nullptr) {
                memcpy(out, slot.stagedPlane, sizeof(slot.stagedPlane));
                return true;
            }
            std::string error;
            if (slot.staging.bytes < total) {
                if (slot.staging.data != nullptr) {
                    s.device->unmap(slot.staging);
                    slot.staging = gpu::Memory();
                }
                if (!s.device->map(true, (total + 2 * MIB - 1) & ~(2 * MIB - 1), slot.staging, error)) {
                    problem("no memory for a copy of the picture: " + error);
                    return false;
                }
            }
            size_t at = 0;
            for (int i = 0; i < planes; i++) {
                memcpy(slot.staging.data + at, v.plane[i], bytes[i] - 4);
                slot.stagedPlane[i] = slot.staging.data + at;
                at += (bytes[i] + 255) & ~(size_t) 255;
            }
            slot.stagedPlane[2] = planes == 2 ? slot.stagedPlane[1] : slot.stagedPlane[2];
            slot.stagedSerial = v.serial;
            s.stats.copied++;
            memcpy(out, slot.stagedPlane, sizeof(slot.stagedPlane));
            return true;
        }

        // a copy of mpv's text that nothing sent reads while it is written (nullptr: none). `copy`: which one
        const uint32_t *textOf(const VideoPicture &v, int &copy) {
            const size_t bytes = (size_t) std::max(v.textW, 0) * (size_t) std::max(v.textH, 0) * 4;
            if (v.text == nullptr || bytes == 0 || v.textPitch < v.textW || bytes > 10 * MIB) {
                return nullptr;
            }
            for (int i = 0; i < SLOTS; i++) {
                if (s.texts[i].valid && s.texts[i].serial == v.textSerial) {
                    copy = i;
                    return reinterpret_cast<const uint32_t *>(s.texts[i].memory.data);
                }
            }
            copy = 0;
            for (int i = 1; i < SLOTS; i++) {   // the one not used for the longest time
                copy = s.texts[i].lastJob < s.texts[copy].lastJob ? i : copy;
            }
            TextCopy &t = s.texts[copy];
            const uint64_t reader = t.lastJob;
            settleWhere([reader](const std::pair<uint64_t, uint64_t> &j) { return j.first <= reader; });
            std::string error;
            if (t.memory.data == nullptr && !s.device->map(true, 10 * MIB, t.memory, error)) {
                problem("no memory for a copy of the text: " + error);
                return nullptr;
            }
            for (int y = 0; y < v.textH; y++) {
                memcpy(t.memory.data + (size_t) y * (size_t) v.textW * 4, v.text + (size_t) y * (size_t) v.textPitch, (size_t) v.textW * 4);
            }
            t.serial = v.textSerial;
            t.valid = true;
            return reinterpret_cast<const uint32_t *>(t.memory.data);
        }

        void loadTables(Slot &slot, const Source &source) {
            const std::string key = diag::format("%d %d %d %d %.1f %d %s", (int) source.matrix, source.fullRange, (int) source.transfer,
                                                 source.bt2020, source.peakNits, s.hdrOn, primariesName(source).c_str());
            if (key != s.tablesOf) {
                Display display;
                display.pq = s.hdrOn;
                Tables t = buildTables(source, display);
                if (!s.hdrOn) {
                    for (uint32_t i = 0; i < 256; i++) {
                        t.words[NC_LUT3 + i] = i * 4;   // the interface's 8-bit colours come out as they are, dithered or not
                    }
                }
                s.tableWords = std::move(t.words);
                s.tablesOf = key;
                if (t.summary != s.stats.colour) {
                    LOG_I("native", "colour: %s", t.summary.c_str());
                }
                s.stats.colour = t.summary;
            }
            if (key != slot.tableKey) {
                memcpy(slot.tables.data, s.tableWords.data(), TABLE_BYTES);
                slot.tableKey = key;
            }
        }
    }

    bool open(int width, int height, std::string &error) {
        if (s.open || s.failed) {
            error = s.failed ? "failed before" : "";
            return s.open;
        }
        s.failed = true;
        s.device = gpu::systemDevice();
        std::string info;
        // 1.1.1: the driver for the picture itself, on every console (gpu_gate.h Use::Output); the processing keeps
        // its own rule. 1.1.0 asked the processing's rule here and ended at its start off 13.02 (issue #5).
        if (s.device == nullptr || !s.device->openOutput(info, error) || !system::openDriver(error)) {
            error = "graphics processor: " + error;
            return false;
        }
        if (!s.output.load(info, error)) {
            error = "video output: " + error;
            return false;
        }
        const int handle = s.output.open();
        if (handle < 0) {
            error = "sceVideoOutOpen: " + hex(handle);
            return false;
        }
        Resolution r;
        const int rc = s.output.resolution(r);
        // always 1920x1080 (the app's own size); the system scales it to a 720p or 4K output
        s.width = width;
        s.height = height;
        s.pitch = (width + 63) & ~63;
        LOG_I("native", "video output: %s; the screen is %dx%d, %s (0x%08x); V7 draws %dx%d", info.c_str(), r.fullWidth, r.fullHeight,
              refreshName(r.refreshRate), (unsigned) rc, width, height);
        s.stats.width = r.fullWidth;
        s.stats.height = r.fullHeight;
        s.stats.hz = native::refreshHz(r.refreshRate);
        const size_t layer = ((size_t) s.pitch * (size_t) s.height * 4 + 2 * MIB - 1) & ~(2 * MIB - 1);
        bool memory = true;
        for (Slot &slot: s.slots) {
            memory = memory && s.device->map(true, layer, slot.layer, error)
                     && s.device->map(true, PRIMITIVE_BYTES + BIN_BYTES, slot.lists, error) && s.device->map(true, 2 * MIB, slot.tables, error);
        }
        if (!memory || !s.runner.open(*s.device, error) || !registerGroup(s.sdr, error)) {
            s.output.close();   // a process that ends with it open is ended by the system (NATIVE2)
            return false;
        }
        try {
            s.presenter = std::thread(presenterLoop);
        } catch (const std::system_error &e) {   // pictures are then shown by the main thread, one after the other
            LOG_E("native", "no thread for the presenter: %s", e.what());
        }
        s.textures.device = s.device;
        glshim::start(width, height, &s.textures);
        LOG_I("native", "splash screen hidden: %s", system::hideSplashScreen().c_str());
        s.failed = false;
        s.open = true;
        return true;
    }

    bool isOpen() { return s.open && !s.closed; }

    void close() {
        if (!isOpen()) {
            return;
        }
        s.closed = true;
        s.hasVideo = false;
        s.idle = nullptr;
        drain(0);
        if (s.hdrOn) {
            switchOutput(false);
        }
        if (s.presenter.joinable()) {
            {
                std::lock_guard<std::mutex> hold(s.lock);
                s.stop = true;
            }
            s.news.notify_all();
            s.presenter.join();
        }
        FlipStatus f;
        for (int i = 0; i < 200 && s.output.flipStatus(f) == 0 && f.pending > 0; i++) {
            system::sleep(1000);
        }
        const int pq = s.pq.id >= 0 ? s.output.unregisterBuffers(s.pq.id) : 0;
        const int sdr = s.output.unregisterBuffers(s.sdr.id), closed = s.output.close();
        LOG_I("native", "video output closed (buffers 0x%08x 0x%08x, output 0x%08x): %s", (unsigned) sdr, (unsigned) pq, (unsigned) closed,
              summary().c_str());
    }

    void setVideo(const VideoPicture &picture) {
        if (!s.hasVideo || picture.serial != s.video.serial) {
            s.stats.videoPictures++;
        }
        s.video = picture;
        s.hasVideo = true;
    }

    void settleVideo(uint64_t oldestKept) {
        settleWhere([oldestKept](const std::pair<uint64_t, uint64_t> &j) { return j.second != 0 && j.second < oldestKept; });
    }

    void clearVideo() {
        s.hasVideo = false;
        s.video = VideoPicture();
        for (TextCopy &t: s.texts) {
            t.valid = false;   // another player numbers its texts from the start
        }
        settle();
    }

    void beginDrawing() { glshim::cover(isOpen() && s.videoLast); }

    bool drawAgain() { return s.again; }

    void drawVideo() {
        glshim::cover(false);
        glshim::scene().clear(0);
        s.videoDrawn = true;
    }

    void atTime(double until, std::function<void(double)> shown) {
        s.until = until;
        s.shown = std::move(shown);
    }

    void whileWaiting(std::function<bool()> idle) { s.idle = std::move(idle); }

    double seconds() { return system::seconds(); }

    double refreshHz() { return s.rateHz; }

    void readable(const void *memory, size_t bytes) {
        const auto *from = static_cast<const uint8_t *>(memory);
        if (from != nullptr && bytes > 0) {
            s.ranges.push_back({from, from + bytes});
        }
    }

    void setHdr(HdrMode mode) {
        s.hdrMode = mode;
        if (mode != HdrMode::On && !isOpen()) {
            return;
        }
        uint64_t can = 0;
        if (isOpen() && !s.hdrOn) {   // the screen may have been changed since the last film
            const int rc = s.output.capability(can);
            const HdrScreen now = rc != 0 ? HdrScreen::Unknown : (can & CAPABILITY_BT2020_PQ) != 0 ? HdrScreen::Yes : HdrScreen::No;
            if (now != s.hdrScreen) {
                LOG_I("native", "the screen takes HDR10 (BT.2020 PQ): %s (0x%08x, capability 0x%llx)",
                      now == HdrScreen::Yes ? "yes" : now == HdrScreen::No ? "no" : "not known", (unsigned) rc, (unsigned long long) can);
                s.hdrFailed = false;   // another screen: a refusal of the one before says nothing about it
            }
            s.hdrScreen = now;
        }
    }

    HdrScreen hdrScreen() { return s.hdrScreen; }

    bool hdrWanted() {
        return isOpen() && !s.hdrFailed && (s.hdrMode == HdrMode::On || (s.hdrMode == HdrMode::Automatic && s.hdrScreen == HdrScreen::Yes));
    }

    void expectHdr() { s.hdrExpected = system::seconds(); }

    bool hdrSettled() {
        return s.hdrExpected < 0 || s.hdrOn || !hdrWanted() || system::seconds() - s.hdrExpected > HDR_EXPECTED;
    }

    HdrMode hdr() { return s.hdrMode; }

    void present() {
        struct Asked {   // for this picture only
            double until = s.until;
            std::function<void(double)> shown = std::move(s.shown);

            ~Asked() {
                s.until = 0;
                s.shown = nullptr;
                s.idle = nullptr;
            }
        } asked;
        UiScene &scene = glshim::scene();
        if (!isOpen()) {
            glshim::nextPicture();
            system::sleep(16000);
            return;
        }
        measureRate();
        const bool video = s.videoDrawn && s.hasVideo && s.video.width > 0 && s.video.height > 0 && s.video.w > 0 && s.video.h > 0;
        s.videoDrawn = false;
        s.videoLast = video;
        s.again = glshim::covered();
        glshim::cover(false);
        if (s.again) {   // the one on the screen stays; the next pass draws everything
            glshim::nextPicture();
            return;
        }
        if (unshown() > SLOTS - 2) {   // the next buffer is still on the screen
            const double start = system::seconds();
            if (video && ++s.roomRun >= CATCH_UP_AFTER) {
                catchUp(start);
            }
            drain(SLOTS - 2);
            s.stats.roomWaits++;
            s.stats.roomWaitMs += (system::seconds() - start) * 1000;
        } else {
            s.roomRun = 0;
        }
        deliver();
        // the output's mode
        const double now = system::seconds();
        const bool hdrPicture = video && s.video.colour.transfer != Transfer::Sdr;
        const bool hdrSoon = s.hdrExpected >= 0 && now - s.hdrExpected < HDR_EXPECTED;
        if (hdrPicture || hdrSoon) {
            s.lastHdrPicture = now;
        }
        if (hdrPicture) {
            s.hdrExpected = -1;
        }
        if (!s.hdrOn && (hdrPicture || hdrSoon) && hdrWanted()) {
            switchOutput(true);
        } else if (s.hdrOn && (!hdrWanted() || now - s.lastHdrPicture > HDR_HOLD)) {
            switchOutput(false);
        }
        int copy = 0;
        const uint32_t *text = video ? textOf(s.video, copy) : nullptr;
        if (text != nullptr) {
            UiTexture t;
            t.texels = text;
            t.width = t.pitch = s.video.textW;
            t.height = s.video.textH;
            t.generation = s.video.textSerial;
            scene.underlay(t, s.video.textX, s.video.textY);
        }
        // the same picture again: the one on the screen stays
        uint64_t hash = scene.hash();
        const uint64_t interface = hash;
        if (video) {
            hash = (hash ^ s.video.serial) * 1099511628211ull;
            hash = (hash ^ (uint64_t) (s.video.x + s.video.y * 4096 + (int64_t) s.video.w * 16777216)) * 1099511628211ull;
            hash = (hash ^ (uint64_t) (s.video.width + s.video.height * 65536)) * 1099511628211ull;
        }
        // (once a second it is made again: the system expects work and "this picture is done" from an app regularly)
        if (s.lastValid && hash == s.lastHash && now - s.lastSent < 1) {
            s.stats.repeats++;
            glshim::nextPicture();
            waitPass(video);
            deliver();
            return;
        }
        Job job;
        job.number = s.sentJobs + 1;
        job.slot = (int) (job.number % SLOTS);
        job.until = asked.until;
        job.period = s.rateHz > 0 ? 1 / s.rateHz : 0;
        job.shown = std::move(asked.shown);
        Slot &slot = s.slots[job.slot];
        bool layer = !scene.empty();
        if (layer) {
            scene.finish();
            if (scene.words().size() * 4 > PRIMITIVE_BYTES || scene.bins().size() * 4 > BIN_BYTES) {
                problem(diag::format("the interface is too large to draw (%zu primitives)", scene.count()));
                layer = false;
            }
        }
        const Group &group = s.hdrOn ? s.pq : s.sdr;
        job.buffer = nextBuffer(group);
        s.runner.begin(job.slot);
        if (layer) {
            memcpy(slot.lists.data, scene.words().data(), scene.words().size() * 4);
            memcpy(slot.lists.data + PRIMITIVE_BYTES, scene.bins().data(), scene.bins().size() * 4);
            nativekernels::UiArgs a;
            a.prims = address(slot.lists.data);
            a.bins = address(slot.lists.data + PRIMITIVE_BYTES);
            a.out = address(slot.layer.data);
            a.outPitch = (uint32_t) s.pitch;
            a.outW = (uint32_t) s.width;
            a.outH = (uint32_t) s.height;
            a.binsX = scene.binsX();
            a.clear = scene.clearColour();
            s.runner.dispatch(nativekernels::ui, a, ((uint32_t) s.width + 7) / 8, ((uint32_t) s.height + 7) / 8);
            if (text != nullptr) {
                s.texts[copy].lastJob = job.number;
            }
        }
        nativekernels::ComposeArgs c;
        c.table = address(slot.tables.data);
        c.luma = c.cb = c.cr = c.table;   // (nothing is read without a video rectangle)
        c.out = address(group.memory[job.buffer - group.first].data);
        c.ui = layer ? address(slot.layer.data) : c.table;
        c.uiPitch = layer ? (uint32_t) s.pitch : 0;
        c.outPitch = (uint32_t) s.pitch;
        c.outW = (uint32_t) s.width;
        c.outFormat = group.outFormat;
        c.srcW = c.srcH = c.taps = 1;
        const uint8_t *planes[3];
        if (video && planesOf(slot, s.video, planes)) {
            const VideoPicture &v = s.video;
            job.video = v.serial;
            c.luma = address(planes[0]);
            c.cb = address(planes[1]);
            c.cr = address(planes[2]);
            c.fmt = v.format;
            c.lumaPitch = v.pitch[0];
            c.chromaPitch = v.pitch[1];
            c.srcW = (uint32_t) v.width;
            c.srcH = (uint32_t) v.height;
            c.dstX = (uint32_t) v.x;
            c.dstY = (uint32_t) v.y;
            c.dstW = (uint32_t) v.w;
            c.dstH = (uint32_t) v.h;
            c.stepX = (uint32_t) (((uint64_t) v.width << 16) / (uint32_t) v.w);
            c.stepY = (uint32_t) (((uint64_t) v.height << 16) / (uint32_t) v.h);
            c.taps = tapsFor(c.stepX, c.stepY);
            loadTables(slot, v.colour);
        } else {
            loadTables(slot, Source());
        }
        s.runner.dispatch(nativekernels::compose, c, ((uint32_t) s.width + 63) / 64, (uint32_t) s.height);
        std::string error;
        const bool ok = s.runner.send(error);
        s.lastSent = now;
        glshim::nextPicture();
        if (!ok) {
            problem("a picture was not made: " + error);
            s.lastValid = false;
            waitPass(false);
            return;
        }
        readingNow();
        s.reading.emplace_back(job.number, job.video);
        s.last = job.buffer;
        s.sentJobs = job.number;
        s.lastValid = true;
        s.lastHash = hash;
        const bool animated = interface != s.lastInterface;
        s.lastInterface = interface;
        if (s.presenter.joinable()) {
            {
                std::lock_guard<std::mutex> hold(s.lock);
                s.waiting.push_back(std::move(job));
            }
            s.news.notify_one();
        } else {
            process(job);
            finish(std::move(job));
        }
        if (!video) {
            drain(0);
            return;
        }
        waitPass(!animated);   // an interface that moves over the video: every refresh
        deliver();
    }

    const ScreenStats &stats() { return s.stats; }

    std::string summary() {
        const ScreenStats &t = s.stats;
        const glshim::Stats &g = glshim::stats();
        return diag::format("%llu pictures shown, %llu repeated, %llu vertical blanks missed, %llu video pictures (%llu copied), "
                            "%llu waits for room (%.0f ms), %llu left out to catch up, %llu kept in rhythm, %.0f ms for planes and textures to be read, "
                            "graphics processor %.2f ms a picture (worst %.2f, %llu measured), sent to done %.2f ms (worst %.2f); "
                            "output %s, %llu switches, %llu refused; %zu textures %.1f MiB in %zu MiB; %llu failures",
                            (unsigned long long) t.presents, (unsigned long long) t.repeats, (unsigned long long) t.missed,
                            (unsigned long long) t.videoPictures, (unsigned long long) t.copied,
                            (unsigned long long) t.roomWaits, t.roomWaitMs, (unsigned long long) t.caughtUp,
                            (unsigned long long) t.steadied, t.settleMs,
                            t.gpuSamples ? t.gpuTotalMs / (double) t.gpuSamples : 0.0, t.gpuWorstMs, (unsigned long long) t.gpuSamples,
                            t.presents ? t.waitTotalMs / (double) t.presents : 0.0, t.waitWorstMs, t.hdr ? "HDR10" : "SDR",
                            (unsigned long long) t.hdrSwitches, (unsigned long long) t.hdrRefused, g.textures,
                            (double) g.textureBytes / (double) MIB, s.textures.bytes() / MIB, (unsigned long long) t.failures);
    }
}
