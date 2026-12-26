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

/* Covers in lists (list_covers.h). Each is shrunk by averaging from the
 * album's Cover Flow slide and written at Updating Library into
 * list_covers.dat, one slot a cover in the order of Albums by year. Reads go
 * by the file's sectors (file_map.h), which skips the path and cluster-chain
 * work that held the CPU a millisecond a cover on the iPod; by name when the
 * file can't be mapped. The UI's thread reads a frame's rows just before it
 * from a disk that is on; the album header's reader thread reads the rest
 * once the wheel rests. The wheel never waits for a disk to come on. */

#include "config.h"
#include <string.h>
#include <stdlib.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "file_map.h"
#include "button.h"
#include "storage.h"
#include "core_alloc.h"
#include "settings.h"
#include "audio.h"
#include "lcd.h"
#include "rbpaths.h"
#include "plugin.h"
#include "gui/line.h"
#include "gui/list.h"
#include "tagcache.h"
#include "itunesdb.h"
#include "album_years.h"
#include "album_header.h"
#include "list_covers.h"
#include "health_log.h"
#include "library_playlists.h"
#include "artist_rows.h"
#include "smart_mix.h"
#include "gui/cover_caution.h"
#include "gui/skin_engine/menu_slideshow.h"
#ifdef HAVE_VIDEOS_MENU
#include "video_covers.h"
#endif

#ifdef ITUNESDB_HAVE_ART

#define SIDE        LINE_COVER_SIZE
#define COVER_BYTES (SIDE * SIDE * (int)sizeof(fb_data))
/* A cover's slot in the file: its pixels in whole sectors, as
   file_read_mapped() reads by them, the rest zeros. 32 px take 2 KB, 36 px
   3 KB with 480 B spare. A file of another side is made again. */
#define SLOT_SIZE   ((COVER_BYTES + 511) / 512 * 512)
#define NO_SLOT     0xffff
/* In the slots kept in memory, REASON_SLOT + reason marks an album without
   a cover whose picture isn't shown. */
#define REASON_SLOT 0xfff0
#define REASON_MOST 3
/* A slot among those kept, asked for and read. Videos' covers have slots of
   their own file (video_covers.h), counted from VIDEO_SLOT, past any album's
   and any read's reach of one. */
#ifdef HAVE_VIDEOS_MENU
typedef int32_t slot_num;
#define VIDEO_SLOT  0x20000
#define IS_VIDEO(slot) ((slot) >= VIDEO_SLOT)
_Static_assert(sizeof(struct video_cover) == SLOT_SIZE,
               "a video's cover is read as an album's");
#else
typedef int16_t slot_num;
#define IS_VIDEO(slot) false
#endif

/* The file: its header, an entry for each album of the table of years by
   number, then from a slot boundary the covers, one a slot, of the albums
   with one in the order of Albums by year. It is written whole beside the
   old one and put in its place; made again only when the database or its
   covers change, which leaves COVERS_TODO. */
#define COVERS_FILE    ROCKBOX_DIR "/list_covers.dat"
#define COVERS_TODO    ROCKBOX_DIR "/list_covers.todo"
#define COVERS_MAGIC   0x434c4252 /* "RBLC" */
#define COVERS_VERSION 2
/* Version 1 predates covers that Updating Library made of a song's picture
   (album_header_find_art()). Its covers are shown, and it is made again. */
#define COVERS_VERSION_1 1

struct file_header {
    uint32_t magic, version;
    int32_t commitid;   /* database commit its table of years is of */
    uint32_t count;     /* albums, an entry each */
    uint32_t table;     /* album_years_hash() of the table */
    uint32_t slots;     /* covers, a slot each */
    uint32_t side;
    uint32_t rule;      /* album_years_compilations_hash() ^ COVERS_RULE;
                           0 from older firmware's cover rule */
};
/* Marks covers of an album's cover's song (album_header_cover_song()). */
#define COVERS_RULE 0x52554c45 /* "RULE" */

struct file_entry {
    uint64_t key;       /* itunesdb_album_key() of its name and album artist */
    uint32_t source;    /* art_source() of its cover, 0 for none */
    uint16_t slot;      /* NO_SLOT for none */
    uint16_t reason;    /* without a slot, why its picture isn't shown
                           (itunesdb.h); 0 from older firmware */
};

static off_t data_start(uint32_t count)
{
    return ALIGN_UP(sizeof(struct file_header) + count * sizeof(struct file_entry),
                    SLOT_SIZE);
}

/* Alignment of what the disk reads into, enough for STORAGE_ALIGN_BUFFER
   whatever the CPU's cache lines. */
#define READ_ALIGN  64
static unsigned char *read_aligned(unsigned char *p)
{
    return (unsigned char *)ALIGN_UP((uintptr_t)p, READ_ALIGN);
}

#define KEPT        256   /* 40 screens' covers: 648 KB at 36 px, 512 at 32 */
#define KEPT_LISTS  256   /* lists by a slot's low bits: a power of 2 */
#define STRETCH     16    /* covers list_covers_make() writes at once */
/* Covers one read of the reader takes at most, in a row in the file: 8 KB at
   32 px, 12 KB at 36 px. Each read is its own turn of the reader, which
   yields to the UI between reads, as Cover Flow's loader does, and during
   each transfer (ata_dma_yield_always()). At least 2, for check_map(). */
#define READ_COVERS 4
#define WANTED_MAX  48    /* slots lacking per frame, and ahead of it */
#define POLL        (HZ / 10) /* how often a list looks for covers read */
/* The wheel turns until this long after a step. Meanwhile the reader reads
   nothing and each frame reads its own rows' covers, since the steps come
   faster than the frames (list_covers_draw_soon()). */
#define AT_REST     (HZ / 30 + 1)
/* The most time the reads before a frame take, in us; covers still lacking
   are read before the next frame or by the reader. */
#define DRAW_SOON_US 6000
/* Covers one read before a frame takes, in a row in the file: a screen of
   Albums by year, 16 KB at 32 px, 24 KB at 36 px. */
#define READ_NOW_COVERS 8
/* Playlists' collages (album_header.c's collage_cells()) are made of kept
   covers in stage_now, one a row, as the frame draws. The UI reads into
   stage_now before a frame (list_covers_draw_soon()), so a collage is reused
   only while its covers and stage_uses are the same. */
#define COLLAGES ((int)(READ_NOW_COVERS * SLOT_SIZE / COVER_BYTES))
/* The most runs of the file the map keeps: as many as a stage holds, since
   map_covers() keeps the old runs there as it maps again. That is 768 at
   36 px, some 8000 covers with each 32 KB cluster a run of its own. */
#define MAP_RUNS    ((int)(READ_COVERS * SLOT_SIZE / sizeof(struct file_map_run)))
/* Run breaks check_map() reads the covers either side of. */
#define CHECK_BREAKS 2

/* A collage made in stage_now, by its covers' places and slots. */
struct collage_made {
    int16_t place[ALBUM_HEADER_COLLAGE];
    uint16_t slot[ALBUM_HEADER_COLLAGE];
    int k;                      /* covers, 0 for none made */
    unsigned forgets, stage_uses;
    uint32_t shown;
};

/* Taken when the setting is turned on, and locked so it never moves: lists
   draw from it and the reader writes into it, each at its own time. It
   holds the kept covers, each thread's stage and the map of the file on the
   disk. The map is made as the index loads, with the reader stopped; when
   the disk's files change, again on the UI's thread, kept only if its runs
   are those checked, or on the reader's as the wheel rests. */
struct covers {
    fb_data pixels[KEPT][SIDE * SIDE];
    slot_num slot[KEPT];        /* file slot in each place, -1 for none */
#ifdef HAVE_VIDEOS_MENU
    uint8_t sides[KEPT][2];     /* of a video's, w and h */
#endif
    uint32_t shown[KEPT];       /* the frame it was last drawn or read in */
    unsigned char stage[READ_COVERS * SLOT_SIZE + READ_ALIGN];
    /* The UI's, so that it reads while the reader waits on the disk with
       its own; map_current_now() maps into it too. */
    unsigned char stage_now[READ_NOW_COVERS * SLOT_SIZE + READ_ALIGN];
#ifdef HAVE_FILE_MAP
    struct file_map map;        /* runs 0: read by the file's name */
    struct file_map_run runs[MAP_RUNS];
#endif
    /* Lists of the places with a slot by its low bits (KEPT_LISTS), linked
       through next, -1 ending each. */
    int16_t first[KEPT_LISTS], next[KEPT];
    /* Every place in a ring by when it was last shown, from the oldest. */
    uint8_t newer[KEPT], older[KEPT];
    int oldest;
    struct collage_made made[COLLAGES];
};
_Static_assert(KEPT <= 256, "newer and older keep a place in a byte");
#ifdef HAVE_FILE_MAP
_Static_assert(READ_NOW_COVERS >= READ_COVERS,
               "map_current_now() maps into stage_now, as many runs as stage");
#endif
static struct covers *covers;   /* NULL with the setting off, or no room */
static int covers_handle;
/* No room when the setting was turned on: not asked for again as settings
   are applied, until it is turned on again. */
static bool refused;
/* Turned on while music played: taken once it stops. */
static bool pending;
/* A table of Artist Covers' or Playlist Covers' rows that couldn't be
   loaded, as with no file yet, isn't tried again at each list until it is
   made, the settings change or the covers' index loads again. */
static bool artists_refused, playlists_refused;
/* Each album's slot in the file, loaded with the memory; then its table's
   count and hash, and where its covers start. */
