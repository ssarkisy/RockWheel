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
#ifndef _IPOD_DESCRIPTION_H
#define _IPOD_DESCRIPTION_H

#include "config.h"
#include <stddef.h>

/* The iPod Video's description, iPod_Control/Device/SysInfoExtended, in the
   shape Apple's firmware gives it: XML whose AlbumArt list holds its formats
   by their keys, as no plist writer makes it, and which another program's
   rewrite of the file doesn't keep. One rule for the two that read the
   file: the boot and the Rebuild action add the photo format 1024
   (320x240) to a file of that shape, or mend its entry
   (apps/synced_covers.c), and USB gives the computer the file only when it
   is this iPod's and lists the format so, else the firmware's own
   description, which does (usb_storage.c). */

#if defined(IPOD_VIDEO) && !defined(BOOTLOADER)
#define HAVE_IPOD_DESCRIPTION

/* the most of it USB gives: 62 pages of 248 bytes (usb_storage.c) */
#define IPOD_DESCRIPTION_MAX 15376

enum ipod_description_shape
{
    IPOD_DESCRIPTION_OTHER,  /* not of that shape, or longer than
                                IPOD_DESCRIPTION_MAX; or with no 320x240
                                entry of the format in ImageSpecifications,
                                another one than the two below in AlbumArt,
                                or no room for the change */
    IPOD_DESCRIPTION_LISTS,  /* lists the format, its entry with BackColor,
                                as Finder writes every cover by it */
    IPOD_DESCRIPTION_LACKS,  /* without the format, or with the entry older
                                RockWheels added, with Rotation and no
                                BackColor: *edit makes it list it, within
                                IPOD_DESCRIPTION_MAX */
};

/* The text to be: its parts one after another, of the text looked at and of
   the rule's own. */
struct ipod_description_edit
{
    int parts;
    struct { const char *at; size_t len; } part[8];
};

/* The shape of a file read whole, len bytes at text, a zero at text[len].
   edit is meaningful only for IPOD_DESCRIPTION_LACKS, while text stays.
   Reads text alone: no file, no allocation. */
enum ipod_description_shape
ipod_description_look(const char *text, size_t len,
                      struct ipod_description_edit *edit);
#endif

#endif /* _IPOD_DESCRIPTION_H */
