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
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "action.h"
#include "audio.h"
#include "backlight.h"
#include "lcd.h"
#include "misc.h"
#include "playback.h"
#include "splash.h"
#include "status.h"
#include "lang.h"
#include "screens.h"
#include "settings.h"
#include "sound.h"
#include "timefuncs.h"
#include "viewport.h"
#include "gui/skin_engine/skin_engine.h"
#include "gui/skin_engine/cover_palette.h"
#include "album_header.h"
#include "night_mode.h"
#include "iap.h"
#include "gui/lyrics.h"
#include "gui/list.h"

/* What the mode has changed, and so what it keeps the old value of */
#define NIGHT_CHANGED_DARK   0x01
#define NIGHT_CHANGED_WHEEL  0x02
#define NIGHT_CHANGED_DIM    0x04
#define NIGHT_CHANGED_LIMIT  0x08

#define POLL_TIME (5 * HZ)
/* Off this long, the iPod boots into the mode the schedule gives rather than
   the one it was left in */
#define LONG_OFF_MINUTES (12 * 60)
/* how far night_seen may lag behind the minute it is */
#define SEEN_STEP_MINUTES 60

static bool theme_changed;
/* Loading the settings calls their callbacks too, which wait for
   night_mode_boot() to sort it all out. */
static bool settings_loaded;
/* counts loads of the theme's files and changes of its colours
   (night_mode_theme_serial()) */
static unsigned int theme_serial;
/* holds any change of the theme for a screen it can change on
   (night_mode_hold_theme()) */
static bool theme_held;

static void theme_set_names(bool dark)
{
    ui_theme_to_settings(dark);
}

void ui_theme_switch(void);
/* Applies the theme with the music going on: only the images change, and
   each keeps the size it had. */
static void theme_apply(void)
{
    /* Skins loaded since that aren't the theme's, as a file picked in the
       browser, may have other fonts and covers' sizes. */
    if (!ui_theme_in_settings())
    {
        ui_theme_switch();
        return;
    }
    /* Whatever the screen shows is drawn anew when it's done. */
    splash(0, ID2P(LANG_THEME_APPLYING));
    cover_palette_theme_changed();
    theme_set_names(global_settings.dark_theme);
    screens[SCREEN_MAIN].set_foreground(UI_SETTINGS_TEXT);
    screens[SCREEN_MAIN].set_background(UI_SETTINGS_GROUND);
    /* For skins that need more memory than they had, the audio buffer gives
       way, and the track starts again where it was, playing or paused. */
    skin_reload_while_playing();
    theme_changed = true;
    theme_serial++;
}

void night_mode_colours_changed(void)
{
    theme_changed = true;
    theme_serial++;
}

bool night_mode_theme_changed(void)
{
    const bool changed = theme_changed;
    theme_changed = false;
    return changed;
}

/* Puts what the mode asks for in the settings, and keeps their old values. */
static void night_settings_on(void)
{
    struct user_settings *const s = &global_settings;

    s->night_changed = 0;
#ifdef HAVE_LCD_COLOR
    /* Not on a greyscale screen, whose looks don't change with Dark Theme
       (UI_DARK_THEME), so that no theme is applied anew for nothing. */
    if (s->night_dark && !s->dark_theme)
    {
        s->night_changed |= NIGHT_CHANGED_DARK;
        s->dark_theme = true;
    }
#endif
    if (s->night_silent)
    {
        s->night_changed |= NIGHT_CHANGED_WHEEL;
        s->night_old_keyclick = s->keyclick;
        s->keyclick = 0;
#ifdef HAVE_HARDWARE_CLICK
        s->night_old_keyclick_hw = s->keyclick_hardware;
        s->keyclick_hardware = false;
#endif
    }
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (s->night_dim)
    {
        s->night_changed |= NIGHT_CHANGED_DIM;
        s->night_old_brightness = s->brightness;
        s->brightness = s->night_brightness;
    }
#endif
    if (s->night_limit)
    {
        s->night_changed |= NIGHT_CHANGED_LIMIT;
        s->night_old_limit = s->volume_limit;
        s->night_old_limit_step = s->volume_limit_step;
        s->night_old_volume = global_status.volume;
        /* With a lower night's volume, the step kept doesn't match the
           limit, so volume_limit_step() gives the night's step meanwhile. */
        s->volume_limit = MIN(s->volume_limit, s->night_volume);
    }
}

/* Puts back what it has changed. The volume goes back up too if the mode
   brought it down, except at the schedule's end while music plays: someone
   may be asleep to it. */
