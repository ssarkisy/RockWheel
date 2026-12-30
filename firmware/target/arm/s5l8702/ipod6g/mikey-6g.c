/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 by Hemant Kumar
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

/* "Mikey" is the internal controller for the headphone jack microphone and
 * the inline earphone remote (I2C bus 0, address 0x72).
 *
 * Register protocol (reverse engineered on-device, 2026-07):
 *   reg0 = 0x2f     remote-reporting mode. The low 3 bits are the mic bias
 *                   level (7, same as the recording path uses); 0x28 arms
 *                   the button detection engine. The chip resets on jack
 *                   removal (all registers read zero afterwards), so the
 *                   mode is re-armed on insertion.
 *   reg4 & 0x40     identified-remote bit, set after the chip hears an
 *                   Apple remote's ID chirp. UNIT-DEPENDENT: reliably
 *                   latched on one 6G, never observed on two other
 *                   120GB units, so nothing is gated on it; it is only
 *                   shown in the hardware debug screen.
 *   reg4 & 0x01     center (play/pause) held; a level signal. Can
 *                   flicker while the mode is (re)armed, hence the
 *                   "armed" guard below. A press reads 0x05, but 0x04
 *                   alone also blips for ~10ms after a release: no press.
 *   reg5            volume edge events, each readable for ~100ms:
 *                   0x04 vol+ press, 0x08 vol+ release,
 *                   0x01 vol- press, 0x02 vol- release.
 *                   0x30 is the accessory-ID event (no button meaning).
 * The remote itself signals volume as static DC loads on the mic line and
 * identifies via a one-time ultrasonic chirp (the same scheme David Carne
 * documented for the shuffle 3G remote); Mikey does that level and chirp
 * detection in hardware and reports the results as above. */

#include "system.h"
#include "cpu.h"
#include "kernel.h"
#include "thread.h"
#include "button.h"
#include "i2c-s5l8702.h"
#include "mikey-target.h"

#define MIKEY_ADDR      0x72
#define MIKEY_REG_MODE  0       /* mic bias + detection-engine mode */
#define MIKEY_REG_BTN   4       /* center-button level */
#define MIKEY_REG_EVT   5       /* volume press/release edge events */

#define MIKEY_MODE_OFF      0x05    /* reset default, mic line unpowered */
#define MIKEY_MODE_MIC      0x07    /* mic bias raised, for recording */
#define MIKEY_MODE_REMOTE   0x2f    /* mic bias + button detection */

#define MIKEY_ID_FLAG       0x40    /* identified-remote latch in reg4 */
#define MIKEY_BTN_CENTER    0x01
#define MIKEY_EVT_VOLUP_DN  0x04
#define MIKEY_EVT_VOLUP_UP  0x08
#define MIKEY_EVT_VOLDN_DN  0x01
#define MIKEY_EVT_VOLDN_UP  0x02

/* The poll interval, which every *_POLLS count here is in. sleep(n) wakes
 * n+1 ticks later when called right after a tick, as a polling thread
 * does, so the thread sleeps one tick less than this. */
#define MIKEY_POLL_TICKS    (HZ/50)     /* 20ms */

/* A press+release pair landing in a single poll is stretched over this
 * many polls, so the button driver's debounce (two identical consecutive
 * reads at the 10ms button tick) still accepts the click. */
#define MIKEY_CLICK_POLLS   2

/* Center-button press duration is unreliable after the event engine has
 * been idle: reg4's release may arrive ~1.8s late. Count rising edges
 * instead, then emit one fixed-length multimedia key after the gesture
 * window: one click play/pause, two next, three previous, as Apple's
 * firmware does. The window is in ticks, as a late poll must not stretch
 * it over the next gesture. A failed read of reg4 is no release (see
 * mikey_thread()). A fourth press within the window means two gestures ran
 * together, as two quick double clicks do: the longer pause tells where the
 * first ended. */
#define MIKEY_GESTURE_WINDOW_TICKS (HZ/2) /* from the last press */
#define MIKEY_GESTURE_PULSE_POLLS  3   /* 60ms button pulse */

unsigned char mikey_read(int address)
{
    /* default to "no press, no events" if the transfer fails: the chip
     * NAKs while it resets itself around jack removal/insertion */
    unsigned char val = 0;
    i2c_read(0, MIKEY_ADDR, address, 1, &val);
    return val;
}

int mikey_write(int address, unsigned char val)
{
    return i2c_write(0, MIKEY_ADDR, address, 1, &val);
}

