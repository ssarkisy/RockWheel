/***************************************************************************
*             __________               __   ___.
*   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
*   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
*   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
*   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
*                     \/            \/     \/    \/            \/
*
* Copyright (C) 2007 Jonathan Gordon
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
#ifndef __ROOT_MENU_H__
#define __ROOT_MENU_H__

#include "config.h"
#include "gcc_extensions.h"

/* Photos, in the main menu and its settings: its plugin is made for these
   screens and keys, and apps/plugins/SOURCES builds it for them alone. */
#if (CONFIG_KEYPAD == IPOD_4G_PAD) && (LCD_PIXELFORMAT == RGB565) \
    && (((LCD_WIDTH == 320) && (LCD_HEIGHT == 240)) \
        || ((LCD_WIDTH == 220) && (LCD_HEIGHT == 176)))
#define HAVE_PHOTOS_MENU
#endif

/* Whether a screen is asked for from within another (a menu of Now
   Playing's, a song's, Cover Flow's): the asking screen leaves, and the root
   loop opens the one asked for over it, as an entry of its own in the
   history, as it leaves for Now Playing. */
bool root_menu_leave_asked(void);
/* The asks: Cover Flow at the album playing, Up Next, a playlist's screen by
   its file, and the Music lists at the song playing, where it was started
   (Playing From), at a song by its file or database index, at an artist
   (tag_virt_canonicalartist, by name) or at an album's songs (tag_album), by
   name and its album artist's seek (-1: by name alone), as Albums has the
   albums of a name apart. */
void root_menu_ask_cover_flow(void);
void root_menu_ask_up_next(void);
void root_menu_ask_playlist(const char *file);
void root_menu_ask_go_to_playing(bool artist);
void root_menu_ask_playing_from(void);
void root_menu_ask_go_to_track(const char *path, bool artist);
void root_menu_ask_go_to_song(int idx, bool artist);
void root_menu_ask_go_to_name(int tag, const char *name);
void root_menu_ask_go_to_album(const char *name, int32_t artist);
/* Asks for Smart Mixes at the mix playing (smart_mix.h). */
void root_menu_ask_smart_mixes(void);
/* Asks for Cover Flow's Go to Artist at the song's file as it quits; false if
   it isn't offered, as Cover Flow isn't open as the root loop's screen. With
   NULL it only tells that. */
bool root_menu_go_to_later(const char *path);
/* Keeps Cover Flow's state as it quits (the plugin's own words), which it is
   opened with again from the history. */
void root_menu_cover_flow_left(const char *state);
/* Whether Now Playing's Menu goes back to Cover Flow, which opens over it as
   it was. */
bool root_menu_back_to_cover_flow(void);
#ifdef HAVE_TAGCACHE
/* Play on an album (tag_album) or an artist Search found: plays its songs as
   from its row in Albums or Artists, the lists left as they were. True if
   the music plays. */
bool root_menu_play_found(int tag, const char *name, int32_t artist);
/* Whether Music's lists are open, on the screen or under a screen of theirs,
   as a held Select's menu. */
bool root_menu_db_lists_open(void);
/* Settings > Music Menu > Group by Album Artist's callback: the artists'
   lists change, and with them the place the lists were left at in them, or
   where they are on the screen under the Control Center
   (tree_db_lists_shown()). */
void root_menu_artists_grouping_changed(bool on);
/* The same for Music Menu > Compilations, which Artists' rows go by. */
void root_menu_compilations_changed(bool on);
/* The same, only if it changed since the last call, for settings applied
   from a .cfg or a reset, which call no callback. */
void root_menu_compilations_check(void);
#endif
void root_menu(void) NORETURN_ATTR;
/* Whether Now Playing has a song: one playing or paused, one stopped at a
   place to resume, or a list played to its end, which starts again from its
   first. The main menu has its row then, and holding Play goes there,
   showing a song stopped paused (wpsscrn()). */
bool now_playing_available(void);
/* Sets the screen to boot into, at the power-off before the status is
   saved. */
void root_menu_power_off(void);
/* Whether the boot is over and no step of Updating Library runs, so that an
   accessory may have the saved playlist loaded (iap-core.c). */
bool root_menu_playlist_ready(void);
#ifdef HAVE_TAGCACHE
/* Shows the boot logo and the import's progress while there is an import.
   True if a screen showed or the library changed, for the screen under it
   to be drawn again. */
bool show_library_update(void);
/* Returns the bytes of text's first line in width in font: up to a space,
   or the characters that fit in a line with none. */
int text_line_bytes(const unsigned char *text, int width, int font);
/* For the menu language just chosen, sorts the library for its alphabets at
   once if they come first otherwise; true if it did. */
bool library_language_changed(void);
void library_language_stop_music(void);
/* The same for Settings > Use Sort Fields, by its row, a reset or a .cfg,
   as Updating Library's "Sorting Library". */
bool library_sort_fields_changed(void);
void library_sort_fields_stop_music(void);
/* Asks for Updating Library after USB, once the screen it came in has
   closed: from within a plugin's, it would take the plugins' buffer from
   under the plugin itself. */
void library_update_after_usb(void);
/* Counts the disk's free clusters again if that's owed, as a step of
   Updating Library would (free_space.h). USB or a switch off come meanwhile
   is answered after it; true if USB was. */
