/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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

/* The simulator's stand-in for the iPod's H.264 decoder, for the player's
   screen, keys, sound and places to be seen: it checks how a picture's sample
   is put together, and draws a test picture of its own with a bar that moves
   on a step each, its middle bright after a key picture. As a decoder that
   shows its pictures itself (HAVE_HW_VIDEO_AHEAD) it draws them on the LCD, and
   loses all with the LCD's sleep. */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "hw_video_decoder.h"
#ifdef HAVE_HW_VIDEO_AHEAD
#include "backlight.h"
#include "lcd.h"
#endif

#define NAL_SLICE       1
#define NAL_KEY_SLICE   5

#ifdef HAVE_HW_VIDEO_AHEAD
#define SAMPLES         64      /* it takes ahead of their time */
#define READY           3       /* of them for the clock to run */
#endif

struct hw_video_decoder
{
    int width, height;
    unsigned int pictures;
    bool configured;
#ifdef HAVE_HW_VIDEO_AHEAD
    struct
    {
        int64_t time_us;
        unsigned flags;
    } samples[SAMPLES];
    unsigned int taken, shown;  /* of all the samples given, those not shown
                                   between them */
    bool first, last;           /* one is on the screen; the last one is */
    bool lost;
    int strip_y, strip_h;
    fb_data strip[LCD_WIDTH * LCD_HEIGHT];
    uint8_t screen[LCD_WIDTH * LCD_HEIGHT * 3 / 2];
#endif
    uint8_t planes[];
};

static size_t sim_buf_size(int max_w, int max_h)
{
    return sizeof(struct hw_video_decoder) + (size_t)max_w * max_h * 3 / 2;
}

static struct hw_video_decoder *sim_open(void *buf, size_t buf_size,
                                         int max_w, int max_h)
{
    struct hw_video_decoder *decoder = buf;

    if (max_w <= 0 || max_h <= 0 || buf_size < sim_buf_size(max_w, max_h))
        return NULL;
    memset(decoder, 0, sizeof(*decoder));
    decoder->width = max_w;
    decoder->height = max_h;
    return decoder;
}

static int sim_configure(struct hw_video_decoder *decoder,
                         const uint8_t *avcc, int avcc_len)
{
    decoder->configured = avcc_len >= 7 && avcc[0] == 1;
    return decoder->configured ? 0 : -1;
}

static void sim_draw(struct hw_video_decoder *decoder, bool key)
{
    const int width = decoder->width, height = decoder->height;
    const int bar = decoder->pictures * 4 % width;
    uint8_t *y = decoder->planes;
    uint8_t *c = y + width * height;

    for (int row = 0; row < height; row++)
        for (int x = 0; x < width; x++, y++)
        {
            *y = 40 + x * 160 / width;
            if (x >= bar && x < bar + 16)
                *y = 235;
            if (key && row > height * 3 / 8 && row < height * 5 / 8
                && x > width * 3 / 8 && x < width * 5 / 8)
                *y = 235;
        }
    for (int plane = 0; plane < 2; plane++)
        for (int row = 0; row < height / 2; row++)
            for (int x = 0; x < width / 2; x++)
                *c++ = plane ? 90 + row * 80 * 2 / height
                             : 170 - x * 80 * 2 / width;
}

/* Below 0 if it isn't put together right, 0 if it has no picture */
static int sim_check(const uint8_t *sample, int sample_len, int nalu_len_size,
                     bool *is_key)
{
    bool slices = false, key = false;
    int at = 0;

    while (at < sample_len)
    {
        uint32_t size = 0;
        if (sample_len - at < nalu_len_size)
            return -1;
        for (int i = 0; i < nalu_len_size; i++)
            size = size << 8 | sample[at++];
        if (size == 0 || size > (uint32_t)(sample_len - at))
            return -1;
        const int type = sample[at] & 31;
        key |= type == NAL_KEY_SLICE;
        slices |= type == NAL_KEY_SLICE || type == NAL_SLICE;
        at += size;
    }
    *is_key = key;
    return slices;
}

#ifndef HAVE_HW_VIDEO_AHEAD
static int sim_decode_sample(struct hw_video_decoder *decoder,
                             const uint8_t *sample, int sample_len,
                             int nalu_len_size)
{
    bool key;
    const int slices = decoder->configured ?
        sim_check(sample, sample_len, nalu_len_size, &key) : -1;

    if (slices > 0)
    {
        sim_draw(decoder, key);
        decoder->pictures++;
    }
    return slices;
}

static void sim_get_frame(const struct hw_video_decoder *decoder,
                          const uint8_t **y, const uint8_t **cb,
                          const uint8_t **cr, int *w, int *h, int *stride)
{
    const int pixels = decoder->width * decoder->height;

    *y = decoder->planes;
    *cb = *y + pixels;
    *cr = *cb + pixels / 4;
    *w = *stride = decoder->width;
    *h = decoder->height;
}
#endif

static void sim_close(struct hw_video_decoder *decoder)
{
    decoder->configured = false;
}

