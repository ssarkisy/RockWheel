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

/* The file: a header, then a struct video_place for each. */

#include "config.h"
#include <stdio.h>
#include <string.h>
#include "system.h"
#include "crc32.h"
#include "dir.h"
#include "file.h"
#include "rbpaths.h"
#include "file_write.h"
#include "itunesdb.h"
#include "video_library.h"
#include "video_places.h"

#define PLACES_MAGIC   0x50564252 /* "RBVP" */
#define PLACES_VERSION 1

struct places_header
{
    uint32_t magic;
    uint32_t version;
};

/* What a new file has of the old one's: a bit for each place there */
struct edit
{
    uint8_t drop[(VIDEO_PLACES_MOST + 7) / 8];
    uint8_t synced[(VIDEO_PLACES_MOST + 7) / 8];
};
#define BIT_IN(bits, i)  ((bits)[(i) / 8] & (1 << ((i) & 7)))
#define SET_BIT(bits, i) ((bits)[(i) / 8] |= 1 << ((i) & 7))

/* Read and matched so many at once */
#define BATCH 16

static uint32_t key_of(const char *path)
{
    return crc_32(path, strlen(path), 0xffffffff);
}

/* A video counts as begun from here on: one shorter than three times as long
   from a third of it, and one with only its pictures known as if they were 30 a
   second */
#define LEAST_MS       10000
#define LEAST_PICTURES 300
/* The player goes on from the key picture before a place, seldom more than 10 s
   before it: farther back than this only the user goes. */
#define BACK_MS        15000

static bool glanced(const struct video_place *place)
{
    return place->length ? place->ms < MIN(LEAST_MS, place->length / 3) :
           place->sample < MIN(LEAST_PICTURES, place->samples / 3);
}

static bool begun(const struct video_place *place)
{
    return place->sample > 0 && !glanced(place)
           && place->sample < (uint64_t)place->samples * 95 / 100;
}

/* Reads the next places, at most BATCH: how many, 0 at the end, -1 if the disk
   couldn't be read. */
static int batch_read(int fd, struct video_place *batch)
{
    const ssize_t got = read(fd, batch, BATCH * sizeof(*batch));
    return got < 0 ? -1 : (int)(got / sizeof(*batch));
}

/* Writes the file anew: the first, so many, then those of the old one, from its
   open fd (-1 for none), which it closes. */
static bool places_write(const struct video_place *first, int count, int fd,
                         const struct edit *edit)
{
    static const struct places_header header = { PLACES_MAGIC, PLACES_VERSION };
    struct video_place batch[BATCH];
    struct fw w;
    int at = 0, n = 0;
    bool ok = fw_open(&w, VIDEO_PLACES_FILE, FW_KEEP, NULL, 0)
              && fw_put(&w, &header, sizeof(header))
              && (!count || fw_put(&w, first, count * sizeof(*first)));
    while (ok && fd >= 0 && (n = batch_read(fd, batch)) > 0)
    {
        int kept = 0;
        for (int i = 0; i < n && at < VIDEO_PLACES_MOST; i++, at++)
        {
            if (BIT_IN(edit->drop, at) || count == VIDEO_PLACES_MOST)
                continue;
            if (BIT_IN(edit->synced, at))
                batch[i].synced = true;
            batch[kept++] = batch[i];
            count++;
        }
        ok = !kept || fw_put(&w, batch, kept * sizeof(*batch));
    }
    if (fd >= 0)
        close(fd);
    return fw_close(&w, ok && n >= 0);
}

/** The files of the player before this one, one a video **/

#define OLD_DIR   PLUGIN_APPS_DATA_DIR
#define OLD_NAME  "h264-resume-"
#define OLD_MAGIC 0x48323634u
#define OLD_MOST  24
#define OLD_PATH  (sizeof(OLD_DIR) + MAX_PATH)

struct old_record
{
    uint32_t magic, key;
    int32_t sample, samples;
};

/* The next of them in the folder; false after the last, or with errno set if
   the folder couldn't be read. */
