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
#include "system.h"
#include "kernel.h"
#include "action.h"
#include "lang.h"
#include "list_covers.h"
#include "menu.h"
#include "misc.h"
#include "plugin.h"
#include "root_menu.h"
#include "settings.h"
#include "splash.h"
#include "string-extra.h"
#include "tagtree.h"
#include "timefuncs.h"
#include "gui/list.h"
#include "gui/transition.h"
#include "video_library.h"
#include "video_places.h"
#include "videos_screen.h"

#define PLAYER VIEWERS_DIR "/h264_player.rock"

/* As a stock iPod's: the kinds; a kind's shows or artists; the seasons of a
   show with more than one; the videos. Movies have no groups. Over the kinds,
   while there are any, the videos begun, the last watched first. */
enum page_type { PAGE_KINDS, PAGE_BEGUN, PAGE_GROUPS, PAGE_SEASONS, PAGE_VIDEOS,
                 PAGES };

/* A run of the sorted list: a page's, or what a row stands for */
struct run
{
    int first, count;
};

struct page
{
    enum page_type type;
    struct run of;
    int sel;
    bool all;       /* opened from the artists' All */
};

/* A video begun: its number in the list, how far, and its length if iTunesDB
   has none */
struct begun
{
    int video;
    uint32_t ms, length;
};

/* The page shown is the last of these; the list, those begun and the page's
   rows are in the plugins' buffer. */
static struct
{
    struct page stack[PAGES];
    int depth;
    struct video_list list;
    struct begun *begun;
    int begun_count;
    int played;         /* the one of those that the player has, or -1 */
    struct run *rows;
    int count;
    char *rest;         /* the buffer after them */
    size_t rest_size;
    unsigned gen;       /* its plugin_buffer_gen() */
    bool covers;        /* Covers in Lists has theirs */
} vs;

/* A page function's results besides the screens to go to */
#define V_BACK   (-100)     /* to the page under it */
#define V_OPENED (-101)     /* another page over it */
#define V_AGAIN  (-102)     /* the plugins' buffer was lent: read again */

static const struct video *row_video(int row)
{
    return &vs.list.videos[vs.rows[row].first];
}

static const struct page *page_shown(void)
{
    return &vs.stack[vs.depth];
}

static bool lent(void)
{
    return plugin_buffer_gen() != vs.gen;
}

/* Reads which videos were begun, into the rest of the buffer. */
static void load_begun(void)
{
    struct video_place *const places = (struct video_place *)vs.rest;
    int *const videos = (int *)(places + VIDEO_PLACES_MOST);
    vs.begun = (struct begun *)vs.rest;
    vs.begun_count = 0;
    if (vs.rest_size < VIDEO_PLACES_MOST * (sizeof(*places) + sizeof(*videos)))
        return;
    const int count = video_places_read(places, VIDEO_PLACES_MOST);
    video_places_match(places, count, &vs.list, videos);
    /* each takes less than the place it is made of, over those before it */
    _Static_assert(sizeof(struct begun) <= sizeof(struct video_place),
                   "one written over places not read yet");
    for (int i = 0; i < count; i++)
    {
        if (videos[i] < 0)
            continue;
        const struct video_place place = places[i];
        vs.begun[vs.begun_count++] = (struct begun){
            videos[i], video_place_ms(&place, vs.list.videos[videos[i]].length),
            place.length
        };
    }
    vs.rest += vs.begun_count * sizeof(struct begun);
    vs.rest_size -= vs.begun_count * sizeof(struct begun);
}

/* That of a video, NULL if it isn't begun */
static const struct begun *begun_of(int video)
{
    for (int i = 0; i < vs.begun_count; i++)
    {
        if (vs.begun[i].video == video)
            return &vs.begun[i];
    }
    return NULL;
}

static bool load(void)
{
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf)
        return false;
    vs.gen = plugin_buffer_gen();
    char *at = ALIGN_UP(buf, sizeof(uint32_t));
    size -= at - buf;
    const size_t used = ALIGN_UP(video_library_load(&vs.list, at, size),
                                 sizeof(uint32_t));
    if (!used || used >= size)
        return false;
    vs.rest = at + used;
    vs.rest_size = size - used;
    load_begun();
    /* the covers' memory, if the setting was turned on while music played */
    list_covers_apply();
    vs.covers = list_covers_videos();
    return true;
}

/* The list again after the buffer was lent, as to the player: the pages open
   stay, on the rows they were on. */