static int index_handle;
static int index_count;
static uint32_t index_table;
static off_t index_data;
static int index_slots;
#ifdef HAVE_FILE_MAP
/* Runs of the map checked against the file. They stay when a failed read
   drops the map, and are 0 once the file is made again or loaded. */
static int map_checked;
/* The reader is reading by the map or making it again: the map is its own
   until it is done. */
static volatile bool reader_mapping;
/* The reader is to map again as soon as it can, behind the UI
   (list_covers_remap_soon()); remap_asked is when that was last asked. */
static volatile bool remap_wanted;
static long remap_asked;
#endif
/* Counts forget(); a read that spans one is dropped. */
static unsigned forgets;
/* Counts reads and maps into stage_now, which overwrite the collages there. */
static unsigned stage_uses;
static uint32_t frame;

/* Slots the last frame lacked and those of the rows next to it, asked for
   once it is drawn and the wheel rests; the reader reads to_read from
   to_read_next on, each part in the file's order. */
static slot_num lacking[WANTED_MAX], ahead[WANTED_MAX];
static int lacking_count, ahead_count;
static bool asked;
static slot_num to_read[2 * WANTED_MAX];
static volatile int to_read_count, to_read_next;
/* When a list with covers last took a button, wheel steps included. */
static long last_input;

/* Flash keeps its power while the screen is lit and wakes from sleep in
   35-50 ms (ata.c), so a list with covers wakes it ahead (wake_ahead()). A
   disk that spins, or flash without power, takes 0.6 s and more. */
#if !defined(SIMULATOR) && (CONFIG_STORAGE & STORAGE_ATA) \
    && defined(HAVE_ATA_POWER_OFF) && defined(HAVE_FILE_MAP)
#define FLASH_WAKES 1
#else
#define FLASH_WAKES 0
#endif

/* The reader's transfers give the CPU up at once (ata_dma_yield_always());
   the UI's before a frame keep it as they wait (ata_spin_waits()). Both act
   on the waits of firmware/drivers/ata.c and the PortalPlayer's DMA
   (ata_wait.c), which the iPod classic's own driver lacks. */
#if !defined(SIMULATOR) && defined(HAVE_ATA_DMA) \
    && (CONFIG_STORAGE & STORAGE_ATA) && !defined(IPOD_6G)
#define READ_YIELDS 1
#else
#define READ_YIELDS 0
#endif
#if !defined(SIMULATOR) && (CONFIG_STORAGE & STORAGE_ATA) \
    && defined(USEC_TIMER) && !defined(IPOD_6G)
#define READS_SPIN 1
#else
#define READS_SPIN 0
#endif

/* Microseconds, for DRAW_SOON_US. */
static unsigned long usec_now(void)
{
#ifdef USEC_TIMER
    return USEC_TIMER;
#else
    return current_tick * (1000000 / HZ);
#endif
}

/* The reader read a cover since the list was last drawn: the list draws
   again as the wheel rests. */
static volatile bool came;

/* True until AT_REST after the wheel's last step. */
static bool wheel_turning(void)
{
    return TIME_BEFORE(current_tick, last_input + AT_REST);
}

#ifdef HAVE_FILE_MAP
/* Checks the map against the open file: the first and last covers, and
   those either side of the first CHECK_BREAKS run breaks, read by name and
   by sectors, since a wrong sector shows another album's cover. Returns how
   many matched, -1 if one differs or can't be read. */
static int check_map(int fd)
{
    const struct file_map *map = &covers->map;
    unsigned char *by_name = read_aligned(covers->stage);
    unsigned char *by_sectors = by_name + SLOT_SIZE;
    int slots[2 + 2 * CHECK_BREAKS], n = 0;
    slots[n++] = 0;
    for (int i = 1; i < map->runs && i <= CHECK_BREAKS; i++)
    {
        /* The cover a run begins in may start in the run before, so it and
           the cover before it, if any, are checked. */
        const int slot = ((off_t)covers->runs[i].at * map->sector_size
                          - index_data) / SLOT_SIZE;
        if (slot > 0)
            slots[n++] = slot - 1;
        slots[n++] = slot;
    }
    slots[n++] = index_slots - 1;
    for (int k = 0; k < n; k++)
    {
        const off_t pos = index_data + (off_t)slots[k] * SLOT_SIZE;
        if (slots[k] < 0 || lseek(fd, pos, SEEK_SET) != pos
            || read(fd, by_name, SLOT_SIZE) != SLOT_SIZE
            || file_read_mapped(map, covers->runs, pos, SLOT_SIZE, by_sectors)
            || memcmp(by_name, by_sectors, SLOT_SIZE))
            return -1;
    }
    return n;
}

/* Maps the covers of the open file, of its index as loaded, with the reader
   stopped or on its thread. A map that fails check_map(), or needs more
   runs than kept, is dropped, and covers are read by name. Mapping again,
   runs equal to those checked before aren't checked again: the same file is
   in the same sectors. The old runs are kept in stage meanwhile. */
static void map_covers(int fd, bool again)
{
    struct file_map_run *before = (struct file_map_run *)read_aligned(covers->stage);
    const int checked_before = again ? map_checked : 0;
    memcpy(before, covers->runs, checked_before * sizeof(*before));
    map_checked = 0;
    const int runs = file_map(fd, index_data, (off_t)index_slots * SLOT_SIZE,
                              &covers->map, covers->runs, MAP_RUNS);
    if (runs <= 0)
    {
        if (!again)
            health_note("covers of the rows: their file not mapped (%d), so"
                        " read only as the wheel rests", runs);
        return;
    }
    if ((runs != checked_before
         || memcmp(before, covers->runs, runs * sizeof(*before)))
        && check_map(fd) < 0)
    {
        covers->map.runs = 0;
        if (!again)
            health_note("covers of the rows: their file's map failed its"
                        " check, so read only as the wheel rests");
    }
    else
        map_checked = runs;
}

/* Maps the file again on the reader's thread, as the disk's files changed:
   a file's clusters freed, or an unmount for USB. */
static void map_again(void)
{
    const int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
    {
        /* None by that name, or not opened: a later one is checked in full
           (map_covers()), as after map_current_now() fails to open it. */
        map_checked = 0;
        return;
    }
    map_covers(fd, true);
    close(fd);
}

/* Maps the file again on the UI's thread when a frame or a list opening
   finds the disk's files changed: any file's clusters freed, as by a file
   written whole when music starts or the status is saved. The map is kept
   only if its runs are those checked, which needs no covers read, so frames
   read by it at once; otherwise the reader maps and checks it. Not while the
   reader uses the map; tried once until the files change again. */
static void map_current_now(void)
{
    static struct file_map tried;
    if (reader_mapping || map_checked <= 0 || file_map_current(&covers->map)
        || file_map_current(&tried))
        return;
    const int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
    {
        /* None by that name: a later one is another file, which the reader
           checks in full. */
        if (!reader_mapping)
            map_checked = 0;
        return;
    }
    stage_uses++;
    struct file_map_run *runs =
        (struct file_map_run *)read_aligned(covers->stage_now);
    const int n = file_map(fd, index_data, (off_t)index_slots * SLOT_SIZE,
                           &tried, runs, MAP_RUNS);
    /* The reader may have taken the map while this waited on the disk: tried
       again while the map stays stale. */
    if (reader_mapping)
        tried.gen = covers->map.gen;
    else if (n == map_checked
             && !memcmp(runs, covers->runs, n * sizeof(*runs)))
        covers->map = tried;
    close(fd);
}

/* The disk is on for a read before a frame: flash that is on, never a hard
   disk, whose seek would hold the wheel; any active disk where flash isn't
   told apart. */
static bool disk_on(void)
{
#if FLASH_WAKES
    return ata_disk_isssd() && ata_disk_is_on();
#else
    return storage_disk_is_active();
#endif
}
#endif /* HAVE_FILE_MAP */

/* No place below it is empty (place_to_fill()). */
static int fill_from;

static void forget(void)
{
    forgets++;
    to_read_count = to_read_next = 0;
    if (covers)
    {
        memset(covers->slot, 0xff, sizeof(covers->slot));
        memset(covers->first, 0xff, sizeof(covers->first));
    }
    fill_from = 0;
}

/* Loads or frees the tables of Artist Covers' and Playlist Covers' rows to
   match their settings while the covers' memory is taken; loads only with
   music stopped. With again, loads them anew, as the table of years or the
   covers' file was made again and they are by album numbers. */
static void tables_apply(bool again)
{
    const bool artists = covers && global_settings.artist_covers;
    const bool playlists = covers && global_settings.playlist_covers;
    const bool quiet = audio_status() == 0;
    if (!artists)
        artist_rows_free();
    else if ((again || (!artist_rows_loaded() && !artists_refused)) && quiet)
        artists_refused = !artist_rows_load();
    if (!playlists)
        lp_rows_free();
    else if ((again || (!lp_rows_loaded() && !playlists_refused)) && quiet)
        playlists_refused = !lp_rows_load();
}

static void tables_load(void)
{
    artists_refused = playlists_refused = false;
    tables_apply(true);
}

static void tables_free(void)
{
    artist_rows_free();
    lp_rows_free();
}

/* File entries are read this many at a time into a static buffer, off the
   UI's stack, by list_covers_load() and list_covers_which(), never at once. */
#define ENTRIES_STRETCH 64
static struct file_entry entries_stretch[ENTRIES_STRETCH];

