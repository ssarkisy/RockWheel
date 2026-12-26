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
#ifndef _VIDEO_PLACES_H_
#define _VIDEO_PLACES_H_

#include <stdbool.h>
#include <stdint.h>
#include "rbpaths.h"

/* Where the videos begun were left: one file for the player, which goes on from
   there, and for the lists of Videos, which tell it. The last watched is its
   first. A video watched to its end isn't in it, nor one only glanced at,
   unless the player before this one kept its place. */
#define VIDEO_PLACES_FILE ROCKBOX_DIR "/video_places.dat"
#define VIDEO_PLACES_MOST 200   /* those watched before them are forgotten */

struct video_place
{
    uint32_t key;       /* its path's crc_32() */
    uint32_t sample;    /* the picture it was left at, of */
    uint32_t samples;   /* so many: a file put under the same path has others */
    uint32_t ms;        /* the time of the picture, */
    uint32_t length;    /* and of the file, its sound's if that is longer, as
                           iTunesDB's: ms, both 0 if only the pictures are known */
    uint32_t synced;    /* Finder's: forgotten once iTunesDB hasn't it */
};

/* The player's: the picture to go on from, 0 for the start; and the place as
   the video is left (key and synced are found here). */
uint32_t video_place_get(const char *path, uint32_t samples);
void video_place_put(const char *path, const struct video_place *place);

/* The lists': all of them, up to most, the last watched first; the number in
   the list of videos of each, -1 for none; and the time of one, of a video so
   long by iTunesDB. */
struct video_list;
int video_places_read(struct video_place *places, int most);
void video_places_match(const struct video_place *places, int count,
                        const struct video_list *list, int *videos);
uint32_t video_place_ms(const struct video_place *place, uint32_t length);

/* The import's: forgets the synced videos that a new list doesn't have. */
void video_places_sync(const struct video_list *list);

#endif /* _VIDEO_PLACES_H_ */
