// NATIVE5: Selection's choice on the graphics processor (select.cl, select_layout.h). A picture whose job carries
// PaintJob::select is chosen by its programs in one submission before its drawing; the last of them writes the
// drawing's block words. Its pair's data (fields, consistency, activity, graphics) is copied once into a place kept
// for the pair. Compared pictures are made by the processor as well; a wrong one stops the choice for this run of the
// app (the drawing goes on with the processor's choice, and its own comparisons).
// NATIVE5-FIX2: all of it in the graphics processor's own memory; each source picture's four half pixel planes built
// once and kept (selPlanes), the paths' landing cells instead of the bounds search (selLand*, selGather).

#include <algorithm>
#include <cstring>

#include "../../platform/log.h"
#include "painter.h"
#include "select_kernel.h"
#include "select_layout.h"

namespace gpu {

    using enhance::PaintJob;
    using enhance::Selection;

    namespace {
        constexpr size_t PAGE = 64 * 1024;

        size_t rounded(size_t n, size_t unit) { return (n + unit - 1) / unit * unit; }

        uint64_t address(const uint8_t *p) { return (uint64_t) (uintptr_t) p; }

        struct Sizes {
            uint32_t N = 0, NA = 0, rows = 0, tiles = 0;
        };

        Sizes sizesOf(int cols, int rows, int actW, int actH) {
            Sizes s;
            s.N = (uint32_t) (cols * rows);
            s.NA = (uint32_t) (actW * actH);
            s.rows = (uint32_t) rows;
            s.tiles = (uint32_t) SL_TILES(cols);
            return s;
        }

        // Selection::resize() for the largest picture
        Sizes largest() {
            const int cols = (enhance::MAX_WIDTH + 15) / 16 * 2, rows = (enhance::MAX_HEIGHT + 15) / 16 * 2;
            return sizesOf(cols, rows, enhance::MAX_WIDTH / 4 + 1, enhance::MAX_HEIGHT / 4 + 1);
        }

        size_t pairBytesOf(const Sizes &s) { return rounded((size_t) SL_PAIR_WORDS(s.N, s.NA) * 4, PAGE); }

        size_t workBytesOf(const Sizes &s) { return rounded((size_t) SL_WORK_WORDS(s.N, s.rows, s.tiles) * 4, PAGE); }

        // NATIVE5-FIX2: the landing cells of the largest picture's blocks, and its planes
        size_t landBytesOf(const Sizes &s, int cols, int rows) {
            (void) s;
            return rounded((size_t) SL_LAND_WORDS(SL_CELLS((uint32_t) cols, (uint32_t) rows)) * 4, PAGE);
        }

        size_t planeBytesOf() { return rounded(SL_PL_ALL((size_t) enhance::MAX_WIDTH, (size_t) enhance::MAX_HEIGHT), PAGE); }

        size_t largestLandBytes() {
            const int cols = (enhance::MAX_WIDTH + 15) / 16 * 2, rows = (enhance::MAX_HEIGHT + 15) / 16 * 2;
            return landBytesOf(largest(), cols, rows);
        }

        // the order the programs run in, each after the one before has settled. The planes (where it builds any),
        // the landing cells (selLandClear, four rounds and the overflow mark), then NATIVE5-FIX1's eight.
        const gpuselect::Kernel *const ORDER[] = {&gpuselect::selPlanes, &gpuselect::selLandClear, &gpuselect::selLand0,
                                                  &gpuselect::selLand1, &gpuselect::selLand2, &gpuselect::selLand3,
                                                  &gpuselect::selLandFull, &gpuselect::selBounds, &gpuselect::selGather,
                                                  &gpuselect::selRing, &gpuselect::selCosts, &gpuselect::selSweep,
                                                  &gpuselect::selMend, &gpuselect::selBad, &gpuselect::selTrust,
                                                  &gpuselect::selRows};
        constexpr int PROGRAMS = (int) (sizeof(ORDER) / sizeof(ORDER[0]));
        // the stamp (PainterStats::selectProgramMs) after each: one for the landing cells' six programs
        constexpr int STAMP_OF[PROGRAMS] = {0, 1, 1, 1, 1, 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        constexpr bool STAMPED[PROGRAMS] = {true, false, false, false, false, false, true, true, true, true, true, true,
                                            true, true, true, true};
    }

