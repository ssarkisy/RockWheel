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

/* A playing video's keys and events, and the strip along the picture's foot
   that shows its time or the volume. */

#ifndef VIDEO_UI_H
#define VIDEO_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "lcd.h"

/* The video as the strip shows it */
struct video_view
{
    bool paused;
    uint32_t position_ms;
    uint32_t duration_ms;
};

enum video_action
{
    VIDEO_ACTION_NONE = 0,
    VIDEO_ACTION_PLAY,
    VIDEO_ACTION_PAUSE,
    VIDEO_ACTION_SEEK,
    VIDEO_ACTION_SLEEP,     /* the iPod sleeps: the default event handler has
                               SYS_SLEEP_FLUSH still to do */
    VIDEO_ACTION_LEAVE,
    VIDEO_ACTION_USB,       /* leave for USB */
};

struct video_request
{
    enum video_action action;
    bool key;               /* a key was used */
    uint32_t target_ms;     /* VIDEO_ACTION_SEEK's */
    bool play;              /* it plays on after the seek, or after the pause
                               a held key makes while it seeks */
};

/* For a video about to play; the strip shows as it starts. */
void video_ui_start(void);

/* Reads a key or an event, waiting for one up to timeout ticks. close is for
   an event that ends the playing (USB, the power-off): it must stop the sound,
   save the place, close the files and give the memory back. */
void video_ui_read(const struct video_view *view, int timeout,
                   void (*close)(void *), struct video_request *request);

/* True if the strip shown isn't what video_ui_strip() would show now. */
bool video_ui_due(const struct video_view *view);

/* Draws the strip into the foot of the screen's planes. fresh: they hold a
   picture just decoded; else the one it was drawn over last, which it first
   puts back. */
void video_ui_draw(uint8_t *const planes[3], bool fresh,
                   const struct video_view *view);

/* The strip's rows, white on black, for a display that lays it over the video
   itself; NULL while none shows. */
const fb_data *video_ui_strip(const struct video_view *view, int *rows);

#endif /* VIDEO_UI_H */
