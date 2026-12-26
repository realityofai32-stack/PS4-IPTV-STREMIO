// SPDX-License-Identifier: GPL-3.0-or-later
// NATIVE5: what the choice of the graphics processor (select.cl) and its sender (painter_select.cpp) agree with the
// processor's Selection (enhance/selection.cpp) on. Plain C: OpenCL C and C++ include it. selection.cpp checks that
// its own values are these.
//
// A picture's choice runs in these programs, each reading what the ones before wrote (enhance::Selection::choose()):
//   selBounds  for each of the four fields, each row of source blocks and each tile of SL_TILE of them: the least and
//              the most a path moves (where they can land); NATIVE5-FIX1: also for each whole row
//   selGather  every path that crosses an output block, in the processor's order (gather()). NATIVE5-FIX1: only the
//              rows whose bounds can reach the block, and in them only the columns (tiles) that can
//   selRing    blocks no path crosses take the candidates of the nearest blocks that have some
//   selCosts   each candidate's cost (costs())
//   selSweep   one Jacobi sweep of smoothness (sweeps()), then the graphics rule
//   selMend    UI5: a hole in an object's movement takes the movement around it (mend())
//   selBad     blocks whose samples do not match, and (UI5) blocks whose neighbours move differently (trusting())
//   selTrust   the share of such blocks around each block: its trust, and the drawing's block words (paint.cl FINE5)
//   selRows    the uncertain blocks of each row (choose()'s result)
//
// Memory (32-bit words unless said otherwise). N = columns x rows of 8x8 blocks, NA = activity points.
//   pair: F, G, F0, G0 (vectors: x in the low half, y in the high half), activity A, activity B, then bytes:
//         FO, GO, topA, topB, graphic (N each)
//   work: candidates (N x SL_K), costs (N x SL_K), choice before / after the sweep (N each), uncertain per row
//         (rows), bounds (4 x rows x tiles x 4: least x, most x, least y, most y), row bounds (4 x rows x 4, the
//         same for each whole row; NATIVE5-FIX1), then bytes: candidate modes
//         (N x SL_K), on top (N x SL_K), counts after gather, counts after selRing (N each), modes before / after the
//         sweep (N each), bad, trust (N each). UI5: selMend writes the mended choice and modes where the ones before
//         the sweep were (nothing reads those any more)

#ifndef PS4IPTV_PLAYER_GPU_SELECT_LAYOUT_H
#define PS4IPTV_PLAYER_GPU_SELECT_LAYOUT_H

#define SL_K 16                    // candidates of an output block
#define SL_WIN 12                  // compared window around an 8x8 block
#define SL_MARGIN 2
#define SL_AREA 144
#define SL_OUTSIDE 10
#define SL_DETAIL_CREDIT 8
#define SL_UNSURE 2
#define SL_ONE_SIDED 12
#define SL_ON_TOP 8
#define SL_CHOICE_WEIGHT 24
#define SL_CHOICE_CAP 16
#define SL_TRUST_DIFF 14
#define SL_TRUST_DETAIL 22
#define SL_TRUST_FROM 10
#define SL_TRUST_TO 40
#define SL_TRUST_RADIUS 3
#define SL_HOLD_LONG 8
// UI5, measured on real film and sport clips (tests/v7-film): selMend and the loose blocks of selBad / selTrust
#define SL_MEND_RADIUS 3           // blocks around that have a say
#define SL_MEND_NEAR 8             // half pixels (|dx| + |dy|): the same movement
#define SL_MEND_LEAST 16           // this many of them must move so, and SL_MEND_RATIO times as many as move as the block
#define SL_MEND_RATIO 2
#define SL_MEND_WORSE 16           // per pixel: the new movement may match this much worse than the block's own
#define SL_MEND_ONE 12             // ... and at most this for a block drawn from one picture
#define SL_MEND_GOOD 20            // ... and never worse than this
#define SL_LOOSE_NEAR 10           // half pixels: a neighbour that moves otherwise
#define SL_LOOSE_OTHERS 3          // more than this many of them: the block is loose
#define SL_LOOSE_FROM 30           // % of loose blocks around: trust fades from full to none
#define SL_LOOSE_TO 55
#define SL_LOOSE_BAD 8             // % of bad blocks around from which the loose ones count (a turning sign has none)
#define SL_IS_BAD 1                // the byte of selBad
#define SL_IS_LOOSE 2
#define SL_RINGS 12                // rings 1 .. SL_RINGS - 1 searched for candidates
#define SL_TILE 16                 // source blocks of a tile of bounds
#define SL_RING_MARK 128           // a count of a block that took its candidates from a ring

#define SL_MODE_BOTH 0
#define SL_MODE_FROM 1
#define SL_MODE_TO 2
#define SL_MODE_SIDES 3
#define SL_MODE_HOLD 4

#define SL_TILES(cols) (((cols) + SL_TILE - 1) / SL_TILE)
#define SL_BOUNDS_ITEMS(rows, tiles) (4u * (rows) * ((tiles) + 1u))   // selBounds: the tiles, then the whole rows

