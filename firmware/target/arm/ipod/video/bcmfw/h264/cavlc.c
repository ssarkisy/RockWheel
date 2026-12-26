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
 * H.264 decoder: the residual of a macroblock (7.3.5.3) with CAVLC
 * (7.3.5.3.2, 9.2), table driven, dequantised straight into the blocks.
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

#include <stddef.h>

void h264_dequant_tables(struct h264_mb *m)
{
    int qp, k, i;

    for (qp = 0; qp < 52; qp++)
        for (k = 0; k < 2; k++)
        {
            for (i = 0; i < 16; i++)
                m->dq[qp][k][i] = h264_dequant4[h264_qp_mod6[qp]][i] << h264_qp_div6[qp];
            if (k)
                m->dq[qp][k][0] = 1;
        }
}

int h264_luma_dc(struct h264_mb *m)
{
    int mask = h264_luma_dc_dequant(m->coef[0], m->dc, m->qp);

    memset(m->dc, 0, sizeof(m->dc));
    return mask;
}

#if H264_VC2_CAVLC
/* gen_cavlc.py's offsets */
#define AT(field, at) \
    typedef char at_##at[offsetof(struct h264_mb, field) == at ? 1 : -1] \
        __attribute__((unused))
AT(cbp, 20); AT(qp, 24); AT(qpc, 28); AT(nz, 44); AT(nzc, 88); AT(coef, 448);
AT(dc, 1216); AT(coded, 1248); AT(dconly, 1252); AT(dq, 1280);
#undef AT
#endif

#if !H264_VC2_CAVLC || H264_CAVLC_REF
#if H264_VC2_CAVLC
#define h264_residual h264_residual_c
int h264_residual_c(struct h264_bits *bp, struct h264_mb *m, int i16);
#endif

/* total_zeros' rows (h264_tzd_row): luma, chroma DC */
#define TZ_LUMA    h264_tzd_row
#define TZ_CDC     (h264_tzd_row + 15)
static const struct h264_vlc *const ct_tab[9] = {
    &h264_vlc_coeff_token_cdc,                       /* nC = -1 */
    &h264_vlc_coeff_token0, &h264_vlc_coeff_token0,
    &h264_vlc_coeff_token1, &h264_vlc_coeff_token1,
    &h264_vlc_coeff_token2, &h264_vlc_coeff_token2,
    &h264_vlc_coeff_token2, &h264_vlc_coeff_token2
};

/* The chroma DC's scan */
static const uint8_t scan_chroma_dc[4] = { 0, 1, 2, 3 };

/* The reader's hot state, cache c and count n, lives in the caller's
 * locals (registers); pos, buf and size stay in *bp and are touched only
 * by a refill.  Same rules as bs_fill in h264_int.h.  FILL(k) makes sure
 * of k <= 25 bits: the fewer a symbol can need, the less often a refill
 * runs, and the more whole bytes each one takes.  A level needs 22: a
 * prefix of up to 15 zeros is seen whole, and its suffix is at most 6
 * bits (prefix 15 refills for its 12-bit suffix). */
#define FILL(k) \
    do { \
        if (n < (k)) \
        { \
            uint32_t pos_ = bp->pos, w_; \
            int k_ = (32 - n) >> 3; \
            if (pos_ + 4 <= bp->size) \
            { \
                const uint8_t *p_ = bp->buf + pos_; \
                w_ = (uint32_t)p_[0] << 24 | (uint32_t)p_[1] << 16 | \
                     (uint32_t)p_[2] << 8 | p_[3]; \
            } \
            else \
                w_ = bs_word_tail(bp->buf, pos_, bp->size); \
            c |= w_ >> n; \
            bp->pos = pos_ + k_; \
            n += 8 * k_; \
        } \
    } while (0)
#define SKIP(k) do { c <<= (k); n -= (k); } while (0)

/* one code of table t from c (at least 16 valid bits): length << 8 |
 * value, see h264_vlc */
static inline uint32_t vlc(uint32_t c, const struct h264_vlc *t)
{
    int lz = __builtin_clz(c | 1);
    uint32_t r;
    if (lz > t->lzmax)
        lz = t->lzmax;
    r = t->row[lz];
    return t->e[(r >> 5) + (c >> (r & 31))];
}

/* nC from the sum of the left and upper blocks' TotalCoeff (9.2.1), NZ_NA for
 * one that isn't available */
static inline int pred_nc(int sum)
{
    return sum < NZ_NA ? (sum + 1) >> 1 : sum < 2 * NZ_NA ? sum - NZ_NA : 0;
}

/* One residual block (9.2) of up to max coefficients, for nC = nc (-1:
 * chroma DC).  The level at scan position p goes to coef[scan[p]]; the other
 * coefficients are left alone (zero).
 * tzr: total_zeros' rows for this kind of block (TZ_LUMA, TZ_CDC).  Returns TotalCoeff, or -1 on an error; a block of
 * one coefficient is DC only when coef[0] is set (a level is never 0).
 * Out of line: its own registers hold the reader's cache and count (see
 * FILL; they go back to *bp at the end), so neither it nor the caller's
 * loops spill (inlined five times, they did, and cost 5 KB). */