static bool load_again(void)
{
    const int had = vs.begun_count > 0;
    if (!load())
        return false;
    /* the row of those begun came or went over the kinds' */
    const int has = vs.begun_count > 0;
    vs.stack[0].sel = MAX(vs.stack[0].sel + has - had, 0);
    struct page *const page = &vs.stack[vs.depth];
    if (page->type != PAGE_BEGUN)
        return true;
    if (!has)
    {
        vs.depth--;
        return true;
    }
    page->of = (struct run){ vs.begun[0].video, vs.begun_count };
    /* the one played is the last watched now, or watched to its end */
    for (int i = 0; i < vs.begun_count; i++)
    {
        if (vs.begun[i].video == vs.played)
            page->sel = i;
    }
    vs.played = -1;
    return true;
}

/** rows **/

static bool same_row(enum page_type type, const struct video *a,
                     const struct video *b)
{
    switch (type)
    {
        case PAGE_KINDS:
            return a->kind == b->kind;
        case PAGE_GROUPS:
            return !strcmp(video_text(&vs.list, a->group),
                           video_text(&vs.list, b->group));
        case PAGE_SEASONS:
            return a->season == b->season;
        default:
            return false;
    }
}

/* Splits a run into a page's rows. Returns how many. */
static int make_rows(enum page_type type, struct run of)
{
    const int room = vs.rest_size / sizeof(struct run);
    int n = 0;
    vs.rows = (struct run *)vs.rest;
    if (type == PAGE_BEGUN)
    {
        for (; n < MIN(vs.begun_count, room); n++)
            vs.rows[n] = (struct run){ vs.begun[n].video, 1 };
        return n;
    }
    /* Those begun first, a row of no videos of the list's order. */
    if (type == PAGE_KINDS && vs.begun_count > 0 && room > 0)
        vs.rows[n++] = (struct run){ vs.begun[0].video, 0 };
    for (int i = of.first; i < of.first + of.count; i++)
    {
        const struct video *v = &vs.list.videos[i];
        if (i > of.first && same_row(type, v, v - 1))
            vs.rows[n - 1].count++;
        else if (n < room)
            vs.rows[n++] = (struct run){ i, 1 };
        else
            break;
    }
    /* Music Videos' artists have All over them, as a stock iPod's. */
    if (type == PAGE_GROUPS && n > 1 && n < room
        && vs.list.videos[of.first].kind == VIDEO_MUSIC_VIDEO)
    {
        memmove(vs.rows + 1, vs.rows, n * sizeof(struct run));
        vs.rows[0] = of;
        n++;
    }
    return n;
}

static bool row_is_all(int row)
{
    return page_shown()->type == PAGE_GROUPS && row == 0 && vs.count > 1
           && vs.rows[0].count == page_shown()->of.count;
}

static bool row_is_begun(int row)
{
    return page_shown()->type == PAGE_KINDS && vs.rows[row].count == 0;
}

static const char *kind_name(int kind)
{
    static const int names[VIDEO_KINDS] = {
        [VIDEO_MOVIE] = LANG_MOVIES,
        [VIDEO_TV_SHOW] = LANG_TV_SHOWS,
        [VIDEO_MUSIC_VIDEO] = LANG_MUSIC_VIDEOS,
        [VIDEO_PODCAST] = LANG_VIDEO_PODCASTS,
    };
    return str(names[kind]);
}

static const char *group_name(const struct video *v)
{
    const char *name = video_text(&vs.list, v->group);
    if (*name)
        return name;
    return v->kind == VIDEO_MUSIC_VIDEO ? str(LANG_UNKNOWN_ARTIST)
                                        : str(LANG_TAGNAVI_UNTAGGED);
}

static const char *row_name(int row, void *data, char *buf, size_t size)
{
    (void)data;
    if (row < 0 || row >= vs.count)
        return "";
    const struct video *v = row_video(row);
    switch (page_shown()->type)
    {
        case PAGE_KINDS:
            return row_is_begun(row) ? (const char *)str(LANG_VIDEOS_CONTINUE)
                                     : kind_name(v->kind);
        case PAGE_GROUPS:
            return row_is_all(row) ? (const char *)str(LANG_ALL)
                                   : group_name(v);
        case PAGE_SEASONS:
            snprintf(buf, size, str(LANG_SEASON), v->season);
            return buf;
        default:
            return video_text(&vs.list, v->title);
    }
}

