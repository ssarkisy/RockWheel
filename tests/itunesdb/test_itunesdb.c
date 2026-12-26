/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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

/* iTunesDB and ArtworkDB read as after a sync: the tracks as db_load() has
   them, the whole import (itunesdb_import_tracks()) with its playlists, its
   index of covers and its records of the tracks' tags, then the iPod's name.
   Each of make_itunesdb.py's cases is an iPod's folder, read in a process of
   its own, so that each starts as at boot and a crash or a hang is that
   case's. The import lists the videos too, as the classic's does. A case must
   give what its "expect" says, and every one, whole or
   damaged, must pass without a sanitizer error and within its time. */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "ata_idle_notify.h"
#include "file.h"
#include "dir.h"
#include "mv.h"
#include "core_alloc.h"
#include "rbunicode.h"
#include "string-extra.h"
#include "pathfuncs.h"
#include "settings.h"
#include "misc.h"
#include "applimits.h"
#include "rbpaths.h"
#include "tagcache.h"
#include <ctype.h>
#include <errno.h>
#include "logf.h"
#include "lcd.h"
#include "metadata.h"
#include "fixedpoint.h"
/* The tests are built as the iPod Video by default, which may have no list of
   videos. */
#ifndef HAVE_VIDEOS_MENU
#define HAVE_VIDEOS_MENU
#endif
#include "itunesdb.h"
#include "synced_covers.h"
#include "health_log.h"
#include "crc32.h"
#include "sortkey.h"
#include "skin_engine/cover_palette.h"
#include "skin_engine/skin_engine.h"
#include "album_header.h"
#include "list_covers.h"
#include "skin_engine/menu_cover.h"
#include "smart_playlists.h"
#include "library_playlists.h"
#include "check.h"
#include "stubs.h"

/* itunesdb.c's core_alloc() is refused at from bytes and up while refused is
   set, as with the memory short, until the room an import asks for
   (itunesdb_import_tracks(), itunesdb_import(), itunesdb_import_playlists())
   is given, if gives. With images set only the covers' images (read_images())
   are refused, and with lists set only the room for the old list of playlists
   (load_old_playlists()). */
static struct {
    bool refused;
    size_t from;
    bool images;
    bool lists;
    bool gives;
    int asked;      /* the times the import asked */
} short_mem;
static int short_core_alloc(size_t size);
#define core_alloc(size) short_core_alloc(size)
/* video_library.c's memory refused, but for its first allocs, and its list
   not written whole, as with the disk full, though a file of the header alone
   is */
static struct {
    bool no_memory, no_room;
    int allocs;
} videos_fail;

/* The iPod's file offsets have 32 bits (firmware/libc/include/sys/types.h),
   so itunesdb.c's own arithmetic on them wraps as it does there, and a length
   that leads back to an earlier record does so here too. The headers above
   are read with the Mac's 64. */
#define off_t int32_t
#include "itunesdb.c"
#undef core_alloc
#define itunesdb_import_alloc(size) \
    (videos_fail.no_memory && videos_fail.allocs-- <= 0 \
     ? -1 : itunesdb_import_alloc(size))
#define fw_close(w, ok) fw_close(w, (ok) && !videos_fail.no_room)
#define cmp_hash cmp_video_hash /* itunesdb.c has its own */
#include "video_library.c"
#undef cmp_hash
#undef fw_close
#undef itunesdb_import_alloc
#undef off_t

/* metadata.c's, by the names the list asks about */
unsigned int probe_file_format(const char *filename)
{
    const char *dot = strrchr(filename, '.');
    return dot && (!strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".m4a")) ?
           AFMT_MP4_AAC : AFMT_UNKNOWN;
}

/* the room load_old_playlists() asks for, by the capacities it sets first */
static size_t old_lists_room(void)
{
    const int fd = open(PLAYLISTS_FILE, O_RDONLY);
    const long bytes = fd >= 0 ? (long)ffilesize(fd) : 0;
    if (fd >= 0)
        close(fd);
    return pls.written_capacity * sizeof(uint64_t)
           + pls.capacity * (sizeof(struct old_playlist) + sizeof(uint32_t))
           + bytes + 1;
}

static int short_core_alloc(size_t size)
{
    /* a count of images, and the byte that keeps the size from being 0 */
    const bool images = size > 1
                        && (size - 1) % sizeof(struct art_image) == 0
                        && (size - 1) / sizeof(struct art_image) <= 16;
    const bool lists = short_mem.lists && pls.handle <= 0
                       && pls.written_capacity > 0 && size == old_lists_room();
    if (short_mem.refused && size >= short_mem.from
        && (!short_mem.images || images) && (!short_mem.lists || lists))
        return -1;
    return core_alloc(size);
}

/* the Mac's folders from here on, for the cases' list */
#undef dirent
#undef opendir
#undef readdir
#undef closedir
#undef mkdir

/* The most CPU time a case may take (check_time_limit()): a loop spends it,
   and the load of other processes doesn't. Past it the case prints where it
   was and ends; the parent kills one still there at twice the time, which is
   then a timeout, or a check's failure if one was logged before. */
#define CASE_CPU_SECONDS 5
#define TIMED_OUT        CHECK_TIMED_OUT /* a case's exit status then */
/* the cases read at once */
#define JOBS 8

/* how a case failed, as "known" names it */
enum outcome { PASSED, CHECK_FAILED, TIMEOUT, CRASHED, NOT_RUN };
static const char *const outcome_names[] = {
    "passed", "check", "timeout", "crash", "not run"
};

#define WANT_PATHS 4
#define WANT_PLAYLISTS 4
#define WANT_META 4
/* the "notes" lines, and the most text one has */
#define WANT_NOTES 4
#define NOTES_TEXT 1024
#define WANT_COVERS 16
#define WANT_LARGES 8
/* a "meta" line's fields: the path, title, artist, album, album artist,
   year, plays and rating */
#define META_FIELDS 8
/* a case's expectations, -1 or "" for none */
static struct {
    int tracks, loaded, complete, paths, covers, shows, videos;
    int absent[4], nabsent;
    char name[256];
    struct {
        char file[MAX_PATH];
        char paths[WANT_PATHS][MAX_PATH];
        int count;
    } playlists[WANT_PLAYLISTS];
    int nplaylists;
    char unwritten[WANT_PLAYLISTS][MAX_PATH];
    int nunwritten;
    char meta[WANT_META][META_FIELDS][MAX_PATH];
    int nmeta;
    struct {
        char path[MAX_PATH], text[NOTES_TEXT];
    } notes[WANT_NOTES];
    int nnotes;
    /* the database in memory at the import; the tracks with a record of
       their tags or none, and their digests for the next import, "0" for
       not known, "1" for known (TAGS_PENDING) */
    int ram;
    char record[WANT_PATHS][MAX_PATH], norecord[WANT_PATHS][MAX_PATH];
    int nrecord, nnorecord;
    char digest[WANT_PATHS][MAX_PATH];
    int digest_known[WANT_PATHS], ndigest;
    struct {
        int video, format, offset, x, y, w, h, reads;
    } video_covers[WANT_COVERS];
    int nvideo_covers;
    struct { char path[MAX_PATH]; int x, y, w, h; } larges[WANT_LARGES];
    int nlarges;
    int known;          /* the outcome of a failure left as it is, or 0 */
    char why[512];
} want;

