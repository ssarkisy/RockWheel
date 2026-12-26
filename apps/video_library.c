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
 * (struct video) in theirs, the texts, each ended by a zero, then the frames
 * of the covers (struct video_frame). */

#include "config.h"
#include <stdlib.h>
#include <string.h>
#include "system.h"
#include "file.h"
#include "core_alloc.h"
#include "crc32.h"
#include "metadata.h"
#include "misc.h"
#include "rbpaths.h"
#include "file_write.h"
#include "sortkey.h"
#include "itunesdb.h"
#include "video_library.h"
#include "video_places.h"

#define VIDEOS_FILE    ROCKBOX_DIR "/itunesdb_videos.dat"
#define VIDEOS_MAGIC   0x56494252 /* "RBIV" */
#define VIDEOS_VERSION 2    /* 2: the covers; the header's start stays */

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
    uint32_t covers;
    uint32_t covers_hash;
    uint32_t lacks;     /* enum lacks */
};

/* Whether an import found no memory for all of the list: the next boot's makes
   it once more, and no other, which would only fail at every boot. */
enum lacks
{
    LACKS_NONE,
    LACKS_ONCE,
    LACKS_AGAIN,
};

static int listed;      /* video_library_count() */
static int covers = -1; /* video_library_covers() */
static uint32_t covers_hash;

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
    struct videos_header before;    /* none's if there is no list */
    struct videos_header hdr;
    struct room hashes, videos, texts;
    struct room found, frames;  /* as they are found, then as listed */
    uint32_t next;      /* video_library_cover() looks from here */
} made;

