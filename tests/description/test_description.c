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

/* The iPod Video's description, SysInfoExtended: ipod_description.c's rule on
   the texts it meets, synced_covers.c's change of the file at boot on
   simfs.c's disk, each of its file operations in turn failing or the power
   cut before it or inside it, and what usb_storage.c gives of the file then,
   its code taken out as it is (utils/ipodvpd/extract_identity.py). The texts
   are the firmware's own description with made-up identifiers. */

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include "system.h"
#include "file.h"
#include "itunesdb.h"
#include "synced_covers.h"
#include "ipod_description.h"
#include "stubs.h"
#include "check.h"

/* simfs.c's own, which these wrap (the Makefile renames them) */
int simfs_sim_open(const char *name, int oflag, ...);
ssize_t simfs_sim_write(int fildes, const void *buf, size_t nbyte);
int simfs_sim_close(int fildes);
int simfs_sim_rename(const char *old, const char *new);
int simfs_sim_remove(const char *path);
off_t simfs_sim_lseek(int fildes, off_t offset, int whence);

enum fault { NONE, FAIL_EIO, FAIL_NOSPC, CUT_BEFORE, CUT_INSIDE };
static const char *const fault_names[] = {
    "none", "fails (EIO)", "fails (ENOSPC)", "cut before", "cut inside"
};

static struct {
    enum fault fault;
    long at;            /* the operation it hits, from 1; 0 for none */
    long ops;           /* operations so far */
    long writes;
    bool cut;           /* the power went: nothing more reaches the disk */
    int open_fds[16];
    int nopen;
} disk;

/* Counts an operation: true if it is to do nothing, with errno set; *inside
   if the power goes in the middle of it. */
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
    bool inside;
    if (op_fails(&inside))
        return -1;
    const int fd = simfs_sim_open(name, oflag, 0666);
    if (fd >= 0 && disk.nopen < (int)ARRAYLEN(disk.open_fds))
        disk.open_fds[disk.nopen++] = fd;
    return inside ? -1 : fd;
}

ssize_t sim_write(int fildes, const void *buf, size_t nbyte)
{
    bool inside;
    disk.writes++;
    const bool fails = op_fails(&inside);
    /* what fitted, or what was written before the power went */
    if (inside || (fails && !disk.cut && errno == ENOSPC))
        simfs_sim_write(fildes, buf, nbyte / 2);
    return fails || inside ? -1 : simfs_sim_write(fildes, buf, nbyte);
}

int sim_close(int fildes)
{
    bool inside;
    const bool fails = op_fails(&inside);
    for (int i = 0; i < disk.nopen; i++)
        if (disk.open_fds[i] == fildes)
            disk.open_fds[i] = disk.open_fds[--disk.nopen];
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
    CHECK(!file_exists(new));
    /* fat.c frees the old name first: cut there, the file has neither. */
    if (inside)
        return simfs_sim_remove(old), -1;
    return simfs_sim_rename(old, new);
}

int sim_remove(const char *path)
{
    bool inside;
    if (op_fails(&inside))
        return -1;
    const int rc = simfs_sim_remove(path);
    return inside ? -1 : rc;
}

static void disk_new(enum fault fault, long at)
{
    for (int i = 0; i < disk.nopen; i++)
        simfs_sim_close(disk.open_fds[i]);
    memset(&disk, 0, sizeof(disk));
    disk.fault = fault;
    disk.at = at;
}

/* itunesdb.c's, which the description has no part in */
void itunesdb_art_due(void) {}
void itunesdb_art_back(void) {}
bool itunesdb_art_empty_write(void) { return true; }
bool itunesdb_art_indexed(void) { return true; }
bool itunesdb_art_none(void) { return false; }
bool itunesdb_art_none_remove(void) { return false; }
void itunesdb_covers_wait_begin(void) {}
void itunesdb_covers_wait_end(void) {}
void itunesdb_old_covers_begin(void) {}

/* usb_storage.c's description, over a SysCfg of made-up values */
#define SERIAL "XX000TEST00"
#define GUID   "000A27001234ABCD"
static unsigned char test_syscfg[0x18 + 2 * 20];
static int probed_ramsize = 64;
static unsigned char transfer[512];
static struct { unsigned char *transfer_buffer; } tb = { transfer };
#define DIRECT_ACCESS_DEVICE 0x00
#define IPOD_XML_FILE       "/iPod_Control/Device/SysInfoExtended"
#define IPOD_XML_PAGE       0xf8
#define IPOD_XML_FIRST_PAGE 0xc2
#define IPOD_XML_PAGES      (0x100 - IPOD_XML_FIRST_PAGE)
static char ipod_xml[IPOD_XML_PAGE * IPOD_XML_PAGES + 1];
static int ipod_xml_size;
static char ipod_revision[5] = "1.62";
static bool usb_fallback_plain(void) { return false; }
bool usb_storage_ipod_syscfg_text(const char *tag, char *text, size_t size);
bool usb_storage_load_ipod_xml(void);
#include IDENTITY_SRC