static void read_expect(const char *dir)
{
    char path[MAX_PATH * 2], line[2048];
    memset(&want, 0, sizeof(want));
    want.tracks = want.loaded = want.complete = want.paths = want.covers
        = want.shows = want.videos = -1;
    snprintf(path, sizeof(path), "%s/expect", dir);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\n")] = '\0';
        char *arg = strchr(line, ' ');
        if (arg)
            *arg++ = '\0';
        else
            arg = line + strlen(line);
        if (!strcmp(line, "tracks"))
            want.tracks = atoi(arg);
        else if (!strcmp(line, "loaded"))
            want.loaded = atoi(arg);
        else if (!strcmp(line, "complete"))
            want.complete = atoi(arg);
        else if (!strcmp(line, "paths"))
            want.paths = atoi(arg);
        else if (!strcmp(line, "covers"))
            want.covers = atoi(arg);
        else if (!strcmp(line, "shows"))
            want.shows = atoi(arg);
        else if (!strcmp(line, "videos"))
            want.videos = atoi(arg);
        else if (!strcmp(line, "absent") && want.nabsent < 4)
            want.absent[want.nabsent++] = atoi(arg);
        else if (!strcmp(line, "name"))
            snprintf(want.name, sizeof(want.name), "%s", arg);
        else if (!strcmp(line, "known"))
        {
            /* "<outcome> <why>" */
            char *why = strchr(arg, ' ');
            if (why)
                *why++ = '\0';
            for (int i = CHECK_FAILED; i < NOT_RUN; i++)
            {
                if (!strcmp(arg, outcome_names[i]))
                    want.known = i;
            }
            snprintf(want.why, sizeof(want.why), "%s", why ? why : "");
        }
        else if (!strcmp(line, "playlist") && want.nplaylists < WANT_PLAYLISTS)
        {
            /* "<file>\t<song>\t<song>…", the songs in their order */
            typeof(want.playlists[0]) *pl = &want.playlists[want.nplaylists++];
            char *field = strtok(arg, "\t");
            snprintf(pl->file, MAX_PATH, "%s", field ? field : "");
            while ((field = strtok(NULL, "\t")) && pl->count < WANT_PATHS)
                snprintf(pl->paths[pl->count++], MAX_PATH, "%s", field);
        }
        else if (!strcmp(line, "notes") && want.nnotes < WANT_NOTES)
        {
            /* "<path>\t<text>" */
            char *text = strchr(arg, '\t');
            if (text)
                *text++ = '\0';
            typeof(want.notes[0]) *n = &want.notes[want.nnotes++];
            snprintf(n->path, sizeof(n->path), "%s", arg);
            snprintf(n->text, sizeof(n->text), "%s", text ? text : "");
        }
        else if (!strcmp(line, "unwritten") && want.nunwritten < WANT_PLAYLISTS)
            snprintf(want.unwritten[want.nunwritten++], MAX_PATH, "%s", arg);
        else if (!strcmp(line, "ram"))
            want.ram = atoi(arg);
        else if (!strcmp(line, "record") && want.nrecord < WANT_PATHS)
            snprintf(want.record[want.nrecord++], MAX_PATH, "%s", arg);
        else if (!strcmp(line, "norecord") && want.nnorecord < WANT_PATHS)
            snprintf(want.norecord[want.nnorecord++], MAX_PATH, "%s", arg);
        else if (!strcmp(line, "digest") && want.ndigest < WANT_PATHS)
        {
            /* "<path> <0|1>" */
            char *known = strrchr(arg, ' ');
            if (known)
                *known++ = '\0';
            want.digest_known[want.ndigest] = known ? atoi(known) : -1;
            snprintf(want.digest[want.ndigest++], MAX_PATH, "%s", arg);
        }
        else if (!strcmp(line, "video-cover")
                 && want.nvideo_covers < WANT_COVERS)
        {
            typeof(want.video_covers[0]) *c =
                &want.video_covers[want.nvideo_covers++];
            if (sscanf(arg, "%d %d %d %d %d %d %d %d", &c->video, &c->format,
                       &c->offset, &c->x, &c->y, &c->w, &c->h, &c->reads) != 8)
                exit(2);
        }
        else if (!strcmp(line, "large") && want.nlarges < WANT_LARGES)
        {
            typeof(want.larges[0]) *l = &want.larges[want.nlarges++];
            char *at = strchr(arg, '\t');
            if (!at || sscanf(at, "%d %d %d %d", &l->x, &l->y, &l->w, &l->h)
                       != 4)
                exit(2);
            snprintf(l->path, sizeof(l->path), "%.*s", (int)(at - arg), arg);
        }
        else if (!strcmp(line, "meta") && want.nmeta < WANT_META)
        {
            /* "<path>\t<title>\t…", a field "" where a tag is none */
            char *rest = arg;
            for (int k = 0; k < META_FIELDS; k++)
            {
                const char *field = rest ? strsep(&rest, "\t") : "";
                snprintf(want.meta[want.nmeta][k], MAX_PATH, "%s", field);
            }
            want.nmeta++;
        }
    }
    fclose(f);
}

/* Checks the digest the import wrote for the track at path for the next
   import (write_tags_pending()) against "digest"'s, -1 for none. */
static void check_digest(int n)
{
    const uint64_t hash = itunesdb_path_hash(want.digest[n]);
    int got = -1;
    const int fd = open(TAGS_PENDING, O_RDONLY);
    struct tags_header hdr;
    struct tags_entry e;
    if (fd >= 0 && read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == TAGS_MAGIC && hdr.version == TAGS_VERSION)
    {
        while (read(fd, &e, sizeof(e)) == sizeof(e))
        {
            if (e.hash == hash)
                got = e.digest != 0;
        }
    }
    if (fd >= 0)
        close(fd);
    CHECK_EQ(got, want.digest_known[n]);
    if (got != want.digest_known[n])
        fprintf(stderr, "digest of %s: %d, not %d\n", want.digest[n], got,
                want.digest_known[n]);
}

/* Checks a written playlist's songs, in its order, against those expected. */
static void check_playlist(int n)
{
    char path[MAX_PATH * 2], line[MAX_PATH];
    FILE *f = fopen(simfs_path(want.playlists[n].file, path, sizeof(path)), "r");
    CHECK(f != NULL);
    if (!f)
        return;
    int songs = 0;
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\n")] = '\0';
        if (line[0] == '#' || line[0] == '\0')
            continue;
        if (songs < want.playlists[n].count)
            CHECK(!strcmp(line, want.playlists[n].paths[songs]));
        songs++;
    }
    fclose(f);
    CHECK_EQ(songs, want.playlists[n].count);
}

/* Checks that no playlist was written as this file. */
static void check_unwritten(int n)
{
    char path[MAX_PATH * 2];
    FILE *f = fopen(simfs_path(want.unwritten[n], path, sizeof(path)), "r");
    CHECK(f == NULL);
    if (f)
        fclose(f);
}

/* What the import's records give for the track at path, as a "meta" line's
   fields; false for none. */
static bool track_meta(const char *path, char fields[META_FIELDS][MAX_PATH])
{
    static struct mp3entry id3;
    struct tagcache_runtime rt;
    long date, added;
    memset(&rt, 0, sizeof(rt));
    if (!itunesdb_get_metadata(itunesdb_path_hash(path), &id3, &rt, &date,
                               &added))
        return false;
    const char *const tags[] = { id3.title, id3.artist, id3.album,
                                 id3.albumartist };
    snprintf(fields[0], MAX_PATH, "%s", path);
    for (int k = 0; k < 4; k++)
        snprintf(fields[1 + k], MAX_PATH, "%s", tags[k] ? tags[k] : "");
    snprintf(fields[5], MAX_PATH, "%d", (int)id3.year);
    snprintf(fields[6], MAX_PATH, "%ld", (long)rt.playcount);
    snprintf(fields[7], MAX_PATH, "%ld", (long)rt.rating);
    return true;
}