/* Loads the index for the table of years as it is, and maps the covers on
   the disk. The reader is done first with the old index and map. */
void list_covers_load(void)
{
    album_header_reader_wait();
    /* Cover Flow, the headers and Now Playing use the covers' songs whether
       the lists have covers or not. */
    album_header_cover_table_load();
    if (index_handle > 0)
        index_handle = core_free(index_handle);
    index_count = 0;
#ifdef HAVE_FILE_MAP
    if (covers)
        covers->map.runs = 0;
    map_checked = 0;
    remap_wanted = false;
#endif
    const int count = album_years_count();
    if (!covers || count <= 0)
    {
        tables_load();
        return;
    }
    struct file_header h;
    int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
    {
        tables_load();
        return;
    }
    if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == COVERS_MAGIC
        && (h.version == COVERS_VERSION || h.version == COVERS_VERSION_1)
        && h.side == SIDE
        && h.commitid == tagcache_get_commitid() && h.count == (uint32_t)count
        && h.table == album_years_hash())
        index_handle = core_alloc(count * sizeof(uint16_t));
    if (index_handle > 0)
    {
        /* ENTRIES_STRETCH entries a read */
        struct file_entry *e = entries_stretch;
        int n = 0;
        while (n < count)
        {
            const ssize_t got = read(fd, e, MIN(count - n, ENTRIES_STRETCH)
                                            * sizeof(*e));
            if (got < (ssize_t)sizeof(*e))
                break;
            uint16_t *slots = core_get_data(index_handle);
            for (size_t k = 0; k < got / sizeof(*e); k++)
                slots[n++] = e[k].slot < h.slots ? e[k].slot
                             : e[k].reason && e[k].reason <= REASON_MOST
                             ? REASON_SLOT + e[k].reason : NO_SLOT;
        }
        if (n == count)
        {
            index_count = count;
            index_table = h.table;
            index_data = data_start(count);
            index_slots = h.slots;
#ifdef HAVE_FILE_MAP
            if (index_slots > 0)
                map_covers(fd, false);
#endif
        }
        else
            index_handle = core_free(index_handle);
    }
    close(fd);
    forget();
    tables_load();
}

size_t list_covers_index_bytes(void)
{
    return index_handle > 0 ? (size_t)index_count * sizeof(uint16_t) : 0;
}

/* Takes the covers' memory, which the audio buffer gives way for: never
   while music plays, which it would stop. */
static void take(void)
{
    const int handle = core_alloc_ex(sizeof(struct covers), &buflib_ops_locked);
    if (handle > 0)
    {
        covers_handle = handle;
        covers = core_get_data(handle);
#ifdef HAVE_FILE_MAP
        memset(&covers->map, 0, sizeof(covers->map));
#endif
        memset(covers->slot, 0xff, sizeof(covers->slot));
        memset(covers->first, 0xff, sizeof(covers->first));
        fill_from = 0;
        for (int i = 0; i < KEPT; i++)
        {
            covers->newer[i] = (i + 1) % KEPT;
            covers->older[i] = (i + KEPT - 1) % KEPT;
        }
        covers->oldest = 0;
        memset(covers->made, 0, sizeof(covers->made));
        list_covers_load();
    }
    else
        refused = true;
}

static void let_go(void)
{
    /* The reader may be writing into them. */
    album_header_reader_wait();
    tables_free();
    if (index_handle > 0)
        index_handle = core_free(index_handle);
    index_count = 0;
    core_free(covers_handle);
    covers_handle = 0;
    covers = NULL;
}

bool list_covers_wanted(void)
{
    return global_settings.list_covers && global_settings.album_art != AA_OFF;
}

void list_covers_apply(void)
{
    const bool wanted = list_covers_wanted();
    if (!wanted)
    {
        refused = pending = false;
        if (covers)
            let_go();
        return;
    }
    if (covers)
    {
        tables_apply(false);
        return;
    }
    if (refused)
        return;
    /* take() would stop the music: taken once it stops. */
    pending = audio_status() != 0;
    if (!pending)
        take();
}

void list_covers_changed(bool on)
{
    (void)on;
    refused = artists_refused = playlists_refused = false;
    list_covers_apply();
}

bool list_covers_taken(void)
{
    return covers != NULL;
}

/* The index is loaded and of the table of years as it is. */
static bool index_ready(void)
{
    return index_handle > 0 && album_years_count() == index_count
           && album_years_hash() == index_table;
}

bool list_covers_on(void)
{
    return covers && global_settings.album_art != AA_OFF && index_ready();
}

void list_covers_forget(void)
{
    forget();
    /* The file is made again at the next Updating Library, and playlists'
       collages are chosen again, as an album's cover was found or gone. */
    close(open(COVERS_TODO, O_WRONLY | O_CREAT | O_TRUNC, 0666));
    lp_covers_changed();
    menu_slideshow_forget();
    /* Smart Mixes' mosaics are of the old covers: checked again, each by its
       covers. */
    smart_mixes_mosaics_forget();
}

/* The album's slot in the file, -1 for none or none known, as with a file of
   another table. Without a slot, why its picture isn't shown goes into
   *reason if given. */
static int slot_reason(int no, int *reason)
{
    if (!covers || no < 0 || no >= index_count || !index_ready())
        return -1;
    const int slot = ((const uint16_t *)core_get_data(index_handle))[no];
    if (slot > REASON_SLOT && slot <= REASON_SLOT + REASON_MOST)
    {
        if (reason)
            *reason = slot - REASON_SLOT;
        return -1;
    }
    return slot == NO_SLOT ? -1 : slot;
}

static int slot_of(int no)
{
    return slot_reason(no, NULL);
}

/* The place of a slot >= 0, -1 for none; a slot is in one place at most. */
static int kept_place(int slot)
{
    for (int i = covers->first[slot & (KEPT_LISTS - 1)]; i >= 0; i = covers->next[i])
    {
        if (covers->slot[i] == slot)
            return i;
    }
    return -1;
}

/* Marks a place drawn or read in this frame: the newest in the ring. */
static void touch(int place)
{
    covers->shown[place] = frame;
    if (place == covers->oldest)
    {
        covers->oldest = covers->newer[place];
        return;
    }
    covers->newer[covers->older[place]] = covers->newer[place];
    covers->older[covers->newer[place]] = covers->older[place];
    const int oldest = covers->oldest, newest = covers->older[oldest];
    covers->newer[newest] = place;
    covers->older[place] = newest;
    covers->newer[place] = oldest;
    covers->older[oldest] = place;
}

/* Gives a place a slot's cover, read in this frame. */
static void fill(int place, int slot)
{
    const int was = covers->slot[place];
    if (was >= 0)
    {
        int16_t *link = &covers->first[was & (KEPT_LISTS - 1)];
        while (*link >= 0 && *link != place)
            link = &covers->next[*link];
        if (*link == place)
            *link = covers->next[place];
    }
    covers->slot[place] = slot;
    /* Of 16 bits, a slot past 32767 wraps below 0, which leaves the place
       empty. */
    if (covers->slot[place] >= 0)
    {
        int16_t *first = &covers->first[slot & (KEPT_LISTS - 1)];
        covers->next[place] = *first;
        *first = place;
    }
    else
        fill_from = MIN(fill_from, place);
    touch(place);
}

/* Gives a place a slot's cover, as the file has it. */
static void fill_from_file(int place, int slot, const unsigned char *data)
{
    memcpy(covers->pixels[place], data, COVER_BYTES);
#ifdef HAVE_VIDEOS_MENU
    const struct video_cover *const video = (const struct video_cover *)data;
    /* A damaged file's sides could reach past the pixels. */
    const bool fits = video->w <= SIDE && video->h > 0 && video->h <= SIDE;
    covers->sides[place][0] = fits ? video->w : 0;
    covers->sides[place][1] = video->h;
#endif
    fill(place, slot);
}

/* Adds a slot to a list once, while there is room. */
static void want(slot_num *list, int *count, int slot)
{
    for (int i = 0; i < *count; i++)
    {
        if (list[i] == slot)
            return;
    }
    if (*count < WANTED_MAX)
        list[(*count)++] = slot;
}

int list_covers_get(int no, const fb_data **pixels)
{
    int reason = 0;
    const int slot = slot_reason(no, &reason);
    if (slot < 0)
        return reason && cover_caution_on() ? LIST_COVER_UNSUPPORTED
                                            : LIST_COVER_NOTE;
    const int place = kept_place(slot);
    if (place >= 0)
    {
        touch(place);
        *pixels = covers->pixels[place];
        return LIST_COVER_PIXELS;
    }
    want(lacking, &lacking_count, slot);
    return LIST_COVER_NOTE;
}

/* Set while list_covers_draw_soon() counts the rows' covers: a collage then
   only notes what it lacks, and is made as the frame draws it. */
static bool rows_counted;

/* bounds[i] = i * SIDE / n for i from 0 to n, by steps without a divide */
static void collage_bounds(uint8_t *bounds, int n)
{
    const int q = SIDE / n, rem = SIDE % n;
    int at = 0, carry = 0;
    for (int i = 0; i < n; i++)
    {
        bounds[i] = at;
        at += q;
        carry += rem;
        if (carry >= n)
        {
            carry -= n;
            at++;
        }
    }
    bounds[n] = at;
}