    size_t Painter::selectMemoryBytes() {
        const Sizes most = largest();
        return rounded(SELECT_PAIRS * pairBytesOf(most) + JOBS * (workBytesOf(most) + largestLandBytes())
                       + SELECT_PLANES * planeBytesOf(), 2u << 20);
    }

    bool Painter::openSelect(std::string &error) {
        static_assert(sizeof(gpuselect::CODE) >= gpuselect::CODE_BYTES && SELECT_CODE_AT % 256 == 0
                      && SELECT_CODE_AT + gpuselect::CODE_BYTES <= CODE_BYTES, "the choice's program fits its place");
        static_assert(STAMP_OF[PROGRAMS - 1] + 1 == PainterStats::SELECT_PROGRAMS && 3 < RESTORE_ARGUMENT_SLOTS
                      && SELECT_STAMPS_AT >= RESTORE_STAMPS_AT + 16 && SELECT_STAMPS_AT + 8 * PROGRAMS <= LABEL_BYTES,
                      "the choice's argument slot (behind the drawing's 3) and stamps (behind the slice's 2)");
        static_assert(sizeof(gpuselect::SelBoundsArgs) <= ARGUMENT_SLOT, "the arguments fit a slot");
        for (const gpuselect::Kernel *k: gpuselect::ALL) {
            if (k->argumentBytes > ARGUMENT_SLOT || k->userRegisters > 16 || k->argumentRegister + 2 > k->userRegisters
                || k->start % 256 != 0 || k->argumentBytes < sizeof(gpuselect::SelBoundsArgs)) {
                error = "the choice's program description is wrong";
                return false;
            }
        }
        if (selectBroken) {
            error = selectBrokenReason;
            return false;
        }
        if (selectMemory.data == nullptr) {
            const Sizes most = largest();
            selectPairBytes = pairBytesOf(most);
            selectWorkBytes = workBytesOf(most);
            selectLandBytes = largestLandBytes();
            selectPlaneBytes = planeBytesOf();
            // NATIVE5-FIX2: the graphics processor's own memory (painter.h)
            if (!device.map(true, selectMemoryBytes(), selectMemory, error)) {
                selectMemory = Memory();
                return false;
            }
            LOG_I("gpu", "choice: %.1f MB of the graphics processor's own memory for %d pairs, %d pictures and the "
                         "planes of %d sources", (double) selectMemory.bytes / 1048576, SELECT_PAIRS, JOBS,
                  SELECT_PLANES);
        }
        for (SelectSlot &slot: selectSlots) {
            slot = SelectSlot();
        }
        for (PlaneSlot &slot: planeSlots) {   // NATIVE5-FIX2: keys are a run's (as the frames')
            slot = PlaneSlot();
        }
        return true;
    }

    bool Painter::selects() const {
        std::lock_guard<std::mutex> l(mutex);
        return selectMemory.data != nullptr && !selectBroken
               && (s.state == PainterState::Checking || s.state == PainterState::Working);
    }

    void Painter::selectFail(const std::string &reason) {
        std::lock_guard<std::mutex> l(mutex);
        if (selectBroken) {
            return;
        }
        selectBroken = true;
        selectBrokenReason = reason;
        s.selectReason = reason;
        LOG_W("gpu", "choice is off (the processor chooses, the drawing goes on): %s", reason.c_str());
    }