static H264_NOINLINE
int block(struct h264_bits *bp, int nc, int max,
          int16_t *coef, const uint8_t *scan, const uint32_t *tzr)
{
    int level[16];
    int tc, t1, v, i, sl, zeros, p, code, len, thr;
    uint32_t w, c = bp->cache;
    int n = bp->n;

    /* coeff_token (9.2.1); the trailing ones' signs come from the same
     * fill (at most 16 + 3 bits) */
    FILL(19);                    /* coeff_token and the signs */
    if (nc < 8)
    {
        uint32_t e = vlc(c, ct_tab[nc + 1]);
        SKIP(e >> 8);
        v = e & 0xff;
    }
    else
    {
        v = c >> 26;             /* 6-bit fixed length: xxxx = tc-1, yy = t1 */
        SKIP(6);
        v = v == 3 ? 0 : ((v >> 2) + 1) << 2 | (v & 3);
        if ((v & 3) > v >> 2)
            return -1;
    }
    tc = v >> 2;                 /* unused words: 63 */
    t1 = v & 3;
    if (tc == 0)
    {
        bp->cache = c;
        bp->n = n;
        return 0;
    }
    if (tc > max)
        return -1;

    /* levels (9.2.2): trailing ones, -1 for a set bit */
    for (i = 0; i < t1; i++)
    {
        level[i] = (int32_t)c >> 31 | 1;
        c <<= 1;
    }
    n -= t1;
    if (i < tc)
    {
        /* the first other level: suffixLength 0 or 1, and + 2 when there
         * are fewer than three trailing ones */
        int lz;
        sl = tc > 10 && t1 < 3;
        /* refill only when the code may not be whole in the cache: a
         * leading 1 among the n valid bits and lz + 7 >= its length (the
         * bits below n are zeros or the stream's own, so a refill leaves
         * the leading zeros as they are when lz < n) */
        w = c;
        lz = __builtin_clz(w | 1);
        if (n < lz + 7)
        {
            FILL(22);
            w = c;
            lz = __builtin_clz(w | 1);
        }
        if (lz < 14 || (lz == 14 && sl))
        {
            /* the top lz + 1 + sl bits are 1 << sl | level_suffix */
            len = lz + 1 + sl;
            code = (lz << sl) + (int)(w >> (32 - len)) - (1 << sl);
        }
        else if (lz == 14)       /* suffixLength 0: a 4-bit suffix */
        {
            len = 19;
            code = 14 + (int)((w >> 13) & 15);
        }
        else if (lz == 15)       /* level_prefix 15: a 12-bit suffix */
        {
            SKIP(16);
            FILL(12);
            len = 12;
            code = (15 << sl) + (int)(c >> 20) + (sl ? 0 : 15);
        }
        else                     /* level_prefix > 15: not Baseline */
            return -1;
        SKIP(len);
        if (t1 < 3)
            code += 2;
        v = (code + 2) >> 1;
        level[i] = (code & 1) ? -v : v;
        /* suffixLength goes up once |level| > 3 << (suffixLength - 1),
         * i.e. levelCode >= 3 << suffixLength (9.2.2.1), up to 6 */
        if (!sl)
            sl = 1;
        thr = 3 << sl;
        if (code >= thr)
        {
            sl++;
            thr <<= 1;
        }
        for (i++; i < tc; i++)
        {
            int m;               /* the leading 1: bit m, lz = 31 - m */
            w = c;
            m = 31 - __builtin_clz(w | 1);
            if (n < 38 - m)      /* lz + 7: see the first level */
            {
                FILL(22);
                w = c;
                m = 31 - __builtin_clz(w | 1);
            }
            if (m > 16)
            {
                /* w >> (m - sl) = 1 << sl | level_suffix; prefix lz */
                len = 32 - m + sl;
                code = (int)((uint32_t)(30 - m) << sl) + (int)(w >> (m - sl));
            }
            else if (m == 16)
            {
                SKIP(16);
                FILL(12);
                len = 12;
                code = (15 << sl) + (int)(c >> 20);
            }
            else
                return -1;
            SKIP(len);
            v = (code + 2) >> 1;
            level[i] = (code & 1) ? -v : v;
            if (code >= thr)
            {
                sl++;
                thr = sl < 6 ? thr << 1 : 0x7fffffff;
            }
        }
    }

    /* total_zeros and run_before (9.2.3); level[0] is the highest
     * frequency coefficient */
    if (tc < max)
    {
        uint32_t e, r = tzr[tc - 1];
        FILL(9);
        e = h264_tzd[(r >> 5) + (c >> (r & 31))];
        SKIP(e >> 8);
        zeros = e & 0xff;
        if (zeros > max - tc)
            return -1;
    }
    else
        zeros = 0;
    p = tc + zeros - 1;
    for (i = 0; zeros > 0 && i < tc - 1; i++)
    {
        int run;
        coef[scan[p]] = level[i];
        FILL(11);
        w = c;
        if (zeros <= 6)
        {
            int e = h264_rb3[zeros - 1][w >> 29];
            run = e & 15;
            len = e >> 4;
        }
        else if (w >= 0x20000000u)
        {
            run = 7 - (int)(w >> 29);
            len = 3;
        }
        else
        {
            int lz = __builtin_clz(w | 1);
            run = lz + 4;        /* 0001 = 7 ... 00000000001 = 14 */
            len = lz + 1;
        }
        if (run > zeros)         /* also every word longer than 11 bits */
            return -1;
        SKIP(len);
        zeros -= run;
        p -= run + 1;
    }
    for (; i < tc; i++, p--)     /* the rest are consecutive */
    {
        coef[scan[p]] = level[i];
    }
    bp->cache = c;
    bp->n = n;
    return tc;
}

