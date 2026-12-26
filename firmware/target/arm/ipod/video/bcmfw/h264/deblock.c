/***************************************************************************
 *              __________                   __    __________
 *   Open       \______   \_______    ____  |  | __\______   \  ____  ___  ___
 *   Source      |     ___/\_  __ \  /  _ \ |  |/ / |    |  _/ /  _ \ \  \/  /
 *   Player      |    |     |  | \/ (  <_> )|    <  |    |   \(  <_> ) >    <
 *   Firmware    |____|     |__|     \____/ |__|_ \ |______  / \____/ /__/\_ \
 *                                               \/        \/               \/
 *
 * Custom firmware for the iPod Video, 5th generation (5G and 5.5G).
 * Not affiliated with or endorsed by Apple Inc.
 *
 * H.264 decoder: the deblocking filter (8.7) for progressive frames, run
 * over the whole picture once all its macroblocks are decoded.  Edges
 * whose boundary strengths are all 0 cost only the bS derivation.
 *
 * Copyright (C) 2026 prokopto-dev
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/
#include "h264_int.h"

#if H264_VPU_DBK
#include "vpu_kernels.h"
#define REF(name) name##_c
#else
#define REF(name) name
#endif

/* Tables 8-16 and 8-17 by QP + offset + 12, so that no index needs clipping
 * (-12 .. 63).  alpha' and beta', the latter for bits 8-15 of a word */
#define OFF 12
static const uint8_t alpha_tab[52 + 2 * OFF] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 4, 4, 5, 6, 7, 8, 9, 10, 12, 13, 15, 17, 20, 22, 25, 28, 32, 36,
    40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255
};
static const uint8_t beta_tab[52 + 2 * OFF] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11,
    11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18, 18, 18, 18, 18,
    18, 18, 18, 18, 18, 18, 18, 18
};
/* tC0' for bS 1, and for bS 2 in bits 8-15; and for bS 3 */
#define TC(a, b) ((a) | (b) << 8)
static const uint16_t tc_tab[52 + 2 * OFF] = {
    TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0),
    TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0),
    TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0),
    TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0),
    TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 0), TC(0, 1), TC(0, 1),
    TC(1, 1), TC(1, 1), TC(1, 1), TC(1, 1), TC(1, 1), TC(1, 1), TC(1, 1),
    TC(1, 1), TC(1, 2), TC(1, 2), TC(2, 2), TC(2, 2), TC(2, 3), TC(2, 3),
    TC(3, 3), TC(3, 4), TC(3, 4), TC(4, 5), TC(4, 5), TC(4, 6), TC(5, 7),
    TC(6, 8), TC(6, 8), TC(7, 10), TC(8, 11), TC(9, 12), TC(10, 13),
    TC(11, 15), TC(13, 17), TC(13, 17), TC(13, 17), TC(13, 17), TC(13, 17),
    TC(13, 17), TC(13, 17), TC(13, 17), TC(13, 17), TC(13, 17), TC(13, 17),
    TC(13, 17), TC(13, 17)
};
#undef TC
static const uint8_t tc3_tab[52 + 2 * OFF] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5,
    6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 23, 25, 25, 25, 25, 25, 25, 25,
    25, 25, 25, 25, 25, 25
};

/* A macroblock's edges (struct h264_dbk_mb), one function a plane kind: the
 * vector kernels (gen_vpu.py) or these */