static void night_settings_off(bool by_schedule)
{
    struct user_settings *const s = &global_settings;

    if (s->night_changed & NIGHT_CHANGED_DARK)
        s->dark_theme = false;
    if (s->night_changed & NIGHT_CHANGED_WHEEL)
    {
        s->keyclick = s->night_old_keyclick;
#ifdef HAVE_HARDWARE_CLICK
        s->keyclick_hardware = s->night_old_keyclick_hw;
#endif
    }
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (s->night_changed & NIGHT_CHANGED_DIM)
        s->brightness = s->night_old_brightness;
#endif
    if (s->night_changed & NIGHT_CHANGED_LIMIT)
    {
        const int limit = s->volume_limit;
        s->volume_limit = s->night_old_limit;
        s->volume_limit_step = s->night_old_limit_step;
        if (global_status.volume == limit && s->night_old_volume > limit
            && !(by_schedule && (audio_status() & AUDIO_STATUS_PLAY)))
            global_status.volume = MIN(s->night_old_volume, s->volume_limit);
    }
    s->night_changed = 0;
}

#ifdef HAVE_LCD_TINT
/* Night Shift's green and blue gains, /256, from 10 to 100 %, red unchanged.
   The percent runs evenly in mired from 6500 K at 0 % to 2500 K at 100 %: a
   blackbody's colour there (CIE 1964 10-degree observer, sRGB, gamma 2.2)
   over 6500 K's. Those looked red rather than orange on the iPod Video's
   panel, so each share is raised to a power chosen there by eye at about
   3000 K: 0.73 for green, 1.07 for blue. One table serves every iPod. */
static const unsigned char night_shift_gains[NIGHT_SHIFT_MAX / NIGHT_SHIFT_STEP][2] =
{
    { 247, 227 }, /*  10 %, 5600 K */
    { 239, 201 }, /*  20 %, 4900 K */
    { 231, 178 }, /*  30 %, 4400 K */
    { 224, 157 }, /*  40 %, 4000 K */
    { 217, 138 }, /*  50 %, 3600 K */
    { 210, 121 }, /*  60 %, 3300 K */
    { 203, 106 }, /*  70 %, 3100 K */
    { 197,  92 }, /*  80 %, 2900 K */
    { 191,  80 }, /*  90 %, 2700 K */
    { 185,  68 }, /* 100 %, 2500 K */
};

/* Tints the screen at this strength in percent. With now, the framebuffer's
   picture is sent again, as the display took the last one at the old tint;
   otherwise the next update, which goes out whole, takes it
   (lcd_set_tint()). */
static void night_shift_set(int percent, bool now)
{
    const unsigned int old = lcd_tint;
    const int step = percent / NIGHT_SHIFT_STEP;
    if (step > 0 && step <= (int)ARRAYLEN(night_shift_gains))
        lcd_set_tint(night_shift_gains[step - 1][0], night_shift_gains[step - 1][1]);
    else
        lcd_set_tint(256, 256);
    if (now && lcd_tint != old)
        lcd_update();
}

/* Returns the strength in effect: Night Mode's own while the mode is on and
   it isn't Off, Settings > Display's otherwise. */
static int night_shift_in_effect(int night_percent, int display_percent)
{
    return global_settings.night_mode && night_percent != NIGHT_SHIFT_OFF
           ? night_percent : display_percent;
}

static void night_shift_apply(bool now)
{
    night_shift_set(night_shift_in_effect(global_settings.night_night_shift,
                                          global_settings.night_shift), now);
}
#else
#define night_shift_apply(now) do { } while (0)
#endif

/* Whether the theme on the screen is the dark one while a change of it waits
   for a screen it can change on (theme_can_change_here()), -1 for none
   waiting. */
static int theme_shown_dark = -1;

static void apply_theme(void)
{
    /* Held, the screen keeps the theme from before the change, unless one
       already waits, which says so. */
    if (theme_held)
    {
        if (theme_shown_dark < 0)
            theme_shown_dark = !global_settings.dark_theme;
        return;
    }
    theme_shown_dark = -1;
    theme_apply();
}

void night_mode_hold_theme(bool hold)
{
    theme_held = hold;
}

unsigned int night_mode_theme_serial(void)
{
    return theme_serial;
}

/* Applies what the settings now say, on the screen and in the sound: the
   theme at once only if theme_now, the rest at once always. */
