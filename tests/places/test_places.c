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
 * video_places.c on simfs.c's disk: what the player keeps of a video and gets
 * back, the lists' order and times, the import's forgetting, and the player's
 * files of before. Each file operation in turn fails or has the power cut
 * before it or inside it, as in tests/settings, and each read fails, once or
 * from then on: no video but the one being saved ever loses its place.
 *
 ****************************************************************************/
#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include "system.h"
#include "file.h"
#include "crc32.h"
#include "rbpaths.h"
#include "file_write.h"
#include "video_library.h"
#include "video_places.h"
#include "stubs.h"
#include "check.h"

/* simfs.c's own, which these wrap (the Makefile renames them) */
int simfs_sim_open(const char *name, int oflag, ...);
ssize_t simfs_sim_write(int fildes, const void *buf, size_t nbyte);
int simfs_sim_close(int fildes);
int simfs_sim_rename(const char *old, const char *new);
int simfs_sim_remove(const char *path);
off_t simfs_sim_lseek(int fildes, off_t offset, int whence);

enum fault { NONE, FAIL_EIO, FAIL_NOSPC, CUT_BEFORE, CUT_INSIDE, FAULTS };

static struct {
    enum fault fault;
    long at, ops;       /* the operation it hits, from 1; those so far */
    bool cut;           /* nothing more reaches the disk */
    long made;          /* files made */
} disk;

/* True if the operation does nothing; *inside if the power goes in it. */
static bool op_fails(bool *inside)
{
    *inside = false;
    errno = EIO;
    if (disk.cut)
        return true;
    if (++disk.ops != disk.at || disk.fault == NONE)
        return false;
    if (disk.fault == FAIL_NOSPC)
        errno = ENOSPC;
    disk.cut = disk.fault >= CUT_BEFORE;
    *inside = disk.fault == CUT_INSIDE;
    return !*inside;
}

int sim_open(const char *name, int oflag, ...)
{
    int mode = 0666;
    bool inside;
    if (oflag & O_CREAT)
    {
        va_list ap;
        va_start(ap, oflag);
        mode = va_arg(ap, int);
        va_end(ap);
        disk.made++;
    }
    if (op_fails(&inside))
    {
        /* a full disk still opens what is there */
        if (errno == ENOSPC && !(oflag & O_CREAT))
            errno = EIO;
        return -1;
    }
    errno = 0;
    const int fd = simfs_sim_open(name, oflag, mode);
    return inside ? -1 : fd;
}

ssize_t sim_write(int fildes, const void *buf, size_t nbyte)
{
    bool inside;
    if (op_fails(&inside))
        return -1;
    return simfs_sim_write(fildes, buf, inside ? nbyte / 2 : nbyte);
}

int sim_close(int fildes)
{
    bool inside;
    const bool fails = op_fails(&inside);
    const int rc = simfs_sim_close(fildes);
    return fails || inside ? -1 : rc;
}

off_t sim_lseek(int fildes, off_t offset, int whence)
{
    bool inside;
    return op_fails(&inside) ? -1 : simfs_sim_lseek(fildes, offset, whence);
}

int sim_rename(const char *old, const char *new)
{
    bool inside;
    if (op_fails(&inside))
        return -1;
    /* fat.c frees the old name first: cut inside, the file has neither */
    return inside ? simfs_sim_remove(old) : simfs_sim_rename(old, new);
}

int sim_remove(const char *path)
{
    bool inside;
    return op_fails(&inside) ? -1 : simfs_sim_remove(path);
}

bool itunesdb_synced_path(const char *path)
{
    return !strncmp(path, "/iPod_Control/Music/", 20);
}

/** The disk between the runs **/

#define OLD_DIR PLUGIN_APPS_DATA_DIR

static char run_dir[MAX_PATH];

static void fault_set(enum fault fault, long at)
{
    memset(&disk, 0, sizeof(disk));
    disk.fault = fault;
    disk.at = at;
}

/* A new empty disk */
static void disk_new(void)
{
    static int number;
    char dir[MAX_PATH], path[MAX_PATH * 2];
    fault_set(NONE, 0);
    memset(&stubs, 0, sizeof(stubs));
    snprintf(dir, sizeof(dir), "%s/%05d", run_dir, number++);
    mkdir(dir, 0777);
    simfs_root(dir);
    mkdir(simfs_path(ROCKBOX_DIR, path, sizeof(path)), 0777);
    mkdir(simfs_path(PLUGIN_DIR, path, sizeof(path)), 0777);
    mkdir(simfs_path(OLD_DIR, path, sizeof(path)), 0777);
}

