/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Alan Korr
 *
 * All files in this archive are subject to the GNU General Public License.
 * See the file COPYING in the source tree root for full license agreement.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

#ifndef __IAP_H__
#define __IAP_H__

#include <stdbool.h>

/* This is just the payload size, without sync, length and checksum */
#define RX_BUFLEN (64*1024)
/* This is the entire frame length, sync, length, payload and checksum */
#define TX_BUFLEN 128

#ifdef HAVE_IAP_MULTIPORT
#define IF_IAP_MP(x...) x
#define IF_IAP_MP_NONVOID(x...) x
#else
#define IF_IAP_MP(x...)
#define IF_IAP_MP_NONVOID(x...) void
#endif

extern bool iap_getc(IF_IAP_MP(int port,) unsigned char x);
extern void iap_setup(int ratenum);
extern void iap_bitrate_set(int ratenum);
extern void iap_periodic(void);
extern void iap_handlepkt(void);
extern void iap_send_pkt(const unsigned char * data, int len);
/* Volume to the protocol's 0..255 scales: absolute over the codec's
 * whole range, and UI normalised to the volume limit */
unsigned char iap_volume_to_byte(int volume);
unsigned char iap_volume_to_ui_byte(int volume);
const unsigned char *iap_get_serbuf(void);
#ifdef HAVE_LINE_REC
extern bool iap_record(bool onoff);
#endif
void iap_reset_state(IF_IAP_MP_NONVOID(int port) ); /* 0 is dock, 1 is headphone */
void iap_load_playlist_ui(void);
void iap_prepare_shutdown(bool save_playlist);
bool dbg_iap(void);

/* Apple iPod Hi-Fi (Speakers menu & Dock UI) */
enum {
    HIFI_TONE_NORMAL = 0,
    HIFI_TONE_TREBLE_BOOST,
    HIFI_TONE_BASS_BOOST,
};
enum {
    HIFI_BACKLIGHT_KEYPRESS = 0,
    HIFI_BACKLIGHT_ALWAYS_ON,
    HIFI_BACKLIGHT_ALWAYS_OFF,
};
enum {
    HIFI_WPS_OFF = 0,
    HIFI_WPS_LARGE_ART,
    HIFI_WPS_DOCK_UI,
};

#ifdef IPOD_ACCESSORY_PROTOCOL
bool iap_hifi_connected(void);
int iap_hifi_aa_slot(void);
int iap_hifi_tone_count(void);
const char *iap_hifi_tone_name(int index);
int iap_hifi_get_tone(void);
void iap_hifi_set_tone(int index);
void iap_hifi_sync_backlight(void);
void iap_hifi_backlight_setting(int val);
#else
#ifdef SIMULATOR
#include <stdlib.h>
static inline bool iap_hifi_connected(void)
{
    const char *env = getenv("ROCKWHEEL_SIM_HIFI");
    return env && *env && *env != '0';
}
#else
static inline bool iap_hifi_connected(void) { return false; }
#endif
static inline int iap_hifi_aa_slot(void) { return -1; }
static inline int iap_hifi_tone_count(void) { return 3; }
static inline const char *iap_hifi_tone_name(int index) { (void)index; return ""; }
static inline int iap_hifi_get_tone(void) { return 0; }
static inline void iap_hifi_set_tone(int index) { (void)index; }
static inline void iap_hifi_sync_backlight(void) {}
static inline void iap_hifi_backlight_setting(int val) { (void)val; }
#endif
#endif
