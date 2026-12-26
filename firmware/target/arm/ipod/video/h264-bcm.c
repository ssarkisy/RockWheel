/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 prokopto-dev (what is dropped and when, from ProkBox5g's
 * apps/video/vplay.c, d8685854, by way of PodBox's, a12e86586c)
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
/* The iPod Video's H.264 decoder: the BCM2722, running a program of its own
 * (bcmfw/README.md) while a video is open, in place of the vmcs. A sample goes
 * into the program's FIFO as it comes and is ordered decoded once the program
 * can read it there and takes it; the program keeps up to 8 finished pictures
 * and shows each at its time by the clock kept in it from here. */

#include "config.h"
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "backlight.h"
#include "file.h"
#include "crc32.h"
#include "rbpaths.h"
#include "hw_video_decoder.h"
#include "bcm-video.h"
#include "bcmvp.h"
#include "bcmfw/hostproto.h"

#include <stdio.h>
#include <string.h>

/* bcmfw/bcmvideo.bin as the build has it: any other file isn't run */
#define PROGRAM_FILE    ROCKBOX_DIR "/bcmvideo.bin"
#define PROGRAM_SIZE    112316
#define PROGRAM_CRC     0x000efa7e

#define PIECE           2048        /* bytes a write into the FIFO */
/* A picture's decoding while it isn't known: 320x240, and larger */
#define PACE_SMALL_US   12000
#define PACE_LARGE_US   36000
/* The clock this far past the first picture not shown: the program hung */
#define STILL_US        3000000
/* Of these many ready the clock may run */
#define READY           3
/* A picture that isn't begun this long before its time goes without the loop
   filter: decoded a quarter faster, hardly to be told from the exact one, but
   the difference stays until the next key. As long as the slowest key picture
   takes, of the 270 to 330 ms the program can be ahead. */
#define HURRY_US        120000
/* Orders the program holds undecoded, of the 16 it takes: none of them can be
   dropped any more, and with the pictures ready they last it half a second */
#define ORDERS          12
/* The BCM can read its SDRAM without what the port has just written there: a
   packet ordered right after it has been decoded as what lay there before
   (ProkBox5g's docs/bcm2722-reference/quirks.md, 47). So a packet waits so
   many ticks in the FIFO, and for so much written behind it, or so long. */
#define LAND_TICKS      2
#define LAND_BYTES      32768
#define LAND_LONG_TICKS (HZ/2)
/* The SDRAM is left alone so long after the program's start brought it up */
#define SETTLE_TICKS    (HZ/10)
/* Decoding this far behind, the samples up to the next key are dropped: the
   filter is left out long before, and what that doesn't mend isn't a stall it
   can ride out. A key more than DROP_SHORT_US away would leave a picture
   standing that long, so the drop waits until the pictures are later still. */
#define DROP_LATE_US    250000
#define DROP_SHORT_US   1000000
#define DROP_FAR_US     500000
/* The same until the pictures were on time once: begun again while the clock
   runs, they are behind by the wait in the FIFO (SETTLE_TICKS, LAND_LONG_TICKS),
   and make that up by themselves */
#define DROP_BEHIND_US  1000000
/* As many samples in a row that give no picture at all are damage */
#define DAMAGED         3
/* The player's clock moves in steps of 6 ms, and what a tick sees of it is
   averaged over this many; this far from what the program has it is told
   again, and past the last at once */
#define CLOCK_TICKS     32
#define CLOCK_OFF_US    2000
#define CLOCK_JUMP_US   60000
#define CLOCK_DRIFT_US  5           /* between two answers: 100 ppm */
/* STATUS asked every tick until the first pictures are up, then so often */
#define ASK_TICKS       (HZ/20)
#define LIGHT_TICKS     (2*HZ)      /* the light's wait for a picture */
#define PARAMS_MAX      528         /* the avcC's parameter sets */
#define SETS_ONLY       0x80000000u /* a packet of them, with no sample */

/* STATUS's words */
#define ST_DECODED      6
#define ST_SHOWN        7
#define ST_ERRORS       8
#define ST_CONCEALED    9
#define ST_SHOWN_PTS    11          /* low, then high */
#define ST_WORK_US      13
#define ST_CLOCK        16          /* its microseconds now */
#define ST_READY        18          /* pictures before their time */
#define ST_AHEAD        19          /* the last one ready had so long */
#define ST_WORDS        20
#define NO_CLOCK        0x7fffffff  /* ST_AHEAD's, no clock running */

/* Where the program has the strip's pixels, by the screen's rows: those above
   this one hold pictures */
#define OVERLAY_TOP     205
#define PROGRAM_FRAME   0xE0000
/* The program's own record of a session (bcmfw/video/video.h, VIDEO_GUARD):
   sums of the first pictures after its start, the first error, and the units
   it found */
#define PROGRAM_RECORD(k) (0xDF000 + 4 * (k))
#define RC_SUMS         40
#define RC_ERROR        48
#define RC_SETS         56          /* SPS in the low byte, PPS in the next */
#define RC_FIRST        59          /* the first packet's units << 16 */

struct hw_video_decoder
{
    int width, height;
    struct bvp bvp;
    unsigned run;           /* the program's start this session belongs to */
    bool lost;              /* it is to be started again */
    long dark_until;

    uint8_t params[PARAMS_MAX];     /* SPS and PPS, each after a start code */
    uint32_t params_len;
    uint8_t stage[PIECE + 4] __attribute__((aligned(4)));
    uint32_t staged;

    /* the samples in the FIFO and not ordered yet: [posted, pushed) */
    struct
    {
        int64_t time_us;
        long at;            /* the tick it was written, */
        uint32_t end;       /* and the bytes written by then */
        unsigned flags;
    } samples[BVP_MAX_PKTS];
    unsigned posted, pushed;
    uint32_t written;
    long settled;           /* none is written before this tick */
    bool first;             /* the first picture to show isn't ordered yet */
    bool last_posted;       /* the stream's last one is */
    int64_t posted_us;      /* the last one's time */
    bool dropping;          /* up to the next key */
    int64_t drop_us;        /* what is known of pictures up to this time is
                               from before the last drop */

    /* the times of the pictures ordered and not known to be shown */
    int64_t due[32];
    unsigned due_rd, due_wr;

    int status_tag, overlay_tag;
    long next_ask;
    bool shown;             /* a picture of this session is on the screen */
    int64_t shown_us;       /* its time */
    uint32_t shown_n;
    uint32_t ordered_us;    /* our clock at the session's first order, and */
    uint32_t first_us;      /* so long from it to its first picture shown */
    uint32_t decoded, errors, concealed, ready;
    bool ahead_known;
    bool on_time;           /* one was, since the session's start */
    int32_t ahead_us;       /* the last picture was ready so long before its
                               time; below 0: after it */
    uint32_t work_us;       /* a picture's decoding, averaged */

    int64_t clock_us;       /* the player's clock, */
    uint32_t clock_at;      /* and ours then */
    bool stands;
    /* our clock less the program's: between the two, as it was asked and as
       the answer was taken, and what is made of them */
    uint32_t asked_us;
    uint32_t off_least, off_most, off;
    bool off_known;
    /* the clock in the program: the number of the last one told, the player's
       less the program's microseconds as averaged so far, and as told */
    uint32_t clock_n;
    uint32_t apart, told;
    int averaged;           /* ticks; 0: from anew */
    bool is_told;

    uint32_t program[PROGRAM_SIZE / 4];
};

static uint32_t now_us(void)
{
    return USEC_TIMER;
}

static void port_yield(void)
{
    yield();
}

static const struct bvp_port port =
{
    .rd = bcm_video_read,
    .wr = bcm_video_write,
    .wr_block = bcm_video_write_block,
    .now_us = now_us,
    .yield = port_yield,
};

/* The framebuffer black, for the first frame of the program and of the vmcs
   after it */
static void blank(void)
{
    const unsigned background = lcd_get_background();

    lcd_set_background(LCD_BLACK);
    lcd_clear_display();
    lcd_set_background(background);
}

/** The clock **/

/* The pictures stand from here on, even with one being decoded */
static void stop_clock(struct hw_video_decoder *d)
{
    d->averaged = 0;
    d->is_told = false;
    bcm_video_write(HP_SHOW_CLOCK, HP_ENC(0));
}

/* The program's clock kept with the player's */
static void keep_clock(struct hw_video_decoder *d)
{
    if (d->stands || !d->off_known)
        return;
    const uint32_t apart = (uint32_t)d->clock_us - (d->clock_at - d->off);
    const int32_t by = (int32_t)(apart - d->apart);
    if (d->averaged == 0 || by > CLOCK_JUMP_US || by < -CLOCK_JUMP_US)
    {
        d->apart = apart;
        d->averaged = 1;
        d->is_told = false;
    }
    else
    {
        d->averaged = MIN(d->averaged + 1, CLOCK_TICKS);
        d->apart += by / d->averaged;
    }
    const int32_t off = (int32_t)(d->apart - d->told);
    if (d->is_told && off < CLOCK_OFF_US && off > -CLOCK_OFF_US)
        return;
    const uint32_t n = d->clock_n % 0xfffe + 1; /* never 0; odd, even by turns */
    const uint32_t times[3] = { (uint32_t)d->clock_us,
                                (uint32_t)d->clock_us - d->apart, HURRY_US };
    if (bcm_video_write_block(HP_SHOW_TIMES(n), (const uint16_t *)times, 6) == 0
        && bcm_video_write(HP_SHOW_CLOCK, HP_ENC(n)) == 0)
    {
        d->clock_n = n;
        d->told = d->apart;
        d->is_told = true;
    }
}

/* The answer's clock was read somewhere between the question and now: the
   narrowest of all answers, a little wider each time for the two crystals */
static void set_clocks_apart(struct hw_video_decoder *d, uint32_t chip_us)
{
    const uint32_t least = d->asked_us - chip_us;
    const uint32_t most = USEC_TIMER - chip_us;

    d->off_least -= CLOCK_DRIFT_US;
    d->off_most += CLOCK_DRIFT_US;
    if (!d->off_known || (int32_t)(least - d->off_least) > 0)
        d->off_least = least;
    if (!d->off_known || (int32_t)(most - d->off_most) < 0)
        d->off_most = most;
    if ((int32_t)(d->off_most - d->off_least) < 0)
    {
        d->off_least = least;
        d->off_most = most;
    }
    d->off = d->off_least + (d->off_most - d->off_least) / 2;
    d->off_known = true;
}

/** The program's start and its session **/

static bool load_program(uint32_t *buf)
{
    const int fd = open(PROGRAM_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool whole = ffilesize(fd) == PROGRAM_SIZE
                       && read(fd, buf, PROGRAM_SIZE) == PROGRAM_SIZE;
    close(fd);
    return whole && crc_32(buf, PROGRAM_SIZE, 0xffffffff) == PROGRAM_CRC;
}

static bool take_params(struct hw_video_decoder *d, const uint8_t *c,
                        uint32_t n)
{
    uint32_t pos = 5;

    d->params_len = 0;
    for (int kind = 0; kind < 2; kind++)
    {
        if (pos >= n)
            return false;
        uint32_t sets = c[pos++] & (kind ? 0xff : 0x1f);
        while (sets-- > 0)
        {
            if (pos + 2 > n)
                return false;
            const uint32_t len = c[pos] << 8 | c[pos + 1];
            pos += 2;
            if (pos + len > n || d->params_len + 4 + len > PARAMS_MAX)
                return false;
            memcpy(d->params + d->params_len, "\0\0\0\1", 4);
            memcpy(d->params + d->params_len + 4, c + pos, len);
            d->params_len += 4 + len;
            pos += len;
        }
    }
    return d->params_len > 0;
}

static bool open_session(struct hw_video_decoder *d)
{
    /* for 640x480 at its rate: pictures above 320x240 decoded in the BCM's
       SRAM, and each sample copied there first */
    const uint32_t mode = HP_MODE_FIT | HP_OPEN_OWN_DISPLAY
                          | HP_OPEN_FAST_CLOCK | HP_OPEN_SRAM_WORK
                          | HP_OPEN_STAGE | HP_OPEN_CLOCK;

    int rc = bvp_open(&d->bvp, d->width, d->height, mode);
    /* its SDRAM didn't come up at 150 MHz: at 27 */
    if (rc == HP_E_NOMEM)
        rc = bvp_open(&d->bvp, d->width, d->height,
                      mode & ~HP_OPEN_FAST_CLOCK);

    d->posted = d->pushed = 0;
    d->first = true;
    d->last_posted = d->dropping = false;
    d->drop_us = INT64_MIN;
    d->due_rd = d->due_wr = 0;
    d->status_tag = d->overlay_tag = 0;
    d->next_ask = current_tick;
    d->shown = d->ahead_known = d->on_time = false;
    d->first_us = 0;
    d->shown_n = d->decoded = d->errors = d->concealed = d->ready = 0;
    d->bvp.last_error = 0;
    d->off_known = false;
    d->averaged = 0;
    d->lost = rc != HP_OK;
    return !d->lost;
}

/* The program just started: its protocol, and a session */
static bool begin(struct hw_video_decoder *d)
{
    d->run = bcm_video_running();
    d->lost = true;
    d->dark_until = current_tick + LIGHT_TICKS;
    stop_clock(d);
    if (!d->run || bvp_attach(&d->bvp, &port) || bvp_hello(&d->bvp) != HP_OK
        || !(d->bvp.caps & HP_CAP_H264_BP) || !(d->bvp.caps & HP_CAP_CLOCK)
        || !open_session(d))
        return false;
    d->settled = current_tick + SETTLE_TICKS;
    return true;
}

static size_t bcm_buf_size(int max_w, int max_h)
{
    (void)max_w; (void)max_h;
    return sizeof(struct hw_video_decoder);
}

static struct hw_video_decoder *bcm_open(void *buf, size_t size,
                                         int max_w, int max_h)
{
    struct hw_video_decoder *d = buf;

    if (size < sizeof(*d) || ((uintptr_t)buf & (_Alignof(*d) - 1)))
        return NULL;
    memset(d, 0, offsetof(struct hw_video_decoder, program));
    d->width = max_w;
    d->height = max_h;
    d->stands = true;
    return load_program(d->program) ? d : NULL;
}

static int bcm_configure(struct hw_video_decoder *d, const uint8_t *avcc,
                         int avcc_len)
{
    if (avcc_len < 0 || !take_params(d, avcc, avcc_len))
        return -1;
    blank();
    if (!bcm_video_start(d->program, PROGRAM_SIZE))
        return -2;
    return begin(d) ? 0 : -3;
}

/* The BCM is off with the LCD; not so while the light's thread wakes it */
static bool asleep(void)
{
    return !lcd_active() && !backlight_is_lit();
}

static int bcm_restart(struct hw_video_decoder *d)
{
    if (asleep())
        return 1;
    if (!d->lost && bcm_video_running() == d->run)
    {
        stop_clock(d);
        bvp_close(&d->bvp, 0);
        if (open_session(d))
            return 0;
    }
    blank();
    if (bcm_video_restart(d->run) && begin(d))
        return 0;
    d->run = bcm_video_running();
    d->lost = true;
    return -1;
}

static void bcm_close(struct hw_video_decoder *d)
{
    if (bcm_video_running() == d->run && d->bvp.session)
    {
        stop_clock(d);
        bvp_close(&d->bvp, 0);
    }
    blank();
    bcm_video_give_back();
}

/** The samples **/

/* The staged bytes into the FIFO, whole words but for a sample's last */
static bool flush_stage(struct hw_video_decoder *d, bool last)
{
    const uint32_t n = last ? d->staged : d->staged & ~3u;

    if (n && bvp_pkt_write(&d->bvp, d->stage, n))
        return false;
    memmove(d->stage, d->stage + n, d->staged - n);
    d->staged -= n;
    return true;
}

static bool put(struct hw_video_decoder *d, const uint8_t *p, uint32_t n)
{
    while (n)
    {
        const uint32_t k = MIN(n, PIECE + 4 - d->staged);

        memcpy(d->stage + d->staged, p, k);
        d->staged += k;
        p += k;
        n -= k;
        if (d->staged >= PIECE && !flush_stage(d, false))
            return false;
    }
    return true;
}

/* The unit at *pos, whose length is in len_size bytes, *pos past it. NULL at
   the sample's end or past it. */
static const uint8_t *next_unit(const uint8_t *sample, uint32_t sample_len,
                                int len_size, uint32_t *pos, uint32_t *len)
{
    const uint8_t *p = sample + *pos;

    *len = 0;
    if (*pos + len_size > sample_len)
        return NULL;
    for (int i = 0; i < len_size; i++)
        *len = *len << 8 | *p++;
    if (*len > sample_len - *pos - len_size)
        return NULL;
    *pos += len_size + *len;
    return p;
}

/* As the program takes it, a start code before each unit; 0: damaged */
static uint32_t length_with_codes(const uint8_t *sample, uint32_t sample_len,
                                  int len_size)
{
    uint32_t pos = 0, total = 0, len;

    while (next_unit(sample, sample_len, len_size, &pos, &len))
        total += 4 + len;
    return pos == sample_len ? total : 0;
}

/* A key close enough for a drop up to it, or a delay past waiting for one */
static bool drop_helps(const struct hw_video_decoder *d)
{
    const int32_t late_us = -d->ahead_us;

    if (!d->ahead_known || late_us <= DROP_LATE_US
        || d->shown_us <= d->drop_us || !d->shown)
        return false;
    if (late_us > (d->on_time ? DROP_FAR_US : DROP_BEHIND_US))
        return true;
    for (unsigned i = d->posted; i != d->pushed; i++)
        if (d->samples[i % ARRAYLEN(d->samples)].flags & HW_VIDEO_KEY)
            return d->samples[i % ARRAYLEN(d->samples)].time_us - d->posted_us
                   <= DROP_SHORT_US;
    return false;
}

/* The next packet to be ordered is there for the program to read */
static bool landed(const struct hw_video_decoder *d)
{
    const unsigned i = d->posted % ARRAYLEN(d->samples);
    const long age = current_tick - d->samples[i].at;

    return age >= LAND_TICKS && (age >= LAND_LONG_TICKS
                                 || d->written - d->samples[i].end >= LAND_BYTES);
}

static void send_orders(struct hw_video_decoder *d)
{
    while (d->posted != d->pushed && d->bvp.in_flight < ORDERS && !d->lost
           && landed(d))
    {
        const unsigned i = d->posted % ARRAYLEN(d->samples);
        const int64_t time_us = d->samples[i].time_us;
        const unsigned flags = d->samples[i].flags;
        uint32_t feed = 0;

        if (flags & HW_VIDEO_KEY)
        {
            d->dropping = false;
            feed |= HP_FEED_KEY;
        }
        if (flags & HW_VIDEO_LAST)
            feed |= HP_FEED_EOS;
        if (d->dropping)            /* passed over in the FIFO */
            feed |= HP_FEED_DROP;
        else if (flags & HW_VIDEO_HIDE)
            feed |= HP_FEED_HIDE;
        else if (!(flags & SETS_ONLY))
        {
            if (d->first)
                feed |= HP_FEED_NOW;
            d->first = false;
            if (d->due_wr - d->due_rd == ARRAYLEN(d->due))
                d->due_rd++;
            d->due[d->due_wr++ % ARRAYLEN(d->due)] = time_us;
        }
        if (d->posted == 0)
            d->ordered_us = USEC_TIMER;
        if (bvp_feed(&d->bvp, time_us, feed))
        {
            d->lost = true;
            return;
        }
        d->posted++;
        d->posted_us = time_us;
        d->last_posted = flags & HW_VIDEO_LAST;
    }
}

/* A packet of the sample's units, size bytes of them, and with sets the
   parameter sets before them: 0, or 1 for not now */
static int push(struct hw_video_decoder *d, bool sets, const uint8_t *sample,
                uint32_t sample_len, int len_size, uint32_t size,
                int64_t time_us, unsigned flags)
{
    const uint32_t bytes = size + (sets ? d->params_len : 0);
    uint32_t pos = 0, len;
    const uint8_t *unit;

    const int rc = bvp_pkt_begin(&d->bvp, bytes);
    if (rc)
    {
        d->lost = rc != BVP_AGAIN;
        return 1;
    }
    d->staged = 0;
    bool written = !sets || put(d, d->params, d->params_len);
    while (written && (unit = next_unit(sample, sample_len, len_size,
                                        &pos, &len)))
        written = put(d, (const uint8_t *)"\0\0\0\1", 4) && put(d, unit, len);
    if (!written || !flush_stage(d, true))
    {
        bvp_pkt_abort(&d->bvp);
        d->lost = true;
        return 1;
    }
    bvp_pkt_end(&d->bvp);
    d->written += bytes;
    const unsigned i = d->pushed++ % ARRAYLEN(d->samples);
    d->samples[i].time_us = time_us;
    d->samples[i].at = current_tick;
    d->samples[i].end = d->written;
    d->samples[i].flags = flags;
    return 0;
}

static int bcm_queue(struct hw_video_decoder *d, const uint8_t *sample,
                     int sample_len, int nalu_len_size, int64_t time_us,
                     unsigned flags)
{
    if (d->lost || bcm_video_running() != d->run || !d->bvp.session
        || TIME_BEFORE(current_tick, d->settled)
        || d->pushed - d->posted == ARRAYLEN(d->samples))
        return 1;
    const uint32_t size = sample_len < 0 || nalu_len_size < 1
        || nalu_len_size > 4 ? 0
        : length_with_codes(sample, sample_len, nalu_len_size);
    if (size == 0 || size + d->params_len > d->bvp.sess_fifo_size)
        return -1;
    /* the sets twice, first by themselves: without them the program decodes
       nothing up to the session's end */
    if (d->pushed == 0
        && push(d, true, NULL, 0, nalu_len_size, 0, time_us, SETS_ONLY))
        return 1;
    if (push(d, d->pushed == 1, sample, sample_len, nalu_len_size, size,
             time_us, flags))
        return 1;
    send_orders(d);
    return 0;
}

/** What becomes of them **/

static void take_status(struct hw_video_decoder *d, const uint32_t *r,
                        uint32_t n)
{
    if (n < ST_WORDS)
        return;
    d->ready = r[ST_READY];
    d->ahead_known = r[ST_AHEAD] != NO_CLOCK;
    d->ahead_us = (int32_t)r[ST_AHEAD];
    d->on_time = d->on_time || (d->ahead_known && d->ahead_us >= 0);
    d->decoded = r[ST_DECODED];
    d->errors = r[ST_ERRORS];
    d->concealed = r[ST_CONCEALED];
    set_clocks_apart(d, r[ST_CLOCK]);
    if (r[ST_SHOWN] == d->shown_n)
        return;

    if (!d->shown)
        d->first_us = USEC_TIMER - d->ordered_us;
    d->shown_n = r[ST_SHOWN];
    if (r[ST_WORK_US])
        d->work_us = d->work_us ? (7 * d->work_us + r[ST_WORK_US]) / 8
                                : r[ST_WORK_US];
    d->shown = true;
    d->shown_us = (int64_t)((uint64_t)r[ST_SHOWN_PTS + 1] << 32
                            | r[ST_SHOWN_PTS]);
    while (d->due_rd != d->due_wr
           && d->due[d->due_rd % ARRAYLEN(d->due)] <= d->shown_us)
        d->due_rd++;
}

static void ask_status(struct hw_video_decoder *d)
{
    const long now = current_tick;

    if (d->status_tag || TIME_BEFORE(now, d->next_ask))
        return;
    d->next_ask = now + (d->shown && !d->stands && d->averaged == CLOCK_TICKS
                         ? ASK_TICKS : 1);
    if (bvp_send(&d->bvp, HP_OP_STATUS, &d->bvp.session, 1, &d->status_tag)
        != 0)
        d->status_tag = 0;
    else
        d->asked_us = USEC_TIMER;
}

/* The program's answers and events, and what is asked next */
static bool take_answers(struct hw_video_decoder *d)
{
    uint32_t r[BVP_REPLY_WORDS], n;

    if (bvp_poll(&d->bvp) < 0 || bvp_refresh(&d->bvp))
        return false;
    if (d->status_tag)
    {
        const int rc = bvp_take(&d->bvp, d->status_tag, r, BVP_REPLY_WORDS, &n);
        if (rc != BVP_AGAIN)
        {
            d->status_tag = 0;
            if (rc == HP_OK)
                take_status(d, r, n);
        }
    }
    if (d->overlay_tag
        && bvp_take(&d->bvp, d->overlay_tag, r, BVP_REPLY_WORDS, &n)
           != BVP_AGAIN)
        d->overlay_tag = 0;
    if (!d->bvp.session || d->bvp.feed_refused)
        return false;
    ask_status(d);
    return true;
}

static enum hw_video_state bcm_tick(struct hw_video_decoder *d,
                                    int64_t clock_us, bool stands)
{
    if (asleep())
        return HW_VIDEO_OFF;
    if (bcm_video_running() != d->run)
        return HW_VIDEO_LOST;
    d->clock_us = clock_us;
    d->clock_at = USEC_TIMER;
    if (stands && !d->stands)
        stop_clock(d);
    d->stands = stands;
    if (d->lost || !take_answers(d) || !bvp_alive(&d->bvp)
        || (d->due_rd != d->due_wr && !stands
            && clock_us - d->due[d->due_rd % ARRAYLEN(d->due)] > STILL_US))
    {
        d->lost = true;
        return bcm_video_running() != d->run ? HW_VIDEO_LOST : HW_VIDEO_FAILED;
    }
    if (bcm_video_light_held()
        && (d->shown || !TIME_BEFORE(current_tick, d->dark_until)))
        bcm_video_light();
    keep_clock(d);
    if (!d->dropping && drop_helps(d))
    {
        d->dropping = true;
        d->drop_us = d->posted_us;
    }
    send_orders(d);

    if (d->bvp.eos)
        return HW_VIDEO_OVER;
    if (d->decoded == 0 && (d->errors >= DAMAGED
                            || d->bvp.last_error == HP_E_UNSUPPORTED
                            || d->bvp.last_error == HP_E_NOMEM))
        return HW_VIDEO_DAMAGED;
    if (!d->shown)
        return HW_VIDEO_WAITS;
    return d->ready >= READY || d->last_posted ? HW_VIDEO_READY
                                               : HW_VIDEO_SHOWS;
}

static uint32_t bcm_pace_us(const struct hw_video_decoder *d)
{
    return d->work_us ? d->work_us
         : d->width * d->height > LCD_WIDTH * LCD_HEIGHT ? PACE_LARGE_US
                                                         : PACE_SMALL_US;
}

static int bcm_set_overlay(struct hw_video_decoder *d, const uint16_t *strip,
                           int y, int h)
{
    if (strip == NULL)
        h = 0;
    if (d->lost || bcm_video_running() != d->run || d->overlay_tag
        || !d->bvp.session || (h && (y < OVERLAY_TOP || y + h > LCD_HEIGHT)))
        return -1;
    const uint32_t band[3] = { d->bvp.session, (uint32_t)y << 16,
                               h ? LCD_WIDTH | (uint32_t)h << 16 : 0 };
    if (h && bcm_video_write_block(PROGRAM_FRAME + y * LCD_WIDTH * 2, strip,
                                   h * LCD_WIDTH) < 0)
        return -1;
    if (bvp_send(&d->bvp, HP_OP_OVERLAY, band, 3, &d->overlay_tag) == 0)
        return 0;
    d->overlay_tag = 0;
    return -1;
}

static uint32_t bcm_first_us(const struct hw_video_decoder *d)
{
    return d->first_us;
}

static bool bcm_trouble(struct hw_video_decoder *d, char *text, size_t size)
{
    uint32_t sets, first, error[5], sums[7];
    bool read = bcm_video_running() == d->run && d->posted > 0
                && bcm_video_read(PROGRAM_RECORD(RC_SETS), &sets) == 0
                && bcm_video_read(PROGRAM_RECORD(RC_FIRST), &first) == 0;

    for (int i = 0; read && i < 5; i++)
        read = bcm_video_read(PROGRAM_RECORD(RC_ERROR + i), &error[i]) == 0;
    for (int i = 0; read && i < 7; i++)
        read = bcm_video_read(PROGRAM_RECORD(RC_SUMS + i), &sums[i]) == 0;
    /* each set comes twice (bcm_queue()), unless there are more */
    if (!read || (d->errors == 0 && d->concealed == 0
                  && (((sets & 0xff) >= 2 && (sets >> 8 & 0xff) >= 2)
                      || (first & 0xffff) < 2)))
        return false;
    snprintf(text, size, "%dx%d, decoded %lu, errors %lu, concealed %lu, sets"
             " %lx, first %lx, error %lx %lx %lx %lx %lx, sums %lx %lx %lx"
             " %lx %lx %lx %lx", d->width, d->height,
             (unsigned long)d->decoded, (unsigned long)d->errors,
             (unsigned long)d->concealed, (unsigned long)sets,
             (unsigned long)first, (unsigned long)error[0],
             (unsigned long)error[1], (unsigned long)error[2],
             (unsigned long)error[3], (unsigned long)error[4],
             (unsigned long)sums[0], (unsigned long)sums[1],
             (unsigned long)sums[2], (unsigned long)sums[3],
             (unsigned long)sums[4], (unsigned long)sums[5],
             (unsigned long)sums[6]);
    return true;
}

static const struct hw_video_decoder_api bcm_h264_api =
{
    .buf_size = bcm_buf_size,
    .open = bcm_open,
    .configure = bcm_configure,
    .close = bcm_close,
    .queue = bcm_queue,
    .tick = bcm_tick,
    .restart = bcm_restart,
    .pace_us = bcm_pace_us,
    .set_overlay = bcm_set_overlay,
    .first_us = bcm_first_us,
    .trouble = bcm_trouble,
};

const struct hw_video_decoder_api *target_get_hw_decoder(int codec)
{
    return codec == VIDEO_H264 ? &bcm_h264_api : NULL;
}
