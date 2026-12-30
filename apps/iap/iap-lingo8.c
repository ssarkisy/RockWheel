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

/* Lingo 0x08: Accessory Equalizer Lingo (Apple iPod Hi-Fi Tone Control) */

#include <string.h>
#include "string-extra.h"
#include "config.h"
#include "iap-core.h"
#include "iap-lingo.h"
#include "acclog.h"
#include "backlight.h"
#include "lang.h"
#include "playback.h"
#include "settings.h"
#include "sound.h"

#define HIFI_MAX_EQ      8
#define HIFI_EQ_NAME_LEN 32
/* Fallback codec/DSP tone boost in dB when Lingo 0x08 is not negotiated */
#define HIFI_BOOST_DB    6

static volatile bool hifi_by_info;
static volatile bool hifi_by_lingo8;
static volatile bool hifi_not_apple;
static bool hifi_was_connected;
static bool hifi_local_tone_applied;
static int hifi_aa_slot = -1;

static unsigned char hifi_eq_count;
static unsigned char hifi_eq_current;
static char hifi_eq_names[HIFI_MAX_EQ][HIFI_EQ_NAME_LEN];

static bool str_contains_ci(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    if (!nlen)
        return true;
    for (; *haystack; haystack++)
    {
        if (!strncasecmp(haystack, needle, nlen))
            return true;
    }
    return false;
}

bool iap_hifi_connected(void)
{
    return hifi_by_info || (hifi_by_lingo8 && !hifi_not_apple);
}

int iap_hifi_aa_slot(void)
{
    return hifi_aa_slot;
}

/* Called from iap_reset_device(), which may run in IRQ context: no blocking */
void iap_hifi_reset(void)
{
    hifi_by_info = false;
    hifi_by_lingo8 = false;
    hifi_not_apple = false;
    hifi_eq_count = 0;
    hifi_eq_current = 0;
}

/* Inspects RetAccessoryInfo (0x00, 0x28) strings */
void iap_hifi_accessory_info(unsigned char type, const char *text)
{
    if (!text || !*text)
        return;
    switch (type)
    {
        case 0x01: /* Name */
            if (str_contains_ci(text, "iPod Hi-Fi")
                || str_contains_ci(text, "iPod HiFi"))
            {
                hifi_by_info = true;
                acclog_note("iPod Hi-Fi identified by name: %s", text);
            }
            break;
        case 0x06: /* Manufacturer */
            if (!str_contains_ci(text, "Apple"))
                hifi_not_apple = true;
            break;
        case 0x07: /* Model number */
            if (!strncasecmp(text, "A1121", 5)
                || !strncasecmp(text, "M9867", 5))
            {
                hifi_by_info = true;
                acclog_note("iPod Hi-Fi identified by model: %s", text);
            }
            break;
    }
}

/* Called on the iAP thread once an accessory with Lingo 0x08 authenticates */
void iap_hifi_auth_done(void)
{
    if (!DEVICE_LINGO_SUPPORTED(0x08))
        return;
    memset(hifi_eq_names, 0, sizeof(hifi_eq_names));
    hifi_eq_count = 0;
    hifi_eq_current = 0;
    hifi_by_lingo8 = true;
    acclog_note("hifi eq: querying setting count");
    /* GetEQSettingCount (0x08, 0x04) */
    IAP_TX_INIT(0x08, 0x04);
    iap_send_tx();
}

static void apply_local_tone(int choice)
{
    int bass = global_settings.bass;
    int treble = global_settings.treble;
    if (choice == HIFI_TONE_TREBLE_BOOST)
        treble = MIN(sound_max(SOUND_TREBLE), treble + HIFI_BOOST_DB);
    else if (choice == HIFI_TONE_BASS_BOOST)
        bass = MIN(sound_max(SOUND_BASS), bass + HIFI_BOOST_DB);
    sound_set(SOUND_BASS, bass);
    sound_set(SOUND_TREBLE, treble);
    hifi_local_tone_applied = (choice != HIFI_TONE_NORMAL);
}

void iap_hifi_sync_backlight(void)
{
#ifdef HAVE_BACKLIGHT
    if (!iap_hifi_connected())
    {
        backlight_set_dock_override(BACKLIGHT_DOCK_NONE);
        return;
    }
    switch (global_settings.hifi_backlight)
    {
        case HIFI_BACKLIGHT_ALWAYS_ON:
            backlight_set_dock_override(BACKLIGHT_DOCK_ALWAYS_ON);
            break;
        case HIFI_BACKLIGHT_ALWAYS_OFF:
            backlight_set_dock_override(BACKLIGHT_DOCK_ALWAYS_OFF);
            break;
        default:
            backlight_set_dock_override(BACKLIGHT_DOCK_KEYPRESS);
            break;
    }
#endif
}

void iap_hifi_backlight_setting(int val)
{
    (void)val;
    iap_hifi_sync_backlight();
}