#ifdef HAVE_HW_VIDEO_AHEAD
/* The picture drawn last, with the strip */
static void sim_compose(struct hw_video_decoder *d)
{
    const int left = (LCD_WIDTH - d->width) / 2;
    const int top = (LCD_HEIGHT - d->height) / 2;
    uint8_t *const y = d->screen, *const c = y + LCD_WIDTH * LCD_HEIGHT;
    unsigned char *const planes[3] = {
        y, c, c + LCD_WIDTH * LCD_HEIGHT / 4
    };
    const uint8_t *from = d->planes;

    memset(y, 16, LCD_WIDTH * LCD_HEIGHT);
    memset(c, 128, LCD_WIDTH * LCD_HEIGHT / 2);
    for (int row = 0; row < d->height; row++, from += d->width)
        memcpy(y + (top + row) * LCD_WIDTH + left, from, d->width);
    for (int plane = 1; plane < 3; plane++)
        for (int row = 0; row < d->height / 2; row++, from += d->width / 2)
            memcpy(planes[plane] + (top / 2 + row) * (LCD_WIDTH / 2) + left / 2,
                   from, d->width / 2);
    for (int i = 0; i < d->strip_h * LCD_WIDTH; i++)
    {
        uint8_t *const at = y + d->strip_y * LCD_WIDTH + i;
        const int dark = 12 + (*at >> 2);
        *at = dark + ((235 - dark) * RGB_UNPACK_GREEN(d->strip[i]) >> 8);
    }
    for (int plane = 1; plane < 3; plane++)
        for (int i = 0; i < d->strip_h / 2 * (LCD_WIDTH / 2); i++)
        {
            uint8_t *const at = planes[plane] + d->strip_y / 2 * (LCD_WIDTH / 2)
                                + i;
            *at = 96 + (*at >> 2);
        }
    lcd_blit_yuv(planes, 0, 0, LCD_WIDTH, 0, 0, LCD_WIDTH, LCD_HEIGHT);
}

static struct hw_video_decoder *sim_open_ahead(void *buf, size_t buf_size,
                                               int max_w, int max_h)
{
    int w = LCD_WIDTH, h = max_w > 0 ? max_h * LCD_WIDTH / max_w : 0;

    if (h > LCD_HEIGHT)
    {
        w = max_w * LCD_HEIGHT / max_h;
        h = LCD_HEIGHT;
    }
    return sim_open(buf, buf_size, w & ~3, h & ~3);
}

static int sim_restart(struct hw_video_decoder *d)
{
    d->lost = !lcd_active() && !backlight_is_lit();
    d->taken = d->shown = 0;
    d->first = d->last = false;
    d->strip_h = 0;
    return d->lost;
}

static int sim_queue(struct hw_video_decoder *d, const uint8_t *sample,
                     int sample_len, int nalu_len_size, int64_t time_us,
                     unsigned flags)
{
    bool key;

    if (d->lost || d->taken - d->shown == SAMPLES)
        return 1;
    if (sim_check(sample, sample_len, nalu_len_size, &key) <= 0)
        return -1;
    d->samples[d->taken % SAMPLES].time_us = time_us;
    d->samples[d->taken % SAMPLES].flags = flags;
    d->taken++;
    return 0;
}

static enum hw_video_state sim_tick(struct hw_video_decoder *d,
                                    int64_t clock_us, bool stands)
{
    bool draws = false;
    unsigned flags = 0;

    d->lost |= !lcd_active();
    if (d->lost)
        return lcd_active() || backlight_is_lit() ? HW_VIDEO_LOST
                                                  : HW_VIDEO_OFF;
    while (d->shown != d->taken)
    {
        const unsigned int i = d->shown % SAMPLES;
        const bool hidden = d->samples[i].flags & HW_VIDEO_HIDE;
        if (!hidden && d->first
            && (stands || d->samples[i].time_us > clock_us))
            break;
        flags = d->samples[i].flags;
        d->last = flags & HW_VIDEO_LAST;
        d->shown++;
        d->pictures++;
        if (hidden)
            continue;
        d->first = draws = true;
    }
    if (draws)
    {
        sim_draw(d, flags & HW_VIDEO_KEY);
        sim_compose(d);
    }
    if (d->last)
        return HW_VIDEO_OVER;
    if (!d->first)
        return HW_VIDEO_WAITS;
    return d->taken - d->shown >= READY
           || (d->taken != 0
               && (d->samples[(d->taken - 1) % SAMPLES].flags & HW_VIDEO_LAST))
           ? HW_VIDEO_READY : HW_VIDEO_SHOWS;
}

static uint32_t sim_pace_us(const struct hw_video_decoder *d)
{
    (void)d;
    return 20000;
}

static int sim_set_overlay(struct hw_video_decoder *d, const uint16_t *strip,
                           int y, int h)
{
    if (d->lost)
        return -1;
    d->strip_h = strip ? h : 0;
    d->strip_y = y;
    if (strip)
        memcpy(d->strip, strip, h * LCD_WIDTH * sizeof(*strip));
    if (d->first)
        sim_compose(d);
    return 0;
}

static uint32_t sim_first_us(const struct hw_video_decoder *d)
{
    (void)d;
    return 0;
}

static bool sim_trouble(struct hw_video_decoder *d, char *text, size_t size)
{
    (void)d; (void)text; (void)size;
    return false;
}
#endif /* HAVE_HW_VIDEO_AHEAD */

static const struct hw_video_decoder_api sim_api = {
    .buf_size = sim_buf_size,
    .configure = sim_configure,
    .close = sim_close,
#ifdef HAVE_HW_VIDEO_AHEAD
    .open = sim_open_ahead,
    .queue = sim_queue,
    .tick = sim_tick,
    .restart = sim_restart,
    .pace_us = sim_pace_us,
    .set_overlay = sim_set_overlay,
    .first_us = sim_first_us,
    .trouble = sim_trouble,
#else
    .open = sim_open,
    .decode_sample = sim_decode_sample,
    .get_frame = sim_get_frame,
#endif
};

const struct hw_video_decoder_api *target_get_hw_decoder(int codec)
{
    return codec == VIDEO_H264 ? &sim_api : NULL;
}
