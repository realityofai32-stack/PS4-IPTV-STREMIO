// SPDX-License-Identifier: GPL-3.0-or-later
// NATIVE5: the choice of every 8x8 block of a picture between two source pictures on the PS4's graphics processor,
// exactly as enhance::Selection::choose() makes it on the processor (select_layout.h: the programs and the memory).
// Every program has the same arguments; each item works on one block (selBounds: one tile of a row, selRows: a row).
//
// from, to: the brightness of the two source pictures (pitch bytes a row, width x height). Positions in half pixels
// read them as Selection::Padded does: the edge repeats, a half pixel is the rounded average of its 2 or 4 neighbours.

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
#define INLINE static inline __attribute__((always_inline))
#define GROUP_X() __builtin_amdgcn_workgroup_id_x()
#define ITEM() __builtin_amdgcn_workitem_id_x()
#define ONE_AT_A_TIME _Pragma("unroll 1")
// NATIVE5-FIX2: 4 bytes of the 8 in (hi, lo) from byte `s` (0..3) on, and the sum of the 4 bytes' differences
#define ALIGNBYTE(hi, lo, s) __builtin_amdgcn_alignbyte((hi), (lo), (s))
#define SAD4(a, b, acc) __builtin_amdgcn_sad_u8((a), (b), (acc))
#else
#define ONE_AT_A_TIME
// the PC's twins of v_alignbyte_b32 and v_sad_u8 (tests/gpu-lab/host_select.h)
INLINE uint hostAlignbyte(uint hi, uint lo, uint s) {
    s &= 3u;
    return s ? (lo >> (8u * s)) | (hi << (32u - 8u * s)) : lo;
}

INLINE uint hostSad4(uint a, uint b, uint acc) {
    for (int i = 0; i < 4; i++) {
        const int x = (int) ((a >> (8 * i)) & 255u), y = (int) ((b >> (8 * i)) & 255u);
        acc += (uint) (x > y ? x - y : y - x);
    }
    return acc;
}
#define ALIGNBYTE(hi, lo, s) hostAlignbyte((hi), (lo), (s))
#define SAD4(a, b, acc) hostSad4((a), (b), (acc))
#endif

#include "select_layout.h"

#define SL_BIG 0x3fffffff

#if SL_SLOTS != 4
#error "selGather reads 4 slots of a cell, and there are rounds selLand0 .. selLand3"
#endif

INLINE int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

INLINE int magnitude(int v) { return v < 0 ? -v : v; }

INLINE int least(int a, int b) { return a < b ? a : b; }

INLINE int most(int a, int b) { return a > b ? a : b; }

INLINE int vx(uint v) { return (int) (v << 16) >> 16; }

INLINE int vy(uint v) { return (int) v >> 16; }

INLINE uint pack(int x, int y) { return ((uint) x & 0xffffu) | ((uint) y << 16); }

// Selection's part(): how much of a movement lies before the moment `share` (of 256)
INLINE int part(int v, int share) { return (v * share + 128) >> 8; }

// Selection::gone(): a window at this half pixel position leaves the picture (and its padding)
INLINE int gone(int x2, int y2, int width, int height) {
    return x2 < -8 || y2 < -8 || x2 + 16 > 2 * width + 8 || y2 + 16 > 2 * height + 8;
}

// Selection::activityAt() (the division rounds towards 0, as the processor's)
INLINE int activityAt(__global const uint *restrict m, int actW, int actH, int x2, int y2) {
    const int c = limit((x2 / 2 + 4 + 2) >> 2, 0, actW - 1), r = limit((y2 / 2 + 4 + 2) >> 2, 0, actH - 1);
    return (int) m[r * actW + c];
}

// what every program needs
typedef struct {
    __global const uchar *from, *to;
    __global uint *pair, *work, *blocks;
    __global uchar *planeA, *planeB;   // NATIVE5-FIX2: the source planes of the two pictures (SL_PL_*)
    __global uint *land;               // NATIVE5-FIX2: the landing cells (SL_LAND_*)
    uint pitch, ps, plBytes, cells, mask;
    int width, height, cols, rows, actW, actH, phase, tiles;
    int reach[4];
    uint N, NA;
} Sel;

INLINE Sel selOf(__global const uchar *from, __global const uchar *to, __global uint *pair, __global uint *work,
                 __global uint *blocks, uint pitch, uint width, uint height, uint cols, uint rows, uint actW, uint actH,
                 int phase, uint tiles, uint reach01, uint reach23, __global uchar *planeFrom, __global uchar *planeTo,
                 __global uint *land, uint planeMask) {
    Sel s;
    s.from = from;
    s.to = to;
    s.pair = pair;
    s.work = work;
    s.blocks = blocks;
    s.planeA = planeFrom;
    s.planeB = planeTo;
    s.land = land;
    s.ps = SL_PL_STRIDE(width);
    s.plBytes = SL_PL_BYTES(width, height);
    s.cells = SL_CELLS(cols, rows);
    s.mask = planeMask;
    s.pitch = pitch;
    s.width = (int) width;
    s.height = (int) height;
    s.cols = (int) cols;
    s.rows = (int) rows;
    s.actW = (int) actW;
    s.actH = (int) actH;
    s.phase = phase;
    s.tiles = (int) tiles;
    s.reach[0] = (int) (reach01 & 0xffffu);
    s.reach[1] = (int) (reach01 >> 16);
    s.reach[2] = (int) (reach23 & 0xffffu);
    s.reach[3] = (int) (reach23 >> 16);
    s.N = cols * rows;
    s.NA = actW * actH;
    return s;
}

