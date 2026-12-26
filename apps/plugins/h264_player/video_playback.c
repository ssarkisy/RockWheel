/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2025-2026 David Cormier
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

/*
 * S5L8702 hardware H.264 player, from Rockbox. RockWheel's keys, texts and
 * strip over the picture are in video_ui.c.
 *
 * This is deliberately a narrow production contract: non-fragmented MP4/M4V,
 * the measured iTunes 9.2.1 Constrained Baseline syntax (Level 1.3 or 3.0,
 * one or two advertised reference pictures and ordered slices),
 * <= 640x480, <= 30 fps, with optional AAC-LC audio.
 *
 * Copyright (C) 2025-2026 David Cormier
 */

#include "plugin.h"
#include "button.h"
#include "crc32.h"
#include "dir.h"
#include "file.h"
#include "font.h"
#include "kernel.h"
#include "lang.h"
#include "lcd.h"
#include "mp4_demux.h"
#include "pcmbuf.h"
#include "rbpaths.h"
#include "settings.h"
#include "sound.h"
#include "system.h"
#include "video_audio.h"
#include "video_pcm.h"
#include "video_playback.h"
#include "video_ui.h"
#include "lib/helper.h"
#include "video_frame.h"
#include "mkv_demux.h"
#ifdef HAVE_HW_VIDEO_AHEAD
#include "video_reader.h"
#endif

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define VIDEO_MAX_WIDTH          640
#define VIDEO_MAX_HEIGHT         480
#define VIDEO_MAX_LEVEL          30
/* Samples decoded ahead of the picture output (B-frame reordering) */
#define VIDEO_PTS_RING           32
#ifdef IPOD_NANO4G
/* Presentation dropping handles high-rate input; decoding is not bounded
 * by a frame rate. */
#define VIDEO_MAX_FPS            240
#else
#define VIDEO_MAX_FPS            30
#endif
#define VIDEO_MAX_SAMPLES        400000u
#define VIDEO_MAX_AUDIO_SAMPLES  600000u
#define VIDEO_READ_BUFFER        (512u * 1024u)
/* Read in front of the packets in pieces of this size while waiting */
#define VIDEO_READ_AHEAD_STEP    (16u * 1024u)
#define VIDEO_OUTPUT_BUFFER      (LCD_WIDTH * LCD_HEIGHT * 3u / 2u)
#define VIDEO_PCM_BUFFER         (256u * 1024u)
/* Key pictures tried after one that doesn't decode: at the start, and after
 * pictures that did */
#define VIDEO_TRIES_FIRST        3
#define VIDEO_TRIES              10
#ifdef HAVE_HW_VIDEO_AHEAD
/* The decoder is given samples up to so far ahead of the clock, and so many
 * at most between two looks at the keys */
#define VIDEO_AHEAD_MS           2000u
#define VIDEO_GIVE_AT_ONCE       4
/* The clock's wait for the first picture; with the decoder's start before it */
#define VIDEO_WAIT_TICKS         HZ
#define VIDEO_START_WAIT_TICKS   (3 * HZ)
/* A picture that isn't a key one is gone back to if it takes no longer */
#define VIDEO_EXACT_US           2000000u
/* The last picture isn't waited for beyond this past the end */
#define VIDEO_OVERDUE_MS         1000u
/* The decoder is started again after it stopped so many times in a video */
#define VIDEO_STARTS             3
/* The same key picture is given so many times more to one that made nothing of
 * it, before the next */
#define VIDEO_SAME_KEY           2
#define VIDEO_TROUBLES           4      /* told in health.log, a video */
#endif
#define VIDEO_RESUME_MAGIC       0x48323634u
#define VIDEO_RESUME_FILE        PLUGIN_APPS_DATA_DIR \
                                 "/h264-resume-%08lx.dat"

struct video_resume_record
{
    uint32_t magic;
    uint32_t path_crc;
    int32_t frame;
    int32_t total_frames;
};

struct video_pool
{
    uint8_t *cursor;
    uint8_t *end;
};

struct video_timing
{
    uint32_t run;
    uint32_t in_run;
    uint64_t ticks;
};

#ifndef HAVE_HW_VIDEO_AHEAD
/* Read ahead into the existing packet allocation. The decoder copies inputs
 * to its aligned, guarded DMA staging area before this cache can be reused.
 * The buffer holds the file from offset, count bytes; used is the end of the
 * last packet returned. */
struct video_read_cache
{
    uint8_t *buffer;
    uint32_t capacity, file_size, offset, count, used;
};
#endif

/* What the player goes on to after a picture */
enum video_next
{
    VIDEO_GO_ON,
    VIDEO_ENDED,
    VIDEO_LEFT,
    VIDEO_USB,
    VIDEO_FAILED,
};

#ifdef HAVE_HW_VIDEO_AHEAD
/* What the pictures begin anew for, counted for health.log */
enum video_run
{
    VIDEO_RUN_START,
    VIDEO_RUN_SEEK,
    VIDEO_RUN_RETURN,           /* the decoder had lost all, or stopped */
    VIDEO_RUNS
};

struct video_run_count
{
    unsigned began;
    unsigned again[VIDEO_SAME_KEY]; /* a second try at the key picture, ... */
    unsigned skipped;               /* on to the next one */
    uint32_t longest_us;            /* from the order to the first picture */
};
#endif

/* The video being played */
static struct video_play
{
    const char *path;
    struct mp4v_demux_res demux;
    uint32_t duration_ms;
    int aspect_w, aspect_h;     /* the display shape of pictures with
                                 * non-square samples, or 0 */

    /* of the buffer lent */
    uint8_t *decoder_buffer;
    size_t decoder_size;
#ifdef HAVE_HW_VIDEO_AHEAD
    uint8_t *ring;              /* the reader's */
    size_t ring_size;
#else
    uint8_t *scaled;            /* the picture on the screen, planar 4:2:0 */
#endif
    void *audio_workspace;
    size_t audio_workspace_size;
    void *pcm_buffer;

    const struct hw_video_decoder_api *vdec;
    struct hw_video_decoder *decoder;   /* NULL also while the iPod sleeps */
#ifndef HAVE_HW_VIDEO_AHEAD
    int fd;
    struct video_read_cache cache;
#endif
    struct mp4v_sample_cursor cursor;

    bool has_screen;            /* else the screen it was opened from shows */
    bool started;               /* there is a place to save */
    bool ended;                 /* played to its end */
    bool closed;                /* nothing is left to play it with */
    bool paused, boosted, lit;
    bool light_due;             /* paused in the dark: the light goes by the
                                 * settings from when it is next on, as
                                 * setting it so would light the screen */
    bool have_audio, audio_master;
    long start_tick;            /* the clock's zero without sound */
    long pause_started, awake_tick;

    uint32_t sample;            /* the next to decode */
    struct video_timing timing; /* its time */
#ifdef HAVE_HW_VIDEO_AHEAD
    uint32_t next_key;          /* the first key picture after it */
    uint32_t first_sample;      /* the first given since the last start */
    uint32_t from_ms;           /* pictures before it aren't shown */
    uint32_t last_sample;       /* the one due by the clock: the place */
    struct video_timing last_timing;
#else
    uint32_t last_sample;       /* the last decoded: the place */
#endif
    uint32_t good_sample;       /* the last that gave a picture, 0 for none:
                                 * the place within damage, which can be too
                                 * long to get past from its middle */
#ifndef HAVE_HW_VIDEO_AHEAD
    uint32_t lead;              /* samples decoded ahead of output */
    uint32_t pts_ring[VIDEO_PTS_RING];
#endif
    int failures;               /* pictures that didn't decode, in a row */
#ifdef HAVE_HW_VIDEO_AHEAD
    enum video_stop
    {
        VIDEO_NO_STOP,
        VIDEO_CUT,              /* the file ends before the sample */
        VIDEO_UNREAD,
        VIDEO_DAMAGED,          /* the decoder doesn't take it */
    } stop;                     /* why sample can't be given */
    bool waits;                 /* the clock stands until pictures and sound
                                 * are ready, */
    long waits_until;           /* but for the pictures no longer than this */
    bool slept;                 /* the decoder lost all with the screen */
    bool strip_owed;            /* it is to be told the strip again */
    int starts;                 /* of the decoder, as it had stopped */
    int same_key;               /* starts with the same one, in a row */
    int troubles;               /* told in health.log */
    enum video_run run;         /* the last, */
    struct video_run_count runs[VIDEO_RUNS];    /* and all of them */
#endif

