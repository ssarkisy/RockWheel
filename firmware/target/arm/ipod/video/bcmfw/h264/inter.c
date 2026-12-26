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
 * H.264 decoder: inter prediction of one partition (8.4.2.2), luma and
 * both chroma planes, into the picture being decoded.  Reference sample
 * positions outside the picture are clamped to its edge (8-228, 8-229):
 * blocks that reach outside go through a small edge-extended copy, so
 * the kernels never read outside a plane.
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

#define EDGE_LS 32      /* the luma window's stride (21 wide) */
#define EDGE_CS 16      /* the chroma window's (9 wide) */

/* A plane to read: in the ring its rows from wrap on are back bytes further
 * up (a picture in one piece: none are) */
struct plane {
    const uint8_t *p;            /* row 0 */
    int wrap, back;
};

/* Copy a w x h window at (x, y) of a W x H plane to columns c.. of the edge
 * buffer's rows, with the plane's first and last rows and columns repeated
 * around it.  What is beside the window in the rows, and up to 3 rows after
 * it, is overwritten. */
static void edge_copy(uint8_t *dst, int ds, int c, const struct plane *s, int ps,
                      int W, int H, int x, int y, int w, int h)
{
    int l, r, t, b, i, j;
    const uint8_t *src;
    uint8_t *row;

    /* one row and one column are in the plane at least: the nearest */
    x = CLIP3(1 - w, W - 1, x);
    y = CLIP3(1 - h, H - 1, y);
    l = x < 0 ? -x : 0;
    r = x + w > W ? W - x : w;
    t = y < 0 ? -y : 0;
    b = y + h > H ? H - y : h;
    src = s->p + (y + t) * ps + x + l;
    if (y >= s->wrap)
        src -= s->back;
    row = dst + c + l;
    if (t)
        h264_mc_copy(row, ds, src, 0, r - l, t);
    h264_mc_copy(row + t * ds, ds, src, ps, r - l, b - t);
    if (b < h)
        h264_mc_copy(row + b * ds, ds, src + (b - t - 1) * ps, 0, r - l, h - b);
    if (l)
        for (row = dst, l += c, j = h; j; j--, row += ds)
        {
            uint32_t v = row[l] * 0x01010101u;

            for (i = 0; i + 4 <= l; i += 4)
                *(h264_w4 *)(row + i) = v;
            for (; i < l; i++)
                row[i] = v;
        }
    if (r < w)
        for (row = dst + c, j = h; j; j--, row += ds)
        {
            uint32_t v = row[r - 1] * 0x01010101u;

            for (i = r; (c + i) & 3; i++)
                row[i] = v;
            for (; i < w; i += 4)
                *(h264_w4 *)(row + i) = v;
        }
}

/* Where luma rows [y0, y1) of ref are to be read: in the ring while they are
 * still there, else in its frame, once they are */
static inline int in_ring(struct h264_dec *d, const struct h264_frame *ref,
                          int y0, int y1)
{
    if (ref != d->rg_ref)
        return 0;
    if (y0 >= d->rg_lo)
        return 1;
    if (d->co_frame)
        h264_ring_wait(d, y1);
    return 0;
}