/* The next boot's */
static void boot(void)
{
    static const char *const kept[] = { VIDEO_PLACES_FILE };
    fault_set(NONE, 0);
    stubs.fail_at = 0;
    fw_recover_files(ROCKBOX_DIR, kept, ARRAYLEN(kept), NULL);
}

static uint32_t key_of(const char *path)
{
    return crc_32(path, strlen(path), 0xffffffff);
}

static const char *film(int n)
{
    static char path[4][64];
    static int which;
    char *p = path[which++ & 3];
    snprintf(p, sizeof(path[0]), "/iPod_Control/Music/F%02d/V%03d.m4v", n % 50, n);
    return p;
}

/* Films of 1000 steps, each more than a glance: check_glances() has those */
#define STEP    1000    /* pictures, 40 ms each */
#define STEP_MS 40000
#define FILM    (1000 * STEP)
#define FILM_MS (1000 * STEP_MS)

static void put(const char *path, uint32_t steps)
{
    const struct video_place place = {
        .sample = steps * STEP, .samples = FILM, .ms = steps * STEP_MS,
        .length = FILM_MS
    };
    video_place_put(path, &place);
}

static uint32_t left_at(const char *path)
{
    return video_place_get(path, FILM) / STEP;
}

static void old_pictures(uint32_t key, int32_t sample, int32_t samples,
                         time_t mtime)
{
    char name[MAX_PATH], path[MAX_PATH * 2];
    const uint32_t record[4] = { 0x48323634, key, sample, samples };
    snprintf(name, sizeof(name), OLD_DIR "/h264-resume-%08lx.dat",
             (unsigned long)key);
    FILE *f = fopen(simfs_path(name, path, sizeof(path)), "wb");
    if (!f || fwrite(record, sizeof(record), 1, f) != 1 || fclose(f))
        exit(2);
    const struct timeval t[2] = { { mtime, 0 }, { mtime, 0 } };
    utimes(path, t);
}

static void old_file(uint32_t key, int32_t steps, time_t mtime)
{
    old_pictures(key, steps * STEP, FILM, mtime);
}

static int old_files(void)
{
    char command[MAX_PATH * 3], path[MAX_PATH * 2], line[16] = "";
    snprintf(command, sizeof(command), "ls '%s' | grep -c h264-resume-",
             simfs_path(OLD_DIR, path, sizeof(path)));
    FILE *f = popen(command, "r");
    fgets(line, sizeof(line), f);
    pclose(f);
    return atoi(line);
}

/* A list of films by number, each so long */
static struct video videos[512];
static char texts[512 * 64];
static struct video_list list_of(const int *films, int n, uint32_t length)
{
    size_t used = 0;
    for (int i = 0; i < n; i++)
    {
        videos[i] = (struct video){ .path = used, .length = length };
        used += snprintf(texts + used, 64, "%s", film(films[i])) + 1;
    }
    return (struct video_list){ videos, n, texts, used };
}

static int read_all(struct video_place *places)
{
    return video_places_read(places, VIDEO_PLACES_MOST);
}

/** The checks **/

static void check_player(void)
{
    struct video_place places[VIDEO_PLACES_MOST];
    disk_new();
    CHECK_EQ(left_at(film(1)), 0);
    CHECK_EQ(read_all(places), 0);
    CHECK_EQ(disk.made, 0);
    /* left at once, or at its end: nothing to keep */
    put(film(1), 0);
    put(film(1), 950);
    CHECK_EQ(disk.made, 0);
    put(film(1), 949);
    CHECK_EQ(left_at(film(1)), 949);
    put(film(1), 300);
    put(film(2), 400);
    put("/Videos/Mine.m4v", 500);
    CHECK_EQ(left_at(film(1)), 300);
    CHECK_EQ(left_at(film(2)), 400);
    CHECK_EQ(left_at("/Videos/Mine.m4v"), 500);
    /* another file under the path */
    CHECK_EQ(video_place_get(film(1), FILM + 1), 0);
    CHECK_EQ(left_at(film(3)), 0);
    /* the last watched first, each once */
    put(film(1), 310);
    CHECK_EQ(read_all(places), 3);
    CHECK_EQ(places[0].key, key_of(film(1)));
    CHECK_EQ(places[0].ms, 310 * STEP_MS);
    CHECK_EQ(places[0].synced, 1);
    CHECK_EQ(places[1].key, key_of("/Videos/Mine.m4v"));
    CHECK_EQ(places[1].synced, 0);
    CHECK_EQ(places[2].key, key_of(film(2)));
    /* paused again where it is: nothing is written */
    fault_set(NONE, 0);
    put(film(1), 310);
    CHECK_EQ(disk.made, 0);
    put(film(2), 400);
    CHECK_EQ(disk.made, 1);
    /* watched to its end, then begun again */
    put(film(2), 960);
    CHECK_EQ(left_at(film(2)), 0);
    CHECK_EQ(read_all(places), 2);
    put(film(2), 20);
    CHECK_EQ(read_all(places), 3);
    CHECK_EQ(places[0].key, key_of(film(2)));
}