    int Painter::takeSelectPair(const Selection::GpuPair &p) {
        const Sizes z = sizesOf(p.cols, p.rows, p.actW, p.actH), most = largest();
        if (p.key == 0 || z.N > most.N || z.NA > most.NA || z.rows > most.rows || z.tiles > most.tiles) {
            return -1;
        }
        int at = -1;
        {
            std::lock_guard<std::mutex> l(mutex);
            for (int i = 0; i < SELECT_PAIRS; i++) {
                if (selectSlots[i].key == p.key && selectSlots[i].ready) {
                    selectSlots[i].users++;
                    selectSlots[i].lastUse = ++clock;
                    return i;
                }
            }
            for (int i = 0; i < SELECT_PAIRS; i++) {
                if (selectSlots[i].users == 0 && (at < 0 || selectSlots[i].lastUse < selectSlots[at].lastUse)) {
                    at = i;
                }
            }
            if (at < 0) {
                return -1;
            }
            selectSlots[at].key = p.key;
            selectSlots[at].users = 1;
            selectSlots[at].ready = false;   // another picture of the pair copies its own meanwhile (rare)
            selectSlots[at].lastUse = ++clock;
        }
        auto *words = reinterpret_cast<uint32_t *>(selectPairData(at));
        const size_t N = z.N, NA = z.NA;
        memcpy(words + SL_PAIR_F(N, NA), p.F, N * 4);
        memcpy(words + SL_PAIR_G(N, NA), p.G, N * 4);
        memcpy(words + SL_PAIR_F0(N, NA), p.F0, N * 4);
        memcpy(words + SL_PAIR_G0(N, NA), p.G0, N * 4);
        memcpy(words + SL_PAIR_ACT_A(N, NA), p.actA, NA * 4);
        memcpy(words + SL_PAIR_ACT_B(N, NA), p.actB, NA * 4);
        uint8_t *bytes = reinterpret_cast<uint8_t *>(words + SL_PAIR_BYTES(N, NA));
        memcpy(bytes + SL_PAIR_FO(N), p.FO, N);
        memcpy(bytes + SL_PAIR_GO(N), p.GO, N);
        memcpy(bytes + SL_PAIR_TOP_A(N), p.topA, N);
        memcpy(bytes + SL_PAIR_TOP_B(N), p.topB, N);
        memcpy(bytes + SL_PAIR_GRAPHIC(N), p.graphic, N);
        device.fence();
        std::lock_guard<std::mutex> l(mutex);
        selectSlots[at].ready = true;
        return at;
    }

    // NATIVE5-FIX2: a source's planes are kept by its key (Image::key: the same number, the same pixels) and size, as
    // the frames are. A picture dispatches for those no submission was sent for yet; at its own sending, those another
    // picture's submission built meanwhile are skipped (planeMask). Two pictures that both build the same planes write
    // the same bytes, so a picture reading them while the other writes reads the same.
    void Painter::takePlanes(const PaintJob &p, SelectUse &use) {
        const Selection::GpuPair &pair = p.select->pair;
        const uint64_t keys[2] = {p.from.key, p.to.key};
        std::lock_guard<std::mutex> l(mutex);
        for (int i = 0; i < 2; i++) {
            int found = -1;
            for (int j = 0; j < SELECT_PLANES && keys[i] != 0; j++) {
                const PlaneSlot &q = planeSlots[j];
                if (q.key == keys[i] && q.width == pair.width && q.height == pair.height) {
                    found = j;
                    break;
                }
            }
            if (found < 0) {
                for (int j = 0; j < SELECT_PLANES; j++) {
                    const PlaneSlot &q = planeSlots[j];
                    if (q.users == 0 && j != use.planes[0]
                        && (found < 0 || (q.key == 0) > (planeSlots[found].key == 0)
                            || ((q.key == 0) == (planeSlots[found].key == 0) && q.lastUse < planeSlots[found].lastUse))) {
                        found = j;
                    }
                }
                if (found < 0) {
                    return;   // the caller gives the job back (Hold)
                }
                PlaneSlot &q = planeSlots[found];
                q.key = keys[i];
                q.width = pair.width;
                q.height = pair.height;
                q.sent = false;
            }
            // the same source on both sides: one place, built once
            if (!planeSlots[found].sent && !(i == 1 && found == use.planes[0])) {
                use.build |= i == 0 ? SL_PL_FROM : SL_PL_TO;
            }
            planeSlots[found].users++;
            planeSlots[found].lastUse = ++clock;
            use.planes[i] = found;
        }
    }

    uint32_t Painter::planeMask(const SelectUse &use) const {
        uint32_t mask = use.build;
        if ((use.build & SL_PL_FROM) != 0 && planeSlots[use.planes[0]].sent) {
            mask |= SL_PL_SKIP_FROM;
        }
        if ((use.build & SL_PL_TO) != 0 && planeSlots[use.planes[1]].sent) {
            mask |= SL_PL_SKIP_TO;
        }
        return mask;
    }