/* "4 episodes" under a show or a season; a podcast's as Podcasts has them */
static const char *episodes_text(int row, char *buf, size_t size)
{
    const int count = vs.rows[row].count;
    const char *text = row_video(row)->kind == VIDEO_PODCAST
        ? plural_str(count, LANG_EPISODES_ONE, LANG_EPISODES_FEW,
                     LANG_EPISODES_MANY)
        : plural_str(count, LANG_TV_EPISODES_ONE, LANG_TV_EPISODES_FEW,
                     LANG_TV_EPISODES_MANY);
    snprintf(buf, size, text, count);
    return buf;
}

/* "2 videos" under an artist, whose rows have a second line beside a cover */
static const char *videos_text(int row, char *buf, size_t size)
{
    const int count = vs.rows[row].count;
    snprintf(buf, size, plural_str(count, LANG_ARTIST_VIDEOS_ONE,
                                   LANG_ARTIST_VIDEOS_FEW,
                                   LANG_ARTIST_VIDEOS_MANY), count);
    return buf;
}

/* "12:05 / 43:20" of a video begun, in the player's form of time, or the length
   of another, "43 min": "" without it */
static void video_time(const struct video *v, const struct begun *begun,
                       char *buf, size_t size)
{
    buf[0] = '\0';
    if (begun)
    {
        char watched[16], all[16];
        const uint32_t length = v->length ? v->length : begun->length;
        format_time(watched, sizeof(watched), begun->ms);
        format_time(all, sizeof(all), length);
        snprintf(buf, size, length ? "%s / %s" : "%s", watched, all);
    }
    else if (v->length)
        tagtree_minutes_text((v->length + 30000) / 60000, buf, size);
}

/* An episode's date and a video's length, as Podcasts has an episode's: "9
   Nov · 22 min"; in All an artist before the length, and among those begun a
   show too: a long one is cut short, not the time */
static const char *video_line(int row, char *buf, size_t size)
{
    const struct video *v = row_video(row);
    const bool mixed = page_shown()->type == PAGE_BEGUN;
    char time[48];
    size_t len = 0;
    buf[0] = '\0';
    if (mixed)
        len = strlcpy(buf, video_text(&vs.list, v->group), size);
    else if (v->kind == VIDEO_PODCAST && v->date)
        len = tagtree_date_text(v->date, buf, size);
    else if (page_shown()->all)
        len = strlcpy(buf, group_name(v), size);
    video_time(v, begun_of(vs.rows[row].first), time, sizeof(time));
    if (time[0] && len < size)
        snprintf(buf + len, size - len, "%c%s%s", SUBLINE_TAIL,
                 len ? " \xc2\xb7 " : "", time); /* U+00B7 */
    return buf[0] ? buf : NULL;
}

static const char *row_subline(int row, void *data, char *buf, size_t size)
{
    (void)data;
    if (row < 0 || row >= vs.count)
        return NULL;
    if (page_shown()->type == PAGE_VIDEOS || page_shown()->type == PAGE_BEGUN)
        return video_line(row, buf, size);
    return row_video(row)->kind == VIDEO_MUSIC_VIDEO
           ? videos_text(row, buf, size) : episodes_text(row, buf, size);
}

/* Half a dot after the name of a video begun: not where all are */
static bool row_half_dot(int row, void *data)
{
    (void)data;
    return row >= 0 && row < vs.count && page_shown()->type == PAGE_VIDEOS
           && begun_of(vs.rows[row].first);
}

/* The rows with a cover at their left: all but the kinds and a show's episodes,
   as Podcasts' episodes have none. */
static bool page_covers(void)
{
    const struct page *page = page_shown();
    const int kind = vs.list.videos[page->of.first].kind;
    return vs.covers && page->type != PAGE_KINDS
           && (page->type != PAGE_VIDEOS || kind == VIDEO_MOVIE
               || kind == VIDEO_MUSIC_VIDEO);
}

/* A row's cover, its first video's that has one: 0 for none. An episode among
   those begun has its season's or its podcast's, the only one kept of them. */
static int row_cover_number(int row)
{
    if (row < 0 || row >= vs.count || row_is_all(row))
        return 0;
    const struct video *const videos = vs.list.videos;
    struct run r = vs.rows[row];
    const struct video *v = &videos[r.first];
    if (page_shown()->type == PAGE_BEGUN
        && (v->kind == VIDEO_TV_SHOW || v->kind == VIDEO_PODCAST))
    {
        const enum page_type of = v->kind == VIDEO_TV_SHOW ? PAGE_SEASONS
                                                           : PAGE_GROUPS;
        while (r.first > 0 && videos[r.first - 1].kind == v->kind
               && same_row(PAGE_GROUPS, v, &videos[r.first - 1])
               && same_row(of, v, &videos[r.first - 1]))
        {
            r.first--;
            r.count++;
        }
    }
    while (r.count > 1 && !videos[r.first].cover)
    {
        r.first++;
        r.count--;
    }
    return videos[r.first].cover;
}