/* A partition whose vectors reach past the picture's edge, or nearly */
static H264_NOINLINE void inter_pred_edge(struct h264_dec *d, const struct h264_frame *ref,
                     int bx, int by, int bw, int bh, const int16_t *mv)
{
    /* the edge-emulation window at a stride of 32 (luma, 21 rows) or 16
     * (chroma): a multiple of 16, so the vector kernels' vldp/vldq pairs
     * keep one 16-byte line phase from row to row, the only form Apple's
     * code uses and silicon has run (strides of 21 and 9 until 2026-10-25:
     * unknown on silicon, alignment-audit.md; + 32: vector kernels read
     * 32-byte rows) */
    uint8_t *tmp = d->edge;             /* 24 * EDGE_LS + 32 */
    const struct h264_mb *m = &d->mb;
    int W = d->mb_w * 16, H = d->mb_h * 16, CW = W / 2, CH = H / 2;
    int LS = d->ls, CS = d->cs;         /* the planes' strides */
    int w = bw * 4, h = bh * 4, cw = w / 2, ch = h / 2;
    int px = m->x * 16 + bx * 4, py = m->y * 16 + by * 4;
    int x = px + (mv[0] >> 2), y = py + (mv[1] >> 2);
    int fx = mv[0] & 3, fy = mv[1] & 3, p, mx, my, ring;
    int y0, y1;                         /* the rows read */
    uint8_t *dst = d->row_y + by * 4 * LS + px;
    struct plane s;

    /* luma: the 6-tap needs x-2 .. x+w+2 when fx != 0 and y-2 .. y+h+2
     * when fy != 0; whole-sample directions need no margin */
    mx = fx ? 2 : 0;
    my = fy ? 2 : 0;
    y0 = y - my;
    y1 = y + h + my + (my >> 1);
    /* the rows for chroma are among luma's, but for one more */
    ring = in_ring(d, ref, CLIP3(0, H - 1, y0) & ~1, CLIP3(1, H, y1 + 1));
    if (ring)
    {
        s.p = d->rg_y + d->rg_rpos * LS;
        s.wrap = d->rg_rows - d->rg_rpos;
        s.back = d->rg_rows * LS;
    }
    else
    {
        s.p = ref->y;
        s.wrap = 1 << 30;
        s.back = 0;
    }
    if (x - mx >= 0 && y0 >= 0 && x + w + mx + (mx >> 1) <= W && y1 <= H)
        h264_mc_luma(dst, LS, s.p + y * LS + x - (y0 >= s.wrap ? s.back : 0),
                     LS, w, h, fx, fy);
    else
    {
        /* only the samples the filter reads: the margins of a direction
         * with a fractional phase (the kernels' other taps are unused) */
        edge_copy(tmp + (2 - my) * EDGE_LS, EDGE_LS, 2 - mx, &s, LS, W, H,
                  x - mx, y0, w + 2 * mx + (mx >> 1), y1 - y0);
        h264_mc_luma(dst, LS, tmp + 2 * EDGE_LS + 2, EDGE_LS, w, h, fx, fy);
    }

    /* chroma (4:2:0): eighth-sample vectors */
    px >>= 1;
    py >>= 1;
    x = px + (mv[0] >> 3);
    y = py + (mv[1] >> 3);
    fx = mv[0] & 7;
    fy = mv[1] & 7;
    s.wrap >>= 1;
    s.back >>= 2;                       /* half the rows, half as wide */
    for (p = 0; p < 2; p++)
    {
        uint8_t *cd = (p ? d->row_v : d->row_u) + by * 2 * CS + px;
        if (ring)
            s.p = (p ? d->rg_v : d->rg_u) + (d->rg_rpos >> 1) * CS;
        else
            s.p = p ? ref->v : ref->u;
        if (x >= 0 && y >= 0 && x + cw + (fx != 0) <= CW &&
            y + ch + (fy != 0) <= CH)
            h264_mc_chroma(cd, CS, s.p + y * CS + x - (y >= s.wrap ? s.back : 0),
                           CS, cw, ch, fx, fy);
        else
        {
            edge_copy(tmp, EDGE_CS, 0, &s, CS, CW, CH, x, y, cw + (fx != 0),
                      ch + (fy != 0));
            h264_mc_chroma(cd, CS, tmp, EDGE_CS, cw, ch, fx, fy);
        }
    }
}

void h264_inter_pred(struct h264_dec *d, const struct h264_frame *ref,
                     int bx, int by, int bw, int bh, const int16_t *mv)
{
    int LS = d->ls, w = bw * 4, h = bh * 4, vx = mv[0], vy = mv[1];
    int px = d->mb.x * 16 + bx * 4, x = px + (vx >> 2);
    int y = d->mb.y * 16 + by * 4 + (vy >> 2), o;
    const uint8_t *sy, *su, *sv;
    uint8_t *cu, *cv;

    /* the 6-tap's rows and columns, whatever the phase, are all inside */
    if ((unsigned)(x - 2) > (unsigned)(d->mb_w * 16 - 5 - w) ||
        (unsigned)(y - 2) > (unsigned)(d->mb_h * 16 - 5 - h))
    {
        inter_pred_edge(d, ref, bx, by, bw, bh, mv);
        return;
    }
    if (ref == d->rg_ref && y - 3 >= d->rg_lo)
    {
        /* in the ring; the rows after its last are there twice, and more of
         * them than are read here */
        y += d->rg_rpos;
        if (y - 2 >= d->rg_rows)
            y -= d->rg_rows;
        sy = d->rg_y;
        su = d->rg_u;
        sv = d->rg_v;
    }
    else
    {
        if (ref == d->rg_ref && d->co_frame)
            h264_ring_wait(d, y + h + 4);
        sy = ref->y;
        su = ref->u;
        sv = ref->v;
    }
    o = (y >> 1) * (LS >> 1) + (x >> 1);
    sy += y * LS + x;
    su += o;
    sv += o;
    o = by * LS;                        /* 4 luma rows, 2 of chroma */
    cu = d->row_u + o + (px >> 1);
    cv = d->row_v + o + (px >> 1);
    h264_mc_luma(d->row_y + 4 * o + px, LS, sy, LS, w, h, vx & 3, vy & 3);
    w >>= 1;
    h >>= 1;
    LS >>= 1;
    vx &= 7;
    vy &= 7;
    h264_mc_chroma2(cu, cv, LS, su, sv, LS, w, h, vx, vy);
}