static void check_most(void)
{
    struct video_place places[VIDEO_PLACES_MOST];
    disk_new();
    for (int i = 0; i < VIDEO_PLACES_MOST + 5; i++)
        put(film(i), i + 1);
    CHECK_EQ(read_all(places), VIDEO_PLACES_MOST);
    CHECK_EQ(places[0].key, key_of(film(VIDEO_PLACES_MOST + 4)));
    CHECK_EQ(left_at(film(4)), 0);
    CHECK_EQ(left_at(film(5)), 6);
    put(film(5), 7);
    CHECK_EQ(read_all(places), VIDEO_PLACES_MOST);
    CHECK_EQ(left_at(film(6)), 7);
}

static void check_lists(void)
{
    static const int all[] = { 7, 3, 5, 9 };
    struct video_place places[VIDEO_PLACES_MOST];
    int found[VIDEO_PLACES_MOST];
    disk_new();
    put(film(9), 100);
    put(film(4), 200);
    put(film(3), 300);
    struct video_list list = list_of(all, 4, 1025 * STEP_MS);
    const int n = read_all(places);
    CHECK_EQ(n, 3);
    video_places_match(places, n, &list, found);
    CHECK_EQ(found[0], 1);
    CHECK_EQ(found[1], -1);
    CHECK_EQ(found[2], 3);
    CHECK_EQ(video_place_ms(&places[0], 1025 * STEP_MS), 300 * STEP_MS);
    CHECK_EQ(video_place_ms(&places[0], 0), 300 * STEP_MS);
    CHECK_EQ(video_place_ms(&places[0], 250 * STEP_MS), 250 * STEP_MS);
    /* another file under the path, by its length; none known */
    list = list_of(all, 4, 2 * FILM_MS);
    video_places_match(places, n, &list, found);
    CHECK_EQ(found[0], -1);
    list = list_of(all, 4, 0);
    video_places_match(places, n, &list, found);
    CHECK_EQ(found[0], 1);
    /* sound for twice as long as pictures, the player's length the file's */
    const struct video_place sound = {
        .sample = 500, .samples = 1000, .ms = 20000, .length = 80100
    };
    video_place_put(film(7), &sound);
    list = list_of(all, 4, 80000);
    CHECK_EQ(read_all(places), 4);
    video_places_match(places, 4, &list, found);
    CHECK_EQ(found[0], 0);
    CHECK_EQ(video_place_ms(&places[0], 80000), 20000);
    /* the pictures alone known */
    const struct video_place old = { .sample = 250, .samples = 1000 };
    CHECK_EQ(video_place_ms(&old, 5400000), 1350000);
    CHECK_EQ(video_place_ms(&old, 0), 0);
}

/* so many ms of a film so long, at 24 pictures a second */
static struct video_place at(uint32_t ms, uint32_t length)
{
    return (struct video_place){
        .sample = ms * 24 / 1000, .samples = length * 24 / 1000,
        .ms = ms, .length = length
    };
}

static uint32_t left_ms(int n, uint32_t length)
{
    return (uint64_t)video_place_get(film(n), length * 24 / 1000) * 1000 / 24;
}

#define LONG_MS (90 * 60 * 1000)

static void glance(int n, uint32_t ms, uint32_t length)
{
    const struct video_place place = at(ms, length);
    video_place_put(film(n), &place);
}