static void check_meta(int n)
{
    static char got[META_FIELDS][MAX_PATH];
    const bool found = track_meta(want.meta[n][0], got);
    CHECK(found);
    for (int k = 1; found && k < META_FIELDS; k++)
    {
        CHECK(!strcmp(got[k], want.meta[n][k]));
        if (strcmp(got[k], want.meta[n][k]))
            fprintf(stderr, "    %s, field %d: \"%s\", not \"%s\"\n",
                    want.meta[n][0], k, got[k], want.meta[n][k]);
    }
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static struct track *track_by_id(uint32_t id)
{
    for (int i = 0; i < db.count; i++)
    {
        if (db.tracks[i].id == id)
            return &db.tracks[i];
    }
    return NULL;
}

/* Checks the fields of make_itunesdb.py's tracks, as read_track() has them. */
static void check_whole_tracks(void)
{
    struct track *a = track_by_id(101), *b = track_by_id(102);
    struct track *c = track_by_id(103), *d = track_by_id(104);
    CHECK(a && b && c && d);
    if (!a || !b || !c || !d)
        return;
    CHECK(!strcmp(db.pool + a->path, "/iPod_Control/Music/F01/AAAA.mp3"));
    CHECK_EQ(a->st.hash, itunesdb_path_hash("/iPod_Control/Music/F01/AAAA.mp3"));
    CHECK_EQ(a->st.rating, 80);
    CHECK_EQ(a->st.playcount, 3);
    CHECK_EQ(b->st.playcount, 12);
    /* the year alone, as the date is of another year */
    CHECK_EQ(a->released, 1969);
    CHECK_EQ(a->dbid, 0x1000 + 101);
    CHECK_EQ(a->art, 201);
    CHECK_EQ(c->art, 202);
    /* one album, by its name and the album's artist; and another */
    CHECK(a->album != 0 && a->album == b->album);
    CHECK(c->album != 0 && c->album != a->album);
    /* a podcast, with its place kept and its mark from the Mac */
    CHECK(d->st.flags & ITUNESDB_PODCAST);
    CHECK(d->st.flags & ITUNESDB_REMEMBERS_PLACE);
    CHECK(d->st.flags & ITUNESDB_SKIP_SHUFFLE);
    CHECK_EQ(d->st.played, 2);
    CHECK_EQ(d->bookmark, 61000);
}

/* The flags the import wrote of make_itunesdb.py's tracks: 102 and 103 part
   of a compilation (mhit+30), the others not, and 102 with its album artist
   given (mhod 22), 103 without. Then the file as an older version left it,
   3 without the compilations, 4 without their album artists: its flags and
   marks are read meanwhile, the import is due, and that import's file is of
   this version, with the marks and the one the iPod gave the podcast. */
static void check_whole_flags(void)
{
    static const char single[] = "/iPod_Control/Music/F02/AAAC.m4a";
    static const char song[] = "/iPod_Control/Music/F01/AAAA.mp3";
    static const char given[] = "/iPod_Control/Music/F01/AAAB.m4a";
    static const char episode[] = "/iPod_Control/Music/F03/AAAD.mp3";
    CHECK(itunesdb_track_flags(single) & ITUNESDB_COMPILATION);
    CHECK(!(itunesdb_track_flags(single) & ITUNESDB_ALBUMARTIST));
    CHECK(itunesdb_track_flags(given)
          == (ITUNESDB_COMPILATION | ITUNESDB_ALBUMARTIST));
    CHECK(!itunesdb_track_flags(song));
    CHECK(!(itunesdb_track_flags(episode) & ITUNESDB_COMPILATION));
    CHECK(itunesdb_track_flags(episode) & ITUNESDB_PODCAST);
    CHECK(itunesdb_flags_ready());

    static const struct { int version; unsigned lost; } older[] = {
        { FLAGS_VERSION_3, ITUNESDB_COMPILATION | ITUNESDB_ALBUMARTIST },
        { FLAGS_VERSION_4, ITUNESDB_ALBUMARTIST },
    };
    for (size_t v = 0; v < ARRAYLEN(older); v++)
    {
        struct flags_header h;
        struct flags_entry e[8];
        int fd = open(FLAGS_FILE, O_RDWR);
        CHECK(fd >= 0);
        if (fd < 0)
            return;
        const ssize_t got = read(fd, &h, sizeof(h));
        CHECK(got == sizeof(h) && h.version == FLAGS_VERSION && h.count >= 3
              && h.count <= ARRAYLEN(e));
        const ssize_t size = (ssize_t)MIN(h.count, ARRAYLEN(e)) * sizeof(*e);
        CHECK(read(fd, e, size) == size);
        h.version = older[v].version;
        for (uint32_t i = 0; i < h.count && i < ARRAYLEN(e); i++)
            e[i].flags &= ~older[v].lost;
        lseek(fd, 0, SEEK_SET);
        CHECK(write(fd, &h, sizeof(h)) == sizeof(h)
              && write(fd, e, size) == size);
        close(fd);
        forget_index(&flags_index);

        CHECK(!itunesdb_flags_ready());
        CHECK(!itunesdb_load_tracks());
        CHECK(itunesdb_track_flags(episode) & ITUNESDB_PODCAST);
        CHECK(!(itunesdb_track_flags(single) & ITUNESDB_COMPILATION)
              == !!(older[v].lost & ITUNESDB_COMPILATION));
        CHECK(!(itunesdb_track_flags(given) & ITUNESDB_ALBUMARTIST));
        const bool unplayed = itunesdb_track_flags(episode) & ITUNESDB_UNPLAYED;
        CHECK(itunesdb_set_unplayed(episode, !unplayed));

        volatile int done = 0, total = 0;
        itunesdb_import_tracks(false, NULL, &done, &total);
        CHECK(itunesdb_flags_ready());
        CHECK(itunesdb_track_flags(single) & ITUNESDB_COMPILATION);
        CHECK(itunesdb_track_flags(given)
              == (ITUNESDB_COMPILATION | ITUNESDB_ALBUMARTIST));
        CHECK(itunesdb_track_flags(episode) & ITUNESDB_PODCAST);
        CHECK(!(itunesdb_track_flags(episode) & ITUNESDB_UNPLAYED) == unplayed);
    }
}

static bool give_room(void)
{
    short_mem.asked++;
    if (!short_mem.gives)
        return false;
    short_mem.refused = false;
    return true;
}

/* the files a sync's import writes, as they are */
static const char *const import_files[] = {
    FLAGS_FILE, GAINS_FILE, NOTES_FILE, TAGCACHE_SORT_FINDER, PLAYLISTS_FILE,
    PENDING_FILE, "/Playlists/Road Trip.m3u8", "/Playlists/Loved.m3u8"
};
#define IMPORT_FILE_MAX 65536

static long file_bytes(const char *path, unsigned char *buf)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    const long n = read(fd, buf, IMPORT_FILE_MAX);
    close(fd);
    return n;
}

static uint32_t art_file_version(void)
{
    struct art_header h = { 0 };
    const int fd = open(ART_FILE, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, &h, sizeof(h)) != sizeof(h) || h.magic != ART_MAGIC)
            h.version = 0;
        close(fd);
    }
    return h.version;
}

/* After a sync's import, the same imported again with no memory for
   iTunesDB's songs, none given, leaves its files as they were and the index of
   the covers due, not gone; with the memory given at the first ask, it goes
   through. */