    bool have_frame;            /* one is shown since the start or a seek */
    bool have_picture;          /* scaled holds one */
    uint32_t displayed_ms;
#ifndef HAVE_HW_VIDEO_AHEAD
    uint32_t displayed_end_ms, last_present_clock_ms;
#endif
    long drawn_tick;
} play;

#if (HAVE_HW_VIDEO_DECODER & VIDEO_MPEG4)
static int vcodec;
#else
#define vcodec VIDEO_H264
#endif

#ifndef HAVE_HW_VIDEO_AHEAD
static const uint8_t *video_read_packet(struct video_read_cache *cache,
                                       int fd, uint32_t offset, uint32_t size)
{
    if (!cache || !cache->buffer || !size || size > cache->capacity || offset > cache->file_size ||
        size > cache->file_size - offset)
        return NULL;
    if (offset >= cache->offset && offset - cache->offset <= cache->count &&
        size <= cache->count - (offset - cache->offset))
    {
        cache->used = MAX(cache->used, offset - cache->offset + size);
        return cache->buffer + offset - cache->offset;
    }
    uint32_t count = MAX(size, 64u * 1024u);
    count = MIN(count, cache->capacity);
    count = MIN(count, cache->file_size - offset);
    /* The part of the packet already read moves to the front; the file is
     * read on from where the cache ends. */
    uint32_t keep = 0;
    if (cache->count && offset >= cache->offset &&
        offset - cache->offset <= cache->count)
    {
        keep = cache->count - (offset - cache->offset);
        rb->memmove(cache->buffer, cache->buffer + (offset - cache->offset), keep);
    }
    else if ((!cache->count || offset != cache->offset + cache->count) &&
             rb->lseek(fd, offset, SEEK_SET) < 0)
        return NULL;
    cache->offset = offset;
    cache->count = keep;
    cache->used = 0;
    while (cache->count < count)
    {
        ssize_t got = rb->read(fd, cache->buffer + cache->count, count - cache->count);
        if (got <= 0) { cache->count = 0; return NULL; }
        cache->count += got;
    }
    cache->used = size;
    return cache->buffer;
}

/* While the player waits, read up to step bytes more in front of the last
 * packet when less than half the buffer is left unread. Packets returned
 * before are no longer valid. Returns the bytes read. */
static uint32_t video_read_ahead(struct video_read_cache *cache, int fd,
                                 uint32_t step)
{
    if (!cache || !cache->buffer || !cache->count || fd < 0)
        return 0;
    uint32_t end = cache->offset + cache->count;
    uint32_t unread = cache->count - cache->used;
    if (end >= cache->file_size || unread >= cache->capacity / 2)
        return 0;
    if (cache->capacity - cache->count < step)
    {
        rb->memmove(cache->buffer, cache->buffer + cache->used, unread);
        cache->offset += cache->used;
        cache->count = unread;
        cache->used = 0;
    }
    step = MIN(step, cache->capacity - cache->count);
    step = MIN(step, cache->file_size - end);
    ssize_t got = rb->read(fd, cache->buffer + cache->count, step);
    if (got <= 0)
    {
        cache->count = 0;       /* the next packet seeks */
        return 0;
    }
    cache->count += got;
    return got;
}

/* Drop presentation only: reference pictures must still reach the decoder.
 * Keep the first/last picture and refresh at least every quarter second when
 * decoding itself cannot keep up. Timestamps are relative to the media. */
static bool video_schedule_drop(uint32_t end_ms, uint32_t clock_ms,
                                uint32_t last_present_ms,
                                bool have_frame, bool last_frame)
{
    return have_frame && !last_frame && clock_ms >= end_ms &&
           clock_ms >= last_present_ms && clock_ms - last_present_ms < 250;
}
#endif /* !HAVE_HW_VIDEO_AHEAD */

static void *video_pool_take(struct video_pool *pool, size_t size,
                             size_t alignment)
{
    uintptr_t current;
    uintptr_t aligned;

    if (pool == NULL || alignment == 0)
        return NULL;
    current = (uintptr_t)pool->cursor;
    aligned = (current + alignment - 1) & ~(uintptr_t)(alignment - 1);
    if (aligned < current || aligned > (uintptr_t)pool->end ||
        size > (size_t)(pool->end - (uint8_t *)aligned))
        return NULL;
    pool->cursor = (uint8_t *)aligned + size;
    return (void *)aligned;
}

static bool video_tables_sane(const struct mp4v_demux_res *demux)
{
    uint64_t timed_samples = 0, ticks = 0;
    uint32_t i;
    bool video_sane =
        demux->num_samples > 0 &&
        demux->num_samples <= VIDEO_MAX_SAMPLES &&
        demux->num_stco > 0 &&
        demux->num_stco <= demux->num_samples &&
        demux->num_stsc > 0 &&
        demux->num_stsc <= demux->num_stco &&
        demux->num_stts > 0 &&
        demux->num_stss <= demux->num_samples &&
        demux->timescale > 0;
    bool audio_sane =
        (demux->audio_num_samples == 0 &&
         demux->audio_num_stco == 0 && demux->audio_num_stsc == 0) ||
        (demux->audio_num_samples > 0 &&
         demux->audio_num_samples <= VIDEO_MAX_AUDIO_SAMPLES &&
         demux->audio_num_stco > 0 &&
         demux->audio_num_stco <= demux->audio_num_samples &&
         demux->audio_num_stsc > 0 &&
         demux->audio_num_stsc <= demux->audio_num_stco);

    if (!video_sane || !audio_sane)
        return false;
    /* The first, probing pass reads no stts entries */
    if (demux->stts == NULL)
        return true;
    for (i = 0; i < demux->num_stts; i++)
    {
        /* Matroska pictures may share a timestamp */
        if (demux->stts[i].sample_count == 0 ||
            (!demux->matroska && demux->stts[i].sample_delta == 0))
            return false;
        timed_samples += demux->stts[i].sample_count;
        if (timed_samples > demux->num_samples)
            return false;
        ticks += (uint64_t)demux->stts[i].sample_count *
                 demux->stts[i].sample_delta;
    }
    /* Variable frame rate files have single frames faster than the limit;
     * only the average rate must stay within it */
    return timed_samples == demux->num_samples &&
           ticks * VIDEO_MAX_FPS >= (uint64_t)demux->timescale *
                                    demux->num_samples;
}

/* Validate the actual video mapping after the second, full table pass.  The
 * old independent stco/stsc caps rejected long files authored by iTunes,
 * whose normal layout is one video sample per chunk and may therefore have
 * hundreds of thousands of chunks.  The MP4 relationships themselves give
 * tighter bounds: every chunk contains samples and every stsc run starts at
 * a real chunk. */
static bool video_stsc_sane(const struct mp4v_demux_res *demux)
{
    uint64_t mapped_samples = 0;
    uint32_t i;

    if (demux->stsc == NULL || demux->num_stsc == 0 ||
        demux->stsc_cap < demux->num_stsc ||
        demux->sample_sizes == NULL ||
        demux->sample_sizes_cap < demux->num_samples ||
        demux->chunk_offsets == NULL ||
        demux->chunk_offsets_cap < demux->num_stco ||
        (demux->num_stss > 0 &&
         (demux->sync_samples == NULL ||
          demux->sync_samples_cap < demux->num_stss)))
        return false;
    for (i = 0; i < demux->num_stsc; i++)
    {
        const struct mp4v_stsc_entry *entry = &demux->stsc[i];
        uint32_t next_chunk = i + 1 < demux->num_stsc ?
            demux->stsc[i + 1].first_chunk : demux->num_stco + 1;

        if ((i == 0 && entry->first_chunk != 1) ||
            entry->first_chunk == 0 || entry->first_chunk > demux->num_stco ||
            next_chunk <= entry->first_chunk ||
            next_chunk > demux->num_stco + 1 ||
            entry->samples_per_chunk == 0 || entry->sample_desc_index == 0)
            return false;
        mapped_samples +=
            (uint64_t)(next_chunk - entry->first_chunk) *
            entry->samples_per_chunk;
        if (mapped_samples > demux->num_samples)
            return false;
    }
    if (mapped_samples != demux->num_samples)
        return false;
    for (i = 0; i < demux->num_stss; i++)
    {
        if (demux->sync_samples[i] == 0 ||
            demux->sync_samples[i] > demux->num_samples ||
            (i > 0 && demux->sync_samples[i] <=
                      demux->sync_samples[i - 1]))
            return false;
    }
    return true;
}

