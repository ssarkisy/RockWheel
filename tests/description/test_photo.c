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


/* The iPod photo's description as USB gives it: usb_storage.c's code taken
   out as it is (utils/ipodvpd/extract_identity.py), over files with the photo
   format 1013 listed for the covers, or not, in each way it may be. The texts
   are the firmware's own description with made-up identifiers. */

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>
#include "system.h"
#include "file.h"
#include "hwcompat.h"
#include "stubs.h"
#include "check.h"

#define SERIAL "XX000TEST00"
#define GUID   "000A27001234ABCD"
static unsigned char test_syscfg[0x18 + 2 * 20];
static unsigned long test_revision = 0x60004;
#undef IPOD_HW_REVISION
#define IPOD_HW_REVISION test_revision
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
bool usb_storage_ipod_serial(char *serial);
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
#define MOST      (IPOD_XML_PAGE * IPOD_XML_PAGES)
#define ROTATION  "<key>Rotation</key>\n<integer>270</integer>\n"
#define BACKCOLOR "<key>BackColor</key>\n<string>FFFFFFFF</string>\n"
#define KEY       "<key>1013</key>\n"
#define ID        "<integer>1013</integer>"

/* The firmware's own; Finder's with the format among the images alone; and
   the one older RockWheels made of that */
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

static char file_path[MAX_PATH * 2];

/* What USB gives with text as the file, or without one, page by page; the
   file stays as it was. */
static void gives(const char *what, const char *text, const char *want)
{
    static char given[TEXT_SIZE], left[TEXT_SIZE];
    check_case = what;
    unlink(file_path);
    FILE *f;
    if (text)
    {
        f = fopen(file_path, "wb");
        if (!f || fputs(text, f) < 0)
            exit(2);
        fclose(f);
    }
    CHECK(usb_storage_load_ipod_xml());
    CHECK_EQ(strlen(ipod_xml), ipod_xml_size);
    size_t len = 0;
    for (int page = IPOD_XML_FIRST_PAGE; page < 0x100; page++)
    {
        const int n = fill_ipod_vpd(page);
        if (n <= 4)
            break;
        memcpy(given + len, transfer + 4, n - 4);
        len += n - 4;
    }
    given[len] = '\0';
    if (want)
        CHECK(!strcmp(given, want));
    else
        strcpy(own, given);
    f = fopen(file_path, "rb");
    CHECK_EQ(!!f, !!text);
    if (f)
    {
        left[fread(left, 1, sizeof(left) - 1, f)] = '\0';
        fclose(f);
        CHECK(!strcmp(left, text));
    }
}

static void make_texts(void)
{
    make_syscfg();
    gives("no file", NULL, NULL);
    CHECK(strstr(own, SERIAL) && strstr(own, GUID) && !strchr(own, '@'));
    /* the covers' is turned, on white; the images' has the turn alone */
    char *art = art_of(own), *images = strstr(own, KEY);
    CHECK(images < art && !strncmp(art, KEY, strlen(KEY)));
    char *turn = strstr(art, ROTATION BACKCOLOR "</dict>\n</array>");
    CHECK(turn && turn < strstr(art, "</dict>"));
    CHECK(strstr(images, BACKCOLOR) > strstr(images, "</dict>"));
    CHECK(strstr(images, ROTATION) < strstr(images, "</dict>"));

    /* told from the firmware's own by one value, so that what is given of a
       file is */
    replace_at(own, own, "<integer>48000</integer>",
               "<integer>48001</integer>");
    strcpy(older, own);
    replace_at(older, art_of(older), BACKCOLOR, "");
    strcpy(apple, own);
    char *entry = art_of(apple), *past = strstr(entry, "</dict>\n") + 8;
    memmove(entry, past, strlen(past) + 1);
    CHECK(!strncmp(entry, "</array>", 8));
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

/* The list of the covers before that of the images */
static void covers_first(const char *text, char *to)
{
    const char *images = strstr(text, "<key>ImageSpecifications</key>");
    const char *art = strstr(text, "<key>AlbumArt</key>");
    const char *past = strstr(art, "</array>\n") + 9;
    snprintf(to, TEXT_SIZE, "%.*s%.*s%.*s%s", (int)(images - text),
             text, (int)(past - art), art, (int)(art - images), images, past);
}

int main(int argc, char **argv)
{
    static char text[TEXT_SIZE], want[TEXT_SIZE], firmware[TEXT_SIZE];
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <empty folder>\n", argv[0]);
        return 2;
    }
    check_time_limit(60);
    char p[MAX_PATH * 2];
    mkdir(argv[1], 0777);
    simfs_root(argv[1]);
    mkdir(simfs_path("/iPod_Control", p, sizeof(p)), 0777);
    mkdir(simfs_path("/iPod_Control/Device", p, sizeof(p)), 0777);
    simfs_path(IPOD_XML_FILE, file_path, sizeof(file_path));

    make_texts();
    strcpy(firmware, own);
    replace_at(firmware, firmware, "<integer>48001</integer>",
               "<integer>48000</integer>");
    gives("no file", NULL, firmware);
    gives("the format among the images alone", apple, own);
    gives("an older RockWheel's entry", older, own);
    gives("the entry as it is to be", own, own);

    covers_first(apple, text);
    covers_first(own, want);
    gives("the covers' list first", text, want);
    covers_first(older, text);
    gives("the covers' list first, an older entry", text, want);

    /* Apple's 1.2.1 and its disk mode: 1020 in 1013's place */
    strcpy(text, apple);
    replace_at(text, text, KEY, "<key>1020</key>\n");
    replace_at(text, text, ID, "<integer>1020</integer>");
    gives("no such format", text, text);

    static const struct { const char *what, *old, *now; } unknown[] = {
        { "another key", KEY, "<key>1030</key>\n" },
        { "a dict within", "<key>Crop</key>\n<false/>",
          "<key>Crop</key>\n<dict>\n</dict>" },
        { "no dict", KEY "<dict>", KEY "<string/>\n<dict>" },
    };
    for (size_t i = 0; i < ARRAYLEN(unknown); i++)
    {
        strcpy(text, older);
        replace_at(text, art_of(text), unknown[i].old, unknown[i].now);
        gives(unknown[i].what, text, firmware);
    }
    strcpy(text, own);
    text[strlen(text) / 2] = '\0';
    gives("cut short", text, firmware);
    strcpy(text, own);
    replace_at(text, text, GUID, "000A270056780000");
    gives("another iPod's", text, firmware);

    /* the pages' most: with the format, or as it was where it has no room;
       an older entry isn't given without its ground */
    const size_t entry = strlen(own) - strlen(apple);
    const size_t ground = strlen(own) - strlen(older);
    padded(apple, MOST - entry, text);
    padded(own, MOST, want);
    gives("room for the format", text, want);
    padded(apple, MOST - entry + 1, text);
    gives("no room for the format", text, text);
    padded(older, MOST - ground, text);
    gives("room for the ground", text, want);
    padded(older, MOST - ground + 1, text);
    gives("no room for the ground", text, firmware);
    gives("the most", want, want);
    padded(own, MOST + 1, text);
    gives("one too long", text, firmware);

    check_case = "its updater";
    test_revision = 0x60000;
    unlink(file_path);
    CHECK(usb_storage_load_ipod_xml());
    CHECK(strcmp(ipod_xml, firmware));
    return check_done("description, the photo's");
}