static void night_apply_settings(bool old_dark, int old_volume, bool theme_now)
{
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    backlight_set_brightness(global_settings.brightness);
#endif
    /* Only if the sound changes: setvol() brings up the volume on Now
       Playing. */
    if (global_status.volume != old_volume
        || global_status.volume > global_settings.volume_limit)
        setvol();
#ifdef HAVE_LCD_COLOR
    if (global_settings.dark_theme != old_dark)
    {
        if (theme_now)
            apply_theme();
        else if (theme_shown_dark < 0)
            theme_shown_dark = old_dark;
    }
#else
    /* No theme is applied anew on a greyscale screen (dark_theme_changed()),
       though the night ends with NIGHT_CHANGED_DARK too, which a colour
       iPod's config.cfg may have. Nothing is held for night_mode_poll(), and
       there is no Night Shift to take theme_now. */
    (void)old_dark;
    (void)theme_now;
#endif
    /* Everywhere, a plugin's screen too, from its next update on; at once
       where the theme would change. */
    night_shift_apply(theme_now);
    settings_save();
}

static void night_set(bool on, bool by_schedule, bool theme_now)
{
    const bool old_dark = global_settings.dark_theme;
    const int old_volume = global_status.volume;

    global_settings.night_mode = on;
    night_settings_off(by_schedule);
    if (on)
        night_settings_on();
    night_apply_settings(old_dark, old_volume, theme_now);
}

#if CONFIG_RTC
static bool in_schedule(const struct tm *tm)
{
    const int now = tm->tm_hour * 60 + tm->tm_min;
    const int start = global_settings.night_start, end = global_settings.night_end;

    if (start <= end)
        return start <= now && now < end;
    /* over midnight */
    return now >= start || now < end;
}

/* Returns the minutes since the epoch (mktime()). */
static int minutes_now(const struct tm *tm)
{
    struct tm copy = *tm;
    return (int)(mktime(&copy) / 60);
}
#endif

void night_mode_boot(void)
{
    struct user_settings *const s = &global_settings;

    /* A volume saved in dB of its own becomes the volume bar's step nearest
       it. */
    s->night_volume = volume_step_nearest(s->night_volume);
    if (s->night_volume == 0)
        s->night_volume = volume_steps[1];

#if CONFIG_RTC
    /* Over midnight or not, and if a change of the schedule went by while
       the iPod was off. */
    struct tm *tm = get_time();
    if (s->night_schedule && valid_time(tm))
    {
        const bool in = in_schedule(tm);
        const int now = minutes_now(tm);
        if (in != s->night_was_in || now - s->night_seen >= LONG_OFF_MINUTES
            || now < s->night_seen)
            s->night_mode = in;
        s->night_was_in = in;
        s->night_seen = now;
    }
#endif
    /* The settings are applied after this, so only they are changed. */
    if (s->night_mode && !s->night_changed)
        night_settings_on();
    else if (!s->night_mode && s->night_changed)
        night_settings_off(true);
    ui_theme_set_colour(s->theme_colour, s->tinted_background);
    ui_theme_set_accent(s->classic_colour);
    /* A reset or a loaded file may have changed the theme without
       ui_theme_switch(), and an album's cover was read at the old one's
       size. */
    album_header_forget_cover();
    theme_set_names(s->dark_theme);
    /* The screen is drawn whole after this, at boot or with the settings. */
    night_shift_apply(false);
    settings_loaded = true;
}

/* Only screens that draw again on ACTION_REDRAW, at their top level: the
   skins are read into the plugin buffer, which a plugin, the playlist viewer,
   a list of bookmarks and a list being written all use, and the UI's stack is
   small. A change of schedule can wait for them to be left. */
static bool theme_can_change_here(int context)
{
    const enum current_activity activity = get_current_activity();

    switch (context)
    {
        case CONTEXT_WPS:
            return activity == ACTIVITY_WPS && !status_get_ffmode();
        case CONTEXT_TREE:
            return activity == ACTIVITY_DATABASEBROWSER
                || activity == ACTIVITY_FILEBROWSER;
        case CONTEXT_MAINMENU:
            return activity == ACTIVITY_MAINMENU || activity == ACTIVITY_SETTINGS;
        default:
            return false;
    }
}

/* The schedule goes by on every screen; otherwise a night spent in a plugin,
   say Cover Flow, would go by without the volume limit or the dimming. Only
   the theme waits for a screen it can change on. */
bool night_mode_theme_can_change(int context)
{
    return !theme_held && theme_can_change_here(context & ~ALLOW_SOFTLOCK);
}

static bool hifi_night_suppressed;
static bool hifi_night_was_on;