static void make_syscfg(void)
{
    static const unsigned char fwid[16] = {
        0x44, 0x33, 0x22, 0x11, 0xcd, 0xab, 0x34, 0x12, 0x00, 0x27, 0x0a, 0
    };
    memcpy(test_syscfg, "gfCS", 4);
    test_syscfg[0x14] = 2;
    memcpy(test_syscfg + 0x18, "mNrS" SERIAL, 4 + sizeof(SERIAL) - 1);
    memcpy(test_syscfg + 0x2c, "dIwF", 4);
    memcpy(test_syscfg + 0x30, fwid, sizeof(fwid));
}

#define TEXT_SIZE 20000
#define ROTATION  "<key>Rotation</key>\n<integer>0</integer>\n"
#define BACKCOLOR "<key>BackColor</key>\n<string>FFFFFFFF</string>\n"
#define KEY       "<key>1024</key>\n"

/* The firmware's own, Apple's without the format, and the one older
   RockWheels made of Apple's */
static char own[TEXT_SIZE], apple[TEXT_SIZE], older[TEXT_SIZE];

/* Puts now in the place of the first old at or after from, within text. */
static void replace_at(char *text, char *from, const char *old,
                       const char *now)
{
    char *at = strstr(from, old);
    if (!at || strlen(text) + strlen(now) >= TEXT_SIZE + strlen(old))
    {
        fprintf(stderr, "no \"%s\" to replace\n", old);
        exit(2);
    }
    memmove(at + strlen(now), at + strlen(old), strlen(at + strlen(old)) + 1);
    memcpy(at, now, strlen(now));
}

/* AlbumArt's entry of the format, or its list without one */
static char *art_of(char *text)
{
    char *art = strstr(text, "<key>AlbumArt</key>");
    char *end = strstr(art, "</array>"), *key = strstr(art, KEY);
    return key && key < end ? key : art;
}

static void make_texts(void)
{
    check_case = "the texts";
    disk_new(NONE, 0);
    make_syscfg();
    /* no file: the firmware's own is given */
    CHECK(usb_storage_load_ipod_xml());
    strcpy(own, ipod_xml);
    CHECK_EQ(strlen(own), ipod_xml_size);
    CHECK(strstr(own, SERIAL) && strstr(own, GUID) && !strchr(own, '@'));

    strcpy(older, own);
    replace_at(older, art_of(older), BACKCOLOR, ROTATION);
    strcpy(apple, own);
    char *entry = art_of(apple), *past = strstr(entry, "</dict>\n") + 8;
    memmove(entry, past, strlen(past) + 1);
    CHECK(!strncmp(entry, "</array>", 8));
}

/* The rule's answer for text, and into made the text of its change */
static enum ipod_description_shape look(const char *text, char *made)
{
    static char copy[TEXT_SIZE];
    struct ipod_description_edit e;
    strcpy(copy, text);
    const enum ipod_description_shape is =
        ipod_description_look(copy, strlen(copy), &e);
    CHECK(!strcmp(copy, text));
    made[0] = '\0';
    if (is != IPOD_DESCRIPTION_LACKS)
        return is;
    CHECK(e.parts > 0 && e.parts <= (int)ARRAYLEN(e.part));
    char *at = made;
    for (int i = 0; i < e.parts; i++)
    {
        memcpy(at, e.part[i].at, e.part[i].len);
        at += e.part[i].len;
    }
    *at = '\0';
    CHECK(at - made <= IPOD_DESCRIPTION_MAX);
    return is;
}

/* Text is changed into the text want, which lists the format. */
static void changes(const char *what, const char *text, const char *want)
{
    static char made[TEXT_SIZE], again[TEXT_SIZE];
    check_case = what;
    CHECK_EQ(look(text, made), IPOD_DESCRIPTION_LACKS);
    CHECK(!strcmp(made, want));
    CHECK_EQ(look(made, again), IPOD_DESCRIPTION_LISTS);
}

/* The same text with another space between its elements */
static void respaced(const char *text, const char *space, char *to)
{
    for (; *text; text++)
    {
        if (*text != '\n')
            *to++ = *text;
        else
            to = stpcpy(to, space);
    }
    *to = '\0';
}

