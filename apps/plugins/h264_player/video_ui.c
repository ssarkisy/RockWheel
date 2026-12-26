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

/* RockWheel's screen over a playing video (video_ui.h), in place of the menu
   and the on-screen display of Rockbox's player. The keys are a stock iPod's:
   the wheel for the volume, or after Select for the place; Previous starts the
   video over, held it winds back, and Next held on; Menu leaves. */

#include "plugin.h"
#include "video_playback.h"
#include "video_ui.h"

#define STRIP_TICKS     (HZ * 4)
/* At most; even, as all of its places */
#ifdef HAVE_HW_VIDEO_AHEAD
#define STRIP_ROWS      34          /* what the iPod Video's decoder has room
                                       for */
#else
#define STRIP_ROWS      48
#endif
#define SIDE            10          /* pixels beside what it shows */
#define GAP             8
#define ICON_W          9
#define BAR_H           6

#define WHEEL_REST      (HZ / 2)    /* the wheel at rest: go to the place */
#define WHEEL_STEPS     240         /* of the wheel through a whole video */
#define WHEEL_STEP_MS   1000        /* the least */
#define HOLD_LOST       HZ          /* no repeat of a held key for so long: its
                                       release was not seen, as with Hold on */
#define HOLD_SPEED      10          /* of the held key's winding at first... */
#define HOLD_DOUBLES_MS 1500        /* ...twice that each so many ms... */
#define HOLD_WHOLE_MS   15000       /* ...until a whole video takes this long */

enum strip
{
    STRIP_NONE = 0,
    STRIP_TIME,
    STRIP_PLACE,        /* the time, its place turned by the wheel */
    STRIP_VOLUME,
};

/* What the strip shows, compared whole: no padding */
struct strip_look
{
    int strip;
    int paused;
    int seconds, left;
    int fill;           /* of SCREEN_W */
    int percent;        /* the volume's */
};

static struct
{
    enum strip strip;   /* until its time */
    long until;
    int rows;
    struct strip_look drawn, rendered;
#ifdef HAVE_HW_VIDEO_AHEAD
    fb_data pixels[SCREEN_W * STRIP_ROWS] __attribute__((aligned(4)));
#else
    bool covers;        /* the planes have it, under what under[] keeps */
    fb_data pixels[SCREEN_W * STRIP_ROWS];
    uint8_t under[SCREEN_W * STRIP_ROWS * 3 / 2];
#endif
    struct frame_buffer_t fb;
} strip;

/* The place being looked for, before the video goes there */
static struct
{
    enum { SEEK_NONE = 0, SEEK_HELD, SEEK_WHEEL } by;
    uint32_t target_ms;
    long since, last;   /* ticks */
    bool play;          /* after a held key's */
} seek;

static bool unplugged;  /* the headphones paused it */

static void strip_show(enum strip what)
{
    strip.strip = what;
    strip.until = *rb->current_tick + STRIP_TICKS;
}

static enum strip strip_now(const struct video_view *view)
{
    if (strip.strip != STRIP_NONE
        && !TIME_BEFORE(*rb->current_tick, strip.until))
        strip.strip = STRIP_NONE;
    if (seek.by != SEEK_NONE)
        return STRIP_PLACE;
    if (strip.strip == STRIP_NONE && view->paused)
        return STRIP_TIME;
    return strip.strip;
}

void video_ui_start(void)
{
    rb->memset(&strip, 0, sizeof(strip));
    rb->memset(&seek, 0, sizeof(seek));
    unplugged = false;
    strip.rows = MIN(rb->font_get(FONT_UI)->height + 14, STRIP_ROWS) & ~1;
    strip.fb.fb_ptr = strip.pixels;
    strip.fb.stride = SCREEN_W;
    strip.fb.elems = SCREEN_W * STRIP_ROWS;
    strip_show(STRIP_TIME);
}

/** The keys **/

static void seek_begin(const struct video_view *view, int by)
{
    seek.by = by;
    seek.target_ms = view->position_ms;
    seek.since = seek.last = *rb->current_tick;
    seek.play = !view->paused;
}

static void seek_move(const struct video_view *view, int64_t by_ms)
{
    const int64_t end = MAX((int64_t)view->duration_ms - 1000, 0);
    const int64_t to = (int64_t)seek.target_ms + by_ms;
    seek.target_ms = MAX(0, MIN(to, end));
    seek.last = *rb->current_tick;
    strip_show(seek.by == SEEK_WHEEL ? STRIP_PLACE : STRIP_TIME);
}

