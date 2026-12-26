/***************************************************************************
 * was: ProkBox5g apps/video/bcmvp.h (d8685854)
 *              __________                   __    __________
 *   Open       \______   \_______    ____  |  | __\______   \  ____  ___  ___
 *   Source      |     ___/\_  __ \  /  _ \ |  |/ / |    |  _/ /  _ \ \  \/  /
 *   Player      |    |     |  | \/ (  <_> )|    <  |    |   \(  <_> ) >    <
 *   Firmware    |____|     |__|     \____/ |__|_ \ |______  / \____/ /__/\_ \
 *                                               \/        \/               \/
 *
 * Custom firmware for the iPod Video, 5th generation (5G and 5.5G).
 * Not affiliated with or endorsed by Apple Inc.
 *
 * Copyright (C) 2026 prokopto-dev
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

/* The iPod's side of the video program's protocol ("VP"): the header, both
   rings with their encoded indices, the bitstream FIFO's bookkeeping,
   replies and events, and the liveness check.  The numbers come from
   bcmfw/hostproto.h, which is shared with the program.  Logic over a port
   (struct bvp_port) alone.

   No call waits without a deadline.  The FIFO and the command ring
   answer "no room" at once (BVP_AGAIN) and the caller retries on its next
   tick; replies are collected by bvp_poll(), and only bvp_call() waits,
   for one reply, up to its timeout. */

#ifndef BCMVP_H
#define BCMVP_H

#include <stdbool.h>
#include <stdint.h>

/* Every port call returns in bounded time: < 0 when the host port gave
   up.  wr_block writes n halfwords (an even count: the port moves 32-bit
   words) from a word-aligned src to consecutive addresses from a word-
   aligned addr. */
struct bvp_port
{
    int (*rd)(uint32_t addr, uint32_t *val);
    int (*wr)(uint32_t addr, uint32_t val);
    int (*wr_block)(uint32_t addr, const uint16_t *src, uint32_t n);
    uint32_t (*now_us)(void);
    void (*yield)(void);
};

/* Return codes besides the protocol's HP_OK / HP_E_* (0-11) */
#define BVP_AGAIN       0x100   /* FIFO, queue or ring full: retry later */
#define BVP_E_PORT      (-1)    /* the host port gave up */
#define BVP_E_TIMEOUT   (-2)    /* no reply in time */
#define BVP_E_PROTO     (-3)    /* no protocol, another major, a bad header */
#define BVP_E_STATE     (-4)    /* no session, or packets out of order */

#define BVP_MAX_PKTS    64      /* packets in the FIFO (pushed, not consumed) */
#define BVP_REPLIES     8       /* replies kept until collected */
#define BVP_REPLY_WORDS 31      /* a reply's whole payload (HP_MAX_PAYLOAD
                                   less the status): TV's 29 words, the
                                   census's 19 (16 cut both short) */
#define BVP_DEAD_US     200000  /* heartbeat unchanged this long: dead */

struct bvp_reply
{
    uint16_t tag;               /* 0: free */
    uint8_t op;
    uint8_t n;                  /* payload words kept */
    int32_t status;
    uint32_t p[BVP_REPLY_WORDS];
};

struct bvp_pkt
{
    uint32_t off;               /* in the FIFO, bytes, 64-aligned */
    uint32_t len;               /* bytes */
    bool posted;                /* its FEED went out */
};

struct bvp
{
    const struct bvp_port *port;
    uint32_t version, caps;
    uint32_t codec;             /* OPEN's HP_CODEC_*: 0 for H.264 */
    uint32_t cmd_base, cmd_size, evt_base, evt_size;
    uint32_t fifo_host, fifo_size;      /* from the header */
    uint32_t cmd_wr, evt_rd;    /* the indices we own, 16-bit */
    uint16_t tag;

    /* the session (OPEN's reply) */
    uint32_t session, depth, sess_fifo, sess_fifo_size;
    /* OPEN's SDRAM words (minor 2; hostproto.md, "OPEN"): on HP_OK the
       set-up word and (minor 3) the memory test's in sd[4], on
       HP_E_NOMEM all five; sd_n = how many came */
    uint32_t sd[5], sd_n;

    /* FIFO: packets in order, [head, head + n) of pkt[], oldest first */
    struct bvp_pkt pkt[BVP_MAX_PKTS];
    uint32_t head, n;
    uint32_t wpos;              /* bytes: where the next packet starts */
    uint32_t fill;              /* bytes of the packet being written */
    uint32_t rd_seen;           /* FIFO_RD as last read, 64-byte units */
    uint32_t done_units;        /* consumed, not yet matched to packets */
    uint32_t in_flight;         /* posted and not consumed */

    struct bvp_reply replies[BVP_REPLIES];

