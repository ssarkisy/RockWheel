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

/* The file: a header, the hashes of the paths in their order, the videos
 * (struct video) in theirs, then the texts, each ended by a zero. */

#include "config.h"
#include <stdlib.h>
#include <string.h>
#include "system.h"
#include "file.h"
#include "core_alloc.h"
#include "metadata.h"
#include "misc.h"
#include "rbpaths.h"
#include "file_write.h"
#include "sortkey.h"
#include "itunesdb.h"
#include "video_library.h"

#define VIDEOS_FILE    ROCKBOX_DIR "/itunesdb_videos.dat"
#define VIDEOS_MAGIC   0x56494252 /* "RBIV" */
#define VIDEOS_VERSION 1

struct videos_header
{
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;   /* of the iTunesDB they are from */
    uint32_t db_mtime;
    uint32_t count;
    uint32_t text_size;
    uint32_t first;     /* sortkey_get_first() as they were sorted */
    uint32_t songs;     /* video_library_songs_left() */
    uint32_t whole;     /* all of its videos are here */
};

static int listed;      /* video_library_count() */

/* Memory that grows as the import reads; none without videos. */
struct room
{
    int handle;
    size_t size, used;
};
#define ROOM_FIRST 8192

static struct
{
    bool on;
    bool no_songs;      /* the list before says so */
    bool full;          /* no memory for more */
    struct videos_header hdr;
    struct room hashes, videos, texts;
} made;

static bool room_put(struct room *r, const void *data, size_t len)
{
    if (r->used + len > r->size)
    {
        const size_t size = MAX(2 * r->size, r->used + len + ROOM_FIRST);
        const int handle = core_alloc(size);
        if (handle <= 0)
            return false;
        if (r->handle > 0)
        {
            memcpy(core_get_data(handle), core_get_data(r->handle), r->used);
            core_free(r->handle);
        }
        r->handle = handle;
        r->size = size;
    }
    memcpy((char *)core_get_data(r->handle) + r->used, data, len);
    r->used += len;
    return true;
}

static void room_free(struct room *r)
{
    if (r->handle > 0)
        core_free(r->handle);
    memset(r, 0, sizeof(*r));
}

static bool text_put(uint32_t *at, const char *text)
{
    *at = made.texts.used;
    return room_put(&made.texts, text, strlen(text) + 1);
}

/* The texts of the videos being sorted */
static const char *sorting;

static int cmp_video(const void *a, const void *b)
{
    const struct video *x = a, *y = b;
    if (x->kind != y->kind)
        return x->kind - y->kind;
    int c = sortkey_compare(sorting + x->group, sorting + y->group);
    if (c)
        return c;
    if (x->kind == VIDEO_TV_SHOW && x->season != y->season)
        return x->season - y->season;
    if (x->kind == VIDEO_TV_SHOW && x->episode != y->episode)
        return x->episode - y->episode;
    if (x->kind == VIDEO_PODCAST && x->date != y->date)
        return x->date > y->date ? -1 : 1;
    c = sortkey_compare(sorting + x->title, sorting + y->title);
    return c ? c : strcmp(sorting + x->path, sorting + y->path);
}

