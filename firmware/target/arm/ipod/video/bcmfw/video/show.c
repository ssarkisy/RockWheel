/***************************************************************************
 *              __________                   __    __________
 *   Open       \______   \_______    ____  |  | __\______   \  ____  ___  ___
 *   Source      |     ___/\_  __ \  /  _ \ |  |/ / |    |  _/ /  _ \ \  \/  /
 *   Player      |    |     |  | \/ (  <_> )|    <  |    |   \(  <_> ) >    <
 *   Firmware    |____|     |__|     \____/ |__|_ \ |______  / \____/ /__/\_ \
 *                                               \/        \/               \/
 *
 * Added to ProkBox5g's bcmfw (d8685854) for RockWheel's player (show.h).
 * The copies' DMA words are video.c's there.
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
#include "bcmfw.h"
#include "hw.h"
#include "hostproto.h"
#include "video.h"
#include "show.h"

void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);

#if BCMFW_VIDEO
#if BCMFW_AAC
#error "VIDEO_OUT is the packets' staging area in an AAC image"
#endif

#define TICK_US         1000    /* a tick at least so often: the heartbeat */
#define PUSH_POLL_US    100
#define SHOW_SOON_US    50000   /* a strip can wait for a picture so long */

/* ---- channel 7 --------------------------------------------------------- */

/* Apple's dma_memcpy words, proven on silicon up to 16 KB a block (PW8) */
#define DMA7            (0x10000800 + 7 * 0x80)
#define DMA7_BLOCK      16384
#define DMA7_DONE       0x4000
#define DMA7_LIMIT_US   20000   /* a block takes 0.11 ms */

static struct
{
    uint32_t cb[8] __attribute__((aligned(32)));
    enum { DMA_FREE, DMA_COPY, DMA_RING, DMA_SHOW } whose;
    uint32_t from;
} dma;

/* A block that never ends is copied by the core */
static int dma_busy(void)
{
    if (dma.whose == DMA_FREE)
        return 0;
    if (!(REG(DMA7 + 0x04) & DMA7_DONE))
    {
        if (REG(TIMER_CLO) - dma.from < DMA7_LIMIT_US)
            return 1;
        REG(DMA7) = 0;
        memcpy((void *)dma.cb[2], (const void *)dma.cb[1], 32 * dma.cb[3]);
    }
    dma.whose = DMA_FREE;
    return 0;
}

static void dma_start(int whose, void *dst, const void *src, size_t n)
{
    while (dma_busy())
        ;
    dma.cb[0] = 0;
    dma.cb[1] = (uint32_t)src;
    dma.cb[2] = (uint32_t)dst;
    dma.cb[3] = n / 32;
    dma.cb[4] = 0x01025151;
    dma.cb[5] = dma.cb[6] = dma.cb[7] = 0;
    dma.whose = whose;
    dma.from = REG(TIMER_CLO);
    REG(DMA7) = 0x0000E802;
    REG(DMA7 + 0x04) = 0xFFFFFFFF;
    REG(DMA7 + 0x58) = (uint32_t)dma.cb;
}

void show_copy(void *dst, const void *src, size_t n)
{
    const uint8_t *s = src;
    uint8_t *d = dst;

    while (n)
    {
        size_t k = n > DMA7_BLOCK ? DMA7_BLOCK : n;

        dma_start(DMA_COPY, d, s, k);
        s += k;
        d += k;
        n -= k;
    }
    while (dma_busy())
        ;
}

int show_ring_start(void *dst, const void *src, size_t n)
{
    if (dma_busy())
        return 0;
    dma_start(DMA_RING, dst, src, n);
    return 1;
}

int show_ring_busy(void)
{
    return dma.whose == DMA_RING && dma_busy();
}

/* ---- the clock --------------------------------------------------------- */

static int clocked;             /* the session has one: HP_OPEN_CLOCK */

/* The words of the clock that runs, or 0; its number half written: none */
static uint32_t runs(void)
{
    uint32_t w = MB(HP_SHOW_CLOCK);

    return clocked && HP_VALID(w) && (w & 0xFFFF) ? HP_SHOW_TIMES(w) : 0;
}

int32_t show_ahead(uint32_t pts)
{
    uint32_t t = runs();

    return t ? (int32_t)(MB(t + 4) + (pts - MB(t)) - REG(TIMER_CLO))
             : SHOW_NO_CLOCK;
}


/* ---- the pictures ------------------------------------------------------ */

static struct
{
    uint32_t pts_lo, pts_hi, bytes;
    int at_once;
} pics[VIDEO_SHOW_SLOTS];