static bool old_next(DIR *dir, char *path, size_t size, uint32_t *mtime)
{
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir)))
    {
        if (strncmp(entry->d_name, OLD_NAME, sizeof(OLD_NAME) - 1))
            continue;
        *mtime = dir_get_info(dir, entry).mtime;
        snprintf(path, size, OLD_DIR "/%s", entry->d_name);
        return true;
    }
    return false;
}

static void old_remove(void)
{
    char path[OLD_PATH];
    uint32_t mtime;
    bool more = true;
    /* one at a time: nothing is removed from a folder being read */
    while (more)
    {
        DIR *dir = opendir(OLD_DIR);
        more = dir && old_next(dir, path, sizeof(path), &mtime);
        if (dir)
            closedir(dir);
        more = more && remove(path) == 0;
    }
}

/* Makes the file of theirs, the last written first. False if they are left for
   another time: the disk couldn't be read, or the file written. The last time
   one that can't be read is no reason. */
static bool old_take(bool last)
{
    struct video_place places[OLD_MOST];
    uint32_t mtimes[OLD_MOST], mtime;
    char path[OLD_PATH];
    int count = 0;
    bool unread = false;
    errno = 0;
    DIR *dir = opendir(OLD_DIR);
    while (dir && old_next(dir, path, sizeof(path), &mtime))
    {
        struct old_record old;
        errno = 0;
        const int fd = open(path, O_RDONLY);
        const bool whole = fd >= 0 && read(fd, &old, sizeof(old)) == sizeof(old)
                           && old.magic == OLD_MAGIC;
        unread = unread || (!whole && !last && file_unread());
        if (fd >= 0)
            close(fd);
        int i = count;
        while (i > 0 && mtimes[i - 1] < mtime)
            i--;
        if (!whole || i == OLD_MOST)
            continue;
        count = MIN(count + 1, OLD_MOST);
        for (int k = count - 1; k > i; k--)
        {
            places[k] = places[k - 1];
            mtimes[k] = mtimes[k - 1];
        }
        places[i] = (struct video_place){
            .key = old.key, .sample = old.sample, .samples = old.samples
        };
        mtimes[i] = mtime;
    }
    unread = unread || file_unread();
    if (dir)
        closedir(dir);
    if (unread || (count > 0 && !places_write(places, count, -1, NULL)))
        return false;
    if (count > 0)
        old_remove();
    return true;
}

/** The file **/

/* Opens it at its first place. -1 without one, or, *unread, if the disk
   couldn't be read: then it isn't to be written anew. last: as old_take(). */
static int places_open(bool last, bool *unread)
{
    struct places_header header;
    errno = 0;
    int fd = open(VIDEO_PLACES_FILE, O_RDONLY);
    *unread = fd < 0 && (file_unread() || !old_take(last));
    if (*unread)
        return -1;
    if (fd < 0)
    {
        errno = 0;
        fd = open(VIDEO_PLACES_FILE, O_RDONLY);
    }
    if (fd >= 0 && (read(fd, &header, sizeof(header)) != sizeof(header)
                    || header.magic != PLACES_MAGIC
                    || header.version != PLACES_VERSION))
    {
        close(fd);
        fd = -1;
    }
    *unread = fd < 0 && file_unread();
    return fd;
}

/* The number of the path's place from the open file's first on: -1 for none,
   -2 if the disk couldn't be read. */
static int place_find(int fd, uint32_t key, struct video_place *place)
{
    struct video_place batch[BATCH];
    int at = 0, n;
    while ((n = batch_read(fd, batch)) > 0)
    {
        for (int i = 0; i < n; i++, at++)
        {
            if (batch[i].key == key)
            {
                *place = batch[i];
                return at;
            }
        }
    }
    return n < 0 ? -2 : -1;
}

uint32_t video_place_get(const char *path, uint32_t samples)
{
    struct video_place place;
    bool unread;
    const int fd = places_open(false, &unread);
    if (fd < 0)
        return 0;
    const bool found = place_find(fd, key_of(path), &place) >= 0;
    close(fd);
    return found && place.samples == samples && begun(&place) ? place.sample : 0;
}

/* Whether a glance leaves the place there: the same video's, and the user didn't
   go back to the start from it. */