static uint32_t video_pts_ms(const struct mp4v_demux_res *demux,
                             const struct video_timing *timing)
{
    if (demux->timescale == 0)
        return 0;
    return demux->start_ms +
           (uint32_t)(timing->ticks * 1000u / demux->timescale);
}

static void video_timing_advance(const struct mp4v_demux_res *demux,
                                 struct video_timing *timing)
{
    const struct mp4v_stts_entry *entry;

    if (timing->run >= demux->num_stts)
        return;
    entry = &demux->stts[timing->run];
    timing->ticks += entry->sample_delta;
    timing->in_run++;
    if (timing->in_run >= entry->sample_count)
    {
        timing->run++;
        timing->in_run = 0;
    }
}

static uint32_t video_duration_ms(const struct mp4v_demux_res *demux)
{
    uint64_t ticks = 0;
    uint32_t i;

    if (demux->timescale == 0)
        return 0;
    for (i = 0; i < demux->num_stts; i++)
        ticks += (uint64_t)demux->stts[i].sample_count *
                 demux->stts[i].sample_delta;
    return demux->start_ms + (uint32_t)(ticks * 1000u / demux->timescale);
}

static void video_timing_for_sample(const struct mp4v_demux_res *demux,
                                    uint32_t sample,
                                    struct video_timing *timing)
{
    uint32_t remaining = sample;

    rb->memset(timing, 0, sizeof(*timing));
    while (timing->run < demux->num_stts)
    {
        const struct mp4v_stts_entry *entry =
            &demux->stts[timing->run];

        if (remaining < entry->sample_count)
        {
            timing->in_run = remaining;
            timing->ticks += (uint64_t)remaining * entry->sample_delta;
            return;
        }
        timing->ticks += (uint64_t)entry->sample_count *
                         entry->sample_delta;
        remaining -= entry->sample_count;
        timing->run++;
    }
}

static uint32_t video_sample_for_ms(const struct mp4v_demux_res *demux,
                                    uint32_t target_ms,
                                    struct video_timing *timing)
{
    uint64_t target_ticks;
    uint64_t ticks = 0;
    uint32_t sample = 0;
    uint32_t run;

    if (demux->timescale == 0)
    {
        rb->memset(timing, 0, sizeof(*timing));
        return 0;
    }
    target_ticks = (uint64_t)(target_ms > demux->start_ms ?
                              target_ms - demux->start_ms : 0) *
                   demux->timescale / 1000u;
    for (run = 0; run < demux->num_stts; run++)
    {
        const struct mp4v_stts_entry *entry = &demux->stts[run];
        uint64_t run_ticks = (uint64_t)entry->sample_count *
                             entry->sample_delta;

        if (target_ticks < ticks + run_ticks)
        {
            uint32_t in_run = entry->sample_delta == 0 ? 0 :
                (uint32_t)((target_ticks - ticks) / entry->sample_delta);

            if (in_run >= entry->sample_count)
                in_run = entry->sample_count - 1;
            sample += in_run;
            break;
        }
        ticks += run_ticks;
        sample += entry->sample_count;
    }
    if (sample >= demux->num_samples)
        sample = demux->num_samples - 1;
    while (sample > 0 && !mp4v_is_keyframe(demux, sample))
        sample--;
    video_timing_for_sample(demux, sample, timing);
    return sample;
}

/* The first key picture after sample, num_samples for none */
static uint32_t video_next_keyframe(const struct mp4v_demux_res *demux,
                                    uint32_t sample)
{
    if (demux->num_stss == 0)
        return MIN(sample + 1, demux->num_samples);
    for (uint32_t i = 0; i < demux->num_stss; i++)
        if (demux->sync_samples[i] > sample + 1)    /* they count from 1 */
            return demux->sync_samples[i] - 1;
    return demux->num_samples;
}

static void video_resume_filename(const char *path, char *filename,
                                  size_t size, uint32_t *crc_out)
{
    uint32_t crc = rb->crc_32(path, rb->strlen(path), 0xffffffff);

    rb->snprintf(filename, size, VIDEO_RESUME_FILE, (unsigned long)crc);
    if (crc_out != NULL)
        *crc_out = crc;
}

static uint32_t video_resume_load(const char *path, uint32_t total_samples)
{
    struct video_resume_record record;
    char filename[MAX_PATH];
    uint32_t crc;
    int fd;

    video_resume_filename(path, filename, sizeof(filename), &crc);
    fd = rb->open(filename, O_RDONLY);
    if (fd < 0)
        return 0;
    if (rb->read(fd, &record, sizeof(record)) != sizeof(record))
    {
        rb->close(fd);
        return 0;
    }
    rb->close(fd);
    if (record.magic != VIDEO_RESUME_MAGIC || record.path_crc != crc ||
        record.total_frames != (int32_t)total_samples || record.frame <= 0 ||
        record.frame >= (int32_t)(total_samples * 95u / 100u))
        return 0;
    return (uint32_t)record.frame;
}

static void video_resume_save(const char *path, uint32_t sample,
                              uint32_t total_samples)
{
    struct video_resume_record record;
    char filename[MAX_PATH];
    uint32_t crc;

    video_resume_filename(path, filename, sizeof(filename), &crc);
    if (sample == 0 || sample >= total_samples * 95u / 100u)
    {
        rb->remove(filename);
        return;
    }
    rb->mkdir(PLUGIN_APPS_DATA_DIR);
    record.magic = VIDEO_RESUME_MAGIC;
    record.path_crc = crc;
    record.frame = (int32_t)sample;
    record.total_frames = (int32_t)total_samples;
    rb->whole_file_write(filename, &record, sizeof(record));
}

static void video_place_save(const struct video_play *p)
{
    if (p->started)
        video_resume_save(p->path, p->ended ? 0 :
                          p->failures ? p->good_sample : p->last_sample,
                          p->demux.num_samples);
}

static void video_boost(struct video_play *p, bool on)
{
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    if (on != p->boosted)
        rb->cpu_boost(on);
#endif
    p->boosted = on;
}

/* Lit while it plays, with the light set to Off too: there is a picture to
 * see. Paused, the light goes by the settings. */
static void video_light(bool plays)
{
    if (!plays)
    {
        backlight_use_settings();
        return;
    }
    rb->backlight_set_timeout(0);
#if CONFIG_CHARGING
    rb->backlight_set_timeout_plugged(0);
#endif
    rb->backlight_on();
}

static void video_screen_black(void)
{
    const unsigned foreground = rb->lcd_get_foreground();

    rb->lcd_set_foreground(LCD_BLACK);
    rb->lcd_fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    rb->lcd_set_foreground(foreground);
    rb->lcd_update();
}

/* False while the LCD sleeps or wakes: what is drawn then is lost. */
static bool video_lcd_on(void)
{
#ifdef HAVE_LCD_SLEEP
    return rb->lcd_active();
#else
    return true;
#endif
}

static struct video_view video_view(const struct video_play *p)
{
    return (struct video_view){ p->paused, p->displayed_ms, p->duration_ms };
}

static uint32_t video_clock_ms(const struct video_play *p)
{
    return p->audio_master ? video_pcm_get_clock_ms() :
        (uint32_t)((*rb->current_tick - p->start_tick) * 1000 / HZ);
}

