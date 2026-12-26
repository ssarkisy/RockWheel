/***************************************************************************
 *              __________                   __    __________
 *   Open       \______   \_______    ____  |  | __\______   \  ____  ___  ___
 *   Source      |     ___/\_  __ \  /  _ \ |  |/ / |    |  _/ /  _ \ \  \/  /
 *   Player      |    |     |  | \/ (  <_> )|    <  |    |   \(  <_> ) >    <
 *   Firmware    |____|     |__|     \____/ |__|_ \ |______  / \____/ /__/\_ \
 *                                               \/        \/               \/
 *
 * Added to ProkBox5g's bcmfw (d8685854) for RockWheel's player: finished
 * pictures held in SDRAM until their time.  The host's clock (HP_SHOW_CLOCK)
 * says when that is, and the picture whose time comes goes to the panel even
 * while another is being decoded: show_tick() runs from inside the decoder.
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
#ifndef BCMFW_SHOW_H
#define BCMFW_SHOW_H

/* Rows of a picture on their way to SDRAM: two pieces by turns */
#define SHOW_PIECE_ROWS     16
#define SHOW_PIECE          (SHOW_PIECE_ROWS * VIDEO_FB_PITCH)
/* As far ahead as can't be told: no clock running */
#define SHOW_NO_CLOCK       0x7FFFFFFF

void show_open(int by_clock);
void show_close(void);
/* Whether the picture of time pts, not counted yet, has too little time left
 * for the filter */
int show_hurry(uint32_t pts);
/* us until it is due (below 0: past), or SHOW_NO_CLOCK */
int32_t show_ahead(uint32_t pts);

/* A place for another picture is free */
int show_room(void);
/* Its next piece of rows from row on, w x SHOW_PIECE_ROWS at most: where to
 * put them (VIDEO_FB_PITCH apart), and then away with them */
uint16_t *show_piece(uint32_t row);
void show_piece_done(uint32_t row);
/* The picture is whole; rows: its height.  at_once: shown now, whatever the
 * clock */
void show_add(uint32_t pts_lo, uint32_t pts_hi, uint32_t rows, int at_once);

/* None ready any more */
void show_drop(void);

/* Pictures ready, before their time */
uint32_t show_held(void);
/* The clock runs and one of them goes up in a moment */
int show_next_due(void);

/* The last picture shown, in VIDEO_FB as it was made.  0: none yet */
int show_last(void);

/* What is due goes up.  Never waits; called from every loop that lasts
 * (SHOW_TICK), it returns at once until show_at */
void show_tick(void);
extern uint32_t show_at;
#define SHOW_TICK() \
    do { if ((int32_t)(REG(TIMER_CLO) - show_at) >= 0) show_tick(); } while (0)

/* Copies by DMA channel 7 (sub-channel 1), one at a time: whole 32 bytes,
 * both ends aligned.  copy waits for its end; the ring's are h264_set_ring()'s
 * start and busy */
void show_copy(void *dst, const void *src, size_t n);
int show_ring_start(void *dst, const void *src, size_t n);
int show_ring_busy(void);

/* video.c's: the picture in VIDEO_FB to the panel */
void video_push(uint32_t pts_lo, uint32_t pts_hi);

#endif /* BCMFW_SHOW_H */
