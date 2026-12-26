/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 by Miika Pekkarinen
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
#ifdef HAVE_TAGCACHE
#ifndef _TAGTREE_H
#define _TAGTREE_H

#include "config.h"
#include "tagcache.h"
#include "tree.h"

#define TAGNAVI_VERSION    "#! rockbox/tagbrowser/2.0"
#define TAGMENU_MAX_ITEMS  64
#define TAGMENU_MAX_MENUS  32
#define TAGMENU_MAX_FMTS   32

int tagtree_export(void);
int tagtree_import(void);
void tagtree_init(void) INIT_ATTR;
bool tagtree_ready(void);
#ifdef HAVE_TC_RAMCACHE
/* The database was still not in RAM after the 20 s wait before the menu:
   the lists stop waiting for it and are made from the disk until it is. */
void tagtree_ram_waited_out(void);
#endif
void tagtree_save_place(int dirlevel, int selected_item);
/* True if that place, a list of Music's, is known for the playing music: Now
   Playing's Playing From opens it then, as the go-tos below, at the playing
   song. */
bool tagtree_playing_from_known(void);
/* True for a playlist file the lists of Music play from, not one's own. */
bool tagtree_is_list_file(const char *path);
/* For a shuffle by albums, which reads its songs' keys rather than make
   them: opens the index of the list that playlist's file was written for, at
   its count places, which as many database entries follow, each song's, -1
   for one not known. Returns -1 if the file is no list of the current
   database. */
int tagtree_list_index_open(const char *playlist, int *count);
/* Reads every entry's key, from the file Updating Library made of them, into
   buf, *keys where in it. Returns how many, or -1 without a file of the
   current database, or without room for it. */
int tagtree_album_keys_read(void *buf, size_t size, struct album_key **keys);
bool tagtree_go_to_from(int *dirlevel, int *selected_item);
/* Keeps it over a boot, as the iPod shuts down or USB is connected. */
void tagtree_keep_place(void);
bool tagtree_go_to_playing(bool artist, int *dirlevel, int *selected_item);
/* As that, at a song by its file: from Search, a playlist, Cover Flow. */
bool tagtree_go_to_track(const char *path, bool artist, int *dirlevel,
                         int *selected_item);
/* Go to Artist and Go to Album in the menu of the row selected in Music's
   lists: whether it has the one (an album has Go to Artist, a song both, but
   Go to Album in its album's own list), and the song it goes from (an
   album's by its first), -1 for none. The lists at a song, as that Go to puts
   them: as tagtree_go_to_track(). */
bool tagtree_row_goes_to(bool album);
int tagtree_row_song(void);
/* True for a song of a compilation while Music has Compilations, whose
   artist Artists leaves out, so Go to Artist is not offered for it; by its
   database number or by its file. False with Compilations off, which lists
   them. */
bool tagtree_song_in_compilations(int idx);
bool tagtree_path_in_compilations(const char *path);
bool tagtree_go_to_song(int idx, bool artist, int *dirlevel, int *selected_item);
/* What tagtree_passes_over() looks up of the episode at playing, kept by the
   caller for the candidates of one track's load: by itunesdb_path_hash() of
   the path, which its lookups go by; zeroed before the first. */
struct tagtree_passing {
    uint64_t hash;
    bool known, podcast;
    int8_t listed;      /* queue_is_list_of(), -1 until looked at */
    long entry, album;
};
/* True if the file at next is a played episode that the music, going on from
   the episode at playing, passes over: both Finder's podcasts of one show,
   the queue that show's own list in Podcasts, as started there or resumed,
   and Repeat off. From RAM only; for the playback's thread as it loads the
   next track, which leaves out what the listener queued by hand. */
bool tagtree_passes_over(struct tagtree_passing *from, const char *playing,
                         const char *next);
/* True if the playing music is a show's or a book's own list, of Podcasts or
   Audiobooks, which Shuffle leaves in its order. On the UI's thread; an
   accessory's Shuffle, on its own, goes by the list's mark instead, set as it
   was started there (PLAYLIST_FLAG_IN_ORDER). */
bool tagtree_queue_in_order(void);
/* Returns the selected row's state if it is an episode of the listed show in
   Podcasts (EPISODE_..., tagcache.h), -1 if not. *marked: Finder's, with a
   mark to set either way; *playing: the playing one, set as it plays. */
int tagtree_row_episode(bool *marked, bool *playing);
/* Marks it played or, Finder's only, not played, forgetting its place either
   way: Finder's by its mark alone, another by a play if it had none. False if
   nothing changed. */
