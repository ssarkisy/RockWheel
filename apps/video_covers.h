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
#ifndef _VIDEO_COVERS_H_
#define _VIDEO_COVERS_H_

#include <stdbool.h>
#include <stdint.h>
#include "lcd.h"
#include "gui/line.h"

/* The covers of the lists of Videos, as those of albums' rows have a file of
   their own (list_covers.h), which reads and keeps them: Updating Library
   makes them of Finder's frames, one for each of video_library_covers(), by
   its number. */

/* A cover's place in the file, of whole sectors: the picture whole, so not
   square, its rows one after another; w and h are 0 if it has none. */
#define VIDEO_COVER_BYTES (LINE_COVER_SIZE * LINE_COVER_SIZE * sizeof(fb_data))
#define VIDEO_COVER_SLOT  ((VIDEO_COVER_BYTES + 2 + 511) / 512 * 512)
struct video_cover
{
    fb_data pixels[LINE_COVER_SIZE * LINE_COVER_SIZE];
    uint8_t w, h;
    uint8_t zeros[VIDEO_COVER_SLOT - VIDEO_COVER_BYTES - 2];
};

/* Updating Library: whether the file isn't of the covers as they are, with
   Covers in Lists on or off; and making it, until go_on() says to stop, then
   the next time. */
bool video_covers_stale(void);
void video_covers_make(void (*progress)(int done, int total), bool (*go_on)(void));

/* How many covers the file has, 0 if they couldn't be made; -1 without a file
   of the list as it is. */
int video_covers_count(void);
/* Reads n covers from number first, from 0. */
bool video_covers_read(int first, int n, void *to);

#endif /* _VIDEO_COVERS_H_ */
