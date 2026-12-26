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

/* The file: a header in a slot of its own, then the covers, a slot each. */

#include "config.h"
#include <string.h>
#include "system.h"
#include "file.h"
#include "kernel.h"
#include "misc.h"
#include "mv.h"
#include "plugin.h"
#include "rbpaths.h"
#include "file_write.h"
#include "album_header.h"
#include "itunesdb.h"
#include "list_covers.h"
#include "tagcache.h"
#include "video_library.h"
#include "video_covers.h"

#define COVERS_FILE    ROCKBOX_DIR "/video_covers.dat"
#define COVERS_MAGIC   0x43564252 /* "RBVC" */
#define COVERS_VERSION 1
#define STRETCH        16   /* covers a write */

struct covers_header
{
    uint32_t magic;
    uint32_t version;
    uint32_t side;      /* LINE_COVER_SIZE */
    uint32_t count;     /* video_library_covers() and its hash */
    uint32_t hash;
    uint32_t none;      /* enum none */
};

/* Why the file has none of them, its header alone */
enum none
{
    NONE_NO,
    NONE_ROOM,          /* no room on the disk: made once there is */
    NONE_FRAMES,        /* their list or memory failed: not tried again */
};

static off_t slot_at(int number)
{
    return (off_t)(number + 1) * sizeof(struct video_cover);
}

/* The file's header; false without one, or one of another kind. */
static bool header_read(int fd, struct covers_header *h)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == COVERS_MAGIC
           && h->version == COVERS_VERSION && h->side == LINE_COVER_SIZE;
}

/* Whether the disk has room for them and the next import. */
static bool room_for(int count)
{
    sector_t free_kb = 0;
    volume_size(IF_MV(0,) NULL, &free_kb);
    return free_kb >= slot_at(count) / 1024 + tagcache_caches_floor_kb();
}

bool video_covers_stale(void)
{
    uint32_t hash;
    struct covers_header h;
    const int count = video_library_covers(&hash);
    if (count < 0)
        return false;
    const int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
        return count > 0;
    const bool made = count > 0 && header_read(fd, &h)
        && h.count == (uint32_t)count && h.hash == hash
        && ffilesize(fd) == (h.none ? (off_t)sizeof(h) : slot_at(count));
    close(fd);
    return !made || (h.none == NONE_ROOM && room_for(count));
}

/* Makes one: the frame's picture, turned into columns as a slide has them,
   and shrunk as an album's. */
static void make_cover(const struct video_frame *f, struct video_cover *cover,
                       unsigned char *room, fb_data *columns)
{
    memset(cover, 0, sizeof(*cover));
    const fb_data *picture = itunesdb_video_picture(f, room);
    if (!picture)
        return;
    for (int x = 0; x < f->w; x++)
    {
        for (int y = 0; y < f->h; y++)
            columns[x * f->h + y] = picture[y * f->pitch + x];
    }
    int w, h;
    list_covers_shrink(columns, f->w, f->h, cover->pixels, &w, &h);
    cover->w = w;
    cover->h = h;
}

/* Writes them all, from the frames in buf. False if it was stopped or the
   file couldn't be written, whose old one stays. */
static bool covers_write(const struct covers_header *h, unsigned char *buf,
                         void (*progress)(int done, int total),
                         bool (*go_on)(void))
{
    const int count = h->count;
    const struct video_frame *frames = (struct video_frame *)buf;
    unsigned char *room = (unsigned char *)
        ALIGN_UP((uintptr_t)(frames + count), 64);
    struct video_cover *out = (struct video_cover *)(room + ITUNESDB_VIDEO_ROOM);
    fb_data *columns = (fb_data *)(out + STRETCH);
    struct fw w;
    memset(out, 0, sizeof(*out));
    memcpy(out, h, sizeof(*h));
    bool ok = fw_open(&w, COVERS_FILE, FW_CACHE, NULL, 0)
              && fw_put(&w, out, sizeof(*out));
    for (int i = 0; ok && i < count; i++)
    {
        make_cover(&frames[i], &out[i % STRETCH], room, columns);
        const int n = i % STRETCH + 1;
        if (n == STRETCH || i == count - 1)
            ok = fw_put(&w, out, n * sizeof(*out));
        if (i % 8 == 0)
        {
            progress(i, count);
            ok = ok && go_on();
        }
    }
    return fw_close(&w, ok);
}

void video_covers_make(void (*progress)(int done, int total), bool (*go_on)(void))
{
    struct covers_header h = {
        .magic = COVERS_MAGIC, .version = COVERS_VERSION,
        .side = LINE_COVER_SIZE,
    };
    const int count = video_library_covers(&h.hash);
    if (count < 0)
        return;
    /* Nothing reads the file meanwhile. */
    album_header_reader_wait();
    if (count == 0)
    {
        remove(COVERS_FILE);
        return;
    }
    h.count = count;
    size_t size;
    unsigned char *buf = plugin_get_buffer(&size);
    const size_t need = count * sizeof(struct video_frame) + 64
        + 2 * ITUNESDB_VIDEO_ROOM + STRETCH * sizeof(struct video_cover);
    if (!room_for(count))
    {
        library_no_room();
        h.none = NONE_ROOM;
    }
    else if (!buf || size < need
             || !video_library_frames((struct video_frame *)buf, count))
        h.none = NONE_FRAMES;
    if (h.none)
        whole_file_write(COVERS_FILE, &h, sizeof(h));
    else
    {
        cpu_boost(true);
        covers_write(&h, buf, progress, go_on);
        cpu_boost(false);
    }
    list_covers_videos_made();
}

int video_covers_count(void)
{
    uint32_t hash;
    struct covers_header h;
    const int count = video_library_covers(&hash);
    const int fd = count > 0 ? open(COVERS_FILE, O_RDONLY) : -1;
    if (fd < 0)
        return count == 0 ? 0 : -1;
    const bool ok = header_read(fd, &h) && h.count == (uint32_t)count
                    && h.hash == hash;
    close(fd);
    return !ok ? -1 : h.none ? 0 : count;
}

bool video_covers_read(int first, int n, void *to)
{
    const off_t at = slot_at(first);
    const ssize_t size = n * sizeof(struct video_cover);
    const int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ok = lseek(fd, at, SEEK_SET) == at && read(fd, to, size) == size;
    close(fd);
    return ok;
}