static void check_memory(void)
{
    static unsigned char before[ARRAYLEN(import_files)][IMPORT_FILE_MAX];
    static unsigned char after[IMPORT_FILE_MAX];
    long sizes[ARRAYLEN(import_files)];
    for (size_t i = 0; i < ARRAYLEN(import_files); i++)
    {
        sizes[i] = file_bytes(import_files[i], before[i]);
        CHECK(sizes[i] > 0);
    }
    CHECK_EQ(art_file_version(), ART_VERSION);
    volatile int done = 0, total = 0;
    short_mem.refused = true;
    short_mem.from = 64;
    short_mem.gives = false;
    short_mem.asked = 0;
    CHECK_EQ(itunesdb_import_tracks(true, give_room, &done, &total), 0);
    short_mem.refused = false;
    CHECK(short_mem.asked > 0);
    CHECK(!itunesdb_covers_short());
    for (size_t i = 0; i < ARRAYLEN(import_files); i++)
    {
        const long n = file_bytes(import_files[i], after);
        CHECK(n == sizes[i] && !memcmp(after, before[i], n));
        if (n != sizes[i] || memcmp(after, before[i], n))
            fprintf(stderr, "    %s changed\n", import_files[i]);
    }
    CHECK_EQ(art_file_version(), ART_VERSION | ART_DUE);

    short_mem.refused = true;
    short_mem.gives = true;
    short_mem.asked = 0;
    CHECK_EQ(itunesdb_import_tracks(true, give_room, &done, &total), 4);
    short_mem.refused = false;
    CHECK_EQ(short_mem.asked, 1);
    CHECK(!itunesdb_covers_short());
    CHECK_EQ(art_file_version(), ART_VERSION);
    CHECK_EQ(itunesdb_art_count(), 3);
    for (size_t i = 0; i < ARRAYLEN(import_files); i++)
        CHECK(file_bytes(import_files[i], after) > 0);

    /* With no memory for the covers' images alone, the songs are imported
       and the index left due for the next import, by a sync's given memory
       that had none to give. It goes after an import without a sync's tables,
       given memory or not, or a sync's given none, which would only try again
       at every boot. */
    short_mem.refused = true;
    short_mem.images = true;
    short_mem.gives = false;
    short_mem.asked = 0;
    CHECK_EQ(itunesdb_import_tracks(true, give_room, &done, &total), 4);
    CHECK(short_mem.asked > 0);
    CHECK(itunesdb_covers_short());
    CHECK_EQ(art_file_version(), ART_VERSION | ART_DUE);
    short_mem.asked = 0;
    CHECK_EQ(itunesdb_import_tracks(false, give_room, &done, &total),
             4);
    CHECK(short_mem.asked > 0);
    CHECK(!itunesdb_covers_short());
    CHECK_EQ(art_file_version(), 0);
    short_mem.refused = false;
    CHECK_EQ(itunesdb_import_tracks(true, NULL, &done, &total), 4);
    CHECK_EQ(art_file_version(), ART_VERSION);
    short_mem.refused = true;
    CHECK_EQ(itunesdb_import_tracks(true, NULL, &done, &total), 4);
    CHECK(!itunesdb_covers_short());
    CHECK_EQ(art_file_version(), 0);
    short_mem.refused = false;
    short_mem.images = false;
    CHECK_EQ(itunesdb_import_tracks(true, NULL, &done, &total), 4);
    CHECK_EQ(art_file_version(), ART_VERSION);

    /* The counts of that import, with no memory for its pending file: given
       none, it isn't imported and the file is kept for the next; given, it
       goes through. */
    struct itunesdb_import_parts parts;
    CHECK(file_exists(PENDING_FILE));
    short_mem.refused = true;
    short_mem.gives = false;
    short_mem.asked = 0;
    itunesdb_import(give_room);
    short_mem.refused = false;
    itunesdb_import_parts(&parts);
    CHECK(short_mem.asked > 0);
    CHECK_EQ(parts.kind, ITUNESDB_IMPORT_NONE);
    CHECK(file_exists(PENDING_FILE));
    short_mem.refused = true;
    short_mem.gives = true;
    short_mem.asked = 0;
    itunesdb_import(give_room);
    short_mem.refused = false;
    itunesdb_import_parts(&parts);
    CHECK_EQ(short_mem.asked, 1);
    CHECK(parts.kind != ITUNESDB_IMPORT_NONE);

    /* The boot's pass of the playlists asks for the memory at its last try
       only; the tries before it wait out the menus' moment. */
    short_mem.refused = true;
    short_mem.gives = false;
    short_mem.asked = 0;
    itunesdb_import_playlists(give_room, &done, &total);
    CHECK_EQ(short_mem.asked, 1);
    remove("/Playlists/Road Trip.m3u8");
    short_mem.refused = true;
    short_mem.gives = true;
    short_mem.asked = 0;
    itunesdb_import_playlists(give_room, &done, &total);
    short_mem.refused = false;
    CHECK_EQ(short_mem.asked, 1);
    CHECK(file_bytes("/Playlists/Road Trip.m3u8", after) > 0);
    /* With no room for the old list alone (write_playlists()), it is tried
       again the same way and given memory at its last try. */
    remove("/Playlists/Road Trip.m3u8");
    short_mem.refused = true;
    short_mem.lists = true;
    short_mem.gives = true;
    short_mem.asked = 0;
    itunesdb_import_playlists(give_room, &done, &total);
    short_mem.refused = false;
    short_mem.lists = false;
    CHECK_EQ(short_mem.asked, 1);
    CHECK(file_bytes("/Playlists/Road Trip.m3u8", after) > 0);
}

static struct video_list *videos_load(void)
{
    static uint32_t buf[4096];
    static struct video_list list;
    video_library_load(&list, buf, sizeof(buf));
    return &list;
}

static int videos_listed(void)
{
    return videos_load()->count;
}

