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
#ifndef _LIST_COVERS_H_
#define _LIST_COVERS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lcd.h"

/* Covers of albums in their rows in lists of albums. Updating Library makes
   them, LINE_COVER_SIZE a side, from Cover Flow's slides into a file of their
   own in the order of Albums by year, so that a screen's covers are one short
   read. Their memory is taken as the setting is turned on without music and
   let go as it is turned off; none is taken while music plays. A list shows
   those kept and the note for the others, which the album header's reader
   thread (album_header.c) reads, the list drawn again as they come. */

/* Takes or lets go of the memory to match the setting and Album Art. Asked
   while music plays, it is taken once music stops, as a list opens. */
void list_covers_apply(void);
/* The setting and Album Art are on, the memory taken or not. */
bool list_covers_wanted(void);
/* The setting's callback. */
void list_covers_changed(bool on);
/* The setting is on and its memory taken: lists of albums show covers. */
bool list_covers_on(void);
/* The memory is taken; the tables of Artist Covers' and Playlist Covers'
   rows are loaded with it (artist_rows.h, library_playlists.h). */
bool list_covers_taken(void);

/* What an album's row shows (enum list_cover), by its number in the table
   of years (album_years.h), -1 for none as Unknown Album. A kept cover's
   pixels go into *pixels and stay where they are; one not kept shows the note
   and is read. Without a cover: LIST_COVER_UNSUPPORTED if its picture isn't
   shown and cover_caution_on(), else the note. */
int list_covers_get(int no, const fb_data **pixels);
/* A playlist's row's collage of its albums' covers by their numbers, those
   without a cover left out, as its header's (album_header.c): 4 a quarter
   each, 3 a half and two quarters, 2 two halves, 1 whole. Made of kept covers
   into *pixels, which stay until the frame's next rows are drawn. The note
   until all have come, and for none. */
int list_covers_collage(const int *albums, int n, const fb_data **pixels);
/* An album of a row next to those shown, in the way the list goes: its cover
   is read after theirs. */
void list_covers_ahead(int no);
/* A list's loop calls list_covers_frame() before each frame, as what it
   lacks is counted anew; list_covers_timeout() for the wait for a button, as
   what the frame lacked is asked for, shorter while it's read; and after the
   wait list_covers_poll(), true if a cover came, to draw again at rest. */
void list_covers_frame(void);
int list_covers_timeout(int timeout);
bool list_covers_poll(void);
/* A button the list took, as a wheel's step: while the wheel turns, the
   reader reads nothing and what it read isn't drawn until it rests, each
   frame reading its own rows' covers (list_covers_draw_soon()). Flash asleep
   is woken at once. */
void list_covers_input(void);
/* A list with covers opened: flash asleep or off is woken without waiting,
   as its covers are read next; a disk that is on has the covers' map made
   again if the disk's files changed. */
void list_covers_opened(void);
/* Before each frame, after list_covers_frame(): reads the rows' covers that
   aren't kept, on the UI's thread, by the file's sectors from a disk that is
   on, a few milliseconds at most, so that the frame draws them while the
   wheel turns faster than the reader gets the CPU. */
struct gui_synclist;
void list_covers_draw_soon(struct gui_synclist *list);
/* The covers were made again, or Finder's changed by an import: those kept
   may be other albums', and the file is made again at Updating Library. */
void list_covers_forget(void);

/* For the reader's thread: whether covers are asked for or the map is to be
   made again; reading the next of them, as many as one read of the file
   takes, or making the map; and dropping those asked for, as its thread is
   waited for or another list shows. */
bool list_covers_to_read(void);
void list_covers_read(void);
void list_covers_cancel(void);
/* The disk's files changed, as music starting from a list rewrites some:
   the reader makes the covers' map again soon, behind the UI, so that the
   next frames read by it rather than a frame making it as the wheel turns. */
void list_covers_remap_soon(void);

/* Updating Library: list_covers_stale() says the file isn't of the database
   and its covers as they are, with the setting on or off, so that turning it
   on shows them at once. list_covers_make() makes it, after the table of
   years and Cover Flow's slides, until go_on() says to stop, then the next
   time. list_covers_load() loads its index with the memory, and once the
   table of years is made at boot; until then the lists show no covers. */
bool list_covers_stale(void);
void list_covers_make(void (*progress)(int done, int total), bool (*go_on)(void));
/* The covers list_covers_make() has gone through of the albums with one;
   0 of 0 otherwise. */
void list_covers_making(int *done, int *total);
void list_covers_load(void);
/* The memory of the file's index of albums, 0 without it. */
size_t list_covers_index_bytes(void);
/* Which albums have a cover in the file, a bit each by their numbers: bit
   no & 7 of byte no / 8 of bits (count / 8 + 1 bytes). False, none set, if
   the file isn't of the table of years as it is. */
bool list_covers_which(uint8_t *bits, int count);
/* An album's key, by its number in the table of years, and what its cover
   is made of, its frame or its slide, as the file keeps them. A cover is
   kept as the file is made again only if both are the same; Smart Mixes'
   mosaics are kept by them too (smart_mix.c). */
struct itunesdb_art;
uint64_t list_covers_album_key(int no);
uint32_t list_covers_source(const struct itunesdb_art *art);

#ifdef HAVE_VIDEOS_MENU
/* The covers of Videos' rows (videos_screen.c), of a file of their own
   (video_covers.h): kept and read as albums' are, with the same calls before
   a frame and round the wait for a button. Whether its rows have covers,
   asked as the list of videos is read. */
bool list_covers_videos(void);
/* A cover by its number in that list (struct video): LIST_COVER_SIDES() of it
   with its pixels, or LIST_COVER_NONE without it or until it is read. */
int list_covers_video(int cover, const fb_data **pixels);
void list_covers_video_ahead(int cover);
/* The file was made again: those kept are the old one's. */
void list_covers_videos_made(void);
/* A picture w by h, a column after another as a slide's, shrunk to fit a
   cover's square, its rows then one after another: its new sides. */
void list_covers_shrink(const fb_data *columns, int w, int h, fb_data *out,
                        int *out_w, int *out_h);
#endif

#endif /* _LIST_COVERS_H_ */