/* Free-running counts: [rd, wr) are ready, and rd - 1 is on the panel */
static uint32_t rd, wr;
static int shown;               /* one of this session is on the panel */
static uint32_t fb, fb_bytes;   /* the picture in VIDEO_FB, as far as sent */
static int fb_any;
uint32_t show_at;

static uint8_t *slot(uint32_t n)
{
    n %= VIDEO_SHOW_SLOTS;
    return (uint8_t *)VIDEO_SDRAM
           + (n < VIDEO_SHOW_SLOTS_1 ? VIDEO_SHOW_OFF_1 + n * VIDEO_SHOW_SIZE
              : VIDEO_SHOW_OFF_2 + (n - VIDEO_SHOW_SLOTS_1) * VIDEO_SHOW_SIZE);
}

void show_open(int by_clock)
{
    clocked = by_clock != 0;
    rd = wr = 0;
    shown = fb_any = 0;
    show_at = REG(TIMER_CLO);
}

void show_close(void)
{
    while (dma_busy())
        ;
    rd = wr = 0;
    shown = fb_any = 0;
}

void show_drop(void)
{
    wr = rd;
    fb_any = 0;
}

int show_room(void)
{
    return wr - rd + (shown != 0) < VIDEO_SHOW_SLOTS;
}

uint16_t *show_piece(uint32_t row)
{
    return (uint16_t *)(VIDEO_OUT + (row / SHOW_PIECE_ROWS & 1) * SHOW_PIECE);
}

void show_piece_done(uint32_t row)
{
    dma_start(DMA_COPY, slot(wr) + row * VIDEO_FB_PITCH, show_piece(row),
              SHOW_PIECE);
    SHOW_TICK();
}

void show_add(uint32_t pts_lo, uint32_t pts_hi, uint32_t rows, int at_once)
{
    uint32_t k = wr % VIDEO_SHOW_SLOTS;

    pics[k].pts_lo = pts_lo;
    pics[k].pts_hi = pts_hi;
    pics[k].bytes = rows * VIDEO_FB_PITCH;
    pics[k].at_once = at_once;
    wr++;
    show_at = REG(TIMER_CLO);
}

uint32_t show_held(void)
{
    return wr - rd;
}

int show_next_due(void)
{
    return rd != wr && runs() != 0
           && show_ahead(pics[rd % VIDEO_SHOW_SLOTS].pts_lo) < SHOW_SOON_US;
}

int show_last(void)
{
    if (!shown)
        return 0;
    lcd_blit_wait();
    fb = rd - 1;
    fb_any = 1;
    fb_bytes = pics[fb % VIDEO_SHOW_SLOTS].bytes;
    show_copy((void *)VIDEO_FB, slot(fb), fb_bytes);
    return 1;
}

int show_hurry(uint32_t pts)
{
    uint32_t t = runs();

    return t && show_ahead(pts) < (int32_t)MB(t + 8);
}

/* The next picture into VIDEO_FB once the panel has the last one, a block a
 * tick, long before its time.  1 once it is there */
static int fetch(void)
{
    uint32_t bytes = pics[rd % VIDEO_SHOW_SLOTS].bytes, k;

    if (!fb_any || fb != rd)
    {
        if (lcd_blit_busy())
        {
            show_at = REG(TIMER_CLO) + PUSH_POLL_US;
            return 0;
        }
        fb = rd;
        fb_any = 1;
        fb_bytes = 0;
    }
    if (fb_bytes == bytes && dma.whose != DMA_SHOW)
        return 1;
    show_at = REG(TIMER_CLO);           /* again as soon as can be */
    if (dma_busy())
        return 0;
    if (fb_bytes == bytes)
        return 1;
    k = bytes - fb_bytes < DMA7_BLOCK ? bytes - fb_bytes : DMA7_BLOCK;
    dma_start(DMA_SHOW, (uint8_t *)VIDEO_FB + fb_bytes, slot(rd) + fb_bytes, k);
    fb_bytes += k;
    return 0;
}

void show_tick(void)
{
    uint32_t k = rd % VIDEO_SHOW_SLOTS;

    hp_heartbeat();
    show_at = REG(TIMER_CLO) + TICK_US;
    if (rd == wr || !fetch())
        return;
    if (clocked && !pics[k].at_once)
    {
        int32_t left = show_ahead(pics[k].pts_lo);

        if (left > 0)
        {
            show_at = REG(TIMER_CLO) + (left < TICK_US ? left : TICK_US);
            return;
        }
    }
    video_push(pics[k].pts_lo, pics[k].pts_hi);
    rd++;
    shown = 1;
    show_at = REG(TIMER_CLO);
}

#endif /* BCMFW_VIDEO */