/* The whole list a sync's import made, by the imports after it. */
static void check_videos(void)
{
    struct state_header h = { STATE_MAGIC, STATE_VERSION };
    volatile int done = 0, total = 0;
    /* no list before: the database may have them as songs */
    CHECK(video_library_songs_left());

    /* The next import knows of none left only by a whole list of the iTunesDB
       that the last import went through. */
    for (int older = 0; older < 2; older++)
    {
        video_library_songs_out();
        CHECK(itunesdb_stamp(&h.db_size, &h.db_mtime));
        h.db_mtime -= older;
        CHECK(whole_file_write(STATE_FILE, &h, sizeof(h)));
        itunesdb_import_tracks(true, NULL, &done, &total);
        CHECK_EQ(video_library_songs_left(), older);
        CHECK_EQ(videos_listed(), 3);
    }

    /* With no memory for it or no room on the disk it is there with none, and
       not whole: the import after it can't go by it. For the memory it is made
       once more, at the next boot, and at once after a sync's import that was
       given all there was. */
    h.db_mtime++;
    CHECK(whole_file_write(STATE_FILE, &h, sizeof(h)));
    /* Nor do the places of videos it lacks go, until one is whole. */
    static const char *const gone = "/iPod_Control/Music/F99/GONE.m4v";
    const struct video_place place = { .sample = 50, .samples = 100 };
    const struct video_list *const list = videos_load();
    char there[MAX_PATH];
    strlcpy(there, video_text(list, list->videos[1].path), sizeof(there));
    video_place_put(there, &place);
    for (int i = 0; i < 2; i++)
    {
        video_place_put(gone, &place);
        videos_fail.no_memory = i == 0;
        videos_fail.no_room = i == 1;
        for (int again = 0; again < 3; again++)
        {
            CHECK_EQ(itunesdb_import_tracks(true, again == 2 ? give_room : NULL,
                                            &done, &total), 7);
            CHECK_EQ(video_library_ready(), i == 1 || again > 0);
            CHECK_EQ(itunesdb_covers_short(), i == 0 && again == 2);
            CHECK_EQ(videos_listed(), 0);
            CHECK(!video_library_songs_left());
            CHECK_EQ(video_place_get(gone, 100), 50);
        }
        videos_fail.no_memory = videos_fail.no_room = false;
        itunesdb_import_tracks(true, NULL, &done, &total);
        CHECK_EQ(video_place_get(gone, 100), 0);
        CHECK_EQ(video_place_get(there, 100), 50);
        CHECK_EQ(videos_listed(), 3);
        CHECK(video_library_songs_left());
        video_library_songs_out();
    }
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* synced_covers.c's, of the folder set aside as a case has it */
static bool aside_there(void)
{
    return file_exists(ASIDE_ARTWORKDB);
}

bool synced_covers_aside(void)
{
    return aside_there();
}

void synced_covers_aside_unused(void)
{
    remove(ASIDE_ARTWORKDB);
}
#endif

/* Whether the frame's picture reads, whole: all of its pixels, and none of
   the padding round them. */
static bool cover_reads(const struct video_frame *f)
{
    static unsigned char room[ITUNESDB_VIDEO_ROOM]
        __attribute__((aligned(64)));
    const fb_data *const p = itunesdb_video_picture(f, room);
    for (int y = 0; p && y < f->h; y++)
    {
        for (int x = 0; x < f->w; x++)
            CHECK_EQ(p[y * f->pitch + x], 0x3000 + ((f->y + y) >> 3));
    }
    return p;
}

/* The iPod's frames: the index's, square, and a row of the larger one's */
#ifdef IPOD_COLOR
#define INDEX_SIDE  140
#define LARGE_PITCH 176
#else
#define INDEX_SIDE  200
#define LARGE_PITCH 320
#endif

#ifdef ITUNESDB_ART_SHAPE
/* What the slideshow and the pane make of that cover, whose picture as loaded
   is at pixels: shrunk in place as into another room; and the index's frame,
   from the disk and from memory, without its padding. */
static void check_shape(const char *path, const struct itunesdb_art *art,
                        struct itunesdb_large_art large, fb_data *pixels)
{
    static fb_data apart[LARGE_PIXELS], box[96 * 96], frame[200 * 200];
    const int fw = large.width, fh = large.height;
    int w, h;
    itunesdb_art_shape(path, art, &w, &h);
    CHECK_EQ(w, MIN(fw, 240));
    CHECK_EQ(h, fw > 240 ? fh * 240 / fw : fh);
    if (fw > 240)
        scale_frame(pixels, fw, fh, apart, w, h, false);
    else
        memcpy(apart, pixels, w * h * sizeof(fb_data));
    itunesdb_shrink_large_art(&large, pixels);
    CHECK_EQ(large.width, w);
    CHECK_EQ(large.height, h);
    CHECK(!memcmp(apart, pixels, w * h * sizeof(fb_data)));
    CHECK_EQ(itunesdb_load_art_rows(art, 0, 200, frame), sizeof(frame));
    for (int k = 0; k < 2; k++)
    {
        struct bitmap bm = { .width = 96, .height = 96, .data = (void *)box };
        const struct bitmap src = { .width = 200, .height = 200,
                                    .data = (void *)frame };
        CHECK((k ? itunesdb_scale_art_picture(&src, w, h, &bm,
                                              sizeof(bm) + sizeof(box))
                 : itunesdb_load_art_picture(art, w, h, &bm,
                                             sizeof(bm) + sizeof(box))) > 0);
        CHECK_EQ(MAX(bm.width, bm.height), 96);
        CHECK(abs(bm.width * h - bm.height * w) <= MAX(w, h) / 2);
        for (int i = 0; i < bm.width * bm.height; i++)
            CHECK_EQ(box[i] & 0xffe0, 0x3000);  /* of no white */
    }
}

/* Of any picture as Finder fits it into both frames, the part of the 200 px
   one that is taken has none of its padding. */
static void check_middle(void)
{
    static const fb_data frame[200 * 200];
    check_case = "the frame's middle";
    for (int a = 100; a <= 1000; a++)
        for (int k = 0; k < 2; k++)
        {
            /* the longer side 1000 */
            const int pw = k ? a : 1000, ph = k ? 1000 : a;
            const int by = MAX(pw * 3, ph * 4);     /* into 320x240 */
            int w = (pw * 960 * 2 + by) / (2 * by);
            int h = (ph * 960 * 2 + by) / (2 * by);
            const int iw = MAX((pw + 2) / 5, 1), ih = MAX((ph + 2) / 5, 1);
            const int x = (200 - iw) / 2, y = (200 - ih) / 2;
            large_shape(&w, &h);
            int fw = 200, fh = 200;
            const int at = frame_middle(frame, w, h, &fw, &fh) - frame;
            const bool in = at % 200 >= x && at % 200 + fw <= x + iw
                            && at / 200 >= y && at / 200 + fh <= y + ih;
            CHECK(in && fw >= iw - 2 && fh >= ih - 2);
        }
}
#endif

/* The larger frame of a song's cover, against "large"'s: its picture, whole
   and alone, and its band by band as a car takes it; and the index's own
   frame, there whatever its shape. The photo's comes turned upright, a
   quarter clockwise: its rows as stored are columns, the first at the
   right. */
static void check_large(int n)
{
    static fb_data pixels[LARGE_PIXELS], band[LARGE_PIXELS];
    const typeof(want.larges[0]) *l = &want.larges[n];
    struct itunesdb_large_art large;
    struct itunesdb_art art;
    CHECK(itunesdb_find_art(l->path, &art));
    CHECK_EQ(art.width, INDEX_SIDE);
    CHECK_EQ(art.height, INDEX_SIDE);
    const bool found = itunesdb_find_large_art(l->path, &large);
    CHECK_EQ(found, l->w > 0);
    if (!found || !l->w)
        return;
    CHECK_EQ(large.x, l->x);
    CHECK_EQ(large.y, l->y);
    CHECK_EQ(large.width, l->w);
    CHECK_EQ(large.height, l->h);
    CHECK_EQ(large.pitch, LARGE_PITCH);
    if (large.width != l->w || large.height != l->h)
        return;
    const int bytes = l->w * l->h * sizeof(fb_data);
    CHECK_EQ(itunesdb_load_large_art(&large, pixels), bytes);
    for (int i = 0; i < l->w * l->h; i++)
    {
        const int row = large.turned ? l->h - 1 - i % l->w : i / l->w;
        CHECK_EQ(pixels[i], 0x3000 + ((l->y + row) >> 3));
    }
    for (int y = 0; y < l->h; y += 16)
        CHECK(itunesdb_load_large_art_rows(&large, y, MIN(16, l->h - y),
                                           band + y * l->w) > 0);
    CHECK(!memcmp(band, pixels, bytes));
#ifdef ITUNESDB_ART_SHAPE
    check_shape(l->path, &art, large, pixels);
#endif
}

/* The covers of the videos listed, against "video-cover"'s; returns their
   frames' hash. */
static uint32_t video_covers_as_wanted(void)
{
    static uint32_t buf[4096];
    static struct video_frame frames[WANT_COVERS];
    struct video_list list;
    uint32_t hash = 0;
    const int count = video_library_covers(&hash);
    CHECK(count >= 0 && count <= WANT_COVERS);
    CHECK(count == 0 || video_library_frames(frames, count));
    video_library_load(&list, buf, sizeof(buf));
    int found = 0, k = 0;
    for (int i = 0; i < list.count; i++)
    {
        while (k < want.nvideo_covers && want.video_covers[k].video <= i)
            k++;
        const typeof(want.video_covers[0]) *c = &want.video_covers[k];
        bool has = k < want.nvideo_covers && c->video == i + 1;
        bool taken = false;
        for (size_t n = 0; has && n < ARRAYLEN(video_formats); n++)
            taken |= video_formats[n].format == c->format;
        has = has && taken;
        CHECK_EQ(list.videos[i].cover, has ? found + 1 : 0);
        if (!has || found >= count)
            continue;
        const struct video_frame *f = &frames[found++];
        CHECK_EQ(f->format, c->format);
        CHECK_EQ(f->offset, c->offset);
        CHECK_EQ(f->x, c->x);
        CHECK_EQ(f->y, c->y);
        CHECK_EQ(f->w, c->w);
        CHECK_EQ(f->h, c->h);
        CHECK_EQ(cover_reads(f), c->reads);
    }
    CHECK_EQ(found, count);
    return hash;
}

/* By the imports after: the same covers have the same hash, those of files
   written anew another, and a list of the version before, which has none, is
   made again. */
static void check_video_covers(void)
{
    volatile int done = 0, total = 0;
    const uint32_t hash = video_covers_as_wanted();
    const bool any = video_library_covers(&(uint32_t){ 0 }) > 0;
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK_EQ(video_covers_as_wanted(), hash);
    video_library_songs_out();

    const uint32_t version = 1;
    int fd = open(VIDEOS_FILE, O_RDWR);
    CHECK(fd >= 0 && lseek(fd, sizeof(uint32_t), SEEK_SET) > 0
          && write(fd, &version, sizeof(version)) == sizeof(version));
    close(fd);
    CHECK(!video_library_ready());
    CHECK_EQ(video_library_covers(&(uint32_t){ 0 }), -1);
    CHECK_EQ(videos_listed(), 0);
    CHECK(!video_library_songs_left());
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(video_library_ready());
    CHECK_EQ(video_covers_as_wanted(), hash);

    /* No memory for a part of it, its covers' the last: it lacks only those,
       until it is made again. */
    bool whole = !any;
    for (int allocs = 0; allocs < 12 && !whole; allocs++)
    {
        videos_fail.no_memory = true;
        videos_fail.allocs = allocs;
        itunesdb_import_tracks(true, NULL, &done, &total);
        whole = videos_fail.allocs >= 0;
        videos_fail.no_memory = false;
        videos_fail.allocs = 0;
        CHECK_EQ(video_library_ready(), whole || allocs > 0);
        const int listed = videos_listed(), covers =
            video_library_covers(&(uint32_t){ 0 });
        CHECK_EQ(listed > 0, allocs >= 3);
        CHECK(covers == 0 || whole);
    }
    CHECK(whole);
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK_EQ(video_covers_as_wanted(), hash);

    const bool aside = file_exists(SYNCED_COVERS_ASIDE_DIR "/F1029_1.ithmb");
    for (size_t n = 0; n < ARRAYLEN(video_formats); n++)
    {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s/F%d_1.ithmb",
                 aside ? SYNCED_COVERS_ASIDE_DIR : ARTWORK_DIR,
                 video_formats[n].format);
        fd = open(path, O_WRONLY | O_APPEND);
        if (fd >= 0)
        {
            CHECK_EQ(write(fd, "more", 4), 4);
            close(fd);
        }
    }
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK_EQ(video_covers_as_wanted() != hash, any);

#ifdef HAVE_SYNCED_MENU_COVERS
    /* The folder set aside, with no song's cover shown from it, stays for the
       covers of videos to be made, till the next boot. */
    if (!aside)
        return;
    CHECK(aside_for_videos);
    CHECK(aside_there());
    aside_load();
    CHECK(aside_there());
    aside_for_videos = false;
    aside_load();
    CHECK(!aside_there());
#endif
}