static void check_glances(void)
{
    static const int all[] = { 1, 2, 3, 4 };
    struct video_place places[VIDEO_PLACES_MOST];
    int found[VIDEO_PLACES_MOST];
    disk_new();
    glance(1, 9000, LONG_MS);
    CHECK_EQ(disk.made, 0);
    glance(1, 10000, LONG_MS);
    CHECK_EQ(left_ms(1, LONG_MS), 10000);
    /* from the key picture before its place, and left: the place stays */
    glance(1, 18000, LONG_MS);
    fault_set(NONE, 0);
    glance(1, 9000, LONG_MS);
    CHECK_EQ(disk.made, 0);
    CHECK_EQ(left_ms(1, LONG_MS), 18000);
    /* taken back to the start: forgotten */
    glance(1, 40 * 60000, LONG_MS);
    glance(1, 3000, LONG_MS);
    CHECK_EQ(left_ms(1, LONG_MS), 0);
    CHECK_EQ(read_all(places), 0);
    /* another file's place under the path */
    glance(1, 12000, LONG_MS);
    glance(1, 3000, LONG_MS / 2);
    CHECK_EQ(read_all(places), 0);
    /* shorter than 30 s: from a third on */
    glance(2, 7000, 24000);
    CHECK_EQ(left_ms(2, 24000), 0);
    glance(2, 8000, 24000);
    CHECK_EQ(left_ms(2, 24000), 8000);
    glance(2, 23000, 24000);
    CHECK_EQ(left_ms(2, 24000), 0);

    /* those of before, by their pictures: 300, or a third */
    disk_new();
    static const int32_t pictures[4][2] = {
        { 299, 5000 }, { 300, 5000 }, { 199, 600 }, { 200, 600 }
    };
    for (int i = 0; i < 4; i++)
        old_pictures(key_of(film(all[i])), pictures[i][0], pictures[i][1],
                     1700000000 - i);
    CHECK_EQ(read_all(places), 4);
    struct video_list list = list_of(all, 4, 200000);
    video_places_match(places, 4, &list, found);
    for (int i = 0; i < 4; i++)
    {
        CHECK_EQ(found[i], i % 2 ? i : -1);
        CHECK_EQ(video_place_get(film(all[i]), pictures[i][1]),
                 i % 2 ? pictures[i][0] : 0);
    }
    /* and their time by the length that the player tells */
    disk_new();
    old_pictures(key_of(film(1)), 40 * 60 * 24, 90 * 60 * 24, 1700000000);
    old_pictures(key_of(film(2)), 310, 90 * 60 * 24, 1700000000);
    glance(1, 3000, LONG_MS);
    glance(2, 9000, LONG_MS);
    CHECK_EQ(left_ms(1, LONG_MS), 0);
    CHECK_EQ(video_place_get(film(2), 90 * 60 * 24), 310);
}

static void check_old(void)
{
    struct video_place places[VIDEO_PLACES_MOST];
    char path[MAX_PATH * 2];
    disk_new();
    old_file(key_of(film(1)), 100, 1700000100);
    old_file(key_of(film(2)), 200, 1700000300);
    old_file(key_of(film(3)), 300, 1700000200);
    /* one cut short, and another plugin's file */
    FILE *f = fopen(simfs_path(OLD_DIR "/h264-resume-00000001.dat", path,
                               sizeof(path)), "wb");
    fputs("462H", f);
    fclose(f);
    f = fopen(simfs_path(OLD_DIR "/other.dat", path, sizeof(path)), "wb");
    fclose(f);
    CHECK_EQ(left_at(film(3)), 300);
    CHECK_EQ(old_files(), 0);
    struct stat st;
    CHECK_EQ(stat(path, &st), 0);
    CHECK_EQ(read_all(places), 3);
    CHECK_EQ(places[0].key, key_of(film(2)));
    CHECK_EQ(places[1].key, key_of(film(3)));
    CHECK_EQ(places[2].key, key_of(film(1)));
    CHECK_EQ(places[0].synced, 0);
    /* more than are taken: the last written are */
    disk_new();
    for (int i = 0; i < 40; i++)
        old_file(key_of(film(i)), i + 1, 1700000000 + (i * 7) % 40);
    put(film(99), 5);
    CHECK_EQ(old_files(), 0);
    const int n = read_all(places);
    CHECK(n > 20 && n < 41);
    CHECK_EQ(places[0].key, key_of(film(99)));
    for (int i = 1; i < n; i++)
        CHECK_EQ(places[i].sample / STEP - 1, (40 - i) * 23 % 40);
}

/* A sync takes them though one can't be read: that one alone is lost */
static void check_old_unread(void)
{
    static const int all[] = { 1, 2, 3 };
    struct video_place places[VIDEO_PLACES_MOST];
    struct video_list list = list_of(all, 3, FILM_MS);
    for (long at = 1; at < 40; at++)
    {
        disk_new();
        for (int i = 1; i <= 3; i++)
            old_file(key_of(film(i)), i * 100, 1700000000 + i);
        fault_set(FAIL_EIO, at);
        video_places_sync(&list);
        boot();
        CHECK(read_all(places) >= 2);
        video_places_sync(&list);
        CHECK_EQ(old_files(), 0);
    }
}

