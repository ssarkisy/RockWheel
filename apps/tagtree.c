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

/**
 * Basic structure on this file was copied from dbtree.c and modified to
 * support the tag cache interface.
 */

//#define LOGF_ENABLE

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include "string-extra.h"
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "splash.h"
#include "icons.h"
#include "tree.h"
#include "action.h"
#include "settings.h"
#include "tagcache.h"
#include "itunesdb.h"
#include "listening_history.h"
#include "tagtree.h"
#include "iap-usb.h"
#include "usb.h"
#include "sortkey.h"
#include "root_menu.h"
#include "timefuncs.h"
#include "lang.h"
#include "logf.h"
#include "talk.h"
#include "playlist.h"
#include "keyboard.h"
#include "gui/list.h"
#include "gui/transition.h"
#include "core_alloc.h"
#include "yesno.h"
#include "misc.h"
#include "file_write.h"
#include "filetypes.h"
#include "audio.h"
#include "appevents.h"
#include "storage.h"
#include "dir.h"
#include "playback.h"
#include "chapters.h"
#include "strnatcmp.h"
#include "panic.h"
#include "onplay.h"
#include "plugin.h"
#include "language.h"
#include "playlist_catalog.h"
#include "album_years.h"
#include "list_covers.h"
#include "artist_rows.h"
#include "hang.h"
#include "disk_use.h"
#include "smart_playlists.h"

#define str_or_empty(x) (x ? x : "(NULL)")

#define TAGNAVI_DEFAULT_CONFIG  ROCKBOX_DIR "/tagnavi.config"
#define TAGNAVI_USER_CONFIG     ROCKBOX_DIR "/tagnavi_user.config"
/* Songs to play are written to a playlist file, which is then loaded like any
   playlist: adding them one at a time would write the control file for each.
   Slots come in pairs, so the playing file stays while the other is written. */
#define TAGTREE_PLAYLIST_DIR    ROCKBOX_DIR
#define TAGTREE_SLOTS       4
#define TAGTREE_SLOT_SONGS  2 /* the pair kept for Songs, which others leave */
static const char * const tagtree_playlist_names[TAGTREE_SLOTS] = {
    "tagtree.m3u8", "tagtree2.m3u8", "tagtree_songs.m3u8", "tagtree_songs2.m3u8"
};
/* Each slot's index: the list and database its file holds, and where each
   song starts, so the file need not be written again. */
static const char * const tagtree_list_index_names[TAGTREE_SLOTS] = {
    ROCKBOX_DIR "/tagtree.idx", ROCKBOX_DIR "/tagtree2.idx",
    ROCKBOX_DIR "/tagtree_songs.idx", ROCKBOX_DIR "/tagtree_songs2.idx"
};
/* Raise when the lists' song order, the index layout or its contents change:
   an old index would play other songs than the rows chosen. */
#define TAGTREE_LIST_MAGIC 0x334c5453 /* "STL3" */
struct tagtree_list_header {
    uint32_t magic;
    int32_t commitid;   /* of the database */
    uint32_t entries;   /* the list's songs, past its rows at the top */
    uint32_t id;        /* which list, from how it is searched for */
    uint32_t count;     /* places after this, then as many entries of the
                           database, each song's, -1 for one not known: what a
                           shuffle by albums finds the songs' keys by */
};

/* Whether a playlist playing or to be resumed is from this file */
static bool tagtree_slot_in_use(int slot)
{
    char path[MAX_PATH], current[MAX_PATH];
    snprintf(path, sizeof(path), "%s/%s", TAGTREE_PLAYLIST_DIR,
             tagtree_playlist_names[slot]);
    if (playlist_get_name(NULL, current, sizeof(current))
        && !strcasecmp(current, path))
        return true;
    /* at boot it is only named in the control file, on its first line */
    char head[MAX_PATH + 32];
    int fd = open(playlist_get_current()->control_filename, O_RDONLY);
    ssize_t len = fd >= 0 ? read(fd, head, sizeof(head) - 1) : -1;
    if (fd >= 0)
        close(fd);
    if (len <= 0)
        return false;
    head[len] = '\0';
    char *line_end = strchr(head, '\n');
    if (line_end)
        *line_end = '\0';
    return strstr(head, tagtree_playlist_names[slot]) != NULL;
}

/* The list and database each slot's file holds, from its index. Read at start
   while the disk is up and kept as each index is written or removed, so the
   playing list is known without spinning the disk up. */
static struct {
    uint32_t id;        /* 0 for none */
    int32_t commitid;
} slot_lists[TAGTREE_SLOTS];

static void slot_lists_read(void)
{
    for (int i = 0; i < TAGTREE_SLOTS; i++)
    {
        struct tagtree_list_header h;
        slot_lists[i].id = 0;
        int fd = open(tagtree_list_index_names[i], O_RDONLY);
        if (fd < 0)
            continue;
        if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == TAGTREE_LIST_MAGIC)
        {
            slot_lists[i].id = h.id;
            slot_lists[i].commitid = h.commitid;
        }
        close(fd);
    }
}

int tagtree_list_index_open(const char *playlist, int *count)
{
    /* no path on the stack: any thread that shuffles gets here */
    const size_t dir = strlen(TAGTREE_PLAYLIST_DIR);
    if (strncasecmp(playlist, TAGTREE_PLAYLIST_DIR, dir) || playlist[dir] != '/')
        return -1;
    for (int i = 0; i < TAGTREE_SLOTS; i++)
    {
        struct tagtree_list_header h;
        if (strcasecmp(playlist + dir + 1, tagtree_playlist_names[i]))
            continue;
        const int fd = open(tagtree_list_index_names[i], O_RDONLY);
        if (fd < 0)
            break;
        if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == TAGTREE_LIST_MAGIC
            && h.commitid == tagcache_get_commitid() && h.count > 0
            && ffilesize(fd) == (off_t)(sizeof(h) + 2 * sizeof(uint32_t)
                                                    * (off_t)h.count))
        {
            *count = h.count;
            return fd;
        }
        close(fd);
        break;
    }
    return -1;
}

bool tagtree_is_list_file(const char *path)
{
    for (int i = 0; i < TAGTREE_SLOTS; i++)
    {
        char slot[MAX_PATH];
        snprintf(slot, sizeof(slot), "%s/%s", TAGTREE_PLAYLIST_DIR,
                 tagtree_playlist_names[i]);
        if (!strcasecmp(path, slot))
            return true;
    }
    return false;
}

/* The Music list the playing music was started from (tagtree_note_queue()),
   with that start's count, its playlist file and the database commit. */
static uint32_t queue_id;
static unsigned int queue_starts = ~0u;
static char queue_file[MAX_PATH];
static int32_t queue_commit;

static void tagtree_note_queue(const char *file, uint32_t id)
{
    strmemccpy(queue_file, file, sizeof(queue_file));
    queue_id = id;
    queue_starts = playlist_start_count();
    queue_commit = tagcache_get_commitid();
}

/* Returns that list's id, or 0 if the playing music is from no list. Music
   started elsewhere, such as resumed at boot, is matched by its playlist file
   to a slot whose index names a list of this database (slot_lists). */
static uint32_t tagtree_queue_list(void)
{
    char current[MAX_PATH];
    if (!playlist_get_name(NULL, current, sizeof(current)))
        current[0] = '\0';
    if (queue_starts == playlist_start_count()
        && queue_commit == tagcache_get_commitid()
        && !strcasecmp(queue_file, current))
        return queue_id;
    uint32_t id = 0;
    for (int i = 0; i < TAGTREE_SLOTS && current[0]; i++)
    {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s/%s", TAGTREE_PLAYLIST_DIR,
                 tagtree_playlist_names[i]);
        if (strcasecmp(current, path))
            continue;
        if (slot_lists[i].commitid == tagcache_get_commitid())
            id = slot_lists[i].id;
        break;
    }
    tagtree_note_queue(current, id);
    return id;
}

/* True if the slot's file holds a list of this database. */
static bool slot_holds_list(int slot)
{
    return slot_lists[slot].id
           && slot_lists[slot].commitid == tagcache_get_commitid();
}

/* Returns the slot of the pair at first that may be written, its path in buf:
   not the one in use, and preferably the one holding no list, so Songs in two
   orders keeps both. Its index is removed first so it never describes another
   file. */
static int tagtree_free_slot(int first, char *buf, size_t size)
{
    int slot = first;
    if (tagtree_slot_in_use(first)
        || (slot_holds_list(first) && !slot_holds_list(first + 1)
            && !tagtree_slot_in_use(first + 1)))
        slot = first + 1;
    snprintf(buf, size, "%s/%s", TAGTREE_PLAYLIST_DIR,
             tagtree_playlist_names[slot]);
    remove(tagtree_list_index_names[slot]);
    slot_lists[slot].id = 0;
    return slot;
}

static int tagtree_play_folder(struct tree_context* c);
static bool row_protected(struct tree_context *c, int row);
static bool list_in_order(int32_t idx, const uint32_t *list);

/* True while a list is made on the boot screen, which shows the progress. */
static bool list_on_boot_screen;

/* The last list made, kept for going back to it from Now Playing or its menu
   while the lists' buffers, its search and the database are unchanged. */
static uint32_t kept_hash = 0;
static int kept_count, kept_offset, kept_entry_count, kept_special;
static bool kept_dirfull, kept_years, kept_two_lines, kept_split, kept_sections;
static int kept_tracks, kept_groups;
static int32_t kept_untagged;
static int kept_initials, kept_initials_tag;
static int kept_shows;
static int kept_sort;
static bool kept_episodes;
static int kept_artists;
/* The rows of the list made are albums with their years. */
static bool entries_years;
/* Album rows have two lines, name over year and album artist, with covers
   (struct tagentry's album), as Artist under Album and Covers in Lists set. */
static bool entries_two_lines;
/* An album name shared by several album artists is one row per artist. */
static bool entries_split;
/* How rows map to Quick Scroll's letters (sortkey_initial()) when they are in
   that order: by the tag file place of each row (a song's title place), by
   name for songs sorted without places, or by album artist for Albums by
   Artist. None for a list in another order; a list by years shows years. */
enum { INITIALS_NONE, INITIALS_BY_PLACE, INITIALS_BY_NAME, INITIALS_BY_ARTIST };
static int entries_initials;
static int entries_initials_tag;
/* Songs in two lines with covers, as Covers in Lists sets: the order
   (SONGS_BY_*) that decides the second line and the album; -1 for another
   list or Songs in one line. */
static int entries_songs_by = -1;
static int kept_songs_by;
/* Songs listed album by album, by disc and track: digits of the largest
   number, 0 for a list without numbers. */
static int entries_tracks;
/* Group bars among the songs (struct song_group): an album's discs or All
   Songs' albums; 0 for a list without them. */
static int entries_groups;
/* The groups are All Songs' albums: sections whose names stay over the list
   (list_pin_sections()). In Classic each name and each song takes two lines
   with a cover, the length under the title (sections_two_lines()). */
static bool entries_sections;
/* The seek of the row for songs without the tag, since a tag may have that
   row's text; -1 for none and in a list of songs, whose seeks differ. */
static int32_t entries_untagged = -1;
/* Podcasts' shows in two lines: the number of struct show_sums kept, else 0. */
static int entries_shows;
/* The list's own order, chosen by Sort By in the held-Select menu
   (tagtree_sort_setting()); LIST_SORT_NONE for a list without one. */
enum { LIST_SORT_NONE, LIST_SORT_ALBUMS, LIST_SORT_SONGS, LIST_SORT_SHOWS,
       LIST_SORT_PERSONS, LIST_SORT_ALL_SONGS };
static int entries_sort;
/* The row selected when the list is re-sorted (Sort By) or reloaded after a
   setting change (tagtree_keep_row()). tagtree_load() selects the same album,
   song or show again, by its seek and album number, or by its seek alone. */
static struct {
    bool on;
    int dirlevel, table, extra;
    int32_t seek;
    int no;
} sort_keep;
/* A show's episodes: newest first, two lines, no covers. */
static bool entries_episodes;
/* Artists' rows, or a genre's artists, in two lines with covers as Artist
   Covers sets (artist_rows.h): the tag of the rows, 0 for another list. Each
   row's album.no is its cover's album, -1 for the note. */
static int entries_artists;
static bool entries_artists_solo;
/* The shows are Audiobooks' books, with book sums. A book's own list holds its
   parts in order: their number, the row of the one begun or -1 (past the top
   rows), whether all are heard, and the total length in ms. */
static bool entries_books;
static struct book_parts {
    int parts, current;
    bool finished;
    long length;
    /* The part book_value() found last and its start: rows are drawn in
       order, so the next lookup goes on from there. */
    int known;
    long known_start;
#ifdef HAVE_TC_RAMCACHE
    unsigned long known_entries;    /* tagcache_entries_generation() then */
#endif
} entries_parts;
static bool kept_books;
static struct book_parts kept_parts;
/* The book whose screen was made last, and the rows above its parts then. */
static int32_t parts_album = -1;
static int parts_special;
/* The list made has all its rows: it was not left before the end. */
static bool entries_whole;
/* The list depends on play statistics, which change without a new database,
   so it is not kept. */
static bool entries_of_stats;
/* Set when the list's songs are one album's, shown under a header
   (tagtree_album()); songs is 0 otherwise. Filled from the rows on each load,
   including a kept list's. */
static struct tagtree_album album_view;


/* this needs to be same size as struct entry (tree.h) and name needs to be
 * the first; so that they're compatible enough to walk arrays of both
 * derefencing the name member*/
struct tagentry {
    char* name;
    int newtable;
    int extraseek;
    int customaction;
    union {
        char* album_name;   /* a song's: sorted by its album */
        /* An album's year in a list with years, and in two-line lists its
           number in the table of years (album_years.h) for the cover and album
           artist; -1 for none. A show stores its show_sums number in year.
           Packed into 32 bits like the union's other members (ROW_YEAR_MAX,
           ROW_NO_MAX). */
        struct {
            signed int year : 14;
            signed int no : 18;
        } album;
        /* In one-line lists, a song's number as text before its name, so it
           is not formatted on each frame: up to four digits, unterminated when
           four, empty if none. */
        char lead[4];
    };
};
/* The year of a non-album row, or of songs without a year: sorts last. */
#define YEAR_LAST (-1)
/* Largest values the row's year and album number bit-fields hold. */
#define ROW_YEAR_MAX ((1 << 13) - 1)
#define ROW_NO_MAX   ((1 << 17) - 1)

/* A bar above a list's songs, such as "Disc 2" or "2009 · The Fame". It is
   not a list entry: tree.c inserts it among the rows. Groups are made with the
   list at the end of the names' room, first group last, so drawing reads
   nothing. */
struct song_group {
    int32_t row;    /* the entry below the bar */
    int32_t album;  /* its name's offset in the names' room, or GROUP_* */
    int32_t year;   /* 0 for none */
    int32_t disc;   /* 0 for none */
};
#define GROUP_NO_ALBUM (-1) /* a disc of the album the list is of */
#define GROUP_SINGLES  (-2) /* the albums of a year with one song each */
#define GROUP_UNKNOWN  (-3) /* the songs without an album */

/* The menu's rows, outside the lists' buffer, which holds the list. */
static struct tagentry root_entries[TAGMENU_MAX_ITEMS];
static int root_rows;

static struct tagentry* tagtree_get_entry(struct tree_context *c, int id);
static int tagtree_find_row(struct tree_context *c, const char *name);
struct search_instruction;
static bool section_is(const struct search_instruction *si, int lang);
static bool is_compilations(const struct search_instruction *si);
static bool artists_solo(const struct search_instruction *si);
static bool persons_list(const struct search_instruction *si, int table,
                         int level);
static bool artists_list(const struct search_instruction *si, int table,
                         int level);
static bool artists_covered(int tag);
static bool podcasts_shows(const struct search_instruction *si, int table,
                           int level);
static bool album_is_compilation(int no);
static bool album_is_merged(int no);
static bool music_only(const struct search_instruction *si);
static bool album_has_music(int no);
static int32_t playing_entry(unsigned long *elapsed);

#define SEARCHSTR_SIZE 256

enum table {
    TABLE_ROOT = 1,
    TABLE_NAVIBROWSE,
    TABLE_ALLSUBENTRIES,
    TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS,
    TABLE_PLAYTRACK,
};

static const struct id3_to_search_mapping {
    char   *string;
    size_t id3_offset;
    int    tag;
} id3_to_search_mapping[] = {
    { "",  0, -1 },              /* offset n/a */
    { "#directory#",  0, -1 },   /* offset n/a */
    { "#title#",  offsetof(struct mp3entry, title), tag_title },
    { "#artist#", offsetof(struct mp3entry, artist), tag_artist },
    { "#album#",  offsetof(struct mp3entry, album), tag_album },
    { "#genre#",  offsetof(struct mp3entry, genre_string), tag_genre },
    { "#composer#",  offsetof(struct mp3entry, composer), tag_composer },
    { "#albumartist#",   offsetof(struct mp3entry, albumartist),
      tag_albumartist },
};
enum variables {
    var_sorttype = 100,
    var_limit,
    var_strip,
    var_menu_start,
    var_include,
    var_rootmenu,
    var_format,
    menu_byfirstletter,
    menu_next,
    menu_load,
    menu_reload,
    menu_shuffle_songs,
    menu_playlists,
    menu_coverflow,
    menu_search,
    menu_history,
    menu_smart_mixes,
};

/* For listing a filtered list's names once (list_once_begin()): one bit per
   8 bytes of a tag file up to UNIQBITS_SPAN, or room for passes over its songs
   for larger files and numeric tags. */
#define UNIQBUF_SIZE (64*1024)
#define UNIQBITS_SPAN ((int32_t)UNIQBUF_SIZE * 64)
#define TAGTREE_SORT_MAX 5000
static union {
    uint8_t bits[UNIQBUF_SIZE];
    struct {
        struct tagcache_search tcs; /* one window's search */
        char buf[TAGCACHE_BUFSZ];   /* that window's names */
        /* the songs' marks, then the names' bits */
        uint8_t room[UNIQBUF_SIZE - sizeof(struct tagcache_search)
                     - TAGCACHE_BUFSZ];
    } passes;
} uniqbuf;

#define MAX_TAGS 5
#define MAX_MENU_ID_SIZE 32

#define RELOAD_TAGTREE (-1024)

static int(*qsort_fn)(const char*, const char*, size_t);
/* dummmy functions to allow compatibility strncasecmp */
static int strnatcasecmp_n(const char *a, const char *b, size_t n)
{
    (void)n;
     return strnatcasecmp(a, b);
}
static int strnatcasecmp_n_inv(const char *a, const char *b, size_t n)
{
    (void)n;
     return strnatcasecmp(b, a);
}
static int strncasecmp_inv(const char *a, const char *b, size_t n)
{
    return strncasecmp(b, a, n);
}
/* Compare by Music's rules (sortkey.h). */
static int sortkey_compare_n(const char *a, const char *b, size_t n)
{
    (void)n;
    return sortkey_compare(a, b);
}
static int sortkey_compare_n_inv(const char *a, const char *b, size_t n)
{
    (void)n;
    return sortkey_compare(b, a);
}

/* Rows sort by their places in the tag files, which the commit sorted by
   Music's rules and the Sort fields (sortkey.h, tagcache.h): a row's seek, or
   a song's from the database in RAM, compared as a number rather than two
   names. Rows of formatted names sort by what they show (qsort_fn), as
   "fmt_title" sorts by disc and track. */
static bool sort_by_place;
static bool sort_places_inverse;
static int sort_places_tag; /* tag of the rows' seeks, or the title for songs */

/* True if the songs' places are known from the database in RAM. */
static bool song_places_known(void)
{
#ifdef HAVE_TC_RAMCACHE
    return tagcache_is_in_ram();
#else
    return false;
#endif
}

/* Music > Songs' Sort By, global_settings.songs_sort */
enum { SONGS_BY_NAME, SONGS_BY_ARTIST, SONGS_BY_ALBUM, SONGS_BY_YEAR };

static bool album_numbers_fit(void);

/* True if songs can be keyed by their albums' numbers in the table of years
   and their tags' places in the database in RAM. */
static bool songs_sortable(void)
{
    return song_places_known() && album_years_ready() && album_numbers_fit();
}

static int songs_setting(void)
{
    const int order = global_settings.songs_sort;
    return order >= SONGS_BY_NAME && order <= SONGS_BY_YEAR ? order : SONGS_BY_NAME;
}

static int songs_order(void)
{
    return songs_sortable() ? songs_setting() : SONGS_BY_NAME;
}

/*
 * "%3d. %s" autoscore title %sort = "inverse" %limit = "100"
 *
 * valid = true
 * formatstr = "%-3d. %s"
 * tags[0] = tag_autoscore
 * tags[1] = tag_title
 * tag_count = 2
 *
 * limit = 100
 * sort_inverse = true
 */
struct display_format {
    char name[32];
    struct tagcache_search_clause *clause[TAGCACHE_MAX_CLAUSES];
    int clause_count;
    char *formatstr;
    int group_id;
    int tags[MAX_TAGS];
    int tag_count;

    int limit;
    int strip;
    bool sort_inverse;
};

static struct display_format *formats[TAGMENU_MAX_FMTS];
static int format_count;

#define MENUENTRY_MAX_NAME 64
struct menu_entry {
    char _name[MENUENTRY_MAX_NAME];
    const unsigned char *name;
    int type;
    struct search_instruction {
        char name[MENUENTRY_MAX_NAME];
        int tagorder[MAX_TAGS];
        int tagorder_count;
        struct tagcache_search_clause *clause[MAX_TAGS][TAGCACHE_MAX_CLAUSES];
        int format_id[MAX_TAGS];
        int clause_count[MAX_TAGS];
        int result_seek[MAX_TAGS];
        /* For each level, the album artist of the chosen row when its album
           name is shared by several album artists; the songs are of it too.
           -1 for another row. */
        int result_artist[MAX_TAGS];
    } si;
    int link;
};

struct menu_root {
    char _title[MENUENTRY_MAX_NAME];
    const unsigned char *title;
    char id[MAX_MENU_ID_SIZE];
    int itemcount;
    struct menu_entry *items[TAGMENU_MAX_ITEMS];
};

/* Music > Songs: all songs by title. */
static bool is_songs(const struct search_instruction *si)
{
    return si && si->tagorder_count == 1 && si->tagorder[0] == tag_title
           && si->clause_count[0] == 0;
}

/* Statusbar text of the current view. */
static char current_title[MAX_TAGS][128];

static struct menu_root * menus[TAGMENU_MAX_MENUS];
static struct menu_root * menu;
static struct search_instruction *csi;
static const char *strp;
static int menu_count;
static int rootmenu;

static int current_offset;
static int current_entry_count;

static struct tree_context *tc;

static int max_history_level; /* depth of menu levels with applicable history */
static int selected_item_history[MAX_DIR_LEVELS];
static int table_history[MAX_DIR_LEVELS];
static int extra_history[MAX_DIR_LEVELS];

/* The Music sections that Settings > Music Menu shows or hides, by their
   tagnavi.config names, in global_settings.music_menu_show order. A section
   missing here is always shown, except Recently Added, which has its own
   setting. */
const int tagtree_section_lang[MUSIC_SECTIONS] = {
    LANG_COVER_FLOW, LANG_SEARCH, LANG_PLAYLISTS, LANG_ARTISTS, LANG_ALBUMS,
    LANG_SONGS, LANG_PODCASTS, LANG_GENRES, LANG_COMPOSERS, LANG_AUDIOBOOKS,
    LANG_COMPILATIONS,
};
/* Show every item of Music's own menu, as when going past its list. */
static bool root_all_items;
/* The shown sections changed, so the saved rows belong to other items. */
static bool root_rows_changed;

/* True if Recently Added's row shows: its own setting, with albums to list
   once the albums' table is made. */
static bool recent_row(void)
{
    return global_settings.music_menu_recently_added
           && album_years_recent_count() > 0;
}
/* Recently Added's row as Music's menu last had it, -1 before; the rows below
   it move as it comes or goes (tagtree_albums_reordered()). */
static int recent_row_seen = -1;
/* Compilations' row as last shown; it also changes Artists (artists_solo()). */
static int compilations_row_seen = -1;

static bool compilations_row(void);

static bool root_item_shown(const struct menu_entry *item)
{
    const int lang = P2ID((const unsigned char *)item->name);
    if (lang == LANG_RECENTLY_ADDED)
        return recent_row();
    if (lang == LANG_COMPILATIONS)
        return compilations_row();
    /* Settings > Music Menu's row, on iPods that keep the history */
    if (lang == LANG_LISTENING_HISTORY)
#ifdef HAVE_LISTENING_HISTORY
        return global_settings.music_menu_history;
#else
        return false;
#endif
    if (lang == LANG_SMART_MIXES)
        return global_settings.music_menu_smart_mixes;
    for (int i = 0; i < MUSIC_SECTIONS; i++)
    {
        if (tagtree_section_lang[i] == lang)
            return global_settings.music_menu_show[i];
    }
    return true;
}

/* Returns the row of Music's own menu that holds item, 0 if it is not shown. */
static int root_row_of(int item)
{
    const struct menu_root *root = menus[rootmenu];
    int row = 0;
    if (!root || item >= root->itemcount || !root_item_shown(root->items[item]))
        return 0;
    for (int i = 0; i < item; i++)
        row += root_item_shown(root->items[i]);
    return row;
}

/* Returns Music's own menu item for a phrase, -1 if tagnavi.config lacks it. */
static int root_item_of(int lang)
{
    const struct menu_root *root = menus[rootmenu];
    for (int i = 0; root && i < root->itemcount; i++)
    {
        if (P2ID((const unsigned char *)root->items[i]->name) == lang)
            return i;
    }
    return -1;
}

bool tagtree_music_empty(void)
{
    const struct menu_root *root = menus[rootmenu];
    if (!root)
        return false;
    for (int i = 0; i < root->itemcount; i++)
    {
        if (root_item_shown(root->items[i]))
            return false;
    }
    return true;
}

/* A place in the lists to go back to. */
struct tagtree_place
{
    struct menu_root *menu;
    struct search_instruction *csi;
    int result_seek[MAX_TAGS], result_artist[MAX_TAGS];
    int currtable, currextra, dirlevel, selected_item, max_history_level;
    int selected_item_history[MAX_DIR_LEVELS];
    int table_history[MAX_DIR_LEVELS];
    int extra_history[MAX_DIR_LEVELS];
    char current_title[MAX_TAGS][sizeof(current_title[0])];
};

/* Where the playing music was started, and where the lists were before they
   were opened at the playing track. */
static struct tagtree_place saved_place, go_to_place;
/* A place held for a moment. */
static struct tagtree_place scratch_place;
/* Play on a row of songs (tagtree_play_row()) opens the list of the start it
   made (played_starts) unseen, at the song played. Playing From goes there;
   Menu over Now Playing still goes back to the row, saved_place. */
static struct tagtree_place played_place;
static unsigned int played_starts = ~0u;
/* The places of the history's lists (root_menu.c), by their entry index.
   Each holds the place as left, its section and the level Menu leaves it at
   (go_to_level); for a copy of Artists (artists_copy), what to rebuild it from;
   and its kind, which tagtree_nav_type() compares. */
static struct nav_slot {
    struct tagtree_place place;
    uint32_t type;
    int8_t floor, section, copy;
    int16_t copy_item;
    int32_t copy_tag;
} nav_slots[TAGTREE_NAV_SLOTS];
/* Runs call for each slot in use, with nav_place pointing at its place. */
#define NAV_PLACES(call) \
    for (int nav_i = 0; nav_i < TAGTREE_NAV_SLOTS; nav_i++) \
        if (nav_slots[nav_i].place.menu) \
        { \
            struct tagtree_place *const nav_place = &nav_slots[nav_i].place; \
            call; \
        }

/* Copies of Artists' search with the other artists at its top, outside
   tagtree's buffer, made by go_to_row(): [0] for album artists, [1] for song
   artists. Each is rebuilt only the same way, so a place kept in one keeps its
   tag. Each records Music's menu item it belongs to and the row name Menu left
   its top by, where that item's own list opens instead. */
static struct search_instruction artists_copy[2];
static int artists_copy_item[2];
static char artists_copy_left[sizeof(current_title[0])];

/* a few memory alloc helper */
static int tagtree_handle;
static size_t tagtree_bufsize, tagtree_buf_used;

/* True if p points into the buffer at start. */
static bool in_buffer(const void *p, const void *start)
{
    return (const char *)p >= (const char *)start
           && (const char *)p < (const char *)start + tagtree_bufsize;
}

#define UPDATE(x, y) { x = (typeof(x))((char*)(x) + (y)); }
static int move_callback(int handle, void* current, void* new)
{
    (void)handle; (void)current; (void)new;
    ptrdiff_t diff = new - current;

    if (menu)
    {
        if ((char *) menu->title == (char *) menu->_title)
            UPDATE(menu->title, diff);
        UPDATE(menu, diff);
    }

    /* the search, unless it is a copy, and the places, which point into it */
    if (csi && in_buffer(csi, current))
        UPDATE(csi, diff);
    struct tagtree_place *const places[] = {
        &saved_place, &go_to_place, &scratch_place, &played_place
    };
    for (size_t i = 0; i < ARRAYLEN(places) + TAGTREE_NAV_SLOTS; i++)
    {
        struct tagtree_place *place = i < ARRAYLEN(places) ? places[i]
            : &nav_slots[i - ARRAYLEN(places)].place;
        if (place->menu && in_buffer(place->menu, current))
            UPDATE(place->menu, diff);
        if (place->csi && in_buffer(place->csi, current))
            UPDATE(place->csi, diff);
    }
    /* the copies' clauses, which are the menus' */
    for (size_t i = 0; i < ARRAYLEN(artists_copy); i++)
    {
        struct search_instruction *si = &artists_copy[i];
        for (int k = 0; k < si->tagorder_count; k++)
        {
            for (int l = 0; l < si->clause_count[k]; l++)
            {
                if (in_buffer(si->clause[k][l], current))
                    UPDATE(si->clause[k][l], diff);
            }
        }
    }

    /* the menu's rows, by their names here */
    for (int i = 0; i < root_rows; i++)
    {
        if (in_buffer(root_entries[i].name, current))
            UPDATE(root_entries[i].name, diff);
    }

    /* loop over menus */
    for(int i = 0; i < menu_count; i++)
    {
        struct menu_root* menuroot = menus[i];
        /* then over the menu_entries of a menu */
        for(int j = 0; j < menuroot->itemcount; j++)
        {
            struct menu_entry* mentry = menuroot->items[j];
            /* then over the search_instructions of each menu_entry */
            for(int k = 0; k < mentry->si.tagorder_count; k++)
            {
                for(int l = 0; l < mentry->si.clause_count[k]; l++)
                {
                    if(mentry->si.clause[k][l]->str)
                        UPDATE(mentry->si.clause[k][l]->str, diff);
                    UPDATE(mentry->si.clause[k][l], diff);
                }
            }
            if ((char *) menuroot->items[j]->name == (char *) menuroot->items[j]->_name)
                UPDATE(menuroot->items[j]->name, diff);
            UPDATE(menuroot->items[j], diff);
        }
        if ((char *) menus[i]->title == (char *) menus[i]->_title)
            UPDATE(menus[i]->title, diff);
        UPDATE(menus[i], diff);
    }

    /* now the same game for formats */
    for(int i = 0; i < format_count; i++)
    {
        for(int j = 0; j < formats[i]->clause_count; j++)
        {
            UPDATE(formats[i]->clause[j]->str, diff);
            UPDATE(formats[i]->clause[j], diff);
        }

        if (formats[i]->formatstr)
            UPDATE(formats[i]->formatstr, diff);

        UPDATE(formats[i], diff);
    }
    return BUFLIB_CB_OK;
}
#undef UPDATE

static struct buflib_callbacks ops = {
    .move_callback = move_callback,
    .shrink_callback = NULL,
};

/* Hashes by words, many times quicker than crc_32() by nibbles. */
static uint32_t words_hash(const void *data, size_t size, uint32_t hash)
{
    const uint32_t *word = data;
    for (size_t n = size / sizeof(*word); n > 0; n--)
        hash = (hash ^ *word++) * 16777619; /* FNV's prime */
    return hash;
}

static uint32_t text_hash(const char *text, uint32_t hash)
{
    for (; text && *text; text++)
        hash = (hash ^ (unsigned char)*text) * 16777619;
    return hash;
}

/* The names of the rows of the songs without a tag, untagged_name()'s: a
   list's rows point at them, in the language's buffer */
static const int untagged_phrases[] = {
    LANG_TAGNAVI_UNTAGGED, LANG_UNKNOWN_ARTIST, LANG_UNKNOWN_ALBUM,
    LANG_UNKNOWN_GENRE,
};

/* Returns the name of the row of songs without the list's tag, as the Music
   app names it ("Unknown Artist"); "[Untagged]" for a custom tagnavi tag. */
static const char *untagged_name(int tag)
{
    switch (tag)
    {
        case tag_virt_canonicalartist:
        case tag_artist:
        case tag_albumartist:
            return str(LANG_UNKNOWN_ARTIST);
        case tag_album:
            return str(LANG_UNKNOWN_ALBUM);
        case tag_genre:
            return str(LANG_UNKNOWN_GENRE);
    }
    return str(LANG_TAGNAVI_UNTAGGED);
}

/* Returns a hash of the list in the lists' buffer and of its database. */
static uint32_t tagtree_data_crc(struct tree_context* c)
{
    /* Years and their order in album lists, All Songs in its albums' order,
       and Songs, whose Sort By uses them */
    const bool of_albums = c->currtable == TABLE_NAVIBROWSE && csi
                           && c->currextra < MAX_TAGS
                           && csi->tagorder[c->currextra] == tag_album;
    const bool all_songs = c->currtable == TABLE_ALLSUBENTRIES;
    const bool songs = c->currtable == TABLE_NAVIBROWSE && c->currextra == 0
                       && is_songs(csi);
    const bool podcasts = csi && c->currtable != TABLE_ROOT
                          && (section_is(csi, LANG_PODCASTS)
                              || section_is(csi, LANG_AUDIOBOOKS));
    /* Compilations, which an import changes without a commit: they decide the
       rows of an album name, of Compilations and of Artists */
    const bool compilations = csi && c->currtable != TABLE_ROOT
        && (of_albums || all_songs || is_compilations(csi)
            || section_is(csi, LANG_ARTISTS));
    /* Artists' rows in one line or two with covers, of the table entered */
    const bool artists = artists_list(csi, c->currtable, c->currextra);
    const uint32_t list[] = {
        c->currtable, c->currextra, (uintptr_t)csi, tagcache_get_commitid(),
        global_settings.interpret_numbers,
        of_albums || all_songs || songs ? album_years_generation() : 0,
        songs ? songs_order() : 0,
        songs ? list_covers_on() : 0, /* one line or two */
        of_albums ? global_settings.albums_sort : 0,
        /* an artist's albums by their Sort By, and Podcasts' shows */
        persons_list(csi, c->currtable, c->currextra) ?
            global_settings.artist_albums_sort : 0,
        podcasts_shows(csi, c->currtable, c->currextra) ?
            global_settings.podcasts_sort : 0,
        /* one line or two, and split by album artist or not */
        of_albums ? global_settings.album_artists : 0,
        of_albums ? list_covers_on() : 0,
        all_songs ? global_settings.all_songs_sort : 0,
        /* Episode states, which a show's row sums: places, plays, marks and
           the one playing */
        podcasts ? tagcache_states_generation() : 0,
        podcasts ? playing_entry(NULL) + 1 : 0,
        compilations ? tagcache_compilations_hash() : 0,
        compilations ? artists_solo(csi) : 0,
        artists ? artists_covered(csi->tagorder[c->currextra]) : 0,
        artists ? artist_rows_generation() : 0,
#ifdef HAVE_TC_RAMCACHE
        /* song numbers, which come from the database in RAM */
        tagcache_is_in_ram(),
#endif
    };
    uint32_t hash = words_hash(list, sizeof(list), 2166136261u);
    /* the language's untagged row names: their addresses and text */
    for (size_t i = 0; i < ARRAYLEN(untagged_phrases); i++)
    {
        const char *name = str(untagged_phrases[i]);
        const uint32_t where = (uintptr_t)name;
        hash = words_hash(&where, sizeof(where), hash);
        hash = text_hash(name, hash);
    }
    /* The search, which may be outside tagtree's buffer (artists_copy), and
       its clauses down to the list, which hold what they look for. The rest of
       tagtree's buffer changes only with the menus. */
    if (csi)
    {
        hash = words_hash(csi, sizeof(*csi), hash);
        for (int i = 0; i <= c->currextra && i < MAX_TAGS; i++)
        {
            for (int j = 0; j < csi->clause_count[i]; j++)
            {
                const struct tagcache_search_clause *clause = csi->clause[i][j];
                hash = words_hash(clause, sizeof(*clause), hash);
                hash = text_hash(clause->str, hash);
            }
        }
    }
    /* the names and the tagentries from their start; any other user of them
       writes their start first */
    hash = words_hash(core_get_data(c->cache.name_buffer_handle),
                      MIN(c->cache.name_buffer_size, 8*1024), hash);
    hash = words_hash(core_get_data(c->cache.entries_handle),
                      MIN(c->cache.max_entries * sizeof(struct tagentry),
                          8*1024), hash);
    logf("%s 0x%x", __func__, hash);
    return hash ? hash : 1; /* 0 means none kept */
}

/* Keeps the list just made. */
static void keep_list(struct tree_context *c, int count)
{
    if (entries_of_stats)
    {
        kept_hash = 0;
        return;
    }
    kept_hash = tagtree_data_crc(c);
    kept_count = count;
    kept_offset = current_offset;
    kept_entry_count = current_entry_count;
    kept_special = c->special_entry_count;
    kept_dirfull = c->dirfull;
    kept_years = entries_years;
    kept_two_lines = entries_two_lines;
    kept_split = entries_split;
    kept_tracks = entries_tracks;
    kept_groups = entries_groups;
    kept_sections = entries_sections;
    kept_untagged = entries_untagged;
    kept_initials = entries_initials;
    kept_initials_tag = entries_initials_tag;
    kept_songs_by = entries_songs_by;
    kept_shows = entries_shows;
    kept_sort = entries_sort;
    kept_episodes = entries_episodes;
    kept_artists = entries_artists ? entries_artists * 2 + entries_artists_solo
                                   : 0;
    kept_books = entries_books;
    kept_parts = entries_parts;
}

/* Returns the kept list's count if it is the one asked for, else -1. */
static int kept_list(struct tree_context *c)
{
    if (!kept_hash || kept_hash != tagtree_data_crc(c))
        return -1;
    current_offset = kept_offset;
    current_entry_count = kept_entry_count;
    c->special_entry_count = kept_special;
    c->dirfull = kept_dirfull;
    entries_years = kept_years;
    entries_two_lines = kept_two_lines;
    entries_split = kept_split;
    entries_tracks = kept_tracks;
    entries_groups = kept_groups; /* their bars stay in the names' room */
    entries_sections = kept_sections;
    entries_untagged = kept_untagged;
    entries_initials = kept_initials;
    entries_initials_tag = kept_initials_tag;
    entries_songs_by = kept_songs_by;
    entries_shows = kept_shows; /* their sums stay in the names' room */
    entries_sort = kept_sort;
    entries_episodes = kept_episodes;
    entries_artists = kept_artists / 2;
    entries_artists_solo = kept_artists & 1;
    entries_books = kept_books;
    entries_parts = kept_parts;
    entries_parts.known = entries_parts.known_start = 0;
    return kept_count;
}

static void* tagtree_alloc(size_t size)
{
    size = ALIGN_UP(size, sizeof(void*));
    if (size > (tagtree_bufsize - tagtree_buf_used))
        return NULL;

    char* buf = core_get_data(tagtree_handle) + tagtree_buf_used;

    tagtree_buf_used += size;
    return buf;
}

static void* tagtree_alloc0(size_t size)
{
    void* ret = tagtree_alloc(size);
    if (ret)
        memset(ret, 0, size);
    return ret;
}

static char* tagtree_strdup(const char* buf)
{
    size_t len = strlen(buf) + 1;
    char* dest = tagtree_alloc(len);
    if (dest)
        strcpy(dest, buf);
    return dest;
}

/* save to call without locking */
static int get_token_str(char *buf, int size)
{
    /* Find the start. */
    while (*strp != '"' && *strp != '\0')
        strp++;

    if (*strp == '\0' || *(++strp) == '\0')
        return -1;

    /* Read the data. */
    while (*strp != '"' && *strp != '\0' && --size > 0)
        *(buf++) = *(strp++);

    *buf = '\0';
    if (*strp != '"')
        return -2;

    strp++;

    return 0;
}

static int get_tag(int *tag)
{
    /* case insensitive matching ahead - these should all be lower case */
#define TAG_TABLE \
        TAG_MATCH("lm", tag_virt_length_min) \
        TAG_MATCH("ls", tag_virt_length_sec) \
        TAG_MATCH("pm", tag_virt_playtime_min) \
        TAG_MATCH("ps", tag_virt_playtime_sec) \
        TAG_MATCH("->", menu_next) \
        TAG_MATCH("~>", menu_shuffle_songs) \
        TAG_MATCH("==>", menu_load) \
        TAG_MATCH("year", tag_year) \
        TAG_MATCH("kind", tag_virt_kind) \
        TAG_MATCH("date", tag_date) \
        TAG_MATCH("album", tag_album) \
        TAG_MATCH("genre", tag_genre) \
        TAG_MATCH("title", tag_title) \
        TAG_MATCH("%sort", var_sorttype) \
        TAG_MATCH("artist", tag_artist) \
        TAG_MATCH("length", tag_length) \
        TAG_MATCH("rating", tag_rating) \
        TAG_MATCH("%limit", var_limit) \
        TAG_MATCH("%strip", var_strip) \
        TAG_MATCH("%search", menu_search) \
        TAG_MATCH("bitrate", tag_bitrate) \
        TAG_MATCH("comment", tag_comment) \
        TAG_MATCH("discnum", tag_discnumber) \
        TAG_MATCH("%format", var_format) \
        TAG_MATCH("%reload", menu_reload) \
        TAG_MATCH("filename", tag_filename) \
        TAG_MATCH("basename", tag_virt_basename) \
        TAG_MATCH("tracknum", tag_tracknumber) \
        TAG_MATCH("composer", tag_composer) \
        TAG_MATCH("ensemble", tag_albumartist) \
        TAG_MATCH("grouping", tag_grouping) \
        TAG_MATCH("entryage", tag_virt_entryage) \
        TAG_MATCH("commitid", tag_commitid) \
        TAG_MATCH("%include", var_include) \
        TAG_MATCH("%history", menu_history) \
        TAG_MATCH("playcount", tag_playcount) \
        TAG_MATCH("autoscore", tag_virt_autoscore) \
        TAG_MATCH("dateadded", tag_dateadded) \
        TAG_MATCH("lastplayed", tag_lastplayed) \
        TAG_MATCH("lastoffset", tag_lastoffset) \
        TAG_MATCH("%root_menu", var_rootmenu) \
        TAG_MATCH("%playlists", menu_playlists) \
        TAG_MATCH("%coverflow", menu_coverflow) \
        TAG_MATCH("albumartist", tag_albumartist) \
        TAG_MATCH("compilation", tag_virt_compilation) \
        TAG_MATCH("lastelapsed", tag_lastelapsed) \
        TAG_MATCH("%menu_start", var_menu_start) \
        TAG_MATCH("%byfirstletter", menu_byfirstletter) \
        TAG_MATCH("%smartmixes", menu_smart_mixes) \
        TAG_MATCH("canonicalartist", tag_virt_canonicalartist) \
    /* END OF TAG_TABLE MACRO */

    /* build two separate arrays tag strings and symbol map*/
    #define TAG_MATCH(str, tag) str,
    static const char * const get_tag_match[] =
    {
        TAG_TABLE
    };
    #undef TAG_MATCH
    #define TAG_MATCH(str, tag) tag,
    static const uint8_t get_tag_symbol[]=
    {
        TAG_TABLE
    };
    #undef TAG_MATCH

    const char *tagstr;
    ptrdiff_t tagstr_len;

    /* Find the start. */
    while (*strp == ' ' || *strp == '>')
        strp++;

    if (*strp == '\0' || *strp == '?')
        return 0;

    tagstr = strp;
    while(*strp != '\0' && *strp != ' ') /* walk to the end of the tag */
    {
        strp++;
    }
    tagstr_len = strp - tagstr;

    char first = tolower(*tagstr++); /* get the first letter elide cmp fn call */

    for (size_t i = 0; i < ARRAYLEN(get_tag_match); i++)
    {
        const char *match = get_tag_match[i];

        if (first == match[0] && strncasecmp(tagstr, match + 1, tagstr_len - 1) == 0)
        {
            /* check for full match */
            if (match[tagstr_len] == '\0')
            {
                *tag = get_tag_symbol[i];
                return 1;
            }
        }
    }
    logf("NO MATCH: %.*s\n", (int)tagstr_len, tagstr);

    return -1;
}

static int get_clause(int *condition)
{
    /* one or two operator conditionals */
    #define OPS2VAL(op1, op2) ((uint16_t)op1 << 8 | (uint16_t)op2)
    #define CLAUSE(op1, op2, symbol) {OPS2VAL(op1, op2), symbol }

    struct clause_symbol {uint16_t value;uint16_t symbol;};
    const struct clause_symbol *match;
    static const struct clause_symbol get_clause_match[] =
    {
        CLAUSE('=', ' ', clause_is),
        CLAUSE('=', '=', clause_is),
        CLAUSE('!', '=', clause_is_not),
        CLAUSE('>', ' ', clause_gt),
        CLAUSE('>', '=', clause_gteq),
        CLAUSE('<', ' ', clause_lt),
        CLAUSE('<', '=', clause_lteq),
        CLAUSE('~', ' ', clause_contains),
        CLAUSE('!', '~', clause_not_contains),
        CLAUSE('^', ' ', clause_begins_with),
        CLAUSE('!', '^', clause_not_begins_with),
        CLAUSE('$', ' ', clause_ends_with),
        CLAUSE('!', '$', clause_not_ends_with),
        CLAUSE('@', '~', clause_contains_oneof),
        CLAUSE('@', '^', clause_begins_oneof),
        CLAUSE('@', '$', clause_ends_oneof),
        CLAUSE('@', ' ', clause_oneof),
        CLAUSE('*', '~', clause_not_contains_oneof),
        CLAUSE('*', '^', clause_not_begins_oneof),
        CLAUSE('*', '$', clause_not_ends_oneof),
        CLAUSE('!', '@', clause_not_oneof),
        CLAUSE(0, 0, 0) /* sentinel */
    };

    /* Find the start. */
    while (*strp == ' ' && *strp != '\0')
        strp++;

    if (*strp == '\0')
        return 0;

    char op1 = strp[0];
    char op2 = strp[1];
    if (op2 == '"') /*allow " to end a single op conditional */
        op2 = ' ';

    uint16_t value = OPS2VAL(op1, op2);

    for (match = get_clause_match; match->value != 0; match++)
    {
        if (value == match->value)
        {
            *condition = match->symbol;
            return 1;
        }
    }

    return 0;
#undef OPS2VAL
#undef CLAUSE
}

static bool read_clause(struct tagcache_search_clause *clause)
{
    char buf[SEARCHSTR_SIZE];
    unsigned int i;

    if (get_tag(&clause->tag) <= 0)
        return false;

    if (get_clause(&clause->type) <= 0)
        return false;

    if (get_token_str(buf, sizeof buf) < 0)
        return false;

    for (i=0; i<ARRAYLEN(id3_to_search_mapping); i++)
    {
        if (!strcasecmp(buf, id3_to_search_mapping[i].string))
            break;
    }

    if (i<ARRAYLEN(id3_to_search_mapping)) /* runtime search operand found */
    {
        clause->source = source_runtime+i;
        clause->str = tagtree_alloc(SEARCHSTR_SIZE);
    }
    else
    {
        clause->source = source_constant;
        clause->str = tagtree_strdup(buf);
    }

    if (!clause->str)
    {
        logf("tagtree failed to allocate %s", "clause string");
        return false;
    }
    else if (TAGCACHE_IS_NUMERIC(clause->tag))
    {
        clause->numeric = true;
        clause->numeric_data = atoi(clause->str);
        /* a file has 1 for a compilation; tag_virt_compilation is 2 for a
           merged one */
        if (clause->tag == tag_virt_compilation && clause->numeric_data == 1)
        {
            if (clause->type == clause_is)
                clause->type = clause_gteq;
            else if (clause->type == clause_is_not)
                clause->type = clause_lt;
        }
    }
    else
        clause->numeric = false;

    logf("got clause: %d/%d [%s]", clause->tag, clause->type, clause->str);

    return true;
}

static bool read_variable(char *buf, int size)
{
    int condition;

    if (!get_clause(&condition))
        return false;

    if (condition != clause_is)
        return false;

    if (get_token_str(buf, size) < 0)
        return false;

    return true;
}

/* "%3d. %s" autoscore title %sort = "inverse" %limit = "100" */
static int get_format_str(struct display_format *fmt)
{
    int ret;
    char buf[128];
    int i;

    memset(fmt, 0, sizeof(struct display_format));

    if (get_token_str(fmt->name, sizeof fmt->name) < 0)
        return -10;

    /* Determine the group id */
    fmt->group_id = 0;
    for (i = 0; i < format_count; i++)
    {
        if (!strcasecmp(formats[i]->name, fmt->name))
        {
            fmt->group_id = formats[i]->group_id;
            break;
        }

        if (formats[i]->group_id > fmt->group_id)
            fmt->group_id = formats[i]->group_id;
    }

    if (i == format_count)
        fmt->group_id++;

    logf("format: (%d) %s", fmt->group_id, fmt->name);

    if (get_token_str(buf, sizeof buf) < 0)
        return -10;

    fmt->formatstr = tagtree_strdup(buf);

    while (fmt->tag_count < MAX_TAGS)
    {
        ret = get_tag(&fmt->tags[fmt->tag_count]);
        if (ret < 0)
            return -11;

        if (ret == 0)
            break;

        switch (fmt->tags[fmt->tag_count]) {
        case var_sorttype:
            if (!read_variable(buf, sizeof buf))
                return -12;
            if (!strcasecmp("inverse", buf))
                fmt->sort_inverse = true;
            break;

        case var_limit:
            if (!read_variable(buf, sizeof buf))
                return -13;
            fmt->limit = atoi(buf);
            break;

        case var_strip:
            if (!read_variable(buf, sizeof buf))
                return -14;
            fmt->strip = atoi(buf);
            break;

        default:
            fmt->tag_count++;
        }
    }

    return 1;
}

static int add_format(const char *buf)
{
    if (format_count >= TAGMENU_MAX_FMTS)
    {
        logf("too many formats");
        return -1;
    }

    strp = buf;

    if (formats[format_count] == NULL)
        formats[format_count] = tagtree_alloc0(sizeof(struct display_format));
    if (!formats[format_count])
    {
        logf("tagtree failed to allocate %s", "format string");
        return -2;
    }
    if (get_format_str(formats[format_count]) < 0)
    {
        logf("get_format_str() parser failed!");
        if (formats[format_count])
            memset(formats[format_count], 0, sizeof(struct display_format));
        return -4;
    }

    while (*strp != '\0' && *strp != '?')
        strp++;

    if (*strp == '?')
    {
        int clause_count = 0;
        strp++;

        core_pin(tagtree_handle);
        while (1)
        {
            struct tagcache_search_clause *new_clause;

            if (clause_count >= TAGCACHE_MAX_CLAUSES)
            {
                logf("too many clauses");
                break;
            }

            new_clause = tagtree_alloc(sizeof(struct tagcache_search_clause));
            if (!new_clause)
            {
                logf("tagtree failed to allocate %s", "search clause");
                core_unpin(tagtree_handle);
                return -3;
            }
            formats[format_count]->clause[clause_count] = new_clause;
            if (!read_clause(new_clause))
                break;

            clause_count++;
        }
        core_unpin(tagtree_handle);

        formats[format_count]->clause_count = clause_count;
    }

    format_count++;

    return 1;
}

static int get_condition(struct search_instruction *inst)
{
    struct tagcache_search_clause *new_clause;
    int clause_count;
    char buf[128];

    switch (*strp)
    {
        case '=':
        {
            int i;

            if (get_token_str(buf, sizeof buf) < 0)
                return -1;

            for (i = 0; i < format_count; i++)
            {
                if (!strcasecmp(formats[i]->name, buf))
                    break;
            }

            if (i == format_count)
            {
                logf("format not found: %s", buf);
                return -2;
            }

            inst->format_id[inst->tagorder_count] = formats[i]->group_id;
            return 1;
        }
        case '?':
        case ' ':
        case '&':
            strp++;
            return 1;
        case '-':
        case '\0':
            return 0;
    }

    clause_count = inst->clause_count[inst->tagorder_count];
    if (clause_count >= TAGCACHE_MAX_CLAUSES)
    {
        logf("Too many clauses");
        return -2;
    }

    new_clause = tagtree_alloc0(sizeof(struct tagcache_search_clause));
    if (!new_clause)
    {
        logf("tagtree failed to allocate %s", "search clause");
        return -3;
    }

    inst->clause[inst->tagorder_count][clause_count] = new_clause;

    if (*strp == '|')
    {
        strp++;
        new_clause->type = clause_logical_or;
    }
    else
    {
        core_pin(tagtree_handle);
        bool ret = read_clause(new_clause);
        core_unpin(tagtree_handle);
        if (!ret)
            return -1;
    }
    inst->clause_count[inst->tagorder_count]++;

    return 1;
}

/* example search:
 * "Best" artist ? year >= "2000" & title !^ "crap" & genre = "good genre" \
 *      : album  ? year >= "2000" : songs
 * ^  begins with
 * *  contains
 * $  ends with
 */

static bool parse_search(struct menu_entry *entry, const char *str)
{
    int ret;
    int type;
    struct search_instruction *inst = &entry->si;
    char buf[MAX_PATH];
    int i;

    strp = str;

    /* Parse entry name */
    if (get_token_str(entry->_name, sizeof entry->_name) < 0)
    {
        logf("No name found.");
        return false;
    }

    /* Attempt to entry name to lang_id for voicing/translation
    (excepted for single character entries like those in the 'First Letter' menus)
    */
    if (entry->_name[0] != '\0' && entry->_name[1] != '\0')
    {
        int lang_id = lang_english_to_id(entry->_name);
        if (lang_id >= 0)
            entry->name = ID2P(lang_id);
        else
            entry->name = entry->_name;
    }
    else
        entry->name = entry->_name;

    /* Parse entry type */
    if (get_tag(&entry->type) <= 0)
        return false;

    if (entry->type == menu_load)
    {
        if (get_token_str(buf, sizeof buf) < 0)
            return false;

        /* Find the matching root menu or "create" it */
        for (i = 0; i < menu_count; i++)
        {
            if (!strcasecmp(menus[i]->id, buf))
            {
                entry->link = i;
                return true;
            }
        }

        if (menu_count >= TAGMENU_MAX_MENUS)
        {
            logf("max menucount reached");
            return false;
        }

        /* Allocate a new menu unless link is found. */
        menus[menu_count] = tagtree_alloc0(sizeof(struct menu_root));
        if (!menus[menu_count])
        {
            logf("tagtree failed to allocate %s", "menu");
            return false;
        }
        strmemccpy(menus[menu_count]->id, buf, MAX_MENU_ID_SIZE);
        entry->link = menu_count;
        ++menu_count;

        return true;
    }

    /* the Playlists catalogue (as in a stock iPod's Music menu), Cover Flow
       (first in an iPod Classic's), Search, Listening History and Smart
       Mixes */
    if (entry->type == menu_playlists || entry->type == menu_coverflow
        || entry->type == menu_search || entry->type == menu_history
        || entry->type == menu_smart_mixes)
        return true;

    if (entry->type != menu_next && entry->type != menu_shuffle_songs)
        return false;

    while (inst->tagorder_count < MAX_TAGS)
    {
        ret = get_tag(&inst->tagorder[inst->tagorder_count]);
        if (ret < 0)
        {
            logf("Parse error #1");
            logf("%s", strp);
            return false;
        }

        if (ret == 0)
            break ;

        logf("tag: %d", inst->tagorder[inst->tagorder_count]);

        core_pin(tagtree_handle);
        while ( (ret = get_condition(inst)) > 0 ) ;
        core_unpin(tagtree_handle);

        if (ret < 0)
            return false;

        inst->tagorder_count++;

        if (get_tag(&type) <= 0 || (type != menu_next && type != menu_shuffle_songs))
            break;
    }

    return true;
}

static int compare_rows(const struct tagentry *e1, const struct tagentry *e2)
{
    if (!sort_by_place)
        return qsort_fn(e1->name, e2->name, MAX_PATH);
    long a = e1->extraseek, b = e2->extraseek;
    if (sort_places_tag == tag_title)
    {
        a = tagcache_sort_key(a, tag_title);
        b = tagcache_sort_key(b, tag_title);
    }
    if (sort_places_inverse)
        return a < b ? 1 : a > b ? -1 : 0;
    return a < b ? -1 : a > b;
}

static int compare(const void *p1, const void *p2)
{
    return compare_rows(p1, p2);
}

/* Sorts songs by their title places, as compare() orders them. Each row's
   place is looked up once and kept in its customaction meanwhile; such a
   list's rows all have ONPLAY_NO_CUSTOMACTION, restored after. */
static int compare_title_keys(const void *p1, const void *p2)
{
    const long a = ((const struct tagentry *)p1)->customaction;
    const long b = ((const struct tagentry *)p2)->customaction;
    if (sort_places_inverse)
        return a < b ? 1 : a > b ? -1 : 0;
    return a < b ? -1 : a > b;
}

/* Sorts an artist's albums by year, oldest first, a year's albums by date
   (album_date_order()), then undated ones by name; songs without an album go
   last. */
static int compare_years(const void *p1, const void *p2)
{
    const struct tagentry *e1 = p1, *e2 = p2;
    const int y1 = e1->album.year, y2 = e2->album.year;
    if (y1 != y2)
    {
        if (y1 <= 0 || y2 <= 0)
            return y1 <= 0 && (y2 > 0 || y1 < y2) ? 1 : -1;
        return y1 < y2 ? -1 : 1;
    }
    if (y1 > 0)
    {
        const int32_t d1 = album_date_order(album_years_row_date(e1->extraseek));
        const int32_t d2 = album_date_order(album_years_row_date(e2->extraseek));
        if (d1 != d2)
            return d1 < d2 ? -1 : 1;
    }
    return compare_rows(e1, e2);
}

/* Sorts songs by their album names, whose places the rows lack. */
static int compare_with_albums(const void *p1, const void *p2)
{
    struct tagentry *e1 = (struct tagentry *)p1;
    struct tagentry *e2 = (struct tagentry *)p2;
    int sort_album_res = sortkey_compare(
        e1->album_name == NULL ? "" : e1->album_name,
        e2->album_name == NULL ? "" : e2->album_name);
    if (sort_album_res != 0)
    {
        /* If album name is different */
        return sort_album_res;
    }
    return compare_rows(e1, e2);
}

/* The entry of the book part playing, -1 for none: set from its track change
   to its finish; a rewind to its start does not clear it. */
static int book_playing = -1;
static long book_numbering; /* tagcache_numbering() book_playing is of */

static void note_book_playing(const struct mp3entry *id3)
{
    /* By path when it has no entry yet: the first track change comes before
       the load that gives it one. */
    const long playing = !id3 ? -1 : id3->tagcache_idx > 0
                         ? id3->tagcache_idx - 1 : tagcache_find_entry(id3->path);
    book_playing = tagcache_track_kind(playing) == 2 ? playing : -1;
    book_numbering = tagcache_numbering();
}

/* Returns book_playing, looked up again if a commit renumbered the entries. */
static int book_now(void)
{
    if (book_playing >= 0 && book_numbering != tagcache_numbering())
        note_book_playing(audio_current_track());
    return book_playing;
}

/* The buffer event's search, on the entries as numbered then. False if the
   file has no entry. */
static bool buffer_event_once(struct mp3entry *id3, long numbering,
                              bool runtimedb, bool autoresume)
{
    struct tagcache_search tcs;

    if (!tagcache_find_index(&tcs, id3->path))
    {
        logf("tc stat: not found: %s", id3->path);
        return false;
    }

    if (runtimedb)
    {
        id3->playcount  = tagcache_get_numeric(&tcs, tag_playcount);
        if (!id3->rating)
            id3->rating = tagcache_get_numeric(&tcs, tag_rating);
        id3->lastplayed = tagcache_get_numeric(&tcs, tag_lastplayed);
        id3->score      = tagcache_get_numeric(&tcs, tag_virt_autoscore) / 10;
        id3->playtime   = tagcache_get_numeric(&tcs, tag_playtime);

        logf("-> %ld/%ld", id3->playcount, id3->playtime);
    }

    /* A book has one place: when a part loads to play, the others lose
       theirs, except the playing one, whose stored place is the book's until
       it stops. A part loaded after the playing one starts at 0:00. Entries in
       RAM are checked against the search's numbering just before each use. */
    if (numbering == tagcache_numbering() && tagcache_track_kind(tcs.idx_id) == 2)
    {
        /* resumed before the database was in RAM: no start was noted */
        if (book_playing < 0)
            note_book_playing(audio_current_track());
        const int playing = book_now();
        if (numbering == tagcache_numbering())
            tagcache_book_one_place(tcs.idx_id, playing);
    }

    if (autoresume)
    {
        /* Load current file resume info if not already defined (by
           another resume mechanism) */
        if (id3->elapsed == 0)
        {
            id3->elapsed = tagcache_get_numeric(&tcs, tag_lastelapsed);

            logf("tagtree_buffer_event: Set elapsed for %s to %lX\n",
                 str_or_empty(id3->title), id3->elapsed);
        }

        if (id3->offset == 0)
        {
            id3->offset = tagcache_get_numeric(&tcs, tag_lastoffset);

            logf("tagtree_buffer_event: Set offset for %s to %lX\n",
                 str_or_empty(id3->title), id3->offset);
        }
    }

    /* Store our tagcache index pointer. */
    if (numbering == tagcache_numbering())
        id3->tagcache_idx = tcs.idx_id+1;

    tagcache_search_finish(&tcs);
    return true;
}

static void tagtree_buffer_event(unsigned short id, void *ev_data)
{
    (void)id;
    struct mp3entry *id3 = ((struct track_event *)ev_data)->id3;

    bool runtimedb = global_settings.runtimedb;
    bool autoresume = itunesdb_resumes(id3->path);

    /* Its database number, which the list's speaker icon and the rating
       use; the data only if it is gathered */

    logf("be:%s", id3->path);

    while (! tagcache_is_fully_initialized())
        yield();

    /* Again if a commit renumbered the entries during the search's reads,
       whose files were opened before. */
    long numbering;
    do
    {
        numbering = tagcache_numbering();
        if (!buffer_event_once(id3, numbering, runtimedb, autoresume))
            return;
    } while (numbering != tagcache_numbering());
}

/* Reads the song's numbers again as it plays: a song replayed from the buffer
   still has those from when it was buffered, missing a new rating and counting
   its next play on from older plays. */
static void tagtree_track_change_event(unsigned short id, void *ev_data)
{
    (void)id;
    struct mp3entry *id3 = ((struct track_event *)ev_data)->id3;
    struct tagcache_numbers n;
    note_book_playing(id3);
    /* A part that starts with no place gets a nominal one, the book's:
       otherwise one reached as the part before plays out, or chosen, would
       have none until it stops. Its number is read again after each step
       that may wait. */
    if (book_playing >= 0 && itunesdb_resumes(id3->path)
        && book_now() >= 0 && tagcache_track_place(book_playing) <= 0)
    {
        tagcache_update_numeric(book_playing, tag_lastelapsed, 1);
        if (book_now() >= 0)
            tagcache_book_one_place(book_playing, -1);
    }
    if (!id3->tagcache_idx || !global_settings.runtimedb
        || !tagcache_get_numbers(id3->tagcache_idx - 1, &n))
        return;
    id3->playcount = n.playcount;
    id3->playtime = n.playtime;
    id3->lastplayed = n.lastplayed;
    /* the database's only: no file metadata carries one */
    id3->rating = n.rating;
}

/* An episode left this close to its end counts as played. */
#define EPISODE_END_MS 60000

static void tagtree_track_finish_event(unsigned short id, void *ev_data)
{
    (void)id;
    struct track_event *te = (struct track_event *)ev_data;
    struct mp3entry *id3 = te->id3;

    /* Its number is read again after a step that may wait: a commit meanwhile
       may renumber the entries, the id3's included. */
    if (id3->tagcache_idx <= 0)
    {
        logf("No tagcache index pointer found");
        return;
    }
    const int book = book_now();
    const bool part = id3->tagcache_idx > 0 && id3->tagcache_idx - 1 == book;
    if (part && !(te->flags & TEF_REWIND))
        book_playing = -1;

    bool auto_skip = te->flags & TEF_AUTO_SKIP;
    bool runtimedb = global_settings.runtimedb;
    bool autoresume = itunesdb_resumes(id3->path);

    /* An episode left in its last minute, or in the last half of a shorter
       one, ends as if played out; either way its mark comes off. */
    if ((itunesdb_track_flags(id3->path) & ITUNESDB_PODCAST) && id3->elapsed > 0)
    {
        const unsigned long left = id3->length > id3->elapsed ?
                                   id3->length - id3->elapsed : 0;
        if (!auto_skip && id3->length > 0
            && left <= MIN(EPISODE_END_MS, id3->length / 2))
            auto_skip = true;
        if (auto_skip && id3->tagcache_idx > 0)
            tagcache_set_unplayed(id3->tagcache_idx - 1, id3->path, false);
    }

    /* A play is a minute of a track, or all of a shorter one. A song resumed
       from its place counts as played when it ends, since the place says
       nothing of how long it was heard, unless nothing sounded (opened paused
       and left so). The autoresume point is always processed. */
    const unsigned long heard = chapters_heard(id3, te->flags & TEF_REWIND);
    if (runtimedb && (id3->elapsed == 0
        || (heard < 60 * 1000 && !auto_skip)
        || (autoresume && !auto_skip)
        || audio_paused_unheard()
        ))
    {
        logf("not db logging unplayed or skipped track");
        runtimedb = false;
    }

    /* 3s because that is the threshold the WPS uses to rewind instead
       of skip backwards */
    if (autoresume && (id3->elapsed == 0
        || (id3->elapsed < 3 * 1000 && !auto_skip)))
    {
        logf("not logging autoresume");
        autoresume = false;
    }

    /* Do not gather data unless proper setting has been enabled and at least
       one is still slated to be recorded */
    if (!(runtimedb || autoresume))
    {
        logf("runtimedb gathering and autoresume not enabled/ignored");
        return;
    }

    long lastplayed = tagcache_increase_serial();
    if (lastplayed < 0)
    {
        logf("incorrect tc serial:%ld", lastplayed);
        return;
    }
#if CONFIG_RTC
    /* A time rather than a serial number, so Play Counts can tell iTunes
       when; later plays still have larger values. */
    long now = mktime(get_time());
    if (now > lastplayed)
        lastplayed = now;
#endif

    if (runtimedb)
    {
        long playcount;
        long playtime;

        /* on from the database's: the track's may be from when it was
           buffered, replayed from the buffer */
        struct tagcache_numbers n;
        const bool fresh = id3->tagcache_idx > 0
                           && tagcache_get_numbers(id3->tagcache_idx - 1, &n);
        playcount = (fresh ? n.playcount : id3->playcount) + 1;

        /* Ignore the last 15s (crossfade etc.) */
        playtime = (fresh ? n.playtime : id3->playtime)
                   + MIN(id3->length, id3->elapsed + 15 * 1000);

        logf("ube:%s", id3->path);
        logf("-> %ld/%ld", playcount, playtime);
        logf("-> %ld/%ld/%ld", id3->elapsed, id3->length,
             MIN(id3->length, id3->elapsed + 15 * 1000));

        /* Queue the updates to the tagcache system. */
        tagcache_update_track(id3, tag_playcount, playcount);
        /* the record of the play just ended says so */
        history_counted(id3);
        tagcache_update_track(id3, tag_playtime, playtime);
        tagcache_update_track(id3, tag_lastplayed, lastplayed);
    }

    if (autoresume)
    {
        unsigned long elapsed = auto_skip ? 0 : id3->elapsed;
        unsigned long offset = auto_skip ? 0 : id3->offset;
        tagcache_update_track(id3, tag_lastelapsed, elapsed);
        tagcache_update_track(id3, tag_lastoffset, offset);
        /* a part stopped at a place: that is now the book's one place */
        if (part && elapsed > 0 && id3->tagcache_idx > 0)
            tagcache_book_one_place(id3->tagcache_idx - 1, -1);

        logf("tagtree_track_finish_event: Save resume for %s: %lX %lX",
             str_or_empty(id3->title), elapsed, offset);
    }
}

int tagtree_export(void)
{
    struct tagcache_search tcs;

    splash(0, ID2P(LANG_CREATING));
    if (!tagcache_create_changelog(&tcs))
    {
        splash(HZ*2, ID2P(LANG_FAILED));
    }

    return 0;
}

int tagtree_import(void)
{
    splash(0, ID2P(LANG_WAIT));
    if (!tagcache_import_changelog())
    {
        splash(HZ*2, ID2P(LANG_FAILED));
    }

    return 0;
}

static bool alloc_menu_parse_buf(char *buf, int type)
{
    /* allocate a new menu item (if needed) initialize it with data parsed
       from buf Note: allows setting menu type, type ignored when < 0
    */
    /* Allocate */
    if (menu->items[menu->itemcount] == NULL)
        menu->items[menu->itemcount] = tagtree_alloc0(sizeof(struct menu_entry));
    if (!menu->items[menu->itemcount])
    {
        logf("tagtree failed to allocate %s", "menu items");
        return false;
    }

    /* Initialize */
    core_pin(tagtree_handle);
    if (parse_search(menu->items[menu->itemcount], buf))
    {
        if (type >= 0)
            menu->items[menu->itemcount]->type = type;
        menu->itemcount++;
    }
    core_unpin(tagtree_handle);
    return true;
}

static void build_firstletter_menu(char *buf, size_t bufsz)
{
#if 0 /* GCC complains about this I can't find a definitive answer */
    const char *subitem = buf;
    size_t l = strlen(buf) + 1;
    buf+=l;
    bufsz-=l;
#else
    char subitem[32]; /* canonicalartist longest subitem we expect add a bit extra..*/
    strmemccpy(subitem, buf, sizeof(subitem));
#endif

    const char * const fmt ="\"%s\"-> %s ? %s %c\"%c\"-> %s =\"fmt_title\"";
    const char * const showsub = /* album subitem for canonicalartist */
        ((strcasestr(subitem, "artist") == NULL) ? "title" : "album -> title");

    /* Using >= "0" & <= "9" does not work as intended in all cases
    we need to use the previous & the next character in the ASCII table
    which are "/" and ":" to get the intended effect */
    const char * fmt_numeric ="\"%s\"-> %s ? %s > \"/\" & %s < \":\" -> %s =\"fmt_title\"";
    snprintf(buf, bufsz, fmt_numeric,
            str(LANG_DISPLAY_NUMERIC), subitem, subitem, subitem, showsub);

    if (!alloc_menu_parse_buf(buf, menu_byfirstletter))
    {
        return;
    }

    for (int i = 0; i < 26; i++)
    {
        snprintf(buf, bufsz, fmt, "#", subitem, subitem,'^', 'A' + i, showsub);
        buf[1] = 'A' + i; /* overwrite the placeholder # with the current letter */
        /* ex: "A" -> title ? title ^ "A" -> title = "fmt_title" */
        if (!alloc_menu_parse_buf(buf, menu_byfirstletter))
        {
            return;
        }
    }

    /* use lower character there because strncasecmp works will convert them anyway */
    const char * fmt_special ="\"%s\"-> %s ? %s *^ "\
    "\"a|b|c|d|e|f|g|h|i|j|k|l|m|n|o|p|q|r|s|t|u|v|w|x|y|z|0|1|2|3|4|5|6|7|8|9\" -> %s =\"fmt_title\"";
    snprintf(buf, bufsz, fmt_special,
        str(LANG_DISPLAY_SPECIAL_CHARACTER), subitem, subitem, showsub);

    if (!alloc_menu_parse_buf(buf, menu_byfirstletter))
    {
        return;
    }
}

static bool parse_menu(const char *filename);
static int parse_line(int n, char *buf, void *parameters)
{
    char data[256];
    int variable;
    static bool read_menu;
    int i;
    char *p;

    (void)parameters;

    /* Strip possible <CR> at end of line. */
    p = strchr(buf, '\r');
    if (p != NULL)
        *p = '\0';

    logf("parse:%d/%s", n, buf);

    /* First line, do initialisation. */
    if (n == 0)
    {
        if (strcasecmp(TAGNAVI_VERSION, buf))
        {
            logf("Version mismatch");
            return -1;
        }

        read_menu = false;
    }

    if (buf[0] == '#')
        return 0;

    if (buf[0] == '\0')
    {
        if (read_menu)
        {
            /* End the menu */
            read_menu = false;
        }
        return 0;
    }

    if (!read_menu)
    {
        strp = buf;
        if (get_tag(&variable) <= 0)
            return 0;

        switch (variable)
        {
            case var_format:
                if (add_format(strp) < 0)
                {
                    logf("Format add fail: %s", data);
                }
                break;

            case var_include:
                if (get_token_str(data, sizeof(data)) < 0)
                {
                    logf("%%include empty");
                    return 0;
                }

                if (!parse_menu(data))
                {
                    logf("Load menu fail: %s", data);
                }
                break;
            case menu_byfirstletter: /* Fallthrough */
            case var_menu_start:
                if (menu_count >= TAGMENU_MAX_MENUS)
                {
                    logf("max menucount reached");
                    return 0;
                }

                if (get_token_str(data, sizeof data) < 0)
                {
                    logf("%%menu_start id empty");
                    return 0;
                }

                menu = NULL;
                for (i = 0; i < menu_count; i++)
                {
                    if (!strcasecmp(menus[i]->id, data))
                    {
                        menu = menus[i];
                    }
                }

                if (menu == NULL)
                {
                    menus[menu_count] = tagtree_alloc0(sizeof(struct menu_root));
                    if (!menus[menu_count])
                    {
                        logf("tagtree failed to allocate %s", "menu");
                        return -2;
                    }
                    menu = menus[menu_count];
                    ++menu_count;
                    strmemccpy(menu->id, data, MAX_MENU_ID_SIZE);
                }

                if (get_token_str(menu->_title, sizeof(menu->_title)) < 0)
                {
                    logf("%%menu_start title empty");
                    return 0;
                }

                /* Attempt to match title to lang_id for voicing/translation */
                int lang_id = lang_english_to_id(menu->_title);
                if (lang_id >= 0)
                    menu->title = ID2P(lang_id);
                else
                    menu->title = menu->_title;

                logf("menu: %s id: %ld", P2STR(menu->title), P2ID(menu->title));

                if (variable == menu_byfirstletter)
                {
                    if (get_token_str(data, sizeof(data)) < 0)
                    {
                        logf("%%firstletter_menu has no subitem"); /*artist,album*/
                        return 0;
                    }
                    logf("A-Z Menu subitem: %s", data);
                    read_menu = false;
                    build_firstletter_menu(data, sizeof(data));
                    break;
                }
                read_menu = true;
                break;

            case var_rootmenu:
                /* Only set root menu once. */
                if (rootmenu >= 0)
                    break;

                if (get_token_str(data, sizeof(data)) < 0)
                {
                    logf("%%rootmenu empty");
                    return 0;
                }

                for (i = 0; i < menu_count; i++)
                {
                    if (!strcasecmp(menus[i]->id, data))
                    {
                        rootmenu = i;
                    }
                }
                break;
        }

        return 0;
    }

    if (menu->itemcount >= TAGMENU_MAX_ITEMS)
    {
        logf("max itemcount reached");
        return 0;
    }

    if (!alloc_menu_parse_buf(buf, -1))
    {
        return -2;
    }

    return 0;
}

static bool parse_menu(const char *filename)
{
    int fd;
    char buf[1024];
    int rc;

    if (menu_count >= TAGMENU_MAX_MENUS)
    {
        logf("max menucount reached");
        return false;
    }

    fd = open(filename, O_RDONLY);
    if (fd < 0)
    {
        logf("Search instruction file not found.");
        return false;
    }

    /* Now read file for real, parsing into si */
    rc = fast_readline(fd, buf, sizeof buf, NULL, parse_line);
    close(fd);

    return (rc >= 0);
}

static void tagtree_unload(struct tree_context *c)
{
    /* may be spurious... */
    core_pin(tagtree_handle);
    /* the menu's rows and the kept list go with the menus */
    root_rows = 0;
    kept_hash = 0;

    remove_event(PLAYBACK_EVENT_TRACK_BUFFER, tagtree_buffer_event);
    remove_event(PLAYBACK_EVENT_TRACK_CHANGE, tagtree_track_change_event);
    remove_event(PLAYBACK_EVENT_TRACK_FINISH, tagtree_track_finish_event);

    if (c)
    {
        tree_lock_cache(c);
        struct tagentry *dptr = root_entries;
        menu = menus[c->currextra];
        /* The buffer is freed and the cache unlocked regardless: returning
           here would leave both pinned. */
        if (!menu)
            logf("tagtree menu doesn't exist");

        for (int i = 0; menu && i < menu->itemcount; i++)
        {
            dptr->name = NULL;
            dptr->newtable = 0;
            dptr->extraseek = 0;
            dptr->customaction = ONPLAY_NO_CUSTOMACTION;
            dptr++;
        }
    }

    for (int i = 0; i < menu_count; i++)
        menus[i] = NULL;
    menu_count = 0;

    for (int i = 0; i < format_count; i++)
        formats[i] = NULL;
    format_count = 0;

    core_free(tagtree_handle);
    tagtree_handle   = 0;
    tagtree_buf_used = 0;
    tagtree_bufsize  = 0;

    if (c)
        tree_unlock_cache(c);
}

/* The levels of Music's Artists and Genres that list song artists, as in
   tagnavi.config: a bit per level, by the item's number in Music's own menu,
   since the buffer they are in moves. Group by Album Artist makes them list
   album artists instead, the list Go to Artist opens. */
static uint8_t artist_levels[TAGMENU_MAX_ITEMS];

static void artist_levels_mark(void)
{
    const struct menu_root *root = menus[rootmenu];
    memset(artist_levels, 0, sizeof(artist_levels));
    for (int i = 0; root && i < root->itemcount; i++)
    {
        const int lang = P2ID((const unsigned char *)root->items[i]->name);
        const struct search_instruction *si = &root->items[i]->si;
        if (root->items[i]->type != menu_next
            || (lang != LANG_ARTISTS && lang != LANG_GENRES))
            continue;
        for (int level = 0; level < si->tagorder_count; level++)
        {
            if (si->tagorder[level] == tag_virt_canonicalartist)
                artist_levels[i] |= 1 << level;
        }
    }
}

/* Returns the tag Group by Album Artist makes those levels list. */
static int artist_levels_wanted(void)
{
    return global_settings.artists_by_album_artist ? tag_albumartist
                                                   : tag_virt_canonicalartist;
}

static void artist_levels_apply(void)
{
    const int tag = artist_levels_wanted();
    const struct menu_root *root = rootmenu >= 0 ? menus[rootmenu] : NULL;
    for (int i = 0; root && i < root->itemcount; i++)
    {
        for (int level = 0; level < MAX_TAGS; level++)
        {
            if (artist_levels[i] & (1 << level))
                root->items[i]->si.tagorder[level] = tag;
        }
    }
}

/* Returns an item's first artist level, -1 if it has none. */
static int artist_levels_first(int item)
{
    for (int level = 0; level < MAX_TAGS; level++)
    {
        if (artist_levels[item] & (1 << level))
            return level;
    }
    return -1;
}

/* Returns the first of those levels if si is Artists' or Genres', else -1. */
static int artists_level(const struct search_instruction *si)
{
    const struct menu_root *root = rootmenu >= 0 ? menus[rootmenu] : NULL;
    for (int i = 0; root && si && i < root->itemcount; i++)
    {
        if (&root->items[i]->si == si)
            return artist_levels_first(i);
    }
    return -1;
}

/* Returns the tag of those levels, -1 if there are none. */
static int artist_levels_tag(void)
{
    const struct menu_root *root = rootmenu >= 0 ? menus[rootmenu] : NULL;
    for (int i = 0; root && i < root->itemcount; i++)
    {
        const int level = artist_levels_first(i);
        if (level >= 0)
            return root->items[i]->si.tagorder[level];
    }
    return -1;
}

static bool initialize_tagtree(void) /* also used when user selects 'Reload' in 'custom menu'*/
{
    max_history_level = 0;
    format_count = 0;
    menu_count = 0;
    menu = NULL;
    rootmenu = -1;
    tagtree_handle = core_alloc_maximum(&tagtree_bufsize, &ops);
    if (tagtree_handle < 0)
        panicf("tagtree OOM");

    /* Use the user tagnavi config if present, otherwise use the default. */
    const char* tagnavi_file;
    if(file_exists(TAGNAVI_USER_CONFIG))
        tagnavi_file = TAGNAVI_USER_CONFIG;
    else
        tagnavi_file = TAGNAVI_DEFAULT_CONFIG;

    if (!parse_menu(tagnavi_file))
    {
        tagtree_unload(NULL);
        return false;
    }

    /* safety check since tree.c needs to cast tagentry to entry */
    if (sizeof(struct tagentry) != sizeof(struct entry))
        panicf("tagentry(%zu) and entry mismatch(%zu)",
                sizeof(struct tagentry), sizeof(struct entry));

    /* If no root menu is set, assume it's the first single menu
     * we have. That shouldn't normally happen. */
    if (rootmenu < 0)
        rootmenu = 0;
    artist_levels_mark();
    artist_levels_apply();

    add_event(PLAYBACK_EVENT_TRACK_BUFFER, tagtree_buffer_event);
    add_event(PLAYBACK_EVENT_TRACK_CHANGE, tagtree_track_change_event);
    add_event(PLAYBACK_EVENT_TRACK_FINISH, tagtree_track_finish_event);

    core_shrink(tagtree_handle, NULL, tagtree_buf_used);
    return true;
}

static bool tagnavi_loaded;
static void kept_place_read(void);

void tagtree_init(void)
{
    tagnavi_loaded = initialize_tagtree();
    slot_lists_read();
    if (tagnavi_loaded)
        kept_place_read();
}

bool tagtree_ready(void)
{
    return tagnavi_loaded;
}

/* Writes the name of song idx without a title to buf: its file name without
   the extension, as the Music app shows it. False if it is not known. */
static bool song_file_name(struct tagcache_search *tcs, int idx, char *buf,
                           long size)
{
    if (!tagcache_retrieve(tcs, idx, tag_virt_basename, buf, size))
        return false;
    char *dot = strrchr(buf, '.');
    if (dot && dot != buf)
        *dot = '\0';
    return true;
}

static int format_str(struct tagcache_search *tcs, struct display_format *fmt,
                      char *buf, int buf_size)
{
    static char fmtbuf[20];
    bool read_format = false;
    unsigned fmtbuf_pos = 0;
    int parpos = 0;
    int buf_pos = 0;
    int i;

    /* memset(buf, 0, buf_size); probably uneeded */
    for (i = 0; fmt->formatstr[i] != '\0'; i++)
    {
        if (fmt->formatstr[i] == '%')
        {
            read_format = true;
            fmtbuf_pos = 0;
            if (parpos >= fmt->tag_count)
            {
                logf("too many format tags");
                return -1;
            }
        }

        char formatchar = fmt->formatstr[i];

        if (read_format)
        {
            fmtbuf[fmtbuf_pos++] = formatchar;
            if (fmtbuf_pos >= sizeof fmtbuf)
            {
                logf("format parse error");
                return -2;
            }

            if (formatchar == 's' || formatchar == 'd')
            {
                unsigned space_left = buf_size - buf_pos;
                char tmpbuf[MAX_PATH];
                const char *result;

                fmtbuf[fmtbuf_pos] = '\0';
                read_format = false;

                switch (formatchar)
                {
                case 's':
                    if (fmt->tags[parpos] == tcs->type)
                    {
                        result = tcs->result;
                    }
                    else
                    {
                        /* Need to fetch the tag data. */
                        int tag = fmt->tags[parpos];

                        if (!tagcache_retrieve(tcs, tcs->idx_id,
                                               tag, tmpbuf, sizeof tmpbuf))
                        {
                            logf("retrieve failed");
                            return -3;
                        }

                        result = tmpbuf;
                        /* an empty one, as a list of that tag names it */
                        if (!strcmp(tmpbuf, UNTAGGED)
                            && !(tag == tag_title
                                 && song_file_name(tcs, tcs->idx_id, tmpbuf,
                                                   sizeof tmpbuf)))
                            result = untagged_name(tag);
                    }
                    buf_pos +=
                        snprintf(&buf[buf_pos], space_left, fmtbuf, result);
                    break;

                case 'd':
                    buf_pos +=
                        snprintf(&buf[buf_pos], space_left, fmtbuf,
                                 tagcache_get_numeric(tcs, fmt->tags[parpos]));
                }

                parpos++;
            }
        }
        else
            buf[buf_pos++] = formatchar;

        if (buf_pos >= buf_size - 1)    /* need at least one more byte for \0 */
        {
            logf("buffer overflow");
            return -4;
        }
    }

    buf[buf_pos++] = '\0';

    return 0;
}

static struct tagentry* get_entries(struct tree_context *tc)
{
    return core_get_data(tc->cache.entries_handle);
}

static void tcs_get_basename(struct tagcache_search *tcs, bool is_basename)
{
    if (is_basename)
    {
        char* basename = strrchr(tcs->result, '/');
        if (basename != NULL)
        {
            tcs->result = basename + 1;
            tcs->result_len = strlen(tcs->result) + 1;
        }
    }
}

/* On Updating Library's screen, polled by the Songs step's search and
   playlist write. Returns false on Menu (as action_userabort()) or on USB,
   power-off or reboot, which library_update_hold() holds until the screen's
   steps end. Answered here, USB would run its own Updating Library
   mid-search, and the search would go on over that one's list. A USB
   connection already over (usb_handover_wanted()) is not a session and the
   search goes on. */
static bool boot_screen_go_on(void)
{
    const int action = get_action(CONTEXT_STD, TIMEOUT_NOBLOCK);
    if ((action == SYS_USB_CONNECTED && usb_handover_wanted())
        || action == SYS_POWEROFF || action == SYS_REBOOT)
    {
        library_update_hold(action);
        return false;
    }
    if (action == ACTION_STD_CANCEL)
        return false;
    default_event_handler(action);
    return true;
}

/* Returns false when the user leaves. */
static bool tagtree_search_progress(int count)
{
    if (list_on_boot_screen)
    {
        /* Every 64th row only: reading buttons and the screen on each row
           dominates the step. */
        static unsigned int rows;
        if (++rows & 63)
            return true;
        library_update_songs_progress(0, 0);
        /* Called within a search, which holds commits off. */
        yield();
        return boot_screen_go_on();
    }
    return show_search_progress(false, count, 0, 0);
}

/* Returns the format group of the list's rows. */
static int format_group(struct tree_context *c, int level)
{
    /* sorted by albums: the view with the disc number etc. */
    return c->currtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS
        ? csi->format_id[level + 1] : csi->format_id[level];
}

/* Returns the format of rows that show the searched name as is ("%s"), with
   only names before it that show otherwise, each by its own "is" format; NULL
   if the list's formats do more. Formatting is costlier than the search. */
static const struct display_format *plain_format(int group, int tag)
{
    if (TAGCACHE_IS_NUMERIC(tag))
        return NULL;
    for (int i = 0; i < format_count; i++)
    {
        const struct display_format *f = formats[i];
        if (f->group_id != group)
            continue;
        if (f->tag_count != 1 || strcmp(f->formatstr, "%s"))
            return NULL;
        if (f->clause_count == 0)
            return f->tags[0] == tag ? f : NULL;
        const struct tagcache_search_clause *cl = f->clause[0];
        if (f->clause_count != 1 || cl->tag != tag || cl->type != clause_is
            || cl->numeric || !cl->str)
            return NULL;
    }
    return NULL;
}

/* True if a row of that name shows by the plain format. */
static bool shows_plain(const struct display_format *plain, const char *name)
{
    for (int i = 0; i < format_count && formats[i] != plain; i++)
    {
        if (formats[i]->group_id == plain->group_id
            && !strcasecmp(formats[i]->clause[0]->str, name))
            return false;
    }
    return true;
}

/* Tags that change as music plays, without a new database. */
static bool tag_of_stats(int tag)
{
    switch (tag)
    {
        case tag_playcount: case tag_rating: case tag_playtime:
        case tag_lastplayed: case tag_lastelapsed: case tag_lastoffset:
        case tag_virt_playtime_min: case tag_virt_playtime_sec:
        case tag_virt_autoscore:
            return true;
    }
    return false;
}

/* True if a list is searched or shown by them: Most Played, Recently Played. */
static bool list_of_stats(int group, int tag, int level)
{
    if (tag_of_stats(tag))
        return true;
    for (int i = 0; i <= level; i++)
    {
        if (tag_of_stats(csi->tagorder[i]))
            return true;
        for (int j = 0; j < csi->clause_count[i]; j++)
        {
            if (tag_of_stats(csi->clause[i][j]->tag))
                return true;
        }
    }
    for (int i = 0; i < format_count; i++)
    {
        if (formats[i]->group_id != group)
            continue;
        for (int j = 0; j < formats[i]->tag_count; j++)
        {
            if (tag_of_stats(formats[i]->tags[j]))
                return true;
        }
        for (int j = 0; j < formats[i]->clause_count; j++)
        {
            if (tag_of_stats(formats[i]->clause[j]->tag))
                return true;
        }
    }
    return false;
}

/* Music > Recently Added, with Albums' form in tagnavi.config: its top is the
   most recently added albums, not a search (make_recent()). */
static bool is_recent(const struct search_instruction *si)
{
    return section_is(si, LANG_RECENTLY_ADDED);
}

/* Albums' Sort By, global_settings.albums_sort */
enum { ALBUMS_BY_YEAR, ALBUMS_BY_NAME, ALBUMS_BY_ARTIST };

static int albums_setting(void)
{
    const int order = global_settings.albums_sort;
    return order >= ALBUMS_BY_YEAR && order <= ALBUMS_BY_ARTIST ? order
                                                                : ALBUMS_BY_YEAR;
}

/* Music > Albums: the album tag alone, at the top, as go_to_row() finds it. */
static bool is_albums(const struct search_instruction *si)
{
    return si && si->tagorder[0] == tag_album && si->clause_count[0] == 0
           && !is_recent(si);
}

/* True if album numbers fit the rows (struct tagentry's album); a larger table
   leaves album lists in one line. */
static bool album_numbers_fit(void)
{
    return album_years_count() <= ROW_NO_MAX;
}

/* A row whose songs are a name's merged compilations of every album artist
   (album_is_merged()), in place of an album artist's seek. */
#define ARTIST_COMPILATIONS (-2)

/* Returns the album artist the songs of a row of the last list belong to: an
   Albums row whose name several album artists share (one row each), or
   ARTIST_COMPILATIONS for the name's merged compilations. -1 for another row,
   whose songs are of its name alone. */
static int32_t row_artist(const struct tagentry *row)
{
    int n = 0;
    if (!entries_split || row->newtable != TABLE_NAVIBROWSE || row->album.no < 0
        || row->customaction != ONPLAY_NO_CUSTOMACTION)
        return -1;
    album_years_find(row->extraseek, &n);
    if (n <= 1)
        return -1;
    return album_is_merged(row->album.no) ? ARTIST_COMPILATIONS
                                          : album_years_artist(row->album.no);
}

/* Keys in the albums' date order (album_date_order()): undated after, songs
   without an album last. */
#define KEY_UNDATED (INT32_MAX - 1)
#define KEY_LAST    INT32_MAX
static int32_t date_key(int32_t date, bool unknown)
{
    if (unknown)
        return KEY_LAST;
    const int32_t order = album_date_order(date);
    return order ? order : KEY_UNDATED;
}

/* Returns a key's year, 0 for none, YEAR_LAST for songs without an album. */
static int key_year(int32_t key)
{
    return key == KEY_LAST ? YEAR_LAST : key == KEY_UNDATED ? 0 : key / 10000;
}

/* An Albums row's key: its name's latest date, or its own album's when the
   name's albums are split; its year alone when the table has no number for
   its album. */
static int32_t year_key(const struct tagentry *e)
{
    if (e->album.year == YEAR_LAST)
        return KEY_LAST;
    int32_t date = 0;
    if (e->album.no >= 0)
        date = entries_split ? album_years_date(e->album.no)
                             : album_years_name_date_of(e->album.no);
    if (album_date_year(date) != e->album.year)
        date = e->album.year;
    return date_key(date, false);
}

/* An Albums by Artist row's key: its album's place in that order, made with
   the table (album_years_artist_place()). Songs without an album and albums
   the table lacks go last. */
static int32_t artist_key(const struct tagentry *e)
{
    const int place = e->album.year == YEAR_LAST ? -1
                      : album_years_artist_place(e->album.no);
    return place < 0 ? KEY_LAST : place;
}

/* A stable sort by key: each row's key is computed once and sorted with its
   place in the room for as many rows after them, then rows move to their
   places along the order's cycles. */
struct row_key {
    int32_t key, row;
};
_Static_assert(2 * sizeof(struct row_key) <= sizeof(struct tagentry),
               "the keys and their merge in the room of as many rows");
static void sort_albums(struct tagentry *e, int n, struct tagentry *room,
                        int32_t (*key_of)(const struct tagentry *))
{
    struct row_key *keys = (struct row_key *)room, *tmp = keys + n;
    for (int i = 0; i < n; i++)
        keys[i] = (struct row_key){ key_of(&e[i]), i };
    for (int width = 1; width < n; width *= 2)
    {
        for (int lo = 0; lo < n; lo += 2 * width)
        {
            const int mid = MIN(lo + width, n), hi = MIN(lo + 2 * width, n);
            int a = lo, b = mid, k = lo;
            while (a < mid && b < hi)
                tmp[k++] = keys[b].key < keys[a].key ? keys[b++] : keys[a++];
            while (a < mid)
                tmp[k++] = keys[a++];
            while (b < hi)
                tmp[k++] = keys[b++];
        }
        memcpy(keys, tmp, n * sizeof(*keys));
    }
    for (int i = 0; i < n; i++)
    {
        if (keys[i].row < 0 || keys[i].row == i)
            continue;
        const struct tagentry first = e[i];
        int to = i;
        while (keys[to].row != i)
        {
            const int from = keys[to].row;
            e[to] = e[from];
            keys[to].row = -1;
            to = from;
        }
        e[to] = first;
        keys[to].row = -1;
    }
}

/* True if the tag's name at seek is a real one, not UNTAGGED, in RAM. */
static bool tag_named(int tag, long seek)
{
#ifdef HAVE_TC_RAMCACHE
    char probe[2];
    return tagcache_tag_string(tag, seek, probe, sizeof(probe));
#else
    (void)tag; (void)seek;
    return false;
#endif
}

/* Songs' sort keys, compared instead of names: the album's number in the
   table of years or its place by date, then disc and track; by artist, the
   artist's place in its tag file first. Songs without an album go last by
   name; an artist without a name goes last. */
struct song_key {
    uint32_t hi, lo;
};
struct album_place {
    int32_t key, no;
};
#define SONG_ALBUM_NONE 0xffffu
/* Rows are 32 bits, SONGS_ROW_NONE for none, at most SONGS_SORT_MAX, which a
   file's count is checked against. The marks of rows moved or seen are bits
   past the places (songs_marks()). */
#define SONGS_SORT_MAX  0x00ffffff

static int cmp_album_place(const void *p1, const void *p2)
{
    const struct album_place *a = p1, *b = p2;
    if (a->key != b->key)
        return a->key < b->key ? -1 : 1;
    return a->no < b->no ? -1 : a->no > b->no;
}

static bool key_before(const struct song_key *a, const struct song_key *b)
{
    return a->hi != b->hi ? a->hi < b->hi : a->lo < b->lo;
}

/* For songs_orders_write(): Songs is made by name whatever its Sort By, with
   the sort's room in it, NULL for none. Valid while the lists' buffers are
   held still. */
static bool songs_for_orders;
static struct song_key *songs_orders_keys;
/* Updating Library's search writes the orders from the list by name as it is
   found, before sorting it by Sort By from them; cleared once written. */
static bool songs_orders_with_list;
static void songs_orders_put(struct tree_context *c, struct song_key *keys);

/* Returns the sort's room for n songs in the names' room past used. Nothing
   is allocated, so it works while music plays: the keys, the albums' keys,
   then the row numbers twice, or before them the albums' places by date.
   NULL without room, for no songs, or when the albums exceed their keys' 16
   bits; Songs then has no Sort By. */
static struct song_key *songs_sort_room(struct tree_context *c, int n, long used)
{
    char *names = core_get_data(c->cache.name_buffer_handle);
    struct song_key *keys = (struct song_key *)ALIGN_UP((uintptr_t)(names + used),
                                                         sizeof(uint32_t));
    const int albums = album_years_count();
    if (n <= 0 || n > SONGS_SORT_MAX || albums >= (int)SONG_ALBUM_NONE)
        return NULL;
    const size_t need = n * sizeof(*keys) + ALIGN_UP(albums, 2) * sizeof(uint16_t)
                        + MAX(2 * n * sizeof(uint32_t),
                              albums * sizeof(struct album_place));
    return (char *)keys + need <= names + c->cache.name_buffer_size ? keys : NULL;
}

/* A row of Songs in an order: the row of the by-name list that goes there and
   what it keeps, its album's number for the cover, or by year the album's
   year. The sort and the orders' file both use this layout. */
struct song_place {
    uint32_t from;
    int32_t value;
};
_Static_assert(sizeof(struct song_place) <= sizeof(struct song_key),
               "the places in the keys' room, the rows' bits after them in "
               "the rows' numbers' (songs_sort_room())");

/* True if row x goes before row y: by key, then by row for equal keys, as a
   stable sort of the by-name rows keeps them. */
static bool songs_row_before(const struct song_key *keys, int x, int y)
{
    return key_before(&keys[x], &keys[y])
           || (!key_before(&keys[y], &keys[x]) && x < y);
}

/* Sorts rows a[] stably by key with merges, using b, of as many, for room.
   Returns whichever of the two holds the result. */
static uint32_t *songs_rows_sort(const struct song_key *keys, int n,
                                 uint32_t *a, uint32_t *b)
{
    for (int width = 1; width < n; width *= 2)
    {
        for (int lo = 0; lo < n; lo += 2 * width)
        {
            const int mid = MIN(lo + width, n), hi = MIN(lo + 2 * width, n);
            int x = lo, y = mid, k = lo;
            while (x < mid && y < hi)
                b[k++] = key_before(&keys[a[y]], &keys[a[x]]) ? a[y++] : a[x++];
            while (x < mid)
                b[k++] = a[x++];
            while (y < hi)
                b[k++] = a[y++];
        }
        uint32_t *t = a;
        a = b;
        b = t;
        /* for the codec: nothing but this room is used across it */
        yield();
    }
    return a;
}

/* An order made before, the sort's hint from Updating Library
   (songs_orders_put()): its rows, the by-name entries it belongs to, each
   entry's row in this list (SONGS_ROW_NONE for none), and room for n rows and
   n bits. */
struct songs_hint {
    const struct song_place *old;
    const int32_t *ids;
    int n_old;
    const uint32_t *row_of;
    int entries;
    uint32_t *c;
    uint8_t *seen;
};
#define SONGS_ROW_NONE 0xffffffffu

/* Returns the n rows of an order from its hint: the old list's rows in their
   order, then the new rows sorted and merged in, using a and b of n for room.
   The result is then proved: every row once, each before the next
   (songs_row_before()), so it equals the sort's own. NULL if not proved, or if
   half the rows or more are new; the caller sorts them. */
static const uint32_t *songs_order_from_hint(const struct song_key *keys, int n,
                                             const struct songs_hint *t,
                                             uint32_t *a, uint32_t *b)
{
    uint32_t *const c = t->c;
    const size_t bits = (n + 7) / 8;
    int m = 0;
    memset(t->seen, 0, bits);
    for (int k = 0; k < t->n_old; k++)
    {
        const uint32_t from = t->old[k].from;
        if (from >= (uint32_t)t->n_old)
            return NULL;
        const int32_t id = t->ids[from];
        const uint32_t row = id >= 0 && id < t->entries ? t->row_of[id]
                                                         : SONGS_ROW_NONE;
        if (row >= (uint32_t)n || (t->seen[row >> 3] & (1 << (row & 7))))
            continue;
        t->seen[row >> 3] |= 1 << (row & 7);
        a[m++] = row;
    }
    if (2 * m <= n)
        return NULL;
    yield(); /* as in songs_order_sort(); its callers hold commits off */
    /* the new ones, in their by-name order, sorted by key: stable */
    int added = 0;
    for (int row = 0; row < n; row++)
    {
        if (!(t->seen[row >> 3] & (1 << (row & 7))))
            b[added++] = row;
    }
    const uint32_t *more = songs_rows_sort(keys, added, b, c);
    /* the two merged into c, or into b if the new ones are in c */
    uint32_t *out = more == c ? b : c;
    int x = 0, y = 0, k = 0;
    while (x < m && y < added)
        out[k++] = songs_row_before(keys, more[y], a[x]) ? more[y++] : a[x++];
    while (x < m)
        out[k++] = a[x++];
    while (y < added)
        out[k++] = more[y++];
    yield();
    /* prove it: every row once, each before the next */
    memset(t->seen, 0, bits);
    for (k = 0; k < n; k++)
    {
        const uint32_t row = out[k];
        if (row >= (uint32_t)n || (t->seen[row >> 3] & (1 << (row & 7)))
            || (k > 0 && !songs_row_before(keys, out[k - 1], row)))
            return NULL;
        t->seen[row >> 3] |= 1 << (row & 7);
    }
    return out;
}

/* Sorts the by-name list into an order, keeping the rows in place and giving
   each its album's number or year: a stable merge sort of the row numbers by
   songs_sort_room()'s keys, which the places then take; or from the hint, if
   it proves the same. */
static struct song_place *songs_order_sort(struct tree_context *c, int order,
                                           struct song_key *keys,
                                           const struct songs_hint *hint)
{
    struct tagentry *e = get_entries(c) + c->special_entry_count;
    const int n = current_entry_count - c->special_entry_count;
    const int albums = album_years_count();
    uint16_t *album_key = (uint16_t *)(keys + n);
    uint32_t *a = (uint32_t *)(album_key + ALIGN_UP(albums, 2));
    uint32_t *b = a + n;
    struct album_place *places = (struct album_place *)a;

    if (order == SONGS_BY_ALBUM)
    {
        for (int no = 0; no < albums; no++)
            album_key[no] = no;
    }
    else
    {
        for (int no = 0; no < albums; no++)
            places[no] = (struct album_place){
                date_key(album_years_date(no), false), no
            };
        qsort(places, albums, sizeof(*places), cmp_album_place);
        for (int i = 0; i < albums; i++)
            album_key[places[i].no] = i;
    }
    for (int no = 0; no < albums; no++)
    {
        if (!tag_named(tag_album, album_years_album(no)))
            album_key[no] = SONG_ALBUM_NONE;
    }

    /* Yields every 1024 songs. The callers hold commits off, which would take
       the memory the keys are read from: the list's search (make_entries())
       or songs_orders_put()'s hold. */
    for (int i = 0; i < n; i++)
    {
        if ((i & 1023) == 1023)
            yield();
        const int32_t idx = e[i].extraseek;
        const int no = album_years_number(tagcache_sort_key(idx, tag_album),
                                          tagcache_sort_key(idx, tag_albumartist));
        const uint32_t k = no >= 0 ? album_key[no] : SONG_ALBUM_NONE;
        const bool album = k != SONG_ALBUM_NONE;
        const long disc = MIN(MAX(tagcache_sort_key(idx, tag_discnumber), 0), 64);
        const long track = MIN(MAX(tagcache_sort_key(idx, tag_tracknumber), 0), 999);
        keys[i].lo = k << 16 | (album ? disc * 1000 + track : 0);
        keys[i].hi = 0;
        if (order == SONGS_BY_ARTIST)
        {
            const long artist = tagcache_sort_key(idx, tag_virt_canonicalartist);
            keys[i].hi = tag_named(tag_virt_canonicalartist, artist) ?
                         (uint32_t)artist : UINT32_MAX;
        }
        if (order == SONGS_BY_YEAR)
            e[i].album = (typeof(e[i].album)){
                .year = album ? album_years_year(no) : YEAR_LAST, .no = -1
            };
        else
            e[i].album = (typeof(e[i].album)){ .year = 0, .no = album ? no : -1 };
    }

    const uint32_t *sorted = hint ? songs_order_from_hint(keys, n, hint, a, b)
                                  : NULL;
    if (!sorted)
    {
        for (int i = 0; i < n; i++)
            a[i] = i;
        sorted = songs_rows_sort(keys, n, a, b);
    }

    struct song_place *rows = (struct song_place *)keys;
    for (int k = 0; k < n; k++)
        rows[k] = (struct song_place){
            sorted[k], order == SONGS_BY_YEAR ? e[sorted[k]].album.year
                                              : e[sorted[k]].album.no
        };
    return rows;
}

/* Returns a cleared bit per row for the n rows, past the n places, which take
   the keys' n * 8 bytes (songs_order_sort(), songs_order_read()). They lie in
   the room songs_sort_room() gives the albums' keys and row numbers after
   them, at least 2 n * 4 bytes, which are free once the places are made. */
static uint8_t *songs_marks(struct song_place *rows, int n)
{
    uint8_t *marks = (uint8_t *)(rows + n);
    memset(marks, 0, (n + 7) / 8);
    return marks;
}

static bool row_marked(const uint8_t *marks, int row)
{
    return marks[row >> 3] & (1 << (row & 7));
}

static void row_mark(uint8_t *marks, int row)
{
    marks[row >> 3] |= 1 << (row & 7);
}

/* Puts the by-name list in the order of those places: each row moves along
   the order's cycles, then gets what it keeps. */
static void songs_order_apply(struct tagentry *e, int n, struct song_place *rows,
                              int order)
{
    uint8_t *moved = songs_marks(rows, n);
    for (int i = 0; i < n; i++)
    {
        if (row_marked(moved, i) || rows[i].from == (uint32_t)i)
            continue;
        const struct tagentry first = e[i];
        int to = i;
        while (rows[to].from != (uint32_t)i)
        {
            const int from = rows[to].from;
            e[to] = e[from];
            row_mark(moved, to);
            to = from;
        }
        e[to] = first;
        row_mark(moved, to);
    }
    for (int i = 0; i < n; i++)
    {
        if (order == SONGS_BY_YEAR)
            e[i].album = (typeof(e[i].album)){ .year = rows[i].value, .no = -1 };
        else
            e[i].album = (typeof(e[i].album)){ .year = 0, .no = rows[i].value };
    }
}

/* Songs' orders kept in a file, so a list opens without sorting. Updating
   Library writes it (songs_orders_put()), each order's places in turn; a list
   reads its order's places into the sort's room. */
#define SONGS_ORDERS_FILE    ROCKBOX_DIR "/songs_orders.dat"
#define SONGS_ORDERS_MAGIC   0x4f535752 /* "RWSO" */
/* Raise with the keys, their order or the file's layout, and with anything
   made of the albums' dates: album_date_order(), album_date_year()
   (album_years.c) and date_key(). */
#define SONGS_ORDERS_VERSION 3 /* rows of 32 bits, music only */
#define SONGS_ORDERS         3 /* artist, album and year, in SONGS_BY_ order */
struct songs_orders_header {
    uint32_t magic, version;
    int32_t commitid;
    uint32_t room;          /* the lists' size, which decides whether the sort has room */
    uint32_t songs;         /* each order's places; 0 if the sort had no room */
    uint32_t songs_hash, albums_hash;   /* songs_inputs() */
    uint32_t rows_hash;     /* the by-name list the places belong to */
    uint32_t sum[SONGS_ORDERS]; /* one per order, over its places */
};
#define HASH_START 2166136261u

/* A hash of all the sort reads, so the file is used only for the same input:
   each song's places in its tag files (which the by-name list and the keys
   use), disc and track, the unnamed artist, and the table of years' albums in
   order with their seeks, dates and whether they have a name. */
struct songs_inputs {
    uint32_t songs, albums;
};

#ifdef HAVE_TC_RAMCACHE
struct songs_hashing {
    uint32_t hash;
    int32_t artist, unnamed;
};

/* Runs with the database in RAM held still: nothing waits here. */
static void songs_hash_track(int idx_id, const int32_t *seek, void *data)
{
    struct songs_hashing *h = data;
    /* Not a podcast episode: Songs lacks them, and Delete on the iPod
       removes one without a commit (tagcache_delete_track()). */
    if (tagcache_track_kind(idx_id) == 1)
        return;
    const int32_t artist = seek[tag_virt_canonicalartist];
    const int32_t of[] = {
        idx_id, seek[tag_title], seek[tag_album], seek[tag_albumartist], artist,
        seek[tag_discnumber], seek[tag_tracknumber]
    };
    h->hash = words_hash(of, sizeof(of), h->hash);
    /* names are unique in a tag file: at most one seek is the unnamed one */
    if (artist != h->artist)
    {
        h->artist = artist;
        if (!tag_named(tag_virt_canonicalartist, artist))
            h->unnamed = artist;
    }
}
#endif

#ifdef HAVE_TC_RAMCACHE
/* The state songs_inputs() depends on: the entries' generation and the table
   of years. */
struct songs_inputs_of {
    unsigned long entries;
    unsigned years;
    bool ready;
    int albums;
};

static void songs_inputs_now(struct songs_inputs_of *of)
{
    of->entries = tagcache_entries_generation();
    of->years = album_years_generation();
    of->ready = album_years_ready();
    of->albums = album_years_count();
}

static bool songs_inputs_same(const struct songs_inputs_of *a,
                              const struct songs_inputs_of *b)
{
    return a->entries && a->entries == b->entries && a->years == b->years
           && a->ready == b->ready && a->albums == b->albums;
}
#endif

static bool songs_inputs(struct songs_inputs *in)
{
#ifdef HAVE_TC_RAMCACHE
    /* as last computed, if nothing it reads has changed since */
    static struct {
        struct songs_inputs_of of;
        struct songs_inputs in;
    } kept;
    struct songs_inputs_of now;
    songs_inputs_now(&now);
    if (songs_inputs_same(&now, &kept.of))
    {
        *in = kept.in;
        return true;
    }
    struct songs_hashing h = { HASH_START, -1, -1 };
    if (!tagcache_for_each_track_yielding(songs_hash_track, &h))
        return false;
    in->songs = words_hash(&h.unnamed, sizeof(h.unnamed), h.hash);
    const int32_t albums = album_years_count();
    uint32_t hash = words_hash(&albums, sizeof(albums), HASH_START);
    for (int no = 0; no < albums; no++)
    {
        const int32_t album = album_years_album(no);
        const int32_t of[] = {
            album, album_years_artist(no), album_years_date(no),
            tag_named(tag_album, album)
        };
        hash = words_hash(of, sizeof(of), hash);
    }
    in->albums = hash;
    /* not kept if anything changed while the pass yielded */
    struct songs_inputs_of after;
    songs_inputs_now(&after);
    if (songs_inputs_same(&now, &after))
    {
        kept.of = now;
        kept.in = *in;
    }
    return true;
#else
    (void)in;
    return false;
#endif
}

static uint32_t songs_rows_hash(const struct tagentry *e, int n)
{
    uint32_t hash = HASH_START;
    for (int i = 0; i < n; i++)
        hash = (hash ^ (uint32_t)e[i].extraseek) * 16777619;
    return hash;
}

/* Returns the file open past its header if it matches the current library,
   table of years, rules and lists' size, else -1. */
static int songs_orders_open(struct songs_orders_header *h)
{
    struct songs_inputs in;
    const int fd = open(SONGS_ORDERS_FILE, O_RDONLY);
    if (fd < 0)
        return -1;
    if (read(fd, h, sizeof(*h)) == sizeof(*h)
        && h->magic == SONGS_ORDERS_MAGIC && h->version == SONGS_ORDERS_VERSION
        && h->commitid == tagcache_get_commitid()
        && h->room == (uint32_t)tree_get_context()->cache.max_entries
        && h->songs <= SONGS_SORT_MAX
        && ffilesize(fd) == (off_t)(sizeof(*h) + SONGS_ORDERS * h->songs
                                                 * sizeof(struct song_place))
        && songs_inputs(&in)
        && h->songs_hash == in.songs && h->albums_hash == in.albums)
        return fd;
    close(fd);
    return -1;
}

/* True if each row of the list is in the places once; else the move would
   not end. */
static bool songs_places_whole(struct song_place *rows, int n)
{
    uint8_t *seen = songs_marks(rows, n);
    bool whole = true;
    for (int k = 0; k < n && whole; k++)
    {
        const uint32_t from = rows[k].from;
        whole = from < (uint32_t)n && !row_marked(seen, from);
        if (whole)
            row_mark(seen, from);
    }
    return whole;
}

/* Reads an order's places for the by-name list just made into the sort's
   room. NULL if it is not to be read or is of another list; the list is then
   sorted. A file that matches but is not whole is removed, for the next
   Updating Library to write again. */
static struct song_place *songs_order_read(struct tree_context *c, int order,
                                           struct song_key *keys)
{
    const struct tagentry *e = get_entries(c) + c->special_entry_count;
    const int n = current_entry_count - c->special_entry_count;
    struct song_place *rows = (struct song_place *)keys;
    const ssize_t size = n * sizeof(*rows);
    struct songs_orders_header h;
    /* a sleeping hard disk is not woken for the file */
    if (!disk_free_for_ui(DISK_SPINNING))
        return NULL;
    const int fd = songs_orders_open(&h);
    if (fd < 0)
        return NULL;
    const bool ok = h.songs == (uint32_t)n && h.rows_hash == songs_rows_hash(e, n)
        && lseek(fd, sizeof(h) + (order - SONGS_BY_ARTIST) * size, SEEK_SET) >= 0
        && read(fd, rows, size) == size
        && words_hash(rows, size, HASH_START) == h.sum[order - SONGS_BY_ARTIST]
        && songs_places_whole(rows, n);
    close(fd);
    if (!ok)
        remove(SONGS_ORDERS_FILE);
    return ok ? rows : NULL;
}

/* A person's albums (an artist's, album artist's or composer's) at a search
   level: by year once the table of years is made, or by name per their Sort
   By, with All Songs. */
static bool persons_list(const struct search_instruction *si, int table,
                         int level)
{
    if (!si || table != TABLE_NAVIBROWSE || level <= 0
        || level >= si->tagorder_count || si->tagorder[level] != tag_album)
        return false;
    switch (si->tagorder[level - 1])
    {
        case tag_virt_canonicalartist:
        case tag_artist:
        case tag_albumartist:
        case tag_composer:
            return true;
    }
    return false;
}

static bool persons_albums(struct tree_context *c, int level, int tag)
{
    return tag == tag_album && persons_list(csi, c->currtable, level);
}

/* Their Sort By, global_settings.artist_albums_sort. */
enum { PERSONS_BY_YEAR, PERSONS_BY_NAME };

static bool persons_by_name(void)
{
    return global_settings.artist_albums_sort == PERSONS_BY_NAME;
}

/* Counts each song of a person's albums for All Songs; runs with the database
   in RAM held still, so nothing waits here. */
static void persons_match(const int32_t *tag_seek, void *data)
{
    (*(int *)data)++;
    album_years_match(tag_seek, NULL);
}

/* True if si is the search of the Music section so named in tagnavi.config. */
static bool section_is(const struct search_instruction *si, int lang)
{
    const int item = root_item_of(lang);
    return item >= 0 && si == &menus[rootmenu]->items[item]->si;
}

static bool in_section(int lang)
{
    return section_is(csi, lang);
}

/* Music > Podcasts' shows at its top level, with their Sort By,
   global_settings.podcasts_sort. Not Audiobooks' books. */
enum { SHOWS_BY_NAME, SHOWS_BY_NEWEST };

static bool podcasts_shows(const struct search_instruction *si, int table,
                           int level)
{
    return si && table == TABLE_NAVIBROWSE && level == 0
           && si->tagorder[0] == tag_album && section_is(si, LANG_PODCASTS);
}

static bool shows_by_newest(void)
{
    return global_settings.podcasts_sort == SHOWS_BY_NEWEST;
}

/* Music > Compilations, with Albums' form in tagnavi.config: only songs of a
   compilation (compilation_clause), with rows as Albums has them. With Artist
   under Album that is by name and album artist, a name's merged compilations
   one row (album_row_own()); otherwise each name is one row. */
static bool is_compilations(const struct search_instruction *si)
{
    return section_is(si, LANG_COMPILATIONS);
}

/* True if Compilations' row shows: Music Menu shows it and there is a
   compilation to list. */
static bool compilations_row(void)
{
    return global_settings.music_menu_show[MUSIC_SECTION_COMPILATIONS]
           && tagcache_compilation_songs() > 0;
}

/* Artists while Music shows Compilations: only songs not part of one, which
   are listed there instead. Its own search only; the copy Search and Go to
   Artist open (artists_copy) has them all. */
static bool artists_solo(const struct search_instruction *si)
{
    return compilations_row() && root_item_of(LANG_COMPILATIONS) >= 0
           && section_is(si, LANG_ARTISTS);
}

/* The artist lists that Artist Covers shows with covers: Music > Artists, the
   copy Search and Go to Artist open (artists_copy), and a genre's artists; of
   album or song artists, as Group by Album Artist sets. Not Composers. */
static bool artists_list(const struct search_instruction *si, int table,
                         int level)
{
    if (!si || table != TABLE_NAVIBROWSE || level < 0
        || level >= si->tagorder_count)
        return false;
    const int tag = si->tagorder[level];
    if (tag != tag_albumartist && tag != tag_virt_canonicalartist)
        return false;
    if (level == 0)
        return section_is(si, LANG_ARTISTS) || si == &artists_copy[0]
               || si == &artists_copy[1];
    return level == 1 && section_is(si, LANG_GENRES);
}

/* True if the tag's artists show with covers under the current settings and
   table. */
static bool artists_covered(int tag)
{
    return global_settings.artist_covers && list_covers_on()
           && artist_rows_of(tag) && album_numbers_fit();
}

/* True if an album of the table of years is a compilation: one of its songs
   is marked so and each song is, as the lists find them (tag_virt_compilation
   1 or 2). Compilations lists it, Artists does not. */
static bool album_is_compilation(int no)
{
    return album_years_compilation(no);
}

/* True if the compilation is merged: none of its songs has an album artist
   (tag_virt_compilation 2), so each song's artist counts as one. A name's
   merged compilations form one Albums row of all their album artists with
   Artist under Album; one with an album artist has a row of its own. */
static bool album_is_merged(int no)
{
    return album_years_compilation_merged(no);
}

/* A show's episodes in Podcasts, by date when the list is whole; list_hash()
   marks its id. */
static bool show_episodes(const struct search_instruction *si, int table,
                          int level)
{
    return table == TABLE_NAVIBROWSE && si && level > 0
           && level < si->tagorder_count && si->tagorder[level] == tag_title
           && si->tagorder[level - 1] == tag_album
           && section_is(si, LANG_PODCASTS) && song_places_known();
}

/* A book's parts in Audiobooks, in disc and track order. */
static bool book_parts(const struct search_instruction *si, int table,
                       int level)
{
    return table == TABLE_NAVIBROWSE && si && level > 0
           && level < si->tagorder_count && si->tagorder[level] == tag_title
           && si->tagorder[level - 1] == tag_album
           && section_is(si, LANG_AUDIOBOOKS) && song_places_known();
}

/* Per show sums at the end of the names' room, first one last (as
   song_groups()), filled by the search's match hook. A book's: its parts,
   those not heard, those begun, its length in ms, and the first part begun in
   the book's order by its key (part_key()) and entry, with the length of the
   parts before it, summed in a second pass. */
struct show_sums {
    int32_t album;       /* its name's seek, which its row has */
    int32_t albumartist; /* the first episode's, for its cover's album */
    int32_t episodes;
    int32_t unplayed;    /* those not yet played */
    int32_t started;     /* those begun */
    union {
        int32_t newest;  /* the newest one's date, 0 for none */
        int32_t length;
    };
    /* the newest begun episode, whose time left the row shows: its date
       and entry, -1 for none */
    union {
        int32_t started_date;
        int32_t before;
    };
    int32_t started_idx;
    int32_t key;
};

struct shows_counting {
    struct show_sums *end; /* past the first show */
    long room;             /* the names' room */
    const int *used;       /* what the rows' names have used of it */
    int count, last;
    bool full;             /* out of room: the names have reached the sums */
    bool books;            /* Audiobooks: a book's sums */
    int32_t playing;       /* the playing entry, set as it plays; -1 for none */
};

/* Returns a part's place in its book: disc, then track; 0 without either. */
static int32_t part_key(const int32_t *tag_seek)
{
    return (MAX(tag_seek[tag_discnumber], 0) << 16)
           | (MAX(tag_seek[tag_tracknumber], 0) & 0xffff);
}

/* Returns an episode's date as its row shows it and its list sorts:
   tag_date, or its year alone, as album dates use a song's; 0 for none. */
static long seek_date(const int32_t *tag_seek)
{
    const long date = tag_seek[tag_date], year = tag_seek[tag_year];
    return date > 0 ? date : year > 0 && year < 10000 ? year * 10000 : 0;
}

/* Returns the playing track's entry if it remembers its place and has one,
   with that place in *elapsed; -1 for none. An episode counts as begun as it
   plays. UI thread. */
static int32_t playing_entry(unsigned long *elapsed)
{
    const struct mp3entry *id3 = audio_current_track();
    if (!(audio_status() & AUDIO_STATUS_PLAY) || !id3 || id3->tagcache_idx <= 0
        || id3->elapsed == 0 || !itunesdb_resumes(id3->path))
        return -1;
    if (elapsed)
        *elapsed = id3->elapsed;
    return id3->tagcache_idx - 1;
}

static void shows_match(const int32_t *tag_seek, void *data)
{
    struct shows_counting *s = data;
    const int32_t album = tag_seek[tag_album];
    if (!s->full)
        s->full = *s->used + (long)(s->count * sizeof(*s->end)) > s->room;
    if (s->full)
        return;
    /* usually the show of the episode before */
    int i = s->last;
    if (i >= s->count || s->end[-1 - i].album != album)
    {
        for (i = 0; i < s->count && s->end[-1 - i].album != album; i++)
            ;
    }
    if (i == s->count)
    {
        if (*s->used + (long)((s->count + 1) * sizeof(*s->end)) > s->room)
        {
            s->full = true;
            return;
        }
        s->end[-1 - i] = (struct show_sums){
            .album = album, .albumartist = tag_seek[tag_albumartist],
            .started_idx = -1
        };
        s->count++;
    }
    struct show_sums *sums = &s->end[-1 - i];
    const int32_t idx = tagcache_match_entry(tag_seek);
    const long date = seek_date(tag_seek);
    const int state = idx >= 0 && idx == s->playing ? EPISODE_STARTED
                                                    : tagcache_episode_state(idx);
    sums->episodes++;
    s->last = i;
    if (s->books)
    {
        const int32_t key = part_key(tag_seek);
        sums->length += MAX(tag_seek[tag_length], 0);
        if (state == EPISODE_NEW)
            sums->unplayed++;
        else if (state == EPISODE_STARTED && (!sums->started++ || key < sums->key))
        {
            sums->key = key;
            sums->started_idx = idx;
        }
        return;
    }
    sums->newest = MAX(sums->newest, date);
    if (state == EPISODE_NEW)
        sums->unplayed++;
    else if (state == EPISODE_STARTED)
    {
        if (!sums->started++ || date > sums->started_date)
        {
            sums->started_date = date;
            sums->started_idx = idx;
        }
    }
    s->last = i;
}

/* The second pass over Audiobooks: for each book begun, the length of the
   parts before the one begun. */
static void books_before_match(const int32_t *tag_seek, void *data)
{
    struct shows_counting *s = data;
    const int32_t album = tag_seek[tag_album];
    int i = s->last;
    if (i >= s->count || s->end[-1 - i].album != album)
    {
        for (i = 0; i < s->count && s->end[-1 - i].album != album; i++)
            ;
    }
    if (i == s->count)
        return;
    struct show_sums *sums = &s->end[-1 - i];
    s->last = i;
    if (sums->started_idx >= 0 && part_key(tag_seek) < sums->key)
        sums->before += MAX(tag_seek[tag_length], 0);
}

static long episode_date(int32_t idx)
{
    const long date = tagcache_sort_key(idx, tag_date);
    const long year = tagcache_sort_key(idx, tag_year);
    return date > 0 ? date : year > 0 && year < 10000 ? year * 10000 : 0;
}

/* Newest first: by release date, a month alone after its days and a year
   alone after its months, undated ones last; within a day, the one added later
   first, then the larger number, then by title. */
static int compare_episodes(const void *p1, const void *p2)
{
    const int32_t a = ((const struct tagentry *)p1)->extraseek;
    const int32_t b = ((const struct tagentry *)p2)->extraseek;
    long ka = episode_date(a), kb = episode_date(b);
    if (ka != kb)
        return ka > kb ? -1 : 1;
    ka = tagcache_sort_key(a, tag_dateadded);
    kb = tagcache_sort_key(b, tag_dateadded);
    if (ka != kb)
        return ka > kb ? -1 : 1;
    ka = MAX(tagcache_sort_key(a, tag_tracknumber), 0);
    kb = MAX(tagcache_sort_key(b, tag_tracknumber), 0);
    if (ka != kb)
        return ka > kb ? -1 : 1;
    ka = tagcache_sort_key(a, tag_title);
    kb = tagcache_sort_key(b, tag_title);
    if (ka != kb)
        return ka < kb ? -1 : 1;
    return a < b ? -1 : a > b;
}

/* Podcasts by Newest Episode: by each show's newest episode date
   (sums->newest, as show_subline() shows it), undated ones last, equal dates
   by name (compare_rows()). Its sums lie past the names' room while the list
   is made (make_entries()). */
static const struct show_sums *newest_sums;

static int compare_newest(const void *p1, const void *p2)
{
    const struct tagentry *e1 = p1, *e2 = p2;
    const int32_t n1 = newest_sums[-1 - e1->album.year].newest;
    const int32_t n2 = newest_sums[-1 - e2->album.year].newest;
    if (n1 != n2)
        return n1 > n2 ? -1 : 1;
    return compare_rows(e1, e2);
}

/* True for an album's songs in a section of albums: not a show's episodes or
   a book's parts, which Podcasts and Audiobooks list their own way. */
static bool album_songs(struct tree_context *c, int level, int tag)
{
    return tag == tag_title && c->currtable == TABLE_NAVIBROWSE && level > 0
           && csi->tagorder[level - 1] == tag_album
           && !in_section(LANG_PODCASTS) && !in_section(LANG_AUDIOBOOKS);
}

/* Keeps a row's year or number as the text before its name: all its digits,
   none for no number or one over four digits. */
static int keep_lead(struct tagentry *entry, long n)
{
    char text[12];
    const int len = n > 0 && n < 10000 ? strlen(itoa_buf(text, sizeof(text), n))
                                       : 0;
    memset(entry->lead, 0, sizeof(entry->lead));
    memcpy(entry->lead, text, len);
    return len;
}

/* True if the list format's names show the song numbers themselves, as
   tagnavi.config's "fmt_best_tracks" does, so they are not cut by what sorts
   them, as "fmt_title" cuts its own. */
static bool format_shows_track(int group, int strip)
{
    if (strip > 0)
        return false;
    for (int i = 0; i < format_count; i++)
    {
        if (formats[i]->group_id != group)
            continue;
        for (int j = 0; j < formats[i]->tag_count; j++)
        {
            if (formats[i]->tags[j] == tag_tracknumber)
                return true;
        }
    }
    return false;
}

/* True if song idx, following one of *disc and *track, keeps the album in
   disc and track order, each song with its own number; updates both for the
   next. Two albums of one name in one list would go 1, 1, 2, 2. */
static bool album_goes_on(int32_t idx, long *disc, long *track)
{
    /* none, -1 in the database, sorts as the format's 0 */
    const long d = MAX(tagcache_sort_key(idx, tag_discnumber), 0);
    const long t = MAX(tagcache_sort_key(idx, tag_tracknumber), 0);
    if (d < *disc || (d == *disc && (t < *track || (t == *track && t > 0))))
        return false;
    *disc = d;
    *track = t;
    return true;
}

/* Returns the list's bars at the end of the names' room: the first is last
   there, the next before it. */
static struct song_group *song_groups(struct tree_context *c)
{
    char *names = core_get_data(c->cache.name_buffer_handle);
    return (struct song_group *)(names + c->cache.name_buffer_size);
}

/* Adds a bar before those made (*groups of them). False if it does not fit
   past the names' room used. */
static bool add_group(struct tree_context *c, long used, int *groups,
                      const struct song_group *group)
{
    if (used + (long)((*groups + 1) * sizeof(*group)) > c->cache.name_buffer_size)
        return false;
    song_groups(c)[-1 - *groups] = *group;
    (*groups)++;
    return true;
}

/* Numbers the list's songs past its top rows from the database in RAM and
   returns the digits of the largest, 0 if none has one. Also 0 for songs not
   in disc and track order (a custom tagnavi format, or two albums), for the
   row without an album, and for a single song. An album on two or more discs,
   each song on one, gets a bar over each disc's first song ("Disc 1") as
   entries_groups, past the names' room used, or none if they do not fit. */
static int number_songs(struct tree_context *c, struct tagcache_search *tcs,
                        long used)
{
    struct tagentry *entries = get_entries(c);
    const int first = c->special_entry_count;
    char album[sizeof(UNTAGGED) + 1]; /* a longer name, cut, is not UNTAGGED */
    if (current_entry_count - first < 2
        || (tagcache_retrieve(tcs, entries[first].extraseek, tag_album,
                              album, sizeof(album))
            && !strcmp(album, UNTAGGED)))
        return 0;
    long disc = 0, track = 0;
    int digits = 0, groups = 0;
    bool discs = true;
    for (int i = first; i < current_entry_count; i++)
    {
        const long last_disc = disc;
        if (!album_goes_on(entries[i].extraseek, &disc, &track))
            return 0;
        digits = MAX(digits, keep_lead(&entries[i], track));
        const struct song_group bar = {
            .row = i, .album = GROUP_NO_ALBUM, .year = 0, .disc = disc
        };
        discs = discs && disc > 0
                && (disc == last_disc || add_group(c, used, &groups, &bar));
    }
    entries_groups = discs && groups >= 2 ? groups : 0;
    return digits;
}

/* Returns the latest year of a name's compilations (album_is_compilation()),
   or of its merged ones (album_is_merged()), 0 for none. */
static int compilations_year(int32_t album, bool merged)
{
    int n = 0, year = 0;
    const int no = album_years_find(album, &n);
    for (int j = 0; no >= 0 && j < n; j++)
    {
        if (merged ? album_is_merged(no + j) : album_is_compilation(no + j))
            year = MAX(year, album_years_year(no + j));
    }
    return year;
}

/* Returns the first of a name's merged compilations, or of its compilations
   for a Compilations row by name (make_list_entries()), for its cover; -1 for
   none. */
static int first_compilation(int32_t album, bool merged, bool music)
{
    int n = 0;
    const int no = album_years_find(album, &n);
    for (int j = 0; no >= 0 && j < n; j++)
    {
        if (merged ? album_is_merged(no + j)
                   : album_is_compilation(no + j)
                     && (!music || album_has_music(no + j)))
            return no + j;
    }
    return -1;
}

/* Makes the album screen if the list is one album's songs (tagtree_album()),
   from the database in RAM as the list loads, over the rows past the top
   ones. All songs share the first's album and album artist and are in disc
   and track order, as fmt_title, though two may share a number. A show's
   episodes too: year and longest 0, albumartist -1 if the authors differ.
   Also a name's compilations, whose album artists may differ: the merged
   ones' row (ARTIST_COMPILATIONS), and a Compilations row by name alone
   without Artist under Album. Such a row is various: the merged ones' row has
   the first one's cover, a by-name row that of the name's first compilation,
   as in the list. */
static void album_view_make(struct tree_context *c)
{
    album_view.songs = 0;
    const int level = c->currextra;
    const int first = c->special_entry_count;
    const bool book = entries_parts.parts > 0;
    const bool show = entries_episodes || book;
    const bool merged = csi && level > 0 && level <= MAX_TAGS
                        && csi->result_artist[level - 1] == ARTIST_COMPILATIONS;
    const bool shared = merged || (csi && level > 0 && level <= MAX_TAGS
                                   && is_compilations(csi));
    struct tagcache_numbers numbers;
    if (c->currtable != TABLE_NAVIBROWSE || !csi || c->dirfull
        || current_offset != 0 || current_entry_count != c->filesindir
        || first >= current_entry_count
        || !(book ? book_parts(csi, c->currtable, level)
             : show ? show_episodes(csi, c->currtable, level)
                    : album_songs(c, level, csi->tagorder[level]))
        || !strcmp(current_title[level], UNTAGGED))
        return;
    const struct tagentry *entries = get_entries(c);
    const int32_t idx = entries[first].extraseek;
    if (!tagcache_get_numbers(idx, &numbers) || (numbers.kind != 0 && !show))
        return;
    const long album = tagcache_sort_key(idx, tag_album);
    long albumartist = tagcache_sort_key(idx, tag_albumartist);
    long disc = 0, track = 0, longest = 0, length = 0;
    for (int i = first; i < current_entry_count; i++)
    {
        const int32_t song = entries[i].extraseek;
        const long d = MAX(tagcache_sort_key(song, tag_discnumber), 0);
        const long t = MAX(tagcache_sort_key(song, tag_tracknumber), 0);
        if (entries[i].newtable != TABLE_PLAYTRACK
            || tagcache_sort_key(song, tag_album) != album)
            return;
        if (tagcache_sort_key(song, tag_albumartist) != albumartist)
        {
            if (!show && !shared)
                return;
            albumartist = -1;
        }
        if (show)
            continue;
        if (d < disc || (d == disc && t < track))
            return;
        disc = d;
        track = t;
        const long song_length = MAX(tagcache_sort_key(song, tag_length), 0);
        longest = MAX(longest, song_length);
        length += song_length;
    }
    /* The album whose cover and name it has: for a name's merged
       compilations their first one (album_header_cover_song()); for a row of
       a name's compilations, the first compilation. */
    const bool various = shared && !show && albumartist < 0;
    const int first_no = various
        ? first_compilation(album, merged, music_only(csi)) : -1;
    const int no = show ? -1 : first_no >= 0 ? first_no
        : album_years_number(album, tagcache_sort_key(idx, tag_albumartist));
    album_view = (struct tagtree_album){
        .songs = current_entry_count - first,
        .year = show ? 0 : albumartist >= 0 ? album_year(album, albumartist)
                                            : compilations_year(album, merged),
        /* a book's rows have values too: its parts' starts */
        .longest = book ? MAX(entries_parts.length, 1) : longest,
        .length = show ? 0 : length,
        .first = idx,
        .album = album,
        .albumartist = albumartist,
        .no = no,
        .various = various,
    };
}

static int make_all_songs(struct tree_context *c, int extra, bool init);

static bool in_section(int lang);

/* Music's lists other than Podcasts and Audiobooks hold music only when the
   track kinds are in RAM. list_hash() and count_songs() make the same test,
   so a list, its playlist file and a count always cover one set of tracks. */
static bool music_only(const struct search_instruction *si)
{
    return si && tagcache_kinds_known() && !section_is(si, LANG_PODCASTS)
           && !section_is(si, LANG_AUDIOBOOKS);
}

static struct tagcache_search_clause music_clause = {
    .tag = tag_virt_kind, .type = clause_is, .numeric = true, .numeric_data = 0,
};
/* Songs of a compilation, and those not; and those of a merged one. */
static struct tagcache_search_clause compilation_clause = {
    .tag = tag_virt_compilation, .type = clause_gteq, .numeric = true,
    .numeric_data = 1,
};
static struct tagcache_search_clause solo_clause = {
    .tag = tag_virt_compilation, .type = clause_is, .numeric = true,
    .numeric_data = 0,
};
static struct tagcache_search_clause merged_clause = {
    .tag = tag_virt_compilation, .type = clause_is, .numeric = true,
    .numeric_data = 2,
};

/* A list of names that the names' own marks filter (make_entries()): its
   search then has no condition and makes no pass over the tracks. */
static bool music_by_names;

/* True if an album of the table of years has a music song. */
static bool album_has_music(int no)
{
    static char buf[TAGCACHE_BUFSZ];
    struct tagcache_search tcs;
    const int32_t first = album_years_first_track(no);
    if (first < 0 || tagcache_track_kind(first) == 0
        || !tagcache_search(&tcs, tag_title))
        return true;
    tagcache_search_add_filter(&tcs, tag_album, album_years_album(no));
    tagcache_search_add_filter(&tcs, tag_albumartist, album_years_artist(no));
    tagcache_search_add_clause(&tcs, &music_clause);
    const bool found = tagcache_get_next(&tcs, buf, sizeof(buf));
    tagcache_search_finish(&tcs);
    return found;
}

/* Filters by the album artist of a chosen row (row_artist()), or by its
   merged compilations' songs. */
static void add_artist_filter(struct tagcache_search *tcs, int32_t artist)
{
    if (artist == ARTIST_COMPILATIONS)
        tagcache_search_add_clause(tcs, &merged_clause);
    else if (artist >= 0)
        tagcache_search_add_filter(tcs, tag_albumartist, artist);
}

/* True if the j-th album from no of a name has its own Albums row with
   Artist under Album: it has music, and a merged compilation only as the
   name's first, whose row covers all of them; in Compilations, only
   compilations. Otherwise the name's other rows include it. */
static bool album_row_own(int no, int j, bool music, bool compilations)
{
    if (music && !album_has_music(no + j))
        return false;
    if (!album_is_compilation(no + j))
        return !compilations;
    if (!album_is_merged(no + j))
        return true;
    for (int i = 0; i < j; i++)
    {
        if (album_is_merged(no + i) && (!music || album_has_music(no + i)))
            return false;
    }
    return true;
}

/* Adds a list's conditions for its levels down to last. Podcasts and
   Audiobooks name the kind, then again by file name and genre for a database
   not in RAM; with kinds in RAM only the kind is asked, saving a path copy
   and genre compare per track. */
static void add_list_clauses(struct tagcache_search *tcs, int last)
{
    const int kind = in_section(LANG_PODCASTS) ? 1
                     : in_section(LANG_AUDIOBOOKS) ? 2 : 0;
    /* Songs' rows are filtered as they come (make_entries()): a condition
       would return them in database order, not by name. */
    if (music_only(csi) && !is_songs(csi) && !music_by_names)
        tagcache_search_add_clause(tcs, &music_clause);
    /* Compilations' songs, and Artists' without them, except for the names
       their marks filter */
    if (is_compilations(csi))
        tagcache_search_add_clause(tcs, &compilation_clause);
    else if (artists_solo(csi) && !music_by_names)
        tagcache_search_add_clause(tcs, &solo_clause);
    for (int i = 0; i <= last && i < csi->tagorder_count; i++)
    {
        const struct tagcache_search_clause *first =
            csi->clause_count[i] > 0 ? csi->clause[i][0] : NULL;
        const bool by_kind = kind && first && first->tag == tag_virt_kind
            && first->type == clause_is && first->numeric
            && first->numeric_data == kind && tagcache_kinds_known();
        for (int j = 0; j < csi->clause_count[i]; j++)
        {
            if (by_kind && csi->clause[i][j]->type == clause_logical_or)
                break;
            tagcache_search_add_clause(tcs, csi->clause[i][j]);
        }
    }
}

/* Finishes Audiobooks' rows: a second pass, with the search's conditions
   again, sums what is heard of the books begun, which then go first in their
   order. buf is the search's room. */
static void books_finish(struct tree_context *c, struct shows_counting *s,
                         char *buf, size_t size)
{
    struct tagentry *entries = get_entries(c);
    struct tagcache_search tcs;
    bool begun = false;
    for (int k = 0; k < s->count && !begun; k++)
        begun = s->end[-1 - k].started_idx >= 0;
    if (!begun || !tagcache_search(&tcs, tag_album))
        return;
    /* the names are not kept: bits past their span would only repeat some */
    tagcache_search_set_uniqbits(&tcs, uniqbuf.bits, UNIQBUF_SIZE, 0);
    add_list_clauses(&tcs, 0);
    s->last = 0;
    tagcache_search_set_match(&tcs, books_before_match, s);
    while (tagcache_get_next(&tcs, buf, size))
        ;
    tagcache_search_finish(&tcs);

    int front = c->special_entry_count;
    for (int i = front; i < current_entry_count; i++)
    {
        const int k = entries[i].album.year;
        if (k < 0 || k >= s->count || s->end[-1 - k].started_idx < 0)
            continue;
        const struct tagentry row = entries[i];
        memmove(&entries[front + 1], &entries[front],
                (i - front) * sizeof(*entries));
        entries[front++] = row;
    }
    if (front > c->special_entry_count)
        entries_initials = INITIALS_NONE; /* not by name from the top */
}

/* Finishes a book's parts list: sums what is heard and sets the top row,
   Resume for a book begun and Listen Again for one heard to the end. A book in
   one file has its own row for that. */
static void parts_finish(struct tree_context *c)
{
    struct tagentry *entries = get_entries(c);
    const int first = c->special_entry_count;
    const int n = current_entry_count - first;
    if (c->dirfull || n <= 0 || current_entry_count >= c->cache.max_entries)
        return;
    const long album = tagcache_sort_key(entries[first].extraseek, tag_album);
    const int32_t playing = playing_entry(NULL);
    struct book_parts book = { .parts = n, .current = -1 };
    int unplayed = 0;
    for (int i = first; i < current_entry_count; i++)
    {
        const int32_t idx = entries[i].extraseek;
        if (entries[i].newtable != TABLE_PLAYTRACK
            || tagcache_sort_key(idx, tag_album) != album)
            return;
        const int state = idx == playing ? EPISODE_STARTED
                                         : tagcache_episode_state(idx);
        book.length += MAX(tagcache_sort_key(idx, tag_length), 0);
        if (state == EPISODE_STARTED && book.current < 0)
            book.current = i - first;
        unplayed += state == EPISODE_NEW;
    }
    book.finished = book.current < 0 && !unplayed;
    entries_parts = book;
    const unsigned char *name = book.current >= 0 ? ID2P(LANG_BOOKMARK_CONTEXT_RESUME)
                                : book.finished ? ID2P(LANG_LISTEN_AGAIN) : NULL;
    /* a book in one file: its own row says it (tagtree_get_entry_name()) */
    if (n == 1 || !name)
        return;
    memmove(&entries[first + 1], &entries[first], n * sizeof(*entries));
    entries[first] = (struct tagentry){
        .name = (char *)name, .newtable = TABLE_NAVIBROWSE, .extraseek = -2,
        .customaction = ONPLAY_CUSTOMACTION_BOOK_RESUME,
        .album = { .year = 0, .no = -1 }
    };
    current_entry_count++;
    c->special_entry_count++;
}

/* Adds the rows chosen on the way to level as the search's filters: by their
   tags' seeks, numeric tags as conditions. */
static void add_level_filters(struct tagcache_search *tcs, int level)
{
    static struct tagcache_search_clause numbers[MAX_TAGS];
    for (int i = 0; i < level; i++)
    {
        if (TAGCACHE_IS_NUMERIC(csi->tagorder[i]))
        {
            struct tagcache_search_clause *cc = &numbers[i];
            memset(cc, 0, sizeof(*cc));
            cc->tag = csi->tagorder[i];
            cc->type = clause_is;
            cc->numeric = true;
            cc->numeric_data = csi->result_seek[i];
            tagcache_search_add_clause(tcs, cc);
        }
        else
            tagcache_search_add_filter(tcs, csi->tagorder[i], csi->result_seek[i]);
        /* an album of a name several album artists share: its own artist */
        add_artist_filter(tcs, csi->result_artist[i]);
    }
}

/* Lists a list's names once as its search walks the songs: by bits of the
   tag file in uniqbuf, or, for a file past UNIQBITS_SPAN or a numeric tag, by
   marks on each name's first song from first to end, made by passes over the
   songs (tagcache_search_pass()). */
struct list_once {
    bool passes;
    bool failed;   /* the marks could not be made: the list ends */
    int tag;
    int level;
    long marks;    /* bytes of the room the marks use */
    int32_t first;
    int32_t end;
};

/* Marks the songs from first on for the list at level. False if a window's
   search cannot be made. With the list's own search open, no commit comes
   between the walks. */
static bool list_once_mark(struct list_once *o, int32_t first)
{
    const long bits = sizeof(uniqbuf.passes.room) - o->marks;
    struct tagcache_search *const tcs = &uniqbuf.passes.tcs;
    struct tagcache_pass p = {
        .first = first, .then = INT32_MAX, .more = true,
        .next = TAGCACHE_IS_NUMERIC(o->tag) ? INT32_MIN : 0
    };
    memset(uniqbuf.passes.room, 0, o->marks);
    o->first = first;
    o->end = first + o->marks * 8;
    while (p.more)
    {
        if (!tagcache_search(tcs, o->tag))
            return false;
        add_level_filters(tcs, o->level);
        add_list_clauses(tcs, o->level);
        tagcache_search_pass(tcs, uniqbuf.passes.room + o->marks, bits, p.next,
                             uniqbuf.passes.room, o->marks, NULL,
                             uniqbuf.passes.buf, sizeof(uniqbuf.passes.buf),
                             &p);
        tagcache_search_finish(tcs);
    }
    return true;
}

/* Adds the filters and clauses of the list tcs searches at level, to list its
   names once. False if the marks cannot be made. */
static bool list_once_begin(struct list_once *o, struct tagcache_search *tcs,
                            int tag, int level)
{
    const int32_t span = tagcache_search_span(tcs);
    *o = (struct list_once){ .tag = tag, .level = level };
    if (span == 0)
        return true;
    if (span > 0 && span <= UNIQBITS_SPAN)
    {
        tagcache_search_set_uniqbits(tcs, uniqbuf.bits, UNIQBUF_SIZE, 0);
        return true;
    }
    /* the library's songs, all at once if they fit in half */
    const long half = ALIGN_DOWN(sizeof(uniqbuf.passes.room) / 2, 4);
    o->passes = true;
    o->marks = MAX(MIN(ALIGN_UP(tagcache_entry_count() / 8 + 1, 4), half), 4);
    return list_once_mark(o, 0);
}

/* True if the song at tcs is its name's first in the list; the marks are made
   again from it once past them. */
static bool list_once_first(struct list_once *o,
                            const struct tagcache_search *tcs)
{
    const int32_t song = tagcache_search_song(tcs);
    if (song >= o->end && !list_once_mark(o, song))
    {
        o->failed = true;
        return false;
    }
    const int32_t k = song - o->first;
    return k >= 0 && k < o->end - o->first
           && (uniqbuf.passes.room[k >> 3] >> (k & 7)) & 1;
}

/* Makes Music > Recently Added as Albums' rows from the table, without a
   search; a name's albums are one row without Artist under Album, and one-line
   rows show the year before the name. */
static int make_recent(struct tree_context *c)
{
    const bool numbers = album_numbers_fit();
    const bool two_lines = numbers && (global_settings.album_artists
                                       || list_covers_on());
    const bool split = two_lines && global_settings.album_artists;
    long used = 0;
    int n = 0;
    tree_lock_cache(c);
    struct tagentry *entries = get_entries(c);
    char *names = core_get_data(c->cache.name_buffer_handle);
    for (int i = 0; i < album_years_recent_count() && n < c->cache.max_entries;
         i++)
    {
        const int no = album_years_recent(i);
        const int32_t seek = album_years_album(no);
        /* A name's albums share one row, skipped once a newer one made it;
           when split, only merged compilations share one (album_row_own()). */
        const bool shared = split && album_is_merged(no);
        int k = split && !shared ? n : 0;
        while (k < n && (entries[k].extraseek != seek
                         || (shared && !album_is_merged(entries[k].album.no))))
            k++;
        char *name = names + used;
        const long room = c->cache.name_buffer_size - used;
        if (no < 0 || k < n || room < TAG_MAXLEN
            || !tagcache_tag_string(tag_album, seek, name, room))
            continue;
        used += strlen(name) + 1;
        entries[n] = (struct tagentry){
            .name = name, .newtable = TABLE_NAVIBROWSE, .extraseek = seek,
            .customaction = ONPLAY_NO_CUSTOMACTION,
            .album = { .year = split ? album_years_year(no)
                                     : album_name_year(seek),
                       .no = numbers ? no : -1 }
        };
        if (!two_lines)
            keep_lead(&entries[n], entries[n].album.year);
        n++;
    }
    tree_unlock_cache(c);

    current_offset = 0;
    current_entry_count = n;
    c->special_entry_count = 0;
    c->dirfull = false;
    entries_years = !two_lines;
    entries_two_lines = two_lines;
    entries_split = split;
    entries_untagged = -1;
    entries_initials_tag = tag_album;
    entries_of_stats = false;
    entries_whole = true;
    return n;
}

static int NO_INLINE make_list_entries(struct tree_context *c, int offset,
                                       bool init, int special_before);

/* Makes the list's rows. All Songs and Recently Added are made separately, so
   the 2.3 KB frame of the others' search is not held beneath theirs: nested
   in the lists over a menu, it would overflow main's stack. */
static int make_entries(struct tree_context *c, int offset, bool init)
{
    logf( "%s", __func__);
    /* a later chunk of a list: the top rows, which are not songs, as its
       first chunk found them */
    const int special_before = c->special_entry_count;
    c->special_entry_count = 0;
    entries_whole = false;
    entries_years = false;
    entries_two_lines = false;
    entries_split = false;
    entries_tracks = 0;
    entries_groups = 0;
    entries_sections = false;
    entries_initials = INITIALS_NONE;
    entries_songs_by = -1;
    entries_shows = 0;
    entries_sort = LIST_SORT_NONE;
    entries_episodes = false;
    entries_artists = 0;
    entries_artists_solo = false;
    entries_books = false;
    entries_parts.parts = 0;
    album_view.songs = 0;

    /* Show search progress straight away if the disk needs to spin up,
       otherwise show it after the normal 1/2 second delay */
    show_search_progress(
#ifdef HAVE_DISK_STORAGE
#ifdef HAVE_TC_RAMCACHE
        tagcache_is_in_ram() ? true :
#endif
        storage_disk_is_active()
#else
        true
#endif
        , 0, 0, 0);

    if (c->currtable == TABLE_ALLSUBENTRIES)
        return make_all_songs(c, c->currextra - 2, init);
    if (c->currtable == TABLE_NAVIBROWSE && c->currextra == 0 && is_recent(csi))
        return make_recent(c);
    return make_list_entries(c, offset, init, special_before);
}

static int NO_INLINE make_list_entries(struct tree_context *c, int offset,
                                       bool init, int special_before)
{
    char tcs_buf[TAGCACHE_BUFSZ];
    const long tcs_bufsz = sizeof(tcs_buf);
    struct tagcache_search tcs;
    struct display_format *fmt;
    int i;
    int namebufused = 0;
    int total_count = 0;
    int level = c->currextra;
    int tag;
    bool sort = false;
    bool sort_inverse;
    bool is_basename = false;
    int sort_limit;
    int strip;

    if (c->currtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS)
    {
        tag = tag_title;
        level--;
    }
    else
        tag = csi->tagorder[level];

    if (tag == menu_reload)
        return RELOAD_TAGTREE;

    if (tag == tag_virt_basename) /* basename shortcut */
    {
        is_basename = true;
        tag = tag_filename;
    }

    if (!tagcache_search(&tcs, tag))
        return -1;

    /* Music > Albums with all albums in RAM with years: in its Sort By order,
       and by year if so */
    bool albums = offset == 0 && level == 0 && tag == tag_album
        && c->currtable == TABLE_NAVIBROWSE && is_albums(csi)
        && album_years_ready() && tcs.ramsearch
        && tcs.entry_count + 1 < c->cache.max_entries / 2;
    /* an artist's albums: their years from the songs found, which are
       counted */
    const bool persons = offset == 0 && persons_albums(c, level, tag);
    const bool years = persons && album_years_ready();
    int persons_songs = 0;
    /* an album's songs: their numbers */
    const bool numbered = offset == 0 && album_songs(c, level, tag);
    entries_years = false;
    /* a list's first chunk, or all of it: its <Untagged> row not found yet */
    if (offset == 0)
        entries_untagged = -1;
    if (persons)
    {
        album_years_rows_begin();
        tagcache_search_set_match(&tcs, persons_match, &persons_songs);
    }
    /* the hook counts Podcasts' shows; a show's episodes go by date. Whole
       lists from RAM only */
    const bool books = in_section(LANG_AUDIOBOOKS);
    const bool shows = offset == 0 && level == 0 && tag == tag_album
        && c->currtable == TABLE_NAVIBROWSE
        && (books || in_section(LANG_PODCASTS)) && tcs.ramsearch;
    const bool episodes = offset == 0 && tag == tag_title && tcs.ramsearch
        && show_episodes(csi, c->currtable, level);
    const bool parts = offset == 0 && tag == tag_title && tcs.ramsearch
        && book_parts(csi, c->currtable, level);
    struct shows_counting counting = {
        .room = c->cache.name_buffer_size, .used = &namebufused,
        .books = books, .playing = shows ? playing_entry(NULL) : -1
    };
    if (shows)
        tagcache_search_set_match(&tcs, shows_match, &counting);

    /* Songs' rows are the songs: music only, as they come by name */
    const bool songs_music = level == 0 && tag == tag_title
        && c->currtable == TABLE_NAVIBROWSE && is_songs(csi) && music_only(csi);
    /* Artists, Albums, Genres, Composers: names as they come, sorted, those
       without a music song skipped by their marks. While Music shows
       Compilations, Artists' skip compilations; Compilations' use a search. */
    const bool solo = artists_solo(csi);
    const bool names_music = level == 0 && c->currtable == TABLE_NAVIBROWSE
        && csi->clause_count[0] == 0 && music_only(csi) && !is_compilations(csi)
        && tagcache_names_marked(tag, solo);
    if (level || is_basename|| csi->clause_count[0] || TAGCACHE_IS_NUMERIC(tag)
        || (music_only(csi) && !songs_music && !names_music))
        sort = true;

    add_level_filters(&tcs, level);

    /* because tagcache saves the clauses, we need to lock the buffer
     * for the entire duration of the search */
    core_pin(tagtree_handle);
    music_by_names = names_music;
    add_list_clauses(&tcs, level);
    music_by_names = false;
    struct list_once once;
    if (!list_once_begin(&once, &tcs, tag, level))
    {
        tagcache_search_finish(&tcs);
        core_unpin(tagtree_handle);
        return -1;
    }

    current_offset = offset;
    current_entry_count = 0;
    c->dirfull = false;

    const int group = format_group(c, level);
    fmt = NULL;
    for (i = 0; i < format_count; i++)
    {
        if (formats[i]->group_id == group)
            fmt = formats[i];
    }
    const struct display_format *plain = is_basename ? NULL
                                                     : plain_format(group, tag);
    entries_of_stats = list_of_stats(group, tag, level);
    /* the album only for sorting by it */
    const bool with_album = c->currtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS;

    if (fmt)
    {
        sort_inverse = fmt->sort_inverse;
        sort_limit = fmt->limit;
        strip = fmt->strip;
        sort = true;
        /* tagnavi format names, which take the names' room and are
           stripped: unchanged, without Sort By */
        albums = false;
    }
    else
    {
        sort_inverse = false;
        sort_limit = 0;
        strip = 0;
    }

    /* lock buflib out due to possible yields */
    tree_lock_cache(c);
    struct tagentry *dptr = core_get_data(c->cache.entries_handle);
    counting.end = (struct show_sums *)song_groups(c);

    /* No <All tracks>, <By album> or <Random> rows: as on a stock iPod, the
       Music menu has Songs instead. Albums' order is chosen by Sort By in the
       held-Select menu, not by a row. */
    if (albums)
        entries_sort = LIST_SORT_ALBUMS;
    /* Songs' too: rows of titles alone, not in a format's order, which has no
       other list (below) */
    const bool songs = offset == 0 && level == 0 && tag == tag_title
        && c->currtable == TABLE_NAVIBROWSE && is_songs(csi) && plain
        && !sort_inverse && !sort_limit && tcs.ramsearch && songs_sortable();
    /* Podcasts' shows too, ordered by their newest episodes from their sums,
       when all are counted (shows_sorted, below) */
    const bool shows_sort = shows && !books;
    /* past the songs of earlier chunks, after the top rows */
    const int skip = offset > 0 ? offset - special_before : 0;

    /* Composers lists composers only, without a row for songs that have
       none, which are most of a library */
    const bool composers = level == 0 && tag == tag_composer
                           && c->currtable == TABLE_NAVIBROWSE;
    /* a row's name is a format's, which it sorts by */
    bool formatted = false;

    while (tagcache_get_next(&tcs, tcs_buf, tcs_bufsz))
    {
        if (once.passes && !list_once_first(&once, &tcs))
        {
            if (once.failed)
                break;
            continue;
        }
        if ((composers && !strcmp(tcs.result, UNTAGGED))
            || (songs_music && tagcache_track_kind(tcs.idx_id) != 0)
            || (names_music && !tagcache_name_has_music(tag, tcs.result_seek,
                                                        solo)))
            continue;
        if (total_count++ < skip)
            continue;

        dptr->newtable = TABLE_NAVIBROWSE;
        if (tag == tag_title || tag == tag_filename)
        {
            dptr->newtable = TABLE_PLAYTRACK;
            dptr->extraseek = tcs.idx_id;
        }
        else
            dptr->extraseek = tcs.result_seek;
        dptr->customaction = ONPLAY_NO_CUSTOMACTION;

        fmt = NULL;
        /* check the format, except for a name that shows as it is */
        const bool as_is = plain && shows_plain(plain, tcs.result);
        for (i = 0; i < format_count && !as_is; i++)
        {
            if (formats[i]->group_id != group)
                continue;

            if (tagcache_check_clauses(&tcs, formats[i]->clause,
                                       formats[i]->clause_count))
            {
                fmt = formats[i];
                formatted = true;
                break;
            }
        }

        if (strcmp(tcs.result, UNTAGGED) == 0)
        {
            if (dptr->newtable != TABLE_PLAYTRACK)
                entries_untagged = tcs.result_seek;
            /* a song without a title shows its file name in the title's
               place; in an album, its track's */
            if (tag == tag_title
                && song_file_name(&tcs, tcs.idx_id, tcs_buf, tcs_bufsz))
            {
                tcs.result = tcs_buf;
                tcs.ramresult = false;
            }
            else
            {
                tcs.result = (char *)untagged_name(tag);
                tcs.ramresult = true;
            }
            tcs.result_len = strlen(tcs.result) + 1;
        }

        if (!tcs.ramresult || fmt)
        {

            dptr->name = core_get_data(c->cache.name_buffer_handle)+namebufused;

            if (fmt)
            {
                int ret = format_str(&tcs, fmt, dptr->name,
                                     c->cache.name_buffer_size - namebufused);
                bool error_on_str_format = ret < 0;
                if (!error_on_str_format)
                {
                    namebufused += strlen(dptr->name)+1; /* include NULL */
                    dptr->album_name = core_get_data(c->cache.name_buffer_handle)+namebufused;
                    if (with_album && (c->cache.name_buffer_size - namebufused) > 0 &&
                            tagcache_retrieve(&tcs, tcs.idx_id, tag_album, dptr->album_name,
                                      c->cache.name_buffer_size - namebufused))
                        namebufused += strlen(dptr->album_name)+1;
                    else
                        dptr->album_name = NULL;
                }
                else
                {
                    if (ret == -4)          /* buffer full */
                    {
                        logf("chunk mode #2: %d", current_entry_count);
                        c->dirfull = true;
                        sort = false;
                        break;
                    }

                    logf("format_str() failed");
                    tagcache_search_finish(&tcs);
                    tree_unlock_cache(c);
                    core_unpin(tagtree_handle);
                    return 0;
                }
            }
            else
            {
                tcs_get_basename(&tcs, is_basename);
                namebufused += tcs.result_len;
                bool buffer_full = (namebufused >= c->cache.name_buffer_size);
                if (!buffer_full)
                {
                    dptr->album_name = core_get_data(c->cache.name_buffer_handle)+namebufused;
                    if (with_album && tagcache_retrieve(&tcs, tcs.idx_id, tag_album, dptr->album_name,
                                      c->cache.name_buffer_size - namebufused))
                        namebufused += strlen(dptr->album_name)+1;
                    else
                        dptr->album_name = NULL;
                    strcpy(dptr->name, tcs.result);
                }
                else
                {
                    logf("chunk mode #2a: %d", current_entry_count);
                    c->dirfull = true;
                    sort = false;
                    break ;
                }
            }
        }
        else
        {
            tcs_get_basename(&tcs, is_basename);
            dptr->name = tcs.result;
            dptr->album_name = NULL;
        }
        dptr++;
        current_entry_count++;

        if (current_entry_count >= c->cache.max_entries)
        {
            logf("chunk mode #3: %d", current_entry_count);
            c->dirfull = true;
            sort = false;
            break ;
        }

        if (init)
        {
            if (!tagtree_search_progress(total_count))
            {   /* user aborted */
                tagcache_search_finish(&tcs);
                tree_unlock_cache(c);
                core_unpin(tagtree_handle);
                return current_entry_count;
            }
        }
    }

    /* Songs by its Sort By; by name whatever the order chosen when in chunks
       or without room for the sort, which the lists' size decides (list_hash()
       includes it) */
    int songs_by = SONGS_BY_NAME;
    bool songs_whole = false; /* sorted by its Sort By */
    if (songs)
    {
        struct song_key *keys = c->dirfull ? NULL
            : songs_sort_room(c, current_entry_count - c->special_entry_count,
                              namebufused);
        songs_whole = keys != NULL;
        if (songs_whole)
        {
            entries_sort = LIST_SORT_SONGS;
            /* all found: a press or held event that stops the search
               returns before this */
            if (songs_orders_with_list)
            {
                songs_orders_put(c, keys);
                songs_orders_with_list = false;
                /* the sorts gave each row an album or a year, while the
                   search leaves a song none, as a list made separately has */
                struct tagentry *e = get_entries(c);
                for (int k = c->special_entry_count; k < current_entry_count; k++)
                    e[k].album_name = NULL;
            }
            if (!songs_for_orders
                && (songs_by = songs_order()) != SONGS_BY_NAME)
            {
                struct song_place *rows = songs_order_read(c, songs_by, keys);
                if (!rows)
                    rows = songs_order_sort(c, songs_by, keys, NULL);
                songs_order_apply(get_entries(c) + c->special_entry_count,
                                  current_entry_count - c->special_entry_count,
                                  rows, songs_by);
                sort = false;
            }
        }
        /* not sorted again below by a format's names: the file's places
           are of the list as an order has it */
        if (songs_for_orders)
        {
            songs_orders_keys = keys;
            sort = false;
        }
    }

    /* Each album's year, now that all its songs are found; songs without an
       album have none and go last. With covers in two lines, each row's album
       is the first of its name among the songs, whose cover it shows. */
    if (years && !c->dirfull)
    {
        struct tagentry *entries = get_entries(c);
        entries_two_lines = list_covers_on() && album_numbers_fit();
        for (i = c->special_entry_count; i < current_entry_count; i++)
        {
            const int32_t seek = entries[i].extraseek;
            const bool unknown = seek == entries_untagged;
            entries[i].album.year = unknown ? YEAR_LAST : album_years_row(seek);
            entries[i].album.no = unknown || !entries_two_lines ? -1
                                  : album_years_row_album(seek);
        }
        entries_years = true;
    }
    /* With years and two or more albums, their Sort By. By name, the other
       order, they go by their places in the album tag file, which Updating
       Library sorted, as Albums by name; the years stay for the second lines,
       not before names in one line, nor for Quick Scroll. */
    const bool persons_sort = persons && entries_years
        && current_entry_count - c->special_entry_count >= 2;
    if (persons_sort)
        entries_sort = LIST_SORT_PERSONS;
    if (persons_sort && persons_by_name())
        entries_years = false;
    /* Shows in two lines if all were counted and the sums still fit: the sums'
       number in album.year, the cover's album in album.no */
    if (shows && !c->dirfull && !counting.full && counting.count <= ROW_YEAR_MAX
        && current_entry_count > c->special_entry_count
        && namebufused + (long)(counting.count * sizeof(struct show_sums))
           <= c->cache.name_buffer_size)
    {
        struct tagentry *entries = get_entries(c);
        const bool numbers = album_years_ready() && album_numbers_fit();
        /* a row's sums by its album, trying those after the last row's
           first: both are in the search's order */
        int k = -1, n;
        for (i = c->special_entry_count; i < current_entry_count; i++)
        {
            const int32_t seek = entries[i].extraseek;
            if (++k >= counting.count || counting.end[-1 - k].album != seek)
            {
                for (k = 0; k < counting.count
                            && counting.end[-1 - k].album != seek; k++)
                    ;
            }
            if (k == counting.count)
                break;
            int no = -1;
            if (numbers && seek != entries_untagged)
            {
                no = album_years_number(seek, counting.end[-1 - k].albumartist);
                if (no < 0)
                    no = album_years_find(seek, &n);
            }
            entries[i].album.year = k;
            entries[i].album.no = no;
        }
        if (i == current_entry_count)
        {
            entries_two_lines = true;
            entries_shows = counting.count;
            entries_books = books;
        }
    }
    /* Podcasts' Sort By needs every show's sums, which its other order is
       made of; without them, shows are in one line by name, with no sort */
    const bool shows_sorted = shows_sort && entries_shows > 0;
    if (shows_sorted)
        entries_sort = LIST_SORT_SHOWS;
    /* Albums in two lines, as Artist under Album or Covers in Lists sets:
       each row's album is the first of its name, with the name's year. With
       Artist under Album, a name shared by several album artists gets a row
       per album at its own year, in their order, as Cover Flow splits them,
       except the name's merged compilations, one row (album_row_own()).
       Compilations' rows are those of compilations, by name. Made from the
       last row back, with room for the years' sort after them; without that
       room none is split. */
    if (albums && !c->dirfull && album_numbers_fit()
        && (global_settings.album_artists || list_covers_on()))
    {
        struct tagentry *entries = get_entries(c);
        const int first = c->special_entry_count;
        const bool music = music_only(csi);
        const bool compilations = is_compilations(csi);
        bool split = global_settings.album_artists;
        int more = 0;
        for (i = first; i < current_entry_count && split; i++)
        {
            int n = 0, shown = 0;
            const int no = entries[i].extraseek != entries_untagged
                           ? album_years_find(entries[i].extraseek, &n) : -1;
            for (int k = 0; k < n; k++)
                shown += album_row_own(no, k, music, compilations);
            more += MAX(shown - 1, 0);
        }
        if (current_entry_count + more + 1 >= c->cache.max_entries / 2)
        {
            split = false;
            more = 0;
        }
        int to = current_entry_count + more;
        for (i = current_entry_count - 1; i >= first; i--)
        {
            const struct tagentry row = entries[i];
            const bool unknown = row.extraseek == entries_untagged;
            int n = 0;
            const int no = unknown ? -1 : album_years_find(row.extraseek, &n);
            /* the name's albums that have music: a show of the name is not
               a row here */
            int rows = 0, k = n;
            for (int j = 0; j < n; j++)
                rows += album_row_own(no, j, music, compilations);
            const bool each = split && rows > 0;
            if (!each)
                rows = 1;
            while (rows-- > 0)
            {
                struct tagentry *e = &entries[--to];
                *e = row;
                if (each)
                {
                    do
                        k--;
                    while (k > 0 && !album_row_own(no, k, music, compilations));
                }
                else
                {
                    /* the first with music, for the row's cover; in
                       Compilations, a compilation's */
                    for (k = 0; k < n - 1
                         && ((music && !album_has_music(no + k))
                             || (compilations && !album_is_compilation(no + k)));
                         k++)
                        ;
                }
                e->album.no = no < 0 ? -1 : no + k;
                e->album.year = unknown ? YEAR_LAST
                    : each && n > 1 ? album_years_year(no + k)
                    : album_name_year(row.extraseek);
            }
        }
        current_entry_count += more;
        total_count += more;
        entries_two_lines = true;
        entries_split = split;
    }
    /* Albums by date, each name's, or each album's own when split; those of a
       date by name, as the database has them. Sorted through the room after
       them without comparing names, which qsort takes seconds for. In one line
       album.no serves only the sort; keep_lead()'s year text then replaces
       it. */
    bool albums_by_artist = false;
    if (albums && albums_setting() == ALBUMS_BY_YEAR && !c->dirfull)
    {
        struct tagentry *entries = get_entries(c);
        const int n = current_entry_count - c->special_entry_count;
        for (i = c->special_entry_count; i < current_entry_count && !entries_two_lines;
             i++)
        {
            const bool unknown = entries[i].extraseek == entries_untagged;
            int of_name;
            const int no = unknown ? -1 : album_years_find(entries[i].extraseek,
                                                           &of_name);
            entries[i].album.year = unknown ? YEAR_LAST
                                            : album_years_name_year_of(no);
            entries[i].album.no = album_numbers_fit() ? no : -1;
        }
        sort_albums(&entries[c->special_entry_count], n,
                    &entries[current_entry_count], year_key);
        entries_years = true;
    }
    /* By album artist, in the order Updating Library made with the table, so
       also without comparing names: in one line, each row's album is the first
       of its name, as by year. A table without that order leaves them by
       name. */
    else if (albums && albums_setting() == ALBUMS_BY_ARTIST && !c->dirfull
             && album_numbers_fit() && album_years_artist_places())
    {
        struct tagentry *entries = get_entries(c);
        const int n = current_entry_count - c->special_entry_count;
        for (i = c->special_entry_count; i < current_entry_count && !entries_two_lines;
             i++)
        {
            const bool unknown = entries[i].extraseek == entries_untagged;
            int of_name;
            entries[i].album.year = unknown ? YEAR_LAST : 0;
            entries[i].album.no = unknown ? -1
                                  : album_years_find(entries[i].extraseek, &of_name);
        }
        sort_albums(&entries[c->special_entry_count], n,
                    &entries[current_entry_count], artist_key);
        albums_by_artist = true;
        sort = false; /* not sorted again by place below */
    }

    /* a show's episodes by date, not by their format's names */
    const bool by_date = episodes && !c->dirfull && !sort_inverse && !sort_limit;
    if (by_date)
    {
        struct tagentry *entries = get_entries(c);
        qsort(&entries[c->special_entry_count],
              current_entry_count - c->special_entry_count,
              sizeof(struct tagentry), compare_episodes);
        entries_two_lines = true;
        entries_episodes = true;
    }

    /* Podcasts by Newest Episode, from the shows' sums in RAM */
    const bool shows_newest = shows_sorted && shows_by_newest();
    /* By place, as the database has them; a format's names by what they show,
       files by their names, songs without places by Music's rules. */
    sort_by_place = !formatted && !is_basename && TAGCACHE_IS_SORTED(tag)
                    && (tag != tag_title || song_places_known());
    /* Comparing places, which are numbers, sorts any length, such as a
       genre's thousands of artists, found in their songs' order. Comparing
       names is slow, so only up to TAGTREE_SORT_MAX; a longer list stays in
       the order found. */
    const bool by_names = !sort_by_place
        || c->currtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS;
    const bool sorted = (sort || shows_newest) && !by_date
        && (!by_names || current_entry_count <= TAGTREE_SORT_MAX);
    if (sorted)
    {
        sort_places_inverse = sort_inverse;
        sort_places_tag = tag;
        if (!formatted && !is_basename && TAGCACHE_IS_SORTED(tag))
            qsort_fn = sort_inverse ? sortkey_compare_n_inv : sortkey_compare_n;
        else if (global_settings.interpret_numbers)
            qsort_fn = sort_inverse ? strnatcasecmp_n_inv : strnatcasecmp_n;
        else
            qsort_fn = sort_inverse ? strncasecmp_inv : strncasecmp;

        struct tagentry *entries = get_entries(c);
        newest_sums = counting.end;
        int (*cmp)(const void *, const void *) =
              entries_years ? compare_years :
              shows_newest ? compare_newest :
              c->currtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS ? compare_with_albums : compare;
        const int first = c->special_entry_count;
        bool keyed = cmp == compare && sort_by_place
                     && sort_places_tag == tag_title;
        for (i = first; i < current_entry_count && keyed; i++)
            keyed = entries[i].customaction == ONPLAY_NO_CUSTOMACTION;
        if (keyed)
        {
            for (i = first; i < current_entry_count; i++)
                entries[i].customaction =
                    tagcache_sort_key(entries[i].extraseek, tag_title);
            cmp = compare_title_keys;
        }
        qsort(&entries[first], current_entry_count - first,
              sizeof(struct tagentry), cmp);
        for (i = first; i < current_entry_count && keyed; i++)
            entries[i].customaction = ONPLAY_NO_CUSTOMACTION;
    }

    /* Quick Scroll's letters, for rows of names in their order: sorted here by
       place or name, or as the database has them, which a list of the tag alone
       at the top is in, chunks included */
    entries_initials_tag = tag;
    if (!formatted && !is_basename && !sort_inverse && !entries_of_stats
        && !with_album && !by_date && TAGCACHE_IS_SORTED(tag))
    {
        if (sort && sorted)
            entries_initials = sort_by_place ? INITIALS_BY_PLACE : INITIALS_BY_NAME;
        else if (level == 0 && !csi->clause_count[0])
            entries_initials = tag != tag_title || song_places_known() ?
                               INITIALS_BY_PLACE : INITIALS_BY_NAME;
    }
    /* Albums by Artist: Quick Scroll by album artist */
    if (albums_by_artist)
    {
        entries_initials = INITIALS_BY_ARTIST;
        entries_initials_tag = tag_albumartist;
    }
    /* Podcasts by Newest Episode: none, as the names are not in order */
    if (shows_newest)
        entries_initials = INITIALS_NONE;
    /* by year, the album's year goes before the title, as Albums by year;
       by artist or album, Quick Scroll by that name */
    if (songs_by != SONGS_BY_NAME)
    {
        entries_years = songs_by == SONGS_BY_YEAR;
        entries_initials = entries_years ? INITIALS_NONE : INITIALS_BY_PLACE;
        entries_initials_tag = songs_by == SONGS_BY_ARTIST ?
                               tag_virt_canonicalartist : tag_album;
    }
    /* With Covers in Lists every order has the cover and a second line, and
       without it none does, so rows have one height in all orders. Not in a
       chunked list, which has no Sort By. */
    if (songs_whole && !songs_for_orders && list_covers_on())
    {
        entries_two_lines = true;
        entries_songs_by = songs_by;
    }

    /* each song's number and its disc's bar, now that all are found and in
       order, unless their names show the number */
    if (numbered && !c->dirfull && !format_shows_track(group, strip))
        entries_tracks = number_songs(c, &tcs, namebufused);

    /* The row of songs without the tag ("Unknown Artist") goes last, after
       the names and the albums without a year. It is found by its seek
       wherever the order or a sort put it. Not among songs, nor in a chunked
       list, whose rows are database places. */
    if (entries_untagged >= 0 && offset == 0 && !c->dirfull)
    {
        struct tagentry *entries = get_entries(c);
        for (i = c->special_entry_count; i < current_entry_count - 1; i++)
        {
            if (entries[i].extraseek == entries_untagged)
            {
                const struct tagentry row = entries[i];
                memmove(&entries[i], &entries[i + 1],
                        (current_entry_count - 1 - i) * sizeof(*entries));
                entries[current_entry_count - 1] = row;
                break;
            }
        }
    }

    /* the years sorted by, kept as text before the album names; in two
       lines, below them */
    if (entries_years && !entries_two_lines)
    {
        struct tagentry *entries = get_entries(c);
        for (i = c->special_entry_count; i < current_entry_count; i++)
            keep_lead(&entries[i], entries[i].album.year);
    }

    /* All Songs atop an artist's two or more albums, as on a stock iPod: one
       row of the artist's songs below any rows already at the top. Not when
       they exceed what its list gathers in half the lists' room with a row to
       spare at its top, nor over albums with no list below them. */
    if (persons && !c->dirfull
        && current_entry_count - c->special_entry_count >= 2
        && persons_songs < c->cache.max_entries / 2
        && level + 1 < csi->tagorder_count)
    {
        struct tagentry *entries = get_entries(c);
        const int top = c->special_entry_count;
        memmove(&entries[top + 1], &entries[top],
                (current_entry_count - top) * sizeof(*entries));
        entries[top] = (struct tagentry){
            .name = ID2P(LANG_ALL_SONGS), .newtable = TABLE_ALLSUBENTRIES,
            .extraseek = -3, /* not <Random>'s */
            .customaction = ONPLAY_NO_CUSTOMACTION,
            .album = { .year = YEAR_LAST, .no = -1 }
        };
        c->special_entry_count++;
        current_entry_count++;
    }
    /* Artists' rows with covers, as Artist Covers sets, from the table
       Updating Library made: each row's cover album, the note for Unknown
       Artist, and their albums and songs below the name
       (tagtree_entry_subline()). Not in a chunked list. */
    if (offset == 0 && !c->dirfull && artists_list(csi, c->currtable, level)
        && artists_covered(tag))
    {
        struct tagentry *entries = get_entries(c);
        const bool solo_rows = artists_solo(csi);
        for (i = c->special_entry_count; i < current_entry_count; i++)
        {
            struct artist_row row;
            const int32_t seek = entries[i].extraseek;
            entries[i].album.year = 0;
            entries[i].album.no = seek != entries_untagged
                                  && artist_rows_get(tag, solo_rows, seek, &row)
                                  ? row.cover : -1;
        }
        entries_two_lines = true;
        entries_artists = tag;
        entries_artists_solo = solo_rows;
    }

    if (!init)
    {
        tagcache_search_finish(&tcs);
        tree_unlock_cache(c);
        core_unpin(tagtree_handle);
        if (offset > 0)
            c->special_entry_count = special_before;
        return current_entry_count;
    }

    bool counted = true;
    while (tagcache_get_next(&tcs, tcs_buf, tcs_bufsz))
    {
        if (!tagtree_search_progress(total_count))
        {
            counted = false;
            break;
        }
        if (once.passes && !list_once_first(&once, &tcs))
        {
            if (!once.failed)
                continue;
            counted = false;
            break;
        }
        if (!(composers && !strcmp(tcs.result, UNTAGGED))
            && !(songs_music && tagcache_track_kind(tcs.idx_id) != 0)
            && !(names_music && !tagcache_name_has_music(tag, tcs.result_seek,
                                                         solo)))
            total_count++;
    }

    tagcache_search_finish(&tcs);
    if (entries_books)
        books_finish(c, &counting, tcs_buf, tcs_bufsz);
    if (parts && !sort_inverse && !sort_limit)
        parts_finish(c);
    tree_unlock_cache(c);
    core_unpin(tagtree_handle);

    if (!sort && (sort_inverse || sort_limit))
    {
        if (global_settings.talk_menu) {
            talk_id(LANG_SHOWDIR_BUFFER_FULL, true);
            talk_value(total_count, UNIT_INT, true);
        }

        /* (voiced above) */
        splashf(HZ*4, str(LANG_SHOWDIR_BUFFER_FULL), total_count);
        logf("Too small dir buffer");
        return 0;
    }

    if (sort_limit)
        total_count = MIN(total_count, sort_limit);
    /* Nothing below the top rows, as Composers without composers: an empty
       list, which says so (tagtree_empty_text()). */
    if (offset == 0 && total_count == 0
        && current_entry_count == c->special_entry_count)
    {
        current_entry_count = 0;
        c->special_entry_count = 0;
    }
    total_count += c->special_entry_count;

    if (strip)
    {
        /* the names, past the top rows, whose names are phrases */
        dptr = get_entries(c) + c->special_entry_count;
        for (i = c->special_entry_count; i < current_entry_count; i++, dptr++)
        {
            int len = strlen(dptr->name);

            if (len < strip)
                continue;

            dptr->name = &dptr->name[strip];
        }
    }

    entries_whole = counted;
    return total_count;

}

#ifdef HAVE_TC_RAMCACHE
static bool waited_out = false;

/* Called once the menu has waited for the database in RAM as long as a list
   would. */
void tagtree_ram_waited_out(void)
{
    waited_out = true;
}
#endif

/* Makes the list, first waiting for the database in RAM if it is about to
   load: made from disk, Songs would take minutes. root_menu.c waits before the
   menu shows, so this covers a load still pending: up to 20 s once, not for
   every list after, since one step into a list loads two or three. */
static int retrieve_entries(struct tree_context *c, int offset, bool init)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tagcache_ram_pending())
        waited_out = false;
    const long start = current_tick;
    bool told = false;
    while (!waited_out && tagcache_ram_pending())
    {
        if (TIME_AFTER(current_tick, start + 20 * HZ))
        {
            waited_out = true;
            break;
        }
        if (!told && !list_on_boot_screen && TIME_AFTER(current_tick, start + HZ / 2))
        {
            splash(0, ID2P(LANG_WAIT));
            told = true;
        }
        sleep(HZ / 10);
    }
#endif
    return make_entries(c, offset, init);
}

static int load_root(struct tree_context *c)
{
    struct tagentry *dptr = root_entries;
    int i;

    tc = c;
    c->currtable = TABLE_ROOT;
    c->special_entry_count = 0;
    /* Music's own menus have no order to choose, whatever list was last */
    entries_sort = LIST_SORT_NONE;
    if (c->dirlevel == 0)
        c->currextra = rootmenu;

    menu = menus[c->currextra];
    if (menu == NULL)
        return 0;

    root_rows = 0;

    /* Music's own menu without the sections Music Menu turns off: a row goes
       to the item of its extraseek, not its number */
    const bool all = root_all_items || c->currextra != rootmenu;
    if (c->currextra == rootmenu)
    {
        recent_row_seen = recent_row();
        /* the library's first compilation, or its last gone: an import
           remakes the kinds without the table of years */
        const int compilations = compilations_row();
        if (compilations_row_seen >= 0 && compilations_row_seen != compilations)
            tagtree_compilations_changed(NULL, NULL);
        compilations_row_seen = compilations;
    }
    int rows = 0;
    for (i = 0; i < menu->itemcount; i++)
    {
        if (!all && !root_item_shown(menu->items[i]))
            continue;
        rows++;

        dptr->name = (char*)menu->items[i]->name;

        logf( "%s loading menu %d name: %s, lang_id %ld", __func__, i,
             P2STR((unsigned char*)dptr->name),P2ID((unsigned char*)dptr->name));

        switch (menu->items[i]->type)
        {
            case menu_next:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_NO_CUSTOMACTION;
                break;

            case menu_load:
                dptr->newtable = TABLE_ROOT;
                dptr->extraseek = menu->items[i]->link;
                dptr->customaction = ONPLAY_NO_CUSTOMACTION;
                break;

            case menu_shuffle_songs:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_SHUFFLE_SONGS;
                break;

            case menu_byfirstletter:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_FIRSTLETTER;
                break;

            case menu_playlists:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_PLAYLISTS;
                break;

            case menu_coverflow:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_COVERFLOW;
                break;

            case menu_search:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_SEARCH;
                break;

            case menu_history:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_HISTORY;
                break;

            case menu_smart_mixes:
                dptr->newtable = TABLE_NAVIBROWSE;
                dptr->extraseek = i;
                dptr->customaction = ONPLAY_CUSTOMACTION_SMART_MIXES;
                break;
        }

        dptr++;
    }

    root_rows = rows;
    return rows;
}

/* The list entered last has no row to go back to: it opens at first_row() as
   it loads. */
static bool open_at_first_row;

/* Returns the row a list opens at when it has none to go back to: its first
   song, album or artist past the top rows, so All Songs is one step up and in
   sight. An artist's first album, All Songs' first song, Albums' first
   album. */
static int first_row(struct tree_context *c)
{
    /* a book's screen opens on Resume or Listen Again, the row above its
       parts */
    if (c->special_entry_count > 0 && entries_parts.parts > 1
        && (entries_parts.current >= 0 || entries_parts.finished))
        return c->special_entry_count - 1;
    return c->special_entry_count;
}

int tagtree_load(struct tree_context* c)
{
    logf( "%s", __func__);

    int count;
    int table = c->currtable;
    const bool at_first_row = open_at_first_row;
    open_at_first_row = false;

    c->dirsindir = 0;

    if (!table)
    {
        c->dirfull = false;
        table = TABLE_ROOT;
        c->currtable = table;
        c->currextra = rootmenu;
    }

    switch (table)
    {
        case TABLE_ROOT:
            logf( "root...");
            count = load_root(c);
            break;

        case TABLE_ALLSUBENTRIES:
        case TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS:
        case TABLE_NAVIBROWSE:
            logf("navibrowse...");

            count = kept_list(c);
            if (count >= 0)
            {
                logf("Reusing %d entries", count);
                break;
            }

            cpu_boost(true);
            count = retrieve_entries(c, 0, true);
            cpu_boost(false);
            if (count >= 0 && entries_whole)
                keep_list(c, count);
            else
                kept_hash = 0;
            break;

        default:
            logf("Unsupported table %d\n", table);
            return -1;
    }

    if (count < 0)
    {
        if (count != RELOAD_TAGTREE)
            splash(HZ, ID2P(LANG_TAGCACHE_BUSY));
        else /* unload and re-init tagtree */
        {
            splash(HZ, ID2P(LANG_WAIT));
            tagtree_unload(c);
            tagnavi_loaded = initialize_tagtree();
            if (!tagnavi_loaded)
                return 0;
        }
        c->dirlevel = 0;
        count = load_root(c);
    }

    /* The _total_ numer of entries available. */
    c->dirlength = c->filesindir = count;
    album_view_make(c);

    /* and a list whose row to go back to was forgotten as its rows moved */
    if (at_first_row || c->selected_item < 0)
        c->selected_item = first_row(c);
    /* A book's screen made again with Resume added above its parts or gone:
       the row to go back to is the same part, shifted by as many rows. */
    else if (entries_parts.parts > 0 && album_view.songs > 0
             && album_view.album == parts_album
             && c->selected_item >= parts_special)
        c->selected_item += c->special_entry_count - parts_special;
    if (entries_parts.parts > 0 && album_view.songs > 0)
    {
        parts_album = album_view.album;
        parts_special = c->special_entry_count;
    }

    /* the list opened in place of a copy's top, at the row it was left by */
    if (artists_copy_left[0])
    {
        if (c->currtable == TABLE_NAVIBROWSE && c->currextra == 0)
        {
            /* looked up once: MAX() over the call would walk the rows
               twice, reading a chunked list's parts again */
            const int row = tagtree_find_row(c, artists_copy_left);
            c->selected_item = MAX(row, 0);
        }
        artists_copy_left[0] = '\0';
    }

    /* the row selected before the list was re-sorted */
    if (sort_keep.on)
    {
        sort_keep.on = false;
        int seek_row = -1;
        for (int row = c->special_entry_count;
             c->dirlevel == sort_keep.dirlevel && c->currtable == sort_keep.table
             && c->currextra == sort_keep.extra && row < c->filesindir; row++)
        {
            const struct tagentry *entry = tagtree_get_entry(c, row);
            if (!entry || entry->extraseek != sort_keep.seek)
                continue;
            if (seek_row < 0)
                seek_row = row;
            if (entry->album.no == sort_keep.no)
            {
                seek_row = row;
                break;
            }
        }
        if (seek_row >= 0)
            c->selected_item = seek_row;
    }

    return count;
}

/* The level opened at the playing track, where Menu leaves the lists. */
static int go_to_level = -1;

static void place_save(struct tagtree_place *place, int dirlevel, int selected_item)
{
    const struct tree_context *c = tree_get_context();
    place->menu = menu;
    place->csi = csi;
    if (csi)
    {
        memcpy(place->result_seek, csi->result_seek, sizeof(csi->result_seek));
        memcpy(place->result_artist, csi->result_artist,
               sizeof(csi->result_artist));
    }
    place->currtable = c->currtable;
    place->currextra = c->currextra;
    place->dirlevel = dirlevel;
    place->selected_item = selected_item;
    place->max_history_level = max_history_level;
    memcpy(place->selected_item_history, selected_item_history,
           sizeof(selected_item_history));
    memcpy(place->table_history, table_history, sizeof(table_history));
    memcpy(place->extra_history, extra_history, sizeof(extra_history));
    memcpy(place->current_title, current_title, sizeof(current_title));
}

static void place_restore(const struct tagtree_place *place, int *dirlevel,
                          int *selected_item)
{
    struct tree_context *c = tree_get_context();
    menu = place->menu;
    csi = place->csi;
    if (csi)
    {
        memcpy(csi->result_seek, place->result_seek, sizeof(csi->result_seek));
        memcpy(csi->result_artist, place->result_artist,
               sizeof(csi->result_artist));
    }
    c->currtable = place->currtable;
    c->currextra = place->currextra;
    *dirlevel = place->dirlevel;
    *selected_item = place->selected_item;
    max_history_level = place->max_history_level;
    memcpy(selected_item_history, place->selected_item_history,
           sizeof(selected_item_history));
    memcpy(table_history, place->table_history, sizeof(table_history));
    memcpy(extra_history, place->extra_history, sizeof(extra_history));
    memcpy(current_title, place->current_title, sizeof(current_title));
}

/* For saved_place: the start's count and database, and the list it is (the
   queue's id then, which a list of songs has). Over a boot only the list
   remains; the start's count is then ~0u. */
static unsigned int saved_starts = ~0u;
static int32_t saved_commit;
static uint32_t saved_list, saved_key;

static void go_to_end(int row, int *dirlevel, int *selected_item);

static uint32_t list_hash(int table, int extra, const struct search_instruction *si,
                          const int *seeks, const int *artists, bool by_order);

/* Returns which list a place is at, by the rows chosen on the way there, but
   not by its song order, which All Songs' Sort By changes, nor the albums'
   years made since boot. */
static uint32_t place_key(const struct tagtree_place *place)
{
    if (!place->csi)
        return 0;
    return list_hash(place->currtable, place->currextra, place->csi,
                     place->result_seek, place->result_artist, false);
}

static void kept_place_write(void);

void tagtree_save_place(int dirlevel, int selected_item)
{
    /* the place, for Playing From to go to */
    place_save(&saved_place, dirlevel, selected_item);
    saved_starts = playlist_start_count();
    saved_commit = tagcache_get_commitid();
    saved_list = tagtree_queue_list();
    saved_key = place_key(&saved_place);
    /* kept over a reset, which writes nothing, while the disk is up for the
       started playlist */
    if (saved_list && tagnavi_loaded)
        kept_place_write();
    /* the lists' covers are remapped after the files the start rewrote */
    list_covers_remap_soon();
}

/* True if the place the playing music was started from is known as a Music
   list: music started there since, or that list still plays, as after a boot.
   The list must still be at the place; a tagnavi.config of another version
   would change it, leaving it unknown. */
bool tagtree_playing_from_known(void)
{
    if (!saved_place.csi || saved_place.currtable == TABLE_ROOT
        || saved_commit != tagcache_get_commitid())
        return false;
    return saved_starts == playlist_start_count()
           || (saved_list && saved_list == tagtree_queue_list()
               && place_key(&saved_place) == saved_key);
}

/* True if played_place belongs to the playing music's start, saved_place's. */
static bool played_current(void)
{
    return played_starts == saved_starts
           && saved_starts == playlist_start_count();
}

/* Opens the lists from Now Playing's Playing From, selecting the playing song
   if the list has it, or else the row it was started from; after Play on a
   row of songs, the list that row opened (played_place, which the kept place
   also holds then, for after a boot). Until tagtree_end_go_to(), Menu in that
   list leaves the lists. False if it is not known. */
bool tagtree_go_to_from(int *dirlevel, int *selected_item)
{
    struct tree_context *c = tree_get_context();
    const struct mp3entry *id3 = audio_current_track();
    if (!tagtree_ready() || !tagcache_is_usable() || !tagtree_playing_from_known())
        return false;
    place_save(&go_to_place, *dirlevel, *selected_item);
    /* after Play on a row of songs, the list it opened, as after Select there */
    place_restore(played_current() ? &played_place : &saved_place, dirlevel,
                  selected_item);
    c->dirlevel = *dirlevel;
    c->selected_item = *selected_item;
    if (tagtree_load(c) <= 0)
    {
        place_restore(&go_to_place, dirlevel, selected_item);
        return false;
    }
    int row = MIN(c->selected_item, c->dirlength - 1);
    const long idx = id3 ? id3->tagcache_idx - 1 : -1;
    for (int i = c->special_entry_count; i < c->dirlength && idx >= 0; i++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, i);
        if (!entry)
            break;
        if (entry->newtable == TABLE_PLAYTRACK && entry->extraseek == idx)
        {
            row = i;
            break;
        }
    }
    go_to_end(row, dirlevel, selected_item);
    return true;
}

/* That place kept over a boot, in a file written at shutdown or USB connect,
   not as music starts, which it would delay. Its pointers are stored as menu
   and search numbers. */
#define KEPT_PLACE_FILE  ROCKBOX_DIR "/tagtree_from.dat"
/* "RWF4". Raise when the kept place's layout or the rows atop the lists change:
   an older file's rows would be off by one. */
#define KEPT_PLACE_MAGIC 0x34465752
struct kept_place {
    uint32_t magic;
    uint32_t size;          /* of the place, as this build has it */
    int32_t commitid;
    uint32_t list;
    uint32_t key;           /* place_key(), of the menus as they were */
    int32_t menu;           /* index in menus[] */
    int32_t csi_menu, csi_item; /* indexes in menus[]; -1: a copy of Artists */
    int32_t copy, copy_tag; /* artists_copy[] index and its top's tag */
    struct tagtree_place place;
};
/* Used for both writing and reading the file, never both at once. */
static struct kept_place kept;

static int menu_index(const struct menu_root *m)
{
    for (int i = 0; i < menu_count; i++)
    {
        if (menus[i] == m)
            return i;
    }
    return -1;
}

/* The hash of the file on disk, 0 for none: it is written again only when the
   place changes. */
static uint32_t kept_on_disk;

static void kept_place_remove(void)
{
    remove(KEPT_PLACE_FILE);
    kept_on_disk = 0;
}

/* Writes saved_place to the file unless it is there already, its pointers as
   menu and search numbers. It serves only Playing From, so after Play on a row
   of songs it holds played_place by its own key, as Playing From goes there
   after a boot too. */
static void kept_place_write(void)
{
    const bool played = played_current();
    const struct tagtree_place *place = played ? &played_place : &saved_place;
    /* member by member into the static, not from a compound literal, which
       built the whole place, some 800 bytes, on the stack first */
    memset(&kept, 0, sizeof(kept));
    kept.magic = KEPT_PLACE_MAGIC;
    kept.size = sizeof(kept.place);
    kept.commitid = saved_commit;
    kept.list = saved_list;
    kept.key = played ? place_key(&played_place) : saved_key;
    kept.menu = menu_index(place->menu);
    kept.csi_menu = kept.csi_item = kept.copy = kept.copy_tag = -1;
    kept.place = *place;
    for (int i = 0; i < 2; i++)
    {
        if (place->csi == &artists_copy[i])
        {
            kept.copy = i;
            kept.csi_item = artists_copy_item[i];
            kept.copy_tag = artists_copy[i].tagorder[0];
        }
    }
    for (int m = 0; m < menu_count && kept.copy < 0 && kept.csi_menu < 0; m++)
    {
        for (int i = 0; i < menus[m]->itemcount; i++)
        {
            if (place->csi == &menus[m]->items[i]->si)
            {
                kept.csi_menu = m;
                kept.csi_item = i;
                break;
            }
        }
    }
    if (kept.menu < 0 || (kept.copy < 0 && kept.csi_menu < 0))
    {
        kept_place_remove();
        return;
    }
    /* useless in a file, and different each boot */
    kept.place.menu = NULL;
    kept.place.csi = NULL;
    const uint32_t hash = words_hash(&kept, sizeof(kept), 2166136261u) | 1;
    if (hash == kept_on_disk)
        return;
    if (whole_file_write(KEPT_PLACE_FILE, &kept, sizeof(kept)))
        kept_on_disk = hash;
    else
        kept_place_remove();
}

/* At USB connect or shutdown: writes the current place, or none. It is also
   written as music starts from a list (tagtree_save_place()), since a reset by
   Menu and Select shuts nothing down; the disk is up for the control file then,
   and it is written only if it changed. */
void tagtree_keep_place(void)
{
    /* Nothing played or resumed since boot: the kept file still belongs to
       the music to resume, which has no name before that. */
    if (playlist_start_count() == 0)
        return;
    if (!tagnavi_loaded || !tagtree_playing_from_known() || !saved_list)
        kept_place_remove();
    else
        kept_place_write();
}

/* Reads the file at start, after the menus. */
static void kept_place_read(void)
{
    int fd = open(KEPT_PLACE_FILE, O_RDONLY);
    if (fd < 0)
        return;
    const bool got = read(fd, &kept, sizeof(kept)) == sizeof(kept);
    close(fd);
    const struct tagtree_place *place = &kept.place;
    if (!got || kept.magic != KEPT_PLACE_MAGIC || kept.size != sizeof(kept.place)
        || kept.menu < 0 || kept.menu >= menu_count || !menus[rootmenu]
        || place->currextra < 0 || place->currextra >= MAX_TAGS
        || place->dirlevel < 0 || place->dirlevel >= MAX_DIR_LEVELS
        || place->max_history_level < 0
        || place->max_history_level >= MAX_DIR_LEVELS)
        return;
    struct search_instruction *si = NULL;
    if (kept.copy >= 0 && kept.copy < 2 && kept.csi_item >= 0
        && kept.csi_item < menus[rootmenu]->itemcount)
    {
        /* rebuilt as go_to_row() builds it, the same each time */
        si = &artists_copy[kept.copy];
        *si = menus[rootmenu]->items[kept.csi_item]->si;
        si->tagorder[0] = kept.copy_tag;
        artists_copy_item[kept.copy] = kept.csi_item;
    }
    else if (kept.copy < 0 && kept.csi_menu >= 0 && kept.csi_menu < menu_count
             && kept.csi_item >= 0 && kept.csi_item < menus[kept.csi_menu]->itemcount)
        si = &menus[kept.csi_menu]->items[kept.csi_item]->si;
    if (!si)
        return;
    saved_place = kept.place;
    saved_place.menu = menus[kept.menu];
    saved_place.csi = si;
    saved_commit = kept.commitid;
    saved_list = kept.list;
    saved_key = kept.key;
    kept_on_disk = words_hash(&kept, sizeof(kept), 2166136261u) | 1;
}

/* Returns the row with this name, or -1. For the database's <Untagged>, the
   row of songs without the list's tag, found by its seek, as a tag may have
   that row's text. */
static int tagtree_find_row(struct tree_context *c, const char *name)
{
    const bool untagged = !strcmp(name, UNTAGGED);
    /* past All Songs, whose name is a phrase's number */
    for (int i = c->special_entry_count; i < c->dirlength; i++)
    {
        /* Taken first: a chunked list's part finds its seek. A tag with the
           row's text is not that row where the row is not moved last. */
        const struct tagentry *row = tagtree_get_entry(c, i);
        if (!row)
            return -1;
        const bool unknown = entries_untagged >= 0
                             && row->extraseek == entries_untagged;
        if (untagged ? unknown : !unknown && !strcmp(row->name, name))
            return i;
    }
    return -1;
}

/* Returns the row of the album with this name and album artist seek when
   Albums splits a name's albums, or of its merged compilations if it is one
   (album_row_own()); else the name's first row, as a one-row list has it; or
   -1. */
static int find_album_row(struct tree_context *c, const char *name,
                          int32_t artist)
{
    for (int i = c->special_entry_count; i < c->dirlength && entries_two_lines
                                         && artist >= 0; i++)
    {
        const struct tagentry *row = tagtree_get_entry(c, i);
        if (!row)
            return -1;
        if (row->album.no < 0 || strcmp(row->name, name))
            continue;
        if (album_years_artist(row->album.no) == artist
            || (album_is_merged(row->album.no)
                && album_is_merged(album_years_number(row->extraseek,
                                                      artist))))
            return i;
    }
    return tagtree_find_row(c, name);
}

static int own_section(int idx);

/* While set, item_list_row() makes Artists' copy of the same tag the way the
   other copy is made: of all songs, compilations included, which Artists
   itself leaves out while Music shows Compilations (artists_solo()). */
static bool go_to_whole;

/* Enters the list of a Music item from Music's own menu, made of list_tag as
   go_to_row() does, and returns the row of name in it; -1 without the item or
   the row. */
static int item_list_row(struct tree_context *c, int item, int item_tag,
                         int list_tag, const char *name, int32_t artist)
{
    c->dirlevel = 0;
    c->currtable = 0;
    max_history_level = 0;
    /* its section is entered even if Music Menu hides it: a row per item */
    root_all_items = true;
    const int count = tagtree_load(c);
    root_all_items = false;
    if (item < 0 || item >= count)
        return -1;
    /* the list of them; Menu goes up from it to Music's own menu row */
    c->selected_item = item;
    tagtree_enter(c, true);
    selected_item_history[0] = root_row_of(item);
    if (list_tag != item_tag || go_to_whole)
    {
        const int k = list_tag == tag_albumartist ? 0 : 1;
        artists_copy[k] = *csi;
        artists_copy[k].tagorder[0] = list_tag;
        artists_copy_item[k] = item;
        csi = &artists_copy[k];
    }
    tagtree_load(c);
    return find_album_row(c, name, artist);
}

/* An album asked for by name alone (Search), for own: a show's or a book's
   is the row of its own list, which Albums lacks. */
#define OWN_BY_ROW (-1)

/* Enters the list at Music's top and the row of name in it, as by hand. True
   with c at the list that row opens; else the lists go back as they were, from
   back, where they are saved first. The list is the item's whose top is of
   item_tag, made of list_tag if that differs: album artists instead of song
   artists or the reverse (artists_copy). An album's row also by its album
   artist's seek unless artist is -1. A show's or book's album, own its section
   (own_section() of the song, or OWN_BY_ROW), goes to its name's row in
   Podcasts or Audiobooks instead and opens its screen there, skipping Albums
   if the song says so; Albums' own row if that list lacks it. */
static bool go_to_row(int item_tag, int list_tag, const char *name,
                      int32_t artist, int own, struct tagtree_place *back,
                      int *dirlevel, int *selected_item)
{
    struct tree_context *c = tree_get_context();
    const struct menu_root *root = menus[rootmenu];
    int item = -1, row = -1;

    place_save(back, *dirlevel, *selected_item);
    for (int i = 0; root && i < root->itemcount && item < 0; i++)
    {
        const struct search_instruction *si = &root->items[i]->si;
        if (root->items[i]->type == menu_next && si->tagorder[0] == item_tag
            && si->clause_count[0] == 0 && !is_recent(si))
            item = i;
    }
    if (own > 0)
        row = item_list_row(c, root_item_of(own), tag_album, tag_album, name, -1);
    if (row < 0)
    {
        row = item_list_row(c, item, item_tag, list_tag, name, artist);
        /* a show's or book's name, which Albums of music alone lacks: the
           row of its own list */
        static const int own_lists[] = { LANG_PODCASTS, LANG_AUDIOBOOKS };
        for (size_t i = 0; own == OWN_BY_ROW && row < 0 && i < ARRAYLEN(own_lists); i++)
            row = item_list_row(c, root_item_of(own_lists[i]), tag_album,
                                tag_album, name, -1);
    }
    if (row < 0)
    {
        place_restore(back, dirlevel, selected_item);
        return false;
    }
    c->selected_item = row;
    tagtree_enter(c, true);
    tagtree_load(c);
    return true;
}

/* Leaves the lists there with that row selected, until tagtree_end_go_to(). */
static void go_to_end(int row, int *dirlevel, int *selected_item)
{
    struct tree_context *c = tree_get_context();
    c->selected_item = row;
    *dirlevel = c->dirlevel;
    *selected_item = row;
    go_to_level = c->dirlevel;
}

/* Returns what Music's Artists lists: song artists as tagnavi.config has
   them, or album artists (Group by Album Artist). */
static int artists_tag(void)
{
    const int item = root_item_of(LANG_ARTISTS);
    if (item < 0 || menus[rootmenu]->items[item]->type != menu_next)
        return tag_virt_canonicalartist;
    return menus[rootmenu]->items[item]->si.tagorder[0];
}

/* Puts the lists at song idx as one gets there by hand: its album artist, or
   else its artist, with its album selected, or its album with the song
   selected. If Artists lists song artists, where a guest on one song has a
   row, the album artists' list replaces it so the albums are that album
   artist's. Returns the row selected, or -1 with the lists back as they were
   from back, where they are saved first. */
static int go_to_song(int idx, bool artist, struct tagtree_place *back,
                      int *dirlevel, int *selected_item)
{
    static char name[TAGCACHE_BUFSZ], album[TAGCACHE_BUFSZ];
    struct tree_context *c = tree_get_context();
    struct tagcache_search tcs;

    /* A compilation's song, which Artists leaves out while Music shows
       Compilations: Compilations at its album's row instead, a go-to the
       lists ask before their menus' (tagtree_go_to_track()). */
    const int compilations = root_item_of(LANG_COMPILATIONS);
    if (artist && tagtree_song_in_compilations(idx))
    {
        if (!tagcache_search(&tcs, tag_title))
            return -1;
        const bool found = tagcache_retrieve(&tcs, idx, tag_album, album,
                                             sizeof(album));
        tagcache_search_finish(&tcs);
        place_save(back, *dirlevel, *selected_item);
        const int row = found ? item_list_row(c, compilations, tag_album,
                                              tag_album, album, -1) : -1;
        if (row < 0)
            place_restore(back, dirlevel, selected_item);
        return row;
    }

    if (idx < 0 || !tagcache_search(&tcs, tag_title))
        return -1;
    const int tag = artist ? artists_tag() : tag_album;
    const bool by_album_artist = artist
        && tagcache_retrieve(&tcs, idx, tag_albumartist, name, sizeof(name))
        && name[0] && strcmp(name, UNTAGGED);
    const bool found = (by_album_artist
                        || tagcache_retrieve(&tcs, idx, tag, name, sizeof(name)))
        && tagcache_retrieve(&tcs, idx, tag_album, album, sizeof(album));
    tagcache_search_finish(&tcs);
    /* the album's row of its album artist, among those of its name */
    const int32_t album_artist = !artist && song_places_known() ?
                                 tagcache_sort_key(idx, tag_albumartist) : -1;
    if (!found || !go_to_row(tag, by_album_artist ? tag_albumartist : tag, name,
                             album_artist, artist ? 0 : own_section(idx), back,
                             dirlevel, selected_item))
        return -1;

    /* the one gone to */
    if (artist)
    {
        const int row = tagtree_find_row(c, album);
        return row >= 0 ? row : first_row(c);
    }
    for (int i = 0; i < c->dirlength; i++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, i);
        if (!entry)
            break;
        if (entry->extraseek == idx)
            return i;
    }
    return first_row(c);
}

/* Puts the lists at a song by its file, for Go to Artist and Go to Album
   over Now Playing, in Search, a playlist and Cover Flow. Until
   tagtree_end_go_to(), Menu in that list leaves the lists. False if the song
   is not in the database. */
bool tagtree_go_to_track(const char *path, bool artist, int *dirlevel,
                         int *selected_item)
{
    struct tagcache_search tcs;
    if (!tagtree_ready() || !tagcache_is_usable()
        || !tagcache_find_index(&tcs, path))
        return false;
    const int idx = tcs.idx_id;
    tagcache_search_finish(&tcs);
    const int row = go_to_song(idx, artist, &go_to_place, dirlevel, selected_item);
    if (row < 0)
        return false;
    go_to_end(row, dirlevel, selected_item);
    return true;
}

bool tagtree_go_to_playing(bool artist, int *dirlevel, int *selected_item)
{
    const struct mp3entry *id3 = audio_current_track();
    return id3 && tagtree_go_to_track(id3->path, artist, dirlevel, selected_item);
}

/* Returns the first song of a non-song row, as the list's search finds it
   by the rows chosen on the way and the row's own tag; -1 if none. */
static int first_song_of(struct tree_context *c, const struct tagentry *entry)
{
    struct tagcache_search tcs;
    const int level = c->currextra;
    /* read before the search, which the row may not outlast */
    const int seek = entry->extraseek;
    /* an album whose name several album artists share: its own song */
    const int32_t artist = row_artist(entry);
    if (c->currtable != TABLE_NAVIBROWSE || level >= csi->tagorder_count
        || TAGCACHE_IS_NUMERIC(csi->tagorder[level])
        || !tagcache_search(&tcs, tag_title))
        return -1;
    add_level_filters(&tcs, level);
    tagcache_search_add_filter(&tcs, csi->tagorder[level], seek);
    add_artist_filter(&tcs, artist);
    core_pin(tagtree_handle);
    add_list_clauses(&tcs, level);
    char buf[TAGCACHE_BUFSZ];
    const int idx = tagcache_get_next(&tcs, buf, sizeof(buf)) ? tcs.idx_id : -1;
    tagcache_search_finish(&tcs);
    core_unpin(tagtree_handle);
    return idx;
}

/* True for the songs of an album's own list: under its Albums row, an
   artist's album, a show or a book. */
static bool album_list(struct tree_context *c)
{
    return c->currtable == TABLE_NAVIBROWSE && c->currextra > 0
           && csi->tagorder[c->currextra - 1] == tag_album;
}

/* True for Go to Album on a song in a list other than its album's own, and
   Go to Artist on a song or an album; false for other rows and before the
   database is ready. */
bool tagtree_row_goes_to(bool album)
{
    struct tree_context *c = tc;
    if (!c || c->dirlevel == 0 || c->currtable == TABLE_ROOT || !csi
        || !tagtree_ready() || !tagcache_is_usable()
        || c->selected_item < c->special_entry_count
        || c->selected_item >= c->filesindir)
        return false;
    const struct tagentry *entry = tagtree_get_entry(c, c->selected_item);
    if (!entry)
        return false;
    /* No Go to Artist on an episode or a book's part: Artists lists music.
       Nor on a compilation's song or album while Music shows Compilations,
       since Artists leaves their artist out. */
    if (entry->newtable == TABLE_PLAYTRACK)
        return album ? !album_list(c)
                     : tagcache_track_kind(entry->extraseek) == 0
                       && !tagtree_song_in_compilations(entry->extraseek);
    return !album && c->currtable == TABLE_NAVIBROWSE
           && c->currextra < csi->tagorder_count
           && csi->tagorder[c->currextra] == tag_album
           && !(compilations_row()
                && tagtree_song_in_compilations(first_song_of(c, entry)));
}

bool tagtree_song_in_compilations(int idx)
{
    return idx >= 0 && root_item_of(LANG_COMPILATIONS) >= 0
           && compilations_row() && tagcache_track_compilation(idx);
}

bool tagtree_path_in_compilations(const char *path)
{
    return path && compilations_row()
           && tagtree_song_in_compilations(tagcache_find_entry(path));
}

/* Returns the Music section whose screens a show or book has, by one of its
   tracks: LANG_PODCASTS or LANG_AUDIOBOOKS; 0 for a song and when
   tagnavi.config lacks that section. */
static int own_section(int idx)
{
    const int kind = idx >= 0 ? tagcache_track_kind(idx) : 0;
    const int lang = kind == 1 ? LANG_PODCASTS : kind == 2 ? LANG_AUDIOBOOKS : 0;
    const int item = lang ? root_item_of(lang) : -1;
    return item >= 0 && menus[rootmenu]->items[item]->type == menu_next ? lang : 0;
}

/* Returns the song of the selected row for Go to Artist or Go to Album
   (tagtree_row_goes_to()): its own, or an album's first song; -1 for none. */
int tagtree_row_song(void)
{
    struct tree_context *c = tc;
    const struct tagentry *entry = tagtree_get_entry(c, c->selected_item);
    if (!entry)
        return -1;
    return entry->newtable == TABLE_PLAYTRACK ? entry->extraseek
                                              : first_song_of(c, entry);
}

/* Puts the lists at that song, for Go to from a list's menu: a history entry
   of its own above that list's, Menu there leaving at the go-to's level
   (tagtree_end_go_to()). False if not found. */
bool tagtree_go_to_song(int idx, bool artist, int *dirlevel, int *selected_item)
{
    if (idx < 0 || !tagtree_ready() || !tagcache_is_usable())
        return false;
    const int row = go_to_song(idx, artist, &go_to_place, dirlevel, selected_item);
    if (row < 0)
        return false;
    go_to_end(row, dirlevel, selected_item);
    return true;
}

bool tagtree_go_to_name(int tag, const char *name, int *dirlevel, int *selected_item)
{
    if (!tagtree_ready() || !tagcache_is_usable())
        return false;
    /* An artist: the row in Artists, or else in the other artists' list in
       its place, since a guest on a song has no album artist row; their
       albums with their songs, as in Artists by song artists. */
    const bool artist = tag == tag_virt_canonicalartist;
    const int item_tag = artist ? artists_tag() : tag;
    const int other = item_tag == tag_albumartist ? tag_virt_canonicalartist
                                                  : tag_albumartist;
    bool found = go_to_row(item_tag, item_tag, name, -1, 0, &go_to_place,
                           dirlevel, selected_item)
        || (artist && go_to_row(item_tag, other, name, -1, 0, &go_to_place,
                                dirlevel, selected_item));
    /* one found only on compilations, which Artists leaves out while Music
       shows Compilations: the list in its place, of all their songs */
    const int item = root_item_of(LANG_ARTISTS);
    if (!found && artist && item >= 0
        && artists_solo(&menus[rootmenu]->items[item]->si))
    {
        go_to_whole = true;
        found = go_to_row(item_tag, item_tag, name, -1, 0, &go_to_place,
                          dirlevel, selected_item);
        go_to_whole = false;
    }
    if (!found)
        return false;
    go_to_end(first_row(tree_get_context()), dirlevel, selected_item);
    return true;
}

bool tagtree_artist_covers(void)
{
    return artists_covered(artists_tag());
}

/* True if two names are one artist as Listening History compares them
   (hb_key()): ASCII letters in either case, runs of spaces and tabs as one,
   none at either end. */
static bool same_artist(const char *a, const char *b)
{
    for (bool first = true; ; first = false)
    {
        const bool gap_a = *a == ' ' || *a == '\t';
        const bool gap_b = *b == ' ' || *b == '\t';
        while (*a == ' ' || *a == '\t')
            a++;
        while (*b == ' ' || *b == '\t')
            b++;
        if (!*a || !*b)
            return !*a && !*b;
        if (!first && gap_a != gap_b)
            return false;
        unsigned char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z')
            x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z')
            y += 'a' - 'A';
        if (x != y)
            return false;
    }
}

/* Matches the tag's artist at a name seek against the name in data, for
   artist_rows_find(): 2 for the exact name, as Go to Artist finds one
   (tagtree_find_row()), so a twin with other spaces loses; 1 for the name as
   Listening History compares it; 0 for no match. Reads RAM, allocates
   nothing. */
static int artist_named(int tag, int32_t seek, const void *data)
{
    static char found[TAGCACHE_BUFSZ];
    if (!tagcache_tag_string(tag, seek, found, sizeof(found))
        || !same_artist(found, data))
        return 0;
    return strcmp(found, data) ? 1 : 2;
}

int tagtree_artist_cover(const char *name)
{
    const int tag = artists_tag();
    const int other = tag == tag_albumartist ? tag_virt_canonicalartist
                                             : tag_albumartist;
    const int item = root_item_of(LANG_ARTISTS);
    const bool solo = item >= 0
                      && artists_solo(&menus[rootmenu]->items[item]->si);
    struct artist_row row;
    /* As Go to Artist finds them (tagtree_go_to_name()): their Artists row,
       of their songs off compilations while Music shows Compilations; else
       their row in the other tag's artists' list in its place, as a guest on
       a song has with Group by Album Artist; else, if found only on
       compilations, their row in the list of all of Artists' songs. */
    const int32_t own = artist_rows_find(tag, artist_named, name);
    if (own >= 0 && artist_rows_get(tag, solo, own, &row)
        && (!solo || row.songs > 0))
        return row.cover;
    const int32_t seek = artist_rows_find(other, artist_named, name);
    if (seek >= 0 && artist_rows_get(other, false, seek, &row))
        return row.cover;
    if (own >= 0 && artist_rows_get(tag, false, own, &row))
        return row.cover;
    return -1;
}

bool tagtree_go_to_album(const char *name, int32_t artist, int *dirlevel,
                         int *selected_item)
{
    if (!tagtree_ready() || !tagcache_is_usable()
        || !go_to_row(tag_album, tag_album, name, artist, OWN_BY_ROW,
                      &go_to_place, dirlevel, selected_item))
        return false;
    go_to_end(first_row(tree_get_context()), dirlevel, selected_item);
    return true;
}

bool tagtree_has_section(int lang)
{
    /* Compilations as Music shows it: only with one */
    if (lang == LANG_COMPILATIONS && tagcache_compilation_songs() <= 0)
        return false;
    return root_item_of(lang) >= 0;
}

/* The Music section opened from the main menu, -1 for none, and the row each
   was left at, to open there again. */
static int section_open = -1;
static int section_rows[MUSIC_SECTIONS] = { [0 ... MUSIC_SECTIONS - 1] = -1 };

static int section_of(int lang)
{
    for (int i = 0; i < MUSIC_SECTIONS; i++)
    {
        if (tagtree_section_lang[i] == lang)
            return i;
    }
    return -1;
}

bool tagtree_go_to_section(int lang, int *dirlevel, int *selected_item)
{
    struct tree_context *c = tree_get_context();
    const int item = root_item_of(lang);
    const int section = section_of(lang);
    if (item < 0 || section < 0 || !tagtree_ready() || !tagcache_is_usable())
        return false;

    place_save(&go_to_place, *dirlevel, *selected_item);
    c->dirlevel = 0;
    c->currtable = 0;
    max_history_level = 0;
    root_all_items = true;
    const bool loaded = tagtree_load(c) > item;
    root_all_items = false;
    if (!loaded)
    {
        place_restore(&go_to_place, dirlevel, selected_item);
        return false;
    }
    c->selected_item = item;
    tagtree_enter(c, true);
    selected_item_history[0] = root_row_of(item);
    const int count = tagtree_load(c);
    section_open = section;
    /* at its first row if none is remembered, as its rows moved */
    go_to_end(section_rows[section] < 0 ? first_row(c)
                                        : MIN(section_rows[section], MAX(count - 1, 0)),
              dirlevel, selected_item);
    return true;
}

int tagtree_go_to_level(void)
{
    return go_to_level;
}

void tagtree_end_go_to(bool go_back, int *dirlevel, int *selected_item)
{
    if (section_open >= 0)
    {
        /* its list's row, as left by Menu there or from deeper in it */
        section_rows[section_open] = *dirlevel == 1 ? *selected_item
                                                    : selected_item_history[1];
        section_open = -1;
    }
    go_to_level = -1;
    if (go_back)
        place_restore(&go_to_place, dirlevel, selected_item);
}

/* Returns a list's kind for the history's same-screen test: the list and its
   level, whose rows may be any (an artist's albums, of any artist), not which
   rows they are. */
static uint32_t list_type(const struct search_instruction *si, int copy_item,
                          int table, int extra)
{
    int id = copy_item >= 0 ? 0x4000 | copy_item : 0x3fff;
    for (int m = 0; m < menu_count && copy_item < 0 && id == 0x3fff; m++)
    {
        for (int i = 0; i < menus[m]->itemcount; i++)
        {
            if (si == &menus[m]->items[i]->si)
            {
                id = m << 8 | i;
                break;
            }
        }
    }
    return (uint32_t)id << 16 | (uint32_t)(table & 0xff) << 8 | (extra & 0xff);
}

static int copy_of(const struct search_instruction *si)
{
    for (int k = 0; k < (int)ARRAYLEN(artists_copy); k++)
    {
        if (si == &artists_copy[k])
            return k;
    }
    return -1;
}

uint32_t tagtree_list_type(void)
{
    const struct tree_context *c = tree_get_context();
    const int k = copy_of(csi);
    return list_type(csi, k >= 0 ? artists_copy_item[k] : -1, c->currtable,
                     c->currextra);
}

void tagtree_nav_save(int slot, int dirlevel, int selected_item)
{
    struct nav_slot *n = &nav_slots[slot];
    place_save(&n->place, dirlevel, selected_item);
    n->floor = go_to_level;
    n->section = section_open;
    n->copy = copy_of(csi);
    n->copy_item = n->copy >= 0 ? artists_copy_item[n->copy] : -1;
    n->copy_tag = n->copy >= 0 ? artists_copy[n->copy].tagorder[0] : -1;
    n->type = tagtree_list_type();
}

bool tagtree_nav_restore(int slot, int *dirlevel, int *selected_item)
{
    struct nav_slot *n = &nav_slots[slot];
    if (!n->place.menu || !tagtree_ready() || !tagcache_is_usable())
        return false;
    if (n->copy >= 0)
    {
        /* rebuilt as go_to_row() built it */
        if (n->copy_item >= menus[rootmenu]->itemcount)
            return false;
        artists_copy[n->copy] = menus[rootmenu]->items[n->copy_item]->si;
        artists_copy[n->copy].tagorder[0] = n->copy_tag;
        artists_copy_item[n->copy] = n->copy_item;
    }
    place_restore(&n->place, dirlevel, selected_item);
    go_to_level = n->floor;
    section_open = n->section;
    return true;
}

void tagtree_nav_copy(int to, int from)
{
    nav_slots[to] = nav_slots[from];
}

void tagtree_nav_clear(int slot)
{
    nav_slots[slot].place.menu = NULL;
    nav_slots[slot].place.csi = NULL;
}

uint32_t tagtree_nav_type(int slot)
{
    return nav_slots[slot].type;
}

/* Enters menu or table for selected item in the database.
 *
 * Call this with the is_visible parameter set to false to
 * prevent selected_item_history from being updated or applied, in
 * case the menus aren't displayed to the user.
 * Before calling tagtree_enter again with the parameter set to
 * true, make sure that you are back at the previous dirlevel, by
 * calling tagtree_exit as needed, with is_visible set to false.
 */
int tagtree_enter(struct tree_context* c, bool is_visible)
{
    logf( "%s", __func__);

    int rc = 0;
    struct tagentry *dptr;
    struct mp3entry *id3;
    int newextra;
    int seek;
    int source;
    bool is_random_item = false;
    bool adjust_selection = true;

    dptr = tagtree_get_entry(c, c->selected_item);
    if (!dptr)
        return 0;

    c->dirfull = false;
    seek = dptr->extraseek;
    if (seek == -1) /* <Random> menu item was selected */
    {
        is_random_item = true;
        if(c->filesindir<=c->special_entry_count) /* Menu contains only special entries */
            return 0;

        dptr = (tagtree_get_entry(c, c->special_entry_count+(rand() % (c->filesindir-c->special_entry_count))));
        if (!dptr)
            return 0;
        seek = dptr->extraseek;
    }
    newextra = dptr->newtable;

    if (c->dirlevel >= MAX_DIR_LEVELS)
        return 0;

    /* the list entered has no row to go back to */
    bool unvisited = false;
    if (is_visible) /* update selection history only for user-selected items */
    {
        /* We need to discard selected item history for levels
        descending from current one if selection has changed */
        if (max_history_level < c->dirlevel + 1
            || (max_history_level > c->dirlevel
                && selected_item_history[c->dirlevel] != c->selected_item)
            || is_random_item)
        {
            max_history_level = c->dirlevel + 1;
            if (max_history_level < MAX_DIR_LEVELS)
                selected_item_history[max_history_level] = 0;
            unvisited = true;
        }

        selected_item_history[c->dirlevel]=c->selected_item;
    }
    table_history[c->dirlevel] = c->currtable;
    extra_history[c->dirlevel] = c->currextra;

    if (c->dirlevel + 1 < MAX_DIR_LEVELS)
    {
        c->dirlevel++;
        /*DEBUGF("Tagtree depth %d\n", c->dirlevel);*/
    }
    else
    {
        DEBUGF("Tagtree depth exceeded\n");
    }

    /* lock buflib for possible I/O to protect dptr */
    tree_lock_cache(c);
    core_pin(tagtree_handle);

    switch (c->currtable) {
        case TABLE_ROOT:
            c->currextra = newextra;

            if (newextra == TABLE_ROOT)
            {
                menu = menus[seek];
                c->currextra = seek;
            }

            else if (newextra == TABLE_NAVIBROWSE)
            {
                int i, j;

                csi = &menu->items[seek]->si;
                c->currextra = 0;
                for (i = 0; i < MAX_TAGS; i++)
                    csi->result_artist[i] = -1;

                unsigned char *name = dptr->name;

                strmemccpy(current_title[c->currextra], P2STR(name),
                           sizeof(current_title[0]));

                logf("%s (ROOT) current title %s", __func__, P2STR(name));

                /* Read input as necessary. */
                for (i = 0; i < csi->tagorder_count; i++)
                {
                    for (j = 0; j < csi->clause_count[i]; j++)
                    {
                        char* searchstring;

                        if (csi->clause[i][j]->type == clause_logical_or)
                            continue;

                        source = csi->clause[i][j]->source;

                        if (source == source_constant)
                            continue;

                        /* discard history for lower levels when doing runtime searches */
                        if (is_visible)
                            max_history_level = c->dirlevel - 1;

                        searchstring=csi->clause[i][j]->str;
                        *searchstring = '\0';

                        id3 = audio_current_track();

                        if (source == source_current_path && id3)
                        {
                            char *e;
                            strmemccpy(searchstring, id3->path, SEARCHSTR_SIZE);
                            e = strrchr(searchstring, '/');
                            if (e)
                                *e = '\0';
                        }
                        else if (source > source_runtime && id3)
                        {

                            int k = source-source_runtime;
                            int offset = id3_to_search_mapping[k].id3_offset;
                            char **src = (char**)((char*)id3 + offset);
                            /* the entry's, as the search looks for it and the
                               file's can differ */
                            if (!tagcache_get_string(id3->tagcache_idx - 1,
                                                     id3_to_search_mapping[k].tag,
                                                     searchstring, SEARCHSTR_SIZE)
                                && *src)
                            {
                                strmemccpy(searchstring, *src, SEARCHSTR_SIZE);
                            }
                        }
                        else
                        {
                            rc = kbd_input(searchstring, SEARCHSTR_SIZE, NULL);
                            if (rc < 0 || !searchstring[0])
                            {
                                tagtree_exit(c, is_visible);
                                tree_unlock_cache(c);
                                core_unpin(tagtree_handle);
                                return 0;
                            }
                            if (csi->clause[i][j]->numeric)
                                csi->clause[i][j]->numeric_data = atoi(searchstring);
                        }


                    }
                }
            }
            c->currtable = newextra;

            break;

        case TABLE_NAVIBROWSE:
        case TABLE_ALLSUBENTRIES:
        case TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS:
            if (newextra == TABLE_PLAYTRACK)
            {
                adjust_selection = false;

                if (global_settings.party_mode && audio_status()) {
                    splash(HZ, ID2P(LANG_PARTY_MODE));
                    break;
                }
                c->dirlevel--;
                /* A track sold with a lock: say so and ask or change
                   nothing. Else about to create a new current playlist:
                   allow user to cancel the operation */
                if (row_protected(c, c->selected_item) || !warn_on_pl_erase())
                    break;
                cpu_boost(true);
                if (tagtree_play_folder(c) >= 0)
                    rc = 2;
                cpu_boost(false);
                break;
            }

            c->currtable = newextra;
            csi->result_seek[c->currextra] = seek;
            csi->result_artist[c->currextra] = row_artist(dptr);
            if (c->currextra < csi->tagorder_count-1)
                c->currextra++;
            else
                c->dirlevel--;

            unsigned char *name = dptr->name;
            name = P2STR(name);
            logf("%s (NAVI/ALLSUB) current title %s", __func__, name);
            /* Update the statusbar title. For the row of songs without the
               tag, the database's name, which tagtree_get_title() shows as
               the row did and which finds the row again. All Songs has the
               artist's, like the list of albums it is over. */
            if (newextra == TABLE_ALLSUBENTRIES)
                name = (unsigned char *)current_title[c->currextra - 1];
            else if (entries_untagged >= 0 && seek == entries_untagged)
                name = (unsigned char *)UNTAGGED;
            strmemccpy(current_title[c->currextra], (char *)name,
                       sizeof(current_title[0]));
            break;

        default:
            c->dirlevel--;
            break;
    }

    if (adjust_selection)
    {
        if (is_visible && c->dirlevel <= max_history_level)
            c->selected_item = selected_item_history[c->dirlevel];
        else
            c->selected_item = 0;
        open_at_first_row = unvisited;
    }

    tree_unlock_cache(c);
    core_unpin(tagtree_handle);

    return rc;
}

/* Exits current database menu or table */
void tagtree_exit(struct tree_context* c, bool is_visible)
{
    logf( "%s", __func__);
    if (is_visible) /* update selection history only for user-selected items */
    {
        if (c->selected_item != selected_item_history[c->dirlevel])
            max_history_level = c->dirlevel; /* discard descending item history */
        selected_item_history[c->dirlevel] = c->selected_item;
    }
    c->dirfull = false;
    if (c->dirlevel > 0)
    {
        c->dirlevel--;
        /*DEBUGF("Tagtree depth %d\n", c->dirlevel);*/
    }
    else
    {
        DEBUGF("Tagtree nothing to exit\n");
    }

    if (is_visible)
        c->selected_item = selected_item_history[c->dirlevel];
    c->currtable = table_history[c->dirlevel];
    c->currextra = extra_history[c->dirlevel];

    /* Up to the top of a copy, as its go-to ended in music played (Menu
       leaves a go-to's lists before that). The other artists' list is not
       Music's, so the item's own list opens in its place, as by hand, at the
       left name's row if it has one. */
    for (int k = 0; is_visible && k < 2; k++)
    {
        if (csi != &artists_copy[k] || c->currtable != TABLE_NAVIBROWSE
            || c->currextra != 0
            || artists_copy_item[k] >= menus[rootmenu]->itemcount)
            continue;
        csi = &menus[rootmenu]->items[artists_copy_item[k]]->si;
        strmemccpy(artists_copy_left, current_title[1],
                   sizeof(artists_copy_left));
        max_history_level = MIN(max_history_level, c->dirlevel);
    }
}

/* Opens Music from the main menu at its top, as on a stock iPod, not at the
   list it was left in, such as Songs opened in place of Music's menu. */
void tagtree_to_top(struct tree_context* c)
{
    while (c->dirlevel > 0)
        tagtree_exit(c, true);
    if (root_rows_changed)
        c->selected_item = 0;
    root_rows_changed = false;
}

/* Resets a place in Albums for its new order to its first row (-1, as
   tagtree_load() finds it), or a place in Recently Added. */
static void albums_place_reset(struct tagtree_place *place, bool recent)
{
    if (!(recent ? is_recent(place->csi) : is_albums(place->csi))
        || place->dirlevel < 1)
        return;
    if (place->dirlevel == 1)
        place->selected_item = -1;
    else
        place->selected_item_history[1] = -1;
    place->max_history_level = MIN(place->max_history_level, 1);
}

/* The years were remade: Albums is in another order for the library now, or
   by years it lacked before. */
void tagtree_albums_reordered(void)
{
    if (recent_row_seen >= 0 && recent_row_seen != recent_row())
        tagtree_music_menu_changed(true);
    const int compilations = compilations_row();
    if (compilations_row_seen >= 0 && compilations_row_seen != compilations)
        tagtree_compilations_changed(NULL, NULL);
    const int section = section_of(LANG_ALBUMS);
    if (section >= 0)
        section_rows[section] = -1;
    albums_place_reset(&saved_place, false);
    albums_place_reset(&go_to_place, false);
    albums_place_reset(&played_place, false);
    NAV_PLACES(albums_place_reset(nav_place, false));
    /* and Recently Added, whose rows are the table's too */
    albums_place_reset(&saved_place, true);
    albums_place_reset(&go_to_place, true);
    albums_place_reset(&played_place, true);
    NAV_PLACES(albums_place_reset(nav_place, true));
    if ((is_albums(csi) || is_recent(csi)) && max_history_level >= 1)
    {
        selected_item_history[1] = -1;
        max_history_level = 1;
    }
}

void tagtree_lists_room_changed(void)
{
    kept_hash = 0;
    /* a row asked for reads its part again (tagtree_get_entry()) */
    current_offset = 0;
    current_entry_count = 0;
}

/* After Group by Album Artist changes, a row chosen among Artists' or Genres'
   artists, which the lists below were made of, is not one of the new rows. A
   place there or below goes back to that list at its first row, forgetting
   the rows below. False for another place. */
static bool artists_place_cut(struct tagtree_place *place)
{
    const int level = artists_level(place->csi);
    if (level < 0 || (place->currtable == TABLE_ROOT
                      && place->menu != menus[rootmenu]))
        return false;
    /* the level of that list, from Music's own menu or from one of that
       item's lists */
    const int list = place->currtable == TABLE_ROOT
                     ? place->dirlevel + 1 + level
                     : place->dirlevel - (place->currextra - level);
    if (list <= place->dirlevel)
    {
        place->dirlevel = list;
        place->currtable = TABLE_NAVIBROWSE;
        place->currextra = level;
        place->selected_item = -1;
    }
    place->max_history_level = MIN(place->max_history_level, list);
    for (int i = MAX(list, 0); i < MAX_DIR_LEVELS; i++)
        place->selected_item_history[i] = -1;
    return true;
}

/* Music's lists shown under the Control Center, whose Music Menu changed
   Artists' rows: what their own place waits for, cut when they get their key
   (tagtree_shown_cut()), as tree.c then takes their row from the list. Not at
   once, nor at the place they were left, which differs while they are open
   (root_menu.c's last_db_dirlevel). */
enum { SHOWN_CUT_ARTISTS = 1, SHOWN_CUT_ROWS = 2 };
static int shown_cut;

void tagtree_artists_grouping_changed(int *dirlevel, int *selected_item)
{
    /* as they are already, as after a .cfg that did not change it, or none */
    const int tag = artist_levels_tag();
    if (tag < 0 || tag == artist_levels_wanted())
        return;
    artist_levels_apply();
    artists_place_cut(&saved_place);
    artists_place_cut(&go_to_place);
    artists_place_cut(&played_place);
    NAV_PLACES(artists_place_cut(nav_place));
    /* where the lists were left, or are */
    if (tree_db_lists_shown())
        shown_cut |= SHOWN_CUT_ARTISTS;
    else
    {
        place_save(&scratch_place, *dirlevel, *selected_item);
        if (artists_place_cut(&scratch_place))
            place_restore(&scratch_place, dirlevel, selected_item);
    }
    const int section = section_of(LANG_ARTISTS);
    if (section >= 0)
        section_rows[section] = -1;
}

/* Resets a place in Artists, whose rows changed, to its top. */
static bool artists_rows_cut(struct tagtree_place *place)
{
    return section_is(place->csi, LANG_ARTISTS) && artists_place_cut(place);
}

bool tagtree_shown_cut(struct tree_context *c)
{
    const int cut = shown_cut;
    shown_cut = 0;
    if (!cut)
        return false;
    place_save(&scratch_place, c->dirlevel, c->selected_item);
    bool in = false;
    if (cut & SHOWN_CUT_ARTISTS)
        in |= artists_place_cut(&scratch_place);
    if (cut & SHOWN_CUT_ROWS)
        in |= artists_rows_cut(&scratch_place);
    if (!in)
        return false;
    place_restore(&scratch_place, &c->dirlevel, &c->selected_item);
    /* forget only the rows to go back to below the list shown: it reloads on
       its row as for any other change */
    if (c->selected_item >= 0)
        return false;
    sort_keep.on = false;
    return true;
}

/* Music Menu > Compilations as the last change or check found it, -1 before. */
static int compilations_setting_seen = -1;

void tagtree_compilations_check(int *dirlevel, int *selected_item)
{
    const int setting =
        global_settings.music_menu_show[MUSIC_SECTION_COMPILATIONS];
    if (compilations_setting_seen >= 0 && compilations_setting_seen != setting)
        tagtree_compilations_changed(dirlevel, selected_item);
    compilations_setting_seen = setting;
}

void tagtree_compilations_changed(int *dirlevel, int *selected_item)
{
    compilations_setting_seen =
        global_settings.music_menu_show[MUSIC_SECTION_COMPILATIONS];
    compilations_row_seen = compilations_row();
    tagtree_music_menu_changed(true);
    artists_rows_cut(&saved_place);
    artists_rows_cut(&go_to_place);
    artists_rows_cut(&played_place);
    NAV_PLACES(artists_rows_cut(nav_place));
    if (tree_db_lists_shown())
        shown_cut |= SHOWN_CUT_ROWS;
    else if (dirlevel && selected_item)
    {
        place_save(&scratch_place, *dirlevel, *selected_item);
        if (artists_rows_cut(&scratch_place))
            place_restore(&scratch_place, dirlevel, selected_item);
    }
    const int section = section_of(LANG_ARTISTS);
    if (section >= 0)
        section_rows[section] = -1;
}

/* A place in a list whose rows are now in another order, or below one, goes
   to its first row (-1, as tagtree_load() finds it), or back up there,
   forgetting the rows below; as albums_place_reset() does for Albums, at
   whatever level the list is. */
typedef bool (*list_test)(const struct search_instruction *si, int table,
                          int level);
static void place_reorder_reset(struct tagtree_place *place, list_test reordered)
{
    for (int d = 0; d <= place->dirlevel && d < MAX_DIR_LEVELS; d++)
    {
        const bool here = d == place->dirlevel;
        const int table = here ? place->currtable : place->table_history[d];
        const int level = here ? place->currextra : place->extra_history[d];
        if (!reordered(place->csi, table, level))
            continue;
        if (here)
            place->selected_item = -1;
        else
            place->selected_item_history[d] = -1;
        place->max_history_level = MIN(place->max_history_level, d);
        return;
    }
}

/* Resets a place in All Songs, re-sorted, to its first song. */
static void all_songs_place_reset(struct tagtree_place *place)
{
    if (place->currtable == TABLE_ALLSUBENTRIES)
        place->selected_item = -1;
}

/* Resets a place in Songs, re-sorted, to its first song. */
static void songs_place_reset(struct tagtree_place *place)
{
    if (is_songs(place->csi) && place->currtable == TABLE_NAVIBROWSE)
        place->selected_item = -1;
}

void tagtree_keep_row(struct tree_context *c)
{
    const struct tagentry *entry = c->selected_item >= c->special_entry_count
        ? tagtree_get_entry(c, c->selected_item) : NULL;
    sort_keep.on = entry != NULL;
    if (entry)
    {
        sort_keep.dirlevel = c->dirlevel;
        sort_keep.table = c->currtable;
        sort_keep.extra = c->currextra;
        sort_keep.seek = entry->extraseek;
        sort_keep.no = entry->album.no;
    }
}

/* Applies the Sort By order chosen in the held-Select menu: sets the list's
   setting (tagtree_sort_setting()) and forgets places in lists it re-sorts.
   The caller then reloads the list. */
void tagtree_sort_by_chosen(struct tree_context *c, int value)
{
    tagtree_keep_row(c);
    if (entries_sort == LIST_SORT_ALL_SONGS)
    {
        global_settings.all_songs_sort = value;
        all_songs_place_reset(&saved_place);
        all_songs_place_reset(&go_to_place);
        all_songs_place_reset(&played_place);
        NAV_PLACES(all_songs_place_reset(nav_place));
    }
    else if (entries_sort == LIST_SORT_SONGS)
    {
        global_settings.songs_sort = value;
        songs_place_reset(&saved_place);
        songs_place_reset(&go_to_place);
        songs_place_reset(&played_place);
        NAV_PLACES(songs_place_reset(nav_place));
        const int section = section_of(LANG_SONGS);
        if (section >= 0)
            section_rows[section] = -1;
    }
    else if (entries_sort == LIST_SORT_PERSONS)
    {
        /* every artist's albums re-sorted: a place in one or below goes to
           its first row; the rows below this list are forgotten */
        global_settings.artist_albums_sort = value;
        max_history_level = MIN(max_history_level, c->dirlevel);
        place_reorder_reset(&saved_place, persons_list);
        place_reorder_reset(&go_to_place, persons_list);
        place_reorder_reset(&played_place, persons_list);
        NAV_PLACES(place_reorder_reset(nav_place, persons_list));
    }
    else if (entries_sort == LIST_SORT_SHOWS)
    {
        global_settings.podcasts_sort = value;
        max_history_level = MIN(max_history_level, c->dirlevel);
        const int section = section_of(LANG_PODCASTS);
        if (section >= 0)
            section_rows[section] = -1;
        place_reorder_reset(&saved_place, podcasts_shows);
        place_reorder_reset(&go_to_place, podcasts_shows);
        place_reorder_reset(&played_place, podcasts_shows);
        NAV_PLACES(place_reorder_reset(nav_place, podcasts_shows));
    }
    else if (entries_sort == LIST_SORT_ALBUMS)
    {
        global_settings.albums_sort = value;
        /* below the list, the rows left there are now other albums' */
        max_history_level = MIN(max_history_level, c->dirlevel);
        const int section = section_of(LANG_ALBUMS);
        if (section >= 0)
            section_rows[section] = -1;
        albums_place_reset(&saved_place, false);
        albums_place_reset(&go_to_place, false);
        albums_place_reset(&played_place, false);
        NAV_PLACES(albums_place_reset(nav_place, false));
    }
    settings_save();
}

/* A section turned on or off in Music Menu: the saved rows of Music's own
   menu belong to the sections it showed before, so Music opens at its first
   row. */
void tagtree_music_menu_changed(bool shown)
{
    (void)shown;
    selected_item_history[0] = 0;
    saved_place.selected_item_history[0] = 0;
    go_to_place.selected_item_history[0] = 0;
    played_place.selected_item_history[0] = 0;
    NAV_PLACES(nav_place->selected_item_history[0] = 0);
    if (saved_place.dirlevel == 0)
        saved_place.selected_item = 0;
    if (go_to_place.dirlevel == 0)
        go_to_place.selected_item = 0;
    if (played_place.dirlevel == 0)
        played_place.selected_item = 0;
    NAV_PLACES(if (nav_place->dirlevel == 0) nav_place->selected_item = 0);
    root_rows_changed = true;
}

int tagtree_get_filename(struct tree_context* c, char *buf, int buflen)
{
    struct tagcache_search tcs;
    const struct tagentry *entry = tagtree_get_entry(c, c->selected_item);
    if (!entry)
        return -1;
    int extraseek = entry->extraseek;

    if (!tagcache_search(&tcs, tag_filename))
        return -1;

    if (!tagcache_retrieve(&tcs, extraseek, tcs.type, buf, buflen))
    {
        tagcache_search_finish(&tcs);
        return -2;
    }

    tagcache_search_finish(&tcs);

    return 0;
}

int tagtree_get_custom_action(struct tree_context* c)
{
    const struct tagentry *entry = c->dirlength > 0
        ? tagtree_get_entry(c, c->selected_item) : NULL;
    return entry ? entry->customaction : ONPLAY_NO_CUSTOMACTION;
}

static void swap_array_bool(bool *a, bool *b)
{
    bool temp = *a;
    *a = *b;
    *b = temp;
}

/**
 * Randomly shuffle an array using the Fisher-Yates algorithm :
 *  https://en.wikipedia.org/wiki/Random_permutation
 *  This algorithm has a linear complexity.
 *  Don't forget to srand before call to use it with a relevant seed.
 */
static bool* fill_random_playlist_indexes(bool *bool_array, size_t arr_sz,
                                         size_t track_count, size_t max_slots)
{
    size_t i;
    if (track_count * sizeof(bool) > arr_sz || max_slots > track_count)
        return NULL;

    for (i = 0; i < arr_sz; i++) /* fill max_slots with TRUE */
        bool_array[i] = i < max_slots;

    /* shuffle bool array */
    for (i = track_count - 1; i > 0; i--)
    {
        int j = rand() % (i + 1);
        swap_array_bool(&bool_array[i], &bool_array[j]);
    }
    return bool_array;
}

/* Makes the track at keep one of those taken, in place of one of the others. */
static void selection_keep(bool *taken, int count, int keep)
{
    if (keep < 0 || keep >= count || taken[keep])
        return;
    for (int i = rand() % count, n = 0; n < count; n++, i = (i + 1) % count)
    {
        if (taken[i])
        {
            taken[i] = false;
            taken[keep] = true;
            return;
        }
    }
}

/* Writes a playlist file a large block at a time through the plugin buffer,
   since a write() per song is slow. A new file is written whole
   (file_write.c): a user playlist made from the database survives a power cut
   (FW_KEEP); the lists' own files to play from are remade (FW_CACHE). A file
   added to grows in place. */
struct playlist_writer {
    int fd;             /* the new file's, or the one added to */
    struct fw file;     /* a new file */
    bool whole;         /* new and written whole */
    char *buf;
    size_t size, used;
    bool ok;
    /* for a new file: where each song starts, from the end of the buffer,
       then the songs' database entries */
    uint32_t *offsets;
    int32_t *ids;
    int count, max;
    uint32_t next;
    int32_t entry; /* the next song's entry if known, -1 after */
};

/* Those of the last new file until the plugin buffer is reused; none if it
   was not finished. */
static uint32_t *written_offsets;
static int32_t *written_ids;
static int written_count;
static void save_slot_index(int slot, uint32_t id, uint32_t entries);

/* Bytes at the plugin buffer's start the next writer must keep:
   tagtree_play_mix()'s songs. */
static size_t writer_skip;
/* Or the next new file's room instead (tagtree_write_mix()): the block it is
   written through, and up to max songs' places and entries. */
static struct {
    char *buf;
    size_t size;
    uint32_t *offsets;
    int32_t *ids;
    int max;
} writer_room;

/* lines: the most it may be given, for each one's place in a new file */
static bool playlist_writer_open(struct playlist_writer *w,
                                 const char *playlist, bool new_playlist,
                                 int lines)
{
    if (writer_room.buf)
    {
        w->buf = writer_room.buf;
        w->size = writer_room.size;
    }
    else
        w->buf = plugin_get_buffer(&w->size);
    if (w->buf && writer_skip < w->size)
    {
        w->buf += writer_skip;
        w->size -= writer_skip;
    }
    w->used = 0;
    w->ok = true;
    w->offsets = NULL;
    w->count = 0;
    w->entry = -1;
    written_offsets = NULL;
    written_count = 0;
    w->whole = new_playlist;
    if (new_playlist)
    {
        /* its BOM first, as open_utf8() writes it */
        w->fd = fw_open(&w->file, playlist, tagtree_is_list_file(playlist)
                                            ? FW_CACHE : FW_KEEP, NULL, 0)
                && fw_put(&w->file, BOM_UTF_8, BOM_UTF_8_SIZE)
                ? w->file.fd : -1;
    }
    else
    {
        errno = 0;
        w->fd = open(playlist, O_CREAT|O_WRONLY|O_APPEND, 0666);
        if (w->fd < 0)
            library_write_failed();
    }
    if (new_playlist && w->fd >= 0 && writer_room.buf)
    {
        /* after the BOM */
        w->next = lseek(w->fd, 0, SEEK_CUR);
        w->max = writer_room.max;
        w->offsets = writer_room.offsets;
        w->ids = writer_room.ids;
    }
    else if (new_playlist && w->fd >= 0 && w->buf)
    {
        /* after the BOM */
        w->next = lseek(w->fd, 0, SEEK_CUR);
        w->max = MAX(lines, playlist_get_current()->max_playlist_size);
        size_t room = 2 * w->max * sizeof(uint32_t) + sizeof(uint32_t);
        if (w->size > room + MAX_PATH)
        {
            w->size -= room;
            w->offsets = (uint32_t *)ALIGN_UP((uintptr_t)(w->buf + w->size),
                                              sizeof(uint32_t));
            w->ids = (int32_t *)w->offsets + w->max;
        }
    }
    return w->fd >= 0 && w->buf && w->size >= MAX_PATH;
}

static bool playlist_writer_flush(struct playlist_writer *w)
{
    if (w->ok && w->used > 0)
    {
        if (w->whole)
            w->ok = fw_put(&w->file, w->buf, w->used);
        else if (write(w->fd, w->buf, w->used) != (ssize_t)w->used)
        {
            w->ok = false;
            library_write_failed();
        }
    }
    w->used = 0;
    return w->ok;
}

static bool playlist_writer_add(struct playlist_writer *w, const char *path)
{
    size_t len = strlen(path);
    if (w->used + len + 1 > w->size && !playlist_writer_flush(w))
        return false;
    if (w->offsets && w->count < w->max)
    {
        w->ids[w->count] = w->entry;
        w->offsets[w->count++] = w->next;
        w->next += len + 1;
    }
    w->entry = -1;
    memcpy(w->buf + w->used, path, len);
    w->buf[w->used + len] = '\n';
    w->used += len + 1;
    return true;
}

/* A new file takes its name only if every write succeeded. */
static bool playlist_writer_close(struct playlist_writer *w)
{
    bool ok = w->fd >= 0 && playlist_writer_flush(w);
    if (w->whole)
        ok = fw_close(&w->file, ok);
    else if (w->fd >= 0)
        close(w->fd);
    w->fd = -1;
    if (ok && w->offsets)
    {
        written_offsets = w->offsets;
        written_ids = w->ids;
        written_count = w->count;
    }
    return ok;
}

/* A play of more songs than the playlist holds, which Updating Library
   sized for the library and memory (tagcache_rooms_plan()), is said once
   per start by say_songs_cut(), unlike a lack of memory, said at each
   play. playing_all: the songs insert_all_playlist() inserts are a play
   of them all, not an insertion. */
static bool playing_all;
static void say_songs_cut(int taken, int songs)
{
    static bool said;
    if (said)
        return;
    said = true;
    splashf(HZ * 2, str(LANG_PLAYING_SONGS_OF), taken, songs);
}

/* keep: NULL, or the songs' row whose song must be among those taken when
   they exceed the playlist; returned as its place among the songs inserted,
   -1 if absent. */
static bool insert_all_playlist(struct tree_context *c,
                                const char* playlist, bool new_playlist,
                                int position, bool queue, int *keep)
{
    struct tagcache_search tcs;
    int n;
    unsigned long last_tick;
    int slots_remaining = 0;
    bool fill_randomly = false;
    bool *rand_bool_array = NULL;
    char buf[MAX_PATH];
    struct playlist_insert_context context;
    struct playlist_writer writer = { .fd = -1 };
    const int keep_row = keep ? *keep : -1;
    int inserted = 0;
    if (keep)
        *keep = -1;

    cpu_boost(true);

    if (!tagcache_search(&tcs, tag_filename))
    {
        splash(HZ, ID2P(LANG_TAGCACHE_BUSY));
        cpu_boost(false);
        return false;
    } /* NOTE: you need to close this search before returning */

    if (playlist == NULL)
    {
        if (playlist_insert_context_create(NULL, &context, position, queue, false) < 0)
        {
            /* create() keeps the playlist lock even when it fails;
             * release() is the only thing that gives it back. */
            playlist_insert_context_release(&context);
            tagcache_search_finish(&tcs);
            cpu_boost(false);
            return false;
        }
    }
    else if (!playlist_writer_open(&writer, playlist, new_playlist,
                                   c->filesindir - c->special_entry_count))
    {
        /* nothing in place of the file before */
        writer.ok = false;
        playlist_writer_close(&writer);
        tagcache_search_finish(&tcs);
        cpu_boost(false);
        return false;
    }

    last_tick = current_tick + HZ/2; /* Show splash after 0.5 seconds have passed */
    splash_progress_set_delay(HZ / 2); /* wait 1/2 sec before progress */
    /* the songs, past any top rows */
    const int first = c->special_entry_count;
    n = c->filesindir - first;

    if (playlist == NULL)
    {
        int max_playlist_size = playlist_get_current()->max_playlist_size;
        slots_remaining = max_playlist_size - playlist_get_current()->amount;
        if (slots_remaining <= 0)
        {
            logf("Playlist has no space remaining");
            playlist_insert_context_release(&context);
            tagcache_search_finish(&tcs);
            cpu_boost(false);
            return false;
        }

        fill_randomly = n > slots_remaining;

        if (fill_randomly)
        {
            size_t bufsize = 0;
            bool *buffer = (bool *) plugin_get_buffer(&bufsize);
            rand_bool_array = fill_random_playlist_indexes(buffer, bufsize,
                                                           n, slots_remaining);
            if (rand_bool_array)
                selection_keep(rand_bool_array, n, keep_row);

            /* a play of them all says how many it holds; an insertion
               shows the summary */
            if (playing_all)
                say_songs_cut(slots_remaining, n);
            else
                splashf(HZ * 2,
                        ID2P(LANG_RANDOM_SHUFFLE_RANDOM_SELECTIVE_SONGS_SUMMARY),
                        slots_remaining); /* voiced above */
        }
    }

    bool exit_loop_now = false;
    /* a row of a chunked list not loaded, as while a commit runs */
    bool failed = false;
    for (int i = 0; i < n; i++)
    {
        if (TIME_AFTER(current_tick, last_tick + HZ/4))
        {
            if (list_on_boot_screen)
                library_update_songs_progress(i, n);
            else /* (voiced) */
                splash_progress(i, n, "%s", str(LANG_WAIT));
            /* USB and the like wait for the screen to finish
               (action_userabort_busy()) while the songs go into the list or
               the file, the search held open */
            if (list_on_boot_screen ? !boot_screen_go_on()
                                    : action_userabort_busy())
            {
                exit_loop_now = true;
                break;
            }
            last_tick = current_tick;
        }

        if (playlist == NULL)
        {
            if (fill_randomly)
            {
                int remaining_tracks = n - i;
                if (remaining_tracks > slots_remaining)
                {
                    if (rand_bool_array)
                    {
                        /* Skip the track if rand_bool_array[i] is FALSE */
                        if (!rand_bool_array[i])
                            continue;
                    }
                    else if (i != keep_row)
                    {
                        /* the song kept ahead has its slot: the others are
                           drawn for the rest */
                        const int ahead = keep_row > i;
                        const int tracks = remaining_tracks - ahead;
                        const int slots = slots_remaining - ahead;
                        /* Generate random value between 0 and tracks - 1 */
                        int selrange = RAND_MAX / tracks; /* Improve distribution */
                        int random;

                        for (int r = 0; r < 0x0FFF; r++) /* limit loops */
                        {
                            random = rand() / selrange;
                            if (random < tracks)
                                break;
                            else
                                random = 0;
                        }
                        /* Skip the track if random >= slots */
                        if (random >= slots)
                            continue;
                    }
                }
            }
        }

        const struct tagentry *row = tagtree_get_entry(c, first + i);
        if (!row)
        {
            failed = true;
            break;
        }
        const int entry = row->extraseek;
        if (!tagcache_retrieve(&tcs, entry, tcs.type, buf, sizeof buf))
            continue;
        writer.entry = entry;

        if (playlist == NULL)
        {
            if (fill_randomly)
            {
                /* the last slot filled too: left empty, there would be a
                   song fewer than the splash says */
                if (slots_remaining-- <= 0)
                {
                    exit_loop_now = true;
                    break;
                }
            }

            if (playlist_insert_context_add(&context, buf) < 0) {
                logf("playlist_insert_track failed");
                exit_loop_now = true;
                break;
            }
            if (i == keep_row && keep)
                *keep = inserted;
            inserted++;
        }
        else if (!playlist_writer_add(&writer, buf))
        {
            exit_loop_now = true;
            break;
        }
        /* now and then: music may still play, and a yield per song gives
           the codec a turn each time */
        if ((i & 63) == 0)
            yield();

        if (exit_loop_now)
            break;
    }

    bool ok = !failed;
    if (playlist == NULL)
        playlist_insert_context_release(&context);
    else
    {
        /* Stopped on Updating Library's screen: nothing more is written, as
           a held power-off or USB is answered next, and the next Updating
           Library makes the list again. */
        if (exit_loop_now && list_on_boot_screen)
            writer.used = 0;
        if (failed)
            writer.ok = false;
        ok = playlist_writer_close(&writer) && ok;
        if (exit_loop_now)
            written_offsets = NULL;
    }

    tagcache_search_finish(&tcs);
    cpu_boost(false);

    return ok;
}

static bool goto_allsubentries(int newtable)
{
    int i = 0;
    while (i < 2 && (newtable == TABLE_NAVIBROWSE || newtable == TABLE_ALLSUBENTRIES
        || newtable == TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS))
    {
        tagtree_enter(tc, false);
        tagtree_load(tc);
        /* its first row past the top rows, as All Songs */
        tc->selected_item = tc->special_entry_count;
        if (tc->selected_item >= tc->filesindir)
            return false;
        const struct tagentry *entry = tagtree_get_entry(tc, tc->selected_item);
        if (!entry)
            return false;
        newtable = entry->newtable;
        i++;
    }
    return (newtable == TABLE_PLAYTRACK);
}

/* The songs under the selected row, all of them, in the order of the lists
   it opens: an artist's albums by date, then each album's songs by disc and
   track; a genre's by artist first. One search through the database makes
   them as the lists would, instead of opening each list in turn, which takes
   minutes for a row of many albums. Keys are gathered past half the lists'
   room, sorted, and the songs become the list there. */
struct gather_key {
    int32_t group;  /* the artist, under a genre */
    int32_t date;   /* its album row's, in date_key()'s order */
    int32_t album;  /* its seek, which sorts as the names do (sortkey.h) */
    int32_t order;  /* disc and track, then its number as shown */
    int32_t idx;    /* the song */
};

struct gathering {
    struct gather_key *keys;
    int found, room;
    int group_tag;  /* -1 for none */
};

/* Called for each song found, the database in RAM held still: nothing waits
   here. */
static void gather_match(const int32_t *tag_seek, void *data)
{
    struct gathering *g = data;
    if (g->found >= g->room)
        return;
    struct gather_key *k = &g->keys[g->found++];
    k->group = g->group_tag >= 0 ? tag_seek[g->group_tag] : 0;
    k->album = tag_seek[tag_album];
    k->order = tag_seek[tag_discnumber] * 1000 + tag_seek[tag_tracknumber];
    album_years_match(tag_seek, NULL);
}

static int cmp_gather_key(const void *p1, const void *p2)
{
    const struct gather_key *a = p1, *b = p2;
    if (a->group != b->group)
        return a->group < b->group ? -1 : 1;
    if (a->date != b->date)
        return a->date < b->date ? -1 : 1;
    if (a->album != b->album)
        return a->album < b->album ? -1 : 1;
    if (a->order != b->order)
        return a->order < b->order ? -1 : 1;
    return a->idx < b->idx ? -1 : a->idx > b->idx;
}

/* Gathers the songs of the row at seek row_seek at search level extra, under
   the rows chosen above it, as described above; only of row_artist's album
   unless it is -1 (row_artist()). Sets *keys to them sorted and returns their
   count, or -1 if the database is busy. With left given, shows progress as a
   list does; if the user leaves early, sets it and keeps the songs found so
   far. The caller holds the lists' buffers still while it reads the keys and
   passes its search and TAGCACHE_BUFSZ buffer, finished before return, so one
   set on the stack serves this and the caller's later search. names_free: the
   caller writes no names, so the keys may use the names' room. */
static int gather_songs(struct tree_context *c, int extra, int32_t row_seek,
                        int32_t row_artist, bool *left, struct gather_key **keys,
                        struct tagcache_search *tcs, char *buf, bool names_free)
{
    if (!tagcache_search(tcs, tag_title))
        return -1;
    /* the row's level and those above it, as the list it opens has them */
    static struct tagcache_search_clause numeric[MAX_TAGS];
    for (int i = 0; i <= extra; i++)
    {
        const int32_t seek = i < extra ? csi->result_seek[i] : row_seek;
        const int32_t artist = i < extra ? csi->result_artist[i] : row_artist;
        if (TAGCACHE_IS_NUMERIC(csi->tagorder[i]))
        {
            memset(&numeric[i], 0, sizeof(numeric[i]));
            numeric[i].tag = csi->tagorder[i];
            numeric[i].type = clause_is;
            numeric[i].numeric = true;
            numeric[i].numeric_data = seek;
            tagcache_search_add_clause(tcs, &numeric[i]);
        }
        else
            tagcache_search_add_filter(tcs, csi->tagorder[i], seek);
        add_artist_filter(tcs, artist);
    }
    core_pin(tagtree_handle);
    add_list_clauses(tcs, csi->tagorder_count - 1);

    /* Past half the lists' room: the songs' rows, written over its start one
       by one, reach a key only after it is read. */
    struct tagentry *entries = get_entries(c);
    const int half = c->cache.max_entries / 2;
    /* A genre's: by artist, as its list of them, album artists if it lists
       those; an album's by disc and track alone. */
    const int next = extra + 1 < csi->tagorder_count ? csi->tagorder[extra + 1]
                                                     : tag_album;
    struct gathering g = {
        .keys = (struct gather_key *)&entries[half],
        .room = (c->cache.max_entries - half) * sizeof(*entries)
                / sizeof(struct gather_key),
        .group_tag = next == tag_artist || next == tag_albumartist
                     || next == tag_virt_canonicalartist ? next : -1,
    };
    /* or in the names' room, apart from the rows: as many as there are
       rows, a genre's more than half of them */
    const int names_keys = MIN(c->cache.name_buffer_size
                               / (int)sizeof(struct gather_key),
                               c->cache.max_entries);
    if (names_free && names_keys > g.room)
    {
        g.keys = core_get_data(c->cache.name_buffer_handle);
        g.room = names_keys;
    }
    album_years_rows_begin();
    tagcache_search_set_match(tcs, gather_match, &g);
    int n = 0;
    while (n < g.room && tagcache_get_next(tcs, buf, TAGCACHE_BUFSZ))
    {
        g.keys[n++].idx = tcs->idx_id;
        if (left && !tagtree_search_progress(n))
        {
            *left = true;
            break;
        }
    }
    n = MIN(n, g.found);
    /* the unnamed album and artist, whose rows go last: one look each, as
       their songs mostly come together */
    int32_t untagged = -1, untagged_group = -1;
    int32_t checked = -1, group_checked = -1;
    for (int i = 0; i < n && (untagged < 0
                              || (g.group_tag >= 0 && untagged_group < 0)); i++)
    {
        const struct gather_key *k = &g.keys[i];
        if (untagged < 0 && k->album != checked)
        {
            checked = k->album;
            if (tagcache_retrieve(tcs, k->idx, tag_album, buf, TAGCACHE_BUFSZ)
                && !strcmp(buf, UNTAGGED))
                untagged = checked;
        }
        if (g.group_tag >= 0 && untagged_group < 0 && k->group != group_checked)
        {
            group_checked = k->group;
            if (tagcache_retrieve(tcs, k->idx, g.group_tag, buf, TAGCACHE_BUFSZ)
                && !strcmp(buf, UNTAGGED))
                untagged_group = group_checked;
        }
    }

    for (int i = 0; i < n; i++)
    {
        struct gather_key *k = &g.keys[i];
        k->date = date_key(album_years_row_date(k->album), k->album == untagged);
        if (untagged_group >= 0 && k->group == untagged_group)
            k->group = INT32_MAX;
    }
    qsort(g.keys, n, sizeof(*g.keys), cmp_gather_key);
    tagcache_search_finish(tcs);
    core_unpin(tagtree_handle);
    *keys = g.keys;
    return n;
}

/* goto_all_songs()'s songs of a row, through a search of their own, which is
   not on the stack beneath make_all_songs()'s. */
static int NO_INLINE gather_row_songs(int extra, const struct tagentry *row,
                                      struct gather_key **keys)
{
    struct tagcache_search tcs;
    char buf[TAGCACHE_BUFSZ];
    return gather_songs(tc, extra, row->extraseek, row_artist(row), NULL, keys,
                        &tcs, buf, true);
}

/* Makes those songs the list until reset_tc_to_prev(): the list the row opens
   if it is of songs, as Songs in Music's menu, as is; otherwise, below Music's
   menu, all songs found, the list at its level. All Songs takes the artist's
   row a level up, as its own list has them, top rows included. False for
   none. */
static bool goto_all_songs(void)
{
    const int level = tc->dirlevel;
    if (tc->currtable == TABLE_ROOT)
    {
        /* a section of Music's menu: its list, if of songs */
        tagtree_enter(tc, false);
        if (tc->dirlevel != level + 1 || tagtree_load(tc) < 0
            || tc->dirlevel != level + 1 || tc->filesindir <= 0)
            return false;
        const struct tagentry *first =
            tagtree_get_entry(tc, tc->special_entry_count);
        return first && first->newtable == TABLE_PLAYTRACK;
    }
    if (tc->currtable != TABLE_NAVIBROWSE || !csi)
        return false;
    const struct tagentry *row = tagtree_get_entry(tc, tc->selected_item);
    if (!row || row->customaction != ONPLAY_NO_CUSTOMACTION)
        return false;
    const int extra = tc->currextra;
    /* All Songs: as its list has them, in its Sort By order */
    if (row->newtable == TABLE_ALLSUBENTRIES)
    {
        const int count = make_all_songs(tc, extra - 1, false);
        kept_hash = 0;
        if (count <= tc->special_entry_count)
            return false;
        tc->filesindir = tc->dirlength = count;
        return true;
    }
    if (row->newtable != TABLE_NAVIBROWSE)
        return false;

    tree_lock_cache(tc);
    struct gather_key *keys;
    const int n = gather_row_songs(extra, row, &keys);
    struct tagentry *entries = get_entries(tc);
    for (int i = 0; i < n; i++)
    {
        const int32_t idx = keys[i].idx;
        entries[i] = (struct tagentry){
            .name = "", .newtable = TABLE_PLAYTRACK, .extraseek = idx,
            .customaction = ONPLAY_NO_CUSTOMACTION, .album_name = NULL
        };
    }
    tree_unlock_cache(tc);
    if (n <= 0)
        return false;
    current_offset = 0;
    current_entry_count = n;
    tc->filesindir = tc->dirlength = n;
    tc->special_entry_count = 0;
    tc->dirfull = false;
    entries_years = false;
    entries_tracks = 0;
    entries_groups = 0;
    entries_sections = false;
    entries_untagged = -1;
    entries_initials = INITIALS_NONE;
    album_view.songs = 0;
    kept_hash = 0;
    return true;
}

/* True if two gathered song keys are of one album. */
static bool same_album(const struct gather_key *a, const struct gather_key *b)
{
    return a->group == b->group && a->date == b->date && a->album == b->album;
}

/* Moves each year's albums with one song here, its singles, after its other
   albums, in order, through tmp with room for as many keys. Songs without an
   album are not singles, whether one or many. */
static void singles_last(struct gather_key *keys, int n, struct gather_key *tmp)
{
    for (int start = 0, end; start < n; start = end)
    {
        for (end = start + 1; end < n && keys[end].group == keys[start].group
                              && key_year(keys[end].date)
                                 == key_year(keys[start].date); end++)
            ;
        int kept = start, singles = 0;
        for (int a = start, b; a < end; a = b)
        {
            for (b = a + 1; b < end && keys[b].album == keys[a].album; b++)
                ;
            if (b - a == 1 && keys[a].date != KEY_LAST)
                tmp[singles++] = keys[a];
            else
            {
                memmove(&keys[kept], &keys[a], (b - a) * sizeof(*keys));
                kept += b - a;
            }
        }
        memcpy(&keys[kept], tmp, singles * sizeof(*keys));
    }
}

/* Returns the number of an album's discs if each song has one and there are
   two or more, as its songs go by them; else 0. */
static int album_discs(const struct gather_key *keys, int n)
{
    long disc = 0;
    int discs = 0;
    for (int i = 0; i < n; i++)
    {
        const long d = tagcache_sort_key(keys[i].idx, tag_discnumber);
        if (d <= 0 || d < disc)
            return 0;
        if (d != disc)
            discs++;
        disc = d;
    }
    return discs >= 2 ? discs : 0;
}

/* Makes All Songs' bars by album for its songs' rows from first on: one over
   each album's songs ("2009 · The Fame"), or over each disc's for two or more
   discs; one over a year's singles after its albums; one over the songs
   without an album, last. Album names go in the names' room from *used on,
   which moves past them. -1 if not all fit, and then there are none; none
   without the database in RAM, which holds the song numbers. */
static int album_groups(struct tree_context *c, struct tagcache_search *tcs,
                        const struct gather_key *keys, int n, int first,
                        long *used)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tagcache_is_in_ram())
#endif
        return 0;
    char *names = core_get_data(c->cache.name_buffer_handle);
    int groups = 0;
    bool singles = false; /* the year's singles' bar is made */
    for (int start = 0, end; start < n; start = end)
    {
        for (end = start + 1; end < n && same_album(&keys[end], &keys[start]);
             end++)
            ;
        const bool unknown = keys[start].date == KEY_LAST;
        const bool single = !unknown && end - start == 1;
        const int year = key_year(keys[start].date);
        const bool same_year = start > 0
                               && keys[start - 1].group == keys[start].group
                               && key_year(keys[start - 1].date) == year;
        if (single && singles && same_year)
            continue;
        singles = single;
        struct song_group bar = {
            .row = first + start, .album = unknown ? GROUP_UNKNOWN : GROUP_SINGLES,
            .year = MAX(year, 0),
            .disc = 0
        };
        int discs = 0;
        if (!unknown && !single)
        {
            char *name = &names[*used];
            const long room = c->cache.name_buffer_size - *used
                              - (groups + 1) * (long)sizeof(bar);
            if (room <= 1
                || !tagcache_retrieve(tcs, keys[start].idx, tag_album, name, room))
                return -1;
            bar.album = *used;
            *used += strlen(name) + 1;
            discs = album_discs(&keys[start], end - start);
        }
        for (int i = start; i < end; i++)
        {
            /* a disc's first song */
            const long disc = discs ? tagcache_sort_key(keys[i].idx,
                                                        tag_discnumber) : 0;
            if (i > start && disc == bar.disc)
                continue;
            bar.row = first + i;
            bar.disc = disc;
            if (!add_group(c, *used, &groups, &bar))
                return -1;
        }
    }
    return groups;
}

/* Makes All Songs: the songs of the artist's row at search level extra, as
   gather_songs() finds them, in its Sort By order, each by title alone as in
   an album, a song without one by its file name. By album, with numbers as
   the songs go album by album and album_groups()'s bars from the discs in RAM;
   by name, A to Z as in Songs, without either. Entered past the artist's
   albums, two levels down, or played from its row there. */
static int make_all_songs(struct tree_context *c, int extra, bool init)
{
    if (extra < 0)
        return -1;
    tree_lock_cache(c);
    struct gather_key *keys;
    bool left = false;
    /* gathered through the search and buffer used here after it */
    struct tagcache_search tcs;
    char buf[TAGCACHE_BUFSZ];
    const int n = gather_songs(c, extra, csi->result_seek[extra],
                               csi->result_artist[extra], init ? &left : NULL,
                               &keys, &tcs, buf, false);
    if (n < 0 || !tagcache_search(&tcs, tag_title))
    {
        tree_unlock_cache(c);
        return -1;
    }
    const bool by_name = global_settings.all_songs_sort != 0;
    const int first = 0;
    struct tagentry *entries = get_entries(c);
    char *names = core_get_data(c->cache.name_buffer_handle);
    long used = 0;
    int groups = 0;
    if (by_name)
    {
        /* By title place, as Songs, from the database in RAM, or else by
           name, except too many to sort, which stay in database order:
           without RAM every key is 0, so this sorts them by entry. */
        if (song_places_known() || n > TAGTREE_SORT_MAX)
        {
            for (int i = 0; i < n; i++)
            {
                keys[i].group = keys[i].date = keys[i].album = 0;
                keys[i].order = tagcache_sort_key(keys[i].idx, tag_title);
            }
            qsort(keys, n, sizeof(*keys), cmp_gather_key);
        }
        for (int i = 0; i < n; i++)
            keys[i].order = 0;
    }
    else
    {
        /* the singles, through the names' room: twice the keys' size for
           each of the most songs there are */
        singles_last(keys, n, (struct gather_key *)names);
        /* Each album's numbers, as its own list has them, in its songs' keys
           in place of their order, which is sorted by. None for an album whose
           songs do not each have their own place, for the songs without an
           album (last, from any album), or for an album of one song here. */
        for (int start = 0, end; start < n; start = end)
        {
            long disc = 0, track = 0;
            bool numbered = keys[start].date != KEY_LAST;
            for (end = start; end < n && same_album(&keys[end], &keys[start]);
                 end++)
            {
                numbered = numbered && album_goes_on(keys[end].idx, &disc, &track);
                keys[end].order = track;
            }
            numbered = numbered && end - start > 1;
            for (int i = start; !numbered && i < end; i++)
                keys[i].order = 0;
        }
        groups = album_groups(c, &tcs, keys, n, first, &used);
        /* none rather than some: the names' room is for the songs' names */
        if (groups < 0)
        {
            groups = 0;
            used = 0;
        }
    }
    /* In the names' room up to the bars, 80 bytes for each of the most
       songs: a row past it, needing titles twice the usual length, gets no
       name rather than the list losing rows. */
    const long room = c->cache.name_buffer_size
                      - groups * (long)sizeof(struct song_group);
    int digits = 0;
    for (int i = 0; i < n; i++)
    {
        const int32_t idx = keys[i].idx;
        const long track = keys[i].order;
        const char *name = buf;
        if (!tagcache_retrieve(&tcs, idx, tag_title, buf, sizeof(buf))
            || (!strcmp(buf, UNTAGGED)
                && !song_file_name(&tcs, idx, buf, sizeof(buf))))
            name = untagged_name(tag_title);
        const long len = strlen(name) + 1;
        char *row_name = "";
        if (used + len <= room)
        {
            row_name = memcpy(&names[used], name, len);
            used += len;
        }
        struct tagentry *entry = &entries[first + i];
        *entry = (struct tagentry){
            .name = row_name, .newtable = TABLE_PLAYTRACK, .extraseek = idx,
            .customaction = ONPLAY_NO_CUSTOMACTION
        };
        digits = MAX(digits, keep_lead(entry, track));
    }
    tagcache_search_finish(&tcs);
    if (by_name && !song_places_known() && n <= TAGTREE_SORT_MAX)
    {
        sort_by_place = false;
        qsort_fn = sortkey_compare_n;
        qsort(&entries[first], n, sizeof(*entries), compare);
    }
    tree_unlock_cache(c);

    current_offset = 0;
    current_entry_count = first + n;
    c->special_entry_count = first;
    c->dirfull = false;
    entries_tracks = digits;
    entries_groups = groups;
    entries_sections = groups > 0;
    entries_sort = LIST_SORT_ALL_SONGS;
    entries_untagged = -1;
    /* by name: by title places, or else by name, as they could be sorted */
    entries_initials_tag = tag_title;
    entries_initials = !by_name ? INITIALS_NONE
                       : song_places_known() ? INITIALS_BY_PLACE
                       : n <= TAGTREE_SORT_MAX ? INITIALS_BY_NAME : INITIALS_NONE;
    album_view.songs = 0;
    /* searched by the clauses of all its levels, titles shown without a
       format (group 0) */
    entries_of_stats = list_of_stats(0, tag_title, csi->tagorder_count - 1);
    entries_whole = !left;
    return first + n;
}

static void reset_tc_to_prev(int dirlevel, int selected_item)
{
    while (tc->dirlevel > dirlevel)
        tagtree_exit(tc, false);
    tc->selected_item = selected_item;
    tagtree_load(tc);
}

static bool tagtree_insert_selection(int position, bool queue,
                                     const char* playlist, bool new_playlist)
{
    char buf[MAX_PATH];
    int dirlevel = tc->dirlevel;
    int selected_item = tc->selected_item;
    int newtable;
    int ret;

    show_search_progress(
#ifdef HAVE_DISK_STORAGE
        storage_disk_is_active()
#else
        true
#endif
        , 0, 0, 0);

    const struct tagentry *entry = tagtree_get_entry(tc, tc->selected_item);
    if (!entry)
        return false;
    newtable = entry->newtable;

    if (newtable == TABLE_PLAYTRACK) /* Insert a single track? */
    {
        if (tagtree_get_filename(tc, buf, sizeof buf) < 0)
            return false;

        if (!playlist)
            playlist_insert_track(NULL, buf, position, queue, true);
        else
            catalog_insert_into(playlist, new_playlist, buf, FILE_ATTR_AUDIO);

        return true;
    }

    ret = goto_all_songs();
    if (ret)
    {
        if (tc->filesindir <= 0)
            splash(HZ, ID2P(LANG_END_PLAYLIST));
        else if (!insert_all_playlist(tc, playlist, new_playlist, position, queue,
                                      NULL))
            splash(HZ*2, ID2P(LANG_FAILED));
    }

    reset_tc_to_prev(dirlevel, selected_item);
    return ret;
}

/* Execute action_cb for all entries of the current table's
 * selected item, handing over each entry's filename in the
 * callback function parameter. Parameter will be NULL for
 * entries whose filename couldn't be retrieved.
 */
bool tagtree_entries_iterate(struct tagcache_search *tcs,
                             bool (*action_cb)(const char *file_name),
                             char* buf, size_t buf_sz)
{
    int i, n;
    unsigned long last_tick;
    int ret = true;
    int dirlevel = tc->dirlevel;
    int selected_item = tc->selected_item;

    cpu_boost(true);
    if (!goto_all_songs())
        ret = false;
    else if (tagcache_search(tcs, tag_filename))
    {
        last_tick = current_tick + HZ/2;
        splash_progress_set_delay(HZ / 2); /* wait 1/2 sec before progress */
        /* the songs, past any top rows */
        const int first = tc->special_entry_count;
        n = tc->filesindir - first;
        for (i = 0; i < n; i++)
        {
            /* (voiced) */
            splash_progress(i, n, "%s", str(LANG_WAIT));
            if (TIME_AFTER(current_tick, last_tick + HZ/4))
            {
                if (action_userabort(TIMEOUT_NOBLOCK))
                    break;
                last_tick = current_tick;
            }

            const struct tagentry *entry = tagtree_get_entry(tc, first + i);
            if (!entry
                || !action_cb(tagcache_retrieve(tcs, entry->extraseek,
                                                tcs->type, buf, buf_sz)
                              ? buf : NULL))
            {
                ret = false;
                break;
            }
            yield();
        }

        tagcache_search_finish(tcs);
    }
    else
    {
        splash(HZ, ID2P(LANG_TAGCACHE_BUSY));
        ret = false;
    }
    reset_tc_to_prev(dirlevel, selected_item);
    cpu_boost(false);
    return ret;
}

/* Try to return first subentry's filename for current selection
 */
bool tagtree_get_subentry_filename(char *buf, size_t bufsize)
{
    int ret = true;
    int dirlevel = tc->dirlevel;
    int selected_item = tc->selected_item;
    const struct tagentry *entry = tagtree_get_entry(tc, tc->selected_item);
    if (!entry || !goto_allsubentries(entry->newtable)
        || tagtree_get_filename(tc, buf, bufsize) < 0)
        ret = false;

    reset_tc_to_prev(dirlevel, selected_item);
    return ret;
}

/* Shuffle Songs' bar split by step, tuned on the iPod Video: the database
   pass up to SHUFFLE_PASS_TO; closing the file, its index and the list made
   from it; then the shuffle, which has no progress of its own, up to
   SHUFFLE_SPREAD_TO, and the start after it. */
#define SHUFFLE_PASS_TO   32
#define SHUFFLE_CLOSE_TO  46
#define SHUFFLE_INDEX_TO  53
#define SHUFFLE_MADE_TO   55
#define SHUFFLE_SPREAD_TO 98

/* Returns true to stop on Menu on Shuffling Songs' screen. Reads actions only
   once the screen shows, at most every HZ/4 from *asked, or at once for asked
   NULL: over the main menu a read action would redraw the theme's skin. USB
   and other work-starting events stay queued for after the screen
   (action_userabort_busy()), as this pass holds the disk and its file open. */
static bool shuffle_left(long *asked)
{
    if (!smart_making_shown())
        return false;
    if (asked)
    {
        if (!TIME_AFTER(current_tick, *asked + HZ / 4))
            return false;
        *asked = current_tick;
    }
    return action_userabort_busy();
}

/* Plays all songs but podcasts and audiobooks in random order, as Shuffle
   Songs in a stock iPod's main menu; a random selection fills the playlist
   when there are more. If it takes long, Shuffling Songs (or Albums) shows
   with the selection's count; Menu stops it before anything plays, the
   previous list staying current. False if nothing was played. */
bool tagtree_shuffle_songs(bool albums)
{
    struct tagcache_search tcs;
    struct playlist_writer writer;
    char buf[MAX_PATH];
    const int max = playlist_get_current()->max_playlist_size;
    const int count = tagcache_get_song_count(); /* -1 until counted */
    int added = 0;

    if (!tagcache_is_usable() || !tagcache_search(&tcs, tag_filename))
    {
        splash(HZ, ID2P(LANG_TAGCACHE_BUSY));
        return false;
    }

    /* more songs than the playlist holds: how many play, under the bar */
    char line[64] = "";
    if (count > max)
        snprintf(line, sizeof(line), str(LANG_PLAYING_SONGS_OF), max, count);
    smart_making_begin_as(str(albums ? LANG_SHUFFLING_ALBUMS
                                     : LANG_SHUFFLING_SONGS), line);
    smart_making_span(0, SHUFFLE_PASS_TO);
    /* as when a list plays: the music before stops at once, without the
       fade */
    audio_stop_for_other_music();
    char file[MAX_PATH];
    const int slot = tagtree_free_slot(0, file, sizeof(file));
    const char *name = tagtree_playlist_names[slot];
    bool ok = playlist_writer_open(&writer, file, true, max);
    /* The open takes the plugin buffer, which holds the songs' places at its
       end (written_offsets); once another user takes it, they may be
       overwritten. */
    const unsigned int gen = plugin_buffer_gen();
    /* Finder's Skip When Shuffling, looked up by path only if some music
       song has it, as the lookups are slow. The podcasts and audiobooks
       iTunes sets it on are left out by kind, known while the database is
       in RAM. */
    const bool skips = !tagcache_kinds_known()
                       || itunesdb_music_flagged(ITUNESDB_SKIP_SHUFFLE);
    const int entries = tagcache_entry_count();
    long asked = current_tick;
    bool left = false;
    int seen = 0, entries_read = 0;
    while (ok && added < max && tagcache_get_next(&tcs, buf, sizeof buf))
    {
        /* counted by entries read, whether taken or not */
        if ((++entries_read & 63) == 0)
        {
            yield();
            smart_making_at(100 * entries_read / MAX(entries, entries_read));
            if (shuffle_left(&asked))
            {
                left = true;
                break;
            }
        }
        /* a removed file's entry, or a podcast or book, which the count
           also leaves out */
        if (!buf[0] || tagcache_track_kind(tcs.idx_id) != 0)
            continue;
        /* selection sampling: each remaining song gets picked with the
           chance there are slots left for it */
        int i = seen++;
        if (count > max && i < count && rand() % (count - i) >= max - added)
            continue;
        if (skips && (itunesdb_track_flags(buf) & ITUNESDB_SKIP_SHUFFLE))
            continue;
        writer.entry = tcs.idx_id;
        ok = playlist_writer_add(&writer, buf);
        added++;
    }
    tagcache_search_finish(&tcs);
    /* left: nothing more written, the slot's earlier file kept */
    if (left)
        writer.ok = false;
    smart_making_span(SHUFFLE_PASS_TO, SHUFFLE_CLOSE_TO);
    ok = playlist_writer_close(&writer) && ok;
    smart_making_span(SHUFFLE_CLOSE_TO, SHUFFLE_INDEX_TO);
    /* the songs' entries, by which Shuffle Albums reads their keys */
    if (ok && added > 0)
        save_slot_index(slot, 0, added);

    /* Menu's last chance, the previous list still current */
    if (ok && added > 0 && shuffle_left(NULL))
        left = true;
    bool made = ok && added > 0 && !left;
    if (made)
    {
        smart_making_span(SHUFFLE_INDEX_TO, SHUFFLE_MADE_TO);
        /* From the songs' places as written, as a list's play does, without
           reading the file back; from the file without them, or if their
           buffer was taken since. */
        made = ((written_offsets && plugin_buffer_gen() == gen
                 && playlist_create_indexed(TAGTREE_PLAYLIST_DIR, name,
                                            written_offsets,
                                            written_count) == 0)
                || playlist_create(TAGTREE_PLAYLIST_DIR, name) == 0)
               && playlist_amount() > 0;
    }
    if (made)
    {
        /* The setting is what plays: Songs or Albums from here on. Except
           Albums, which shuffles these songs too, stays for Shuffle Songs. */
        if (albums)
            global_settings.playlist_shuffle = SHUFFLE_ALBUMS;
        else if (global_settings.playlist_shuffle != SHUFFLE_EXCEPT_ALBUMS)
            global_settings.playlist_shuffle = SHUFFLE_SONGS;
        settings_save();
        iap_on_shuffle_state(global_settings.playlist_shuffle);
        smart_making_span(SHUFFLE_MADE_TO, SHUFFLE_SPREAD_TO);
        playlist_shuffle(current_tick, -1);
        smart_making_at(100);
        playlist_start(0, 0, 0);
    }
    /* logged in health.log as a list made, unless Menu stopped it */
    smart_making_end(left ? NULL
                     : albums ? "shuffle albums' list" : "shuffle songs' list");
    return made;
}

/* Marks a step of tagtree_play_mix() after the writing, which has no
   progress of its own, as done: progress is reported again as the writing
   ended, so its screen (Making Mix's arrows) goes on. */
static void play_mix_step(void (*progress)(int done, int total), int count)
{
    if (progress)
        progress(count, count);
}

int tagtree_play_mix(const uint32_t *songs, int count, size_t skip,
                     void (*progress)(int done, int total))
{
    struct tagcache_search tcs;
    struct playlist_writer writer;
    char path[MAX_PATH], file[MAX_PATH];
    const int max = playlist_get_current()->max_playlist_size;
    if (count <= 0 || !tagcache_is_usable()
        || !tagcache_search(&tcs, tag_filename))
        return PLAY_MIX_NOT_WRITTEN;
    cpu_boost(true);
    /* the slot the playing list is not in: music plays on while it is
       written */
    const int slot = tagtree_free_slot(0, file, sizeof(file));
    writer_skip = skip;
    bool ok = playlist_writer_open(&writer, file, true, MIN(count, max));
    writer_skip = 0;
    int added = 0;
    for (int i = 0; ok && i < count && added < max; i++)
    {
        if ((i & 63) == 63)
        {
            yield();
            if (progress)
                progress(i, count);
        }
        /* as Shuffle Songs: none Finder skips when shuffling */
        if (!tagcache_retrieve(&tcs, songs[i], tag_filename, path, sizeof(path))
            || !path[0] || (itunesdb_track_flags(path) & ITUNESDB_SKIP_SHUFFLE))
            continue;
        writer.entry = songs[i];
        ok = playlist_writer_add(&writer, path);
        added++;
    }
    tagcache_search_finish(&tcs);
    ok = playlist_writer_close(&writer) && ok;
    if (!ok || added == 0)
    {
        cpu_boost(false);
        return ok ? PLAY_MIX_NO_SONGS : PLAY_MIX_NOT_WRITTEN;
    }
    play_mix_step(progress, count);
    /* The songs' entries, by which the shuffle's spread reads their artists;
       of no list, so no list's play takes it for its own. */
    save_slot_index(slot, 0, added);
    play_mix_step(progress, count);
    /* as when playing a list, once it can be played */
    if (audio_status() & AUDIO_STATUS_PLAY)
    {
        audio_stop();
        play_mix_step(progress, count);
    }
    const char *name = tagtree_playlist_names[slot];
    ok = (written_offsets
          ? playlist_create_indexed(TAGTREE_PLAYLIST_DIR, name,
                                    written_offsets, written_count)
          : playlist_create(TAGTREE_PLAYLIST_DIR, name)) == 0
         && playlist_amount() > 0;
    play_mix_step(progress, count);
    cpu_boost(false);
    return ok ? PLAY_MIX_OK : PLAY_MIX_NOT_MADE;
}

int tagtree_write_mix(int32_t *songs, int count, int keep, char *block,
                      size_t size, uint32_t *offsets, char *file,
                      size_t file_size, void (*progress)(int done, int total))
{
    struct tagcache_search tcs;
    struct playlist_writer writer;
    char path[MAX_PATH];
    if (count <= 0 || !tagcache_is_usable()
        || !tagcache_search(&tcs, tag_filename))
        return -1;
    cpu_boost(true);
    const int slot = tagtree_free_slot(0, file, file_size);
    writer_room.buf = block;
    writer_room.size = size;
    writer_room.offsets = offsets;
    writer_room.ids = songs;
    writer_room.max = count;
    bool ok = playlist_writer_open(&writer, file, true, count);
    writer_room.buf = NULL;
    int added = 0;
    for (int i = 0; ok && i < count; i++)
    {
        if ((i & 63) == 63)
        {
            yield();
            if (progress)
                progress(i, count);
        }
        /* As Shuffle Songs, none Finder skips when shuffling, except keep.
           Each entry goes into songs at the song's place, never after the
           entry read next. */
        if (!tagcache_retrieve(&tcs, songs[i], tag_filename, path, sizeof(path))
            || !path[0]
            || (i != keep
                && (itunesdb_track_flags(path) & ITUNESDB_SKIP_SHUFFLE)))
            continue;
        writer.entry = songs[i];
        ok = playlist_writer_add(&writer, path);
        added++;
    }
    tagcache_search_finish(&tcs);
    ok = playlist_writer_close(&writer) && ok && writer.count == added;
    if (ok && added > 0)
        save_slot_index(slot, 0, added);
    /* none of them read again: they are the caller's */
    written_offsets = NULL;
    cpu_boost(false);
    return ok ? added : -1;
}

bool tagtree_current_playlist_insert(int position, bool queue)
{
    return tagtree_insert_selection(position, queue, NULL, false);
}


int tagtree_add_to_playlist(const char* playlist, bool new_playlist)
{
    if (!new_playlist)
        tagtree_load(tc); /* because display_playlists was called */
    return tagtree_insert_selection(0, false, playlist, new_playlist) ? 0 : -1;
}

/* Adds the selection's songs to the end of a playlist file. */
bool tagtree_add_to_file(const char *file)
{
    return tagtree_insert_selection(0, false, file, false);
}

/* Reloads the selection's list as it was before the catalogue, browsed to
   pick a playlist, took the list's buffer. */
void tagtree_reload_after_browse(void)
{
    tagtree_load(tc);
}

bool tagtree_selected_song_file(char *buf, int size)
{
    const struct tagentry *entry = tc && tc->dirlength > 0
        ? tagtree_get_entry(tc, tc->selected_item) : NULL;
    if (entry && entry->newtable == TABLE_PLAYTRACK
        && tagtree_get_filename(tc, buf, size) >= 0)
        return true;
    buf[0] = '\0';
    return false;
}

/* True in Music's own list, whose rows are its sections: none adds a song. */
bool tagtree_at_top(void)
{
    return tc && tc->dirlevel == 0;
}

/* Returns which list this is from how it is searched for: the rows chosen on
   the way there (seeks, and the album artists of split albums and artists);
   with by_order, also its song order. Hashing its songs would load them all. */
static uint32_t list_hash(int table, int extra, const struct search_instruction *si,
                          const int *seeks, const int *artists, bool by_order)
{
    uint32_t id = 2166136261u;
#define LIST_ID_ADD(value) id = (id ^ (uint32_t)(value)) * 16777619u
    LIST_ID_ADD(table);
    LIST_ID_ADD(extra);
    /* All Songs in its albums' order: by year if the table was made at start,
       else by name with numbers in names. Otherwise a saved playlist of the
       other order would play other songs than the rows chosen. */
    if (table == TABLE_ALLSUBENTRIES && by_order)
    {
        LIST_ID_ADD(album_years_ready());
        LIST_ID_ADD(global_settings.interpret_numbers);
        LIST_ID_ADD(global_settings.all_songs_sort); /* its Sort By */
    }
    /* and Songs sorted other than by name, as the lists' size allowed; by
       name keeps the plain id */
    if (table == TABLE_NAVIBROWSE && by_order && extra == 0 && is_songs(si)
        && songs_order() != SONGS_BY_NAME)
    {
        LIST_ID_ADD(songs_order());
        LIST_ID_ADD(tree_get_context()->cache.max_entries);
    }
    /* a show's episodes by date: not the id of a playlist written by disc
       and track */
    if (by_order && show_episodes(si, table, extra))
    {
        LIST_ID_ADD(0x45504953u); /* "EPIS" */
        LIST_ID_ADD(tree_get_context()->cache.max_entries);
    }
    /* music only: not the id of a file written with every track */
    if (music_only(si))
        LIST_ID_ADD(0x4d555349u); /* "MUSI" */
    /* And the compilations as they are, which an import changes without a
       commit: in Compilations, Artists without them, and a name's row of them
       (ARTIST_COMPILATIONS). A library with none keeps its ids. */
    if ((is_compilations(si) || artists_solo(si) || is_albums(si))
        && tagcache_compilations_hash())
    {
        LIST_ID_ADD(artists_solo(si) ? 0x534f4c4fu /* "SOLO" */ : 0);
        LIST_ID_ADD(tagcache_compilations_hash());
    }
    LIST_ID_ADD(si->tagorder_count);
    for (int i = 0; i < si->tagorder_count; i++)
    {
        LIST_ID_ADD(si->tagorder[i]);
        LIST_ID_ADD(si->format_id[i]);
        /* what was chosen on the way here */
        if (i < extra)
            LIST_ID_ADD(seeks[i]);
        if (i < extra && artists[i] != -1)
            LIST_ID_ADD(artists[i]);
        for (int j = 0; j < si->clause_count[i]; j++)
        {
            const struct tagcache_search_clause *clause = si->clause[i][j];
            LIST_ID_ADD(clause->tag);
            LIST_ID_ADD(clause->type);
            LIST_ID_ADD(clause->numeric);
            LIST_ID_ADD(clause->numeric_data);
            for (const char *p = clause->str; p && *p; p++)
                LIST_ID_ADD(*p);
        }
    }
#undef LIST_ID_ADD
    return id;
}

static uint32_t tagtree_list_id(int table, int extra,
                                const struct search_instruction *si)
{
    return list_hash(table, extra, si, si->result_seek, si->result_artist, true);
}

static bool tagtree_list_is_all_songs(void)
{
    return is_songs(csi);
}

/* Writes the slot's index for the file just written, so it need not be
   written again. id 0: the file is no list's and the index holds only its
   songs' entries, for a shuffle by albums. */
static void save_slot_index(int slot, uint32_t id, uint32_t entries)
{
    if (!written_offsets)
        return;
    struct tagtree_list_header h = {
        TAGTREE_LIST_MAGIC, tagcache_get_commitid(), entries, id, written_count
    };
    /* remade with its list (FW_CACHE) */
    struct fw w;
    const size_t size = written_count * sizeof(uint32_t);
    const bool whole = fw_open(&w, tagtree_list_index_names[slot], FW_CACHE,
                               NULL, 0)
                       && fw_put(&w, &h, sizeof(h))
                       && fw_put(&w, written_offsets, size)
                       && fw_put(&w, written_ids, size);
    if (fw_close(&w, whole))
    {
        slot_lists[slot].id = id;
        slot_lists[slot].commitid = h.commitid;
    }
    else /* the earlier index is of the earlier list: remove it */
        remove(tagtree_list_index_names[slot]);
}

static void tagtree_save_list_index(const struct tree_context *c, int slot,
                                    uint32_t id)
{
    save_slot_index(slot, id, c->filesindir - c->special_entry_count);
}

/* Returns the place of the row's track in the current playlist if that is
   the list's file in this slot as loaded and it is not to be shuffled
   (shuffles); else -1. */
static int tagtree_place_playing(int slot, int fd,
                                 const struct tagtree_list_header *h, int row,
                                 bool shuffles)
{
    uint32_t seek;
    if (shuffles
        || h->count != h->entries || row < 0 || row >= (int)h->count
        || lseek(fd, sizeof(*h) + row * sizeof(seek), SEEK_SET) < 0
        || read(fd, &seek, sizeof(seek)) != sizeof(seek))
        return -1;
    return playlist_place_of(TAGTREE_PLAYLIST_DIR, tagtree_playlist_names[slot],
                             h->count, seek);
}

/* The file of the list last loaded as the current playlist, or empty. */
static char loaded_file[MAX_PATH];

/* Makes the list the current playlist with its row at *start_index, from the
   file written for it before or one written now. If that list already plays
   unshuffled, it goes on to the row's track there and *start_index becomes
   that place. */
static int tagtree_load_list(struct tree_context *c, int *start_index)
{
    struct tagtree_list_header h;
    loaded_file[0] = '\0';
    const uint32_t id = tagtree_list_id(c->currtable, c->currextra, csi);
    const int32_t commitid = tagcache_get_commitid();

    for (int i = 0; i < TAGTREE_SLOTS; i++)
    {
        int fd = open(tagtree_list_index_names[i], O_RDONLY);
        if (fd < 0)
            continue;
        bool same = read(fd, &h, sizeof(h)) == sizeof(h)
            && h.magic == TAGTREE_LIST_MAGIC && h.commitid == commitid
            && h.entries == (uint32_t)(c->filesindir - c->special_entry_count)
            && h.id == id;
        if (same)
        {
            const int place = tagtree_place_playing(i, fd, &h, *start_index,
                                            playlist_shuffles(album_list(c)));
            if (place >= 0)
            {
                close(fd);
                *start_index = place;
                snprintf(loaded_file, sizeof(loaded_file), "%s/%s",
                         TAGTREE_PLAYLIST_DIR, tagtree_playlist_names[i]);
                return 0;
            }
            same = lseek(fd, sizeof(h), SEEK_SET) == sizeof(h)
                && playlist_create_from_index(TAGTREE_PLAYLIST_DIR,
                                              tagtree_playlist_names[i], fd,
                                              h.count) == 0;
        }
        close(fd);
        if (same)
        {
            snprintf(loaded_file, sizeof(loaded_file), "%s/%s",
                     TAGTREE_PLAYLIST_DIR, tagtree_playlist_names[i]);
            return 0;
        }
    }

    char file[MAX_PATH];
    int slot = tagtree_free_slot(tagtree_list_is_all_songs()
                                 ? TAGTREE_SLOT_SONGS : 0, file, sizeof(file));
    const char *name = tagtree_playlist_names[slot];
    if (!insert_all_playlist(c, file, true, PLAYLIST_INSERT_LAST, false,
                             NULL))
        return -2;

    tagtree_save_list_index(c, slot, id);
    if ((!written_offsets
         || playlist_create_indexed(TAGTREE_PLAYLIST_DIR, name, written_offsets,
                                    written_count) < 0)
        && playlist_create(TAGTREE_PLAYLIST_DIR, name) < 0)
    {
        logf("Failed creating playlist\n");
        return -1;
    }
    strmemccpy(loaded_file, file, sizeof(loaded_file));
    return 0;
}

/* Returns the search of Songs in Music's menu, if it has one. */
static struct search_instruction *tagtree_all_songs(void)
{
    if (!tagnavi_loaded || rootmenu < 0 || !menus[rootmenu]
        || !tagcache_is_usable())
        return NULL;

    const struct menu_root *root = menus[rootmenu];
    for (int i = 0; i < root->itemcount; i++)
    {
        struct search_instruction *si = &root->items[i]->si;
        if (root->items[i]->type == menu_next && si->tagorder_count == 1
            && si->tagorder[0] == tag_title && si->clause_count[0] == 0)
            return si;
    }
    return NULL;
}

/* Returns the slot of that list's playlist written for this database, its
   index open past the header; -1 without one. */
static int tagtree_songs_slot(const struct search_instruction *songs,
                              struct tagtree_list_header *h, int *fd)
{
    const uint32_t id = tagtree_list_id(TABLE_NAVIBROWSE, 0, songs);
    for (int i = TAGTREE_SLOT_SONGS; i < TAGTREE_SLOTS; i++)
    {
        *fd = open(tagtree_list_index_names[i], O_RDONLY);
        if (*fd < 0)
            continue;
        if (read(*fd, h, sizeof(*h)) == sizeof(*h)
            && h->magic == TAGTREE_LIST_MAGIC && h->id == id
            && h->commitid == tagcache_get_commitid())
            return i;
        close(*fd);
    }
    return -1;
}

/* What a song played within Songs is looked for in: its list's index or its
   playlist's text. */
static int32_t find_block[1024];

/* Returns a song's place in a list's playlist from the database entries its
   index holds after the places, written with it at the import: four bytes per
   song, at the playlist's path position. fd is the index, read past its
   header. -1 if the entry is not known in RAM, not there, or the line at its
   place is not the path; then the entry is found by its path's hash. */
static int tagtree_find_in_index(int fd, const struct tagtree_list_header *h,
                                 const char *file, const char *path)
{
    const long entry = tagcache_find_entry(path);
    const size_t len = strlen(path);
    if (entry < 0 || len >= sizeof(find_block)
        || lseek(fd, sizeof(*h) + (off_t)h->count * sizeof(uint32_t),
                 SEEK_SET) < 0)
        return -1;

    int place = -1;
    for (uint32_t done = 0; place < 0 && done < h->count; )
    {
        const uint32_t n = MIN(h->count - done, ARRAYLEN(find_block));
        const ssize_t want = n * sizeof(*find_block);
        if (read(fd, find_block, want) != want)
            return -1;
        for (uint32_t i = 0; i < n; i++)
        {
            if (find_block[i] == entry)
            {
                place = done + i;
                break;
            }
        }
        done += n;
    }

    uint32_t seek;
    if (place < 0
        || lseek(fd, sizeof(*h) + (off_t)place * sizeof(seek), SEEK_SET) < 0
        || read(fd, &seek, sizeof(seek)) != sizeof(seek))
        return -1;
    const int pfd = open(file, O_RDONLY);
    if (pfd < 0)
        return -1;
    char * const line = (char *)find_block;
    const bool same = lseek(pfd, seek, SEEK_SET) == (off_t)seek
        && read(pfd, line, len + 1) == (ssize_t)(len + 1)
        && !memcmp(line, path, len) && line[len] == '\n';
    close(pfd);
    return same ? place : -1;
}

/* Returns a line's place in a playlist file, -1 if absent. */
static int tagtree_find_in_playlist(const char *file, const char *line)
{
    char * const block = (char *)find_block;
    const size_t size = sizeof(find_block);
    const size_t len = strlen(line);
    size_t have = 0;
    int number = 0;
    int result = -1;
    int fd = open_utf8(file, O_RDONLY);
    if (fd < 0)
        return -1;

    while (result < 0)
    {
        ssize_t got = read(fd, block + have, size - have);
        if (got <= 0)
            break;
        have += got;
        char *start = block, *end = block + have, *nl;
        while ((nl = memchr(start, '\n', end - start)) != NULL)
        {
            if ((size_t)(nl - start) == len && !memcmp(start, line, len))
            {
                result = number;
                break;
            }
            number++;
            start = nl + 1;
        }
        have = end - start;
        memmove(block, start, have);
        /* longer than any line should be */
        if (have == size)
            break;
    }
    close(fd);
    return result;
}

/* Plays this song within Songs from the playlist made for it at the import.
   False if there is none or the song is not in it. Needs no buffer but its
   own, so a plugin may call it. */
bool tagtree_play_song_in_library(const char *path)
{
    struct tagtree_list_header h;
    char file[MAX_PATH];
    int fd;
    const struct search_instruction *songs = tagtree_all_songs();
    if (!songs)
        return false;
    int slot = tagtree_songs_slot(songs, &h, &fd);
    if (slot < 0)
        return false;

    cpu_boost(true);
    snprintf(file, sizeof(file), "%s/%s", TAGTREE_PLAYLIST_DIR,
             tagtree_playlist_names[slot]);
    /* the index's entries are a few times fewer bytes than the playlist's
       text up to the song */
    int index = tagtree_find_in_index(fd, &h, file, path);
    if (index < 0)
        index = tagtree_find_in_playlist(file, path);
    bool ok = index >= 0 && index < (int)h.count
              && lseek(fd, sizeof(h), SEEK_SET) == sizeof(h);
    if (ok)
    {
        /* as when playing a list: at once, without the fade */
        if (audio_status() & AUDIO_STATUS_PLAY)
            audio_stop_at_once();
        ok = playlist_create_from_index(TAGTREE_PLAYLIST_DIR,
                                        tagtree_playlist_names[slot], fd,
                                        h.count) == 0;
    }
    close(fd);
    if (ok)
    {
        if (global_settings.playlist_shuffle)
        {
            index = playlist_shuffle(0, index);
            if (!global_settings.play_selected)
                index = 0;
        }
        playlist_start(index, 0, 0);
        tagtree_note_queue(file, h.id);
    }
    cpu_boost(false);
    return ok;
}

/* True if a library file of this size fits beside what an update keeps. */
static bool library_file_room(unsigned long bytes)
{
    sector_t free_kb = 0;
    volume_size(IF_MV(0,) NULL, &free_kb);
    return free_kb >= bytes / 1024 + 1 + tagcache_caches_floor_kb();
}

/* True if Songs' orders do not match the library and have room; without room
   they wait silently, as the playlist does. */
static bool songs_orders_stale(void)
{
    struct songs_orders_header h;
    if (!songs_sortable() || tagcache_get_song_count() == 0)
        return false;
    const int fd = songs_orders_open(&h);
    if (fd >= 0)
    {
        close(fd);
        return false;
    }
    return library_file_room(sizeof(h) + SONGS_ORDERS * tagcache_entry_count()
                                         * sizeof(struct song_place));
}

/* Every entry's key for a shuffle by albums (struct album_key), kept in a file
   so the shuffle reads a song's key instead of finding it by path. Updating
   Library writes it; without it, or with one of another database state, the
   shuffle makes each song's key itself. */
#define ALBUM_KEYS_FILE    ROCKBOX_DIR "/album_keys.dat"
#define ALBUM_KEYS_MAGIC   0x4b415752 /* "RWAK" */
/* Raise with tagcache_album_key()'s keys or the file's layout. */
#define ALBUM_KEYS_VERSION 1
struct album_keys_header {
    uint32_t magic, version;
    int32_t commitid;
    /* Keys after this; 0 when the entries' keys are not their files'. */
    uint32_t entries;
    uint32_t inputs;    /* tagcache_album_keys_inputs() */
    uint32_t sum;       /* over the keys */
    uint32_t unused[2];
};

/* True if the file's header is of the database as it is now. */
static bool album_keys_current(const struct album_keys_header *h, off_t size)
{
    uint32_t inputs;
    if (h->magic != ALBUM_KEYS_MAGIC || h->version != ALBUM_KEYS_VERSION
        || h->commitid != tagcache_get_commitid()
        || size != (off_t)(sizeof(*h) + h->entries * sizeof(struct album_key)))
        return false;
    if (!tagcache_album_keys_inputs(&inputs))
        return h->entries == 0 && tagcache_finds_entries();
    return h->entries == (uint32_t)tagcache_entry_count() && h->inputs == inputs;
}

int tagtree_album_keys_read(void *buf, size_t size, struct album_key **keys)
{
    struct album_keys_header *h = buf;
    const int fd = size >= sizeof(*h) ? open(ALBUM_KEYS_FILE, O_RDONLY) : -1;
    if (fd < 0)
        return -1;
    const off_t whole = ffilesize(fd);
    bool ok = whole > (off_t)sizeof(*h) && (off_t)size >= whole
              && read(fd, buf, whole) == whole && album_keys_current(h, whole);
    close(fd);
    /* A file that claims this database but is not whole is removed, for the
       next Updating Library to write again. */
    if (ok && words_hash(h + 1, whole - sizeof(*h), HASH_START) != h->sum)
    {
        remove(ALBUM_KEYS_FILE);
        ok = false;
    }
    *keys = (struct album_key *)(h + 1);
    return ok ? (int)h->entries : -1;
}

/* True if the keys' file does not match the library and has room; without
   room it waits silently. */
static bool album_keys_stale(void)
{
    struct album_keys_header h;
    const int fd = open(ALBUM_KEYS_FILE, O_RDONLY);
    const bool current = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                         && album_keys_current(&h, ffilesize(fd));
    if (fd >= 0)
        close(fd);
    return !current && tagcache_finds_entries()
           && library_file_room(sizeof(h) + tagcache_entry_count()
                                            * sizeof(struct album_key));
}

/* At Updating Library, whole or not at all (whole_file_open()). Where the
   entries' keys are not their files', only the header is written, saying so
   for this database, so it is not retried at each boot. */
static void album_keys_write(void)
{
    struct album_keys_header h = {
        .magic = ALBUM_KEYS_MAGIC, .version = ALBUM_KEYS_VERSION,
        .commitid = tagcache_get_commitid(), .sum = HASH_START,
    };
    size_t size;
    struct album_key *keys = plugin_get_buffer(&size);
    const int room = size / sizeof(*keys);
    if (!keys || room <= 0 || !tagcache_finds_entries())
        return;
    /* Commits held off for the yields between the keys' pieces, and so the
       file is of the database its header names. */
    const bool held = tagcache_hold();
    const int entries = tagcache_album_keys_inputs(&h.inputs)
                        ? tagcache_entry_count() : 0;
    const int fd = whole_file_open(ALBUM_KEYS_FILE);
    if (fd < 0)
    {
        if (held)
            tagcache_release();
        return;
    }
    /* the header again at the end, with the keys' sum */
    bool ok = write(fd, &h, sizeof(h)) == sizeof(h);
    for (int first = 0; first < entries && ok; )
    {
        /* as much as the room takes, in pieces with a yield after each */
        int n = 0;
        while (n < room && first + n < entries)
        {
            const int got = tagcache_album_keys(first + n, keys + n,
                                                MIN(2048, room - n));
            if (got <= 0)
                break;
            n += got;
            if (held)
                yield();
        }
        const ssize_t bytes = n * sizeof(*keys);
        ok = n > 0 && write(fd, keys, bytes) == bytes;
        if (ok)
            h.sum = words_hash(keys, bytes, h.sum);
        first += n;
    }
    h.entries = entries;
    ok = ok && lseek(fd, 0, SEEK_SET) == 0
         && write(fd, &h, sizeof(h)) == sizeof(h);
    whole_file_close(fd, ALBUM_KEYS_FILE, ok);
    if (held)
        tagcache_release();
}

/* At Updating Library: makes Songs by name, sorts it into each order in turn
   and writes the places. Where the sort has no room, only the header, saying
   so for this library and lists' size, so it is not retried at each boot.
   Whole or not at all (whole_file_open()); the list is not kept. */
static void songs_orders_write(struct tree_context *c)
{
    songs_orders_keys = NULL;
    songs_for_orders = true;
    const int count = retrieve_entries(c, 0, true);
    songs_for_orders = false;
    kept_hash = 0;
    if (count > 0 && entries_whole)
        songs_orders_put(c, songs_orders_keys);
}

/* Loads songs_orders_put()'s hints: the current orders' file before it is
   remade, and the by-name entries it belongs to as the Songs index of the same
   database has them, in its own order or one of these; then each entry's row
   in the by-name list e of n now. In the plugin buffer, free at Updating
   Library. False without them, or if those entries are not of the orders'
   list (by their rows' hash). The sort proves what a hint gives
   (songs_order_from_hint()). */
static bool songs_hint_load(struct songs_hint hint[SONGS_ORDERS],
                            const struct tagentry *e, int n)
{
    struct songs_orders_header h;
    size_t room = 0;
    unsigned char *buf = plugin_is_running() ? NULL : plugin_get_buffer(&room);
    const int fd = buf ? open(SONGS_ORDERS_FILE, O_RDONLY) : -1;
    if (fd < 0)
        return false;
    const int entries = tagcache_entry_count();
    bool ok = read(fd, &h, sizeof(h)) == sizeof(h)
        && h.magic == SONGS_ORDERS_MAGIC && h.version == SONGS_ORDERS_VERSION
        && h.songs > 0 && h.songs <= SONGS_SORT_MAX && entries > 0
        && ffilesize(fd) == (off_t)(sizeof(h) + SONGS_ORDERS * h.songs
                                                * sizeof(struct song_place));
    const int m = ok ? (int)h.songs : 0;
    /* the old orders, the index's entries, them by name, the entries' rows,
       then the sort's room and bits */
    struct song_place *old = (struct song_place *)buf;
    int32_t *listed = (int32_t *)(old + SONGS_ORDERS * m);
    int32_t *ids = listed + m;
    uint32_t *row_of = (uint32_t *)(ids + m);
    uint32_t *more = row_of + entries;
    uint8_t *seen = (uint8_t *)(more + n);
    const ssize_t places = SONGS_ORDERS * m * sizeof(*old);
    ok = ok && seen + (n + 7) / 8 <= buf + room
         && read(fd, old, places) == places;
    close(fd);
    /* the Songs index of that database, with as many songs */
    bool listed_ok = false;
    for (int slot = TAGTREE_SLOT_SONGS;
         slot < TAGTREE_SLOTS && ok && !listed_ok; slot++)
    {
        struct tagtree_list_header lh;
        const int ifd = open(tagtree_list_index_names[slot], O_RDONLY);
        if (ifd < 0)
            continue;
        listed_ok = read(ifd, &lh, sizeof(lh)) == sizeof(lh)
            && lh.magic == TAGTREE_LIST_MAGIC && lh.commitid == h.commitid
            && lh.count == (uint32_t)m && lh.entries == (uint32_t)m
            && lseek(ifd, sizeof(lh) + m * sizeof(uint32_t), SEEK_SET) >= 0
            && read(ifd, listed, m * sizeof(*listed))
               == (ssize_t)(m * sizeof(*listed));
        close(ifd);
    }
    ok = ok && listed_ok;
    /* by name, or in one of the orders, as Sort By had it */
    bool by_name = false;
    for (int order = -1; order < SONGS_ORDERS && ok && !by_name; order++)
    {
        if (order < 0)
            memcpy(ids, listed, m * sizeof(*ids));
        else
        {
            memset(ids, 0xff, m * sizeof(*ids));
            for (int k = 0; k < m; k++)
            {
                const uint32_t from = old[order * m + k].from;
                if (from < (uint32_t)m)
                    ids[from] = listed[k];
            }
        }
        uint32_t hash = HASH_START;
        for (int k = 0; k < m; k++)
            hash = (hash ^ (uint32_t)ids[k]) * 16777619;
        by_name = hash == h.rows_hash;
    }
    if (!by_name)
        return false;
    memset(row_of, 0xff, entries * sizeof(*row_of));
    for (int i = 0; i < n; i++)
    {
        const int32_t id = e[i].extraseek;
        if (id >= 0 && id < entries)
            row_of[id] = i;
    }
    for (int order = 0; order < SONGS_ORDERS; order++)
        hint[order] = (struct songs_hint){
            old + order * m, ids, m, row_of, entries, more, seen
        };
    return true;
}

/* Writes the orders' file of the tree's by-name list, as found, with the
   sort's room for its songs; or only the header without it. */
static void songs_orders_file(struct tree_context *c, struct song_key *keys)
{
    struct songs_inputs in;
    if (!songs_inputs(&in))
        return;
    const int n = keys ? current_entry_count - c->special_entry_count : 0;
    /* the orders made before, read before they are remade */
    struct songs_hint hint[SONGS_ORDERS];
    const bool hinted = n > 0
        && songs_hint_load(hint, get_entries(c) + c->special_entry_count, n);
    struct songs_orders_header h = {
        .magic = SONGS_ORDERS_MAGIC, .version = SONGS_ORDERS_VERSION,
        .commitid = tagcache_get_commitid(), .room = c->cache.max_entries,
        .songs = n, .songs_hash = in.songs, .albums_hash = in.albums,
        .rows_hash = songs_rows_hash(get_entries(c) + c->special_entry_count, n),
    };
    const ssize_t size = n * sizeof(struct song_place);
    const int fd = whole_file_open(SONGS_ORDERS_FILE);
    if (fd < 0)
        return;
    /* the header again at the end, with the places' sums */
    bool ok = write(fd, &h, sizeof(h)) == sizeof(h);
    for (int i = 0; i < SONGS_ORDERS && n && ok; i++)
    {
        const struct song_place *rows =
            songs_order_sort(c, SONGS_BY_ARTIST + i, keys,
                             hinted ? &hint[i] : NULL);
        h.sum[i] = words_hash(rows, size, HASH_START);
        ok = write(fd, rows, size) == size;
    }
    ok = ok && lseek(fd, 0, SEEK_SET) == 0
         && write(fd, &h, sizeof(h)) == sizeof(h);
    whole_file_close(fd, SONGS_ORDERS_FILE, ok);
}

/* Holds commits off for the sorts' yields (songs_order_sort()) and so the
   file is of the database its header names. During a commit, which takes the
   memory the inputs are read from, there is nothing to write. */
static void songs_orders_put(struct tree_context *c, struct song_key *keys)
{
    if (!tagcache_hold())
        return;
    songs_orders_file(c, keys);
    tagcache_release();
}

/* At Updating Library: writes Songs' orders so the list opens without
   sorting, Songs' playlist so playing one of its songs starts at once, and
   the keys a shuffle by albums uses. */
void tagtree_prepare_songs(void)
{
    struct tree_context *c = tree_get_context();
    struct search_instruction *songs = tagtree_all_songs();
    if (!songs)
        return;
    /* Held still until all is restored, with no yield before: songs and the
       browser's csi kept here point into it, and what follows yields to
       threads whose allocations would move it. */
    core_pin(tagtree_handle);

    /* as the browser has it for that list, restored after */
    struct search_instruction *old_csi = csi;
    const int table = c->currtable, extra = c->currextra;
    const int files = c->filesindir, length = c->dirlength;
    const int dirs = c->dirsindir, special = c->special_entry_count;
    csi = songs;
    c->currtable = TABLE_NAVIBROWSE;
    c->currextra = 0;
    tc = c;
    /* as Music's menu enters it, or the list kept here would not be found */
    for (int i = 0; i < MAX_TAGS; i++)
        songs->result_artist[i] = -1;

    const uint32_t id = tagtree_list_id(c->currtable, c->currextra, csi);
    struct tagtree_list_header h;
    int fd;
    bool ready = tagtree_songs_slot(songs, &h, &fd) >= 0;
    if (ready)
        close(fd);
    const bool orders = songs_orders_stale();
    const bool keys = album_keys_stale();

    if (!ready || orders || keys)
    {
        tree_lock_cache(c);
        core_pin(tagtree_handle);
        cpu_boost(true);
        list_on_boot_screen = true;
        library_update_songs_progress(0, 0);
        /* before the playlist's writer takes the plugin buffer */
        if (keys)
            album_keys_write();
        /* The orders first, for the list to be sorted by Sort By from them:
           written as the one search finds the list, or only the header where
           make_entries() did not (no room for the sort, or Songs without
           Sort By). */
        int count = 0;
        if (!ready)
        {
            songs_orders_with_list = orders;
            count = retrieve_entries(c, 0, true);
            if (songs_orders_with_list && count > 0 && entries_whole)
                songs_orders_put(c, NULL);
            songs_orders_with_list = false;
        }
        else if (orders)
            songs_orders_write(c);
        /* a part of the list, left by a press or held event, would pass
           for all of it */
        if (count > 0 && entries_whole)
        {
            char file[MAX_PATH];
            int slot = tagtree_free_slot(TAGTREE_SLOT_SONGS, file, sizeof(file));
            c->filesindir = c->dirlength = count;
            if (insert_all_playlist(c, file, true, PLAYLIST_INSERT_LAST, false,
                                    NULL))
                tagtree_save_list_index(c, slot, id);
        }
        /* and Songs opens with it at once */
        if (count > 0 && entries_whole)
            keep_list(c, count);
        else
            kept_hash = 0;
        list_on_boot_screen = false;
        cpu_boost(false);
        core_unpin(tagtree_handle);
        tree_unlock_cache(c);
    }

    csi = old_csi;
    c->currtable = table;
    c->currextra = extra;
    c->filesindir = files;
    c->dirlength = length;
    c->dirsindir = dirs;
    c->special_entry_count = special;
    core_unpin(tagtree_handle);
}

bool tagtree_songs_prepared(void)
{
    struct search_instruction *songs = tagtree_all_songs();
    struct tagtree_list_header h;
    int fd;
    if (!songs || tagtree_songs_slot(songs, &h, &fd) < 0)
        return false;
    close(fd);
    return true;
}

/* True if Songs' playlist and index fit beside what the library's next update
   keeps; its paths are no longer than their tag file. */
static bool songs_playlist_room(void)
{
    char file[MAX_PATH];
    snprintf(file, sizeof(file), "%s/database_%d.tcd",
             tagcache_get_stat()->db_path, tag_filename);
    const int fd = open(file, O_RDONLY);
    if (fd < 0)
        return false;
    const off_t paths = ffilesize(fd);
    close(fd);
    return paths >= 0
           && library_file_room(paths + tagcache_entry_count() * sizeof(uint32_t));
}

/* Without room the playlist waits for a song to be played, silently: a
   failed write asked at every boot would raise Not Enough Space each time.
   Not without the database in RAM, as Songs from disk takes minutes. */
bool tagtree_songs_stale(void)
{
    return song_places_known() && tagcache_get_song_count() != 0
           && tagtree_all_songs()
           && ((!tagtree_songs_prepared() && songs_playlist_room())
               || songs_orders_stale() || album_keys_stale());
}

/* play_gathered: the songs goto_all_songs() gathered under a row are played,
   for Play on a row none of whose lists has them all (a genre of several
   artists, or an artist or composer with too many for All Songs) in Music's
   lists or Search (play_row_gathered()). They play from a playlist of no
   list, not one with the rows' list id, by which another of its rows would
   find these songs again. play_whole: Play on a row, not a chosen song; with
   Shuffle on it starts at any of them, as on a stock iPod. */
static bool play_gathered, play_whole;

static int tagtree_play_folder(struct tree_context* c)
{
    logf( "%s", __func__);
    /* of the songs past the top rows, as insert_all_playlist() */
    int start_index = c->selected_item - c->special_entry_count;
    /* A song of them, the chosen one or else the first, in the entries
       read; whether its album is a show's or a book's in their lists. */
    const struct tagentry *song =
        tagtree_get_entry(c, MAX(c->selected_item, c->special_entry_count));
    const int32_t song_idx = song && song->newtable == TABLE_PLAYTRACK
                             ? song->extraseek : -1;
    /* Now Playing takes up to a second to come: the slide into it waits that
       long. */
    transition_wait(HZ);

    /* The playing music would change anyway; stopped first, it does not
       take turns with building the playlist. */
    if (audio_status() & AUDIO_STATUS_PLAY)
        audio_stop_at_once();

    int n = c->filesindir - c->special_entry_count;
    loaded_file[0] = '\0';
    if (n <= playlist_get_current()->max_playlist_size && !play_gathered)
    {
        int result = tagtree_load_list(c, &start_index);
        if (result < 0)
            return result;
    }
    else if (playlist_create(NULL, NULL) < 0)
    {
        logf("Failed creating playlist\n");
        return -1;
    }
    else
    {
        /* the song chosen among those taken, if not all are, and its place */
        int keep = start_index;
        playing_all = true;
        const bool inserted = insert_all_playlist(c, NULL, false,
                                                  PLAYLIST_INSERT_LAST, false,
                                                  &keep);
        playing_all = false;
        if (!inserted)
            return -2;
        if (keep >= 0)
            start_index = keep;
        else if (n > playlist_get_current()->max_playlist_size)
        {
            /* not read: near it in the songs taken */
            int percentage_start_index = 100 * start_index / n;
            start_index = percentage_start_index * playlist_get_current()->amount / 100;
        }
    }

    /* An album's own list of songs is an album played as one, which Except
       Albums plays in order, as Cover Flow's album; a show's episodes and a
       book's parts in order whatever Shuffle is; a song chosen goes first, as
       Play Selected First sets. */
    const bool album = album_list(c) && !play_gathered;
    playlist_mark_album(album);
    /* The list the music is now from, for its speaker icon. If it is a show's
       or book's own, which the iPod's Shuffle row leaves in order
       (tagtree_queue_in_order()), it is marked so for an accessory's Shuffle,
       whose thread cannot ask the lists. */
    const uint32_t list_id = loaded_file[0]
                             ? tagtree_list_id(c->currtable, c->currextra, csi)
                             : 0;
    playlist_mark_in_order(list_in_order(song_idx, &list_id));
    if (playlist_shuffles(album)
        && !in_section(LANG_PODCASTS) && !in_section(LANG_AUDIOBOOKS))
    {
        start_index = playlist_shuffle(0, play_whole ? -1 : start_index);
        if (!global_settings.play_selected || play_whole)
            start_index = 0;
    }

    playlist_start(start_index, 0, 0);
    tagtree_note_queue(loaded_file, list_id);
    if (kept_hash) /* the playlist made from it is current */
        keep_list(c, kept_count);
    return 0;
}

/* True if Play on this row plays it, as on a stock iPod (Apple's guide:
   "select it and press Play/Pause"): a song, and a book's Resume or Listen
   Again, as Select there; a row of songs (album, artist, genre, show, book).
   Not Music's own rows, nor the playing song of this list, where Play pauses
   and resumes as anywhere. */
bool tagtree_row_plays(struct tree_context *c, int row)
{
    if (!c || c->currtable == TABLE_ROOT || !csi || row < 0
        || row >= c->filesindir)
        return false;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry)
        return false;
    const long playing = gui_synclist_song_playing();
    if (entry->customaction == ONPLAY_CUSTOMACTION_BOOK_RESUME)
    {
        const int part = tagtree_book_resume_row(c);
        return part >= 0 && !tagtree_row_is_playing(c, part, playing);
    }
    if (entry->customaction != ONPLAY_NO_CUSTOMACTION)
        return false;
    switch (entry->newtable)
    {
        case TABLE_PLAYTRACK:
            return !tagtree_row_is_playing(c, row, playing);
        case TABLE_NAVIBROWSE:
        case TABLE_ALLSUBENTRIES:
        case TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS:
            return entry->extraseek != -1; /* not <Random>'s */
        default:
            return false;
    }
}

/* In the list a row of songs just opened, plays those songs as Select does
   from the row that has them all, entered as by hand: the book part to go on
   with, All Songs over a person's albums, the first song, or a one-row list's
   row. Returns 2 (to Now Playing) if they play, 0 if not, -1 if no row has
   them all, as among a genre's artists. */
static int play_list_opened(struct tree_context *c)
{
    for (int level = c->dirlevel; level < MAX_DIR_LEVELS; level++)
    {
        const int first = c->special_entry_count;
        if (c->filesindir <= first)
            return 0;
        int row = tagtree_book_resume_row(c);
        for (int i = 0; row < 0 && i < first; i++)
        {
            const struct tagentry *entry = tagtree_get_entry(c, i);
            if (entry && entry->newtable == TABLE_ALLSUBENTRIES)
                row = i;
        }
        const struct tagentry *entry = tagtree_get_entry(c, first);
        if (row < 0 && entry && (entry->newtable == TABLE_PLAYTRACK
                                 || c->filesindir == first + 1))
            row = first;
        if (row < 0)
            return -1;
        c->selected_item = row;
        entry = tagtree_get_entry(c, row);
        if (!entry)
            return 0;
        if (entry->newtable == TABLE_PLAYTRACK)
            return tagtree_enter(c, false) == 2 ? 2 : 0;
        tagtree_enter(c, false);
        if (c->dirlevel != level + 1 || tagtree_load(c) < 0
            || c->dirlevel != level + 1)
            return 0;
    }
    return 0;
}

/* Plays the songs under the selected row, gathered as Play Next gathers them
   (goto_all_songs()), from a playlist of their own; 2 if they play. */
static int play_row_gathered(struct tree_context *c)
{
    int rc = 0;
    if (!warn_on_pl_erase() || !goto_all_songs())
        return 0;
    c->selected_item = 0;
    play_gathered = true;
    cpu_boost(true);
    if (tagtree_play_folder(c) >= 0)
        rc = 2;
    cpu_boost(false);
    play_gathered = false;
    return rc;
}

/* As reset_tc_to_prev(), without loading the list: Now Playing comes next,
   and the browser reloads it as it opens (rockbox_browse()). */
static void levels_back(struct tree_context *c, int dirlevel, int selected_item)
{
    while (c->dirlevel > dirlevel)
        tagtree_exit(c, false);
    c->selected_item = selected_item;
}

/* Plays the selected row, one tagtree_row_plays() accepts: a song as Select;
   a row of songs as Select on the row of them all in the list it opens, or
   else its gathered songs, from the first or, with Shuffle on, from any
   (play_whole). The lists stay as they were: Menu over Now Playing returns
   here, Playing From goes to the list opened (played_place). Returns 2 (to
   Now Playing) if the music plays. */
int tagtree_play_row(struct tree_context *c)
{
    const int dirlevel = c->dirlevel;
    const int row = c->selected_item;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry)
        return 0;
    /* a book's Resume or Listen Again is already its part's row here, as
       for Select (dirbrowse()) */
    if (entry->newtable == TABLE_PLAYTRACK)
        return tagtree_enter(c, true);
    if (global_settings.party_mode && audio_status())
    {
        splash(HZ, ID2P(LANG_PARTY_MODE));
        return 0;
    }

    int rc = -1;
    play_whole = true;
    tagtree_enter(c, false);
    if (c->dirlevel == dirlevel + 1 && tagtree_load(c) >= 0
        && c->dirlevel == dirlevel + 1)
        rc = play_list_opened(c);
    if (rc == 2)
    {
        /* where Playing From goes: the list played from */
        place_save(&played_place, c->dirlevel, c->selected_item);
        played_starts = playlist_start_count();
    }
    if (rc < 0)
    {
        /* No row of its lists has them all: play from its own row, the list
           reloaded, unless that load fell back to Music's own menu, whose
           rows are not the row's (tagtree_load()). */
        reset_tc_to_prev(dirlevel, row);
        rc = c->dirlevel == dirlevel && c->currtable != TABLE_ROOT ?
             play_row_gathered(c) : 0;
    }
    play_whole = false;
    if (rc == 2)
        levels_back(c, dirlevel, row);
    else
        reset_tc_to_prev(dirlevel, row);
    return rc;
}

/* Play on an album or artist found by Search (tag_album, or the artists'
   tag): as Play on its row in Albums or Artists, the lists left as they were.
   True if the music plays. */
bool tagtree_play_found(int tag, const char *name, int32_t artist,
                        int *dirlevel, int *selected_item)
{
    struct tree_context *c = tree_get_context();
    if (global_settings.party_mode && audio_status())
    {
        splash(HZ, ID2P(LANG_PARTY_MODE));
        return false;
    }
    if (!(tag == tag_album ? tagtree_go_to_album(name, artist, dirlevel,
                                                 selected_item)
                           : tagtree_go_to_name(tag, name, dirlevel,
                                                selected_item)))
        return false;
    /* in the list its row opens, as go_to_row() leaves it */
    const int opened = c->dirlevel;
    play_whole = true;
    int rc = play_list_opened(c);
    int from_row = c->selected_item;
    if (rc < 0)
    {
        /* from its row, in the list a level up */
        while (c->dirlevel >= opened)
            tagtree_exit(c, false);
        c->selected_item = from_row = selected_item_history[c->dirlevel];
        rc = tagtree_load(c) >= 0 && c->dirlevel == opened - 1 ?
             play_row_gathered(c) : 0;
    }
    play_whole = false;
    /* The place it was started from, as Search's own rows have none: the
       list opened, as after Select on the album and that song (root_menu.c
       go_to_asked()), where Playing From goes; for gathered songs, the found
       artist's row, as for Music's rows (tagtree_play_row()). */
    if (rc == 2)
        tagtree_save_place(c->dirlevel, from_row);
    tagtree_end_go_to(true, dirlevel, selected_item);
    return rc == 2;
}

static struct tagentry* tagtree_get_entry(struct tree_context *c, int id)
{
    struct tagentry *entry;
    int realid = id - current_offset;

    if (c->currtable == TABLE_ROOT)
        return &root_entries[MAX(0, MIN(id, TAGMENU_MAX_ITEMS - 1))];

    /* Load the next chunk if necessary. */
    if (realid >= current_entry_count || realid < 0)
    {
        cpu_boost(true);
        if (retrieve_entries(c, MAX(0, id - (current_entry_count / 2)),
                             false) < 0)
        {
            logf("retrieve failed");
            cpu_boost(false);
            return NULL;
        }
        realid = id - current_offset;
        cpu_boost(false);
    }

    entry = get_entries(c);
    return &entry[realid];
}

/* A name in a list drawn like settings, with bars among its rows: a tab in
   it would cut it there. */
static void tabs_to_spaces(struct tree_context *c, char *name)
{
    if (!tagtree_group_count(c))
        return;
    for (char *tab = strchr(name, '\t'); tab; tab = strchr(tab, '\t'))
        *tab = ' ';
}

char* tagtree_get_entry_name(struct tree_context *c, int id,
                                    char* buf, size_t bufsize)
{
    struct tagentry *entry = tagtree_get_entry(c, id);
    if (!entry)
        return NULL;

    /* a book in one file: its row is Play, Resume or Listen Again */
    if (c->currtable != TABLE_ROOT && entries_parts.parts == 1
        && id == c->special_entry_count)
    {
        strmemccpy(buf, str(entries_parts.current >= 0 ? LANG_BOOKMARK_CONTEXT_RESUME
                            : entries_parts.finished ? LANG_LISTEN_AGAIN
                            : LANG_PLAY), bufsize);
        return buf;
    }

    unsigned char *name = entry->name;

    int lang_id = P2ID(name);
    logf("%s: '%s' id: %d\n", __func__,
         P2STR(name), lang_id);
    if (lang_id >= 0)
    {
        strmemccpy(buf,P2STR(name), bufsize);
        return entry->name;
    }

    strmemccpy(buf, entry->name, bufsize);
    tabs_to_spaces(c, buf);
    return buf;
}


char *tagtree_get_title(struct tree_context* c)
{
    switch (c->currtable)
    {
        case TABLE_ROOT:
            logf("%s (ROOT) %s", __func__,  P2STR(menu->title));
            return P2STR(menu->title);

        case TABLE_NAVIBROWSE:
        case TABLE_ALLSUBENTRIES:
        case TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS:
        {
            logf("%s (NAVI/ALLSUB) idx: %d %s", __func__,
                 c->currextra, current_title[c->currextra]);
            /* the level of the row the title names: All Songs takes the
               artist's, past its albums */
            const int named = c->currextra
                              - (c->currtable == TABLE_ALLSUBENTRIES ? 2 : 1);
            if (named >= 0 && !strcmp(current_title[c->currextra], UNTAGGED))
                return (char *)untagged_name(csi->tagorder[named]);
            return current_title[c->currextra];
        }
    }

    return "?";
}

/* Returns the setting holding the list's order, chosen by Sort By in the
   held-Select menu; NULL for a list without one. */
int *tagtree_sort_setting(struct tree_context *c)
{
    if (c->currtable == TABLE_ROOT)
        return NULL;
    switch (entries_sort)
    {
        case LIST_SORT_ALBUMS:    return &global_settings.albums_sort;
        case LIST_SORT_SONGS:     return &global_settings.songs_sort;
        case LIST_SORT_SHOWS:     return &global_settings.podcasts_sort;
        case LIST_SORT_PERSONS:   return &global_settings.artist_albums_sort;
        case LIST_SORT_ALL_SONGS: return &global_settings.all_songs_sort;
        default:                  return NULL;
    }
}

/* Returns that value as Sort By's row shows it. */
const char *tagtree_sort_value(struct tree_context *c)
{
    static const int songs_values[] = {
        [SONGS_BY_NAME] = LANG_SORT_NAME, [SONGS_BY_ARTIST] = LANG_SORT_ARTIST,
        [SONGS_BY_ALBUM] = LANG_SORT_ALBUM, [SONGS_BY_YEAR] = LANG_SORT_YEAR,
    };
    static const int albums_values[] = {
        [ALBUMS_BY_YEAR] = LANG_SORT_YEAR, [ALBUMS_BY_NAME] = LANG_SORT_NAME,
        [ALBUMS_BY_ARTIST] = LANG_SORT_ARTIST,
    };
    (void)c;
    switch (entries_sort)
    {
        case LIST_SORT_ALBUMS:
            return str(albums_values[albums_setting()]);
        case LIST_SORT_SONGS:
            return str(songs_values[songs_setting()]);
        case LIST_SORT_SHOWS:
            return str(shows_by_newest() ? LANG_SORT_NEWEST_EPISODE : LANG_SORT_A_Z);
        case LIST_SORT_PERSONS:
            return str(persons_by_name() ? LANG_SORT_NAME : LANG_SORT_YEAR);
        case LIST_SORT_ALL_SONGS:
            return str(global_settings.all_songs_sort ? LANG_SORT_NAME : LANG_SORT_ALBUM);
        default:
            return "";
    }
}

bool tagtree_row_has_children(struct tree_context *c, int row)
{
    /* of the top rows, All Songs is a list of its own */
    if (row < c->special_entry_count)
    {
        const struct tagentry *entry = tagtree_get_entry(c, row);
        return entry && entry->newtable == TABLE_ALLSUBENTRIES;
    }
    return tagtree_get_attr(c) == ATTR_DIRECTORY;
}

int tagtree_lead_digits(struct tree_context *c)
{
    /* Of the list made last, which Music's own menu is not; a year's four
       digits, unless it is below the name. */
    if (c->currtable == TABLE_ROOT || entries_two_lines)
        return 0;
    return entries_years ? 4 : entries_tracks;
}

const unsigned char *tagtree_empty_text(struct tree_context *c)
{
    if (c->currtable == TABLE_ROOT || !csi)
        return NULL;
    if (c->currtable != TABLE_NAVIBROWSE)
        return ID2P(LANG_NO_SONGS);
    if (c->currextra == 0 && section_is(csi, LANG_PODCASTS))
        return ID2P(LANG_NO_PODCASTS);
    if (c->currextra == 0 && section_is(csi, LANG_AUDIOBOOKS))
        return ID2P(LANG_NO_AUDIOBOOKS);
    switch (c->currextra < csi->tagorder_count ? csi->tagorder[c->currextra] : -1)
    {
        case tag_title:
        case tag_virt_basename:
            return ID2P(LANG_NO_SONGS);
        case tag_album:
            return ID2P(LANG_NO_ALBUMS);
        case tag_artist:
        case tag_albumartist:
        case tag_virt_canonicalartist:
            return ID2P(LANG_NO_ARTISTS);
        case tag_genre:
            return ID2P(LANG_NO_GENRES);
        case tag_composer:
            return ID2P(LANG_NO_COMPOSERS);
        default:
            return NULL;
    }
}

/* All Songs' sections in two-line rows for the Classic family
   (ui_theme_classic_family()); other themes keep flat bars over one-line
   rows. */
static bool sections_two_lines(void)
{
    return entries_sections && ui_theme_classic_family();
}

bool tagtree_rows_two_lines(struct tree_context *c)
{
    /* of the list made last, which Music's own menu is not */
    return c->currtable != TABLE_ROOT && (entries_two_lines || sections_two_lines());
}

bool tagtree_sections(struct tree_context *c)
{
    return c->currtable != TABLE_ROOT && entries_sections && entries_groups > 0;
}

bool tagtree_rows_covers(struct tree_context *c)
{
    return tagtree_rows_two_lines(c) && !entries_episodes && list_covers_on();
}

/* Returns an episode's place and state as its row shows them: the database's,
   or begun as it plays. The track is read under its mutex only for the playing
   row; the list knows which that is, once per draw. */
static int episode_state(int32_t idx, long *place)
{
    unsigned long elapsed = 0;
    if (idx >= 0 && gui_synclist_playing() == idx + 1
        && playing_entry(&elapsed) == idx)
    {
        *place = elapsed;
        return EPISODE_STARTED;
    }
    *place = tagcache_track_place(idx);
    return tagcache_episode_state(idx);
}

/* Writes a podcast's or book's time in minutes as every list and Now Playing
   show it: "45 min" under an hour, "6 h 12 min" from one on, "7 h" for whole
   hours. Returns its length. */
static size_t minutes_text(long minutes, char *buf, size_t size)
{
    minutes = MAX(minutes, 1);
    if (minutes < 60)
        return snprintf(buf, size, str(LANG_TIME_MIN), (int)minutes);
    if (minutes % 60 == 0)
        return snprintf(buf, size, str(LANG_TIME_H), (int)(minutes / 60));
    return snprintf(buf, size, str(LANG_TIME_H_MIN), (int)(minutes / 60),
                    (int)(minutes % 60));
}

size_t tagtree_minutes_text(long minutes, char *buf, size_t size)
{
    return minutes_text(minutes, buf, size);
}

const char *tagtree_time_left(unsigned long elapsed, unsigned long length,
                              char *buf, size_t size)
{
    char mins[48];
    if (!length)
        return NULL;
    const unsigned long left = length > elapsed ? length - elapsed : 0;
    minutes_text((left + 59999) / 60000, mins, sizeof(mins));
    snprintf(buf, size, str(LANG_TIME_LEFT), mins);
    return buf;
}

/* Returns "28 min left" for an episode begun, from the database's length;
   NULL without it. */
static const char *left_text(int32_t idx, long place, char *buf, size_t size)
{
    const long length = tagcache_sort_key(idx, tag_length);
    return place > 0 && length > 0 ? tagtree_time_left(place, length, buf, size)
                                   : NULL;
}

/* Writes a date as episode rows show it: "20 May", with the year if it is not
   the clock's ("20 May 2023"); a month and year, or a year alone. Returns its
   length, 0 for none. */
static size_t date_text(long date, char *buf, size_t size)
{
    const int year = date / 10000, month = date / 100 % 100, day = date % 100;
    buf[0] = '\0';
    if (month >= 1 && month <= 12)
    {
        const struct tm *tm = get_time();
        enum date_form form = DATE_DAY_MONTH_YEAR;
        if (!day)
            form = DATE_MONTH_YEAR;
        else if (valid_time(tm) && tm->tm_year + 1900 == year)
            form = DATE_DAY_MONTH;
        return format_date_text(buf, size, form, year, month, day);
    }
    return year > 0 ? snprintf(buf, size, "%d", year) : 0;
}

#ifdef HAVE_VIDEOS_MENU
size_t tagtree_date_text(long date, char *buf, size_t size)
{
    return date_text(date, buf, size);
}
#endif

/* Makes a tag's text plain for a second line: the accent mark becomes space. */
static void plain_text(char *text)
{
    while ((text = strchr(text, SUBLINE_ACCENT_END)))
        *text = ' ';
}

/* Returns a show's second line from the sums kept as the list was made: the
   new count, then the time left of the newest episode begun ("6 new · 13 min
   left"), or else the newest episode's date ("2 new · 9 Nov"); the time left
   alone with none new; or the episode count. */
static const char *show_subline(struct tree_context *c,
                                const struct tagentry *entry, char *buf,
                                size_t size)
{
    const int k = entry->album.year;
    if (k < 0 || k >= entries_shows)
        return NULL;
    const struct show_sums *sums =
        &((const struct show_sums *)song_groups(c))[-1 - k];
    char rest[96];
    long place;
    rest[0] = '\0';
    /* nothing written without a place or a length */
    if (sums->started_idx >= 0
        && episode_state(sums->started_idx, &place) == EPISODE_STARTED)
        left_text(sums->started_idx, place, rest, sizeof(rest));
    if (sums->unplayed > 0)
    {
        if (!rest[0])
            date_text(sums->newest, rest, sizeof(rest));
        const size_t len = snprintf(buf, size, str(LANG_EPISODES_NEW),
                                    (int)sums->unplayed);
        /* the count in blue, as an episode's dot */
        if (len < size)
            snprintf(buf + len, size - len,
                     rest[0] ? "%c \xc2\xb7 %s" : "%c", /* U+00B7 */
                     SUBLINE_ACCENT_END, rest);
        return buf;
    }
    if (rest[0])
    {
        strlcpy(buf, rest, size);
        return buf;
    }
    snprintf(buf, size, plural_str(sums->episodes, LANG_EPISODES_ONE,
                                   LANG_EPISODES_FEW, LANG_EPISODES_MANY),
             (int)sums->episodes);
    return buf;
}

/* Returns a book's second line from its sums: its author, then "6 h 12 min
   left" for one begun whose parts have numbers, "Finished" for one heard to
   the end, or else its length. */
static const char *book_subline(struct tree_context *c,
                                const struct tagentry *entry, char *buf,
                                size_t size)
{
    const int k = entry->album.year;
    if (k < 0 || k >= entries_shows)
        return NULL;
    const struct show_sums *sums =
        &((const struct show_sums *)song_groups(c))[-1 - k];
    char text[64];
    long place;
    text[0] = '\0';
    if (sums->started_idx >= 0)
    {
        if (episode_state(sums->started_idx, &place) == EPISODE_STARTED
            && (sums->key > 0 || sums->episodes == 1))
            tagtree_time_left(sums->before + place, sums->length, text,
                              sizeof(text));
    }
    else if (!sums->unplayed)
        strlcpy(text, str(LANG_BOOK_FINISHED), sizeof(text));
    else
        minutes_text((sums->length + 30000) / 60000, text, sizeof(text));
#ifdef HAVE_TC_RAMCACHE
    if (!tagcache_tag_string(tag_albumartist, sums->albumartist, buf, size))
#endif
        strlcpy(buf, str(LANG_UNKNOWN_AUTHOR), size);
    plain_text(buf);
    const size_t len = strlen(buf);
    if (text[0] && len < size)
        snprintf(buf + len, size - len, " \xc2\xb7 %s", text); /* U+00B7 */
    return buf;
}

/* Writes an episode's line: "28 min left" once begun; else its date and its
   length to the nearest minute ("20 May 2023 · 22 min"), whichever it has.
   From the database in RAM. */
const char *tagtree_track_date(int32_t idx, bool with_length, char *buf,
                               size_t size)
{
    const long length = with_length ? tagcache_sort_key(idx, tag_length) : 0;
    const size_t len = date_text(episode_date(idx), buf, size);
    if (length > 0 && len < size)
    {
        char mins[48];
        minutes_text((length + 30000) / 60000, mins, sizeof(mins));
        snprintf(buf + len, size - len, "%s%s", len ? " \xc2\xb7 " : "",
                 mins); /* U+00B7 */
    }
    return buf[0] ? buf : NULL;
}

static const char *episode_subline(int32_t idx, char *buf, size_t size)
{
    long place;
    if (episode_state(idx, &place) == EPISODE_STARTED
        && left_text(idx, place, buf, size))
        return buf;
    return tagtree_track_date(idx, true, buf, size);
}

/* True if the list with id at list (tagtree_list_id()) is the saved list of
   entry idx's album under Music's section lang, Podcasts or Audiobooks. With
   list NULL, tests the playing music, as started there or resumed after a
   boot, by the queue's list id. */
static bool list_is_of(int lang, int32_t idx, const uint32_t *list)
{
    const int item = tagnavi_loaded && rootmenu >= 0 ? root_item_of(lang) : -1;
    if (item < 0 || idx < 0 || !song_places_known())
        return false;
    const struct search_instruction *si = &menus[rootmenu]->items[item]->si;
    if (si->tagorder_count < 2 || si->tagorder[0] != tag_album
        || si->tagorder[1] != tag_title)
        return false;
    int seeks[MAX_TAGS] = { tagcache_sort_key(idx, tag_album) };
    int artists[MAX_TAGS];
    for (int i = 0; i < MAX_TAGS; i++)
        artists[i] = -1;
    const uint32_t id = list ? *list : tagtree_queue_list();
    return id && id == list_hash(TABLE_NAVIBROWSE, 1, si, seeks, artists,
                                 true);
}

static bool queue_is_list_of(int lang, int32_t idx)
{
    return list_is_of(lang, idx, NULL);
}

/* True if entry idx's show or book has its own list, by the list id at list
   or the queue's (list_is_of()). */
static bool list_in_order(int32_t idx, const uint32_t *list)
{
    return list_is_of(LANG_PODCASTS, idx, list)
           || list_is_of(LANG_AUDIOBOOKS, idx, list);
}

bool tagtree_passes_over(struct tagtree_passing *from, const char *playing,
                         const char *next)
{
    if (global_settings.repeat_mode != REPEAT_OFF
        || !(itunesdb_track_flags(next) & ITUNESDB_PODCAST))
        return false;
    const uint64_t hash = itunesdb_path_hash(playing);
    if (!from->known || from->hash != hash)
    {
        from->known = true;
        from->hash = hash;
        from->podcast = itunesdb_track_flags(playing) & ITUNESDB_PODCAST;
        from->entry = from->podcast ? tagcache_find_entry(playing) : -1;
        from->album = from->entry >= 0
                      ? tagcache_sort_key(from->entry, tag_album) : 0;
        from->listed = -1;
    }
    const long a = from->entry;
    const long b = from->podcast ? tagcache_find_entry(next) : -1;
    if (a < 0 || b < 0 || a == b
        || from->album != tagcache_sort_key(b, tag_album)
        || tagcache_episode_state(b) != EPISODE_PLAYED)
        return false;
    if (from->listed < 0)
        from->listed = queue_is_list_of(LANG_PODCASTS, a);
    return from->listed;
}

bool tagtree_queue_in_order(void)
{
    const struct mp3entry *id3 = audio_current_track();
    return list_in_order(id3 ? id3->tagcache_idx - 1 : -1, NULL);
}

/* Returns the selected row if an episode of the listed show, else NULL. */
static const struct tagentry *selected_episode(void)
{
    struct tree_context *c = tc;
    if (!c || c->currtable == TABLE_ROOT || !entries_episodes || !csi
        || !tagtree_ready() || !tagcache_is_usable()
        || c->selected_item < c->special_entry_count
        || c->selected_item >= c->filesindir)
        return NULL;
    const struct tagentry *entry = tagtree_get_entry(c, c->selected_item);
    return entry && entry->newtable == TABLE_PLAYTRACK ? entry : NULL;
}

int tagtree_row_episode(bool *marked, bool *playing)
{
    const struct tagentry *entry = selected_episode();
    struct tagcache_numbers n;
    long place;
    if (!entry)
        return -1;
    *marked = tagcache_get_numbers(entry->extraseek, &n)
              && tagcache_track_marked(entry->extraseek);
    *playing = playing_entry(NULL) == entry->extraseek;
    return episode_state(entry->extraseek, &place);
}

/* Returns a play's time as a track's end notes it; -1 for none. */
static long play_stamp(void)
{
    long lastplayed = tagcache_increase_serial();
#if CONFIG_RTC
    const long now = mktime(get_time());
    if (lastplayed >= 0 && now > lastplayed)
        lastplayed = now;
#endif
    return lastplayed;
}

bool tagtree_row_mark(bool played)
{
    const struct tagentry *entry = selected_episode();
    struct tagcache_numbers n;
    struct tagcache_search tcs;
    char path[MAX_PATH];
    if (!entry || !tagcache_get_numbers(entry->extraseek, &n)
        || !tagcache_search(&tcs, tag_filename))
        return false;
    const int32_t idx = entry->extraseek;
    const bool found = tagcache_retrieve(&tcs, idx, tcs.type, path, sizeof(path));
    tagcache_search_finish(&tcs);
    if (!found)
        return false;
    /* Finder's episode by its mark alone: a play it did not have would wait
       for a Mac that may never take it. Another row has no mark and is
       played by a play; a Finder song's is sent to the Mac as any is. */
    const bool marked = tagcache_track_marked(idx);
    if (marked ? !tagcache_set_unplayed(idx, path, !played) : !played)
        return false;
    tagcache_update_numeric(idx, tag_lastelapsed, 0);
    tagcache_update_numeric(idx, tag_lastoffset, 0);
    const long stamp = !marked && n.playcount <= 0 ? play_stamp() : -1;
    if (stamp >= 0)
    {
        tagcache_update_numeric(idx, tag_playcount, 1);
        tagcache_update_numeric(idx, tag_lastplayed, stamp);
    }
    return true;
}

/* A deleted episode also leaves the playing queue, as Up Next's Remove takes
   one out, since one already buffered would still play from memory. It is
   looked for in the UNQUEUE_AHEAD tracks after the playing one, wrapping past
   the queue's end; one further on is skipped when it comes, its file gone, as
   is any once the music has stopped. */
#define UNQUEUE_AHEAD 256
static void unqueue(const char *path)
{
    const uint64_t hash = itunesdb_path_hash(path);
    bool removed = false;
    /* One at a time, as the indexes move with each; a few copies at most,
       from Play Next or Play Last. */
    for (int copies = 0; copies < 8 && (audio_status() & AUDIO_STATUS_PLAY);
         copies++)
    {
        const int amount = playlist_amount();
        const int playing = playlist_get_current()->index;
        struct playlist_track_info info;
        int found = -1;
        for (int k = 1; k < amount && k <= UNQUEUE_AHEAD && found < 0; k++)
        {
            const int i = (playing + k) % amount;
            if (playlist_get_track_info(NULL, i, &info) >= 0
                && itunesdb_path_hash(info.filename) == hash)
                found = i;
        }
        if (found < 0 || playlist_delete(NULL, found) < 0)
            break;
        removed = true;
    }
    if (removed)
        playlist_sync(NULL);
}

bool tagtree_row_deletable(void)
{
    const struct tagentry *entry = selected_episode();
    return entry && tagcache_track_deletable(entry->extraseek);
}

int tagtree_row_delete(void)
{
    struct tree_context *c = tc;
    const struct tagentry *entry = selected_episode();
    if (!entry)
        return -1;
    /* its show's only episode: up to Podcasts, where the show is gone too,
       rather than an empty list */
    const bool last = c->filesindir - c->special_entry_count == 1;
    char path[MAX_PATH];
    if (!tagcache_delete_track(entry->extraseek, path, sizeof(path)))
        return 0;
    disk_use_flush(); /* About's count, less the file */
    unqueue(path);
    if (last)
        tagtree_exit(c, true);
    return 1;
}

/* Returns the show of the selected row in Podcasts' shows by its name's place,
   as its episodes have it (tag_album); -1 if it is not one. */
static int32_t selected_show(void)
{
    struct tree_context *c = tc;
    if (!c || c->currtable != TABLE_NAVIBROWSE || c->currextra != 0 || !csi
        || csi->tagorder_count < 1 || csi->tagorder[0] != tag_album
        || !section_is(csi, LANG_PODCASTS) || !tagtree_ready()
        || !tagcache_is_usable() || c->selected_item < c->special_entry_count
        || c->selected_item >= c->filesindir)
        return -1;
    const struct tagentry *entry = tagtree_get_entry(c, c->selected_item);
    return entry && entry->newtable == TABLE_NAVIBROWSE ? entry->extraseek : -1;
}

/* A show's played episodes that may be deleted, after from in entry order, as
   many as ids holds. */
struct show_played {
    int32_t album, from;
    int32_t *ids;
    int most, count;
};

static void show_played_match(int idx_id, const int32_t *tag_seek, void *data)
{
    struct show_played *p = data;
    if (idx_id <= p->from || p->count >= p->most
        || tag_seek[tag_album] != p->album
        || tagcache_episode_state(idx_id) != EPISODE_PLAYED
        || !tagcache_track_deletable(idx_id))
        return;
    p->ids[p->count++] = idx_id;
}

#define SHOW_PLAYED_BATCH 16
static int show_played_after(int32_t album, int32_t from, int32_t *ids)
{
    struct show_played p = { .album = album, .from = from, .ids = ids,
                             .most = SHOW_PLAYED_BATCH };
    if (album < 0 || !tagcache_for_each_track(show_played_match, &p))
        return 0;
    return p.count;
}

/* Counts those whose files are not read-only, which Delete would fail on, up
   to most, 0 for all. Their marks are read from their folders, outside the
   pass over the database in RAM, which is held still. */
int tagtree_show_played(int most)
{
    const int32_t album = selected_show();
    int32_t ids[SHOW_PLAYED_BATCH];
    int32_t from = -1;
    int count = 0;
    for (;;)
    {
        const int n = show_played_after(album, from, ids);
        for (int i = 0; i < n && (most <= 0 || count < most); i++)
        {
            /* each reads a folder up to its file with no button read: a
               show's many episodes in one folder can exceed the hang
               catcher's UI limit */
            hang_ui_alive();
            count += !tagcache_track_read_only(ids[i]);
        }
        if (n < SHOW_PLAYED_BATCH || (most > 0 && count >= most))
            return count;
        from = ids[n - 1];
    }
}

/* Deletes in entry order, a batch at a time: none is held between, and no
   more go than the question said, though the playing one may have ended
   meanwhile. One that fails is skipped and the rest still tried. */
int tagtree_show_delete_played(int most)
{
    const int32_t album = selected_show();
    int32_t ids[SHOW_PLAYED_BATCH];
    int32_t from = -1;
    int done = 0;
    bool failed = false;
    cpu_boost(true);
    splash_progress_set_delay(HZ / 2);
    while (done < most)
    {
        const int n = show_played_after(album, from, ids);
        for (int i = 0; i < n && done < most; i++)
        {
            from = ids[i];
            /* each frees a file and writes its entry and the playlists'
               note, or at most reads its folder if skipped, with no button
               read: a show's hundreds can exceed the hang catcher's UI limit */
            hang_ui_alive();
            /* not tried: the playing one, or one marked read-only */
            if (!tagcache_track_deletable(ids[i])
                || tagcache_track_read_only(ids[i]))
                continue;
            splash_progress(done, most, "%s", str(LANG_WAIT));
            char path[MAX_PATH];
            if (tagcache_delete_track(ids[i], path, sizeof(path)))
            {
                unqueue(path);
                done++;
            }
            else
                failed = true;
        }
        if (n < SHOW_PLAYED_BATCH)
            break;
    }
    /* About's count, less them all, written once */
    disk_use_flush();
    cpu_boost(false);
    return failed ? -1 : done;
}

/* True if this row's track was sold with a lock on it, and says so. Asked as
   the listener chooses it, before anything is asked or changed. */
static bool row_protected(struct tree_context *c, int row)
{
    char path[MAX_PATH];
    struct tagcache_search tcs;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry || entry->newtable != TABLE_PLAYTRACK)
        return false;
    /* read before the search, which the row may not outlast */
    const int idx = entry->extraseek;
    if (!tagcache_search(&tcs, tag_filename))
        return false;
    const bool found = tagcache_retrieve(&tcs, idx, tcs.type, path, sizeof(path));
    tagcache_search_finish(&tcs);
    return found && track_protected_splash(path);
}

bool tagtree_row_start_over(void)
{
    struct tree_context *c = tc;
    const struct tagentry *entry = selected_episode();
    if (!entry)
        return false;
    const int32_t idx = entry->extraseek;
    if (row_protected(c, c->selected_item) || !warn_on_pl_erase())
        return false;
    /* the playing one stops first: its stop notes its place */
    if (audio_status() & AUDIO_STATUS_PLAY)
        audio_stop_at_once();
    tagcache_update_numeric(idx, tag_lastelapsed, 0);
    tagcache_update_numeric(idx, tag_lastoffset, 0);
    cpu_boost(true);
    tree_lock_cache(c);
    core_pin(tagtree_handle);
    const bool ok = tagtree_play_folder(c) >= 0;
    core_unpin(tagtree_handle);
    tree_unlock_cache(c);
    cpu_boost(false);
    return ok;
}

/* True if the list is a book's parts and the selected row is one of them. */
static bool selected_part(void)
{
    struct tree_context *c = tc;
    return c && c->currtable != TABLE_ROOT && entries_parts.parts > 0 && csi
           && tagtree_ready() && tagcache_is_usable()
           && c->selected_item >= c->special_entry_count
           && c->selected_item < c->filesindir;
}

int tagtree_row_book(bool *playing)
{
    struct tree_context *c = tc;
    if (!selected_part())
        return -1;
    const struct mp3entry *id3 = audio_current_track();
    const int32_t now = (audio_status() & AUDIO_STATUS_PLAY) && id3
                        ? id3->tagcache_idx - 1 : -2;
    *playing = false;
    for (int i = c->special_entry_count; i < c->filesindir && !*playing; i++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, i);
        *playing = entry && entry->extraseek == now;
    }
    return entries_parts.current >= 0 ? 1 : entries_parts.finished ? 2 : 0;
}

/* Forgets every part's place; with finished, counts each as heard: Finder's by
   its mark alone, as for its episodes, another by a play if it has none. */
static void book_reset(struct tree_context *c, bool finished)
{
    struct tagcache_search tcs;
    char path[MAX_PATH];
    const bool paths = finished && tagcache_search(&tcs, tag_filename);
    for (int i = c->special_entry_count; i < c->filesindir; i++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, i);
        struct tagcache_numbers n;
        if (!entry || !tagcache_get_numbers(entry->extraseek, &n))
            continue;
        const int32_t idx = entry->extraseek;
        tagcache_update_numeric(idx, tag_lastelapsed, 0);
        tagcache_update_numeric(idx, tag_lastoffset, 0);
        if (!finished)
            continue;
        if (tagcache_track_marked(idx))
        {
            if (paths && tagcache_retrieve(&tcs, idx, tcs.type, path, sizeof(path)))
                tagcache_set_unplayed(idx, path, false);
        }
        else if (n.playcount <= 0)
        {
            const long stamp = play_stamp();
            if (stamp >= 0)
            {
                tagcache_update_numeric(idx, tag_playcount, 1);
                tagcache_update_numeric(idx, tag_lastplayed, stamp);
            }
        }
    }
    if (paths)
        tagcache_search_finish(&tcs);
}

bool tagtree_book_start_over(void)
{
    struct tree_context *c = tc;
    /* Its first part, which it would play, was sold with a lock: say so
       before the question, leaving the place and the music as they are. */
    if (!selected_part() || row_protected(c, c->special_entry_count)
        || !yesno_pop(ID2P(LANG_START_OVER)) || !warn_on_pl_erase())
        return false;
    /* the playing one stops first: its stop notes its place */
    if (audio_status() & AUDIO_STATUS_PLAY)
        audio_stop_at_once();
    book_reset(c, false);
    c->selected_item = c->special_entry_count;
    cpu_boost(true);
    tree_lock_cache(c);
    core_pin(tagtree_handle);
    const bool ok = tagtree_play_folder(c) >= 0;
    core_unpin(tagtree_handle);
    tree_unlock_cache(c);
    cpu_boost(false);
    return ok;
}

bool tagtree_book_finish(void)
{
    if (!selected_part() || !yesno_pop(ID2P(LANG_MARK_AS_FINISHED)))
        return false;
    book_reset(tc, true);
    return true;
}

bool tagtree_rows_states(struct tree_context *c)
{
    /* shows and books have no dots */
    return c->currtable != TABLE_ROOT && entries_episodes;
}

int tagtree_entry_mark(struct tree_context *c, int row)
{
    if (!tagtree_rows_states(c) || row < c->special_entry_count
        || row >= c->filesindir)
        return LINE_MARK_NONE;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry)
        return LINE_MARK_NONE;
    long place;
    int state = EPISODE_PLAYED;
    if (entry->newtable == TABLE_PLAYTRACK)
        state = episode_state(entry->extraseek, &place);
    return state == EPISODE_NEW ? LINE_MARK_NEW
           : state == EPISODE_STARTED ? LINE_MARK_HALF : LINE_MARK_EMPTY;
}

bool tagtree_is_music_menu(struct tree_context *c)
{
    return c->currtable == TABLE_ROOT && c->currextra == rootmenu;
}

int tagtree_list_kind(struct tree_context *c)
{
    if (c->currtable == TABLE_ROOT || !csi)
        return 0;
    return section_is(csi, LANG_PODCASTS) ? 1 : section_is(csi, LANG_AUDIOBOOKS) ? 2 : 0;
}

int tagtree_music_row_kind(struct tree_context *c, int row)
{
    static const int kinds[] = {
        LANG_COVER_FLOW, LANG_SEARCH, LANG_PLAYLISTS, LANG_ARTISTS, LANG_ALBUMS,
        LANG_SONGS, LANG_RECENTLY_ADDED, LANG_PODCASTS, LANG_GENRES,
        LANG_COMPOSERS, LANG_AUDIOBOOKS, LANG_LISTENING_HISTORY,
    };
    if (!tagtree_is_music_menu(c) || row < 0 || row >= c->filesindir)
        return -1;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry)
        return -1;
    int lang = P2ID((const unsigned char *)entry->name);
    /* Smart Mixes has none of its own: Playlists', the nearest */
    if (lang == LANG_SMART_MIXES)
        lang = LANG_PLAYLISTS;
    for (size_t i = 0; i < ARRAYLEN(kinds); i++)
    {
        if (kinds[i] == lang)
            return i;
    }
    return -1;
}

const char *tagtree_album_subline(int no, int year, bool artist,
                                  const char *except, char *buf, size_t size)
{
    size_t len = 0;
    buf[0] = '\0';
    if (year > 0)
        len = snprintf(buf, size, "%d", year);
#ifdef HAVE_TC_RAMCACHE
    static const char dot[] = " \xc2\xb7 "; /* U+00B7 */
    const size_t gap = len ? sizeof(dot) - 1 : 0;
    if (no >= 0 && artist && len + gap < size)
    {
        char *name = buf + len + gap;
        /* A name's merged compilations of several album artists are one
           album, named as iTunes names it, where the album shows whole; an
           artist's page (with except) shows the album artist. */
        const bool various = !except && album_years_compilation_shared(no);
        if (various)
            strlcpy(name, str(LANG_VARIOUS_ARTISTS), size - len - gap);
        if ((various || tagcache_tag_string(tag_albumartist,
                                            album_years_artist(no), name,
                                            size - len - gap))
            && (!except || strcasecmp(name, except)))
            memcpy(buf + len, dot, gap);
        else
            buf[len] = '\0';
        plain_text(buf);
    }
#else
    (void)no; (void)artist; (void)except;
#endif
    return buf[0] ? buf : NULL;
}

/* Shown where a row without a year has its year, in a list by years. */
#define NO_YEAR "\xe2\x80\x93" /* U+2013 */

/* Returns the text under a song's title in Songs by artist or by album. */
static const char *song_tag_name(int32_t idx, int tag, char *buf, size_t size)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tagcache_is_in_ram())
        return NULL;
    if (tagcache_tag_string(tag, tagcache_sort_key(idx, tag), buf, size))
    {
        plain_text(buf);
        return buf;
    }
    return untagged_name(tag);
#else
    (void)idx; (void)tag; (void)buf; (void)size;
    return NULL;
#endif
}

/* Returns an artist row's second line, "5 albums · 61 songs", counted as
   their albums list and its All Songs have them, from the table in RAM; NULL
   if the artist is not in it. */
static const char *artist_subline(const struct tagentry *entry, char *buf,
                                  size_t size)
{
    struct artist_row row;
    if (!artist_rows_get(entries_artists, entries_artists_solo,
                         entry->extraseek, &row) || row.songs <= 0)
        return NULL;
    static const char dot[] = " \xc2\xb7 "; /* U+00B7 */
    const int albums = MAX(row.albums, 1);
    size_t len = snprintf(buf, size,
                          plural_str(albums, LANG_ARTIST_ALBUMS_ONE,
                                     LANG_ARTIST_ALBUMS_FEW,
                                     LANG_ARTIST_ALBUMS_MANY), albums);
    if (len + sizeof(dot) - 1 >= size)
        return buf;
    len += strlcpy(buf + len, dot, size - len);
    if (len < size)
        snprintf(buf + len, size - len,
                 plural_str(row.songs, LANG_ALBUM_SONGS_ONE, LANG_ALBUM_SONGS_FEW,
                            LANG_ALBUM_SONGS_MANY), (int)row.songs);
    return buf;
}

/* Albums shows the album artist as Artist under Album sets, a name's albums
   of several album artists split; an artist's albums show only an album
   artist other than the artist, as a compilation's, which the songs found
   there are on too. */
const char *tagtree_entry_subline(struct tree_context *c, int row, char *buf,
                                  size_t size)
{
    if (!tagtree_rows_two_lines(c) || row < c->special_entry_count
        || row >= c->filesindir)
        return NULL;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry)
        return NULL;
    /* in All Songs' sections, a song's length from the database in RAM, or
       nothing, keeping its title in line with the others */
    if (entries_sections)
    {
        const long length = tagcache_sort_key(entry->extraseek, tag_length);
        buf[0] = '\0';
        if (length > 0)
            format_time(buf, size, length);
        return buf;
    }
    if (entries_episodes)
        return entry->newtable == TABLE_PLAYTRACK ?
               episode_subline(entry->extraseek, buf, size) : NULL;
    if (entries_shows)
        return entries_books ? book_subline(c, entry, buf, size)
                             : show_subline(c, entry, buf, size);
    if (entries_artists)
        return artist_subline(entry, buf, size);
    /* In Songs the artist; by year the year before it ("1979 · Michael
       Jackson") as an album row has it; by album the album before it
       ("Golden Hour · Anders Holm"), or whichever the song has. */
    if (entry->newtable == TABLE_PLAYTRACK && entries_songs_by >= 0)
    {
        static const char dot[] = " \xc2\xb7 "; /* U+00B7 */
        const int32_t idx = entry->extraseek;
        const bool by_album = entries_songs_by == SONGS_BY_ALBUM
            && tag_named(tag_album, tagcache_sort_key(idx, tag_album));
        const bool artist = !by_album
            || tag_named(tag_virt_canonicalartist,
                         tagcache_sort_key(idx, tag_virt_canonicalartist));
        size_t len = 0;
        if (entries_songs_by == SONGS_BY_YEAR && entry->album.year > 0)
            len = snprintf(buf, size, "%d%s", entry->album.year, dot);
        else if (entries_songs_by == SONGS_BY_YEAR)
            len = snprintf(buf, size, "%s%s", NO_YEAR, dot);
        else if (by_album && song_tag_name(idx, tag_album, buf, size) == buf)
        {
            len = strlen(buf);
            if (artist)
                len += strlcpy(buf + len, dot, size - len);
        }
        if (len >= size || !artist)
            return len ? buf : NULL;
        const char *name = song_tag_name(idx, tag_virt_canonicalartist,
                                         buf + len, size - len);
        if (!name)
            return len ? buf : NULL;
        /* a phrase's text, for a song without the tag, is not in the buffer */
        if (name != buf + len)
            strlcpy(buf + len, name, size - len);
        return buf;
    }
    if (entry->newtable == TABLE_PLAYTRACK)
        return song_tag_name(entry->extraseek, entries_initials_tag, buf, size);
    const bool albums = (is_albums(csi) || is_recent(csi)) && c->currextra == 0;
    /* the album artist of a split row, "Various Artists" for a name's
       compilations (tagtree_album_subline()) */
    const bool split = entries_split;
    /* Albums by Year: one without a year has the dash where its year would be */
    if (is_albums(csi) && c->currextra == 0 && albums_setting() == ALBUMS_BY_YEAR
        && entry->album.year <= 0 && entry->extraseek != entries_untagged)
    {
        const size_t len = snprintf(buf, size, "%s \xc2\xb7 ", NO_YEAR);
        if (len >= size)
            return NULL;
        if (!tagtree_album_subline(entry->album.no, 0, split, NULL,
                                   buf + len, size - len))
            buf[strlen(NO_YEAR)] = '\0';
        return buf;
    }
    return tagtree_album_subline(entry->album.no, entry->album.year,
                                 split || !albums,
                                 albums ? NULL : current_title[c->currextra],
                                 buf, size);
}

int tagtree_entry_album(struct tree_context *c, int row)
{
    if (!tagtree_rows_covers(c) || row < c->special_entry_count
        || row >= c->filesindir)
        return -2;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    /* All Songs' songs in sections: their sections' names have the covers */
    if (!entry || entries_sections)
        return -2;
    /* Songs by name or by year: its rows keep no album, so it is found from
       RAM as each is drawn */
    if (entry->newtable == TABLE_PLAYTRACK
        && (entries_songs_by == SONGS_BY_NAME || entries_songs_by == SONGS_BY_YEAR))
        return tagtree_song_album(entry->extraseek);
    return entry->album.no >= 0 ? entry->album.no : -1;
}

/* Fills a person's All Songs row collage: the albums of the rows under it in
   the list's current order, skipping those without an album. The covers of
   the first four with one make it (list_covers_collage()), as a playlist's
   first albums make its own; none gives the note. -1 for another row. */
int tagtree_all_songs_albums(struct tree_context *c, int row, int *albums, int max)
{
    if (!tagtree_rows_covers(c) || row < 0 || row >= c->special_entry_count)
        return -1;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry || entry->newtable != TABLE_ALLSUBENTRIES
        || !persons_list(csi, c->currtable, c->currextra))
        return -1;
    int n = 0;
    for (int r = c->special_entry_count; r < c->filesindir && n < max; r++)
    {
        const int no = tagtree_entry_album(c, r);
        if (no >= 0)
            albums[n++] = no;
    }
    return n;
}

/* One without an album name has no cover, as by album. */
int tagtree_song_album(int32_t idx)
{
    const int no = album_years_number(tagcache_sort_key(idx, tag_album),
                                      tagcache_sort_key(idx, tag_albumartist));
    return no >= 0 && tag_named(tag_album, album_years_album(no)) ? no : -1;
}

/* As tagtree_entry_subline() has it for Songs by name. */
const char *tagtree_song_subline(int32_t idx, char *buf, size_t size)
{
    return song_tag_name(idx, tag_virt_canonicalartist, buf, size);
}

/* Albums' rows split or not by Artist under Album: when that differs from the
   last check, by the setting or by settings applied as from a .cfg, places in
   Albums point at other rows. */
void tagtree_album_rows_check(void)
{
    static bool known, apart;
    if (known && apart != global_settings.album_artists)
        tagtree_albums_reordered();
    known = true;
    apart = global_settings.album_artists;
}

void tagtree_album_rows_changed(bool on)
{
    (void)on;
    tagtree_album_rows_check();
}

/* Writes an album's year, in a list with years, for before its name, or
   returns NULL for a row without one; or a song's number in a list with them,
   "" for a song without one, keeping its title in line. From the text kept
   with the row, as each row is drawn. */
const char *tagtree_entry_lead(struct tree_context *c, int row, char *buf,
                               size_t size)
{
    if (!tagtree_lead_digits(c) || row < c->special_entry_count
        || row >= c->filesindir)
        return NULL;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    /* one without a year has a dash in its place, keeping its name in line
       with the others, which it comes after */
    static const char no_year[] = NO_YEAR;
    if (!entry)
        return NULL;
    /* nothing in Recently Added, whose dated and undated albums are mixed */
    if (!entry->lead[0])
        return entries_years && !(c->currextra == 0 && is_recent(csi)) ? no_year
                                                                         : "";
    const size_t len = entry->lead[sizeof(entry->lead) - 1] ? sizeof(entry->lead)
                                                             : strlen(entry->lead);
    if (len >= size)
        return NULL;
    memcpy(buf, entry->lead, len);
    buf[len] = '\0';
    return buf;
}

const char *tagtree_entry_initial(struct tree_context *c, int row, char *buf,
                                  size_t size)
{
    if (c->currtable == TABLE_ROOT || row < c->special_entry_count
        || row >= c->filesindir)
        return NULL;
    /* an album's year in a list by years, kept as its lead or, in two lines,
       with its album; one without comes after by its name */
    if (entries_years && entries_two_lines)
    {
        const struct tagentry *entry = tagtree_get_entry(c, row);
        if (entry && entry->album.year > 0)
            return itoa_buf(buf, size, entry->album.year);
    }
    else if (entries_years)
    {
        const char *year = tagtree_entry_lead(c, row, buf, size);
        if (year && *year)
            return year;
    }
    const struct tagentry *entry = entries_initials != INITIALS_NONE ?
                                   tagtree_get_entry(c, row) : NULL;
    if (!entry || size < 5)
        return NULL;
    ucschar_t letter = 0;
    if (entries_initials == INITIALS_BY_NAME)
    {
        if (P2ID((const unsigned char *)entry->name) < 0
            && strcmp(entry->name, UNTAGGED))
            letter = sortkey_initial(sortkey_start(entry->name, true));
    }
    else if (entries_initials == INITIALS_BY_ARTIST)
    {
        /* its album's album artist, none for one without a name */
        const int32_t artist = album_years_artist(entry->album.no);
        if (tag_named(tag_albumartist, artist))
            letter = tagcache_initial(tag_albumartist, artist);
    }
    else if (entry->newtable == TABLE_PLAYTRACK)
    {
        /* its title's, or the name its list goes by: none without one */
        const long seek = tagcache_sort_key(entry->extraseek, entries_initials_tag);
        if (entries_initials_tag == tag_title
            || tag_named(entries_initials_tag, seek))
            letter = tagcache_initial(entries_initials_tag, seek);
    }
    /* not the row of songs without the tag, wherever its text would go */
    else if (entry->extraseek != entries_untagged)
        letter = tagcache_initial(entries_initials_tag, entry->extraseek);
    if (!letter)
        return NULL;
    *utf8encode(letter, (unsigned char *)buf) = '\0';
    return buf;
}

int tagtree_group_count(struct tree_context *c)
{
    /* of the list made last, which Music's own menu is not */
    return c->currtable == TABLE_ROOT ? 0 : entries_groups;
}

int tagtree_group_at(struct tree_context *c, int group)
{
    return song_groups(c)[-1 - group].row;
}

/* Joins a bar's texts that it has, as "2017 · Disc 1". */
static const char *join_parts(const char *const *parts, int n, char *buf,
                              size_t size)
{
    size_t len = 0;
    buf[0] = '\0';
    for (int i = 0; i < n && len < size; i++)
    {
        if (parts[i][0])
            len += snprintf(&buf[len], size - len, "%s%s",
                            len ? " \xc2\xb7 " : "", parts[i]); /* U+00B7 */
    }
    return buf;
}

/* Returns a bar's album, or what it is of instead. */
static const char *group_album(struct tree_context *c,
                               const struct song_group *bar)
{
    const char *names = core_get_data(c->cache.name_buffer_handle);
    if (bar->album == GROUP_SINGLES)
        return str(LANG_SINGLES);
    if (bar->album == GROUP_UNKNOWN)
        return untagged_name(tag_album);
    return bar->album >= 0 ? &names[bar->album] : "";
}

/* Returns the row after a bar's songs: the next bar's, or the list's end. */
static int group_end(struct tree_context *c, int group)
{
    return group + 1 < entries_groups ? song_groups(c)[-2 - group].row
                                      : c->filesindir;
}

/* Returns a bar's text from what was kept for it as the list was made: its
   year, album (or what it is of) and disc, those it has, as "2017 · Tides &
   Tungsten · Disc 1". A two-line section (sections_two_lines()) has its album
   alone, the rest below (tagtree_group_subline()). */
const char *tagtree_group_name(struct tree_context *c, int group, char *buf,
                               size_t size)
{
    const struct song_group *bar = &song_groups(c)[-1 - group];
    const char *album = group_album(c, bar);
    if (sections_two_lines())
    {
        strlcpy(buf, album, size);
        return buf;
    }
    char year[12] = "", disc[32] = "";
    if (bar->year > 0)
        itoa_buf(year, sizeof(year), bar->year);
    if (bar->disc > 0)
        snprintf(disc, sizeof(disc), str(LANG_DISC_NUMBER), (int)bar->disc);
    const char *parts[] = { year, album, disc };
    return join_parts(parts, ARRAYLEN(parts), buf, size);
}

/* Returns a section's second line as the list was made: its year, disc and
   song count, those it has, as "2017 · Disc 1 · 12 songs"; the songs are the
   section's rows to the next bar, the artist's songs of that album or disc. */
const char *tagtree_group_subline(struct tree_context *c, int group, char *buf,
                                  size_t size)
{
    if (!sections_two_lines() || group < 0 || group >= entries_groups)
        return NULL;
    const struct song_group *bar = &song_groups(c)[-1 - group];
    const int songs = group_end(c, group) - bar->row;
    char year[12] = "", disc[32] = "", count[32];
    if (bar->year > 0)
        itoa_buf(year, sizeof(year), bar->year);
    if (bar->disc > 0)
        snprintf(disc, sizeof(disc), str(LANG_DISC_NUMBER), (int)bar->disc);
    snprintf(count, sizeof(count), plural_str(songs, LANG_ALBUM_SONGS_ONE,
                                              LANG_ALBUM_SONGS_FEW,
                                              LANG_ALBUM_SONGS_MANY), songs);
    const char *parts[] = { year, disc, count };
    return join_parts(parts, ARRAYLEN(parts), buf, size);
}

/* Fills the albums of a section's cover, at most max (album_years.h): its
   album's, by its first song; a year's singles' first ones, for a collage as
   All Songs' row has; none for songs without an album, which show the note.
   -1 for a list without section covers. */
int tagtree_group_albums(struct tree_context *c, int group, int *albums, int max)
{
    if (!tagtree_rows_covers(c) || !entries_sections || group < 0
        || group >= entries_groups)
        return -1;
    const struct song_group *bar = &song_groups(c)[-1 - group];
    if (bar->album == GROUP_UNKNOWN)
        return 0;
    const int end = group_end(c, group);
    const int most = bar->album == GROUP_SINGLES ? max : MIN(max, 1);
    int n = 0;
    for (int row = bar->row; row < end && n < most; row++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, row);
        const int no = entry ? tagtree_song_album(entry->extraseek) : -1;
        if (no >= 0)
            albums[n++] = no;
        else if (bar->album != GROUP_SINGLES)
            break;
    }
    return n;
}

bool tagtree_album(struct tree_context *c, struct tagtree_album *album)
{
    /* of the list made last, which Music's own menu is not */
    if (c->currtable == TABLE_ROOT || album_view.songs <= 0)
        return false;
    *album = album_view;
    return true;
}

bool tagtree_album_is_show(struct tree_context *c)
{
    return c->currtable != TABLE_ROOT && album_view.songs > 0 && entries_episodes;
}

bool tagtree_album_is_book(struct tree_context *c)
{
    return c->currtable != TABLE_ROOT && album_view.songs > 0
           && entries_parts.parts > 0;
}

const char *tagtree_album_counts(struct tree_context *c, char *buf, size_t size)
{
    if (tagtree_album_is_show(c))
    {
        snprintf(buf, size, plural_str(album_view.songs, LANG_EPISODES_ONE,
                                       LANG_EPISODES_FEW, LANG_EPISODES_MANY),
                 album_view.songs);
        return buf;
    }
    if (!tagtree_album_is_book(c))
        return NULL;
    /* "8 parts · 9 h 5 min", or the length alone of a book in one file */
    size_t len = 0;
    if (entries_parts.parts > 1)
    {
        len = snprintf(buf, size, plural_str(entries_parts.parts, LANG_PARTS_ONE,
                                             LANG_PARTS_FEW, LANG_PARTS_MANY),
                       entries_parts.parts);
        if (len + 4 < size)
            len += snprintf(buf + len, size - len, " \xc2\xb7 "); /* U+00B7 */
    }
    if (len < size)
        minutes_text((entries_parts.length + 30000) / 60000, buf + len,
                     size - len);
    return buf;
}

static long part_length(struct tree_context *c, int row)
{
    const struct tagentry *entry = tagtree_get_entry(c, row);
    return entry ? MAX(tagcache_sort_key(entry->extraseek, tag_length), 0) : 0;
}

/* Returns a book row's value: at Resume's right the part it goes on with
   ("Part 3"); at a part's, where it starts in the book; at a one-file book's
   row, its length. */
static const char *book_value(struct tree_context *c, int row, char *buf,
                              size_t size)
{
    const int first = c->special_entry_count;
    if (entries_parts.parts == 1)
    {
        minutes_text((entries_parts.length + 30000) / 60000, buf, size);
        return row == first ? buf : NULL;
    }
    if (row < first)
    {
        if (entries_parts.current < 0)
            return NULL;
        snprintf(buf, size, str(LANG_PART_NUMBER), entries_parts.current + 1);
        return buf;
    }
    const int part = row - first;
    struct book_parts *b = &entries_parts;
#ifdef HAVE_TC_RAMCACHE
    const unsigned long entries = tagcache_entries_generation();
    if (b->known_entries != entries)
    {
        b->known = b->known_start = 0;
        b->known_entries = entries;
    }
#endif
    if (part < b->known - part)
        b->known = b->known_start = 0;
    for (; b->known < part; b->known++)
        b->known_start += part_length(c, first + b->known);
    for (; b->known > part; b->known--)
        b->known_start -= part_length(c, first + b->known - 1);
    format_time(buf, size, b->known_start);
    return buf;
}

const char *tagtree_value_widest(struct tree_context *c, char *buf, size_t size)
{
    char other[32];
    if (!tagtree_album_is_book(c))
        return NULL;
    if (entries_parts.parts == 1)
        return book_value(c, c->special_entry_count, buf, size);
    format_time(buf, size, entries_parts.length);
    snprintf(other, sizeof(other), str(LANG_PART_NUMBER), entries_parts.parts);
    if (strlen(other) > strlen(buf))
        strlcpy(buf, other, size);
    return buf;
}

int tagtree_book_resume_row(struct tree_context *c)
{
    if (c->currtable == TABLE_ROOT || entries_parts.parts <= 0)
        return -1;
    return c->special_entry_count + MAX(entries_parts.current, 0);
}

bool tagtree_album_text(struct tree_context *c, int tag, char *buf, size_t size)
{
    struct tagcache_search tcs;
    if (c->currtable == TABLE_ROOT || album_view.songs <= 0
        || !tagcache_search(&tcs, tag_title))
        return false;
    /* not from the disk, as between a commit and the database's load */
    const bool found = tcs.ramsearch
                       && tagcache_retrieve(&tcs, album_view.first, tag, buf, size);
    tagcache_search_finish(&tcs);
    return found;
}

/* Writes the length as Now Playing has it: 3:41 or 1:00:01. */
const char *tagtree_entry_length(struct tree_context *c, int row, char *buf,
                                 size_t size)
{
    if (c->currtable != TABLE_ROOT && album_view.songs > 0
        && entries_parts.parts > 0 && row >= 0 && row < c->filesindir)
        return book_value(c, row, buf, size);
    if (c->currtable == TABLE_ROOT || album_view.songs <= 0
        || row < c->special_entry_count || row >= c->filesindir)
        return NULL;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    const long length = entry ? tagcache_sort_key(entry->extraseek, tag_length) : 0;
    if (length <= 0)
        return NULL;
    format_time(buf, size, length);
    return buf;
}

const char *tagtree_get_title_above(struct tree_context *c)
{
    const int level = c->currextra - 1;
    if (c->currtable != TABLE_NAVIBROWSE || level < 0)
        return tagtree_get_title(c);
    /* the row of songs without its tag, by the name that row shows */
    if (level > 0 && !strcmp(current_title[level], UNTAGGED))
        return untagged_name(csi->tagorder[level - 1]);
    return current_title[level];
}

/* True if the row is the playing song, paused included, of the list the
   playing music is from; in another list it plays like any other, its own
   list then. playing is its id3's tagcache_idx. */
bool tagtree_row_is_playing(struct tree_context *c, int row, long playing)
{
    if (playing <= 0 || c->currtable == TABLE_ROOT || row < 0 || row >= c->filesindir
        || !csi)
        return false;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    if (!entry || entry->newtable != TABLE_PLAYTRACK || entry->extraseek + 1 != playing)
        return false;
    const uint32_t queue = tagtree_queue_list();
    return queue && queue == tagtree_list_id(c->currtable, c->currextra, csi);
}

bool tagtree_row_is_explicit(struct tree_context *c, int row)
{
    if (c->currtable == TABLE_ROOT || row < 0 || row >= c->filesindir || !csi)
        return false;
    const struct tagentry *entry = tagtree_get_entry(c, row);
    return entry && entry->newtable == TABLE_PLAYTRACK
           && tagcache_track_explicit(entry->extraseek);
}

int tagtree_list_songs(struct tree_context *c, int32_t *idx, int n)
{
    if (c->currtable == TABLE_ROOT || !csi)
        return 0;
    int count = 0;
    for (int row = c->special_entry_count; row < c->filesindir && count < n; row++)
    {
        const struct tagentry *entry = tagtree_get_entry(c, row);
        if (!entry)
            break;
        if (entry->newtable == TABLE_PLAYTRACK)
            idx[count++] = entry->extraseek;
    }
    return count;
}

static bool row_plays(struct tree_context *c, int row, long playing)
{
    const struct tagentry *entry = tagtree_get_entry(c, row);
    return entry && entry->newtable == TABLE_PLAYTRACK
           && entry->extraseek + 1 == playing;
}

/* Returns the row of the playing song in this list if the music is from it,
   the row its speaker icon marks (tagtree_row_is_playing()); searched from
   row from on, where it usually is or a few rows after, then from the top.
   -1 for none. */
int tagtree_playing_row(struct tree_context *c, int from)
{
    const long playing = gui_synclist_song_playing();
    if (playing <= 0 || c->currtable == TABLE_ROOT || !csi)
        return -1;
    const uint32_t queue = tagtree_queue_list();
    if (!queue || queue != tagtree_list_id(c->currtable, c->currextra, csi))
        return -1;
    const int first = c->special_entry_count;
    const int n = c->filesindir - first;
    if (n <= 0)
        return -1;
    const int start = from >= first && from < c->filesindir ? from : first;
    for (int row = start; row < c->filesindir; row++)
    {
        if (row_plays(c, row, playing))
            return row;
    }
    for (int row = first; row < start; row++)
    {
        if (row_plays(c, row, playing))
            return row;
    }
    return -1;
}

int tagtree_get_attr(struct tree_context* c)
{
    int attr = -1;
    switch (c->currtable)
    {
        case TABLE_NAVIBROWSE:
            if (csi->tagorder[c->currextra] == tag_title
                || csi->tagorder[c->currextra] == tag_virt_basename)
                attr = FILE_ATTR_AUDIO;
            else
                attr = ATTR_DIRECTORY;
            break;

        case TABLE_ALLSUBENTRIES:
        case TABLE_ALLSUBENTRIES_SORTED_BY_ALBUMS:
            attr = FILE_ATTR_AUDIO;
            break;

        default:
            attr = ATTR_DIRECTORY;
            break;
    }

    return attr;
}

int tagtree_get_icon(struct tree_context* c)
{
    int icon = Icon_Folder;

    if (tagtree_get_attr(c) == FILE_ATTR_AUDIO)
        icon = Icon_Audio;

    return icon;
}