#if !H264_VPU_DBK || H264_VPU_REF
static void luma_line(uint8_t *line, int xs, int alpha, int beta, int strong, int c0)
{
    int p0 = line[-xs], p1 = line[-2 * xs], p2 = line[-3 * xs];
    int q0 = line[0], q1 = line[xs], q2 = line[2 * xs];
    int ap, aq;

    if (iabs(p0 - q0) >= alpha || iabs(p1 - p0) >= beta || iabs(q1 - q0) >= beta)
        return;
    ap = iabs(p2 - p0);
    aq = iabs(q2 - q0);
    if (!strong)
    {
        int tc = c0 + (ap < beta) + (aq < beta);
        int delta = CLIP3(-tc, tc, ((q0 - p0) * 4 + (p1 - q1) + 4) >> 3);
        line[-xs] = clip255(p0 + delta);
        line[0] = clip255(q0 - delta);
        if (ap < beta)
            line[-2 * xs] = p1 + CLIP3(-c0, c0,
                (p2 + ((p0 + q0 + 1) >> 1) - 2 * p1) >> 1);
        if (aq < beta)
            line[xs] = q1 + CLIP3(-c0, c0,
                (q2 + ((p0 + q0 + 1) >> 1) - 2 * q1) >> 1);
        return;
    }
    strong = iabs(p0 - q0) < ((alpha >> 2) + 2);
    if (ap < beta && strong)
    {
        int p3 = line[-4 * xs];
        line[-xs] = (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3;
        line[-2 * xs] = (p2 + p1 + p0 + q0 + 2) >> 2;
        line[-3 * xs] = (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3;
    }
    else
        line[-xs] = (2 * p1 + p0 + q1 + 2) >> 2;
    if (aq < beta && strong)
    {
        int q3 = line[3 * xs];
        line[0] = (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3;
        line[xs] = (p0 + q0 + q1 + q2 + 2) >> 2;
        line[2 * xs] = (2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3;
    }
    else
        line[0] = (2 * q1 + q0 + p1 + 2) >> 2;
}

static void chroma_line(uint8_t *line, int xs, int alpha, int beta, int strong, int c0)
{
    int p0 = line[-xs], p1 = line[-2 * xs], q0 = line[0], q1 = line[xs];

    if (iabs(p0 - q0) >= alpha || iabs(p1 - p0) >= beta || iabs(q1 - q0) >= beta)
        return;
    if (!strong)
    {
        int delta = CLIP3(-(c0 + 1), c0 + 1, ((q0 - p0) * 4 + (p1 - q1) + 4) >> 3);
        line[-xs] = clip255(p0 + delta);
        line[0] = clip255(q0 - delta);
    }
    else
    {
        line[-xs] = (2 * p1 + p0 + q1 + 2) >> 2;
        line[0] = (2 * q1 + q0 + p1 + 2) >> 2;
    }
}

void REF(h264_dbk_luma_mb)(uint8_t *y, int stride, const struct h264_dbk_mb *p)
{
    int e, l;

    for (e = 0; e < 8; e++)
    {
        int h = e >> 2, k = e & 3, strong = !k && (p->edges >> (8 + h) & 1);
        int i = k ? 2 : h;

        if (p->edges >> e & 1)
            for (l = 0; l < 16; l++)
                if (strong || p->m[e][0] >> l & 1)
                    luma_line(h ? y + 4 * k * stride + l : y + l * stride + 4 * k,
                              h ? stride : 1, p->ab[i] & 255, p->ab[i] >> 8, strong,
                              p->m[e][1] >> l & 1 ? p->tc[i] >> 8 : p->tc[i] & 255);
    }
}

void REF(h264_dbk_chroma_mb)(uint8_t *u, int stride, const struct h264_dbk_mb *p,
                             uint8_t *v)
{
    int e, l;

    for (e = 0; e < 4; e++)
    {
        int h = e >> 1, k = e & 1, strong = !k && (p->edges >> (8 + h) & 1);
        int i = k ? 2 : h;
        const uint16_t *m = &p->m[2 * e][2];

        if (p->edges >> (16 + e) & 1)
            for (l = 0; l < 16; l++)
                if (strong || m[0] >> l & 1)
                    chroma_line((l < 8 ? u : v) + (h ? 4 * k * stride + (l & 7)
                                                   : (l & 7) * stride + 4 * k),
                                h ? stride : 1, p->cab[i] & 255, p->cab[i] >> 8, strong,
                                m[1] >> l & 1 ? p->ctc[i] >> 8 : p->ctc[i] & 255);
    }
}
#endif /* C filters */

#if H264_VPU_DBK
#if H264_VPU_RUNTIME
void h264_dbk_luma_mb(uint8_t *y, int stride, const struct h264_dbk_mb *p)
{
    if (H264_USE_C(H264_OFF_DBK) || H264_BAD(H264_BAD_DBK | H264_BAD_DBK_LUMA))
        h264_dbk_luma_mb_c(y, stride, p);
    else
        h264_vdbk_luma_mb(y, stride, p);
}

void h264_dbk_chroma_mb(uint8_t *u, int stride, const struct h264_dbk_mb *p, uint8_t *v)
{
    if (H264_USE_C(H264_OFF_DBK) || H264_BAD(H264_BAD_DBK))
        h264_dbk_chroma_mb_c(u, stride, p, v);
    else
        h264_vdbk_chroma_mb(u, stride, p, v);
}
#else
#define h264_dbk_luma_mb   h264_vdbk_luma_mb
#define h264_dbk_chroma_mb h264_vdbk_chroma_mb
#endif
#endif

/* bS 1 between two blocks without coefficients: another reference, or a
 * vector component 4 or more apart */
static inline int apart(const h264_mvw *a, const h264_mvw *b)
{
    const int16_t *p = (const int16_t *)a, *q = (const int16_t *)b;

    return *a != *b && ((unsigned)(p[0] - q[0] + 3) > 6 ||
                        (unsigned)(p[1] - q[1] + 3) > 6);
}

/* The same along the edge between macroblock p, left of q or above it
 * (hor), and q: bit k of the result (4 k: a vertical edge) for segment k */
static unsigned apart_mb(const struct h264_mbinfo *p, const h264_mvw *pmv,
                         const struct h264_mbinfo *q, const h264_mvw *qmv, int hor)
{
    unsigned m = 0;
    int k;

    if (p->flags & q->flags & MBF_UNIFORM)
        return p->refpic[0] != q->refpic[0] || apart(pmv, qmv) ? hor ? 0xf : 0x1111 : 0;
    if (hor)
    {
        for (k = 0, pmv += 12; k < 4; k++)
            if (p->refpic[2 + (k >> 1)] != q->refpic[k >> 1] || apart(pmv + k, qmv + k))
                m |= 1u << k;
    }
    else
        for (k = 0; k < 16; k += 4)
            if (p->refpic[(k >> 2 & 2) + 1] != q->refpic[k >> 2 & 2] ||
                apart(pmv + k + 3, qmv + k))
                m |= 1u << k;
    return m;
}

/* The same inside a macroblock with more than one vector: bit r for the edge
 * left of block r (raster) in m[0], above it in m[1] */
static void apart_inner(const struct h264_mbinfo *q, const h264_mvw *mv, unsigned m[2])
{
    unsigned v = 0, h = 0;
    int r;

    if (q->refpic[0] != q->refpic[1] || apart(mv + 1, mv + 2))
        v |= 0x0044;
    if (q->refpic[2] != q->refpic[3] || apart(mv + 9, mv + 10))
        v |= 0x4400;
    if (q->refpic[0] != q->refpic[2] || apart(mv + 4, mv + 8))
        h |= 0x0300;
    if (q->refpic[1] != q->refpic[3] || apart(mv + 6, mv + 10))
        h |= 0x0c00;
    if (!(q->flags & MBF_UNI8))
        for (r = 0, v = h = 0; r < 16; r++)
        {
            int r8 = (r >> 2 & 2) | (r >> 1 & 1);

            if (r & 3 && (((r & 1) == 0 && q->refpic[r8] != q->refpic[r8 - 1]) ||
                          apart(mv + r - 1, mv + r)))
                v |= 1u << r;
            if (r > 3 && (((r & 4) == 0 && q->refpic[r8] != q->refpic[r8 - 2]) ||
                          apart(mv + r - 4, mv + r)))
                h |= 1u << r;
        }
    m[0] = v;
    m[1] = h;
}

/* A nibble's bits, one a block along an edge, as the filters' lanes: four
 * lines of luma each, or two of Cb and two of Cr */
static const uint16_t luma_lanes[16] = {
    0x0000, 0x000f, 0x00f0, 0x00ff, 0x0f00, 0x0f0f, 0x0ff0, 0x0fff,
    0xf000, 0xf00f, 0xf0f0, 0xf0ff, 0xff00, 0xff0f, 0xfff0, 0xffff
};
static const uint16_t chroma_lanes[16] = {
    0x0000, 0x0303, 0x0c0c, 0x0f0f, 0x3030, 0x3333, 0x3c3c, 0x3f3f,
    0xc0c0, 0xc3c3, 0xcccc, 0xcfcf, 0xf0f0, 0xf3f3, 0xfcfc, 0xffff
};

/* Edge e of one direction (hor: 1) to filter: its lanes from the blocks' bits
 * with any bS and with bS 2.  Returns its bits of struct h264_dbk_mb's edges. */
static inline uint32_t edge(struct h264_dbk_mb *o, int hor, int e, unsigned n,
                            unsigned n2)
{
    uint16_t *m = o->m[4 * hor + e];

    if (hor)
    {
        n = n >> 4 * e & 15;
        n2 = n2 >> 4 * e & 15;
        m[0] = luma_lanes[n];
        m[1] = luma_lanes[n2];
    }
    else
    {
        n = n >> e & 0x1111;
        n2 = n2 >> e & 0x1111;
        m[0] = n * 15;
        m[1] = n2 * 15;
        if (!(e & 1))               /* the four bits side by side */
        {
            n = n * 0x1248 >> 12 & 15;
            n2 = n2 * 0x1248 >> 12 & 15;
        }
    }
    if (e & 1)
        return 1u << (4 * hor + e);
    m[2] = chroma_lanes[n];
    m[3] = chroma_lanes[n2];
    return 1u << (4 * hor + e) | 0x10000u << (2 * hor + e / 2);
}

/* QPs and offsets as one word, to see that thresholds are there already */
static inline uint32_t dbk_key(const struct h264_mbinfo *q)
{
    return *(const h264_w4 *)&q->qp;
}

/* The thresholds of the vertical (0), the horizontal (1) macroblock edge or
 * the inner edges (2), at these QPs */
static H264_NOINLINE void thresholds(struct h264_dbk_mb *o, int i,
                                     const struct h264_mbinfo *q, int qp, int qpc)
{
    const int aoff = q->alpha_off + OFF, boff = q->beta_off + OFF;

    o->ab[i] = alpha_tab[qp + aoff] | beta_tab[qp + boff] << 8;
    o->tc[i] = tc_tab[qp + aoff];
    o->cab[i] = alpha_tab[qpc + aoff] | beta_tab[qpc + boff] << 8;
    o->ctc[i] = tc_tab[qpc + aoff];
}

/* Between macroblocks p and q: at the QPs' averages */
static inline void outer_thresholds(struct h264_dbk_mb *o, uint32_t *keys, int i,
                                    const struct h264_mbinfo *q, const struct h264_mbinfo *p)
{
    uint32_t k = dbk_key(q);

    if (p->qp == q->qp && p->qpc == q->qpc)
    {
        if (keys[i] != k)
        {
            keys[i] = k;
            thresholds(o, i, q, q->qp, q->qpc);
        }
    }
    else
    {
        keys[i] = DBK_NO_KEY;
        thresholds(o, i, q, (q->qp + p->qp + 1) >> 1, (q->qpc + p->qpc + 1) >> 1);
    }
}

/* An intra macroblock: bS 4 at its edges, 3 inside, whatever is next to it.
 * The inside stays ready for the next one with the same QPs. */
static H264_NOINLINE void intra_mb(struct h264_dec *d, const struct h264_mbinfo *q,
                                   int mx, int left, int top)
{
    struct h264_dbk_mb *o = &d->dbk_intra;
    const int aoff = q->alpha_off + OFF;
    uint32_t edges = 0x3ff | 0xf0000;
    int k;

    if (d->dbk_intra_key[2] != dbk_key(q))
    {
        d->dbk_intra_key[2] = dbk_key(q);
        thresholds(o, 2, q, q->qp, q->qpc);
        o->tc[2] = tc3_tab[q->qp + aoff];
        o->ctc[2] = tc3_tab[q->qpc + aoff];
        for (k = 0; k < 8; k++)
        {
            o->m[k][0] = o->m[k][2] = 0xffff;
            o->m[k][1] = o->m[k][3] = 0;
        }
    }
    if (left)
        outer_thresholds(o, d->dbk_intra_key, 0, q, q - 1);
    else
        edges &= ~0x10101u;
    if (top)
        outer_thresholds(o, d->dbk_intra_key, 1, q, q - d->mb_w);
    else
        edges &= ~0x40210u;
    o->edges = edges;
    h264_dbk_luma_mb(d->row_y + mx * 16, d->ls, o);
    h264_dbk_chroma_mb(d->row_u + mx * 8, d->cs, o, d->row_v + mx * 8);
}

/* A macroblock's inner edges with any bS */
static inline uint32_t inner_edges(struct h264_dbk_mb *o, const unsigned n1[2],
                                   unsigned n2v, unsigned n2h)
{
    uint32_t edges = 0;

    if (n1[0] & 0x2222)
        edges |= edge(o, 0, 1, n1[0], n2v);
    if (n1[0] & 0x4444)
        edges |= edge(o, 0, 2, n1[0], n2v);
    if (n1[0] & 0x8888)
        edges |= edge(o, 0, 3, n1[0], n2v);
    if (n1[1] & 0xf0)
        edges |= edge(o, 1, 1, n1[1], n2h);
    if (n1[1] & 0xf00)
        edges |= edge(o, 1, 2, n1[1], n2h);
    if (n1[1] & 0xf000)
        edges |= edge(o, 1, 3, n1[1], n2h);
    return edges;
}

static H264_NOINLINE void filter_mb(struct h264_dec *d, const struct h264_mbinfo *q,
                                    const h264_mvw *mv, int mx, int left, int top)
{
    struct h264_dbk_mb *o = &d->dbk_mb;
    const struct h264_mbinfo *pl = q - 1, *pt = q - d->mb_w;
    /* bit r: bS 2, and bS 1, left of block r (raster) in [0], above it in [1] */
    unsigned n2v, n2h, n1[2] = { 0, 0 }, nz;
    uint32_t edges = 0;

    if (q->flags & MBF_INTRA)
    {
        intra_mb(d, q, mx, left, top);
        return;
    }
    nz = q->nzmask;
    if (!(q->flags & MBF_UNIFORM))
        apart_inner(q, mv, n1);
    n2v = (nz | nz << 1) & 0xeeee;
    n2h = (nz | nz << 4) & 0xfff0;
    if (left)
    {
        if (pl->flags & MBF_INTRA)
        {
            n2v |= 0x1111;
            edges = 0x100;
        }
        else
        {
            n2v |= (nz | pl->nzmask >> 3) & 0x1111;
            if ((n2v & 0x1111) != 0x1111)
                n1[0] |= apart_mb(pl, mv - 16, q, mv, 0);
        }
    }
    if (top)
    {
        if (pt->flags & MBF_INTRA)
        {
            n2h |= 0xf;
            edges |= 0x200;
        }
        else
        {
            n2h |= (nz | pt->nzmask >> 12) & 0xf;
            if ((n2h & 0xf) != 0xf)
                n1[1] |= apart_mb(pt, mv - 16 * d->mb_w, q, mv, 1);
        }
    }
    n1[0] |= n2v;
    n1[1] |= n2h;
    if (!(n1[0] | n1[1]))
        return;
    if (n1[0] & 0x1111)
    {
        outer_thresholds(o, d->dbk_mb_key, 0, q, pl);
        edges |= edge(o, 0, 0, n1[0], n2v);
    }
    if (n1[1] & 0xf)
    {
        outer_thresholds(o, d->dbk_mb_key, 1, q, pt);
        edges |= edge(o, 1, 0, n1[1], n2h);
    }
    if ((n1[0] & 0xeeee) | (n1[1] & 0xfff0))
    {
        if (d->dbk_mb_key[2] != dbk_key(q))
        {
            d->dbk_mb_key[2] = dbk_key(q);
            thresholds(o, 2, q, q->qp, q->qpc);
        }
        if (o->ab[2] | o->cab[2])   /* else no thresholds: an index under 16 */
            edges |= inner_edges(o, n1, n2v, n2h);
    }
    o->edges = edges;
    if (edges & 0xff)
        h264_dbk_luma_mb(d->row_y + mx * 16, d->ls, o);
    if (edges >> 16)
        h264_dbk_chroma_mb(d->row_u + mx * 8, d->cs, o, d->row_v + mx * 8);
}

#ifdef H264_DEBUG
int h264_debug_no_deblock;
#endif

/* The ring's first macroblock row: the rows above it that its filter reads
 * and writes, to it (back 0) and back to the ring's end */
static H264_NOINLINE void ring_seam(struct h264_dec *d, int back)
{
    uint8_t *p[3] = { d->rg_y - 4 * d->ls, d->rg_u - 2 * d->cs, d->rg_v - 2 * d->cs };
    int k;

    for (k = 0; k < 3; k++)
    {
        int n = k ? 2 * d->cs : 4 * d->ls;
        uint8_t *end = p[k] + (k ? d->rg_rows / 2 * d->cs : d->rg_rows * d->ls);

        if (back)
            memcpy(end, p[k], n);
        else
            memcpy(p[k], end, n);
    }
}

void h264_deblock_picture(struct h264_dec *d)
{
    const struct h264_mbinfo *q = d->mbi;
    const h264_mvw *mv = (const h264_mvw *)d->mvs;
    int mx, my, seam;
#ifdef H264_DEBUG
    if (h264_debug_no_deblock)
        return;
#endif
    if (d->plain)
        return;
    for (my = 0; my < d->mb_h; my++)
    {
        H264_PROG(0x32, my);
        H264_TICK();
        h264_row(d, my);
        seam = my && d->row_y == d->rg_y;
        if (seam)
            ring_seam(d, 0);
        for (mx = 0; mx < d->mb_w; mx++, q++, mv += 16)
            if (q->dbk_idc != 1)
                filter_mb(d, q, mv, mx, mx && (q->dbk_idc != 2 || q[-1].slice == q->slice),
                          my && (q->dbk_idc != 2 || q[-d->mb_w].slice == q->slice));
        if (seam)
            ring_seam(d, 1);
    }
}