bool tagtree_row_mark(bool played);
/* Plays it from its start, forgetting its place, as Select resumes from the
   place. False if it did not start. */
bool tagtree_row_start_over(void);
/* Whether it may be deleted, as one copied by hand
   (tagcache_track_deletable()); deleting removes its file and entry and takes
   it out of the playing music: 1, its show's list left for Podcasts if it was
   the last; 0 if that failed, nothing changed; -1 for no such row. */
bool tagtree_row_deletable(void);
int tagtree_row_delete(void);
/* For a selected show of Podcasts: counts its played episodes that may be
   deleted, read-only ones left out, up to most (0: all), 0 for none or
   another row; and deletes at most most, skipping each that fails. Returns
   how many, or -1 if one failed. */
int tagtree_show_played(int most);
int tagtree_show_delete_played(int most);
/* As that, at the albums of an artist (tag_virt_canonicalartist), of the
   songs or of the albums, by their row in Artists or else in a list of the
   other artists in its place; or at the songs of an album (tag_album), by
   name. */
bool tagtree_go_to_name(int tag, const char *name, int *dirlevel, int *selected_item);
/* And at an album's songs by its name and its album artist's seek, as Albums
   lists the albums of a name apart; by its name alone with -1. */
bool tagtree_go_to_album(const char *name, int32_t artist, int *dirlevel,
                         int *selected_item);
/* A section of Music by its phrase, as a screen of the main menu: its list at
   the row it was left at, where Menu leaves the lists, until
   tagtree_end_go_to(). */
bool tagtree_has_section(int lang);
bool tagtree_go_to_section(int lang, int *dirlevel, int *selected_item);
int tagtree_go_to_level(void);
/* The lists' places of the history's entries (root_menu.c), by index: one
   saved as its lists are left, its go-to's level and section with it,
   reopened as it was (false if it cannot be), moved as entries are, and none;
   the kind of list each is, and the one shown now, for the history's same
   screen: the list and its level, not its rows (an artist's albums, for any
   artist). */
#define TAGTREE_NAV_SLOTS 16
void tagtree_nav_save(int slot, int dirlevel, int selected_item);
bool tagtree_nav_restore(int slot, int *dirlevel, int *selected_item);
void tagtree_nav_copy(int to, int from);
void tagtree_nav_clear(int slot);
uint32_t tagtree_nav_type(int slot);
uint32_t tagtree_list_type(void);
void tagtree_end_go_to(bool go_back, int *dirlevel, int *selected_item);
int tagtree_enter(struct tree_context* c, bool is_visible);
void tagtree_exit(struct tree_context* c, bool is_visible);
/* Music's own menu, at the row of it that was gone into. */
void tagtree_to_top(struct tree_context* c);
/* The phrases of Music's sections, in the order of the Music Menu
   settings. */
extern const int tagtree_section_lang[MUSIC_SECTIONS];
/* True if Music Menu shows none of them: Music is not in the main menu
   then. */
bool tagtree_music_empty(void);
/* The callback of each Music Menu setting. */
void tagtree_music_menu_changed(bool shown);
int tagtree_load(struct tree_context* c);
char* tagtree_get_entry_name(struct tree_context *c, int id,
                                    char* buf, size_t bufsize);
bool tagtree_current_playlist_insert(int position, bool queue);
bool tagtree_shuffle_songs(bool albums);
/* Makes a Smart Mix's songs (smart_mix.c), by their entries, the current
   playlist, not yet started: its file written into the free slot of the
   lists' pair, in that order, without those Finder's shuffle skips, as many as
   the playlist holds; then the music stopped and the list made. Through the
   plugin buffer past its first skip bytes, which songs may be in; progress, if
   given, as it writes, then (count, count) after each following step.
   Returns PLAY_MIX_OK; PLAY_MIX_NO_SONGS, none to add, or
   PLAY_MIX_NOT_WRITTEN, the file not written, the music then untouched; or
   PLAY_MIX_NOT_MADE, the list not made of it after the stop. */
enum { PLAY_MIX_OK, PLAY_MIX_NO_SONGS, PLAY_MIX_NOT_WRITTEN, PLAY_MIX_NOT_MADE };
int tagtree_play_mix(const uint32_t *songs, int count, size_t skip,
                      void (*progress)(int done, int total));
/* Writes the same file and its index without the plugin buffer, nothing else
   changed: through block, of size, each song's place in the file into
   offsets, its entry into songs again, only those written, at most count; the
   song at keep kept, whether Finder's shuffle skips it or not. The file's
   path into file. Returns how many were written, -1 if the file was not. */