static void shapes(void)
{
    static char made[TEXT_SIZE], a[TEXT_SIZE], b[TEXT_SIZE];
    check_case = "the firmware's own";
    CHECK_EQ(look(own, made), IPOD_DESCRIPTION_LISTS);
    changes("Apple's, without the format", apple, own);
    changes("an older RockWheel's entry", older, own);

    static const char *const spaces[] = { "", "\r\n", "\n\t\t" };
    for (size_t i = 0; i < ARRAYLEN(spaces); i++)
    {
        respaced(own, spaces[i], b);
        check_case = "the firmware's own, spaced otherwise";
        CHECK_EQ(look(b, made), IPOD_DESCRIPTION_LISTS);
        respaced(apple, spaces[i], a);
        changes("Apple's, spaced otherwise", a, b);
        respaced(older, spaces[i], a);
        changes("an older RockWheel's entry, spaced otherwise", a, b);
    }
    /* the images' own keeps its Rotation */
    CHECK(strstr(own, ROTATION) && strstr(own, ROTATION) < art_of(own));
}

/* A change of a text, by which it is of a shape not known */
struct unknown {
    const char *what, *old, *now;
};

static void unknown_shapes(void)
{
    static char made[TEXT_SIZE], text[TEXT_SIZE];
    /* of the entry in AlbumArt, in each of the two texts that have one */
    static const struct unknown art[] = {
        { "both keys", "<key>Crop</key>",
          ROTATION BACKCOLOR "<key>Crop</key>" },
        { "another size", "<integer>320</integer>",
          "<integer>240</integer>" },
        { "no crop", "<key>Crop</key>\n<false/>\n", "" },
        { "another key", KEY, "<key>1030</key>\n" },
        { "another id", "<integer>1024</integer>", "<integer>1030</integer>" },
        { "a dict within", "<key>Crop</key>\n<false/>",
          "<key>Crop</key>\n<dict>\n</dict>" },
        { "twice", KEY, KEY "<dict>\n</dict>\n" KEY },
        { "a comment", KEY, "<!-- " KEY " -->" },
    };
    for (size_t i = 0; i < 2 * ARRAYLEN(art); i++)
    {
        const struct unknown *u = &art[i / 2];
        strcpy(text, i % 2 ? own : older);
        replace_at(text, art_of(text), u->old, u->now);
        check_case = u->what;
        CHECK_EQ(look(text, made), IPOD_DESCRIPTION_OTHER);
    }
    static const struct unknown back[] = {
        { "no back colour", BACKCOLOR, "" },
        { "black behind", "FFFFFFFF", "00000000" },
    };
    for (size_t i = 0; i < ARRAYLEN(back); i++)
    {
        strcpy(text, own);
        replace_at(text, art_of(text), back[i].old, back[i].now);
        check_case = back[i].what;
        CHECK_EQ(look(text, made), IPOD_DESCRIPTION_OTHER);
    }
    /* of the entry in ImageSpecifications, or the whole, in each text */
    static const struct unknown whole[] = {
        { "the images' without the format", KEY, "<key>1030</key>\n" },
        { "the images' turned", ROTATION,
          "<key>Rotation</key>\n<integer>90</integer>\n" },
        { "the images' without a rotation", ROTATION, "" },
        { "no list of images", "<key>ImageSpecifications</key>",
          "<key>Images</key>" },
        { "cut short", "</plist>", "" },
        { "not XML", "<?xml", "bplis" },
    };
    for (size_t i = 0; i < 3 * ARRAYLEN(whole); i++)
    {
        const struct unknown *u = &whole[i / 3];
        strcpy(text, i % 3 == 0 ? own : i % 3 == 1 ? older : apple);
        /* the images' come first */
        char *from = strstr(text, KEY);
        if (i / 3 > 2)
            from = text;
        replace_at(text, from, u->old, u->now);
        check_case = u->what;
        CHECK_EQ(look(text, made), IPOD_DESCRIPTION_OTHER);
    }
}

/* Text made longer to size bytes, by space after its head */
static void padded(const char *text, size_t size, char *to)
{
    const char *head = strstr(text, "<plist");
    const size_t before = head - text, more = size - strlen(text);
    memcpy(to, text, before);
    memset(to + before, ' ', more);
    strcpy(to + before + more, head);
}