static void video_clock_set(struct video_play *p, uint32_t ms)
{
    p->start_tick = *rb->current_tick - (long)((uint64_t)ms * HZ / 1000u);
}

#ifdef HAVE_HW_VIDEO_AHEAD
static void video_note_trouble(struct video_play *p)
{
    char text[224];

    if (p->troubles < VIDEO_TROUBLES &&
        p->vdec->trouble(p->decoder, text, sizeof(text)))
    {
        p->troubles++;
        rb->health_note("video at %lu ms: %s",
                        (unsigned long)p->displayed_ms, text);
    }
}

static void video_run_begins(struct video_play *p, enum video_run run)
{
    p->run = run;
    p->runs[run].began++;
}

static void video_note_runs(const struct video_play *p)
{
    static const char *const names[VIDEO_RUNS] = { "start", "seek", "return" };
    char text[128];
    size_t len = 0;

    if (p->runs[VIDEO_RUN_START].began == 0)
        return;
    for (int i = 0; i < VIDEO_RUNS && len < sizeof(text); i++)
    {
        const struct video_run_count *const c = &p->runs[i];
        len += rb->snprintf(text + len, sizeof(text) - len,
                            ", %s %u/%u/%u/%u %lu ms", names[i], c->began,
                            c->again[0], c->again[1], c->skipped,
                            (unsigned long)c->longest_us / 1000);
    }
    rb->health_note("video %dx%d, %lu s: begun/2nd try/3rd/skipped, longest%s",
                    (int)p->demux.width, (int)p->demux.height,
                    (unsigned long)p->duration_ms / 1000, text);
}
#endif

static void video_decoder_close(struct video_play *p)
{
    if (p->decoder == NULL)
        return;
#ifdef HAVE_HW_VIDEO_AHEAD
    video_note_trouble(p);
#endif
#ifdef HAVE_HW_VIDEO_DISPLAY
    /* the last picture's transfer reads a decoder frame store */
    rb->hw_video_display->finish();
#endif
    p->vdec->close(p->decoder);
    p->decoder = NULL;
}

/* Ends the playing whatever it is at: the sound, the place saved, the files,
 * the decoder, and the memory given back, for USB's work or the power-off to
 * have. Also as the default event handler's callback. */
static void video_close(void *unused)
{
    struct video_play *p = &play;

    (void)unused;
    if (p->closed)
        return;
    p->closed = true;
    if (p->have_audio)
        video_audio_stop();
    p->have_audio = false;
#ifdef HAVE_HW_VIDEO_AHEAD
    video_note_runs(p);
    video_reader_stop();
#else
    if (p->fd >= 0)
        rb->close(p->fd);
#endif
#ifdef HAVE_HW_VIDEO_DISPLAY
    if (rb->hw_video_display->set_overlay)
        rb->hw_video_display->set_overlay(NULL, 0, 0);
#endif
    video_decoder_close(p);
    video_place_save(p);
    rb->pcmbuf_fade(false, false);
    backlight_use_settings();
    if (p->has_screen)
        video_screen_black();
    video_boost(p, false);
    rb->plugin_release_audio_buffer();
}

/** The start **/

/* Whether the file is one the core plays, which starts with a new queue */
static bool video_is_audio(const struct video_play *p)
{
    static struct mp3entry id3;
    const struct mp4v_demux_res *demux = &p->demux;

    return demux->file_size != 0 && demux->fail_box == 0 &&
           !demux->matroska && !demux->has_video &&
           rb->get_metadata(&id3, -1, p->path);
}

/* Reads what the file holds. Returns the phrase that says why it can't be
 * played, 0 if it can, or -1 for an audio file. */
static int video_probe(struct video_play *p)
{
    static uint32_t probe_sample[1], probe_chunk[1], probe_sync[1];
    struct mp4v_demux_res *demux = &p->demux;

    const int parsed = mp4v_demux_open(p->path, demux, probe_sample, 1,
                                       probe_chunk, 1, NULL, 0,
                                       probe_sync, 1, NULL, 0, NULL, 0);
    if (demux->is_protected)
        return LANG_TRACK_PROTECTED;
    if (parsed < 0)
        return video_is_audio(p) ? -1 : LANG_VIDEO_UNPLAYABLE;
#if (HAVE_HW_VIDEO_DECODER & VIDEO_MPEG4)
    vcodec = demux->format == MAKEFOURCC('m', 'p', '4', 'v') ?
             VIDEO_MPEG4 : VIDEO_H264;
#endif
    if (demux->width == 0 || demux->height == 0 ||
        demux->width > VIDEO_MAX_WIDTH || demux->height > VIDEO_MAX_HEIGHT)
        return LANG_VIDEO_UNPLAYABLE;
    if (vcodec == VIDEO_H264 &&
        (demux->format != MAKEFOURCC('a', 'v', 'c', '1') ||
         demux->avc_profile != 66 || demux->avc_level > VIDEO_MAX_LEVEL ||
         demux->nalu_len_size < 1 || demux->nalu_len_size > 4))
        return LANG_VIDEO_UNPLAYABLE;
    p->vdec = rb->get_hw_decoder(vcodec);
    return p->vdec != NULL && video_tables_sane(demux) ? 0
                                                       : LANG_VIDEO_UNPLAYABLE;
}

/* Shares the buffer out and reads the tables into it. */
static bool video_load_tables(struct video_play *p, void *buffer, size_t size)
{
    struct mp4v_demux_res *demux = &p->demux;
    struct video_pool pool = { buffer, (uint8_t *)buffer + size };
    const uint32_t samples = demux->num_samples, chunks = demux->num_stco;
    const uint32_t runs = demux->num_stsc, syncs = demux->num_stss;
    const uint32_t times = demux->num_stts;
    const uint32_t prefix_size = demux->audio_prefix_size;
    const bool audio = demux->audio_num_samples > 0;

    uint32_t *sizes = video_pool_take(&pool, samples * sizeof(*sizes), 32);
    uint32_t *offsets = video_pool_take(&pool, chunks * sizeof(*offsets), 32);
    struct mp4v_stsc_entry *stsc =
        video_pool_take(&pool, runs * sizeof(*stsc), 32);
    uint32_t *sync = syncs > 0 ?
        video_pool_take(&pool, syncs * sizeof(*sync), 32) : NULL;
    struct mp4v_stts_entry *stts =
        video_pool_take(&pool, times * sizeof(*stts), 32);
    p->decoder_size = p->vdec->buf_size((demux->width + 15) & ~15,
                                        (demux->height + 15) & ~15);
    p->decoder_buffer = video_pool_take(&pool, p->decoder_size, 4096);
#ifndef HAVE_HW_VIDEO_AHEAD
    p->cache.buffer = video_pool_take(&pool, VIDEO_READ_BUFFER, 32);
    p->cache.capacity = VIDEO_READ_BUFFER;
    p->scaled = video_pool_take(&pool, VIDEO_OUTPUT_BUFFER, 32);
#endif
    p->audio_workspace_size = audio ? video_audio_workspace_size(demux) : 0;
    if (p->audio_workspace_size > 0)
    {
        p->audio_workspace = video_pool_take(&pool, p->audio_workspace_size,
                                             32);
        p->pcm_buffer = video_pool_take(&pool, VIDEO_PCM_BUFFER, 32);
    }
    uint8_t *prefix = prefix_size > 0 ?
        video_pool_take(&pool, prefix_size, 32) : NULL;
#ifdef HAVE_HW_VIDEO_AHEAD
    p->ring = video_pool_take(&pool, VIDEO_READER_MIN, 32);
    p->ring_size = p->ring ? pool.end - p->ring : 0;
#endif
    if (!sizes || !offsets || !stsc || !stts || (syncs > 0 && !sync) ||
        !p->decoder_buffer ||
#ifdef HAVE_HW_VIDEO_AHEAD
        !p->ring ||
#else
        !p->cache.buffer || !p->scaled ||
#endif
        (prefix_size > 0 && !prefix) ||
        (audio && (!p->audio_workspace || !p->pcm_buffer)))
        return false;

    const int parsed = demux->matroska ?
        mkv_demux_open(p->path, demux, sizes, samples, offsets, chunks,
                       stsc, runs, sync, syncs, stts, times,
                       prefix, prefix_size) :
        mp4v_demux_open(p->path, demux, sizes, samples, offsets, chunks,
                        stsc, runs, sync, syncs, stts, times,
                        prefix, prefix_size);
    if (parsed < 0 || !video_tables_sane(demux) || !video_stsc_sane(demux))
        return false;
#ifndef HAVE_HW_VIDEO_AHEAD
    p->cache.file_size = demux->file_size;
#endif
    p->duration_ms = video_duration_ms(demux);
    /* the track's display size gives the shape of anamorphic video */
    if (demux->display_width && demux->display_height &&
        (uint64_t)demux->display_width * demux->height * 100 / demux->width /
        demux->display_height - 99 > 2)
    {
        p->aspect_w = demux->display_width;
        p->aspect_h = demux->display_height;
    }
    return true;
}