bool night_mode_poll(int context)
{
    /* A change held, the schedule's or one made over a screen that couldn't
       take it (the Control Center's), is made on the first screen that can. */
    const bool theme_here = night_mode_theme_can_change(context);
    if (theme_here && theme_shown_dark >= 0)
    {
        /* Changed and changed back meanwhile, it isn't read again. */
        const bool changed = global_settings.dark_theme != theme_shown_dark;
        theme_shown_dark = -1;
        if (changed)
        {
            apply_theme();
            return true;
        }
    }

    /* Suspend Night Mode while docked in an Apple iPod Hi-Fi when enabled */
    const bool suppress = iap_hifi_connected() && global_settings.hifi_disable_night;
    if (suppress != hifi_night_suppressed)
    {
        hifi_night_suppressed = suppress;
        if (suppress)
        {
            hifi_night_was_on = global_settings.night_mode;
            if (global_settings.night_mode)
            {
                night_set(false, false, theme_here);
                return theme_here;
            }
        }
        else
        {
            bool want_on = hifi_night_was_on;
#if CONFIG_RTC
            if (global_settings.night_schedule)
            {
                struct tm *tm = get_time();
                if (valid_time(tm))
                {
                    want_on = in_schedule(tm);
                    global_settings.night_was_in = want_on;
                }
            }
#endif
            if (want_on != global_settings.night_mode)
            {
                night_set(want_on, global_settings.night_schedule, theme_here);
                return theme_here;
            }
        }
    }
    if (hifi_night_suppressed)
        return false;
#if CONFIG_RTC
    static long next_poll;

    if (!global_settings.night_schedule || TIME_BEFORE(current_tick, next_poll))
        return false;
    next_poll = current_tick + POLL_TIME;

    struct tm *tm = get_time();
    if (!valid_time(tm))
        return false;
    const bool in = in_schedule(tm);
    /* Not every minute: night_seen is a setting, and each change would make
       the next save write the file. */
    const int now = minutes_now(tm);
    if (now - global_settings.night_seen >= SEEN_STEP_MINUTES
        || now < global_settings.night_seen)
        global_settings.night_seen = now;
    if (in == global_settings.night_was_in)
        return false;
    global_settings.night_was_in = in;
    if (in == global_settings.night_mode)
    {
        settings_save();
        return false;
    }
    night_set(in, true, theme_here);
    return theme_here;
#else
    return false;
#endif
}

void night_mode_settings_loading(void)
{
    settings_loaded = false;
}

void dark_theme_changed(bool dark)
{
    (void)dark;
#ifdef HAVE_LCD_COLOR
    if (settings_loaded)
        apply_theme();
#else
    /* nothing on a greyscale screen, the iPod 4G's, whose looks don't
       change with Dark Theme (UI_DARK_THEME): a Quick Screen's or a
       shortcut's change of it applies no theme anew */
#endif
}

/* For another theme, or skins that aren't the table's, with other fonts,
   skins and covers' sizes: their memory is taken with the music stopped,
   which then goes on from where it was, playing or paused. */
void ui_theme_switch(void)
{
    splash(0, ID2P(LANG_THEME_APPLYING));
    audio_reload_begin();
    cover_palette_theme_changed();
    /* The old theme's fonts go before the new one's come, for their places. */
    list_unload_fonts();
    /* An album's cover was read at the old theme's size. */
    album_header_forget_cover();
    theme_set_names(global_settings.dark_theme);
    screens[SCREEN_MAIN].set_foreground(UI_SETTINGS_TEXT);
    screens[SCREEN_MAIN].set_background(UI_SETTINGS_GROUND);
    /* The list's font and the covers' buffers, then the skins and theirs. */
    settings_apply(true);
    settings_apply_skins();
    lyrics_forget();
    theme_changed = true;
    theme_serial++;
    audio_reload_end();
}

void ui_theme_changed(int theme)
{
    (void)theme;
#ifdef HAVE_LCD_COLOR
    if (settings_loaded)
        ui_theme_switch();
#else
    /* Classic only on a greyscale screen (settings_load_config()), even if
       another is chosen from a Quick Screen or a shortcut. */
    global_settings.ui_theme = UI_THEME_CLASSIC;
#endif
}

void theme_colour_changed(int colour)
{
    if (!settings_loaded)
        return;
    /* Now Playing's text in a cover's colour was made for the old ground. */
    cover_palette_theme_changed();
    ui_theme_set_colour(colour, global_settings.tinted_background);
}