static int row_cover(int row, void *data, const fb_data **pixels)
{
    (void)data;
    if (row < 0 || row >= vs.count || row_is_all(row))
        return LIST_COVER_NONE;
    const int cover = list_covers_video(row_cover_number(row), pixels);
    return cover != LIST_COVER_NONE ? cover
           : row_video(row)->kind == VIDEO_PODCAST ? LIST_COVER_NOTE
           : LIST_COVER_FILM;
}

/* The rows' covers are read, then those of a screen each way. */
static void before_draw(struct gui_synclist *list)
{
    const int first = list->start_item[SCREEN_MAIN];
    const int shown = list_get_nb_lines(list, SCREEN_MAIN);
    list_covers_frame();
    list_covers_draw_soon(list);
    for (int i = 0; i < shown; i++)
        list_covers_video_ahead(row_cover_number(first + shown + i));
    for (int i = 1; i <= shown; i++)
        list_covers_video_ahead(row_cover_number(first - i));
}

static bool row_has_children(int row, void *data)
{
    (void)row; (void)data;
    return page_shown()->type != PAGE_VIDEOS && page_shown()->type != PAGE_BEGUN;
}

/* A page's title: the row it was opened from. */
static const char *page_title(char *buf, size_t size)
{
    if (vs.depth == 0)
        return str(LANG_VIDEOS);
    if (page_shown()->type == PAGE_BEGUN)
        return str(LANG_CONTINUE_WATCHING);
    const struct video *v = &vs.list.videos[page_shown()->of.first];
    switch (vs.stack[vs.depth - 1].type)
    {
        case PAGE_SEASONS:
            snprintf(buf, size, str(LANG_SEASON), v->season);
            return buf;
        case PAGE_GROUPS:
            return page_shown()->all ? kind_name(v->kind) : group_name(v);
        default:
            return kind_name(v->kind);
    }
}

/** pages **/

static bool open_page(int row)
{
    const struct page *under = page_shown();
    const struct video *v = row_video(row);
    struct page page = { .of = vs.rows[row], .type = PAGE_VIDEOS };
    if (under->type == PAGE_KINDS && row_is_begun(row))
    {
        page.type = PAGE_BEGUN;
        page.of.count = vs.begun_count;
    }
    else if (under->type == PAGE_KINDS && v->kind != VIDEO_MOVIE)
        page.type = PAGE_GROUPS;
    else if (under->type == PAGE_GROUPS && v->kind == VIDEO_TV_SHOW
             && v[page.of.count - 1].season != v->season)
        page.type = PAGE_SEASONS;
    page.all = row_is_all(row);
    if (vs.depth + 1 >= PAGES)
        return false;
    vs.stack[++vs.depth] = page;
    return true;
}

/* Plays a row's video. It takes the plugins' buffer, with the list. */
static int play(int row)
{
    char path[MAX_PATH];
    vs.played = page_shown()->type == PAGE_BEGUN ? vs.rows[row].first : -1;
    strmemccpy(path, video_text(&vs.list, row_video(row)->path), sizeof(path));
    /* a video that can't be played is told of over the list */
    plugin_load_keep_screen();
    switch (plugin_load(PLAYER, path))
    {
        case PLUGIN_USB_CONNECTED:
        case PLUGIN_GOTO_ROOT:
            return GO_TO_ROOT;
        case PLUGIN_GOTO_WPS:
            return GO_TO_WPS;
        default:
            return V_AGAIN;
    }
}

static int page_action(int action, int row)
{
    switch (action)
    {
        case ACTION_STD_OK:
            if (!row_has_children(row, NULL))
                return play(row);
            transition_begin(TRANSITION_FORWARD);
            return open_page(row) ? V_OPENED : 0;
        case ACTION_STD_CANCEL:
            transition_begin(TRANSITION_BACK);
            return V_BACK;
        case ACTION_STD_MENU:
            return GO_TO_ROOT;
        case ACTION_TREE_WPS:
            return GO_TO_PREVIOUS_MUSIC;
        case ACTION_TREE_STOP:
            return now_playing_available() ? GO_TO_WPS : 0;
        default:
            return 0;
    }
}