#ifdef HAVE_HW_VIDEO_AHEAD
/* The file is read from there on */
static void video_read_from(struct video_play *p, uint32_t sample)
{
    uint32_t offset, size;

    if (mp4v_get_sample_cached(&p->demux, &p->cursor, sample,
                               &offset, &size) == 0)
        video_reader_seek(offset);
}

/* The decoder for pictures from sample on, a key one, those before from_ms
 * not to be shown. With the screen asleep it doesn't run; it is started again
 * when the screen is back. False if it can't be opened. */
static bool video_decoder_from(struct video_play *p, uint32_t sample,
                               uint32_t from_ms)
{
    const struct mp4v_demux_res *demux = &p->demux;

    video_timing_for_sample(demux, sample, &p->timing);
    p->sample = p->first_sample = p->next_key = sample;
    p->from_ms = from_ms;
    p->have_frame = false;
    p->stop = VIDEO_NO_STOP;
    p->strip_owed = true;
    video_read_from(p, sample);
    p->waits_until = *rb->current_tick + (p->slept || p->decoder == NULL ?
                                          VIDEO_START_WAIT_TICKS :
                                          VIDEO_WAIT_TICKS);
    if (p->decoder != NULL)
    {
        video_note_trouble(p);
        p->slept = p->vdec->restart(p->decoder) > 0;
        return true;
    }
    p->decoder = p->vdec->open(p->decoder_buffer, p->decoder_size,
                               (demux->width + 15) & ~15,
                               (demux->height + 15) & ~15);
    return p->decoder != NULL &&
           p->vdec->configure(p->decoder, demux->codecdata,
                              demux->codecdata_len) >= 0;
}

/* Everything anew: the decoder from sample on, a key picture, the sound and
 * the clock from from_ms on, not before the sample. The clock stands until
 * there is a picture; the one on the screen stays until then. */
static bool video_restart_at(struct video_play *p, uint32_t sample,
                             uint32_t from_ms)
{
    video_timing_for_sample(&p->demux, sample, &p->last_timing);
    p->last_sample = sample;
    p->displayed_ms = MAX(from_ms, video_pts_ms(&p->demux, &p->last_timing));
    p->waits = true;
    video_reader_first();
    if (!video_decoder_from(p, sample, p->displayed_ms))
        return false;
    if (p->have_audio)
    {
        /* also after the sound had ended */
        video_audio_seek(p->displayed_ms);
        p->audio_master = true;
    }
    video_clock_set(p, p->displayed_ms);
    p->pause_started = *rb->current_tick;
    return true;
}

static bool video_restart(struct video_play *p, uint32_t sample)
{
    p->same_key = 0;
    return video_restart_at(p, sample, 0);
}
#else
/* Everything from sample on anew, a key picture: the decoder, the sound and
 * the clock. The picture on the screen stays until the next. */
static bool video_restart(struct video_play *p, uint32_t sample)
{
    const struct mp4v_demux_res *demux = &p->demux;
    const int width = (demux->width + 15) & ~15;
    const int height = (demux->height + 15) & ~15;

    video_timing_for_sample(demux, sample, &p->timing);
    p->sample = p->last_sample = sample;
    p->lead = 0;
    p->have_frame = false;
    p->displayed_ms = video_pts_ms(demux, &p->timing);
    video_decoder_close(p);
    p->decoder = p->vdec->open(p->decoder_buffer, p->decoder_size,
                               width, height);
    if (p->decoder == NULL ||
        p->vdec->configure(p->decoder, demux->codecdata,
                           demux->codecdata_len) < 0)
        return false;
    if (p->have_audio)
    {
        /* also after the sound had ended */
        video_audio_seek(p->displayed_ms);
        p->audio_master = true;
    }
    video_clock_set(p, p->displayed_ms);
    p->pause_started = *rb->current_tick;
    return true;
}
#endif /* HAVE_HW_VIDEO_AHEAD */

static bool video_seek(struct video_play *p, uint32_t target_ms)
{
    const bool on = target_ms > p->displayed_ms;
    uint32_t sample = video_sample_for_ms(&p->demux, target_ms, &p->timing);

    /* a step on that falls short of a key picture goes to the next one */
    if (on && sample <= p->last_sample)
    {
        const uint32_t next = video_next_keyframe(&p->demux, p->last_sample);
        if (next < p->demux.num_samples)
            sample = next;
    }
#ifdef HAVE_HW_VIDEO_AHEAD
    video_run_begins(p, VIDEO_RUN_SEEK);
#endif
    return video_restart(p, sample);
}

/* The sound for video_restart() to start. A track that can't be played leaves
 * the video without sound. */
static void video_start_audio(struct video_play *p)
{
    const struct mp4v_demux_res *demux = &p->demux;

    if (demux->audio_unsupported ||
        !(demux->audio_frame_samples > 0 || demux->audio_table ||
          (demux->audio_format == MAKEFOURCC('m', 'p', '4', 'a') &&
           demux->audio_codecdata_len > 0)) ||
        video_audio_init(p->path, demux, p->audio_workspace,
                         p->audio_workspace_size, p->pcm_buffer,
                         VIDEO_PCM_BUFFER) != 0)
        return;
    p->have_audio = p->audio_master = true;
}

/* Returns as video_probe(), which it follows. */
static int video_start(struct video_play *p, void *buffer, size_t size)
{
    rb->viewportmanager_theme_enable(SCREEN_MAIN, false, NULL);
    p->has_screen = true;
    video_screen_black();
    if (!video_load_tables(p, buffer, size))
        return LANG_VIDEO_UNPLAYABLE;
#ifdef HAVE_HW_VIDEO_AHEAD
    if (!video_reader_start(p->path, p->demux.file_size, p->ring,
                            p->ring_size))
        return LANG_VIDEO_UNPLAYABLE;
#else
    p->fd = rb->open(p->path, O_RDONLY);
    if (p->fd < 0)
        return LANG_VIDEO_UNPLAYABLE;
#endif
    rb->pcmbuf_fade(false, true);
    rb->sound_set(SOUND_VOLUME, rb->global_status->volume);
    video_start_audio(p);

    uint32_t sample = video_resume_load(p->path, p->demux.num_samples);
    while (sample > 0 && !mp4v_is_keyframe(&p->demux, sample))
        sample--;
#ifdef HAVE_HW_VIDEO_AHEAD
    video_run_begins(p, VIDEO_RUN_START);
#endif
    if (!video_restart(p, sample))
        return LANG_VIDEO_UNPLAYABLE;
    p->started = true;
    /* the key that opened it, and the wheel's steps while it loaded */
    rb->button_clear_pressed();
    video_ui_start();
    return 0;
}

/** The picture **/

#ifdef HAVE_HW_VIDEO_DISPLAY
/* Fit the frame to the screen and start its transfer, once the previous
 * transfer has finished. The transfer runs on while the next picture is
 * decoded; a decoder keeps its last output picture until the next one. */