/* A quarter is a cover shrunk by averaging; a half is its middle columns. */
static void collage_quarter(const fb_data *src, fb_data *out, int ox, int oy,
                            int w, int h)
{
    /* In 65536ths, as the slides are shrunk: the CPU has no divide. */
    static uint32_t recip[10];
    if (!recip[1])
    {
        for (int n = 1; n < (int)ARRAYLEN(recip); n++)
            recip[n] = (65536 + n / 2) / n;
    }
    uint8_t xs[SIDE + 1], ys[SIDE + 1];
    collage_bounds(xs, w);
    collage_bounds(ys, h);
    for (int y = 0; y < h; y++)
    {
        const int y0 = ys[y], y1 = MAX(ys[y + 1], y0 + 1);
        for (int x = 0; x < w; x++)
        {
            const int x0 = xs[x], x1 = MAX(xs[x + 1], x0 + 1);
            uint32_t r = 0, g = 0, b = 0;
            for (int sy = y0; sy < y1; sy++)
            {
                for (int sx = x0; sx < x1; sx++)
                {
                    const fb_data p = src[sy * SIDE + sx];
                    r += p >> 11;
                    g += (p >> 5) & 0x3f;
                    b += p & 0x1f;
                }
            }
            const uint32_t k = recip[MIN((x1 - x0) * (y1 - y0),
                                         (int)ARRAYLEN(recip) - 1)];
            out[(oy + y) * SIDE + ox + x] =
                (fb_data)(((r * k + 0x8000) >> 16) << 11
                          | ((g * k + 0x8000) >> 16) << 5
                          | ((b * k + 0x8000) >> 16));
        }
    }
}

static void collage_half(const fb_data *src, fb_data *out, int ox, int w)
{
    const int from = (SIDE - w) / 2;
    for (int y = 0; y < SIDE; y++)
        memcpy(&out[y * SIDE + ox], &src[y * SIDE + from], w * sizeof(*out));
}

/* The collage already made of these covers, -1 for none. */
static int collage_made(const int *places, const int *slots, int k)
{
    for (int i = 0; i < COLLAGES; i++)
    {
        const struct collage_made *m = &covers->made[i];
        if (m->k != k || m->forgets != forgets || m->stage_uses != stage_uses)
            continue;
        int c = 0;
        while (c < k && m->place[c] == places[c] && m->slot[c] == slots[c])
            c++;
        if (c == k)
            return i;
    }
    return -1;
}

int list_covers_collage(const int *albums, int n, const fb_data **pixels)
{
    if (!covers)
        return LIST_COVER_NOTE;
    int places[ALBUM_HEADER_COLLAGE], slots[ALBUM_HEADER_COLLAGE], k = 0;
    bool missing = false;
    for (int i = 0; i < n && k < ALBUM_HEADER_COLLAGE; i++)
    {
        /* Albums without a cover in the file are left out. */
        const int slot = slot_of(albums[i]);
        if (slot < 0)
            continue;
        const int place = kept_place(slot);
        if (place < 0)
        {
            want(lacking, &lacking_count, slot);
            missing = true;
        }
        else
            touch(place);
        slots[k] = slot;
        places[k++] = place;
    }
    /* The note shows until every cover of it has been read. */
    if (k == 0 || missing || rows_counted)
        return LIST_COVER_NOTE;
    if (k == 1)
    {
        *pixels = covers->pixels[places[0]];
        return LIST_COVER_PIXELS;
    }
    fb_data *const stage = (fb_data *)read_aligned(covers->stage_now);
    int made = collage_made(places, slots, k);
    if (made >= 0)
    {
        covers->made[made].shown = frame;
        *pixels = stage + made * SIDE * SIDE;
        return LIST_COVER_PIXELS;
    }
    /* Into the one drawn longest ago. */
    made = 0;
    for (int i = 1; i < COLLAGES; i++)
    {
        if ((int32_t)(covers->made[i].shown - covers->made[made].shown) < 0)
            made = i;
    }
    fb_data *out = stage + made * SIDE * SIDE;
    const int h = SIDE / 2, r = SIDE - h;
    if (k == 2)
    {
        collage_half(covers->pixels[places[0]], out, 0, h);
        collage_half(covers->pixels[places[1]], out, h, r);
    }
    else if (k == 3)
    {
        collage_half(covers->pixels[places[0]], out, 0, h);
        collage_quarter(covers->pixels[places[1]], out, h, 0, r, h);
        collage_quarter(covers->pixels[places[2]], out, h, h, r, r);
    }
    else
    {
        collage_quarter(covers->pixels[places[0]], out, 0, 0, h, h);
        collage_quarter(covers->pixels[places[1]], out, h, 0, r, h);
        collage_quarter(covers->pixels[places[2]], out, 0, h, h, r);
        collage_quarter(covers->pixels[places[3]], out, h, h, r, r);
    }
    struct collage_made *m = &covers->made[made];
    for (int i = 0; i < k; i++)
    {
        m->place[i] = places[i];
        m->slot[i] = slots[i];
    }
    m->k = k;
    m->forgets = forgets;
    m->stage_uses = stage_uses;
    m->shown = frame;
    *pixels = out;
    return LIST_COVER_PIXELS;
}

#ifdef HAVE_VIDEOS_MENU
/* Of the videos' file, as list_covers_videos() found it */
static int video_count = -1;

bool list_covers_videos(void)
{
    video_count = list_covers_wanted() && covers ? video_covers_count() : -1;
    return video_count >= 0;
}

int list_covers_video(int cover, const fb_data **pixels)
{
    if (!covers || cover < 1 || cover > video_count)
        return LIST_COVER_NONE;
    const int slot = VIDEO_SLOT + cover - 1;
    const int place = kept_place(slot);
    if (place < 0)
    {
        want(lacking, &lacking_count, slot);
        return LIST_COVER_NONE;
    }
    touch(place);
    *pixels = covers->pixels[place];
    const uint8_t *const sides = covers->sides[place];
    return sides[0] ? LIST_COVER_SIDES(sides[0], sides[1]) : LIST_COVER_NONE;
}

void list_covers_video_ahead(int cover)
{
    if (covers && cover >= 1 && cover <= video_count
        && kept_place(VIDEO_SLOT + cover - 1) < 0)
        want(ahead, &ahead_count, VIDEO_SLOT + cover - 1);
}

void list_covers_videos_made(void)
{
    forget();
}
#endif

void list_covers_ahead(int no)
{
    const int slot = slot_of(no);
    if (slot >= 0 && kept_place(slot) < 0)
        want(ahead, &ahead_count, slot);
}

void list_covers_frame(void)
{
    frame++;
    lacking_count = ahead_count = 0;
    asked = false;
    /* The covers read so far are drawn in this frame. */
    came = false;
}

static int cmp_slot(const void *a, const void *b)
{
    return *(const slot_num *)a - *(const slot_num *)b;
}

#if FLASH_WAKES
static void wake_ahead(void);
#endif

void list_covers_input(void)
{
    last_input = current_tick;
#if FLASH_WAKES
    /* Flash asleep is woken at any button, the wheel's first step too, so it
       is on by the next frames; never a hard disk (wake_ahead()). */
    if (covers)
        wake_ahead();
#endif
}

/* The sooner of a wait for a button as get_action() takes it, and ticks. */
static int sooner(int timeout, int ticks)
{
    ticks = MAX(ticks, 0);
    return timeout < 0 || timeout > ticks ? ticks : timeout;
}

/* Asks for what the frame lacked, then for the rows next to it, each in the
   file's order, in place of what was asked before, which the wheel has
   passed. The rows next to it only from a disk that is on. */
static void ask(void)
{
    asked = true;
    const int ahead_n = storage_disk_is_active() ? ahead_count : 0;
    memcpy(to_read, lacking, lacking_count * sizeof(*lacking));
    qsort(to_read, lacking_count, sizeof(*to_read), cmp_slot);
    memcpy(to_read + lacking_count, ahead, ahead_n * sizeof(*ahead));
    qsort(to_read + lacking_count, ahead_n, sizeof(*to_read), cmp_slot);
    to_read_next = 0;
    to_read_count = lacking_count + ahead_n;
    if (to_read_count > 0)
        album_header_reader_start();
}

#if FLASH_WAKES
/* Wakes flash asleep or off through the storage's thread
   (storage_wake_ahead()), the UI not waiting, so that the covers come with
   the next frame. Once until it is on, again WAKE_AGAIN later. A disk that
   spins isn't: it spins up as the reader reads. While flash comes on, the
   storage's thread holds the disk's lock, so a read of the UI's waits for
   it, 35-50 ms, a frame, as it would to wake it itself. */
#define WAKE_AGAIN (2 * HZ)
static bool waking;
static long waking_tick;

static void wake_ahead(void)
{
    if (storage_disk_is_active() || !ata_disk_isssd())
        return;
    if (!waking || TIME_AFTER(current_tick, waking_tick + WAKE_AGAIN))
    {
        waking = true;
        waking_tick = current_tick;
        storage_wake_ahead();
    }
}

/* Once the disk is on, it is woken again only after it sleeps or goes off. */
static void woken(void)
{
    if (waking && storage_disk_is_active())
        waking = false;
}
#endif /* FLASH_WAKES */

void list_covers_opened(void)
{
#if FLASH_WAKES
    if (covers)
        wake_ahead();
#endif
#ifdef HAVE_FILE_MAP
    if (covers && disk_on())
        map_current_now();
#endif
}

/* Has the reader map again soon (list_covers_remap_soon()). Only for flash
   that is on, which frames read: a hard disk's covers come from the reader,
   which maps them itself. With limited, once a second at most. */