int tagtree_write_mix(int32_t *songs, int count, int keep, char *block,
                      size_t size, uint32_t *offsets, char *file,
                      size_t file_size, void (*progress)(int done, int total));
void tagtree_prepare_songs(void);
/* True if Songs' list is made for the current database. */
bool tagtree_songs_prepared(void);
/* True if Songs' playlist in the chosen order, the file of its orders, or the
   one of the albums' keys is not written for the current library and has its
   room. */
bool tagtree_songs_stale(void);
bool tagtree_play_song_in_library(const char *path);
int tagtree_add_to_playlist(const char* playlist, bool new_playlist);
bool tagtree_add_to_file(const char *file);
void tagtree_reload_after_browse(void);
/* Copies the file of the song the selected row is, as tagtree_add_to_file()
   adds it; false, with buf emptied, for a row of another kind or if the
   database does not give its file. */
bool tagtree_selected_song_file(char *buf, int size);
bool tagtree_at_top(void);
char *tagtree_get_title(struct tree_context* c);
int tagtree_get_attr(struct tree_context* c);
bool tagtree_row_is_playing(struct tree_context *c, int row, long playing);
/* Returns the playing song's row, from row from on, if this is the list the
   music is from; -1 for none. */
int tagtree_playing_row(struct tree_context *c, int from);
/* True for the row of an explicit song (tagcache_track_explicit()). */
bool tagtree_row_is_explicit(struct tree_context *c, int row);
/* Puts up to n entry numbers of the loaded list's songs, from its top, into
   idx; returns how many. */
int tagtree_list_songs(struct tree_context *c, int32_t *idx, int n);
/* Play on a row: whether it plays it, as on a stock iPod, rather than
   pausing; and plays the selected one, 2 (to Now Playing) if the music
   plays. */
bool tagtree_row_plays(struct tree_context *c, int row);
int tagtree_play_row(struct tree_context *c);
/* The same for an album (tag_album) or an artist Search found, by name. */
bool tagtree_play_found(int tag, const char *name, int32_t artist,
                        int *dirlevel, int *selected_item);
/* The column before the rows' names: the digits of its widest text, 0 for a
   list without it; and a row's text there, as gui_synclist's lead has it. */
int tagtree_lead_digits(struct tree_context *c);
const char *tagtree_entry_lead(struct tree_context *c, int row, char *buf,
                               size_t size);
/* The rows of albums in two lines, each album's name over its year and album
   artist, as Albums has them with Artist under Album, and with their covers,
   with Covers in Lists (list_covers.h), in any list of albums: the list made
   last has them. A row's second line written to buf, or NULL for a row of
   one line, as All Songs' outside Classic; and its album by its number in the
   table of years (album_years.h), whose cover it shows: -1 for the note, as
   Unknown Album, -2 for a row without a cover, as a song in All Songs, whose
   rows are two lines in Classic: a song's second line its length. */
bool tagtree_rows_two_lines(struct tree_context *c);
/* What the list says when it has no rows, "No Composers": a phrase, or
   NULL. */
const unsigned char *tagtree_empty_text(struct tree_context *c);
bool tagtree_rows_covers(struct tree_context *c);
const char *tagtree_entry_subline(struct tree_context *c, int row, char *buf,
                                  size_t size);
/* "2011 · Juniper Coast": an album's year, if it has one, and with artist its
   album artist, as the album's number has it, unless that is except, as an
   artist's albums have it for theirs; without except, "Various Artists" for a
   name's merged compilations of several (album_years_compilation_shared()).
   NULL for neither. */
const char *tagtree_album_subline(int no, int year, bool artist,
                                  const char *except, char *buf, size_t size);
int tagtree_entry_album(struct tree_context *c, int row);
/* Puts a person's All Songs row's albums for its collage into albums, at most
   max; returns how many, -1 for another row. */
int tagtree_all_songs_albums(struct tree_context *c, int row, int *albums, int max);
/* A song's row in a list of songs of another screen, as a playlist's, by its
   database entry, as Songs by name has it: its album by its number, -1 for
   the note; and its second line, its artist, written to buf, or the phrase
   for none; NULL without the database in RAM. */
int tagtree_song_album(int32_t idx);
const char *tagtree_song_subline(int32_t idx, char *buf, size_t size);
/* An artist's row in a list of artists of another screen, as Listening
   History's: whether Artists' rows have covers now, as Artist Covers and the
   table Updating Library made have them; and an artist's cover by name, ASCII
   case and spaces aside, as the row Go to Artist finds for that name shows it
   (tagtree_go_to_name()): their own row in Artists; else, as for a guest on a
   song, theirs in the list of the other artists in its place; else, for one
   only on compilations, theirs in the list in its place of all of Artists'
   songs. Its album's number in the table of years, -1 for the note, as for a
   name none of them has. From RAM only, a tag's artists in the table looked
   at in turn, of one tag or more: once per row, its caller keeping it. */
