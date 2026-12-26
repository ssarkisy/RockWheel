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
   on a step each, its middle bright after a key picture. */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "hw_video_decoder.h"

#define NAL_SLICE       1
#define NAL_KEY_SLICE   5

struct hw_video_decoder
{
    int width, height;
    unsigned int pictures;
    bool configured;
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

static int sim_decode_sample(struct hw_video_decoder *decoder,
                             const uint8_t *sample, int sample_len,
                             int nalu_len_size)
{
    bool slices = false, key = false;
    int at = 0;

    if (!decoder->configured)
        return -1;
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
    if (!slices)
        return 0;
    sim_draw(decoder, key);
    decoder->pictures++;
    return 1;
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

static void sim_close(struct hw_video_decoder *decoder)
{
    decoder->configured = false;
}

static const struct hw_video_decoder_api sim_api = {
    .buf_size = sim_buf_size,
    .open = sim_open,
    .configure = sim_configure,
    .decode_sample = sim_decode_sample,
    .get_frame = sim_get_frame,
    .close = sim_close,
};

const struct hw_video_decoder_api *target_get_hw_decoder(int codec)
{
    return codec == VIDEO_H264 ? &sim_api : NULL;
}
