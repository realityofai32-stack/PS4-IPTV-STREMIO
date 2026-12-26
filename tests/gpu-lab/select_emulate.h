// SPDX-License-Identifier: GPL-3.0-only
// NATIVE5: Painter's choice (painter_select.cpp) with select.cl as C++ (host_select.h): the same memory, the same eight
// programs in the same order, on the PC. Tests compare it with enhance::Selection::choose().

#pragma once

#include <cstring>
#include <vector>

#include "host_select.h"
#include "../../src/player/enhance/motion.h"

namespace hostsel {
    // the choice as the graphics processor makes it (select.cl, in the painter's order) into block words (blocks the
    // GPU did not write stay 0xa5a5a5a5); job.select->uncertain: its count
    inline void emulate(const enhance::PaintJob &job, std::vector<uint32_t> &blocks) {
        const enhance::Selection::GpuPair &p = job.select->pair;
        const uint32_t N = (uint32_t) (p.cols * p.rows), NA = (uint32_t) (p.actW * p.actH), rows = (uint32_t) p.rows,
                       tiles = (uint32_t) SL_TILES(p.cols);
        std::vector<uint32_t> pair(SL_PAIR_WORDS(N, NA)), work(SL_WORK_WORDS(N, rows, tiles), 0xdeadbeefu);
        memcpy(&pair[SL_PAIR_F(N, NA)], p.F, N * 4);
        memcpy(&pair[SL_PAIR_G(N, NA)], p.G, N * 4);
        memcpy(&pair[SL_PAIR_F0(N, NA)], p.F0, N * 4);
        memcpy(&pair[SL_PAIR_G0(N, NA)], p.G0, N * 4);
        memcpy(&pair[SL_PAIR_ACT_A(N, NA)], p.actA, NA * 4);
        memcpy(&pair[SL_PAIR_ACT_B(N, NA)], p.actB, NA * 4);
        auto *bytes = reinterpret_cast<uint8_t *>(&pair[SL_PAIR_BYTES(N, NA)]);
        memcpy(bytes + SL_PAIR_FO(N), p.FO, N);
        memcpy(bytes + SL_PAIR_GO(N), p.GO, N);
        memcpy(bytes + SL_PAIR_TOP_A(N), p.topA, N);
        memcpy(bytes + SL_PAIR_TOP_B(N), p.topB, N);
        memcpy(bytes + SL_PAIR_GRAPHIC(N), p.graphic, N);
        const enhance::Plane &a = job.from.p[0], &b = job.to.p[0];
        const uint32_t pitch = (uint32_t) (a.width + 15) & ~15u;
        std::vector<uint8_t> from((size_t) pitch * (size_t) a.height), to(from.size());
        for (int y = 0; y < a.height; y++) {
            memcpy(&from[(size_t) y * pitch], a.row(y), (size_t) a.width);
            memcpy(&to[(size_t) y * pitch], b.row(y), (size_t) a.width);
        }
        blocks.assign((size_t) N * 2, 0xa5a5a5a5u);
        const uint32_t reach01 = (uint32_t) p.reach[0] | (uint32_t) p.reach[1] << 16,
                       reach23 = (uint32_t) p.reach[2] | (uint32_t) p.reach[3] << 16;
        // NATIVE5-FIX2: the source planes of both pictures (built here every time; the painter keeps them) and the
        // landing cells (garbage before selLandClear, as on the GPU)
        const uint32_t width = (uint32_t) a.width, height = (uint32_t) a.height, cells = SL_CELLS((uint32_t) p.cols, rows);
        std::vector<uint32_t> planeFrom(SL_PL_ALL(width, height) / 4 + 4, 0x5a5a5a5au), planeTo(planeFrom.size(), 0x5a5a5a5au),
                land(SL_LAND_WORDS(cells), 0xdeadbeefu);
        using Program = void (*)(const uint8_t *, const uint8_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t, uint32_t,
                                 uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int, uint32_t, uint32_t, uint32_t,
                                 uint8_t *, uint8_t *, uint32_t *, uint32_t);
        struct Step {
            Program program;
            uint32_t items;
        };
        const uint32_t planeItems = 2u * (SL_PL_STRIDE(width) / 4u) * SL_PL_ROWS(height);
        const Step order[] = {{hostsel::selPlanes, planeItems}, {hostsel::selLandClear, 4u * cells},
                              {hostsel::selBounds, SL_BOUNDS_ITEMS(rows, tiles)}, {hostsel::selLand0, 4u * N},
                              {hostsel::selLand1, 4u * N}, {hostsel::selLand2, 4u * N}, {hostsel::selLand3, 4u * N},
                              {hostsel::selLandFull, 4u * N}, {hostsel::selGather, N}, {hostsel::selRing, N},
                              {hostsel::selCosts, N}, {hostsel::selSweep, N}, {hostsel::selMend, N}, {hostsel::selBad, N},
                              {hostsel::selTrust, N}, {hostsel::selRows, rows}};
        for (const Step &step: order) {
            hostsel::dispatch((step.items + 63) / 64, 1, [&] {
                step.program(from.data(), to.data(), pair.data(), work.data(), blocks.data(), pitch, width, height,
                             (uint32_t) p.cols, (uint32_t) p.rows, (uint32_t) p.actW, (uint32_t) p.actH,
                             job.select->phase, tiles, reach01, reach23, reinterpret_cast<uint8_t *>(planeFrom.data()),
                             reinterpret_cast<uint8_t *>(planeTo.data()), land.data(), SL_PL_FROM | SL_PL_TO);
            });
        }
        long n = 0;
        for (uint32_t r = 0; r < rows; r++) n += work[SL_WORK_ROWS(N) + r];
        job.select->uncertain = n;
    }
}