static void remap_soon(bool limited)
{
#ifdef HAVE_FILE_MAP
    if (!covers || reader_mapping || remap_wanted || map_checked <= 0
        || file_map_current(&covers->map) || !disk_on()
        || (limited && TIME_BEFORE(current_tick, remap_asked + HZ)))
        return;
    remap_asked = current_tick;
    remap_wanted = true;
    /* This first ends the moving cover's thread on the COP, so that a
       codec's decoder there finds its slot. */
    album_header_reader_start();
#else
    (void)limited;
#endif
}

void list_covers_remap_soon(void)
{
    remap_soon(false);
}

int list_covers_timeout(int timeout)
{
    if (!covers)
        return timeout;
#if FLASH_WAKES
    woken();
#endif
    /* Asked for once the wheel rests and no button waits; as it turns, each
       frame reads its own (list_covers_draw_soon()). */
    const long rest = last_input + AT_REST;
    const bool turning = TIME_BEFORE(current_tick, rest);
    const bool to_ask = lacking_count + ahead_count > 0 && !asked;
    if (to_ask && !turning && button_queue_empty())
        ask();
    /* The files changed as the list rests, as when the status is saved
       while music plays: mapped again now, not by a frame as the wheel
       turns. */
    if (!turning)
        remap_soon(true);
    /* Woken as the wheel rests, to ask, and to draw what has come. */
    if (turning && (to_ask || to_read_next < to_read_count || came))
        return sooner(timeout, rest - current_tick);
    if (to_read_next < to_read_count)
        timeout = sooner(timeout, POLL);
    return timeout;
}

bool list_covers_poll(void)
{
    /* Drawn once no button waits and the wheel rests: a frame as it turns
       would hold its next step up, whose own frame draws them. */
    if (!covers || !came || !button_queue_empty() || wheel_turning())
        return false;
    came = false;
    return true;
}

bool list_covers_to_read(void)
{
    if (!covers)
        return false;
#ifdef HAVE_FILE_MAP
    /* The map whatever the buttons: it is short, and the next frames use it. */
    if (remap_wanted)
        return true;
#endif
    /* None while a button waits: the UI goes first. */
    return to_read_next < to_read_count && button_queue_empty();
}

void list_covers_cancel(void)
{
    to_read_count = to_read_next = 0;
}

/* The place a cover is read into: an empty one, or else the one drawn
   longest ago, never one shown in this frame. -1 for none. */
static int place_to_fill(void)
{
    for (int i = fill_from; i < KEPT; i++)
    {
        if (covers->slot[i] < 0)
        {
            fill_from = i;
            return i;
        }
    }
    fill_from = KEPT;
    /* The lowest place of those last shown in the ring's oldest frame. */
    const int oldest = covers->oldest;
    const uint32_t then = covers->shown[oldest];
    if (then == frame)
        return -1;
    int place = oldest;
    for (int i = covers->newer[oldest]; i != oldest && covers->shown[i] == then;
         i = covers->newer[i])
        place = MIN(place, i);
    return place;
}

/* Reads by the file's name, from open to close. */
static bool read_by_name(off_t pos, ssize_t size, unsigned char *stage)
{
    const int fd = open(COVERS_FILE, O_RDONLY);
    const bool ok = fd >= 0 && lseek(fd, pos, SEEK_SET) == pos
                    && read(fd, stage, size) == size;
    if (fd >= 0)
        close(fd);
    return ok;
}

/* Whether the covers a frame lacks can be read before it is drawn: by the
   file's sectors with a good map, made again first if the files changed,
   from a disk that is on, as one coming on would hold the UI as long. Flash
   asleep is woken meanwhile for the next frame; a hard disk is left to the
   reader. The simulator reads by name, which costs it nothing, and videos'
   covers are read so everywhere, as their few rows are soon all kept. */
static bool reads_now(bool video)
{
#if defined(HAVE_FILE_MAP)
    /* No map checked, or a read by it failed with the files as they are: the
       reader reads by name. */
    const bool stale = !video && !file_map_current(&covers->map);
    if (!video && (map_checked <= 0 || (covers->map.runs <= 0 && !stale)))
        return false;
    if (!disk_on())
    {
#if FLASH_WAKES
        wake_ahead();
#endif
        return false;
    }
    if (stale)
        map_current_now();
    return video || (covers->map.runs > 0 && file_map_current(&covers->map));
#elif defined(SIMULATOR)
    (void)video;
    return true;
#else
    (void)video;
    return false;
#endif
}

static bool read_now(int first, int n, unsigned char *stage)
{
#ifdef HAVE_VIDEOS_MENU
    if (IS_VIDEO(first))
        return video_covers_read(first - VIDEO_SLOT, n, stage);
#endif
    const off_t pos = index_data + (off_t)first * SLOT_SIZE;
    const ssize_t size = n * SLOT_SIZE;
#if defined(HAVE_FILE_MAP)
    const int rc = file_read_mapped(&covers->map, covers->runs, pos, size, stage);
    if (rc == 0)
        return true;
    /* The files changed meanwhile, or the read failed: the reader reads by
       name until they change and the map is made again. */
    covers->map.runs = 0;
    return false;
#else
    return read_by_name(pos, size, stage);
#endif
}

void list_covers_draw_soon(struct gui_synclist *list)
{
    if (!covers || !list->callback_get_cover)
        return;
    /* Each row's lacking cover is wanted, as the frame will. */
    const int start = list->start_item[SCREEN_MAIN];
    const int end = MIN(start + list_get_nb_lines(list, SCREEN_MAIN),
                        list->nb_items);
    rows_counted = true;
    for (int row = start; row < end; row++)
    {
        const fb_data *pixels;
        /* The top row shows its group's, pinned (list_pinned_row()). */
        const int pinned = row == start ? list_pinned_row(list, start) : -1;
        list->callback_get_cover(pinned >= 0 ? pinned : row, list->data, &pixels);
    }
    rows_counted = false;
    slot_num now[WANTED_MAX];
    const int count = lacking_count;
    memcpy(now, lacking, count * sizeof(*now));
    /* The frame counts again what still lacks as it draws. */
    lacking_count = 0;
    if (count == 0 || !reads_now(IS_VIDEO(now[0])))
        return;

    /* In the file's order, so that neighbours share a read. Unyielding, a
       screen's took 1.7 ms on the iPod; yielding lost the CPU for longer. */
    qsort(now, count, sizeof(*now), cmp_slot);
    stage_uses++;
    unsigned char *stage = read_aligned(covers->stage_now);
    const unsigned long start_us = usec_now();
#if READS_SPIN
    ata_spin_waits(true);
#endif
    for (int k = 0, n; k < count && usec_now() - start_us < DRAW_SOON_US; k += n)
    {
        const int first = now[k];
        n = 1;
        while (k + n < count && now[k + n] - first < READ_NOW_COVERS)
            n++;
        const int last = now[k + n - 1];
        if (!read_now(first, last - first + 1, stage))
            break;
        for (int i = k; i < k + n; i++)
        {
            /* The reader may have read it as this waited on the disk. */
            if (kept_place(now[i]) >= 0)
                continue;
            const int place = place_to_fill();
            if (place < 0)
                break;
            fill_from_file(place, now[i], stage + (now[i] - first) * SLOT_SIZE);
        }
    }
#if READS_SPIN
    ata_spin_waits(false);
#endif
}

/* Reads the next slot asked for that isn't kept, and those after it within
   READ_COVERS, in one read. The slots are taken before the read, as lists
   ask for others while it waits on the disk; the index isn't made again
   while lists show. By sectors if mapped, else by name. Only as the wheel
   rests: while it turns, what was asked is dropped, asked again at rest,
   and each frame reads its own. A remap asked for goes first either way. */
void list_covers_read(void)
{
#ifdef HAVE_FILE_MAP
    /* Mapped again as asked, whether the wheel turns or not: frames don't
       read by the stale map meanwhile. */
    if (remap_wanted)
    {
        remap_wanted = false;
#if READ_YIELDS
        ata_dma_yield_always(true);
#endif
        reader_mapping = true;
        if (!file_map_current(&covers->map))
            map_again();
        reader_mapping = false;
#if READ_YIELDS
        ata_dma_yield_always(false);
#endif
        return;
    }
#endif
    if (wheel_turning())
    {
        list_covers_cancel();
        return;
    }
    slot_num batch[READ_COVERS] = { 0 };
    int n = 0, first = -1, last = -1;
    while (to_read_next < to_read_count && n < READ_COVERS)
    {
        const int slot = to_read[to_read_next];
        if (first < 0)
        {
            to_read_next++;
            if (kept_place(slot) < 0)
                batch[n++] = first = last = slot;
        }
        else if (slot > last && slot - first < READ_COVERS)
        {
            to_read_next++;
            batch[n++] = last = slot;
        }
        else
            break;
    }
    if (n == 0)
        return;

    const unsigned forgets_then = forgets;
    unsigned char *stage = read_aligned(covers->stage);
    const ssize_t size = (last - first + 1) * SLOT_SIZE;
    const off_t pos = index_data + (off_t)first * SLOT_SIZE;
    /* Behind the UI (album_header.c): the CPU is the UI's as each transfer
       starts, rather than waited out on flash as such threads do a while. */
#if READ_YIELDS
    ata_dma_yield_always(true);
#endif
    bool ok = false;
#ifdef HAVE_VIDEOS_MENU
    if (IS_VIDEO(first))
        ok = video_covers_read(first - VIDEO_SLOT, last - first + 1, stage);
#endif
#ifdef HAVE_FILE_MAP
    reader_mapping = true;
    /* Mapped again if the files changed since; a turning wheel returned
       above. */
    if (!IS_VIDEO(first) && !file_map_current(&covers->map))
        map_again();
    if (!IS_VIDEO(first) && covers->map.runs > 0)
    {
        ok = !file_read_mapped(&covers->map, covers->runs, pos, size, stage);
        /* The files changed meanwhile, or it failed: by name until they
           change again; this read too, unless the wheel has turned. */
        if (!ok)
            covers->map.runs = 0;
    }
    reader_mapping = false;
#endif
    if (!ok && !IS_VIDEO(first) && !wheel_turning())
        ok = read_by_name(pos, size, stage);
#if READ_YIELDS
    ata_dma_yield_always(false);
#endif
    if (!ok || forgets != forgets_then || !covers)
        return;
    for (int i = 0; i < n; i++)
    {
        const int slot = batch[i];
        if (kept_place(slot) >= 0)
            continue;
        const int place = place_to_fill();
        if (place < 0)
            break;
        fill_from_file(place, slot, stage + (slot - first) * SLOT_SIZE);
        came = true;
    }
    /* The UI's turn before the next read, as in Cover Flow's loader. */
    yield();
}

