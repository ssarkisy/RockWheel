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
/* The iPod Video's BCM2722 lent to a video: it runs a program that decodes
 * and shows H.264 itself, in place of Apple's vmcs, and the player talks to
 * it by its memory (h264-bcm.c). Threads of the CPU only. */
#ifndef BCM_VIDEO_H
#define BCM_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Starts the program in place of the vmcs, its first frame the framebuffer's,
   and lends the BCM until bcm_video_give_back(). No update of the LCD's
   reaches the screen meanwhile, and the LCD's sleep stops the program and its
   wake starts it again from the same memory, which the caller keeps until
   then. program is word-aligned, size a multiple of 4. About half a second
   dark. False, the usual screen back, if the display is off or it didn't
   start. */
bool bcm_video_start(const void *program, size_t size);
/* The program from its start again, after it stopped answering, unless it has
   been started since bcm_video_running() gave seen, as by the light. False if
   it doesn't run; still lent. */
bool bcm_video_restart(unsigned seen);
/* The program's starts so far while it runs, 0 while it doesn't: asleep,
   waking or given up. A new number means what it held is gone. */
unsigned bcm_video_running(void);
/* A word, or n halfwords, at a word address in the BCM's memory. 0, or below
   it: not running, or the port gave up. */
int bcm_video_read(uint32_t addr, uint32_t *value);
int bcm_video_write(uint32_t addr, uint32_t value);
int bcm_video_write_block(uint32_t addr, const uint16_t *src, uint32_t n);
/* The panel can show white while the program starts and sets its clocks, so
   each start leaves the light out, until this says a picture is up; or no
   light at all, if its time is over. */
void bcm_video_light(void);
/* The vmcs in the program's place, showing the framebuffer; at the next light
   if it is out now. */
void bcm_video_give_back(void);

/* The light is held off by the program's start (backlight-nano_video.c) */
bool bcm_video_light_held(void);

/* The vmcs and the light back for a crash's screen, interrupts off */
void bcm_video_crashed(void);

#endif /* BCM_VIDEO_H */