static void seek_end(bool play, struct video_request *request)
{
    request->action = VIDEO_ACTION_SEEK;
    request->target_ms = seek.target_ms;
    request->play = play;
    seek.by = SEEK_NONE;
}

static void key_held(const struct video_view *view, int direction,
                     struct video_request *request)
{
    if (seek.by != SEEK_HELD)
    {
        seek_begin(view, SEEK_HELD);
        seek_move(view, 0);
        if (!view->paused)
        {
            request->action = VIDEO_ACTION_PAUSE;
            request->play = true;
        }
        return;
    }
    const long now = *rb->current_tick;
    const int doubled = MIN((now - seek.since) * (1000 / HZ)
                            / HOLD_DOUBLES_MS, 8);
    const int fastest = MAX((int)(view->duration_ms / HOLD_WHOLE_MS),
                            HOLD_SPEED);
    const int speed = MIN(HOLD_SPEED << doubled, fastest);
    seek_move(view, (int64_t)direction * speed * (now - seek.last)
                    * (1000 / HZ));
}

static void wheel(const struct video_view *view, int direction)
{
    if (strip_now(view) != STRIP_PLACE)
    {
        rb->adjust_volume(direction);
        strip_show(STRIP_VOLUME);
        return;
    }
    if (seek.by == SEEK_HELD)
        return;
    if (seek.by == SEEK_NONE)
        seek_begin(view, SEEK_WHEEL);
    seek_move(view, direction * (int)MAX(view->duration_ms / WHEEL_STEPS,
                                         WHEEL_STEP_MS));
}

/* The place looked for is found: its key let go, or the wheel at rest. */
static bool seek_over(int button, const struct video_view *view,
                      struct video_request *request)
{
    const long quiet = button == ACTION_NONE
                       ? *rb->current_tick - seek.last : 0;
    if (seek.by == SEEK_HELD
        && (button == ACTION_WPS_STOPSEEK || quiet > HOLD_LOST))
        seek_end(seek.play, request);
    else if (seek.by == SEEK_WHEEL
             && (button == ACTION_WPS_NEXT_MODE || quiet > WHEEL_REST))
        seek_end(!view->paused, request);
    else
        return false;
    if (button == ACTION_WPS_NEXT_MODE)
        strip.strip = STRIP_NONE;
    return true;
}

/** The events **/

static void event(int button, const struct video_view *view,
                  void (*close)(void *), struct video_request *request)
{
    switch (button)
    {
#ifdef HAVE_HEADPHONE_DETECTION
        /* the firmware pauses its own music only: as it does, by Settings'
           Pause on Headphone Unplug */
        case SYS_PHONE_UNPLUGGED:
            if (rb->global_settings->unplug_mode == 0)
                break;
            unplugged = !view->paused || (seek.by == SEEK_HELD && seek.play);
            seek.play = false;
            request->action = VIDEO_ACTION_PAUSE;
            break;
        case SYS_PHONE_PLUGGED:
            if (unplugged && view->paused
                && rb->global_settings->unplug_mode > 1)
                request->action = VIDEO_ACTION_PLAY;
            unplugged = false;
            break;
#endif
#ifdef HAVE_IDLE_SLEEP
        case SYS_SLEEP_FLUSH:
            request->action = VIDEO_ACTION_SLEEP;
            return;
#endif
    }
    switch (rb->default_event_handler_ex(button, close, NULL))
    {
        case SYS_USB_CONNECTED:
            request->action = VIDEO_ACTION_USB;
            break;
        case SYS_POWEROFF:
        case SYS_REBOOT:
            request->action = VIDEO_ACTION_LEAVE;
            break;
    }
}