bool library_free_recount(void);
/* After library_free_recount(), if it didn't answer USB: finishes Cover
   Flow's slides a making left, then the library's check, on one Updating
   Library; else runs the library's check, or an import USB stopped, with its
   Updating Library if it finds a change; else About's count of the disk's
   use, which that screen would make. Returns as show_library_update(). */
bool library_check_after_usb(void);
/* Progress on that screen, for a plugin working at its end; total is 0 when
   it only says that it still works. */
void library_update_progress(int done, int total);
void library_update_covers_progress(int done, int total);
/* The covers' count on the step's screen: songs, or albums, done of total;
   none for a total of 0. */
void library_update_covers_count(int done, int total, bool songs);
/* Holds USB or power off, come meanwhile, to be answered once Updating
   Library is over. */
void library_update_hold(long event);
/* Called in the loops of the library's work that has no progress of its
   own: turns Updating Library's screen when a turn is due (the Classics'
   arrows), only while that screen is up and on the thread that drew it
   (root_menu.c, at shown_thread). Nothing is drawn over another screen. */
void library_update_poll(void);
void library_update_songs_progress(int done, int total);
/* On the UI thread: does work of the library's at once on a screen of its
   own, its bar by the work's progress(), as for the car's table of iPhone
   Mode (firmware/usbstack/iap2/library.c), music maybe playing. With
   USB_IPOD_IDENTITY it is the car's screen in the theme's look
   (car_screen_show()). Nothing else of the update runs, and only the work
   reads events, as through Updating Library's go_on: presses dropped, USB
   and a switch off held for that screen. Presses and wake-ups left at its
   end are dropped, their releases and the system's events kept; the caller
   draws the screen under it again, whole. */
void library_work_shown(void (*work)(void (*progress)(int done, int total)));
/* Counts the screens library_work_shown() showed, so that a menu doesn't
   slide back off one to its list (menu.c), which comes up whole. */
unsigned int library_work_screens(void);
#else
/* without the library's screens, nothing to turn (playlist.c's polls) */
static inline void library_update_poll(void) {}
#endif
struct menu_table {
    char *string;
    const struct menu_item_ex *item;
};

struct menu_table *root_menu_get_options(int *nb_options);

enum {
    /* from old menu api, but still required*/
    MENU_ATTACHED_USB = -10,
    MENU_SELECTED_EXIT = -9,

    GO_TO_ROOTITEM_CONTEXT = -5,
    GO_TO_PREVIOUS_MUSIC = -4,
    GO_TO_PREVIOUS_BROWSER = -3,
    GO_TO_PREVIOUS = -2,
    GO_TO_ROOT = -1,
    GO_TO_FILEBROWSER = 0,
#ifdef HAVE_TAGCACHE
    GO_TO_DBBROWSER,
#endif
    GO_TO_WPS,
    GO_TO_MAINMENU,
#ifdef HAVE_RECORDING
    GO_TO_RECSCREEN,
#endif
#if CONFIG_TUNER
    GO_TO_FM,
#endif
    GO_TO_RECENTBMARKS,
    GO_TO_PLUGIN,
    /* Do Not add any items above here unless you want it to be able to 
       be the "start screen" after a boot up. The setting in settings_list.c
       will need editing if this is the case. */
    GO_TO_BROWSEPLUGINS,
    GO_TO_TIMESCREEN,
    GO_TO_PLAYLISTS_SCREEN,
    GO_TO_PLAYLIST_VIEWER,
    GO_TO_SYSTEM_SCREEN,
    GO_TO_SHORTCUTMENU,
    GO_TO_EXTRAS,
#ifdef HAVE_TAGCACHE
    GO_TO_SHUFFLE_SONGS, /* an action, not a screen to come back to */
    GO_TO_SHUFFLE_ALBUMS, /* as well */
#endif
    GO_TO_PHOTOS,
#ifdef HAVE_TAGCACHE
    GO_TO_SEARCH, /* in Music, a screen of its own */
    /* Music's sections that Settings > Main Menu adds to the main menu;
       Search and Playlists are the screens above. */
    GO_TO_COVER_FLOW,
    GO_TO_ARTISTS,
    GO_TO_ALBUMS,
    GO_TO_SONGS,
    GO_TO_PODCASTS,
    GO_TO_GENRES,
    GO_TO_COMPOSERS,
    GO_TO_AUDIOBOOKS,
    GO_TO_COMPILATIONS, /* its number is kept, as .resume.cfg's last_screen
                           and last_browser save it */
    GO_TO_HISTORY, /* Listening History, a screen of its own as Search */
    GO_TO_SMART_MIXES, /* in Music, a screen of its own, as Search; last, for
                          the numbers before it to be kept */
#endif
#ifdef HAVE_VIDEOS_MENU
    GO_TO_VIDEOS, /* after them for the same reason */
#endif
    GO_TO_SPEAKERS, /* Apple iPod Hi-Fi Speakers menu; last, keeping numbers */
};
#ifndef PLUGIN
extern struct menu_item_ex root_menu_;

void root_menu_load_from_cfg(void* setting, char *value);
char* root_menu_write_to_cfg(void* setting, char*buf, int buf_len);
void root_menu_set_default(void* setting, void* defaultval);
bool root_menu_is_changed(void* setting, void* defaultval);
#endif


#endif /* __ROOT_MENU_H__ */