static void video_display_hardware(const struct video_play *p,
                                   const struct hw_video_frame *frame)
{
    const struct hw_video_display_api *hw = rb->hw_video_display;
    int w, h, aspect_w, aspect_h;

    if (frame->width < 2 || frame->height < 2 ||
        frame->width > 4096 || frame->height > 4096 || hw->finish() < 0)
        return;
    aspect_w = p->aspect_w ? p->aspect_w : frame->width;
    aspect_h = p->aspect_w ? p->aspect_h : frame->height;
    w = SCREEN_W;
    h = aspect_h * SCREEN_W / aspect_w;
    if (h > SCREEN_H)
    {
        h = SCREEN_H;
        w = aspect_w * SCREEN_H / aspect_h;
    }
    w &= ~1;
    h &= ~1;
    hw->present(frame, ((SCREEN_W - w) / 2) & ~1,
                ((SCREEN_H - h) / 2) & ~1, w, h);
}
#endif

#ifdef HAVE_HW_VIDEO_AHEAD
/* The strip as it is now over the picture. The decoder shows the pictures
 * itself: fresh is always false. */
static void video_show(struct video_play *p, bool fresh)
{
    const struct video_view view = video_view(p);
    int rows = 0;
    const fb_data *strip = video_ui_strip(&view, &rows);

    (void)fresh;
    p->strip_owed = p->vdec->set_overlay(p->decoder, strip,
                                         strip ? SCREEN_H - rows : 0,
                                         rows) < 0;
    p->drawn_tick = *rb->current_tick;
}
#else
/* The picture on the screen with the strip as it is now; fresh: the decoder's
 * last one, else the one shown before. */
static void video_show(struct video_play *p, bool fresh)
{
    const struct video_view view = video_view(p);
#ifdef HAVE_HW_VIDEO_DISPLAY
    const struct hw_video_display_api *hw = rb->hw_video_display;
    struct hw_video_frame frame;
    int rows = 0;

    if (hw->set_overlay)
    {
        const fb_data *strip = video_ui_strip(&view, &rows);
        hw->set_overlay(strip, strip ? SCREEN_H - rows : 0, rows);
    }
    if (p->decoder && (fresh || p->have_frame) &&
        video_frame_acquire(p->vdec, p->decoder, &frame, 1) >= 0)
        video_display_hardware(p, &frame);
#else
    unsigned char *const planes[3] = {
        p->scaled, p->scaled + SCREEN_W * SCREEN_H,
        p->scaled + SCREEN_W * SCREEN_H * 5 / 4
    };

    if (fresh)
    {
        struct hw_video_frame frame;
        if (video_frame_acquire(p->vdec, p->decoder, &frame, 1) < 0 ||
            video_frame_scale(&frame, p->scaled, SCREEN_W, SCREEN_H,
                              p->aspect_w, p->aspect_h) < 0)
            return;
    }
    video_ui_draw(planes, fresh, &view);
    rb->lcd_blit_yuv(planes, 0, 0, SCREEN_W, 0, 0, SCREEN_W, SCREEN_H);
#endif
    p->have_picture = true;
    p->drawn_tick = *rb->current_tick;
}
#endif /* HAVE_HW_VIDEO_AHEAD */

static void video_hold(struct video_play *p, bool pause)
{
    p->paused = pause;
    if (pause)
    {
        p->pause_started = *rb->current_tick;
        if (p->have_audio)
        {
            video_audio_pause();
            video_pcm_pause(true);
        }
    }
    else
    {
        p->start_tick += *rb->current_tick - p->pause_started;
        if (p->have_audio)
        {
            video_audio_resume();
            video_pcm_pause(false);
        }
    }
    video_boost(p, !pause);
}

static void video_set_paused(struct video_play *p, bool pause)
{
    if (pause == p->paused)
        return;
    video_hold(p, pause);
    video_light(!pause);
    p->light_due = false;
}

static void video_pause_dark(struct video_play *p)
{
    if (!p->paused)
    {
        video_hold(p, true);
        p->light_due = true;
    }
    video_place_save(p);
}

#ifdef HAVE_HW_VIDEO_AHEAD
/* The pictures again from the place, the decoder having lost all or made
 * nothing of the key one. Paused, or before the first picture: the place's own
 * if it is there soon, else from the key one before it. While it plays they
 * join the sound, which goes on: with the pictures it has passed by the time
 * they are decoded left out, or from the next key one if that is sooner. */
static bool video_begin_again(struct video_play *p)
{
    const struct mp4v_demux_res *demux = &p->demux;
    const uint32_t place = p->last_sample;
    const uint32_t next = video_next_keyframe(demux, place);
    const uint32_t frame_us = MAX((uint64_t)p->duration_ms * 1000 /
                                  demux->num_samples, 1);
    const uint32_t pace_us = p->vdec->pace_us(p->decoder);
    const uint32_t spare_us = frame_us > pace_us ? frame_us - pace_us : 0;
    struct video_timing timing;
    uint32_t key = place;

    while (key > 0 && !mp4v_is_keyframe(demux, key))
        key--;
    const uint64_t way_us = (uint64_t)(place - key) * pace_us;
    if (p->paused || p->waits)
        return video_restart_at(p, key, way_us <= VIDEO_EXACT_US ?
                                        p->displayed_ms : 0);

    /* started before the clock is read: that takes a while */
    if (!video_decoder_from(p, key, 0))
        return false;
    p->from_ms = video_clock_ms(p) +
                 way_us * frame_us / MAX(spare_us, frame_us / 4) / 1000;
    if (next >= demux->num_samples)
        return true;
    video_timing_for_sample(demux, next, &timing);
    if (video_pts_ms(demux, &timing) <= p->from_ms)
    {
        p->timing = timing;
        p->sample = p->first_sample = p->next_key = next;
        p->from_ms = 0;
    }
    return true;
}

static bool video_bring_back(struct video_play *p)
{
    video_run_begins(p, VIDEO_RUN_RETURN);
    p->same_key = 0;
    return video_begin_again(p);
}
#endif

/* Does what a key or an event asked for. *moved: the video goes on from
 * another place, or from a decoder opened anew. */
static enum video_next video_act(struct video_play *p,
                                 const struct video_request *request,
                                 bool *moved)
{
    *moved = false;
    switch (request->action)
    {
        case VIDEO_ACTION_NONE:
            break;
        case VIDEO_ACTION_PLAY:
#ifdef HAVE_HW_VIDEO_AHEAD
            /* the sound waits for the picture's return */
            if (p->slept && !video_bring_back(p))
                return VIDEO_FAILED;
#else
            if (p->decoder == NULL)
            {
                if (!video_seek(p, p->displayed_ms))
                    return VIDEO_FAILED;
                *moved = true;
            }
#endif
            video_set_paused(p, false);
            break;
        case VIDEO_ACTION_PAUSE:
            video_set_paused(p, true);
            if (!request->play)
                video_place_save(p);
            break;
        case VIDEO_ACTION_SEEK:
            if (!video_seek(p, request->target_ms))
                return VIDEO_FAILED;
            *moved = true;
            video_set_paused(p, !request->play);
            break;
        case VIDEO_ACTION_SLEEP:
            video_pause_dark(p);
#ifndef HAVE_HW_VIDEO_AHEAD
            /* its clocks off for the sleep: opened again after it */
            video_decoder_close(p);
#endif
            rb->default_event_handler(SYS_SLEEP_FLUSH);
            break;
        case VIDEO_ACTION_LEAVE:
            return VIDEO_LEFT;
        case VIDEO_ACTION_USB:
            return VIDEO_USB;
    }
    return p->closed ? VIDEO_LEFT : VIDEO_GO_ON;
}

/* What the keys leave to do between the pictures */
static void video_housekeep(struct video_play *p, bool key)
{
    const bool lit = video_lcd_on();
    const bool woke = lit && !p->lit;
    const bool went = p->lit && !lit;
    const struct video_view view = video_view(p);

    p->lit = lit;
    /* the screen put out while it plays, which its light's timeout doesn't
     * do: by the Sleep Timer on a charger, whose pause is the music's only */
    if (went && !p->paused && !rb->button_hold())
    {
        video_pause_dark(p);
        return;
    }
    if (p->light_due && (woke || key))
    {
        p->light_due = false;
        video_light(!p->paused);
    }
    if (!p->paused && TIME_AFTER(*rb->current_tick, p->awake_tick + HZ))
    {
        p->awake_tick = *rb->current_tick;
        /* it is in use; but the Sleep Timer, set to, would start again */
        if (rb->get_sleep_timer() == 0)
            rb->reset_poweroff_timer();
    }
    if (!lit || !p->have_picture)
        return;
    /* a picture due soon brings the strip's change with it */
    if (woke || (video_ui_due(&view) &&
                 (p->paused || TIME_AFTER(*rb->current_tick,
                                          p->drawn_tick + HZ / 10))))
        video_show(p, false);
}