bool list_covers_stale(void)
{
    /* Made whether the setting is on or not, so that turning it on shows
       them at once; never without the database in RAM to make them from. */
    const struct tagcache_stat *tc = tagcache_get_stat();
    if (!tc->ready || !tc->ramcache)
        return false;
    if (file_exists(COVERS_TODO))
        return true;
    struct file_header h;
    const int fd = open(COVERS_FILE, O_RDONLY);
    bool made = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                && h.magic == COVERS_MAGIC && h.version == COVERS_VERSION
                && h.side == SIDE && h.commitid == tagcache_get_commitid();
    if (fd >= 0)
        close(fd);
    /* And of the table of years once made, which changes without a commit
       (a show's last episode deleted). make_none()'s fits any table. */
    if (made && h.count > 0 && album_years_ready())
        made = h.count == (uint32_t)album_years_count()
               && h.table == album_years_hash()
               && h.rule == (album_years_compilations_hash() ^ COVERS_RULE)
               && album_header_cover_table_current();
    return !made;
}

bool list_covers_which(uint8_t *bits, int count)
{
    memset(bits, 0, count / 8 + 1);
    struct file_header h;
    const int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    /* Versions 1 and 2 have the same entries: either is read. */
    bool ok = read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == COVERS_MAGIC
              && (h.version == COVERS_VERSION_1 || h.version == COVERS_VERSION)
              && h.side == SIDE
              && h.commitid == tagcache_get_commitid()
              && (h.count == 0 /* make_none()'s: of any table */
                  || (h.count == (uint32_t)count && h.table == album_years_hash()));
    /* ENTRIES_STRETCH at a time, as list_covers_load() reads them. */
    struct file_entry *e = entries_stretch;
    for (int n = 0; ok && n < (int)h.count; )
    {
        const int k = MIN((int)h.count - n, ENTRIES_STRETCH);
        ok = read(fd, e, k * sizeof(*e)) == (ssize_t)(k * sizeof(*e));
        for (int i = 0; ok && i < k; i++, n++)
        {
            if (e[i].slot < h.slots)
                bits[n >> 3] |= 1 << (n & 7);
        }
    }
    close(fd);
    return ok;
}

/* An album's key, as Cover Flow keys albums, from the names in memory. */
static uint64_t album_key(int no)
{
    static char name[MAX_PATH], artist[MAX_PATH];
    if (!tagcache_tag_string(tag_album, album_years_album(no), name, sizeof(name)))
        name[0] = '\0';
    if (!tagcache_tag_string(tag_albumartist, album_years_artist(no), artist,
                             sizeof(artist)))
        artist[0] = '\0';
    return itunesdb_album_key(name, artist, NULL);
}

uint64_t list_covers_album_key(int no)
{
    return album_key(no);
}

/* A hash of what a cover is made of, as its frame and slide are: another
   after a sync that changed it, or Updating Library's folder image again. */
static uint32_t art_source(const struct itunesdb_art *art)
{
    uint32_t h = 2166136261u;
    for (const char *p = art->path; *p; p++)
        h = (h ^ (unsigned char)*p) * 16777619u;
    const uint32_t parts[] = {
        art->offset, art->width, art->height, art->slide, art->colour
    };
    for (size_t i = 0; i < ARRAYLEN(parts); i++)
        h = (h ^ parts[i]) * 16777619u;
    return h | 1;
}

uint32_t list_covers_source(const struct itunesdb_art *art)
{
    return art_source(art);
}

/* Centres a w by h picture on white, as Finder makes covers square. */
static void centre(fb_data *pixels, int w, int h)
{
    const int left = (SIDE - w) / 2, top = (SIDE - h) / 2;
    for (int y = h - 1; y >= 0; y--)
        memmove(&pixels[(top + y) * SIDE + left], &pixels[y * w],
                w * sizeof(*pixels));
    for (int y = 0; y < SIDE; y++)
    {
        for (int x = 0; x < SIDE; x++)
        {
            if (y < top || y >= top + h || x < left || x >= left + w)
                pixels[y * SIDE + x] = LCD_WHITE;
        }
    }
}

/* Shrinks a slide, w by h a column after another as Cover Flow has them,
   into a cover by rows: each pixel the mean of the slide's pixels it covers,
   in 65536ths since the CPU has no divide. */
#define BOX_MAX 64
static void shrink(const fb_data *slide, int w, int h, fb_data *out,
                   int *out_w, int *out_h)
{
    static uint32_t recip[BOX_MAX + 1];
    if (!recip[1])
    {
        for (int n = 1; n <= BOX_MAX; n++)
            recip[n] = (65536 + n / 2) / n;
    }
    const int big = MAX(w, h);
    const int ow = MAX(1, (SIDE * w + big / 2) / big);
    const int oh = MAX(1, (SIDE * h + big / 2) / big);
    /* Each row's first line of the slide, and the end's; oh <= SIDE. */
    int row_y[SIDE + 1];
    for (int oy = 0; oy <= oh; oy++)
        row_y[oy] = oy * h / oh;
    for (int ox = 0; ox < ow; ox++)
    {
        const int x0 = ox * w / ow, x1 = MAX((ox + 1) * w / ow, x0 + 1);
        for (int oy = 0; oy < oh; oy++)
        {
            const int y0 = row_y[oy], y1 = MAX(row_y[oy + 1], y0 + 1);
            uint32_t r = 0, g = 0, b = 0;
            for (int x = x0; x < x1; x++)
            {
                const fb_data *p = slide + x * h;
                for (int y = y0; y < y1; y++)
                {
                    r += p[y] >> 11;
                    g += (p[y] >> 5) & 0x3f;
                    b += p[y] & 0x1f;
                }
            }
            const uint32_t k = recip[MIN((x1 - x0) * (y1 - y0), BOX_MAX)];
            out[oy * ow + ox] = (fb_data)(((r * k + 0x8000) >> 16) << 11
                                          | ((g * k + 0x8000) >> 16) << 5
                                          | ((b * k + 0x8000) >> 16));
        }
    }
    *out_w = ow;
    *out_h = oh;
}

static void shrink_slide(const fb_data *slide, int w, int h, fb_data *out)
{
    int ow, oh;
    shrink(slide, w, h, out, &ow, &oh);
    if (ow < SIDE || oh < SIDE)
        centre(out, ow, oh);
}

#ifdef HAVE_VIDEOS_MENU
void list_covers_shrink(const fb_data *columns, int w, int h, fb_data *out,
                        int *out_w, int *out_h)
{
    shrink(columns, w, h, out, out_w, out_h);
}
#endif

/* Makes a cover into out from its slide, or from its frame without one. */
static bool make_cover(const struct itunesdb_art *art, fb_data *out,
                       unsigned char *slide)
{
    int w, h;
    if (art->slide > 0 && itunesdb_load_slide(art, slide, &w, &h) > 0)
    {
        shrink_slide((const fb_data *)slide, w, h, out);
        return true;
    }
    struct bitmap bm;
    memset(&bm, 0, sizeof(bm));
    bm.width = SIDE;
    bm.height = SIDE;
    bm.data = (unsigned char *)out;
    if (itunesdb_load_small_art(art, &bm, sizeof(bm) + SLOT_SIZE) < 0)
        return false;
    if (bm.width < SIDE || bm.height < SIDE)
        centre(out, bm.width, bm.height);
    return true;
}

/* Albums with covers by date, those of a date by number, which goes by
   name: as Albums by year has them. */
static int cmp_by_year(const void *a, const void *b)
{
    const int x = *(const uint16_t *)a, y = *(const uint16_t *)b;
    /* Albums without a date go last. */
    const uint32_t ox = album_date_order(album_years_date(x)) - 1;
    const uint32_t oy = album_date_order(album_years_date(y)) - 1;
    if (ox != oy)
        return ox < oy ? -1 : 1;
    return x - y;
}

/* The old entries, whose numbers cmp_old_key() sorts by key. */
static const struct file_entry *old_entries;
static int cmp_old_key(const void *a, const void *b)
{
    const uint64_t x = old_entries[*(const uint16_t *)a].key;
    const uint64_t y = old_entries[*(const uint16_t *)b].key;
    return (x > y) - (x < y);
}