// the reach of field l (no array indexed by a variable: that would need scratch memory)
INLINE int reachOf(const Sel *s, int l) {
    return l == 0 ? s->reach[0] : l == 1 ? s->reach[1] : l == 2 ? s->reach[2] : s->reach[3];
}

INLINE __global uchar *pairBytes(const Sel *s) { return (__global uchar *) (s->pair + SL_PAIR_BYTES(s->N, s->NA)); }

INLINE __global uchar *workBytes(const Sel *s) {
    return (__global uchar *) (s->work + SL_WORK_BYTES(s->N, (uint) s->rows, (uint) s->tiles));
}

// field l of gather(): 0 F, 1 G (all paths), 2 F0, 3 G0 (the inconsistent ones)
INLINE __global const uint *fieldOf(const Sel *s, int l) {
    return s->pair + (l == 0 ? SL_PAIR_F(s->N, s->NA) : l == 1 ? SL_PAIR_G(s->N, s->NA)
                      : l == 2 ? SL_PAIR_F0(s->N, s->NA) : SL_PAIR_G0(s->N, s->NA));
}

#define SEL_ARGS __global const uchar *restrict from, __global const uchar *restrict to, __global uint *restrict pair, \
                 __global uint *restrict work, __global uint *restrict blocks, uint pitch, uint width, uint height, \
                 uint cols, uint rows, uint actW, uint actH, int phase, uint tiles, uint reach01, uint reach23, \
                 __global uchar *restrict planeFrom, __global uchar *restrict planeTo, __global uint *restrict land, \
                 uint planeMask
#define SEL_OF() selOf(from, to, pair, work, blocks, pitch, width, height, cols, rows, actW, actH, phase, tiles, \
                       reach01, reach23, planeFrom, planeTo, land, planeMask)

// ---- NATIVE5-FIX2: source planes, read in words ---------------------------------------------------------------------

// the byte of plane q at picture position (x, y) (x, y may lie up to SL_PL_PAD outside)
INLINE uint planeAt(const Sel *s, uint q, int x, int y) {
    return q * s->plBytes + (uint) (y + SL_PL_PAD) * s->ps + (uint) (x + SL_PL_PAD);
}

// the sum of the differences of `words` x 4 bytes from byte offsets a (in pa) and b (in pb)
INLINE uint sadRow3(__global const uchar *pa, uint a, __global const uchar *pb, uint b, uint acc) {
    __global const uint *wa = (__global const uint *) (pa + (a & ~3u)), *wb = (__global const uint *) (pb + (b & ~3u));
    const uint sa = a & 3u, sb = b & 3u;
    const uint a0 = wa[0], a1 = wa[1], a2 = wa[2], a3 = wa[3], b0 = wb[0], b1 = wb[1], b2 = wb[2], b3 = wb[3];
    acc = SAD4(ALIGNBYTE(a1, a0, sa), ALIGNBYTE(b1, b0, sb), acc);
    acc = SAD4(ALIGNBYTE(a2, a1, sa), ALIGNBYTE(b2, b1, sb), acc);
    return SAD4(ALIGNBYTE(a3, a2, sa), ALIGNBYTE(b3, b2, sb), acc);
}

INLINE uint sadRow2(__global const uchar *pa, uint a, __global const uchar *pb, uint b, uint acc) {
    __global const uint *wa = (__global const uint *) (pa + (a & ~3u)), *wb = (__global const uint *) (pb + (b & ~3u));
    const uint sa = a & 3u, sb = b & 3u;
    const uint a0 = wa[0], a1 = wa[1], a2 = wa[2], b0 = wb[0], b1 = wb[1], b2 = wb[2];
    acc = SAD4(ALIGNBYTE(a1, a0, sa), ALIGNBYTE(b1, b0, sb), acc);
    return SAD4(ALIGNBYTE(a2, a1, sa), ALIGNBYTE(b2, b1, sb), acc);
}

// windowSad() from the planes: the same 12 x 12 window (every second row, counted twice), the same sum
INLINE int windowSadPlanes(const Sel *s, int ax2, int ay2, int bx2, int by2) {
    uint a = planeAt(s, (uint) ((ax2 & 1) | (ay2 & 1) << 1), (ax2 >> 1) - SL_MARGIN, (ay2 >> 1) - SL_MARGIN);
    uint b = planeAt(s, (uint) ((bx2 & 1) | (by2 & 1) << 1), (bx2 >> 1) - SL_MARGIN, (by2 >> 1) - SL_MARGIN);
    const uint step = 2u * s->ps;
    uint sum = 0;
    ONE_AT_A_TIME
    for (int j = 0; j < SL_WIN; j += 2) {
        sum = sadRow3(s->planeA, a, s->planeB, b, sum);
        a += step;
        b += step;
    }
    return 2 * (int) sum;
}

// ---- NATIVE5-FIX2 selPlanes: one item per 4 bytes of a row of a picture's planes (the pictures `mask` names) -----