/** The playing **/

/* The sound over, or not to be decoded: the video goes on by the tick. The
 * audio service stays for a seek back. */
static void video_sound_over(struct video_play *p, uint32_t clock_ms)
{
    if (!p->audio_master ||
        (!video_audio_failed() &&
         (video_audio_is_active() || !video_pcm_empty())))
        return;
    p->audio_master = false;
    video_clock_set(p, clock_ms);
}

#ifndef HAVE_HW_VIDEO_AHEAD
/* A picture on its way: decoded ahead of its time, shown at it. The decoder
 * may hold p->lead of them for reordering: what a decode puts out is then an
 * earlier sample's. At the end those held are drained, then the last one
 * stays for its time. */
struct video_picture
{
    bool draining, end_of_video;
    bool decoded;               /* or tried */
    int result;                 /* as decode_sample()'s */
    struct video_timing next;
    uint32_t show_ms, end_ms;
};

static void video_picture_begin(struct video_play *p, struct video_picture *f)
{
    const uint32_t pts_ms = video_pts_ms(&p->demux, &p->timing);
    const bool last = p->sample == p->demux.num_samples;

    rb->memset(f, 0, sizeof(*f));
    f->draining = last && p->lead;
    f->end_of_video = last && !p->lead;
    f->next = p->timing;
    video_timing_advance(&p->demux, &f->next);
    p->pts_ring[p->sample % VIDEO_PTS_RING] = pts_ms;
    f->show_ms = f->end_of_video ? p->displayed_end_ms :
        p->pts_ring[(p->sample - p->lead) % VIDEO_PTS_RING];
    f->end_ms = p->lead ?
        p->pts_ring[(p->sample - p->lead + 1) % VIDEO_PTS_RING] :
        video_pts_ms(&p->demux, &f->next);
}

static enum video_next video_picture_decode(struct video_play *p,
                                            struct video_picture *f)
{
    uint32_t offset, size;
    const uint8_t *packet;

    f->decoded = true;
    if (f->end_of_video)
    {
        f->result = 1;
        return VIDEO_GO_ON;
    }
    if (f->draining)
    {
        f->result = p->vdec->drain(p->decoder);
        if (f->result <= 0)
        {
            p->lead = 0;
            f->end_of_video = true;
        }
        return VIDEO_GO_ON;
    }
    /* a file cut short ends where it is cut */
    if (mp4v_get_sample_cached(&p->demux, &p->cursor, p->sample,
                               &offset, &size) < 0)
        return p->have_picture ? VIDEO_ENDED : VIDEO_FAILED;
    packet = video_read_packet(&p->cache, p->fd, offset, size);
    if (packet == NULL)
        return VIDEO_FAILED;
    f->result = p->vdec->decode_sample(p->decoder, packet, size,
                                       p->demux.nalu_len_size);
    return VIDEO_GO_ON;
}

/* True once it is time for the picture; else waits a little, reading ahead. */
static bool video_picture_due(struct video_play *p,
                              const struct video_picture *f)
{
    const uint32_t clock_ms = video_clock_ms(p);
    /* No early tolerance for the last picture's end, which would cut the
     * final audio samples. */
    const bool due = clock_ms + (f->end_of_video ? 0u : 2u) >= f->show_ms;

    /* Held since the start until it can run on without a gap; a first picture
     * already due goes on the screen before it. */
    if (p->have_audio && video_audio_ready() && (p->have_frame || !due))
        video_pcm_release();
    video_sound_over(p, clock_ms);
    if (due)
        return true;
    /* Sleep whole ticks, but yield within the last one so that the picture is
     * not late. */
    if (f->show_ms - clock_ms <= 1000u / HZ)
        rb->yield();
    else if (!video_read_ahead(&p->cache, p->fd, VIDEO_READ_AHEAD_STEP))
        rb->sleep(1);
    return false;
}

#endif /* !HAVE_HW_VIDEO_AHEAD */

/* A picture that doesn't decode: on to the next key picture, a few times. */
static enum video_next video_skip_damage(struct video_play *p)
{
    const uint32_t next = video_next_keyframe(&p->demux, p->sample);

    if (++p->failures >= (p->have_picture ? VIDEO_TRIES : VIDEO_TRIES_FIRST))
        return VIDEO_FAILED;
    if (next >= p->demux.num_samples)
        return p->have_picture ? VIDEO_ENDED : VIDEO_FAILED;
    return video_restart(p, next) ? VIDEO_GO_ON : VIDEO_FAILED;
}

#ifndef HAVE_HW_VIDEO_AHEAD
/* Shows the picture decoded, if it isn't too late, and goes to the next. */
static void video_picture_end(struct video_play *p,
                              const struct video_picture *f)
{
    if (f->result == 0 && vcodec == VIDEO_H264 && p->vdec->drain &&
        p->lead < VIDEO_PTS_RING - 1)
        p->lead++;
    if (f->result > 0)
    {
        const uint32_t clock_ms = video_clock_ms(p);

        p->failures = 0;
        p->good_sample = p->sample;
        /* late pictures are decoded for reference but not shown */
        if (!video_schedule_drop(f->end_ms, clock_ms, p->last_present_clock_ms,
                                 p->have_frame, f->end_ms >= p->duration_ms))
        {
            p->last_present_clock_ms = clock_ms;
            p->displayed_ms = f->show_ms;
            p->displayed_end_ms = f->end_ms;
            video_show(p, true);
            p->have_frame = true;
        }
    }
    /* The sound starts with the first picture, if it is ready by then */
    if (p->have_audio && p->have_frame && video_audio_ready())
        video_pcm_release();
    if (f->draining)
        p->lead--;
    else
    {
        p->last_sample = p->sample++;
        p->timing = f->next;
    }
}

/* Plays one picture, or what the keys ask for instead. */
static enum video_next video_play_picture(struct video_play *p)
{
    struct video_picture f;

    if (p->sample >= p->demux.num_samples && !p->have_audio && !p->lead)
        return VIDEO_ENDED;
    video_picture_begin(p, &f);
    while (true)
    {
        /* paused, with nothing left to show */
        const bool still = p->paused && (p->have_frame || !p->decoder);
        const struct video_view view = video_view(p);
        struct video_request request;
        enum video_next next;
        bool moved;

        video_ui_read(&view, still ? HZ / 10 : TIMEOUT_NOBLOCK, video_close,
                      &request);
        next = video_act(p, &request, &moved);
        if (next != VIDEO_GO_ON || moved)
            return next;
        video_housekeep(p, request.key);
        if (p->paused && (p->have_frame || !p->decoder))
            continue;
        /* Decode ahead while the sound for the picture shown plays: only the
         * presentation waits for the clock. */
        if (!f.decoded)
        {
            next = video_picture_decode(p, &f);
            if (next != VIDEO_GO_ON)
                return next;
        }
        if (f.result < 0 && !f.end_of_video)
            return video_skip_damage(p);
        if (f.result == 0 || video_picture_due(p, &f))
            break;
    }
    if (f.end_of_video)
        return VIDEO_ENDED;
    video_picture_end(p, &f);
    return VIDEO_GO_ON;
}

#else /* HAVE_HW_VIDEO_AHEAD */