static void check_sync(void)
{
    static const int all[] = { 1, 2, 3 }, some[] = { 1, 3 };
    disk_new();
    old_file(key_of(film(3)), 300, 1700000000);
    put(film(1), 100);
    put(film(2), 200);
    put("/Videos/Mine.m4v", 500);
    struct video_list list = list_of(all, 3, FILM_MS);
    fault_set(NONE, 0);
    video_places_sync(&list);
    CHECK_EQ(disk.made, 1);     /* the old one is known for Finder's */
    fault_set(NONE, 0);
    old_file(1234, 300, 1700000000);
    video_places_sync(&list);
    CHECK_EQ(disk.made, 0);
    CHECK_EQ(old_files(), 0);
    list = list_of(some, 2, FILM_MS);
    video_places_sync(&list);
    CHECK_EQ(left_at(film(1)), 100);
    CHECK_EQ(left_at(film(2)), 0);
    CHECK_EQ(left_at(film(3)), 300);
    /* lengths far apart: the player goes on from it, and it stays */
    list = list_of(some, 2, 2 * FILM_MS);
    video_places_sync(&list);
    CHECK_EQ(left_at(film(1)), 100);
    list = list_of(some, 0, 0);
    video_places_sync(&list);
    CHECK_EQ(left_at(film(1)), 0);
    CHECK_EQ(left_at(film(3)), 0);
    CHECK_EQ(left_at("/Videos/Mine.m4v"), 500);
}

/* What the faults hit: the player's save of film 1 over earlier ones or over
   the files of before, and an import without film 4 */
enum work { SAVE, SAVE_OLD, SYNC, WORKS };

static void work_begin(enum work work)
{
    disk_new();
    for (int i = 1; i <= 4; i++)
    {
        if (work == SAVE_OLD)
            old_file(key_of(film(i)), i * 100, 1700000000 + i);
        else
            put(film(i), i * 100);
    }
    fault_set(NONE, 0);
}

static void work_do(enum work work)
{
    static const int left[] = { 1, 2, 3 };
    struct video_list list = list_of(left, 3, FILM_MS);
    if (work == SYNC)
        video_places_sync(&list);
    else
        put(film(1), 555);
}

static void work_check(enum work work, bool must)
{
    const uint32_t one = left_at(film(1));
    const uint32_t four = left_at(film(4));
    CHECK_EQ(left_at(film(2)), 200);
    CHECK_EQ(left_at(film(3)), 300);
    CHECK(one == 100 || (one == 555 && work != SYNC));
    CHECK(four == 400 || (four == 0 && work == SYNC));
    CHECK(!must || (work == SYNC ? four == 0 : one == 555));
}

static void check_faults(void)
{
    static char name[64];
    for (int work = 0; work < WORKS; work++)
    {
        work_begin(work);
        work_do(work);
        const long ops = disk.ops;
        work_check(work, true);
        for (int fault = FAIL_EIO; fault < FAULTS; fault++)
        {
            for (long at = 1; at <= ops; at++)
            {
                snprintf(name, sizeof(name), "work %d fault %d at %ld", work,
                         fault, at);
                check_case = name;
                work_begin(work);
                fault_set(fault, at);
                work_do(work);
                boot();
                work_check(work, false);
                work_do(work);
                work_check(work, true);
            }
        }
        /* and the reads, once and from then on */
        work_begin(work);
        stubs.disk_reads = 0;
        work_do(work);
        const long reads = stubs.disk_reads;
        for (int i = 0; i < 2 * reads; i++)
        {
            snprintf(name, sizeof(name), "work %d read %ld%s", work,
                     i % reads + 1, i < reads ? "" : " on");
            check_case = name;
            work_begin(work);
            stubs.disk_reads = 0;
            stubs.fail_at = i % reads + 1;
            stubs.fail_for = i < reads ? 1 : 0;
            work_do(work);
            boot();
            work_check(work, false);
        }
        check_case = NULL;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    snprintf(run_dir, sizeof(run_dir), "%s", argv[1]);
    mkdir(run_dir, 0777);
    check_player();
    check_most();
    check_lists();
    check_glances();
    check_old();
    check_old_unread();
    check_sync();
    check_faults();
    return check_done("places");
}