static void limits(void)
{
    static char made[TEXT_SIZE], text[TEXT_SIZE];
    const struct { const char *what, *text; } of[] = {
        { "the most of Apple's", apple },
        { "the most of an older entry", older },
        { "the most of the firmware's own", own },
    };
    for (size_t i = 0; i < ARRAYLEN(of); i++)
    {
        check_case = of[i].what;
        const size_t most = IPOD_DESCRIPTION_MAX - strlen(own)
                            + strlen(of[i].text);
        padded(of[i].text, most, text);
        const enum ipod_description_shape is = look(text, made);
        CHECK_EQ(is, of[i].text == own ? IPOD_DESCRIPTION_LISTS
                                       : IPOD_DESCRIPTION_LACKS);
        if (is == IPOD_DESCRIPTION_LACKS)
        {
            CHECK_EQ(strlen(made), IPOD_DESCRIPTION_MAX);
            CHECK_EQ(look(made, text), IPOD_DESCRIPTION_LISTS);
        }
        padded(of[i].text, most + 1, text);
        CHECK_EQ(look(text, made), IPOD_DESCRIPTION_OTHER);
    }
}

#define FILE_PATH IPOD_XML_FILE
#define KEPT_PATH FILE_PATH ".original"

static void host_put(const char *path, const char *text)
{
    char p[MAX_PATH * 2];
    FILE *f = fopen(simfs_path(path, p, sizeof(p)), "wb");
    if (!f || fputs(text, f) < 0)
    {
        perror(p);
        exit(2);
    }
    fclose(f);
}

/* The file's text; NULL without one */
static const char *host_get(const char *path)
{
    static char text[TEXT_SIZE];
    char p[MAX_PATH * 2];
    FILE *f = fopen(simfs_path(path, p, sizeof(p)), "rb");
    if (!f)
        return NULL;
    text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
    fclose(f);
    return text;
}

static bool host_is(const char *path, const char *text)
{
    const char *is = host_get(path);
    return text ? is && !strcmp(is, text) : !is;
}

static void host_clear(void)
{
    static const char *const names[] = {
        FILE_PATH, FILE_PATH ".tmp", FILE_PATH ".new", FILE_PATH ".old",
        KEPT_PATH, KEPT_PATH ".tmp", KEPT_PATH ".new", KEPT_PATH ".old",
    };
    char p[MAX_PATH * 2];
    for (size_t i = 0; i < ARRAYLEN(names); i++)
        unlink(simfs_path(names[i], p, sizeof(p)));
}

static int leftovers(void)
{
    static const char *const names[] = {
        FILE_PATH ".tmp", FILE_PATH ".new", FILE_PATH ".old",
        KEPT_PATH ".tmp", KEPT_PATH ".new", KEPT_PATH ".old",
    };
    int n = 0;
    for (size_t i = 0; i < ARRAYLEN(names); i++)
        n += host_get(names[i]) != NULL;
    return n;
}

/* What USB gives now, page by page: text, whole, never the older entry */
static void usb_gives(const char *text)
{
    static char given[TEXT_SIZE];
    size_t len = 0;
    disk_new(NONE, 0);
    CHECK(usb_storage_load_ipod_xml());
    for (int page = IPOD_XML_FIRST_PAGE; page < 0x100; page++)
    {
        const int n = fill_ipod_vpd(page);
        if (n <= 4)
            break;
        memcpy(given + len, transfer + 4, n - 4);
        len += n - 4;
    }
    given[len] = '\0';
    CHECK(!strcmp(given, text));
    char *art = art_of(given), *end = strstr(art, "</array>");
    char *turn = strstr(art, "<key>Rotation</key>");
    CHECK(!strncmp(art, KEY, strlen(KEY)) && (!turn || turn > end));
}

/* A file as an iPod has it at boot, and what the boot makes of it */
struct boot_case {
    const char *what;
    const char *file, *kept, *newer; /* the file, its first text, a .new */
    const char *want, *want_kept;
    bool listed;                     /* want lists the format: USB gives it */
};

static long runs, unmended, no_file;

/* The case's boot with one operation failing or cut, then the next */
static void boot_with(const struct boot_case *c, enum fault fault, long at,
                      long *ops)
{
    char what[256];
    snprintf(what, sizeof(what), "%s, op %ld %s", c->what, at,
             fault_names[fault]);
    check_case = what;
    runs++;
    host_clear();
    if (c->file)
        host_put(FILE_PATH, c->file);
    if (c->kept)
        host_put(KEPT_PATH, c->kept);
    if (c->newer)
        host_put(FILE_PATH ".new", c->newer);

    disk_new(fault, at);
    synced_covers_boot();
    if (ops)
        *ops = disk.ops;
    const bool cut = disk.cut;
    /* USB after a failure in this boot: the file mended, or else the
       firmware's own */
    if (!cut)
    {
        const bool mended = host_is(FILE_PATH, c->want);
        unmended += !mended;
        no_file += !host_get(FILE_PATH);
        usb_gives(mended && c->listed ? c->want : own);
    }
    /* the next boot, over what this one left */
    disk_new(NONE, 0);
    synced_covers_boot();
    CHECK(host_is(FILE_PATH, c->want));
    CHECK(host_is(KEPT_PATH, c->want_kept));
    CHECK_EQ(leftovers(), 0);
    /* and one that finds nothing to do */
    disk_new(NONE, 0);
    synced_covers_boot();
    CHECK_EQ(disk.writes, 0);
    CHECK(host_is(FILE_PATH, c->want));
}