/* The samples from p->sample on for the decoder, as many as it takes */
static void video_give(struct video_play *p)
{
    const struct mp4v_demux_res *demux = &p->demux;

    for (int i = 0; i < VIDEO_GIVE_AT_ONCE; i++)
    {
        const uint32_t ms = video_pts_ms(demux, &p->timing);
        uint32_t offset, size;
        bool failed;
        unsigned flags = 0;

        if (p->stop != VIDEO_NO_STOP || p->sample >= demux->num_samples ||
            ms > p->displayed_ms + VIDEO_AHEAD_MS)
            return;
        if (mp4v_get_sample_cached(demux, &p->cursor, p->sample,
                                   &offset, &size) < 0)
        {
            p->stop = VIDEO_CUT;
            return;
        }
        const uint8_t *packet = video_reader_packet(offset, size, &failed);
        if (packet == NULL)
        {
            if (failed)
                p->stop = VIDEO_UNREAD;
            return;
        }
        if (p->sample == p->next_key)
            flags |= HW_VIDEO_KEY;
        if (p->sample + 1 == demux->num_samples)
            flags |= HW_VIDEO_LAST;
        else if (ms < p->from_ms)
            flags |= HW_VIDEO_HIDE;
        const int got = p->vdec->queue(p->decoder, packet, size,
                                       demux->nalu_len_size,
                                       (int64_t)demux->start_ms * 1000 +
                                       p->timing.ticks * 1000000u /
                                       demux->timescale, flags);
        if (got > 0)
            return;
        if (got < 0)
        {
            p->stop = VIDEO_DAMAGED;
            return;
        }
        if (p->sample == p->next_key)
            p->next_key = video_next_keyframe(demux, p->sample);
        p->sample++;
        video_timing_advance(demux, &p->timing);
    }
}

/* The clock, and the place by it. It stands with the pause, and while there
 * is a wait for the first picture. */
static uint32_t video_follow_clock(struct video_play *p)
{
    const struct mp4v_demux_res *demux = &p->demux;
    struct video_timing next;

    if (!p->audio_master && (p->paused || p->waits))
    {
        video_clock_set(p, p->displayed_ms);
        p->pause_started = *rb->current_tick;
    }
    const uint32_t clock_ms = video_clock_ms(p);
    video_sound_over(p, clock_ms);
    p->displayed_ms = MIN(clock_ms, p->duration_ms);
    while (p->last_sample + 1 < demux->num_samples)
    {
        next = p->last_timing;
        video_timing_advance(demux, &next);
        if (video_pts_ms(demux, &next) > clock_ms)
            break;
        p->last_timing = next;
        p->last_sample++;
    }
    return clock_ms;
}

/* What the decoder says of the pictures given */
static enum video_next video_pictures(struct video_play *p,
                                      enum hw_video_state state)
{
    switch (state)
    {
        case HW_VIDEO_WAITS:
            break;
        case HW_VIDEO_SHOWS:
        case HW_VIDEO_READY:
        case HW_VIDEO_OVER:
            if (!p->have_frame)
                p->runs[p->run].longest_us =
                    MAX(p->runs[p->run].longest_us,
                        p->vdec->first_us(p->decoder));
            p->have_frame = p->have_picture = true;
            p->failures = p->same_key = 0;
            p->good_sample = p->last_sample;
            break;
        case HW_VIDEO_DAMAGED:
            if (p->same_key < VIDEO_SAME_KEY)
            {
                p->runs[p->run].again[p->same_key++]++;
                return video_begin_again(p) ? VIDEO_GO_ON : VIDEO_FAILED;
            }
            p->runs[p->run].skipped++;
            p->sample = p->last_sample;
            return video_skip_damage(p);
        case HW_VIDEO_LOST:
            return video_bring_back(p) ? VIDEO_GO_ON : VIDEO_FAILED;
        case HW_VIDEO_OFF:
            /* the sound can play on, with Hold: the file is read for it */
            p->slept = true;
            if (!p->paused)
                video_read_from(p, p->last_sample);
            break;
        case HW_VIDEO_FAILED:
            rb->health_note("video decoder: stopped at %lu ms",
                            (unsigned long)p->displayed_ms);
            if (++p->starts > VIDEO_STARTS || !video_bring_back(p))
                return VIDEO_FAILED;
            return VIDEO_GO_ON;
    }
    if (p->waits && !p->paused &&
        (!p->have_audio || video_audio_ready()) &&
        (state == HW_VIDEO_READY || state == HW_VIDEO_OVER ||
         !TIME_BEFORE(*rb->current_tick, p->waits_until)))
    {
        p->waits = false;
        if (p->have_audio)
            video_pcm_release();
        video_reader_all();
    }
    return VIDEO_GO_ON;
}

/* The sample that can't be given is due, those before it seen */
static enum video_next video_stopped(struct video_play *p)
{
    if (p->sample > p->first_sample &&
        p->displayed_ms < video_pts_ms(&p->demux, &p->timing))
        return VIDEO_GO_ON;
    switch (p->stop)
    {
        case VIDEO_CUT:
            return p->have_picture ? VIDEO_ENDED : VIDEO_FAILED;
        case VIDEO_UNREAD:
            return VIDEO_FAILED;
        case VIDEO_DAMAGED:
            return video_skip_damage(p);
        default:
            return VIDEO_GO_ON;
    }
}

/* A tick of the playing. The decoder shows the pictures by the clock: what is
 * left is to keep it supplied, and to do what the keys ask for. */
static enum video_next video_play_tick(struct video_play *p)
{
    /* nothing is on its way to the screen */
    const bool still = p->slept || (p->paused && p->have_frame);
    const struct video_view view = video_view(p);
    struct video_request request;
    enum video_next next;
    bool moved;

    video_ui_read(&view, still ? HZ / 10 : 1, video_close, &request);
    next = video_act(p, &request, &moved);
    if (next != VIDEO_GO_ON)
        return next;
    video_housekeep(p, request.key);

    const uint32_t clock_ms = video_follow_clock(p);
    if (!p->slept)
        video_give(p);
    const enum hw_video_state state =
        p->vdec->tick(p->decoder, (int64_t)clock_ms * 1000,
                      p->paused || p->waits);
    next = video_pictures(p, state);
    if (next == VIDEO_GO_ON)
        next = video_stopped(p);
    if (next == VIDEO_GO_ON && p->strip_owed && !p->slept)
        video_show(p, false);
    video_boost(p, p->waits && !p->slept && !(p->paused && p->have_frame));
    if (next == VIDEO_GO_ON && clock_ms >= p->duration_ms +
        (state == HW_VIDEO_OVER || p->slept ? 0 : VIDEO_OVERDUE_MS))
        return VIDEO_ENDED;
    return next;
}
#endif /* HAVE_HW_VIDEO_AHEAD */

enum video_result video_h264_play(const char *filepath, void *buffer,
                                  size_t buffer_size)
{
    struct video_play *p = &play;
    enum video_next next = VIDEO_GO_ON;

    rb->memset(p, 0, sizeof(*p));
    p->path = filepath;
#ifndef HAVE_HW_VIDEO_AHEAD
    p->fd = -1;
#endif
    p->awake_tick = *rb->current_tick;
    video_boost(p, true);
    video_light(true);
    /* the light's thread wakes the LCD */
    for (int i = 0; i < 2 * HZ && !video_lcd_on(); i++)
        rb->sleep(1);
    p->lit = video_lcd_on();

    int phrase = video_probe(p);
    if (phrase == 0)
        phrase = video_start(p, buffer, buffer_size);
    if (phrase == 0)
        while (next == VIDEO_GO_ON)
#ifdef HAVE_HW_VIDEO_AHEAD
            next = video_play_tick(p);
#else
            next = video_play_picture(p);
#endif
    p->ended = next == VIDEO_ENDED;
    if (next == VIDEO_FAILED)
        p->failures++;
    video_close(NULL);
    if (phrase < 0)
        return VIDEO_NO_VIDEO;
    if (phrase > 0 || next == VIDEO_FAILED)
        rb->splash_until_event(HZ * 2, rb->str(phrase > 0 ? phrase :
                                               LANG_VIDEO_UNPLAYABLE));
    if (p->has_screen)
        rb->viewportmanager_theme_undo(SCREEN_MAIN, next != VIDEO_USB);
    return next == VIDEO_USB ? VIDEO_FOR_USB : VIDEO_DONE;
}