void video_ui_read(const struct video_view *view, int timeout,
                   void (*close)(void *), struct video_request *request)
{
    const int button = rb->get_action(CONTEXT_WPS, timeout);

    request->action = VIDEO_ACTION_NONE;
    request->play = false;
    request->key = button != ACTION_NONE && !(button & SYS_EVENT);
    if (seek.by != SEEK_NONE && seek_over(button, view, request))
        return;
    switch (button)
    {
        case ACTION_NONE:
            break;
        case ACTION_WPS_PLAY:
            unplugged = false;
            strip_show(STRIP_TIME);
            request->action = view->paused ? VIDEO_ACTION_PLAY
                                           : VIDEO_ACTION_PAUSE;
            break;
        case ACTION_WPS_VOLUP:
            wheel(view, 1);
            break;
        case ACTION_WPS_VOLDOWN:
            wheel(view, -1);
            break;
        case ACTION_WPS_NEXT_MODE:
            if (strip_now(view) == STRIP_PLACE)
                strip.strip = STRIP_NONE;
            else
                strip_show(STRIP_PLACE);
            break;
        case ACTION_WPS_SKIPPREV:
            seek_begin(view, SEEK_NONE);
            seek.target_ms = 0;
            seek_end(!view->paused, request);
            strip_show(STRIP_TIME);
            break;
        case ACTION_WPS_SKIPNEXT:
            strip_show(STRIP_TIME);
            break;
        case ACTION_WPS_SEEKBACK:
            key_held(view, -1, request);
            break;
        case ACTION_WPS_SEEKFWD:
            key_held(view, 1, request);
            break;
        case ACTION_WPS_BROWSE:
        case ACTION_WPS_MENU:
        case ACTION_WPS_STOP:
            request->action = VIDEO_ACTION_LEAVE;
            break;
        default:
            event(button, view, close, request);
    }
}

/** The strip **/

static void strip_look(const struct video_view *view, struct strip_look *look)
{
    const uint32_t at = MIN(seek.by != SEEK_NONE ? seek.target_ms
                                                 : view->position_ms,
                            view->duration_ms);

    rb->memset(look, 0, sizeof(*look));
    look->strip = strip_now(view);
    if (look->strip == STRIP_VOLUME)
        look->percent = rb->volume_percent();
    else if (look->strip != STRIP_NONE)
    {
        look->paused = seek.by == SEEK_HELD ? !seek.play : view->paused;
        look->seconds = at / 1000;
        look->left = view->duration_ms / 1000 - look->seconds;
        look->fill = (uint64_t)at * SCREEN_W / MAX(view->duration_ms, 1);
    }
}

bool video_ui_due(const struct video_view *view)
{
    struct strip_look look;
    strip_look(view, &look);
    return rb->memcmp(&look, &strip.drawn, sizeof(look)) != 0;
}

static void time_text(char *text, size_t size, const char *sign, int seconds)
{
    if (seconds >= 3600)
        rb->snprintf(text, size, "%s%d:%02d:%02d", sign, seconds / 3600,
                     seconds / 60 % 60, seconds % 60);
    else
        rb->snprintf(text, size, "%s%d:%02d", sign, seconds / 60,
                     seconds % 60);
}

/* The bar from left to right, filled to fill of SCREEN_W */
static void bar(int left, int right, int fill, bool knob)
{
    const int width = right - left;
    const int y = (strip.rows - BAR_H) / 2;
    const int end = left + fill * width / SCREEN_W;

    rb->lcd_set_foreground(LCD_RGBPACK(96, 96, 96));
    rb->lcd_fillrect(left, y, width, BAR_H);
    rb->lcd_set_foreground(LCD_WHITE);
    rb->lcd_fillrect(left, y, end - left, BAR_H);
    if (!knob)
        return;
    for (int i = 0; i <= BAR_H; i++)
        rb->lcd_hline(end - BAR_H + i, end + BAR_H - i, y + BAR_H / 2 - i);
    for (int i = 1; i <= BAR_H; i++)
        rb->lcd_hline(end - BAR_H + i, end + BAR_H - i, y + BAR_H / 2 + i);
}

static void icon_play(int x, bool paused)
{
    const int middle = strip.rows / 2;
    if (paused)
    {
        rb->lcd_fillrect(x, middle - 5, 3, 11);
        rb->lcd_fillrect(x + 5, middle - 5, 3, 11);
    }
    else
        for (int i = 0; i < ICON_W; i++)
            rb->lcd_vline(x + i, middle - 5 + (i + 1) / 2,
                          middle + 5 - (i + 1) / 2);
}

static void icon_speaker(int x, bool loud)
{
    const int middle = strip.rows / 2;
    rb->lcd_fillrect(x, middle - 2, 3, 5);
    for (int i = 0; i < 4; i++)
        rb->lcd_vline(x + 3 + i, middle - 2 - i, middle + 2 + i);
    if (loud)
    {
        rb->lcd_vline(x + 9, middle - 2, middle + 2);
        rb->lcd_vline(x + 11, middle - 4, middle + 4);
    }
}