void tinted_background_changed(bool tinted)
{
    if (!settings_loaded)
        return;
    cover_palette_theme_changed();
    ui_theme_set_colour(global_settings.theme_colour, tinted);
}

void classic_colour_changed(int colour)
{
    if (!settings_loaded)
        return;
    ui_theme_set_accent(colour);
}

void dieter_colour_changed(int colour)
{
    (void)colour;
    if (!settings_loaded)
        return;
    ui_theme_signal_changed();
}

void night_mode_changed(bool on)
{
    if (settings_loaded)
        night_set(on, false, true);
}

/* What the mode does has changed: while it's on, it is applied again from
   the values before it, so a change made meanwhile to what it had changed
   lasts only until then. */
void night_settings_chosen(void)
{
    if (global_settings.night_mode)
        night_set(true, false, true);
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    else
        /* the brightness from before Night Mode's was tried out */
        backlight_set_brightness(global_settings.brightness);
#endif
}

void night_action_changed(bool on)
{
    (void)on;
    if (settings_loaded)
        night_settings_chosen();
}

void night_brightness_changed(int value)
{
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (settings_loaded)
        backlight_set_brightness(value);
#else
    (void)value;
#endif
}

#ifdef HAVE_LCD_TINT
/* Settings > Display's Night Shift, as the cursor passes each value: seen at
   once and put back by Menu, except while Night Mode's own strength is in
   effect, which the screen keeps rather than flash. */
void night_shift_changed(int value)
{
    if (settings_loaded)
        night_shift_set(night_shift_in_effect(global_settings.night_night_shift,
                                              value), true);
}

/* Night Mode's Night Shift, from its list as well: seen at once while the
   mode is on, Off as Display's strength. While the mode is off the screen
   stays as it is, as with Dim Screen, rather than flash on and off. */
void night_night_shift_changed(int value)
{
    if (settings_loaded)
        night_shift_set(night_shift_in_effect(value, global_settings.night_shift),
                        true);
}
#endif

/* Turned on, or with its times changed, the schedule goes by the time it is
   now. */
void night_schedule_changed(bool on)
{
#if CONFIG_RTC
    struct tm *tm = get_time();
    if (settings_loaded && on && valid_time(tm))
    {
        const bool in = in_schedule(tm);
        global_settings.night_was_in = in;
        global_settings.night_seen = minutes_now(tm);
        if (in != global_settings.night_mode)
            night_set(in, false, true);
    }
#else
    (void)on;
#endif
}

int night_choice;

const char *night_choice_hint(int choice)
{
    return choice == NIGHT_CHOICE_AUTOMATIC ? str(LANG_HINT_NIGHT_AUTOMATIC) : NULL;
}

#if CONFIG_RTC
const char *night_hours_hint(void)
{
    static char hint[192];
    char start[16], end[16];
    if (!global_settings.night_schedule)
        return NULL;
    night_time_format(start, sizeof(start), global_settings.night_start, NULL);
    night_time_format(end, sizeof(end), global_settings.night_end, NULL);
    snprintf(hint, sizeof(hint), str(LANG_HINT_NIGHT_HOURS), start, end);
    return hint;
}
#endif

int night_mode_choice(void)
{
#if CONFIG_RTC
    if (global_settings.night_schedule)
        return NIGHT_CHOICE_AUTOMATIC;
#endif
    return global_settings.night_mode ? NIGHT_CHOICE_ON : NIGHT_CHOICE_OFF;
}

/* Automatic goes by the time it is now. On and Off stop the schedule, which
   would otherwise turn the mode the other way at its next hour. */
void night_mode_choose(int choice)
{
    if (choice == night_mode_choice())
        return;
#if CONFIG_RTC
    global_settings.night_schedule = choice == NIGHT_CHOICE_AUTOMATIC;
    if (global_settings.night_schedule)
    {
        night_schedule_changed(true);
        settings_save();
        return;
    }
#endif
    const bool on = choice == NIGHT_CHOICE_ON;
    if (on != global_settings.night_mode)
        night_set(on, false, true);
    else
        settings_save();
}

const char *night_time_format(char *buffer, size_t buffer_size, int value,
                              const char *unit)
{
    (void)unit;
    const int hour = value / 60, minute = value % 60;
    if (global_settings.timeformat)
        snprintf(buffer, buffer_size, "%d:%02d %s", hour % 12 ? hour % 12 : 12, minute,
                 hour < 12 ? "AM" : "PM");
    else
        snprintf(buffer, buffer_size, "%02d:%02d", hour, minute);
    return buffer;
}