    void Painter::planesSent(const SelectUse &use, uint32_t mask) {
        for (int i = 0; i < 2; i++) {
            const uint32_t built = i == 0 ? SL_PL_FROM : SL_PL_TO, skipped = i == 0 ? SL_PL_SKIP_FROM : SL_PL_SKIP_TO;
            if (use.planes[i] < 0 || (i == 1 && use.planes[1] == use.planes[0])) {
                continue;
            }
            if ((mask & built) != 0 && (mask & skipped) == 0) {
                planeSlots[use.planes[i]].sent = true;
                s.planesBuilt++;
            } else {
                s.planesKept++;
            }
        }
    }

    // NATIVE5-FIX1: the eight programs go into the first slice's submission, before its drawing (they were a
    // submission of their own, waited for: one more round trip a picture, and the search queued behind it). Every
    // program has the same arguments, in one slot. After each one's wait a clock stamp: the time of each program.
    bool Painter::appendSelect(pm4::Commands &c, const PaintJob &p, const Layout &layout, int from, int to,
                               const SelectUse &use, int job, uint8_t *arguments, uint8_t *label, uint8_t *blocks,
                               std::string &error) {
        const Selection::GpuPair &pair = p.select->pair;
        const Sizes z = sizesOf(pair.cols, pair.rows, pair.actW, pair.actH);
        gpuselect::SelBoundsArgs a;
        a.from = address(frameData(from)) + layout.at[0];
        a.to = address(frameData(to)) + layout.at[0];
        if (use.pair < 0 || use.planes[0] < 0 || use.planes[1] < 0
            || (use.planes[0] == use.planes[1] && p.from.key != p.to.key) || pair.width > enhance::MAX_WIDTH || pair.height > enhance::MAX_HEIGHT
            || SL_LAND_WORDS(SL_CELLS((uint32_t) pair.cols, (uint32_t) pair.rows)) * 4 > selectLandBytes) {
            error = "its places are wrong";
            return false;
        }
        a.pair = address(selectPairData(use.pair));
        a.work = address(selectWorkData(job));
        a.blocks = address(blocks);
        a.pitch = layout.pitch[0];
        a.width = (uint32_t) pair.width;
        a.height = (uint32_t) pair.height;
        a.cols = (uint32_t) pair.cols;
        a.rows = (uint32_t) pair.rows;
        a.actW = (uint32_t) pair.actW;
        a.actH = (uint32_t) pair.actH;
        a.phase = (uint32_t) p.select->phase;
        a.tiles = z.tiles;
        for (int i = 0; i < 4; i++) {
            if (pair.reach[i] < 0 || pair.reach[i] > 0xffff) {
                error = "a pair's reach is out of range";
                return false;
            }
        }
        a.reach01 = (uint32_t) pair.reach[0] | (uint32_t) pair.reach[1] << 16;
        a.reach23 = (uint32_t) pair.reach[2] | (uint32_t) pair.reach[3] << 16;
        a.planeFrom = address(selectPlaneData(use.planes[0]));   // NATIVE5-FIX2
        a.planeTo = address(selectPlaneData(use.planes[1]));
        a.land = address(selectLandData(job));
        a.planeMask = use.build;   // and what it skips: at its sending (Painter::sendSlice)
        const uint32_t cells = SL_CELLS(z.N / z.rows, z.rows);
        const uint32_t planeWords = SL_PL_STRIDE((uint32_t) pair.width) / 4u * SL_PL_ROWS((uint32_t) pair.height);
        size_t largest = 0;
        for (int i = 0; i < PROGRAMS; i++) {
            largest = std::max(largest, (size_t) ORDER[i]->argumentBytes);
        }
        memset(arguments, 0, ARGUMENT_SLOT);   // the hidden arguments behind its own are zero (for every program)
        memcpy(arguments, &a, sizeof a);
        if (largest > ARGUMENT_SLOT) {
            error = "the choice's arguments do not fit their slot";
            return false;
        }
        for (int i = 0; i < PROGRAMS; i++) {
            const gpuselect::Kernel &k = *ORDER[i];
            uint32_t user[16] = {};
            user[k.argumentRegister] = (uint32_t) address(arguments);
            user[k.argumentRegister + 1] = (uint32_t) (address(arguments) >> 32);
            const uint64_t code = address(control.data) + SELECT_CODE_AT + k.start;
            uint32_t items = &k == &gpuselect::selBounds ? SL_BOUNDS_ITEMS(z.rows, z.tiles)
                             : &k == &gpuselect::selRows ? z.rows : z.N;
            if (&k == &gpuselect::selPlanes) {   // one item a word of a row of each plane built; none: no program
                items = ((use.build & SL_PL_FROM) != 0 ? planeWords : 0) + ((use.build & SL_PL_TO) != 0 ? planeWords : 0);
            } else if (&k == &gpuselect::selLandClear) {
                items = 4u * cells;
            } else if (i >= 2 && i <= 6) {   // the landing rounds: each field's blocks
                items = 4u * z.N;
            }
            if (items == 0) {
                c.clock(address(label + SELECT_STAMPS_AT + 8 * (size_t) STAMP_OF[i]));
                continue;
            }
            c.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
            c.registers(pm4::PGM_RSRC1, {k.rsrc1, k.rsrc2});
            c.registers(pm4::NUM_THREAD_X, {64, 1, 1});
            c.registers(pm4::USER_DATA_0, user, k.userRegisters);
            c.packet(pm4::DISPATCH_DIRECT, {(items + 63) / 64, 1, 1, 1}, true);
            // what follows reads what came before (the last one: the drawing reads its block words)
            c.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
            if (STAMPED[i]) {
                c.clock(address(label + SELECT_STAMPS_AT + 8 * (size_t) STAMP_OF[i]));
            }
            c.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
        }
        return true;
    }