KERNEL void selPlanes(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int words = (int) (s.ps / 4u), per = words * (int) SL_PL_ROWS((uint) s.height);
    const int both = (s.mask & SL_PL_FROM) != 0 && (s.mask & SL_PL_TO) != 0;
    const int i = (int) (GROUP_X() * 64 + ITEM());
    if (i >= (both ? 2 : 1) * per) {
        return;
    }
    const int later = both ? i >= per : (s.mask & SL_PL_FROM) == 0;
    if ((s.mask & (later ? SL_PL_SKIP_TO : SL_PL_SKIP_FROM)) != 0) {
        return;
    }
    __global const uchar *p = later ? s.to : s.from;
    __global uchar *o = later ? s.planeB : s.planeA;
    const int j = i % per, r = j / words, w = j % words;
    const int y = r - SL_PL_PAD, x0 = 4 * w - SL_PL_PAD;
    const uint row0 = (uint) limit(y, 0, s.height - 1) * s.pitch, row1 = (uint) limit(y + 1, 0, s.height - 1) * s.pitch;
    int a[5], b[5];
    for (int k = 0; k < 5; k++) {
        const uint c = (uint) limit(x0 + k, 0, s.width - 1);
        a[k] = p[row0 + c];
        b[k] = p[row1 + c];
    }
    uint q0 = 0, q1 = 0, q2 = 0, q3 = 0;
    for (int k = 0; k < 4; k++) {   // halfValue() of each phase
        q0 |= (uint) a[k] << (8 * k);
        q1 |= (uint) ((a[k] + a[k + 1] + 1) >> 1) << (8 * k);
        q2 |= (uint) ((a[k] + b[k] + 1) >> 1) << (8 * k);
        q3 |= (uint) ((a[k] + a[k + 1] + b[k] + b[k + 1] + 2) >> 2) << (8 * k);
    }
    __global uint *out = (__global uint *) (o + (uint) r * s.ps) + w;
    const uint plane = s.plBytes / 4u;
    out[0] = q0;
    out[plane] = q1;
    out[2u * plane] = q2;
    out[3u * plane] = q3;
}

// ---- NATIVE5-FIX2 selLand*: the landing cells (select_layout.h) -----------------------------------------------------

// the cell where the path of field l from source block k lands; 0: it touches no output block (or is not in the field)
INLINE int landCell(const Sel *s, int l, int k, uint *cell) {
    const int pass = l >> 1, d = l & 1, share = d ? 256 - s->phase : s->phase;
    __global const uchar *inc = pairBytes(s) + (d ? SL_PAIR_GO(s->N) : SL_PAIR_FO(s->N));
    if (pass && !inc[k]) {
        return 0;
    }
    const uint v = fieldOf(s, l)[k];
    const int r = k / s->cols, c = k % s->cols;
    const int ly = (r * 16 + part(vy(v), share)) >> 4, lx = (c * 16 + part(vx(v), share)) >> 4;
    if (ly < -1 || ly >= s->rows || lx < -1 || lx >= s->cols) {
        return 0;
    }
    *cell = (uint) ((ly + 1) * (s->cols + 1) + lx + 1);
    return 1;
}

// one item per field and cell: all slots empty, not full
KERNEL void selLandClear(SEL_ARGS) {
    const Sel s = SEL_OF();
    const uint i = GROUP_X() * 64 + ITEM();
    if (i >= 4u * s.cells) {
        return;
    }
    __global uint *slot = s.land + SL_LAND_SLOTS(s.cells) + i * SL_SLOTS;
    for (int j = 0; j < SL_SLOTS; j++) {
        slot[j] = SL_EMPTY;
    }
    s.land[SL_LAND_FULL(s.cells) + i] = 0;
}

// round q: one item per field and source block. A block not kept in slots 0 .. q - 1 writes itself into slot q (one
// of those that do stays there); in round SL_SLOTS it marks the cell full instead.
INLINE void landRound(const Sel *s, int q) {
    const int i = (int) (GROUP_X() * 64 + ITEM());
    if (i >= 4 * (int) s->N) {
        return;
    }
    const int l = i / (int) s->N, k = i % (int) s->N;
    uint cell;
    if (!landCell(s, l, k, &cell)) {
        return;
    }
    __global uint *slot = s->land + SL_LAND_SLOTS(s->cells) + ((uint) l * s->cells + cell) * SL_SLOTS;
    for (int j = 0; j < q; j++) {
        if (slot[j] == (uint) k) {
            return;
        }
    }
    if (q < SL_SLOTS) {
        slot[q] = (uint) k;
    } else {
        s->land[SL_LAND_FULL(s->cells) + (uint) l * s->cells + cell] = 1;
    }
}

KERNEL void selLand0(SEL_ARGS) { const Sel s = SEL_OF(); landRound(&s, 0); }

KERNEL void selLand1(SEL_ARGS) { const Sel s = SEL_OF(); landRound(&s, 1); }

KERNEL void selLand2(SEL_ARGS) { const Sel s = SEL_OF(); landRound(&s, 2); }

KERNEL void selLand3(SEL_ARGS) { const Sel s = SEL_OF(); landRound(&s, 3); }

KERNEL void selLandFull(SEL_ARGS) { const Sel s = SEL_OF(); landRound(&s, SL_SLOTS); }

// ---- selBounds: one item per field, row of source blocks and tile; then one per field and whole row --------------