static int run_case(const char *dir, const char *name)
{
    char log[MAX_PATH * 2];
    snprintf(log, sizeof(log), "%s/log", dir);
    if (!freopen(log, "w", stderr))
        return 2;
    setvbuf(stderr, NULL, _IONBF, 0);
    check_time_limit(CASE_CPU_SECONDS);
    check_case = name;
    simfs_root(dir);
    read_expect(dir);
    core_allocator_init();

    /* the tracks as read for the import */
    const bool loaded = db_load();
    if (want.loaded >= 0)
        CHECK_EQ(loaded, want.loaded);
    if (want.tracks >= 0)
        CHECK_EQ(loaded ? db.count : 0, want.tracks);
    if (want.complete >= 0)
        CHECK_EQ(db.complete, want.complete);
    if (want.shows >= 0)
        CHECK_EQ(db.shows, want.shows);
    if (!strcmp(name, "whole"))
        check_whole_tracks();
    int paths = 0;
    for (int i = 0; loaded && i < db.count; i++)
    {
        /* every path within the pool, and ended */
        if (db.tracks[i].path)
        {
            paths++;
            CHECK(db.tracks[i].path < db.pool_used
                  && memchr(db.pool + db.tracks[i].path, '\0',
                            db.pool_used - db.tracks[i].path));
        }
    }
    if (want.paths >= 0)
        CHECK_EQ(paths, want.paths);
    for (int i = 0; i < want.nabsent; i++)
        CHECK(!loaded || !track_by_id(want.absent[i]));
    /* No track is read twice: each id is once in the cases' files, and a
       record read again, as by a loop, would give one twice. Their paths are
       kept for the import's records after it. */
    const int tracks_read = loaded ? db.count : 0;
    uint32_t *ids = calloc(tracks_read + 1, sizeof(*ids));
    char **read_paths = calloc(tracks_read + 1, sizeof(*read_paths));
    for (int i = 0; i < tracks_read; i++)
    {
        ids[i] = db.tracks[i].id;
        read_paths[i] = db.tracks[i].path ? strdup(db.pool + db.tracks[i].path)
                                          : NULL;
    }
    qsort(ids, tracks_read, sizeof(*ids), cmp_u32);
    for (int i = 1; i < tracks_read; i++)
        CHECK(ids[i] == 0 || ids[i] != ids[i - 1]);
    free(ids);
    /* nor an image of ArtworkDB twice, read as write_art_index() reads them,
       sorted by id */
    if (loaded)
    {
        struct art_image *images = NULL;
        int nimages = 0;
        memset(&art_hdr, 0, sizeof(art_hdr));
        memset(&large_hdr, 0, sizeof(large_hdr));
        ithmb_count = 0;
        int extra = 0;
        const int handle = read_images(&images, &nimages, &extra, false);
        for (int i = 1; handle > 0 && i < nimages; i++)
            CHECK(images[i].id != images[i - 1].id);
        if (handle > 0)
        {
            core_unpin(handle);
            core_free(handle);
        }
    }
    /* With TESTS_ACTUAL set, what was read goes to the case's folder as
       "actual", for writing expectations. */
    FILE *actual = NULL;
    if (getenv("TESTS_ACTUAL"))
    {
        char file[MAX_PATH * 2];
        snprintf(file, sizeof(file), "%s/actual", dir);
        actual = fopen(file, "w");
    }
    if (actual)
    {
        fprintf(actual, "loaded %d\ntracks %d\ncomplete %d\npaths %d\nids",
                loaded, loaded ? db.count : 0, db.complete, paths);
        for (int i = 0; loaded && i < db.count; i++)
            fprintf(actual, " %lu", (unsigned long)db.tracks[i].id);
        fprintf(actual, "\n");
        fflush(actual);
    }
    db_unload();

    /* then the whole import of a sync, which reads it all again */
    volatile int done = 0, total = 0;
    stub_ram_loaded = want.ram > 0;
    const int count = itunesdb_import_tracks(true, NULL, &done, &total);
    for (int i = 0; i < want.nrecord; i++)
    {
        const uint64_t hash = itunesdb_path_hash(want.record[i]);
        CHECK(itunesdb_has_record(hash));
        if (!itunesdb_has_record(hash))
            fprintf(stderr, "no record of %s\n", want.record[i]);
    }
    for (int i = 0; i < want.nnorecord; i++)
    {
        const uint64_t hash = itunesdb_path_hash(want.norecord[i]);
        CHECK(!itunesdb_has_record(hash));
        if (itunesdb_has_record(hash))
            fprintf(stderr, "a record of %s\n", want.norecord[i]);
    }
    for (int i = 0; i < want.ndigest; i++)
        check_digest(i);
    if (want.tracks >= 0)
        CHECK_EQ(count, want.tracks);
    /* An iTunesDB that was read has its list, also if not all of it was: else
       each boot would import it again. */
    if (loaded)
        CHECK(video_library_ready());
    if (want.videos >= 0)
        CHECK_EQ(videos_listed(), want.videos);
    if (want.covers >= 0)
        CHECK_EQ(itunesdb_art_count(), want.covers);
    for (int i = 0; i < want.nlarges; i++)
        check_large(i);
    for (int i = 0; i < want.nplaylists; i++)
        check_playlist(i);
    for (int i = 0; i < want.nunwritten; i++)
        check_unwritten(i);
    /* the import's records of the tracks' tags: those expected, and every
       track's asked for, read where they are */
    for (int i = 0; i < want.nmeta; i++)
        check_meta(i);
    /* the notes of a podcast or a song, as Now Playing reads them */
    for (int i = 0; i < want.nnotes; i++)
    {
        char text[NOTES_TEXT + 1];
        const int len = itunesdb_read_notes(want.notes[i].path, text,
                                            sizeof(text) - 1);
        text[len] = '\0';
        CHECK(!strcmp(text, want.notes[i].text));
        if (strcmp(text, want.notes[i].text))
            fprintf(stderr, "    notes of %s \"%s\", not \"%s\"\n",
                    want.notes[i].path, text, want.notes[i].text);
    }
    for (int i = 0; i < tracks_read; i++)
    {
        static char got[META_FIELDS][MAX_PATH];
        if (read_paths[i] && track_meta(read_paths[i], got) && actual)
        {
            fprintf(actual, "meta");
            for (int k = 0; k < META_FIELDS; k++)
                fprintf(actual, "%c%s", k ? '\t' : ' ', got[k]);
            fprintf(actual, "\n");
        }
        free(read_paths[i]);
    }
    free(read_paths);
    /* after the records, which the import it makes forgets */
    if (!strcmp(name, "whole"))
        check_whole_flags();
    if (!strcmp(name, "memory"))
        check_memory();
    if (!strcmp(name, "videos"))
        check_videos();
    if (!strncmp(name, "video-covers", 12))
        check_video_covers();

    /* The name, as the main menu shows it, goes last, as a loop there would
       leave the rest unread. */
    if (actual)
    {
        fprintf(actual, "import %d\ncovers %lu\n", count,
                (unsigned long)itunesdb_art_count());
        fflush(actual);
    }
    const char *device = itunesdb_device_name();
    CHECK(device != NULL && strlen(device) < sizeof(device_name));
    if (want.name[0])
        CHECK(!strcmp(device, want.name));
    if (actual)
    {
        fprintf(actual, "name %s\n", device);
        fclose(actual);
    }
    return check_failed ? 1 : 0;
}