static int page_screen(void)
{
    struct page *page = &vs.stack[vs.depth];
    struct gui_synclist list;
    char title[MAX_PATH];
    /* As in Music, the theme's pane stays beside the first menu alone, with
       the main menu's row's panel. */
    const bool wide = vs.depth > 0;
    menu_set_selected_panel(wide ? MENU_PANEL_NONE : MENU_PANEL_VIDEOS);
    if (menu_wide() != wide)
        menu_set_wide(wide);
    vs.count = make_rows(page->type, page->of);
    gui_synclist_init(&list, row_name, NULL, false, 1, NULL);
    gui_synclist_set_title(&list, page_title(title, sizeof(title)), Icon_NOICON);
    gui_synclist_set_icon_callback(&list, NULL);
    gui_synclist_set_has_children_callback(&list, row_has_children);
    const bool covers = page_covers();
    if (covers)
    {
        gui_synclist_set_cover_callback(&list, row_cover);
        gui_synclist_set_before_draw(&list, before_draw);
        list_covers_opened();
    }
    else
        list_covers_cancel();
    gui_synclist_set_begun_callback(&list, row_half_dot);
    if (covers || page->type == PAGE_VIDEOS || page->type == PAGE_SEASONS
        || page->type == PAGE_BEGUN
        || (page->type == PAGE_GROUPS
            && row_video(0)->kind != VIDEO_MUSIC_VIDEO))
        gui_synclist_set_subline_callback(&list, row_subline);
    gui_synclist_set_nb_items(&list, vs.count);
    gui_synclist_select_item(&list, MIN(page->sel, vs.count - 1));

    int ret = 0;
    bool redraw = true;
    while (ret == 0)
    {
        if (redraw)
            gui_synclist_draw(&list);
        redraw = false;
        int timeout = list_do_action_timeout(&list, HZ / 2);
        if (covers)
            timeout = list_covers_timeout(timeout);
        keyclick_set_callback(gui_synclist_keyclick_callback, &list);
        int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, timeout);
        const bool remote = get_action_statuscode(NULL) & ACTION_REMOTE;
        /* before the lent buffer is asked about: an event is read but once, and
           what it does may lend it */
        if (IS_SYSEVENT(action))
        {
            if (default_event_handler(action) == SYS_USB_CONNECTED)
                ret = GO_TO_ROOT;
            action = ACTION_NONE;
        }
        if (ret != 0 || lent())
        {
            gui_synclist_skin_redraw_off();
            if (ret == 0)
                ret = V_AGAIN;
            break;
        }
        if (covers && action != ACTION_NONE)
            list_covers_input();
        if (covers && list_covers_poll())
            redraw = true;
        /* Play on a video plays it, as a stock iPod's. */
        if (action == ACTION_LIST_PLAYPAUSE && !remote
            && !row_has_children(0, NULL))
            action = ACTION_STD_OK;
        if (gui_synclist_do_button(&list, &action))
            continue;
        page->sel = gui_synclist_get_sel_pos(&list);
        if (action == ACTION_REDRAW)
            redraw = true;
        else
            ret = page_action(action, page->sel);
    }
    gui_synclist_scroll_stop(&list);
    return ret;
}

int videos_screen(void)
{
    if (!load())
    {
        /* over the main menu as it is, as with no photos */
        transition_cancel();
        splash_until_event(HZ * 2, ID2P(LANG_NO_VIDEOS));
        return GO_TO_ROOT;
    }
    const bool was_wide = menu_wide();
    vs.depth = 0;
    vs.played = -1;
    vs.stack[0] = (struct page){ .type = PAGE_KINDS,
                                 .of = { 0, vs.list.count } };
    push_current_activity(ACTIVITY_DATABASEBROWSER);
    int ret;
    do
    {
        ret = page_screen();
        if (ret == V_BACK)
            ret = vs.depth-- > 0 ? 0 : GO_TO_ROOT;
        else if (ret == V_OPENED)
            ret = 0;
        else if (ret == V_AGAIN)
            ret = load_again() ? 0 : GO_TO_ROOT;
    } while (ret == 0);
    menu_set_selected_panel(MENU_PANEL_NONE);
    if (menu_wide() != was_wide)
        menu_set_wide(was_wide);
    if (ret == GO_TO_WPS || ret == GO_TO_PREVIOUS_MUSIC)
        pop_current_activity_without_refresh();
    else
        pop_current_activity();
    return ret;
}