KERNEL void selBounds(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int i = (int) (GROUP_X() * 64 + ITEM()), tileItems = 4 * s.rows * s.tiles;
    if (i >= tileItems + 4 * s.rows) {
        return;
    }
    const int whole = i >= tileItems, j = whole ? i - tileItems : i, per = whole ? 1 : s.tiles;
    const int l = j / (s.rows * per), r = (j / per) % s.rows, t = j % per;
    const int pass = l >> 1, d = l & 1, share = d ? 256 - s.phase : s.phase;
    __global const uint *f = fieldOf(&s, l);
    __global const uchar *inc = pairBytes(&s) + (d ? SL_PAIR_GO(s.N) : SL_PAIR_FO(s.N));
    int x0 = SL_BIG, x1 = -SL_BIG, y0 = SL_BIG, y1 = -SL_BIG;
    const int c1 = whole ? s.cols : least(s.cols, (t + 1) * SL_TILE);
    ONE_AT_A_TIME
    for (int c = whole ? 0 : t * SL_TILE; c < c1; c++) {
        const int k = r * s.cols + c;
        if (pass && !inc[k]) {
            continue;
        }
        const uint v = f[k];
        const int dx = part(vx(v), share), dy = part(vy(v), share);
        x0 = least(x0, dx);
        x1 = most(x1, dx);
        y0 = least(y0, dy);
        y1 = most(y1, dy);
    }
    __global int *b = (__global int *) (s.work + (whole ? SL_WORK_ROW_BOUNDS(s.N, (uint) s.rows, (uint) s.tiles)
                                                        : SL_WORK_BOUNDS(s.N, (uint) s.rows))) + 4 * j;
    b[0] = x0;
    b[1] = x1;
    b[2] = y0;
    b[3] = y1;
}

// ---- selGather: one item per output block --------------------------------------------------------------------------

// gather()'s step for the path of field l from source block (r, c), in its order: a candidate when it crosses the block
INLINE int consider(const Sel *s, int l, int r, int c, int cc, int rr, __global uint *cand, __global uchar *cm,
                    __global uchar *ct, int n) {
    const int pass = l >> 1, d = l & 1, share = d ? 256 - s->phase : s->phase;
    __global const uchar *pb = pairBytes(s);
    __global const uchar *inc = pb + (d ? SL_PAIR_GO(s->N) : SL_PAIR_FO(s->N));
    __global const uchar *top = pb + (d ? SL_PAIR_TOP_B(s->N) : SL_PAIR_TOP_A(s->N));
    const int k = r * s->cols + c;
    if (pass && !inc[k]) {
        return n;
    }
    const uint v = fieldOf(s, l)[k];
    const int y = r * 16 + part(vy(v), share), x = c * 16 + part(vx(v), share);
    if ((y >> 4) > rr || ((y + 15) >> 4) < rr || (x >> 4) > cc || ((x + 15) >> 4) < cc) {
        return n;
    }
    const uchar tp = (uchar) (!pass && !inc[k] && top[k]);
    const uchar md = (uchar) (pass ? SL_MODE_SIDES : inc[k] == 1 ? d + 1 : inc[k] == 2 ? SL_MODE_SIDES : SL_MODE_BOTH);
    const uint w = d ? pack(-vx(v), -vy(v)) : v;
    int j = 0;
    while (j < n && !(cand[j] == w && cm[j] == md)) {
        j++;
    }
    if (j == n && n < SL_K) {
        cand[n] = w;
        cm[n] = md;
        ct[n] = 0;
        n++;
    }
    if (j < SL_K) {
        ct[j] |= tp;
    }
    return n;
}

// NATIVE5-FIX1's search of field l by the bounds (NATIVE5-FIX2: only next to a full landing cell)
INLINE int gatherByBounds(const Sel *s, int l, int cc, int rr, __global uint *cand, __global uchar *cm,
                          __global uchar *ct, int n) {
    __global const int *bounds = (__global const int *) (s->work + SL_WORK_BOUNDS(s->N, (uint) s->rows));
    __global const int *rowBounds = (__global const int *) (s->work + SL_WORK_ROW_BOUNDS(s->N, (uint) s->rows,
                                                                                         (uint) s->tiles));
    const int far = reachOf(s, l);
    const int r1 = least(s->rows - 1, rr + far);
    ONE_AT_A_TIME
    for (int r = most(0, rr - far); r <= r1; r++) {
        // the whole row's bounds first (an empty row: least > most). Only rows and columns whose paths cannot land on
        // the block are left out, so the order of what is found stays the processor's.
        __global const int *q = rowBounds + 4 * (l * s->rows + r);
        const int qx0 = q[0], qx1 = q[1];
        if (qx0 > qx1 || r * 16 + q[2] > rr * 16 + 15 || r * 16 + q[3] < rr * 16 - 15) {
            continue;
        }
        // the columns that can: c * 16 + most >= cc * 16 - 15 and c * 16 + least <= cc * 16 + 15
        const int cLo = most(0, (cc * 16 - 15 - qx1 + 15) >> 4), cHi = least(s->cols - 1, (cc * 16 + 15 - qx0) >> 4);
        ONE_AT_A_TIME
        for (int t = cLo / SL_TILE; t <= cHi / SL_TILE && cLo <= cHi; t++) {
            __global const int *b = bounds + 4 * ((l * s->rows + r) * s->tiles + t);
            const int c0 = t * SL_TILE, c1 = least(s->cols, c0 + SL_TILE) - 1;
            // no path of the tile can land on the block (an empty tile: least > most)
            if (b[0] > b[1] || r * 16 + b[2] > rr * 16 + 15 || r * 16 + b[3] < rr * 16 - 15
                || c0 * 16 + b[0] > cc * 16 + 15 || c1 * 16 + b[1] < cc * 16 - 15) {
                continue;
            }
            const int first = most(most(c0, cLo), (cc * 16 - 15 - b[1] + 15) >> 4);
            const int last = least(least(c1, cHi), (cc * 16 + 15 - b[0]) >> 4);
            ONE_AT_A_TIME
            for (int c = first; c <= last; c++) {
                n = consider(s, l, r, c, cc, rr, cand, cm, ct, n);
            }
        }
    }
    return n;
}