/* Runs on the iAP thread in iap_periodic() to apply attach/detach transitions */
void iap_hifi_periodic(void)
{
    const bool connected = iap_hifi_connected();
    if (connected == hifi_was_connected)
        return;
    hifi_was_connected = connected;

    if (connected)
    {
        acclog_note("iPod Hi-Fi session active");
        iap_hifi_sync_backlight();
#ifdef HAVE_ALBUMART
        if (hifi_aa_slot < 0)
        {
#if (LCD_WIDTH == 220) && (LCD_HEIGHT == 176)
            struct dim dim = { 140, 140 };
#else
            struct dim dim = { 200, 200 };
#endif
            hifi_aa_slot = playback_claim_aa_slot(&dim, false);
        }
#endif
        if (!DEVICE_LINGO_SUPPORTED(0x08)
            && global_settings.hifi_tone != HIFI_TONE_NORMAL)
            apply_local_tone(global_settings.hifi_tone);
    }
    else
    {
        acclog_note("iPod Hi-Fi session ended");
#ifdef HAVE_BACKLIGHT
        backlight_set_dock_override(BACKLIGHT_DOCK_NONE);
#endif
#ifdef HAVE_ALBUMART
        if (hifi_aa_slot >= 0)
        {
            playback_release_aa_slot(hifi_aa_slot, false);
            hifi_aa_slot = -1;
        }
#endif
        if (hifi_local_tone_applied)
        {
            hifi_local_tone_applied = false;
            sound_set(SOUND_BASS, global_settings.bass);
            sound_set(SOUND_TREBLE, global_settings.treble);
        }
    }
}

int iap_hifi_tone_count(void)
{
    return (DEVICE_LINGO_SUPPORTED(0x08) && hifi_eq_count >= 2)
           ? hifi_eq_count : 3;
}

const char *iap_hifi_tone_name(int index)
{
    if (DEVICE_LINGO_SUPPORTED(0x08) && hifi_eq_count >= 2
        && (unsigned)index < hifi_eq_count && hifi_eq_names[index][0])
    {
        const char *name = hifi_eq_names[index];
        if (!strcasecmp(name, "Normal") || !strcasecmp(name, "Flat")
            || !strcasecmp(name, "Off"))
            return str(LANG_NORMAL);
        if (!strcasecmp(name, "Treble Boost"))
            return str(LANG_HIFI_TREBLE_BOOST);
        if (!strcasecmp(name, "Bass Boost"))
            return str(LANG_HIFI_BASS_BOOST);
        return name;
    }
    switch (index)
    {
        case HIFI_TONE_TREBLE_BOOST:
            return str(LANG_HIFI_TREBLE_BOOST);
        case HIFI_TONE_BASS_BOOST:
            return str(LANG_HIFI_BASS_BOOST);
        default:
            return str(LANG_NORMAL);
    }
}

int iap_hifi_get_tone(void)
{
    if (DEVICE_LINGO_SUPPORTED(0x08) && hifi_eq_count >= 2)
        return hifi_eq_current < hifi_eq_count ? hifi_eq_current : 0;
    return (unsigned)global_settings.hifi_tone < 3
           ? global_settings.hifi_tone : HIFI_TONE_NORMAL;
}

void iap_hifi_set_tone(int index)
{
    if (index < 0 || index >= iap_hifi_tone_count())
        return;
    if (DEVICE_LINGO_SUPPORTED(0x08) && hifi_eq_count >= 2)
    {
        unsigned char pkt[3] = { 0x08, 0x03, (unsigned char)index };
        hifi_eq_current = (unsigned char)index;
        acclog_note("hifi eq set: %d", index);
        iap_send_pkt(pkt, sizeof(pkt));
        return;
    }
    global_settings.hifi_tone = index;
    if (iap_hifi_connected())
        apply_local_tone(index);
}

void iap_handlepkt_mode8(const unsigned int len, const unsigned char *buf)
{
    if (len < 2 || !DEVICE_LINGO_SUPPORTED(0x08) || !DEVICE_AUTHENTICATED)
        return;

    const unsigned char cmd = buf[1];
    switch (cmd)
    {
        /* AccessoryAck (0x00) */
        case 0x00:
            if (len >= 4)
                acclog_note("hifi eq ack: cmd 0x%02x status 0x%02x",
                            buf[3], buf[2]);
            break;

        /* RetCurrentEQIndex (0x02) */
        case 0x02:
            if (len < 3)
                break;
            hifi_eq_current = buf[2];
            acclog_note("hifi eq current: %u", hifi_eq_current);
            if (hifi_eq_count > 0)
            {
                /* GetEQIndexName(0) */
                IAP_TX_INIT(0x08, 0x06);
                IAP_TX_PUT(0x00);
                iap_send_tx();
            }
            break;

        /* RetEQSettingCount (0x05) */
        case 0x05:
            if (len < 3)
                break;
            hifi_eq_count = MIN(buf[2], (unsigned char)HIFI_MAX_EQ);
            acclog_note("hifi eq count: %u", buf[2]);
            /* GetCurrentEQIndex (0x08, 0x01) */
            IAP_TX_INIT(0x08, 0x01);
            iap_send_tx();
            break;

        /* RetEQIndexName (0x07) */
        case 0x07:
        {
            if (len < 4)
                break;
            const unsigned char idx = buf[2];
            if (idx < hifi_eq_count)
            {
                size_t copy = MIN((size_t)(len - 3), HIFI_EQ_NAME_LEN - 1);
                memcpy(hifi_eq_names[idx], &buf[3], copy);
                hifi_eq_names[idx][copy] = '\0';
                acclog_note("hifi eq[%u]: %s", idx, hifi_eq_names[idx]);
            }
            if (idx + 1 < hifi_eq_count)
            {
                IAP_TX_INIT(0x08, 0x06);
                IAP_TX_PUT(idx + 1);
                iap_send_tx();
            }
            break;
        }

        default:
            acclog_note("hifi eq: unhandled cmd 0x%02x (len %u)", cmd, len);
            break;
    }
}
