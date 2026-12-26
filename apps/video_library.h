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
#ifndef _VIDEO_LIBRARY_H_
#define _VIDEO_LIBRARY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The videos Finder synced, for Main Menu > Videos (videos_screen.c). The
   import lists them in a file of their own as it reads iTunesDB; the database
   never has them, so no list, shuffle, playlist or count of songs does. */

enum video_kind
{
    VIDEO_MOVIE,
    VIDEO_TV_SHOW,
    VIDEO_MUSIC_VIDEO,
    VIDEO_PODCAST,
    VIDEO_KINDS
};

/* One as iTunesDB has it */
struct video_source
{
    enum video_kind kind;
    const char *path;
    const char *title;
    const char *group;      /* its show, or a music video's artist; "" for a
                               movie */
    uint64_t hash;          /* itunesdb_path_hash() of path */
    uint32_t length;        /* ms */
    uint32_t date;          /* released, as tag_date, 0 for none */
    unsigned season, episode;
};

/* Where Finder's frame of a video's cover is, and the picture in it: w by h
   pixels from column x of row y, rows pitch pixels apart */
struct video_frame
{
    uint32_t image;         /* ArtworkDB's image */
    uint32_t source;        /* the size of the picture it was made from */
    uint32_t stamp;         /* of the frame's file */
    uint32_t offset;        /* in F<format>_<file>.ithmb */
    uint16_t format;
    uint8_t file;           /* from 1 */
    uint8_t pitch, x, y, w, h;
};

/* The import's: begun, given each video read, and ended with the stamp of the
   iTunesDB read. Loaded, those given are its list, also if they aren't all of
   its videos (whole); else the file before stays. False if there was no
   memory for all. */
void video_library_begin(void);
void video_library_add(const struct video_source *v);
/* The cover of a video given, by its path's hash */
void video_library_cover(uint64_t hash, const struct video_frame *frame);
bool video_library_end(bool loaded, bool whole, uint32_t db_size,
                       uint32_t db_mtime);

/* Whether the list is of this iTunesDB and needs no other import; true with no
   iTunesDB. */
bool video_library_ready(void);
/* How many it has, as last looked at: 0 without one of this iTunesDB. No disk
   read. */
int video_library_count(void);
/* Whether the file of this path's hash is a video of the list; read from the
   disk. */
bool video_library_has(uint64_t hash);
/* Firmware without the list had the videos named .mp4 as songs, by their
   sound: whether the database may still have them, since the first list made
   after it, and that a pass over the database has taken them out. */
bool video_library_songs_left(void);
void video_library_songs_out(void);

/* The covers the lists show, in their order: each movie's and music video's,
   and the first of a show's season and of a podcast. How many, as last looked
   at, with their frames' hash; -1 without a list of this iTunesDB. No disk
   read. */
int video_library_covers(uint32_t *hash);
/* Reads the frames of all of them. */
bool video_library_frames(struct video_frame *frames, int count);

/* The list in memory. Texts are offsets for video_text(). Sorted by kind,
   then as listed: by group and title, a show's by season and episode, a
   podcast's the newest first. */
struct video
{
    uint32_t path, title, group;
    uint32_t length;
    uint32_t date;
    uint16_t season, episode;
    uint8_t kind;           /* enum video_kind */
    uint8_t unused;
    uint16_t cover;         /* from 1, 0 for none (video_library_covers()) */
};

struct video_list
{
    struct video *videos;
    int count;
    const char *text;
    size_t text_size;
};

/* Reads the list into buf, word-aligned, and tells how much of it was used:
   0 for none, or one that can't be read. */
size_t video_library_load(struct video_list *list, void *buf, size_t size);

static inline const char *video_text(const struct video_list *list,
                                     uint32_t offset)
{
    return offset < list->text_size ? list->text + offset : "";
}

#endif /* _VIDEO_LIBRARY_H_ */
