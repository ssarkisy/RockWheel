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
#ifndef VIDEO_PLAYBACK_H
#define VIDEO_PLAYBACK_H

/*
 * Hardware H.264 player implementation.
 */

#include <stddef.h>
#include "lcd.h"

/* Video is drawn in landscape orientation. Like mpegplayer, treat a
 * portrait display as a landscape screen; lcd_blit_yuv() turns it. */
#if LCD_WIDTH >= LCD_HEIGHT
#define SCREEN_W                 LCD_WIDTH
#define SCREEN_H                 LCD_HEIGHT
#else
#define SCREEN_W                 LCD_HEIGHT
#define SCREEN_H                 LCD_WIDTH
#endif

enum video_result
{
    VIDEO_DONE,         /* its end, the user's leaving, or it can't be played,
                         * which was said */
    VIDEO_FOR_USB,
    VIDEO_NO_VIDEO,     /* an MP4 of sound alone, which the core plays */
};

/* Play a validated H.264 Baseline/AAC-LC MP4 from the plugin's audio buffer,
 * which it gives back as it ends. */
enum video_result video_h264_play(const char *filepath, void *buffer,
                                  size_t buffer_size);

#endif /* VIDEO_PLAYBACK_H */