static char boot_dir[MAX_PATH * 2];

static void boot_put(const char *path, const void *data, size_t n)
{
    char host[MAX_PATH * 3];
    snprintf(host, sizeof(host), "%s%s", boot_dir, path);
    FILE *f = fopen(host, "wb");
    if (!f || fwrite(data, 1, n, f) != n)
    {
        perror(host);
        exit(2);
    }
    fclose(f);
}

/* Whether the file's bytes are data: -1 if there's none, 0 if others. */
static int boot_has(const char *path, const void *data, size_t n)
{
    char host[MAX_PATH * 3], got[256];
    snprintf(host, sizeof(host), "%s%s", boot_dir, path);
    FILE *f = fopen(host, "rb");
    if (!f)
        return -1;
    const size_t r = fread(got, 1, sizeof(got), f);
    fclose(f);
    return r == n && !memcmp(got, data, n);
}

static void boot_clear(void)
{
    static const char *const names[] = {
        STATE_FILE, PENDING_FILE, UNSENT_FILE, FLAGS_FILE, NOTES_FILE,
        IDS_FILE, ITUNESDB_MOVED_LIST, OTG_FILE
    };
    static const char *const suffixes[] = { "", ".tmp", ".new", ".old" };
    for (size_t i = 0; i < ARRAYLEN(names); i++)
        for (size_t k = 0; k < ARRAYLEN(suffixes); k++)
        {
            char host[MAX_PATH * 3];
            snprintf(host, sizeof(host), "%s%s%s", boot_dir, names[i],
                     suffixes[k]);
            unlink(host);
        }
}

/* itunesdb_files_boot(): what a cut left of the kept files in .rockbox, as
   the boot puts it right (fw_recover_files()). Each kept file's ".new" is
   whole, as fw_close() leaves it, and takes the name; only the marks' had an
   older firmware's own, told by its size. */