static void strip_time(const struct strip_look *look)
{
    char text[16];
    int width, height, field;

    /* room for the longest time, so that the bar stays where it is */
    time_text(text, sizeof(text), "-", look->seconds + look->left);
    for (char *c = text; *c; c++)
        if (*c >= '0' && *c <= '9')
            *c = '0';
    rb->lcd_getstringsize(text, &field, &height);
    const int y = (strip.rows - height) / 2;
    const int from = SIDE + ICON_W + GAP;

    icon_play(SIDE, look->paused);
    time_text(text, sizeof(text), "", look->seconds);
    rb->lcd_putsxy(from, y, text);
    time_text(text, sizeof(text), "-", look->left);
    rb->lcd_getstringsize(text, &width, &height);
    rb->lcd_putsxy(SCREEN_W - SIDE - width, y, text);
    bar(from + field + GAP, SCREEN_W - SIDE - field - GAP, look->fill,
        look->strip == STRIP_PLACE);
}

static void strip_render(const struct strip_look *look)
{
    struct viewport vp;

    if (!rb->memcmp(look, &strip.rendered, sizeof(*look)))
        return;
    strip.rendered = *look;
    rb->memset(&vp, 0, sizeof(vp));
    rb->viewport_set_fullscreen(&vp, SCREEN_MAIN);
    rb->viewport_set_buffer(&vp, &strip.fb, SCREEN_MAIN);
    vp.x = vp.y = 0;
    vp.width = SCREEN_W;
    vp.height = strip.rows;
    vp.font = FONT_UI;
    struct viewport *const last = rb->lcd_set_viewport(&vp);
    rb->memset(strip.pixels, 0, sizeof(strip.pixels));
    rb->lcd_set_drawmode(DRMODE_FG);
    rb->lcd_set_foreground(LCD_WHITE);
    if (look->strip == STRIP_VOLUME)
    {
        icon_speaker(SIDE, false);
        icon_speaker(SCREEN_W - SIDE - 12, true);
        bar(SIDE + 7 + GAP, SCREEN_W - SIDE - 12 - GAP,
            look->percent * SCREEN_W / 100, false);
    }
    else
        strip_time(look);
    rb->lcd_set_viewport(last);
}

#ifndef HAVE_HW_VIDEO_AHEAD
/* The strip's rows of a plane between the screen and what it covers */
static void under_copy(uint8_t *const planes[3], bool back)
{
    uint8_t *under = strip.under;
    for (int i = 0; i < 3; i++)
    {
        const int width = i ? SCREEN_W / 2 : SCREEN_W;
        const int height = i ? SCREEN_H / 2 : SCREEN_H;
        const int rows = i ? strip.rows / 2 : strip.rows;
        uint8_t *const at = planes[i] + (height - rows) * width;
        rb->memcpy(back ? at : under, back ? under : at, rows * width);
        under += rows * width;
    }
}

void video_ui_draw(uint8_t *const planes[3], bool fresh,
                   const struct video_view *view)
{
    struct strip_look look;

    if (strip.covers && !fresh)
        under_copy(planes, true);
    strip_look(view, &look);
    strip.drawn = look;
    strip.covers = look.strip != STRIP_NONE;
    if (!strip.covers)
        return;
    under_copy(planes, false);
    strip_render(&look);
    /* white over the picture at a quarter of its brightness */
    const int top = SCREEN_H - strip.rows;
    const fb_data *white = strip.pixels;
    uint8_t *y = planes[0] + top * SCREEN_W;
    for (int i = 0; i < strip.rows * SCREEN_W; i++)
    {
        const int dark = 12 + (y[i] >> 2);
        y[i] = dark + ((235 - dark) * RGB_UNPACK_GREEN(white[i]) >> 8);
    }
    for (int plane = 1; plane < 3; plane++)
    {
        uint8_t *c = planes[plane] + top / 2 * (SCREEN_W / 2);
        for (int row = 0; row < strip.rows; row += 2)
            for (int x = 0; x < SCREEN_W; x += 2, c++)
                *c = RGB_UNPACK_GREEN(white[row * SCREEN_W + x]) > 127
                     ? 128 : 96 + (*c >> 2);
    }
}
#endif

const fb_data *video_ui_strip(const struct video_view *view, int *rows)
{
    struct strip_look look;

    strip_look(view, &look);
    strip.drawn = look;
    if (look.strip == STRIP_NONE)
        return NULL;
    strip_render(&look);
    *rows = strip.rows;
    return strip.pixels;
}