static bool glance_leaves(const struct video_place *before,
                          const struct video_place *now)
{
    return now->sample > 0 && glanced(now) && before->samples == now->samples
           && video_place_ms(before, now->length) <= now->ms + BACK_MS;
}

void video_place_put(const char *path, const struct video_place *place)
{
    struct video_place now = *place, before;
    struct edit edit = { { 0 }, { 0 } };
    bool unread;
    int number = -1;
    now.key = key_of(path);
    now.synced = itunesdb_synced_path(path);
    const int fd = places_open(false, &unread);
    if (fd >= 0)
        number = place_find(fd, now.key, &before);
    /* as it is there, or not to be there and it isn't */
    const bool same = begun(&now)
        ? number == 0 && !memcmp(&before, &now, sizeof(now))
        : number == -1 || (number >= 0 && glance_leaves(&before, &now));
    if (unread || number == -2 || same
        || (fd >= 0 && lseek(fd, sizeof(struct places_header), SEEK_SET) < 0))
    {
        if (fd >= 0)
            close(fd);
        return;
    }
    if (number >= 0 && number < VIDEO_PLACES_MOST)
        SET_BIT(edit.drop, number);
    places_write(&now, begun(&now) ? 1 : 0, fd, &edit);
}

/** The lists **/

int video_places_read(struct video_place *places, int most)
{
    bool unread;
    const int fd = places_open(false, &unread);
    if (fd < 0)
        return 0;
    const ssize_t got = read(fd, places, most * sizeof(*places));
    close(fd);
    return got < 0 ? 0 : (int)(got / sizeof(*places));
}

/* Whether the place is of this video, not of another file its path had: their
   lengths, the player's and iTunesDB's, which may differ a little. */
static bool place_fits(const struct video_place *place, const struct video *v)
{
    const uint32_t a = place->length, b = v->length;
    return !a || !b || (a > b ? a - b : b - a) <= MAX(b / 16, 5000);
}

/* As video_places_match(), or with paths by the paths alone */
static void match(const struct video_place *places, int count,
                  const struct video_list *list, int *videos, bool paths)
{
    for (int k = 0; k < count; k++)
        videos[k] = -1;
    for (int i = 0; count > 0 && i < list->count; i++)
    {
        const struct video *v = &list->videos[i];
        const uint32_t key = key_of(video_text(list, v->path));
        for (int k = 0; k < count; k++)
        {
            if (places[k].key == key
                && (paths || (begun(&places[k]) && place_fits(&places[k], v))))
                videos[k] = i;
        }
    }
}

void video_places_match(const struct video_place *places, int count,
                        const struct video_list *list, int *videos)
{
    match(places, count, list, videos, false);
}

uint32_t video_place_ms(const struct video_place *place, uint32_t length)
{
    if (!length)
        length = place->length;
    const uint32_t ms = place->length || !place->samples ? place->ms :
                        (uint64_t)length * place->sample / place->samples;
    return length ? MIN(ms, length) : ms;
}

void video_places_sync(const struct video_list *list)
{
    struct video_place batch[BATCH];
    int videos[BATCH];
    struct edit edit = { { 0 }, { 0 } };
    bool unread, changed = false;
    int at = 0, n;
    const int fd = places_open(true, &unread);
    if (fd < 0)
        return;
    while ((n = batch_read(fd, batch)) > 0)
    {
        /* another file under a path is the player's to refuse, by its
           pictures: the lengths may differ for the same one */
        match(batch, n, list, videos, true);
        for (int i = 0; i < n && at < VIDEO_PLACES_MOST; i++, at++)
        {
            if (videos[i] < 0 && batch[i].synced)
                SET_BIT(edit.drop, at);
            else if (videos[i] >= 0 && !batch[i].synced)
                SET_BIT(edit.synced, at);
            else
                continue;
            changed = true;
        }
    }
    if (changed && n == 0
        && lseek(fd, sizeof(struct places_header), SEEK_SET) >= 0)
        places_write(NULL, 0, fd, &edit);
    else
        close(fd);
    /* what a cut left of them as they were taken */
    old_remove();
}