static void boots(void)
{
    static char alien[TEXT_SIZE], half[TEXT_SIZE], marked[TEXT_SIZE],
                marked_older[TEXT_SIZE], marked_apple[TEXT_SIZE];
    /* the texts of a file told from the firmware's own by one value */
    strcpy(marked, own);
    replace_at(marked, marked, "<integer>48000</integer>",
               "<integer>48001</integer>");
    strcpy(marked_older, older);
    replace_at(marked_older, marked_older, "<integer>48000</integer>",
               "<integer>48001</integer>");
    strcpy(marked_apple, apple);
    replace_at(marked_apple, marked_apple, "<integer>48000</integer>",
               "<integer>48001</integer>");
    strcpy(alien, marked_older);
    replace_at(alien, art_of(alien), ROTATION, ROTATION BACKCOLOR);
    strcpy(half, marked_older);
    half[strlen(half) / 2] = '\0';

    const struct boot_case cases[] = {
        { "an older RockWheel's file", marked_older, marked_apple, NULL,
          marked, marked_apple, true },
        { "the same without its first text", marked_older, NULL, NULL,
          marked, marked_older, true },
        { "Apple's file", marked_apple, NULL, NULL,
          marked, marked_apple, true },
        { "a mended file", marked, marked_apple, NULL,
          marked, marked_apple, true },
        { "an older RockWheel's, not raised yet", marked_apple, marked_apple,
          marked_older, marked, marked_apple, true },
        { "an older RockWheel's, cut short", marked_apple, marked_apple,
          half, marked, marked_apple, true },
        { "an entry not known", alien, NULL, NULL, alien, NULL, false },
        { "no file", NULL, NULL, NULL, NULL, NULL, false },
    };
    for (size_t i = 0; i < ARRAYLEN(cases); i++)
    {
        const struct boot_case *c = &cases[i];
        check_case = c->what;
        host_clear();
        if (c->file)
            host_put(FILE_PATH, c->file);
        /* before any change of it */
        usb_gives(c->file == marked ? marked : own);
        long ops = 0;
        boot_with(c, NONE, 0, &ops);
        /* One cut short that can't be removed is raised (file_write.c), and
           stays, never given: only the cuts are tried over it. */
        for (long n = 1; n <= ops; n++)
            for (enum fault f = c->newer == half ? CUT_BEFORE : FAIL_EIO;
                 f <= CUT_INSIDE; f++)
                boot_with(c, f, n, NULL);
    }

    /* the Rebuild action's own ask */
    check_case = "the action";
    host_clear();
    disk_new(NONE, 0);
    CHECK_EQ(synced_covers_describe(), DESCRIPTION_NONE);
    host_put(FILE_PATH, marked_older);
    CHECK_EQ(synced_covers_describe(), DESCRIPTION_CHANGED);
    CHECK_EQ(synced_covers_describe(), DESCRIPTION_READY);
    CHECK(host_is(FILE_PATH, marked));
    usb_gives(marked);
    host_put(FILE_PATH, alien);
    CHECK_EQ(synced_covers_describe(), DESCRIPTION_UNKNOWN);
    CHECK(host_is(FILE_PATH, alien));

    /* another iPod's, copied here */
    check_case = "another iPod's";
    strcpy(alien, marked);
    replace_at(alien, alien, GUID, "000A270056780000");
    host_put(FILE_PATH, alien);
    usb_gives(own);
    host_clear();
    check_case = NULL;
    printf("description: %ld boots, the file not mended after %ld failures, "
           "%ld of them with no file\n", runs, unmended, no_file);
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <empty folder>\n", argv[0]);
        return 2;
    }
    check_time_limit(120);
    char p[MAX_PATH * 2];
    mkdir(argv[1], 0777);
    simfs_root(argv[1]);
    mkdir(simfs_path("/iPod_Control", p, sizeof(p)), 0777);
    mkdir(simfs_path("/iPod_Control/Device", p, sizeof(p)), 0777);

    make_texts();
    shapes();
    unknown_shapes();
    limits();
    boots();
    return check_done("description");
}