// the pair's memory: word offsets, and byte offsets from SL_PAIR_BYTES
#define SL_PAIR_F(N, NA) 0u
#define SL_PAIR_G(N, NA) (N)
#define SL_PAIR_F0(N, NA) (2u * (N))
#define SL_PAIR_G0(N, NA) (3u * (N))
#define SL_PAIR_ACT_A(N, NA) (4u * (N))
#define SL_PAIR_ACT_B(N, NA) (4u * (N) + (NA))
#define SL_PAIR_BYTES(N, NA) (4u * (N) + 2u * (NA))
#define SL_PAIR_FO(N) 0u
#define SL_PAIR_GO(N) (N)
#define SL_PAIR_TOP_A(N) (2u * (N))
#define SL_PAIR_TOP_B(N) (3u * (N))
#define SL_PAIR_GRAPHIC(N) (4u * (N))
#define SL_PAIR_WORDS(N, NA) (SL_PAIR_BYTES(N, NA) + (5u * (N) + 3u) / 4u)

// a picture's memory
#define SL_WORK_CAND(N) 0u
#define SL_WORK_COST(N) ((N) * SL_K)
#define SL_WORK_OUT0(N) (2u * (N) * SL_K)
#define SL_WORK_OUT1(N) (2u * (N) * SL_K + (N))
#define SL_WORK_ROWS(N) (2u * (N) * SL_K + 2u * (N))
#define SL_WORK_BOUNDS(N, rows) (SL_WORK_ROWS(N) + (rows))
#define SL_WORK_ROW_BOUNDS(N, rows, tiles) (SL_WORK_BOUNDS(N, rows) + 16u * (rows) * (tiles))
#define SL_WORK_BYTES(N, rows, tiles) (SL_WORK_ROW_BOUNDS(N, rows, tiles) + 16u * (rows))
#define SL_WORK_CM(N) 0u
#define SL_WORK_CT(N) ((N) * SL_K)
#define SL_WORK_CN(N) (2u * (N) * SL_K)
#define SL_WORK_CNF(N) (2u * (N) * SL_K + (N))
#define SL_WORK_MODE0(N) (2u * (N) * SL_K + 2u * (N))
#define SL_WORK_MODE1(N) (2u * (N) * SL_K + 3u * (N))
#define SL_WORK_BAD(N) (2u * (N) * SL_K + 4u * (N))
#define SL_WORK_TRUST(N) (2u * (N) * SL_K + 5u * (N))
#define SL_WORK_WORDS(N, rows, tiles) (SL_WORK_BYTES(N, rows, tiles) + (2u * (N) * SL_K + 6u * (N) + 3u) / 4u)

// ---- NATIVE5-FIX2 ---------------------------------------------------------------------------------------------------
// Source planes (selPlanes): for each source picture once, kept while the picture is used (keyed like the drawing's
// frames). The brightness in the four half pixel phases (0 whole, 1 half a pixel to the right, 2 below, 3 both: the
// rounded average of the 2 or 4 clamped pixels, exactly halfValue()), with SL_PL_PAD rows and columns of the clamped
// picture around it, so a window is read in whole 32-bit words without any clamping: plane q of a picture holds
// pixel (x, y) at q * SL_PL_BYTES(w, h) + (y + SL_PL_PAD) * SL_PL_STRIDE(w) + x + SL_PL_PAD.
#define SL_PL_PAD 16
#define SL_PL_STRIDE(width) (((width) + 2u * SL_PL_PAD + 16u + 63u) & ~63u)
#define SL_PL_ROWS(height) ((height) + 2u * SL_PL_PAD + 1u)
#define SL_PL_BYTES(width, height) (SL_PL_STRIDE(width) * SL_PL_ROWS(height))
#define SL_PL_ALL(width, height) (4u * SL_PL_BYTES(width, height))   // the four phases of a picture
#define SL_PL_FROM 1u                 // selPlanes builds the earlier picture's planes
#define SL_PL_TO 2u                   // ... the later one's
#define SL_PL_SKIP_FROM 4u            // dispatched for, but a submission sent before built them: nothing written
#define SL_PL_SKIP_TO 8u

// Landing cells (selLand*, selGather): a path of field l starting at source block (r, c) lands with its top left in
// output block (y >> 4, x >> 4) (y, x its half pixel position at the picture's moment); only cells -1 .. rows - 1 and
// -1 .. cols - 1 can touch the picture. Each cell keeps up to SL_SLOTS source block numbers, found in SL_SLOTS rounds
// without atomics: every block not yet kept writes itself into the round's slot (one of them stays), the next round
// reads which. A cell with more than SL_SLOTS is marked full: an output block next to a full cell searches that field
// by the bounds as before. Kept numbers are visited in increasing order: the processor's order.
#define SL_SLOTS 4
#define SL_EMPTY 0xffffffffu
#define SL_CELLS(cols, rows) (((cols) + 1u) * ((rows) + 1u))
#define SL_LAND_SLOTS(cells) 0u                              // 4 fields x cells x SL_SLOTS numbers
#define SL_LAND_FULL(cells) (4u * (cells) * SL_SLOTS)          // 4 fields x cells: 1 = more than SL_SLOTS landed
#define SL_LAND_WORDS(cells) (4u * (cells) * (SL_SLOTS + 1u))

#endif
