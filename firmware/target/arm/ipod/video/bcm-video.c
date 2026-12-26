/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 prokopto-dev (the start's checks and the block write,
 * from ProkBox5g by way of PodBox's lcd-video-bcmfw.c)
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
/* The BCM lent to a video (bcm-video.h), #included at the end of lcd-video.c,
 * whose power-down, start and bounded port it uses for the video's program as
 * for the vmcs. The BCM keeps nothing without power, so each start uploads
 * the program whole. */

#include "backlight.h"

/* The program's info word: the panel's ID in bits 1:0, its setup in 7:4 */
#define BCMA_VIDEO_INFO   0x1E8
#define VIDEO_INFO_MAGIC  0x5042 /* in bits 31:16 */
#define VIDEO_PROGRAM_MIN 0x200
/* off this long between two programs, as PodBox and ProkBox5g keep it */
#define VIDEO_OFF_TICKS   (HZ/10)

/* The port is the player's: the first frame is over, so the tick reads and
   writes nothing */
static bool video_runs(void)
{
    return lcd_state.lent && lcd_state.display_on && !lcd_state.waking
           && !lcd_state.bcm_lost && lcd_state.state == LCD_IDLE;
}

unsigned bcm_video_running(void)
{
    return video_runs() ? video_starts : 0;
}

int bcm_video_read(uint32_t addr, uint32_t *value)
{
    if (!video_runs())
        return -1;
    *value = bcm_read32(addr);
    return lcd_state.bcm_lost ? -1 : 0;
}

/* The BCM drops an address's low two bits, so another one would write in the
   wrong place */
int bcm_video_write(uint32_t addr, uint32_t value)
{
    if ((addr & 3) || !video_runs() || !bcm_write_addr(addr))
        return -1;
    BCM_DATA32 = value;
    return 0;
}

/* The BCM drops a halfword left alone at the end, so it goes with the other
   half of its word as that is */
int bcm_video_write_block(uint32_t addr, const uint16_t *src, uint32_t n)
{
    const uint32_t even = n & ~1u;
    uint32_t word;

    if ((addr & 3) || !video_runs())
        return -1;
    if (even)
    {
        if (!bcm_write_addr(addr))
            return -1;
        if (!((uintptr_t)src & 3))
            lcd_write_data((const fb_data *)src, even);
        else
            for (uint32_t i = 0; i < even; i += 2)
                BCM_DATA32 = src[i] | (uint32_t)src[i + 1] << 16;
    }
    if (n & 1)
    {
        addr += 2 * even;
        if (bcm_video_read(addr, &word) < 0)
            return -1;
        return bcm_video_write(addr, (word & 0xFFFF0000) | src[even]);
    }
    return 0;
}

/* Under bcm_power: whatever runs stops, and the program starts from
   power-off */
static bool video_boot(void)
{
    uint32_t info;

    _backlight_hw_enable(false); /* given up, bcm_sleep() leaves it on */
    bcm_sleep();
    sleep(VIDEO_OFF_TICKS);
    bcm_wake();
    return bcm_video_read(BCMA_VIDEO_INFO, &info) == 0
           && info >> 16 == VIDEO_INFO_MAGIC;
}

/* Under bcm_power */
static void video_end(void)
{
    _backlight_hw_enable(false);
    bcm_sleep();
    lcd_state.lent = false;
    bcm_program = flash_vmcs_offset;
    bcm_program_length = flash_vmcs_length;
    video_light_held = false;
#ifdef HAVE_CPUFREQ_TURBO
    cpu_turbo_hold(TURBO_HOLD_BCM_VIDEO, false);
#endif
    if (backlight_is_lit())
    {
        sleep(VIDEO_OFF_TICKS);
        bcm_wake();
        _backlight_hw_enable(true);
    }
}

bool bcm_video_start(const void *program, size_t size)
{
    bool started = false;

    if (flash_vmcs_length == 0 || size < VIDEO_PROGRAM_MIN || (size & 3)
        || ((uintptr_t)program & 3))
        return false;

    mutex_lock(&bcm_power);
    if (lcd_state.display_on && !lcd_state.lent)
    {
        bcm_sleep();
        lcd_state.lent = true;
        bcm_program = program;
        bcm_program_length = size / 2;
#ifdef HAVE_CPUFREQ_TURBO
        cpu_turbo_hold(TURBO_HOLD_BCM_VIDEO, true);
#endif
        started = video_boot();
        if (!started)
            video_end();
    }
    mutex_unlock(&bcm_power);
    return started;
}

bool bcm_video_restart(unsigned seen)
{
    bool started = false;

    mutex_lock(&bcm_power);
    if (lcd_state.lent)
        started = (video_starts != seen && video_runs()) || video_boot();
    mutex_unlock(&bcm_power);
    return started;
}

/* Under bcm_power, as the backlight's thread waits for that in lcd_awake()
   before it looks at the hold: the two never switch the circuit at once */
void bcm_video_light(void)
{
    mutex_lock(&bcm_power);
    if (video_light_held)
    {
        video_light_held = false;
        if (backlight_is_lit())
            _backlight_hw_enable(true);
    }
    mutex_unlock(&bcm_power);
}

void bcm_video_give_back(void)
{
    mutex_lock(&bcm_power);
    if (lcd_state.lent)
        video_end();
    mutex_unlock(&bcm_power);
}

bool bcm_video_light_held(void)
{
    return video_light_held;
}

void bcm_video_crashed(void)
{
#ifdef HAVE_HANG_CATCHER
    const bool dark = video_light_held;

    video_light_held = false;
    lcd_awake_crash();
    if (dark)
        backlight_hw_crash_on();
#else
    lcd_state.lent = false;
#endif
}