#define SL_PICK(v) m = (v) >= low && (v) < m ? (v) : m

KERNEL void selGather(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int cc = at % s.cols, rr = at / s.cols;
    __global uint *cand = s.work + SL_WORK_CAND(s.N) + at * SL_K;
    __global uchar *wb = workBytes(&s);
    __global uchar *cm = wb + SL_WORK_CM(s.N) + at * SL_K, *ct = wb + SL_WORK_CT(s.N) + at * SL_K;
    // NATIVE5-FIX2: the paths that can cross this block landed in the cells above and left of it and in its own
    const uint c00 = (uint) (rr * (s.cols + 1) + cc), c01 = c00 + 1u, c10 = c00 + (uint) (s.cols + 1), c11 = c10 + 1u;
    int n = 0;
    ONE_AT_A_TIME
    for (int l = 0; l < 4; l++) {
        __global const uint *full = s.land + SL_LAND_FULL(s.cells) + (uint) l * s.cells;
        if (full[c00] | full[c01] | full[c10] | full[c11]) {
            n = gatherByBounds(&s, l, cc, rr, cand, cm, ct, n);
            continue;
        }
        __global const uint *slots = s.land + SL_LAND_SLOTS(s.cells) + (uint) l * s.cells * SL_SLOTS;
        __global const uint *q0 = slots + c00 * SL_SLOTS, *q1 = slots + c01 * SL_SLOTS, *q2 = slots + c10 * SL_SLOTS,
                            *q3 = slots + c11 * SL_SLOTS;
        const uint a0 = q0[0], a1 = q0[1], a2 = q0[2], a3 = q0[3], b0 = q1[0], b1 = q1[1], b2 = q1[2], b3 = q1[3];
        const uint e0 = q2[0], e1 = q2[1], e2 = q2[2], e3 = q2[3], f0 = q3[0], f1 = q3[1], f2 = q3[2], f3 = q3[3];
        const int far = reachOf(&s, l);
        uint low = 0;
        ONE_AT_A_TIME
        for (int t = 0; t < 4 * SL_SLOTS; t++) {   // the kept blocks from the smallest number up: the processor's order
            uint m = SL_EMPTY;
            SL_PICK(a0); SL_PICK(a1); SL_PICK(a2); SL_PICK(a3); SL_PICK(b0); SL_PICK(b1); SL_PICK(b2); SL_PICK(b3);
            SL_PICK(e0); SL_PICK(e1); SL_PICK(e2); SL_PICK(e3); SL_PICK(f0); SL_PICK(f1); SL_PICK(f2); SL_PICK(f3);
            if (m == SL_EMPTY) {
                break;
            }
            const int r = (int) m / s.cols, c = (int) m % s.cols;
            if (r >= rr - far && r <= rr + far) {   // within the field's reach (always: reachOf())
                n = consider(&s, l, r, c, cc, rr, cand, cm, ct, n);
            }
            low = m + 1u;
        }
    }
    wb[SL_WORK_CN(s.N) + at] = (uchar) n;
}

#undef SL_PICK

// ---- selRing: one item per output block ----------------------------------------------------------------------------