static bool room_put(struct room *r, const void *data, size_t len)
{
    if (r->used + len > r->size)
    {
        const size_t size = MAX(2 * r->size, r->used + len + ROOM_FIRST);
        const int handle = itunesdb_import_alloc(size);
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

/* That of a list of any version */
static bool header_any(int fd, struct videos_header *hdr)
{
    return read(fd, hdr, sizeof(*hdr)) == sizeof(*hdr)
           && hdr->magic == VIDEOS_MAGIC && hdr->version
           && hdr->version <= VIDEOS_VERSION;
}

/* That of a list of this iTunesDB */
static bool header_read(int fd, struct videos_header *hdr)
{
    uint32_t size, mtime;
    return header_any(fd, hdr) && hdr->version == VIDEOS_VERSION
           && itunesdb_stamp(&size, &mtime)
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
    struct videos_header *const before = &made.before;
    uint32_t size, mtime;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return;
    if (!header_any(fd, before))
        memset(before, 0, sizeof(*before));
    close(fd);
    made.no_songs = before->whole && !before->songs
                    && itunesdb_imported_stamp(&size, &mtime)
                    && before->db_size == size && before->db_mtime == mtime;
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

void video_library_cover(uint64_t hash, const struct video_frame *frame)
{
    if (!made.on || !made.hdr.count)
        return;
    /* Given in the videos' order: the next is close by. */
    const uint64_t *hashes = core_get_data(made.hashes.handle);
    uint32_t i = made.next;
    for (uint32_t n = 0; hashes[i] != hash; n++)
    {
        if (n == made.hdr.count)
            return;
        i = i + 1 < made.hdr.count ? i + 1 : 0;
    }
    made.next = i;
    const uint32_t number = made.found.used / sizeof(*frame) + 1;
    if (number > UINT16_MAX)
        return;
    if (!room_put(&made.found, frame, sizeof(*frame)))
    {
        made.full = true;
        return;
    }
    ((struct video *)core_get_data(made.videos.handle))[i].cover = number;
}

/* Whether the rows show the first cover of these two alone: of one season of a
   show, or of one podcast. */
static bool share_cover(const struct video *a, const struct video *b)
{
    return a->kind == b->kind
           && (a->kind == VIDEO_TV_SHOW ? a->season == b->season
                                        : a->kind == VIDEO_PODCAST)
           && !strcmp(sorting + a->group, sorting + b->group);
}

/* Leaves the covers that the rows show, numbered in the sorted videos' order,
   which then is their file's. */
static void covers_place(struct video *videos)
{
    const struct video *first = NULL;   /* with the cover of those like it */
    for (uint32_t i = 0; i < made.hdr.count; i++)
    {
        struct video *v = &videos[i];
        const uint32_t found = v->cover;
        v->cover = 0;
        if (!found || (first && share_cover(first, v)))
            continue;
        const struct video_frame frame =
            ((struct video_frame *)core_get_data(made.found.handle))[found - 1];
        if (!room_put(&made.frames, &frame, sizeof(frame)))
        {
            made.full = true;
            continue;
        }
        first = v;
        v->cover = ++made.hdr.covers;
    }
}

/* Sorts and writes them. */
static bool videos_write(void)
{
    struct fw w;
    void *hashes = NULL, *videos = NULL, *frames = NULL;
    const size_t hashes_size = made.hdr.count * sizeof(uint64_t);
    const size_t videos_size = made.hdr.count * sizeof(struct video);
    made.hdr.text_size = made.hdr.count ? made.texts.used : 0;
    made.hdr.first = sortkey_get_first();
    if (made.hdr.count)
    {
        core_pin(made.texts.handle);
        core_pin(made.videos.handle);
        core_pin(made.hashes.handle);
        sorting = core_get_data(made.texts.handle);
        videos = core_get_data(made.videos.handle);
        hashes = core_get_data(made.hashes.handle);
        qsort_yielding(hashes, made.hdr.count, sizeof(uint64_t), cmp_hash);
        qsort_yielding(videos, made.hdr.count, sizeof(struct video),
                       cmp_video);
        covers_place(videos);
    }
    if (made.hdr.covers)
    {
        core_pin(made.frames.handle);
        frames = core_get_data(made.frames.handle);
        made.hdr.covers_hash = crc_32(frames, made.frames.used, 0xffffffff);
    }
    if (made.full)
    {
        const struct videos_header *const before = &made.before;
        made.hdr.lacks = before->version == VIDEOS_VERSION && before->lacks
                         && before->db_size == made.hdr.db_size
                         && before->db_mtime == made.hdr.db_mtime
                         ? LACKS_AGAIN : LACKS_ONCE;
    }
    const bool ok = fw_open(&w, VIDEOS_FILE, FW_CACHE, NULL, 0)
        && fw_put(&w, &made.hdr, sizeof(made.hdr))
        && (!videos || (fw_put(&w, hashes, hashes_size)
                        && fw_put(&w, videos, videos_size)
                        && fw_put(&w, sorting, made.hdr.text_size)))
        && (!frames || fw_put(&w, frames, made.frames.used));
    return fw_close(&w, ok);
}

bool video_library_end(bool loaded, bool whole, uint32_t db_size,
                       uint32_t db_mtime)
{
    made.hdr.db_size = db_size;
    made.hdr.db_mtime = db_mtime;
    made.hdr.whole = whole && !made.full;
    const bool written = loaded && videos_write();
    if (loaded && !written)
    {
        /* None rather than missing, as with the disk full: the import isn't
           made again at every boot for them. */
        made.hdr.count = made.hdr.text_size = 0;
        made.hdr.songs = made.hdr.whole = made.hdr.covers = 0;
        made.hdr.lacks = LACKS_NONE;
        whole_file_write(VIDEOS_FILE, &made.hdr, sizeof(made.hdr));
    }
    else if (!loaded && !itunesdb_exists())
        remove(VIDEOS_FILE);
    if (written && made.hdr.whole)
    {
        /* videos_write() pinned them */
        const int count = made.hdr.count;
        const struct video_list list = {
            .videos = count ? core_get_data(made.videos.handle) : NULL,
            .count = count,
            .text = count ? core_get_data(made.texts.handle) : NULL,
            .text_size = made.hdr.text_size,
        };
        video_places_sync(&list);
    }
    room_free(&made.hashes);
    room_free(&made.videos);
    room_free(&made.texts);
    room_free(&made.found);
    room_free(&made.frames);
    made.on = false;
    video_library_ready();
    return !loaded || !made.full;
}

int video_library_count(void)
{
    return listed;
}

bool video_library_ready(void)
{
    listed = covers = 0;
    uint32_t size, mtime;
    struct videos_header hdr;
    if (!itunesdb_stamp(&size, &mtime))
        return true;
    covers = -1;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ready = header_read(fd, &hdr);
    close(fd);
    if (ready)
    {
        listed = hdr.count;
        covers = hdr.covers;
        covers_hash = hdr.covers_hash;
    }
    return ready && hdr.lacks != LACKS_ONCE;
}

int video_library_covers(uint32_t *hash)
{
    *hash = covers_hash;
    return covers;
}

bool video_library_frames(struct video_frame *frames, int count)
{
    struct videos_header hdr;
    const int fd = open(VIDEOS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool ok = header_read(fd, &hdr) && hdr.covers == (uint32_t)count;
    if (ok)
    {
        const size_t size = count * sizeof(*frames);
        const off_t at = sizeof(hdr) + hdr.text_size
            + (off_t)hdr.count * (sizeof(uint64_t) + sizeof(struct video));
        ok = lseek(fd, at, SEEK_SET) == at
             && read(fd, frames, size) == (ssize_t)size
             && crc_32(frames, size, 0xffffffff) == hdr.covers_hash;
    }
    close(fd);
    return ok;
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