bool tagtree_artist_covers(void);
int tagtree_artist_cover(const char *name);
/* Artist under Album switched, by its setting or as settings are applied:
   Albums' rows change, and the places in it return to their first. */
void tagtree_album_rows_changed(bool on);
void tagtree_album_rows_check(void);
/* Quick Scroll's letter of a row, as the list goes, or its year in a list by
   years, written to buf; NULL for a row without one, as at the top, and for
   each of a list in another order. */
const char *tagtree_entry_initial(struct tree_context *c, int row, char *buf,
                                  size_t size);
/* The list's order, Albums', Songs', Podcasts' shows', a person's albums' or
   their All Songs', which Sort By in the held-Select menu chooses: its
   setting, NULL for a list without one; its value's name; and one chosen,
   saved, the selected row kept as the caller reloads the list. */
int *tagtree_sort_setting(struct tree_context *c);
const char *tagtree_sort_value(struct tree_context *c);
void tagtree_sort_by_chosen(struct tree_context *c, int value);
/* Finds the selected row again as the list next loads (tagtree_load()), its
   rows maybe changed: the same album, song or show. */
void tagtree_keep_row(struct tree_context *c);
/* True if the row opens a list: not a song. */
bool tagtree_row_has_children(struct tree_context *c, int row);
/* The group bars among the list's songs, which are not its entries: how
   many, the entry each is over, in order, and the text of one. */
int tagtree_group_count(struct tree_context *c);
int tagtree_group_at(struct tree_context *c, int group);
const char *tagtree_group_name(struct tree_context *c, int group, char *buf,
                               size_t size);
/* All Songs' albums by album, its bars as sections: their names pinned over
   the list (list_pin_sections()). In two lines, a section's name is its album
   alone, and its second line, its year, disc and songs, "2009 · 4 songs",
   written to buf; NULL for a list of one line. The albums of its cover, at
   most max: one, a year's singles' first ones for a collage, none for the
   songs without an album; -1 for a list without its sections' covers. */
bool tagtree_sections(struct tree_context *c);
const char *tagtree_group_subline(struct tree_context *c, int group, char *buf,
                                  size_t size);
int tagtree_group_albums(struct tree_context *c, int group, int *albums, int max);
/* The list made last as an album's screen shows it, under a header with its
   cover, name, album artist, year and songs (album_header.c): all the songs
   of one album, in the order of its discs and tracks, and music. False for
   another list: a part of one, the songs without an album, those of two
   albums of a name in one row, as without Artist under Album, a book's, or
   any without the database in RAM, which the rest is read from. */
struct tagtree_album {
    int songs;
    int year;                   /* 0 for none */
    long longest;               /* the longest song's length, in ms */
    /* All its songs', in ms; 0 for a show's or a book's, whose header has its
       own. */
    long length;
    int32_t first;              /* its first song in the database */
    int32_t album, albumartist; /* their names' seeks, which are the album's */
    /* Its number in the table of years (album_years.h), whose cover and name it
       has; -1 for a show's, a book's, or none. */
    int no;
    /* Compilations of several album artists in one row (albumartist -1): named
       Various Artists. */
    bool various;
};
bool tagtree_album(struct tree_context *c, struct tagtree_album *album);
/* True if it is a show's, in Podcasts, its songs the show's episodes, newest
   first, each in two lines: its header says how many in place of a year and
   songs, and albumartist is the author they all have, -1 if they differ;
   year and longest are 0. */
bool tagtree_album_is_show(struct tree_context *c);
/* Or a book's, in Audiobooks, its songs the book's parts in order. The
   header's last line of a show or a book, "3 episodes", "8 parts · 9 h 5 min",
   NULL for an album; the widest of a book's values at its rows' right, NULL
   for an album; and the row Resume or Listen Again plays from, -1 if none. */
bool tagtree_album_is_book(struct tree_context *c);
const char *tagtree_album_counts(struct tree_context *c, char *buf, size_t size);
const char *tagtree_value_widest(struct tree_context *c, char *buf, size_t size);
int tagtree_book_resume_row(struct tree_context *c);
/* Returns the state of the selected row if it is a part of the listed book:
   0 if the book is new, 1 if begun, 2 if heard to its end, -1 if none;
   *playing if a part of it plays. Start Over, after a yes/no question,
   forgets the book's place and plays it from its first part; Mark as Finished
   forgets it and counts every part as heard: Finder's by its mark, without a
   play, another by a play if it has none. False if nothing was done. */