/* The old album of a key and source with a cover, -1 for none. */
static int old_cover(const uint16_t *by_key, int n, uint64_t key, uint32_t source)
{
    int lo = 0, hi = n;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (old_entries[by_key[mid]].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (; lo < n && old_entries[by_key[lo]].key == key; lo++)
    {
        const struct file_entry *e = &old_entries[by_key[lo]];
        if (e->source == source && e->slot != NO_SLOT)
            return by_key[lo];
    }
    return -1;
}

/* Writes a file of no covers, as for a database too large: made all the same
   so that Updating Library doesn't run for it at each start, only again
   after the next sync. */
static void make_none(void)
{
    /* An empty table of covers' songs too, if none is current, so that the
       slideshow's index (menu_slideshow_stale()) isn't made at each start. */
    if (!album_header_cover_table_current())
    {
        static const int no_album[1];
        static const int32_t no_song[1];
        album_header_cover_table_write(no_album, no_song, 0,
                                       tagcache_get_commitid());
    }
    const struct file_header h = {
        .magic = COVERS_MAGIC, .version = COVERS_VERSION,
        .commitid = tagcache_get_commitid(), .side = SIDE,
    };
    if (whole_file_write(COVERS_FILE, &h, sizeof(h)))
        remove(COVERS_TODO);
    list_covers_load();
}

/* Whether a slide is among the n sorted ones made again as noise
   (ITUNESDB_REMADE_FILE). */
static bool remade_has(const uint32_t *remade, int n, int slide)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (remade[mid] == (uint32_t)slide)
            return true;
        if (remade[mid] < (uint32_t)slide)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* Covers list_covers_make() has gone through, of the slots, for
   list_covers_making(); 0 of 0 otherwise. */
static int making_done, making_slots;

void list_covers_making(int *done, int *total)
{
    *done = making_done;
    *total = making_slots;
}

/* Progress and stop of the step that looks for covers' songs among the
   songs of the albums whose first song has none. */
static void (*lacking_progress)(int done, int total);
static bool (*lacking_go_on)(void);
static int lacking_count, lacking_total;

static bool lacking_step(int done)
{
    lacking_progress(lacking_count + done * lacking_count / MAX(lacking_total, 1),
                     3 * lacking_count);
    yield();
    return lacking_go_on();
}

/* Keeps the old file's covers of the same albums and covers and makes the
   others from their slides, in the plugin buffer, free at Updating Library.
   Each album's cover is found first, then the file written in the order of
   Albums by year, STRETCH covers a write. */
void list_covers_make(void (*progress)(int done, int total), bool (*go_on)(void))
{
    /* Nothing reads the file meanwhile, make_none()'s too, nor by sectors
       until list_covers_load() maps it again: they're written or freed. */
    album_header_reader_wait();
    /* Artists' covers and Smart Mixes' collages are chosen again of these,
       after them, and their mosaics checked again. */
    artist_rows_forget();
    smart_mixes_forget();
    smart_mixes_mosaics_forget();
#ifdef HAVE_FILE_MAP
    if (covers)
        covers->map.runs = 0;
    map_checked = 0;
    remap_wanted = false;
#endif
    const int count = album_years_count();
    if (count <= 0 || count >= NO_SLOT)
    {
        make_none();
        return;
    }
    /* Room for the new file beside the old and the next import: else not
       made, and said, rather than made in vain at each boot. */
    const sector_t need_kb = (data_start(count) + (off_t)count * SLOT_SIZE)
                             / 1024 + tagcache_caches_floor_kb();
    sector_t free_kb = 0;
    volume_size(IF_MV(0,) NULL, &free_kb);
    if (free_kb < need_kb)
    {
        library_no_room();
        return;
    }
    size_t room;
    unsigned char *buf = plugin_get_buffer(&room);
    struct file_header old_h = { 0 };
    int old_fd = open(COVERS_FILE, O_RDONLY);
    if (old_fd >= 0
        && (read(old_fd, &old_h, sizeof(old_h)) != sizeof(old_h)
            || old_h.magic != COVERS_MAGIC
            || (old_h.version != COVERS_VERSION
                && old_h.version != COVERS_VERSION_1)
            || old_h.side != SIDE || old_h.count >= NO_SLOT))
        old_h.count = 0;
    int old_count = old_fd >= 0 ? (int)old_h.count : 0;
    /* Slides remade as noise: their albums' covers are made again of them. */
    const int remade_fd = open(ITUNESDB_REMADE_FILE, O_RDONLY);
    const int remade_count = remade_fd >= 0
        ? (int)MIN(ffilesize(remade_fd) / (off_t)sizeof(uint32_t), 65536) : 0;
    /* The buffer holds the albums' entries, the slots' albums, the old
       entries and their order by key, the remade slides, a slide and
       STRETCH covers. */
    const size_t slide_room = ITUNESDB_SLIDE_ROOM
        + ITUNESDB_SLIDE_SIZE * ITUNESDB_SLIDE_SIZE * sizeof(fb_data);
    const size_t old_need = sizeof(struct file_entry) + sizeof(uint16_t);
    size_t need = count * (sizeof(struct file_entry) + sizeof(uint16_t))
        + old_count * old_need
        + remade_count * sizeof(uint32_t) + 4
        + count * (2 * sizeof(int32_t) + sizeof(int))
        + slide_room + STRETCH * SLOT_SIZE + READ_ALIGN + 16;
    /* Without room for the old entries too, no old cover is kept: all are
       made again of their slides. */
    if (buf && room < need && old_count > 0)
    {
        need -= old_count * old_need;
        old_count = 0;
    }
    if (!buf || room < need)
    {
        if (old_fd >= 0)
            close(old_fd);
        if (remade_fd >= 0)
            close(remade_fd);
        make_none();
        return;
    }
    struct file_entry *entries = (struct file_entry *)ALIGN_UP((uintptr_t)buf, 8);
    struct file_entry *old = entries + count;
    uint16_t *order = (uint16_t *)(old + old_count);
    uint16_t *by_key = order + count;
    uint32_t *remade = (uint32_t *)ALIGN_UP((uintptr_t)(by_key + old_count), 4);
    /* A list that doesn't read keeps no old cover: any may be remade. */
    const bool remade_read = remade_fd < 0
        || read(remade_fd, remade, remade_count * sizeof(uint32_t))
           == (ssize_t)(remade_count * sizeof(uint32_t));
    if (remade_fd >= 0)
        close(remade_fd);
    qsort(remade, remade_count, sizeof(*remade), cmp_u32);
    /* Each album's cover's song (album_header_cover_song()); the albums
       whose first song has no cover, and the songs found for them. */
    int32_t *cover_song = (int32_t *)(remade + remade_count);
    int *lacking = (int *)(cover_song + count);
    int32_t *lacking_song = (int32_t *)(lacking + count);
    /* itunesdb_load_slide() aligns the slide within its room. */
    unsigned char *slide = (unsigned char *)(lacking_song + count);
    unsigned char *out = read_aligned(slide + slide_room);
    /* Old covers in consecutive slots are read at once if there is room. */
    const size_t run_room = STRETCH * SLOT_SIZE + READ_ALIGN;
    unsigned char *run = room >= need + run_room
                         ? read_aligned(out + STRETCH * SLOT_SIZE) : NULL;
    int run_first = 0, run_count = 0;
    /* With remade slides, each album's cover's slide, -1 for none, is noted
       at the room's end if it fits, so its song isn't looked up again. */
    int32_t *slides = NULL;
    if (remade_count > 0)
    {
        const unsigned char *used = (run ? run : out) + STRETCH * SLOT_SIZE;
        int32_t *at = (int32_t *)ALIGN_DOWN((uintptr_t)(buf + room)
                                            - count * sizeof(int32_t), 4);
        if ((const unsigned char *)at >= used)
            slides = at;
    }
    bool ok = old_count == 0
              || read(old_fd, old, old_count * sizeof(*old))
                 == (ssize_t)(old_count * sizeof(*old));
    const int usable_old = ok && remade_read ? old_count : 0;
    old_entries = old;
    for (int i = 0; i < usable_old; i++)
        by_key[i] = i;
    qsort(by_key, usable_old, sizeof(*by_key), cmp_old_key);

    /* Other threads run every 16 albums with commits held off; commitid is
       the database's the songs are looked up in, read once held. */
    cpu_boost(true);
    const int total = 3 * count;
    int slots = 0;
    bool stopped = false;
    const bool held = tagcache_hold();
    const int commitid = tagcache_get_commitid();
    /* An album's cover is its first song's, else one found among its songs
       in one pass in the slide's room; merged compilations take the first's. */
    int lacks = 0;
    for (int no = 0; no < count && !stopped; no++)
    {
        struct itunesdb_art art;
        const int32_t song = album_years_first_track(no);
        art.reason = 0;
        const int compilations = album_years_compilation_first(no);
        const bool found = (compilations < 0 || compilations == no)
                           && song >= 0 && album_header_find_art(song, &art) > 0;
        cover_song[no] = song;
        if (slides)
            slides[no] = found ? art.slide : -1;
        entries[no] = (struct file_entry){
            .key = album_key(no), .source = found ? art_source(&art) : 0,
            .slot = NO_SLOT, .reason = found ? 0 : art.reason,
        };
        if (!found && song >= 0 && (compilations < 0 || compilations == no))
            lacking[lacks++] = no;
        if ((no & 15) == 0)
        {
            progress(no, total);
            stopped = !go_on();
            if (held)
                yield();
        }
    }
    if (!stopped && lacks > 0)
    {
        const long started = current_tick;
        int further = 0;
        lacking_progress = progress;
        lacking_go_on = go_on;
        lacking_count = count;
        lacking_total = lacks;
        stopped = !album_header_cover_songs(lacking, lacks, lacking_song, slide,
                                            out + STRETCH * SLOT_SIZE - slide,
                                            lacking_step);
        for (int i = 0; i < lacks && !stopped; i++)
        {
            struct itunesdb_art art;
            const int no = lacking[i];
            if ((i & 15) == 0)
            {
                stopped = !go_on();
                if (held)
                    yield();
            }
            if (lacking_song[i] == cover_song[no]
                || album_header_find_art(lacking_song[i], &art) <= 0)
                continue;
            cover_song[no] = lacking_song[i];
            if (slides)
                slides[no] = art.slide;
            entries[no].source = art_source(&art);
            entries[no].reason = 0;
            further++;
        }
        health_note("covers of the rows: %d albums without one of their "
                    "first song, %d found among their songs in %ld ms%s", lacks,
                    further, (current_tick - started) * 1000 / HZ,
                    stopped ? ", cut short" : "");
    }
    /* Albums whose cover's song isn't their first's are kept for the
       headers, Cover Flow and Now Playing, in the lacking ones' room. */
    int songs_kept = 0;
    for (int no = 0; no < count && !stopped; no++)
    {
        const int compilations = album_years_compilation_first(no);
        if (compilations >= 0 && compilations != no)
        {
            cover_song[no] = cover_song[compilations];
            if (slides)
                slides[no] = slides[compilations];
            entries[no].source = entries[compilations].source;
            entries[no].reason = entries[compilations].reason;
        }
        else if (cover_song[no] != album_years_first_track(no))
        {
            lacking[songs_kept] = no;
            lacking_song[songs_kept++] = cover_song[no];
        }
        if (entries[no].source)
            order[slots++] = no;
    }
    /* A table not written is taken for stale: the rows' covers are made
       again with it next time. */
    if (!stopped)
        album_header_cover_table_write(lacking, lacking_song, songs_kept,
                                       commitid);
    qsort(order, slots, sizeof(*order), cmp_by_year);
    for (int s = 0; s < slots; s++)
        entries[order[s]].slot = s;

    const struct file_header h = {
        .magic = COVERS_MAGIC, .version = COVERS_VERSION,
        .commitid = commitid, .count = count,
        .table = album_years_hash(), .slots = slots, .side = SIDE,
        .rule = album_years_compilations_hash() ^ COVERS_RULE,
    };
    if (held)
        tagcache_release();
    /* The same albums, covers and slots: only the database differs, which is
       in the header alone. */
    bool same = !stopped && usable_old == count && old_h.table == h.table
                && old_h.slots == (uint32_t)slots && !remade_count;
    for (int no = 0; no < count && same; no++)
        same = old[no].key == entries[no].key && old[no].source == entries[no].source
               && old[no].slot == entries[no].slot
               && old[no].reason == entries[no].reason;
    if (same)
    {
        close(old_fd);
        old_fd = -1;
        const int fd = open(COVERS_FILE, O_WRONLY);
        stopped = fd < 0 || write(fd, &h, sizeof(h)) != sizeof(h);
        if (fd >= 0)
            close(fd);
    }

    /* The zeros before the covers are written: the iPod's file system seeks
       no further than a file's end. */
    const int fd = same || stopped ? -1 : whole_file_open(COVERS_FILE);
    const ssize_t pad = data_start(count) - sizeof(h) - count * sizeof(*entries);
    memset(out, 0, pad);
    ok = fd >= 0 && write(fd, &h, sizeof(h)) == sizeof(h)
         && write(fd, entries, count * sizeof(*entries))
            == (ssize_t)(count * sizeof(*entries))
         && write(fd, out, pad) == pad;
    /* The covers, STRETCH a write. */
    making_slots = slots;
    for (int s = 0; s < slots && ok && !stopped; s++)
    {
        const int no = order[s];
        fb_data *cover = (fb_data *)(out + (s % STRETCH) * SLOT_SIZE);
        struct itunesdb_art art;
        /* A cover of a slide remade as noise is made again of it. */
        const bool fresh = remade_count > 0
            && (slides ? slides[no] >= 0
                         && remade_has(remade, remade_count, slides[no])
                       : album_header_find_art(cover_song[no], &art) > 0
                         && remade_has(remade, remade_count, art.slide));
        const int was = fresh ? -1
                              : old_cover(by_key, usable_old, entries[no].key,
                                          entries[no].source);
        const off_t old_pos = data_start(old_count) + (off_t)(was >= 0 ? old[was].slot : 0)
                              * SLOT_SIZE;
        bool kept = false;
        if (was >= 0 && run)
        {
            const int slot = old[was].slot;
            if (slot < run_first || slot >= run_first + run_count)
            {
                /* Read the next covers too while they follow in old slots. */
                int n = 1;
                for (; n < STRETCH && s + n < slots; n++)
                {
                    const int next = old_cover(by_key, usable_old,
                                               entries[order[s + n]].key,
                                               entries[order[s + n]].source);
                    if (next < 0 || old[next].slot != slot + n)
                        break;
                }
                run_first = slot;
                run_count = lseek(old_fd, old_pos, SEEK_SET) == old_pos
                            && read(old_fd, run, n * SLOT_SIZE) == n * SLOT_SIZE
                            ? n : 0;
            }
            kept = slot >= run_first && slot < run_first + run_count;
            if (kept)
                memcpy(cover, run + (slot - run_first) * SLOT_SIZE, SLOT_SIZE);
        }
        if (!kept)
            kept = was >= 0 && lseek(old_fd, old_pos, SEEK_SET) == old_pos
                   && read(old_fd, cover, SLOT_SIZE) == SLOT_SIZE;
        /* A row's cover of a picture the covers inbox took
           (itunesdb_inbox_row()), else one made of its slide. */
        if (!kept && !(album_header_find_art(cover_song[no], &art) > 0
                       && (itunesdb_inbox_row(&art, cover, SIDE)
                           || make_cover(&art, cover, slide))))
        {
            /* Gone meanwhile, or unreadable: blank, and the note shows. */
            memset(cover, 0xff, SLOT_SIZE);
            entries[no].slot = NO_SLOT;
            entries[no].source = 0;
        }
        else if (!kept && SLOT_SIZE > COVER_BYTES)
            /* A cover made now leaves the slot's rest zeros, not what the
               buffer had. */
            memset((unsigned char *)cover + COVER_BYTES, 0, SLOT_SIZE - COVER_BYTES);
        if (s % STRETCH == STRETCH - 1 || s == slots - 1)
        {
            const ssize_t size = (s % STRETCH + 1) * SLOT_SIZE;
            ok = write(fd, out, size) == size;
        }
        if ((s & 15) == 0)
        {
            making_done = s;
            progress(2 * count + s * count / MAX(slots, 1), total);
            stopped = !go_on();
        }
    }
    making_done = making_slots = 0;
    cpu_boost(false);
    if (old_fd >= 0)
        close(old_fd);
    if (fd >= 0)
    {
        /* The entries again, as some covers couldn't be made. */
        ok = ok && !stopped && lseek(fd, sizeof(h), SEEK_SET) == sizeof(h)
             && write(fd, entries, count * sizeof(*entries))
                == (ssize_t)(count * sizeof(*entries));
        if (!whole_file_close(fd, COVERS_FILE, ok))
            return;
    }
    else if (!same || stopped)
        return;
    remove(COVERS_TODO);
    /* The remade slides are in the covers now. */
    remove(ITUNESDB_REMADE_FILE);
    /* The covers kept in memory are the old file's. */
    list_covers_load();
}

#else /* !ITUNESDB_HAVE_ART */

bool list_covers_wanted(void) { return false; }
void list_covers_apply(void) {}
void list_covers_changed(bool on) { (void)on; }
bool list_covers_on(void) { return false; }
int list_covers_get(int no, const fb_data **pixels)
{
    (void)no; (void)pixels;
    return LIST_COVER_NOTE;
}
void list_covers_ahead(int no) { (void)no; }
int list_covers_collage(const int *albums, int n, const fb_data **pixels)
{
    (void)albums; (void)n; (void)pixels;
    return LIST_COVER_NOTE;
}
void list_covers_frame(void) {}
int list_covers_timeout(int timeout) { return timeout; }
bool list_covers_poll(void) { return false; }
void list_covers_forget(void) {}
bool list_covers_to_read(void) { return false; }
void list_covers_read(void) {}
void list_covers_cancel(void) {}
bool list_covers_stale(void) { return false; }
void list_covers_making(int *done, int *total) { *done = *total = 0; }
void list_covers_make(void (*progress)(int done, int total), bool (*go_on)(void))
{
    (void)progress; (void)go_on;
}
void list_covers_load(void) {}
size_t list_covers_index_bytes(void) { return 0; }
bool list_covers_which(uint8_t *bits, int count)
{
    memset(bits, 0, count / 8 + 1);
    return false;
}
bool list_covers_taken(void) { return false; }
uint64_t list_covers_album_key(int no) { (void)no; return 0; }
uint32_t list_covers_source(const struct itunesdb_art *art)
{
    (void)art;
    return 0;
}
void list_covers_input(void) {}
void list_covers_opened(void) {}
void list_covers_draw_soon(struct gui_synclist *list) { (void)list; }
void list_covers_remap_soon(void) {}

#endif /* ITUNESDB_HAVE_ART */
