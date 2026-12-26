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
#include "config.h"
#include <stdbool.h>
#include <string.h>
#include <ctype.h>
#include "ipod_description.h"

#ifdef HAVE_IPOD_DESCRIPTION
#define KEY_SPECS   "<key>ImageSpecifications</key>"
#define KEY_COVERS  "<key>AlbumArt</key>"
#define KEY_FORMAT  "<key>1024</key>"
#define ID_FORMAT   "<integer>1024</integer>"
#define KEY_ROTATION    "<key>Rotation</key>"
#define NO_ROTATION     "<integer>0</integer>"
#define KEY_BACKCOLOR   "<key>BackColor</key>"
#define WHITE           "<string>FFFFFFFF</string>"

/* where s is in [from, to), the only one there, or NULL */
static const char *only(const char *from, const char *to, const char *s)
{
    const char *at = strstr(from, s);
    if (!at || at + strlen(s) > to)
        return NULL;
    const char *next = strstr(at + 1, s);
    return next && next + strlen(s) <= to ? NULL : at;
}

static bool has(const char *from, const char *to, const char *s)
{
    const char *at = strstr(from, s);
    return at && at < to;
}

static const char *past_space(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

/* The list after a key: from past its <array> to its </array>, with no
   list inside it; false for any other shape */
static bool list_after(const char *text, const char *end, const char *key,
                       const char **from, const char **to)
{
    const char *p = only(text, end, key);
    if (!p)
        return false;
    p = past_space(p + strlen(key));
    if (strncmp(p, "<array>", 7))
        return false;
    p += 7;
    const char *close = strstr(p, "</array>");
    const char *inner = strstr(p, "<array");
    if (!close || (inner && inner < close))
        return false;
    *from = p;
    *to = close;
    return true;
}

/* The format's entry in a list: from its key, the only one there, to past
   its dict, with none inside it; false for any other shape */
static bool entry_in(const char *from, const char *to, const char **entry,
                     const char **past)
{
    const char *key = only(from, to, KEY_FORMAT);
    if (!key)
        return false;
    const char *p = past_space(key + strlen(KEY_FORMAT));
    if (strncmp(p, "<dict>", 6))
        return false;
    p += 6;
    const char *close = strstr(p, "</dict>");
    const char *inner = strstr(p, "<dict");
    if (!close || close + 7 > to || (inner && inner < close))
        return false;
    *entry = key;
    *past = close + 7;
    return true;
}

static void add(struct ipod_description_edit *e, const char *from,
                const char *to)
{
    e->part[e->parts].at = from;
    e->part[e->parts++].len = to - from;
}

static void add_text(struct ipod_description_edit *e, const char *s)
{
    add(e, s, s + strlen(s));
}

/* Adds the covers' entry, made of ImageSpecifications' in [from, to): white
   as BackColor, which Apple's own covers' formats have, in the place of
   Rotation, which they haven't. With Rotation and no BackColor Finder stops
   at the first cover to be padded above and below, one wider than 4:3, and
   writes none after it. False unless that one is 320x240, its Rotation 0. */
static bool add_entry(struct ipod_description_edit *e, const char *from,
                      const char *to)
{
    const char *turn = only(from, to, KEY_ROTATION);
    if (!turn || !only(from, to, ID_FORMAT)
        || !only(from, to, "<integer>320</integer>")
        || !only(from, to, "<integer>240</integer>")
        || has(from, to, KEY_BACKCOLOR))
        return false;
    const char *space = turn + strlen(KEY_ROTATION);
    const char *angle = past_space(space);
    if (strncmp(angle, NO_ROTATION, strlen(NO_ROTATION)))
        return false;
    add(e, from, turn);
    add_text(e, KEY_BACKCOLOR);
    add(e, space, angle);
    add_text(e, WHITE);
    add(e, angle + strlen(NO_ROTATION), to);
    return true;
}

/* Whether [from, to) is e's parts from first on, one after another */
static bool is_parts(const char *from, const char *to,
                     const struct ipod_description_edit *e, int first)
{
    for (int i = first; i < e->parts; i++)
    {
        const size_t len = e->part[i].len;
        if (len > (size_t)(to - from) || memcmp(from, e->part[i].at, len))
            return false;
        from += len;
    }
    return from == to;
}

/* The one change Finder takes: the model's own photo format 1024 (320x240)
   at the end of the AlbumArt list, by add_entry(). A format the model hasn't,
   or another size of one it has, and Finder refuses the iPod. */
enum ipod_description_shape
ipod_description_look(const char *text, size_t len,
                      struct ipod_description_edit *edit)
{
    const char *end = text + len;
    const char *from, *to, *spec_from, *spec_to;
    const char *entry, *past, *spec, *spec_past;
    edit->parts = 0;
    /* XML and whole, within the pages USB gives; a binary list has zeros */
    if (len < 16 || len > IPOD_DESCRIPTION_MAX || strlen(text) != len
        || strncmp(text, "<?xml", 5))
        return IPOD_DESCRIPTION_OTHER;
    /* nothing that can hold the look of a list's end */
    if (strstr(text, "<!--") || strstr(text, "<![CDATA["))
        return IPOD_DESCRIPTION_OTHER;
    const char *last = end;
    while (last > text && isspace((unsigned char)last[-1]))
        last--;
    if (last - text < 8 || strncmp(last - 8, "</plist>", 8))
        return IPOD_DESCRIPTION_OTHER;
    if (!list_after(text, end, KEY_COVERS, &from, &to)
        || !list_after(text, end, KEY_SPECS, &spec_from, &spec_to)
        || !entry_in(spec_from, spec_to, &spec, &spec_past))
        return IPOD_DESCRIPTION_OTHER;
    /* a list of formats by their keys, the last one closed right before
       the list's end */
    const char *tail = to;
    while (tail > from && isspace((unsigned char)tail[-1]))
        tail--;
    if (strncmp(past_space(from), "<key>", 5)
        || tail - from < 7 || strncmp(tail - 7, "</dict>", 7))
        return IPOD_DESCRIPTION_OTHER;

    /* what is before the change, then the entry as it is to be */
    add(edit, text, to);
    if (!add_entry(edit, spec, spec_past))
        return IPOD_DESCRIPTION_OTHER;
    if (has(from, to, KEY_FORMAT) || has(from, to, ID_FORMAT))
    {
        if (!entry_in(from, to, &entry, &past))
            return IPOD_DESCRIPTION_OTHER;
        if (is_parts(entry, past, edit, 1))
            return IPOD_DESCRIPTION_LISTS;
        /* the one older RockWheels added: ImageSpecifications' as it is */
        if (past - entry != spec_past - spec
            || memcmp(entry, spec, past - entry))
            return IPOD_DESCRIPTION_OTHER;
        edit->part[0].len = entry - text;
        add(edit, past, end);
    }
    else
    {
        /* with the space after it, up to the next entry or the list's end */
        add(edit, spec_past, past_space(spec_past));
        add(edit, to, end);
    }
    size_t size = 0;
    for (int i = 0; i < edit->parts; i++)
        size += edit->part[i].len;
    return size > IPOD_DESCRIPTION_MAX ? IPOD_DESCRIPTION_OTHER
                                       : IPOD_DESCRIPTION_LACKS;
}
#endif /* HAVE_IPOD_DESCRIPTION */