static int cmp_hash(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static bool header_any(int fd, struct videos_header *hdr)
{
    return read(fd, hdr, sizeof(*hdr)) == sizeof(*hdr)
           && hdr->magic == VIDEOS_MAGIC && hdr->version == VIDEOS_VERSION;
}

/* That of a list of this iTunesDB */
static bool header_read(int fd, struct videos_header *hdr)
{
    uint32_t size, mtime;
    return header_any(fd, hdr) && itunesdb_stamp(&size, &mtime)
           && hdr->db_size == size && hdr->db_mtime == mtime;
}

void video_library_begin(void)
{
    memset(&made, 0, sizeof(made));
    made.hdr.magic = VIDEOS_MAGIC;
    made.hdr.version = VIDEOS_VERSION;
    made.on = true;
    /* Only a list of the iTunesDB last imported: firmware without the list may
       have imported one since. */
    struct videos_header before;
    uint32_t size, mtime;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return;
    made.no_songs = header_any(fd, &before) && before.whole && !before.songs
                    && itunesdb_imported_stamp(&size, &mtime)
                    && before.db_size == size && before.db_mtime == mtime;
    close(fd);
}

void video_library_add(const struct video_source *v)
{
    if (!made.on || made.full)
        return;
    struct video e = {
        .length = v->length, .date = v->date, .kind = v->kind,
        .season = MIN(v->season, UINT16_MAX),
        .episode = MIN(v->episode, UINT16_MAX)
    };
    made.full = !text_put(&e.path, v->path) || !text_put(&e.title, v->title)
                || !text_put(&e.group, v->group)
                || !room_put(&made.videos, &e, sizeof(e))
                || !room_put(&made.hashes, &v->hash, sizeof(v->hash));
    if (made.full)
        return;
    made.hdr.count++;
    if (!made.no_songs && probe_file_format(v->path) != AFMT_UNKNOWN)
        made.hdr.songs = 1;
}

/* Sorts and writes them, the header first. */
static bool videos_write(void)
{
    struct fw w;
    bool ok = fw_open(&w, VIDEOS_FILE, FW_CACHE, NULL, 0);
    made.hdr.text_size = made.hdr.count ? made.texts.used : 0;
    made.hdr.first = sortkey_get_first();
    ok = ok && fw_put(&w, &made.hdr, sizeof(made.hdr));
    if (ok && made.hdr.count)
    {
        core_pin(made.texts.handle);
        core_pin(made.videos.handle);
        core_pin(made.hashes.handle);
        sorting = core_get_data(made.texts.handle);
        void *videos = core_get_data(made.videos.handle);
        void *hashes = core_get_data(made.hashes.handle);
        qsort_yielding(hashes, made.hdr.count, sizeof(uint64_t), cmp_hash);
        qsort_yielding(videos, made.hdr.count, sizeof(struct video),
                       cmp_video);
        ok = fw_put(&w, hashes, made.hdr.count * sizeof(uint64_t))
             && fw_put(&w, videos, made.hdr.count * sizeof(struct video))
             && fw_put(&w, sorting, made.texts.used);
    }
    return fw_close(&w, ok);
}

void video_library_end(bool loaded, bool whole, uint32_t db_size,
                       uint32_t db_mtime)
{
    made.hdr.db_size = db_size;
    made.hdr.db_mtime = db_mtime;
    made.hdr.whole = whole && !made.full;
    if (loaded && !videos_write())
    {
        /* None rather than missing, as with the disk full: the import isn't
           made again at every boot for them. */
        made.hdr.count = made.hdr.text_size = 0;
        made.hdr.songs = made.hdr.whole = 0;
        whole_file_write(VIDEOS_FILE, &made.hdr, sizeof(made.hdr));
    }
    else if (!loaded && !itunesdb_exists())
        remove(VIDEOS_FILE);
    room_free(&made.hashes);
    room_free(&made.videos);
    room_free(&made.texts);
    made.on = false;
    video_library_ready();
}

int video_library_count(void)
{
    return listed;
}

bool video_library_ready(void)
{
    listed = 0;
    uint32_t size, mtime;
    struct videos_header hdr;
    if (!itunesdb_stamp(&size, &mtime))
        return true;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ready = header_read(fd, &hdr);
    close(fd);
    if (ready)
        listed = hdr.count;
    return ready;
}

bool video_library_has(uint64_t hash)
{
    struct videos_header hdr;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool found = false;
    int lo = 0, hi = header_read(fd, &hdr) ? (int)hdr.count - 1 : -1;
    while (lo <= hi && !found)
    {
        const int mid = (lo + hi) / 2;
        const off_t at = sizeof(hdr) + (off_t)mid * sizeof(uint64_t);
        uint64_t h;
        if (lseek(fd, at, SEEK_SET) != at || read(fd, &h, sizeof(h)) != sizeof(h))
            break;
        found = h == hash;
        if (h < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    close(fd);
    return found;
}

bool video_library_songs_left(void)
{
    struct videos_header hdr;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool left = header_read(fd, &hdr) && hdr.songs;
    close(fd);
    return left;
}

void video_library_songs_out(void)
{
    const uint32_t none = 0;
    const off_t at = offsetof(struct videos_header, songs);
    const int fd = open(VIDEOS_FILE, O_RDWR);
    if (fd < 0)
        return;
    if (lseek(fd, at, SEEK_SET) == at)
        write(fd, &none, sizeof(none));
    close(fd);
}

size_t video_library_load(struct video_list *list, void *buf, size_t size)
{
    struct videos_header hdr;
    size_t used = 0;
    memset(list, 0, sizeof(*list));
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    if (header_read(fd, &hdr) && hdr.count && hdr.text_size
        && hdr.count < size / sizeof(struct video)
        && hdr.text_size <= size - hdr.count * sizeof(struct video))
    {
        const off_t at = sizeof(hdr) + (off_t)hdr.count * sizeof(uint64_t);
        const size_t all = hdr.count * sizeof(struct video) + hdr.text_size;
        if (lseek(fd, at, SEEK_SET) == at
            && read(fd, buf, all) == (ssize_t)all)
            used = all;
    }
    close(fd);
    if (!used)
        return 0;
    list->videos = buf;
    list->count = hdr.count;
    list->text = (const char *)(list->videos + hdr.count);
    list->text_size = hdr.text_size;
    ((char *)buf)[used - 1] = '\0';
    for (int i = 0; i < list->count; i++)
    {
        const struct video *v = &list->videos[i];
        if (v->kind >= VIDEO_KINDS || v->path >= hdr.text_size
            || v->title >= hdr.text_size || v->group >= hdr.text_size)
        {
            list->count = 0;
            return 0;
        }
    }
    /* A menu language of another alphabet since */
    if (hdr.first != sortkey_get_first())
    {
        sorting = list->text;
        qsort(list->videos, list->count, sizeof(struct video), cmp_video);
    }
    return used;
}