void mikey_reset(void)
{
    mikey_write(MIKEY_REG_MODE, MIKEY_MODE_OFF);
    mikey_write(1, 0x80);
}

static volatile int mikey_btn = BUTTON_NONE;
static volatile bool mic_active = false;
static bool mikey_detected = false;
static long mikey_stack[DEFAULT_STACK_SIZE/sizeof(long)];

bool mikey_present(void)
{
    return mikey_detected;
}

/* The recording path owns the chip while the jack mic is enabled; the
 * polling thread backs off and re-arms the remote mode afterwards. */
void mikey_set_mic_capture(bool enable)
{
    mic_active = enable;
    if (enable)
        mikey_write(MIKEY_REG_MODE, MIKEY_MODE_MIC);
    else
        mikey_reset();
}

/* A held volume button repeats as long as it is held, and the inline
 * remote leaves a dark screen dark (button.c) and isn't stopped by the hold
 * switch: a hold whose release is lost ramps the volume to the limit
 * unseen, in a pocket or right after boot with nothing playing, and keeps
 * the player from idling off. So a hold ends on its own after this long; by then a
 * held button has run through the whole volume range anyway. */
#define MIKEY_VOL_HOLD_POLLS    375     /* 7.5s */

/* The release edge is readable for ~100ms only: a poll that comes this
 * late after the one before may have missed it, so the holds are dropped
 * then (a press still readable sets them again). The thread is held up
 * that long while other threads work without yielding, most of all
 * during boot. A shorter delay cannot lose an edge and keeps a hold. */
#define MIKEY_EVT_LATE_TICKS    (HZ/10)

/* Decode one volume button's press/release edge events into a held state.
 * A real hold only produces the two edges, so between them *held carries
 * the state; *click stretches a same-poll press+release (see above);
 * *hold counts the polls of a hold against MIKEY_VOL_HOLD_POLLS. */
static void mikey_decode_vol(unsigned char evt, unsigned char dn,
                             unsigned char up, bool *held, int *click,
                             int *hold)
{
    if (*click > 0 && --*click == 0)
        *held = false;

    if (evt & dn)
    {
        *held = true;
        *click = (evt & up) ? MIKEY_CLICK_POLLS : 0;
        *hold = 0;
    }
    else if ((evt & up) && *click == 0)
        *held = false;

    if (*held && ++*hold > MIKEY_VOL_HOLD_POLLS)
    {
        *held = false;
        *click = 0;
    }
}

/* Phantom-load failsafe: some passive cables present a DC load on the
 * mic line that Mikey decodes as a volume button, producing a press
 * edge the moment the detection engine arms and never a release (seen
 * in the wild as volume ramping to zero on its own). A press edge this
 * early cannot be a human, so it suppresses that button until a
 * release edge proves a real remote is attached. This is the
 * edge-event analog of the center button's "armed" guard, which
 * already keeps mic-less TRS plugs (a permanent mic-line short) from
 * reading as a stuck center button. As long as the center button's
 * window below: the plug is still moving and the mic bias settling after
 * the first 200ms, and a stray press edge after that was taken as a hold. */
#define MIKEY_ARM_WINDOW_POLLS  75      /* 1.5s after (re)arming */

/* Plug-in failsafe for the center button, the counterpart of the window
 * above: while the plug is pushed in and the detection engine arms, reg4 can
 * read pressed and released again, which the "armed" guard alone (a reading
 * that starts pressed) misses, and which would resume playback as the
 * headphones go in. So no center press counts this long after (re)arming,
 * and one still held when the window closes has to be released first. */
#define MIKEY_CENTER_ARM_POLLS  75      /* 1.5s after (re)arming */

/* Per-poll decode state, kept apart from the thread's power/mode
 * bookkeeping so the register-to-button logic is a pure function of
 * (state, reg4, reg5, late poll, tick). */
struct mikey_decode {
    bool armed;          /* need a released reading before first press */
    bool vol_up, vol_dn;
    int up_click, dn_click;
    int up_hold, dn_hold; /* polls since the hold's press edge */
    int arm_window;      /* polls left of phantom-press suppression window */
    bool up_suppressed, dn_suppressed;
    int center_window;   /* polls left in which no center press counts */
    bool center_down;    /* debounced "press already reported" */
    int gesture_count;   /* center presses in the current gesture */
    long gesture_tick;   /* its last press */
    long gesture_gap;    /* ticks between its last two presses */
    int gesture_button;  /* multimedia key currently being pulsed */
    int gesture_pulse;   /* polls remaining in that pulse */
};

