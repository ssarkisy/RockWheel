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

/* A video's file read ahead into memory by a thread of its own, as much as
   there is room for, with the disk at rest until that is nearly used up. The
   pictures' packets set where it reads; the sound, interleaved with them in
   the file, takes what is there. */

#ifndef VIDEO_READER_H
#define VIDEO_READER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The buffer's least size */
#define VIDEO_READER_MIN    (6u * 1024u * 1024u)
/* The largest packet */
#define VIDEO_READER_PACKET (512u * 1024u)

/* buffer: word-aligned, the reader's until video_reader_stop() */
bool video_reader_start(const char *path, uint32_t file_size, void *buffer,
                        size_t size);
void video_reader_stop(void);

/* Only the first megabyte from here on is read, until all: a start's other
   reads, the sound's, come between then. */
void video_reader_first(void);
void video_reader_all(void);

/* Nothing before offset is wanted any more, or it is read from there anew */
void video_reader_seek(uint32_t offset);

/* The packet, valid until the next call or seek; NULL if it isn't there yet,
   or never will be: *failed. */
const uint8_t *video_reader_packet(uint32_t offset, uint32_t size,
                                   bool *failed);

/* For any thread: false if the bytes aren't there, nor about to be read. */
bool video_reader_copy(uint32_t offset, void *to, uint32_t size);

#endif /* VIDEO_READER_H */