    /* events (tag 0) */
    bool eos, lost;
    int32_t last_error;         /* EV_ERROR's status, 0 if none */
    bool evt_rd_stale;          /* HP_EVT_RD's last write failed */
    uint32_t idx_raw;           /* the last index word read, as read */
    uint32_t evt_torn, evt_raw; /* polls in a row that found HP_EVT_WR
                                   torn, and the word */
    uint32_t errors, events;
    /* FEEDs the image refused (their error replies): the packet
       is never consumed, so FIFO_RD stops and every later FEED is out of
       place (HP_E_FIFO).  The count and the first refusal's status and
       the image's expected offset, for vpcore's restart */
    uint32_t feed_refused;
    int32_t feed_err;
    uint32_t feed_want;

    /* liveness */
    uint32_t beat, beat_at_us, beat_same;
    bool beat_valid;

};

/* Reads the header (the image wrote HP_VERSION last); 0, or BVP_E_PROTO
   when the image offers no protocol or another major, or BVP_E_PORT. */
int bvp_attach(struct bvp *v, const struct bvp_port *port);

/* Queues one command: 0 and *tag set, BVP_AGAIN when the ring has no
   room, or BVP_E_PORT.  Never waits. */
int bvp_send(struct bvp *v, uint32_t op, const uint32_t *args, uint32_t n,
             int *tag);

/* Drains the event ring: replies are kept for bvp_take(), events set the
   flags above.  Returns the records read, or BVP_E_PORT. */
int bvp_poll(struct bvp *v);

/* The reply to tag, once bvp_poll() has seen it: its status (HP_OK or
   HP_E_*, >= 0) with up to cap payload words in out (*n set), and the
   slot freed.  BVP_AGAIN while it hasn't come. */
int bvp_take(struct bvp *v, int tag, uint32_t *out, uint32_t cap,
             uint32_t *n);

/* bvp_send, then bvp_poll and port->yield until the reply or timeout_us.
   Returns the reply's status or a BVP_E_* code. */
int bvp_call(struct bvp *v, uint32_t op, const uint32_t *args, uint32_t n,
             uint32_t *out, uint32_t cap, uint32_t *got, uint32_t timeout_us);

/* HELLO: our major/minor; HP_OK, HP_E_VERSION or BVP_E_*. */
int bvp_hello(struct bvp *v);

/* OPEN for H.264: the stream's size, a HP_MODE_* and HP_OPEN_* flags,
   on the full panel.  HP_OK and the session set up, or the error. */
int bvp_open(struct bvp *v, uint32_t w, uint32_t h, uint32_t mode_flags);

/* CLOSE: HP_OK, or the error; the session ends on our side either way. */
/* flags: 0, or HP_CLOSE_SDRAM_IDLE (bcmfw/hostproto.h): the image idles
   SDRAM after the session (Apple's sequence) and the next OPEN brings it
   up again; its reply gains one HP_CLOSE_SD_* word.  Not used: not tried
   on an iPod */
int bvp_close(struct bvp *v, uint32_t flags);

/* Starts a packet of len bytes in the FIFO: 0, or BVP_AGAIN when the FIFO
   or the packet queue is full.  Then bvp_pkt_write() the bytes in order
   from word-aligned buffers (every piece but the last a multiple of 4
   bytes; the last is padded to one, inside the packet's 64-byte slot)
   and bvp_pkt_end(). */
int bvp_pkt_begin(struct bvp *v, uint32_t len);
int bvp_pkt_write(struct bvp *v, const void *buf, uint32_t len);
void bvp_pkt_end(struct bvp *v);
/* Drops the packet being written (begun, not ended): a host-port failure
   part way through it; the next one starts where it did. */
void bvp_pkt_abort(struct bvp *v);

/* FEED for the oldest packet not yet posted, with its PTS (us) and
   HP_FEED_* flags: 0, BVP_AGAIN (ring full), BVP_E_STATE (none pushed) or
   BVP_E_PORT. */
int bvp_feed(struct bvp *v, int64_t pts_us, uint32_t flags);

/* Packets pushed and not yet posted. */
uint32_t bvp_unposted(const struct bvp *v);

/* Reads FIFO_RD and retires the packets the BCM has finished with. */
int bvp_refresh(struct bvp *v);

/* false when the heartbeat hasn't moved for BVP_DEAD_US (over three
   looks or more) or the image reports a fault on the LCD command word.
   Look often: the beat is 8 bits of a 1.024 ms count, so it comes round
   every 262 ms, and looks that far apart can see the same value on a
   live image; on every tick (10-100 ms) two equal looks in a row can't
   be aliased. */
bool bvp_alive(struct bvp *v);

#endif /* BCMVP_H */