static void mikey_decode_reset(struct mikey_decode *d)
{
    d->armed = false;
    d->vol_up = d->vol_dn = false;
    d->up_click = d->dn_click = 0;
    d->up_hold = d->dn_hold = 0;
    d->arm_window = MIKEY_ARM_WINDOW_POLLS;
    d->up_suppressed = d->dn_suppressed = false;
    d->center_window = MIKEY_CENTER_ARM_POLLS;
    d->center_down = false;
    d->gesture_count = 0;
    d->gesture_tick = 0;
    d->gesture_gap = 0;
    d->gesture_button = BUTTON_NONE;
    d->gesture_pulse = 0;
}

/* Apply the phantom-load failsafe to one volume button's edge bits:
 * a press edge (without a same-poll release) inside the arm window
 * marks the button suppressed; suppressed press edges are stripped
 * until a release edge lifts the suppression. */
static unsigned char mikey_vol_gate(struct mikey_decode *d, unsigned char evt,
                                    unsigned char dn, unsigned char up,
                                    bool *suppressed)
{
    if (evt & up)
        *suppressed = false;
    else if ((evt & dn) && d->arm_window > 0)
        *suppressed = true;

    if (*suppressed)
        evt &= ~dn;
    return evt;
}

/* Pulse the key of a gesture of this many clicks */
static void mikey_gesture_send(struct mikey_decode *d, int clicks)
{
    d->gesture_button = clicks == 1 ? BUTTON_MULTIMEDIA_PLAYPAUSE :
                        clicks == 2 ? BUTTON_MULTIMEDIA_NEXT :
                                      BUTTON_MULTIMEDIA_PREV;
    d->gesture_pulse = MIKEY_GESTURE_PULSE_POLLS;
}

/* Decode one poll's register pair into a button at the tick now; late: this
 * poll came MIKEY_EVT_LATE_TICKS or more after the one before. Volume is NOT
 * gated on the reg4 identified-remote bit: that bit proved to be
 * unit-dependent (reliably latched on one 6G, never seen on two other
 * 120GB units where gating on it broke volume entirely), so it is
 * only surfaced in the hardware debug screen for now. */
static int mikey_decode_poll(struct mikey_decode *d, unsigned char btn,
                             unsigned char evt, bool late, long now)
{
    if (late)
    {
        d->vol_up = d->vol_dn = false;
        d->up_click = d->dn_click = 0;
    }

    evt = mikey_vol_gate(d, evt, MIKEY_EVT_VOLUP_DN, MIKEY_EVT_VOLUP_UP,
                         &d->up_suppressed);
    evt = mikey_vol_gate(d, evt, MIKEY_EVT_VOLDN_DN, MIKEY_EVT_VOLDN_UP,
                         &d->dn_suppressed);
    if (d->arm_window > 0)
        d->arm_window--;

    mikey_decode_vol(evt, MIKEY_EVT_VOLUP_DN, MIKEY_EVT_VOLUP_UP,
                     &d->vol_up, &d->up_click, &d->up_hold);
    mikey_decode_vol(evt, MIKEY_EVT_VOLDN_DN, MIKEY_EVT_VOLDN_UP,
                     &d->vol_dn, &d->dn_click, &d->dn_hold);

    /* reg4 can read pressed while the mode settles; don't report the
     * center button until it has been seen released once, and not at all
     * within the plug-in window (MIKEY_CENTER_ARM_POLLS) */
    bool raw = (btn & MIKEY_BTN_CENTER) != 0;
    if (d->center_window > 0)
    {
        d->center_window--;
        d->armed = false;
    }
    else if (!raw)
        d->armed = true;

    /* the window closed: also before a press that this poll finds */
    long gap = now - d->gesture_tick;
    if (d->gesture_count > 0 && gap >= MIKEY_GESTURE_WINDOW_TICKS)
    {
        mikey_gesture_send(d, d->gesture_count);
        d->gesture_count = 0;
    }

    /* Count each rise; the release can be late after inactivity. */
    bool down = raw && d->armed;
    if (down && !d->center_down)
    {
        if (d->gesture_count < 3)
            d->gesture_count++;
        else
        {
            /* send the first gesture now, this press is the next one's */
            bool triple = gap > d->gesture_gap;
            mikey_gesture_send(d, triple ? 3 : 2);
            d->gesture_count = triple ? 1 : 2;
        }
        d->gesture_gap = gap;
        d->gesture_tick = now;
    }
    d->center_down = down;

    int gesture = BUTTON_NONE;
    if (d->gesture_pulse > 0)
    {
        gesture = d->gesture_button;
        if (--d->gesture_pulse == 0)
            d->gesture_button = BUTTON_NONE;
    }

    /* All buttons report as multimedia keys: handled globally by
     * default_event_handler on every screen, so volume and play/pause
     * work in menus, WPS and plugins alike, matching the OF. They are
     * distinct codes, not a mask of simultaneous keys, so a completed
     * center gesture goes before a held volume button. */
    if (gesture != BUTTON_NONE)
        return gesture;
    if (d->vol_up)
        return BUTTON_MULTIMEDIA_VOLUME_UP;
    if (d->vol_dn)
        return BUTTON_MULTIMEDIA_VOLUME_DOWN;
    return BUTTON_NONE;
}