int tagtree_row_book(bool *playing);
bool tagtree_book_start_over(void);
bool tagtree_book_finish(void);
/* A track's texts as Podcasts' rows have them: its date, "20 May 2023", with
   its length after it if with_length, and what is left of it, "28 min left";
   or NULL. */
const char *tagtree_track_date(int32_t idx, bool with_length, char *buf,
                               size_t size);
const char *tagtree_time_left(unsigned long elapsed, unsigned long length,
                              char *buf, size_t size);
/* Writes a time in minutes as the lists show it: "45 min", "6 h 12 min",
   "7 h"; 1 at least. Returns its length. */
size_t tagtree_minutes_text(long minutes, char *buf, size_t size);
#ifdef HAVE_VIDEOS_MENU
/* Writes a tag_date as an episode's row shows it: "20 May", with the year if
   it isn't the clock's. Returns its length, 0 for none. */
size_t tagtree_date_text(long date, char *buf, size_t size);
#endif
/* True if the list made last has its rows' states, a show's episodes: each
   row's mark in a column before its name (enum line_mark): a dot for a new
   episode, a half dot for one begun, LINE_MARK_EMPTY for the rest;
   LINE_MARK_NONE for a row at its top. */
bool tagtree_rows_states(struct tree_context *c);
int tagtree_entry_mark(struct tree_context *c, int row);
/* Returns, in Music's own menu, each row's number among the twelve a theme
   has marks for (LINE_MARK_MENU_COUNT): Cover Flow, Search, Playlists,
   Artists, Albums, Songs, Recently Added, Podcasts, Genres, Composers,
   Audiobooks, Listening History, Smart Mixes as Playlists; -1 for another row
   or list. */
int tagtree_music_row_kind(struct tree_context *c, int row);
bool tagtree_is_music_menu(struct tree_context *c);
/* Returns the kind of track (tagcache.h) of the Music section the list is in:
   1 in Podcasts, 2 in Audiobooks, 0 in Music's own menu and the rest. */
int tagtree_list_kind(struct tree_context *c);
/* Copies a tag's text of its first song as the database has it, UNTAGGED for
   none: from RAM only, false without it. Not tag_filename, whose path may be
   read from the disk. */
bool tagtree_album_text(struct tree_context *c, int tag, char *buf, size_t size);
/* Returns a song's length at the right of its row there, or NULL. */
const char *tagtree_entry_length(struct tree_context *c, int row, char *buf,
                                 size_t size);
/* Returns the title of the list this list was opened from, as an album's
   screen has it while its header shows: Albums, the artist, the genre. */
const char *tagtree_get_title_above(struct tree_context *c);
/* The albums' years were remade. */
void tagtree_albums_reordered(void);
/* The lists' room was remade (tree_room_resize()): nothing of a list is
   kept. */
void tagtree_lists_room_changed(void);
/* Makes Artists and Genres follow Group by Album Artist, if they do not: they
   list the other artists, and the lists left in them, at the place given, go
   back up to those. With the lists on the screen under the Control Center
   (tree_db_lists_shown()), their own place instead, as they have their key
   (tagtree_shown_cut()). */
void tagtree_artists_grouping_changed(int *dirlevel, int *selected_item);
/* Compilations turned on or off in Music Menu, or the library's first come or
   its last gone: Music's own rows and Artists', which leave the compilations
   out while Music has them, change. The lists left in Artists, at the place
   given if not NULL, go back to their top; or the lists' own place, as
   above. */
void tagtree_compilations_changed(int *dirlevel, int *selected_item);
/* The same if Music Menu > Compilations changed since the last call or the
   last change. */
void tagtree_compilations_check(int *dirlevel, int *selected_item);
/* For tree.c, as the lists have their key, the row they are on taken from the
   list: cuts their place as the grouping and compilation changes deferred it.
   True if the list shown is another or at its first row, to be reloaded so,
   without the row it was on (tagtree_keep_row()). */
bool tagtree_shown_cut(struct tree_context *c);
int tagtree_get_icon(struct tree_context* c);
int tagtree_get_filename(struct tree_context* c, char *buf, int buflen);
int tagtree_get_custom_action(struct tree_context* c);
bool tagtree_get_subentry_filename(char *buf, size_t bufsize);
bool tagtree_entries_iterate(struct tagcache_search *tcs,
                             bool (*action_cb)(const char *file_name),
                             char *buf, size_t buf_sz);

#endif
#endif