KERNEL void selRing(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    __global uchar *wb = workBytes(&s);
    __global const uchar *counts = wb + SL_WORK_CN(s.N);
    const int own = counts[at];
    if (own != 0) {
        wb[SL_WORK_CNF(s.N) + at] = (uchar) own;
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uint *cand = s.work + SL_WORK_CAND(s.N);
    int n = 0;
    ONE_AT_A_TIME
    for (int q = 1; q < SL_RINGS && n == 0; q++) {
        const int rr1 = least(s.rows - 1, r + q), cc1 = least(s.cols - 1, c + q);
        ONE_AT_A_TIME
        for (int rr = most(0, r - q); rr <= rr1; rr++) {
            ONE_AT_A_TIME
            for (int cc = most(0, c - q); cc <= cc1; cc++) {
                const int o = rr * s.cols + cc, m = counts[o];
                if (most(magnitude(rr - r), magnitude(cc - c)) != q || m == 0) {
                    continue;
                }
                ONE_AT_A_TIME
                for (int i = 0; i < m; i++) {   // Selection's add(): a vector not there yet, while there is room
                    const uint v = cand[o * SL_K + i];
                    int j = 0;
                    while (j < n && cand[at * SL_K + j] != v) {
                        j++;
                    }
                    if (j == n && n < SL_K) {
                        cand[at * SL_K + n] = v;
                        n++;
                    }
                }
            }
        }
    }
    ONE_AT_A_TIME
    for (int i = 0; i < n; i++) {   // plain candidates, both sides
        wb[SL_WORK_CM(s.N) + at * SL_K + i] = SL_MODE_BOTH;
        wb[SL_WORK_CT(s.N) + at * SL_K + i] = 0;
    }
    wb[SL_WORK_CNF(s.N) + at] = (uchar) (n | SL_RING_MARK);
}

// ---- selCosts: one item per output block ---------------------------------------------------------------------------

KERNEL void selCosts(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uchar *wb = workBytes(&s);
    __global const uint *cand = s.work + SL_WORK_CAND(s.N) + at * SL_K;
    __global int *cost = (__global int *) (s.work + SL_WORK_COST(s.N)) + at * SL_K;
    __global uchar *cm = wb + SL_WORK_CM(s.N) + at * SL_K;
    __global const uchar *ct = wb + SL_WORK_CT(s.N) + at * SL_K;
    __global const uint *actA = s.pair + SL_PAIR_ACT_A(s.N, s.NA), *actB = s.pair + SL_PAIR_ACT_B(s.N, s.NA);
    const int n = wb[SL_WORK_CNF(s.N) + at] & (SL_RING_MARK - 1);
    uint out = 0;
    int mode = SL_MODE_BOTH;
    if (n == 1) {   // nothing to compare: the sweep leaves it too
        out = cand[0];
        mode = cm[0] == SL_MODE_SIDES ? SL_MODE_BOTH : cm[0];
    } else {
        int best = SL_BIG * 2 + 1;   // INT_MAX
        ONE_AT_A_TIME
        for (int i = 0; i < n; i++) {
            const uint v = cand[i];
            const int ax = 16 * c - part(vx(v), s.phase), ay = 16 * r - part(vy(v), s.phase);
            const int bx = ax + vx(v), by = ay + vy(v);
            int md = cm[i], d;
            if (md == SL_MODE_FROM || md == SL_MODE_TO) {
                d = SL_ONE_SIDED * SL_AREA;
            } else if (gone(ax, ay, s.width, s.height) || gone(bx, by, s.width, s.height)) {
                d = SL_OUTSIDE * SL_AREA;
            } else {
                d = windowSadPlanes(&s, ax, ay, bx, by)   // NATIVE5-FIX2: windowSad() from the planes
                    - least(activityAt(actA, s.actW, s.actH, ax, ay), activityAt(actB, s.actW, s.actH, bx, by))
                      * SL_DETAIL_CREDIT / 16;
            }
            if (md == SL_MODE_SIDES) {
                d += SL_UNSURE * SL_AREA;
                md = SL_MODE_BOTH;
                cm[i] = SL_MODE_BOTH;
            }
            if (ct[i]) {
                d -= SL_ON_TOP * SL_AREA;
            }
            cost[i] = d;
            if (d < best) {
                best = d;
                out = v;
                mode = md;
            }
        }
    }
    s.work[SL_WORK_OUT0(s.N) + at] = out;
    wb[SL_WORK_MODE0(s.N) + at] = (uchar) mode;
}

// ---- selSweep: one item per output block ---------------------------------------------------------------------------

// Selection::Around::cost() with the neighbours' choices before the sweep. NATIVE5-FIX1: the 8 neighbours are read
// once for all candidates (weight 0 outside the picture: the processor leaves those out)
typedef struct {
    uint q[8];
    int w[8];
} Around;

INLINE Around aroundOf(__global const uint *restrict before, int cols, int rows, int c, int r) {
    Around a;
    for (int k = 0; k < 8; k++) {
        const int dc = k == 0 ? -1 : k == 1 ? 1 : k == 2 ? 0 : k == 3 ? 0 : (k & 1) ? 1 : -1;
        const int dr = k < 2 ? 0 : k == 2 ? -1 : k == 3 ? 1 : k < 6 ? -1 : 1;
        const int cc = c + dc, rr = r + dr, inside = cc >= 0 && rr >= 0 && cc < cols && rr < rows;
        a.q[k] = inside ? before[rr * cols + cc] : 0u;
        a.w[k] = inside ? (k < 4 ? 2 : 1) : 0;
    }
    return a;
}

INLINE int smoothness(const Around *a, uint v) {
    int sum = 0;
    for (int k = 0; k < 8; k++) {
        sum += a->w[k] * least(SL_CHOICE_CAP, magnitude(vx(a->q[k]) - vx(v)) + magnitude(vy(a->q[k]) - vy(v)));
    }
    return sum;
}

KERNEL void selSweep(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uchar *wb = workBytes(&s);
    __global const uint *before = s.work + SL_WORK_OUT0(s.N);
    const int m = wb[SL_WORK_CNF(s.N) + at] & (SL_RING_MARK - 1);
    uint v = before[at];
    int mode = wb[SL_WORK_MODE0(s.N) + at];
    if (m >= 2) {
        __global const uint *cand = s.work + SL_WORK_CAND(s.N) + at * SL_K;
        __global const int *cost = (__global const int *) (s.work + SL_WORK_COST(s.N)) + at * SL_K;
        int best = SL_BIG * 2 + 1, bi = 0;
        const Around around = aroundOf(before, s.cols, s.rows, c, r);
        ONE_AT_A_TIME
        for (int j = 0; j < m; j++) {
            const int e = cost[j] + smoothness(&around, cand[j]) * SL_CHOICE_WEIGHT;
            if (e < best) {
                best = e;
                bi = j;
            }
        }
        v = cand[bi];
        mode = wb[SL_WORK_CM(s.N) + at * SL_K + bi];
    }
    // graphics: a long vector does not carry them along, nor draws a moving picture from over them
    if (magnitude(vx(v)) + magnitude(vy(v)) >= SL_HOLD_LONG) {
        __global const uchar *graphic = pairBytes(&s) + SL_PAIR_GRAPHIC(s.N);
        const int ax = 16 * c - part(vx(v), s.phase), ay = 16 * r - part(vy(v), s.phase);
        const int bx = ax + vx(v), by = ay + vy(v);
        const int ga = graphic[limit((ay + 8) >> 4, 0, s.rows - 1) * s.cols + limit((ax + 8) >> 4, 0, s.cols - 1)] != 0;
        const int gb = graphic[limit((by + 8) >> 4, 0, s.rows - 1) * s.cols + limit((bx + 8) >> 4, 0, s.cols - 1)] != 0;
        if ((ga || mode == SL_MODE_TO) && (gb || mode == SL_MODE_FROM)) {
            v = 0;
            mode = SL_MODE_BOTH;
        } else if (ga) {
            mode = SL_MODE_TO;
        } else if (gb) {
            mode = SL_MODE_FROM;
        }
    }
    s.work[SL_WORK_OUT1(s.N) + at] = v;
    wb[SL_WORK_MODE1(s.N) + at] = (uchar) mode;
}

// ---- selMend: one item per output block ----------------------------------------------------------------------------

INLINE int apart(uint a, uint b) { return magnitude(vx(a) - vx(b)) + magnitude(vy(a) - vy(b)); }

// how many blocks around (r0 .. r1, c0 .. c1) move as v does
INLINE int movingAs(__global const uint *of, int cols, int r0, int r1, int c0, int c1, uint v) {
    int n = 0;
    ONE_AT_A_TIME
    for (int rr = r0; rr <= r1; rr++) {
        ONE_AT_A_TIME
        for (int cc = c0; cc <= c1; cc++) {
            n += apart(of[rr * cols + cc], v) <= SL_MEND_NEAR;
        }
    }
    return n;
}

// how badly the picture before and after match along v (Selection::mend()'s matched())
INLINE int matchedAlong(const Sel *s, int c, int r, uint v) {
    const int ax = 16 * c - part(vx(v), s->phase), ay = 16 * r - part(vy(v), s->phase);
    if (gone(ax, ay, s->width, s->height) || gone(ax + vx(v), ay + vy(v), s->width, s->height)) {
        return SL_OUTSIDE * SL_AREA;
    }
    return windowSadPlanes(s, ax, ay, ax + vx(v), ay + vy(v));
}

KERNEL void selMend(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uchar *wb = workBytes(&s);
    __global const uint *now = s.work + SL_WORK_OUT1(s.N);
    const uint own = now[at];
    int mode = wb[SL_WORK_MODE1(s.N) + at];
    uint v = own;
    const int r0 = most(0, r - SL_MEND_RADIUS), r1 = least(s.rows - 1, r + SL_MEND_RADIUS);
    const int c0 = most(0, c - SL_MEND_RADIUS), c1 = least(s.cols - 1, c + SL_MEND_RADIUS);
    const int mine = movingAs(now, s.cols, r0, r1, c0, c1, own);
    if (2 * mine < (r1 - r0 + 1) * (c1 - c0 + 1)) {
        const int allowed = least(SL_MEND_GOOD * SL_AREA, mode == SL_MODE_BOTH
                                  ? matchedAlong(&s, c, r, own) + SL_MEND_WORSE * SL_AREA : SL_MEND_ONE * SL_AREA);
        int best = mine * SL_MEND_RATIO;
        ONE_AT_A_TIME
        for (int i = 0; i < 16; i++) {
            // the blocks around it, some further out (Selection::mend()'s RING): dx + 3 and dy + 3 of each in 4 bits
            const uint low = i < 8 ? 0x34324323u : 0x36306303u, high = i < 8 ? 0x55155111u : 0x44244222u;
            const uint q = ((i & 7) < 4 ? low : high) >> (8 * (i & 3));
            const int cc = c + (int) (q >> 4 & 15u) - 3, rr = r + (int) (q & 15u) - 3;
            if (cc < 0 || rr < 0 || cc >= s.cols || rr >= s.rows) {
                continue;
            }
            const uint u = now[rr * s.cols + cc];
            if (u == v || apart(u, own) <= SL_MEND_NEAR) {
                continue;
            }
            const int n = movingAs(now, s.cols, r0, r1, c0, c1, u);
            if (n >= SL_MEND_LEAST && n > best && matchedAlong(&s, c, r, u) <= allowed) {
                best = n;
                v = u;
            }
        }
        if (v != own) {
            mode = SL_MODE_BOTH;
        }
    }
    s.work[SL_WORK_OUT0(s.N) + at] = v;
    wb[SL_WORK_MODE0(s.N) + at] = (uchar) mode;
}

// ---- selBad: one item per output block -----------------------------------------------------------------------------

KERNEL void selBad(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uchar *wb = workBytes(&s);
    int bad = 0;
    __global const uint *mended = s.work + SL_WORK_OUT0(s.N);
    const uint v = mended[at];
    int others = 0;   // neighbours that move otherwise
    ONE_AT_A_TIME
    for (int rr = most(0, r - 1); rr <= least(s.rows - 1, r + 1); rr++) {
        ONE_AT_A_TIME
        for (int cc = most(0, c - 1); cc <= least(s.cols - 1, c + 1); cc++) {
            others += apart(mended[rr * s.cols + cc], v) > SL_LOOSE_NEAR;
        }
    }
    if ((wb[SL_WORK_MODE0(s.N) + at] & 3) == SL_MODE_BOTH) {
        const int ax = limit(16 * c - part(vx(v), s.phase), -16, 2 * s.width);
        const int ay = limit(16 * r - part(vy(v), s.phase), -16, 2 * s.height);
        const int bx = limit(ax + vx(v), -16, 2 * s.width), by = limit(ay + vy(v), -16, 2 * s.height);
        // NATIVE5-FIX2: the 8 x 8 samples from the planes, a row in two words
        uint a = planeAt(&s, (uint) ((ax & 1) | (ay & 1) << 1), ax >> 1, ay >> 1);
        uint b = planeAt(&s, (uint) ((bx & 1) | (by & 1) << 1), bx >> 1, by >> 1);
        uint sum = 0;
        ONE_AT_A_TIME
        for (int j = 0; j < 8; j++) {
            sum = sadRow2(s.planeA, a, s.planeB, b, sum);
            a += s.ps;
            b += s.ps;
        }
        const int d = (int) sum;
        __global const uint *actA = s.pair + SL_PAIR_ACT_A(s.N, s.NA), *actB = s.pair + SL_PAIR_ACT_B(s.N, s.NA);
        bad = d >= SL_TRUST_DIFF * 64 && (d >> 6) * 256 * 16 >= SL_TRUST_DETAIL
              * least(activityAt(actA, s.actW, s.actH, ax, ay), activityAt(actB, s.actW, s.actH, bx, by)) ? SL_IS_BAD : 0;
    }
    bad |= others > SL_LOOSE_OTHERS ? SL_IS_LOOSE : 0;
    wb[SL_WORK_BAD(s.N) + at] = (uchar) bad;
}

// ---- selTrust: one item per output block ---------------------------------------------------------------------------

KERNEL void selTrust(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int at = (int) (GROUP_X() * 64 + ITEM());
    if (at >= (int) s.N) {
        return;
    }
    const int c = at % s.cols, r = at / s.cols;
    __global uchar *wb = workBytes(&s);
    __global const uchar *bad = wb + SL_WORK_BAD(s.N);
    const int r0 = most(0, r - SL_TRUST_RADIUS), r1 = least(s.rows - 1, r + SL_TRUST_RADIUS);
    const int c0 = most(0, c - SL_TRUST_RADIUS), c1 = least(s.cols - 1, c + SL_TRUST_RADIUS);
    int sum = 0, loose = 0;
    ONE_AT_A_TIME
    for (int rr = r0; rr <= r1; rr++) {
        ONE_AT_A_TIME
        for (int cc = c0; cc <= c1; cc++) {
            const int b = bad[rr * s.cols + cc];
            sum += b & SL_IS_BAD;
            loose += b >> 1;
        }
    }
    const int all = (r1 - r0 + 1) * (c1 - c0 + 1), share = 100 * sum / all, apartShare = 100 * loose / all;
    const int trust = least(limit((SL_TRUST_TO - share) * 16 / (SL_TRUST_TO - SL_TRUST_FROM), 0, 16),
                            share < SL_LOOSE_BAD ? 16 : limit((SL_LOOSE_TO - apartShare) * 16 / (SL_LOOSE_TO - SL_LOOSE_FROM), 0, 16));
    const int graphic = pairBytes(&s)[SL_PAIR_GRAPHIC(s.N) + at] != 0;
    // a block nobody trusts moves nowhere: its neighbours are not drawn with its movement either
    const int mode = (trust == 0 ? SL_MODE_BOTH : wb[SL_WORK_MODE0(s.N) + at]) | (graphic ? SL_MODE_HOLD : 0);
    wb[SL_WORK_TRUST(s.N) + at] = (uchar) trust;
    s.blocks[2 * at] = trust == 0 ? 0u : s.work[SL_WORK_OUT0(s.N) + at];
    s.blocks[2 * at + 1] = (uint) trust | (uint) mode << 8;
}

// ---- selRows: one item per row of blocks ---------------------------------------------------------------------------

KERNEL void selRows(SEL_ARGS) {
    const Sel s = SEL_OF();
    const int r = (int) (GROUP_X() * 64 + ITEM());
    if (r >= s.rows) {
        return;
    }
    __global const uchar *trust = workBytes(&s) + SL_WORK_TRUST(s.N) + r * s.cols;
    uint n = 0;
    ONE_AT_A_TIME
    for (int c = 0; c < s.cols; c++) {
        n += trust[c] < 8;
    }
    s.work[SL_WORK_ROWS(s.N) + r] = n;
}