/* The chip only ACKs the bus while something occupies the jack, so
 * presence can't be probed at boot; it is probed here whenever the
 * jack is occupied. A few insertion transients may NAK before the
 * first ACK; a model without the chip (2007) NAKs forever, so after
 * the retry budget the poll backs way off to stay out of the way. */
#define MIKEY_PROBE_TRIES   25          /* ~2.5s of HZ/10 retries */

static void mikey_thread(void)
{
    bool powered = false;
    int naks = 0;
    long last_poll = current_tick;
    unsigned char btn = 0;
    struct mikey_decode decode;

    mikey_decode_reset(&decode);

    while (1)
    {
        if (!headphones_inserted() || mic_active)
        {
            if (powered && !mic_active)
                mikey_reset();
            powered = false;
            naks = 0;
            mikey_decode_reset(&decode);
            mikey_btn = BUTTON_NONE;
            sleep(HZ/2);   /* nothing to poll, check back at leisure */
            continue;
        }

        /* Re-arm when the mode readback disagrees (first pass, chip reset
         * on jack removal, or the recording path rewrote it). Arming can
         * flicker reg4 and emits a spurious accessory-ID event, so drop
         * the state and settle for one poll. */
        unsigned char mode;
        if (i2c_read(0, MIKEY_ADDR, MIKEY_REG_MODE, 1, &mode) != 0)
        {
            /* no ACK: chip resetting around insertion, or not present */
            mikey_decode_reset(&decode);
            mikey_btn = BUTTON_NONE;
            if (naks < MIKEY_PROBE_TRIES)
            {
                naks++;
                sleep(HZ/10);
            }
            else
                sleep(HZ*2);
            continue;
        }
        naks = 0;
        powered = true;
        mikey_detected = true;   /* latched for the hw debug screen */

        if (mode != MIKEY_MODE_REMOTE)
        {
            mikey_write(MIKEY_REG_MODE, MIKEY_MODE_REMOTE);
            mikey_decode_reset(&decode);
            mikey_btn = BUTTON_NONE;
            sleep(HZ/50);
            continue;
        }

        /* a stale last_poll after a reset only drops holds already gone */
        long now = current_tick;
        bool late = now - last_poll >= MIKEY_EVT_LATE_TICKS;
        last_poll = now;

        unsigned char evt = mikey_read(MIKEY_REG_EVT);
        /* a level, so a failed read keeps the last one: taken as released,
         * it could split one press into two clicks */
        unsigned char level;
        if (i2c_read(0, MIKEY_ADDR, MIKEY_REG_BTN, 1, &level) == 0)
            btn = level;
        mikey_btn = mikey_decode_poll(&decode, btn, evt, late, now);

        /* volume edge events stay readable for ~100ms; 20ms leaves a
         * comfortable margin against scheduling jitter */
        sleep(MIKEY_POLL_TICKS - 1);
    }
}

int mikey_button_read(void)
{
    return mikey_btn;
}

void mikey_init(void)
{
    /* Presence can't be probed here: the chip only ACKs while the
     * jack is occupied (booting without headphones must not disable
     * the remote). The thread probes on insertion instead and backs
     * off on models without the chip (2007). */
    mikey_reset();
    /* Realtime, as each poll is short and mostly asleep: below playback the
     * polls came up to 190ms late while music played, missing releases. */
    create_thread(mikey_thread, mikey_stack, sizeof(mikey_stack), 0,
                  "mikey" IF_PRIO(, PRIORITY_REALTIME) IF_COP(, CPU));
}