    long Painter::selectUncertain(int job, const PaintJob &p) {
        const Selection::GpuPair &pair = p.select->pair;
        const Sizes z = sizesOf(pair.cols, pair.rows, pair.actW, pair.actH);
        const auto *rows = reinterpret_cast<const uint32_t *>(selectWorkData(job)) + SL_WORK_ROWS(z.N);
        long n = 0;
        for (uint32_t r = 0; r < z.rows; r++) {
            n += rows[r];
        }
        return n;
    }

    // NATIVE5-FIX1: each program's time from the stamps of a first slice that chose (start: the slice's own first stamp)
    void Painter::learnSelect(const uint64_t *stamps, uint64_t start, uint64_t end) {
        constexpr int STAMPS = PainterStats::SELECT_PROGRAMS;
        uint64_t before = start;
        double ms[STAMPS];
        for (int i = 0; i < STAMPS; i++) {
            const uint64_t t = stamps[i];
            if (t == 0 || t < before || hz <= 0) {
                return;
            }
            ms[i] = (double) (t - before) / hz * 1000;
            before = t;
        }
        if (end < before) {
            return;
        }
        s.select.add((double) (before - start) / hz * 1000);
        s.paintGpu.add((double) (end - before) / hz * 1000);
        for (int i = 0; i < STAMPS; i++) {
            s.selectProgramMs[i] += ms[i];
        }
        s.selectTimed++;
    }

    std::string drawingPrograms(const PainterStats &s) {
        // i18n-exempt-begin: log text
        if (s.selectTimed == 0) {
            return "choice not timed";
        }
        static const char *const NAMES[] = {"planes", "land", "bounds", "gather", "ring", "costs", "sweep", "mend", "bad", "trust",
                                            "rows"};
        static_assert(sizeof(NAMES) / sizeof(NAMES[0]) == PainterStats::SELECT_PROGRAMS, "a name for every program");
        std::string out = diag::format("choice p50 %.2f p95 %.2f (mean ms:", s.select.percentile(0.5),
                                       s.select.percentile(0.95));
        for (int i = 0; i < PainterStats::SELECT_PROGRAMS; i++) {
            out += diag::format(" %s %.2f", NAMES[i], s.selectProgramMs[i] / (double) s.selectTimed);
        }
        out += diag::format("), its first slice's drawing p50 %.2f p95 %.2f (%llu); planes built %llu kept %llu",
                            s.paintGpu.percentile(0.5), s.paintGpu.percentile(0.95), (unsigned long long) s.selectTimed,
                            (unsigned long long) s.planesBuilt, (unsigned long long) s.planesKept);
        return out;
        // i18n-exempt-end
    }
}