int h264_residual(struct h264_bits *bp, struct h264_mb *m, int i16)
{
    const uint8_t *scan = h264_zigzag4x4 + i16;     /* AC starts at 1 */
    int k, t, i, cbp = m->cbp;
    uint32_t coded = 0, dconly = 0;  /* m->coded, m->dconly, in registers */

    m->coded = 0;
    m->dconly = 0;
    if (!(cbp | i16))            /* nothing coded: every TotalCoeff is 0 */
    {
        for (k = 0; k < 4; k++)
            *(h264_w4 *)&m->nz[C(0, k)] = 0;
        for (k = 0; k < 2; k++)
        {
            int8_t *nz = m->nzc[k];
            nz[C(0, 0)] = nz[C(1, 0)] = nz[C(0, 1)] = nz[C(1, 1)] = 0;
        }
        return 0;
    }
    if (i16)
    {
        int mask;

        t = block(bp, pred_nc(m->nz[C(-1, 0)] + m->nz[C(0, -1)]), 16, m->dc,
                  h264_zigzag4x4, TZ_LUMA);
        if (t < 0)
            return -1;
        mask = t ? h264_luma_dc(m) : 0;
        coded = mask;
        dconly = mask;
    }
    for (k = 0; k < 4; k++)
    {
        /* an 8x8 at a time: its first 4x4's raster index and cache entry
         * (C(x, y) of raster r = 4y + x is r + 4y + 12) */
        int r0 = (k & 1) * 2 + (k & 2) * 4, b4;
        int8_t *nz0 = &m->nz[r0 + (r0 & ~3) + C(0, 0)];
        if (!(cbp & (1 << k)))
        {
            /* the whole 8x8 is empty */
            nz0[0] = nz0[1] = nz0[8] = nz0[9] = 0;
            continue;
        }
        for (b4 = 0; b4 < 4; b4++)
        {
            int r = r0 + (b4 & 1) + (b4 & 2) * 2;
            int8_t *nz = nz0 + (b4 & 1) + (b4 & 2) * 4;
            t = block(bp, pred_nc(nz[-1] + nz[-8]), 16 - i16, m->coef[r], scan,
                      TZ_LUMA);
            if (t < 0)
                return -1;
            nz[0] = t;
            if (!t)
                continue;
            coded |= 1u << r;
            if (i16)
                dconly &= ~(1u << r);
            else if (t == 1 && m->coef[r][0])    /* one coefficient, the DC */
            {
                dconly |= 1u << r;
                m->coef[r][0] *= m->dq[m->qp][0][0];
            }
        }
    }
    if (cbp >> 4)
    {
        /* chroma DC, Cb then Cr */
        for (k = 0; k < 2; k++)
        {
            int16_t dc[4] __attribute__((aligned(4))) = { 0, 0, 0, 0 };
            t = block(bp, -1, 4, dc, scan_chroma_dc, TZ_CDC);
            if (t < 0)
                return -1;
            if (t)
            {
                int mask = h264_chroma_dc_dequant(m->coef[16 + k * 4], dc,
                                                  m->qpc);
                coded |= (uint32_t)mask << (16 + k * 4);
                dconly |= (uint32_t)mask << (16 + k * 4);
            }
        }
    }
    if (cbp >> 4 == 2)
    {
        for (k = 0; k < 2; k++)
            for (i = 0; i < 4; i++)
            {
                int blk = 16 + k * 4 + i;
                int8_t *nz = &m->nzc[k][C(i & 1, i >> 1)];

                t = block(bp, pred_nc(nz[-1] + nz[-8]), 15, m->coef[blk],
                          h264_zigzag4x4 + 1, TZ_LUMA);
                if (t < 0)
                    return -1;
                nz[0] = t;
                if (!t)
                    continue;
                coded |= 1u << blk;
                dconly &= ~(1u << blk);
            }
    }
    else
        for (k = 0; k < 2; k++)
        {
            int8_t *nz = m->nzc[k];
            nz[C(0, 0)] = nz[C(1, 0)] = nz[C(0, 1)] = nz[C(1, 1)] = 0;
        }
    m->coded = coded;
    m->dconly = dconly;
    return bs_overrun(bp) ? -1 : 0;
}
#endif /* the C reader */