static void files_boot_checks(const char *root)
{
    snprintf(boot_dir, sizeof(boot_dir), "%s-boot", root);
    mkdir(boot_dir, 0777);
    char host[MAX_PATH * 3];
    snprintf(host, sizeof(host), "%s" ROCKBOX_DIR, boot_dir);
    mkdir(host, 0777);
    simfs_root(boot_dir);
    boot_clear();

    /* a cut inside the rename of the name to .old: the .new alone */
    check_case = "files boot: On-The-Go's .new alone";
    boot_put(OTG_FILE ".new", "/a.mp3\n/b.mp3\n", 14);
    /* a cut after the name went to .old */
    boot_put(UNSENT_FILE ".new", "new unsent", 10);
    boot_put(UNSENT_FILE ".old", "old unsent", 10);
    /* a cut after the .new was whole, the name still the old one's */
    boot_put(STATE_FILE, "old state", 9);
    boot_put(STATE_FILE ".new", "new state", 9);
    boot_put(IDS_FILE ".new", "new ids", 7);
    /* The marks, with an older firmware's save cut short beside them: the
       header, then its two entries, as the file has them. */
    const struct flags_header h = { FLAGS_MAGIC, FLAGS_VERSION, 2, 1, 2 };
    struct flags_entry e[2] = { { 11, 1, 0 }, { 22, 1, 0 } };
    unsigned char flags[sizeof(h) + sizeof(e)];
    memcpy(flags, &h, sizeof(h));
    memcpy(flags + sizeof(h), e, sizeof(e));
    boot_put(FLAGS_FILE, flags, sizeof(flags));
    boot_put(FLAGS_FILE ".new", flags, sizeof(flags) - 8);
    itunesdb_files_boot();
    check_case = "files boot: On-The-Go's .new alone";
    CHECK_EQ(boot_has(OTG_FILE, "/a.mp3\n/b.mp3\n", 14), 1);
    check_case = "files boot: the unsent plays' .new beside .old";
    CHECK_EQ(boot_has(UNSENT_FILE, "new unsent", 10), 1);
    check_case = "files boot: itunesdb.dat's .new beside it";
    CHECK_EQ(boot_has(STATE_FILE, "new state", 9), 1);
    check_case = "files boot: the ids' .new alone";
    CHECK_EQ(boot_has(IDS_FILE, "new ids", 7), 1);
    check_case = "files boot: the marks' .new cut short";
    CHECK_EQ(boot_has(FLAGS_FILE, flags, sizeof(flags)), 1);
    check_case = "files boot: nothing left";
    static const char *const left[] = {
        OTG_FILE ".new", UNSENT_FILE ".new", UNSENT_FILE ".old",
        STATE_FILE ".new", STATE_FILE ".old", IDS_FILE ".new",
        FLAGS_FILE ".new", FLAGS_FILE ".old"
    };
    for (size_t i = 0; i < ARRAYLEN(left); i++)
        CHECK_EQ(boot_has(left[i], "", 0), -1);

    /* The marks' .new, whole and alone, is raised. */
    boot_clear();
    e[1].hash = 33;
    memcpy(flags + sizeof(h), e, sizeof(e));
    boot_put(FLAGS_FILE ".new", flags, sizeof(flags));
    itunesdb_files_boot();
    check_case = "files boot: the marks' .new whole, alone";
    CHECK_EQ(boot_has(FLAGS_FILE, flags, sizeof(flags)), 1);
    CHECK_EQ(boot_has(FLAGS_FILE ".new", "", 0), -1);
    check_case = NULL;
    boot_clear();
}

static int cmp_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/* Whether a check the case failed is in its log. */
static bool logged_failure(const char *dir)
{
    char log[MAX_PATH * 2], line[1024];
    snprintf(log, sizeof(log), "%s/log", dir);
    FILE *f = fopen(log, "r");
    bool failed = false;
    while (f && !failed && fgets(line, sizeof(line), f))
        failed = strstr(line, "] failed:") != NULL;
    if (f)
        fclose(f);
    return failed;
}

static enum outcome outcome_of(int st, bool killed, const char *dir)
{
    /* A check failed before a loop is that failure, not the loop's. */
    if (killed)
        return logged_failure(dir) ? CHECK_FAILED : TIMEOUT;
    if (WIFEXITED(st))
        return WEXITSTATUS(st) == 0 ? PASSED
             : WEXITSTATUS(st) == 1 ? CHECK_FAILED
             : WEXITSTATUS(st) == TIMED_OUT ? TIMEOUT : CRASHED;
    if (WIFSIGNALED(st))
    {
        /* the time limit's, or the alarm of its handler */
        const int sig = WTERMSIG(st);
        if (sig == SIGALRM || sig == SIGPROF || sig == SIGKILL)
            return logged_failure(dir) ? CHECK_FAILED : TIMEOUT;
        return CRASHED;
    }
    return NOT_RUN;
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <cases folder> (make_itunesdb.py's)\n", argv[0]);
        return 2;
    }
    const char *root = argv[1];

    files_boot_checks(root);
#ifdef ITUNESDB_ART_SHAPE
    check_middle();
#endif
    if (check_failed)
        return 1;

    /* as many cases as make_itunesdb.py says it made */
    char path[MAX_PATH * 2];
    snprintf(path, sizeof(path), "%s/count", root);
    FILE *f = fopen(path, "r");
    int made = -1;
    if (!f || fscanf(f, "%d", &made) != 1 || made <= 0)
    {
        fprintf(stderr, "%s: no count of the cases\n", path);
        return 2;
    }
    fclose(f);

    DIR *d = opendir(root);
    if (!d)
    {
        perror(root);
        return 2;
    }
    char **names = NULL;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        if (e->d_name[0] == '.' || e->d_type != DT_DIR)
            continue;
        names = realloc(names, (n + 1) * sizeof(*names));
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    if (n != made)
    {
        printf("FAIL %d cases found, %d made\n", n, made);
        return 1;
    }
    qsort(names, n, sizeof(*names), cmp_names);

    pid_t *pids = calloc(n, sizeof(*pids));
    double *started = calloc(n, sizeof(*started));
    bool *killed = calloc(n, sizeof(*killed));
    enum outcome *result = calloc(n, sizeof(*result));
    for (int i = 0; i < n; i++)
        result[i] = NOT_RUN;
    int next = 0, running = 0;
    while (next < n || running > 0)
    {
        if (next < n && running < JOBS)
        {
            char dir[MAX_PATH * 2];
            snprintf(dir, sizeof(dir), "%s/%s", root, names[next]);
            fflush(NULL);
            const pid_t pid = fork();
            if (pid == 0)
                _exit(run_case(dir, names[next]));
            if (pid > 0)
            {
                pids[next] = pid;
                started[next++] = now();
                running++;
                continue;
            }
            /* no process for it now: after one ends, or never */
            perror("fork");
            if (running == 0)
                next++;
        }
        int st;
        const pid_t pid = waitpid(-1, &st, WNOHANG);
        if (pid > 0)
        {
            running--;
            for (int i = 0; i < next; i++)
            {
                if (pids[i] == pid)
                {
                    char dir[MAX_PATH * 2];
                    snprintf(dir, sizeof(dir), "%s/%s", root, names[i]);
                    result[i] = outcome_of(st, killed[i], dir);
                }
            }
            continue;
        }
        if (pid < 0 && errno != EINTR)
            break;
        for (int i = 0; i < next; i++)
        {
            if (pids[i] > 0 && result[i] == NOT_RUN && !killed[i]
                && now() - started[i] > 2 * CASE_CPU_SECONDS)
            {
                kill(pids[i], SIGKILL);
                killed[i] = true;
            }
        }
        usleep(5000);
    }

    int failed = 0, known = 0;
    for (int i = 0; i < n; i++)
    {
        char dir[MAX_PATH * 2];
        snprintf(dir, sizeof(dir), "%s/%s", root, names[i]);
        read_expect(dir);
        const enum outcome r = result[i];
        if (want.known)
        {
            if (r == (enum outcome)want.known)
            {
                printf("known %s: %s, %s\n", names[i], outcome_names[r], want.why);
                known++;
                continue;
            }
            /* Fixed, or failing another way: either is to be looked at. */
            printf("FAIL %s: %s, not the known %s\n", names[i],
                   outcome_names[r], outcome_names[want.known]);
            failed++;
        }
        else if (r == PASSED)
            continue;
        else
        {
            printf("FAIL %s: %s%s\n", names[i], outcome_names[r],
                   killed[i] ? " (killed at twice its time)" : "");
            failed++;
        }
        char log[MAX_PATH * 2], line[1024];
        snprintf(log, sizeof(log), "%s/log", dir);
        FILE *lf = fopen(log, "r");
        for (int k = 0; lf && k < 40 && fgets(line, sizeof(line), lf); k++)
            printf("    %s", line);
        if (lf)
            fclose(lf);
    }
    printf("%-10s %d cases, %d failed, %d known failures; files boot: %d "
           "checks\n", "itunesdb", n, failed, known, check_count);
    return failed ? 1 : 0;
}
