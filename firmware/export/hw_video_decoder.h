/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2025-2026 David Cormier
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
#ifndef HW_VIDEO_DECODER_H
#define HW_VIDEO_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "hw_video_frame.h"

struct hw_video_decoder;

#ifdef HAVE_HW_VIDEO_AHEAD
#define HW_VIDEO_KEY    0x1     /* decoding can start with it */
#define HW_VIDEO_HIDE   0x2     /* decoded for the ones after it, not shown */
#define HW_VIDEO_LAST   0x4     /* no other follows */

enum hw_video_state
{
    HW_VIDEO_WAITS,     /* none of the pictures given is on the screen yet */
    HW_VIDEO_SHOWS,     /* the first is; the clock had better stand a little,
                         * for more to be ready */
    HW_VIDEO_READY,     /* the clock can run */
    HW_VIDEO_OVER,      /* the last picture is on the screen */
    HW_VIDEO_DAMAGED,   /* nothing given can be decoded */
    HW_VIDEO_OFF,       /* it lost all: the screen sleeps */
    HW_VIDEO_LOST,      /* the same, and it can be started again */
    HW_VIDEO_FAILED,    /* it doesn't answer, or shows nothing more */
};
#endif

/* The container, audio, synchronization, and UI layers live in the plugin.
 * Only the target hardware decoders are exported by core, one structure
 * per codec. For VIDEO_MPEG4 (MPEG-4 Part 2), configure() takes the
 * DecoderSpecificInfo of the esds (the VOL header), decode_sample() one VOP
 * and ignores nalu_len_size. */
struct hw_video_decoder_api
{
    size_t (*buf_size)(int max_w, int max_h);
    struct hw_video_decoder *(*open)(void *buf, size_t buf_size,
                                     int max_w, int max_h);
    int (*configure)(struct hw_video_decoder *decoder,
                     const uint8_t *avcc, int avcc_len);
    int (*decode_sample)(struct hw_video_decoder *decoder,
                         const uint8_t *sample, int sample_len,
                         int nalu_len_size);
    void (*get_frame)(const struct hw_video_decoder *decoder,
                      const uint8_t **y, const uint8_t **cb,
                      const uint8_t **cr, int *w, int *h, int *stride);
    void (*close)(struct hw_video_decoder *decoder);
    /* Optional: the last picture without conversion to planar 4:2:0.
     * Returns 0, or a negative value when there is no picture. */
    int (*get_native_frame)(const struct hw_video_decoder *decoder,
                            struct hw_video_frame *frame);
    /* Optional, for decoders that hold pictures for output reordering:
     * at the end of the stream, output one held picture. Returns 1 when a
     * picture is ready for get_frame(), 0 when none is left. */
    int (*drain)(struct hw_video_decoder *decoder);
#ifdef HAVE_HW_VIDEO_AHEAD
    /* A decoder that keeps finished pictures and shows each at its time
     * itself, by the clock it is told, in place of decode_sample(),
     * get_frame() and drain(). configure() starts it, in the screen's place,
     * which close() gives back. What it is given goes in decoding order,
     * which is the order of the times, from a key picture on. */

    /* A sample to be decoded and shown at time_us, flags of HW_VIDEO_*: 0, or
     * 1 for no room yet, or a negative value for one that can't be decoded.
     * The sample is copied. */
    int (*queue)(struct hw_video_decoder *decoder, const uint8_t *sample,
                 int sample_len, int nalu_len_size, int64_t time_us,
                 unsigned flags);
    /* Every tick, with the clock; it stands: no other picture is shown but
     * the first after configure() or restart(), which is as soon as can be. */
    enum hw_video_state (*tick)(struct hw_video_decoder *decoder,
                                int64_t clock_us, bool stands);
    /* All it was given is forgotten, for a key picture to come, and it is
     * started again if it doesn't run. Its last picture stays on the screen.
     * 1: not while the screen sleeps; a negative value: it doesn't start. */
    int (*restart)(struct hw_video_decoder *decoder);
    /* About how long a picture takes it */
    uint32_t (*pace_us)(const struct hw_video_decoder *decoder);
    /* An RGB565 strip as wide as the screen, h rows high from row y on, white
     * on black, to be seen over the video, its black as the video darkened;
     * copied, and shown until restart(), or until called with NULL. A
     * negative value: not now. */
    int (*set_overlay)(struct hw_video_decoder *decoder,
                       const uint16_t *strip, int y, int h);
    /* From the first sample's order to the first picture seen, since the last
     * start or restart(); 0 before it is */
    uint32_t (*first_us)(const struct hw_video_decoder *decoder);
    /* What went wrong with the pictures since the last start or restart(),
     * a line for health.log; false: nothing. Before restart() and close(). */
    bool (*trouble)(struct hw_video_decoder *decoder, char *text, size_t size);
#endif
};

/* The decoder of codec (one of the VIDEO_* bits of HAVE_HW_VIDEO_DECODER),
 * or NULL if the target has none for it */
const struct hw_video_decoder_api *target_get_hw_decoder(int codec);

#endif /* HW_VIDEO_DECODER_H */
