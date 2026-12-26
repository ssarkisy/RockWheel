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
 * The list of videos an import fills, as it is, for the tests that link
 * itunesdb.c on a target with Videos; test_itunesdb.c builds it itself.
 *
 ****************************************************************************/
#include "config.h"

#ifdef HAVE_VIDEOS_MENU
#include "metadata.h"
#include "video_library.c"

unsigned int probe_file_format(const char *filename)
{
    (void)filename;
    return AFMT_UNKNOWN;
}
#endif
