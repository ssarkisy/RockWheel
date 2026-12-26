/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 David Cormier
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

#include "plugin.h"
#include "video_playback.h"

/* An MP4 without video, such as AAC music: played as audio. It takes the
 * queue's place. */
static enum plugin_status play_audio(const char *path)
{
    if (!rb->warn_on_pl_erase())
        return PLUGIN_OK;
    if (rb->playlist_create(NULL, NULL) < 0 ||
        rb->playlist_insert_track(NULL, path, PLAYLIST_INSERT_LAST,
                                  false, true) < 0)
        return PLUGIN_ERROR;
    rb->playlist_start(0, 0, 0);
    return PLUGIN_GOTO_WPS;
}

enum plugin_status plugin_start(const void *parameter)
{
    const char *path = parameter;
    size_t buffer_size = 0;
    void *buffer;
    enum video_result result;

    if (path == NULL || path[0] == '\0')
        return PLUGIN_ERROR;
    /* stopped as by the user, which keeps the music's place: taking its memory
     * only cuts it off */
    rb->audio_stop();
    buffer = rb->plugin_get_audio_buffer(&buffer_size);
    if (buffer == NULL || buffer_size == 0)
        return PLUGIN_ERROR;
    result = video_h264_play(path, buffer, buffer_size);
    rb->button_clear_pressed();
    if (result == VIDEO_FOR_USB)
        return PLUGIN_USB_CONNECTED;
    return result == VIDEO_NO_VIDEO ? play_audio(path) : PLUGIN_OK;
}
