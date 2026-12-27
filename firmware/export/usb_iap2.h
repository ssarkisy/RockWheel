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
#ifndef USB_IAP2_H
#define USB_IAP2_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Settings > Connections > Car (global_settings.car_mode): what a car, dock
 * or speaker finds on the USB port. Configuration 1, Finder's disk, is the
 * same in every value; iAP's configuration 2 is offered in all, charge-only
 * too, as Finder checks the configurations. Without iPhone Mode every iAP2
 * hook below is false or does nothing. With it and its memory (iap2_apply()),
 * configuration 2 is "iPod USB Interface", vendor request 0x53 gets four zero
 * bytes as from an iPhone, the HID probe and the reports after it are iAP2's
 * (usbstack/iap2/), and a host that sent either never gets the disk: a
 * computer sends neither. */

#ifdef USB_ENABLE_IAP
#define HAVE_USB_IAP2
#endif
/* the setting's row: with USB iAP, and in the iPods' simulator, to be
 * seen */
#if defined(HAVE_USB_IAP2) || (defined(SIMULATOR) && defined(IPOD_ARCH))
#define HAVE_CAR_SETTING
#endif
/* its values, as config.cfg's "car" has them */
enum {
    CAR_MODE_IAP,
    CAR_MODE_IAP2,
    CAR_MODE_IPHONE_ONLY,
    CAR_MODE_USB_DRIVE,
    CAR_MODES
};

#ifdef HAVE_USB_IAP2
/* The largest JPEG of a song's own that an iPhone Mode car is sent as it is
 * (artwork.c), a piece at a time: covers of 480, 600 and 1000 pixels a side
 * pass; for a larger one the car gets one made from ArtworkDB. */
#define IAP2_COVER_FILE_MAX (512 * 1024)

struct usb_ctrlrequest;
struct usb_string_descriptor;

/* The setting at boot, as a .cfg is loaded (settings_apply()) and on its
 * row, the library's table made at once then; UI thread. Configuration 2's
 * offer follows at the next connection, but a change on the row with a host
 * that has the iPod and not its disk (a car or dock on configuration 2, a
 * computer on charge-only's) makes the iPod leave the bus and come back
 * (usb_car_changed()). */
void car_mode_apply(int mode);
void car_mode_setting(int mode);
/* configuration 2, iAP's, offered (usb.c): in every Car value, but on the
 * plain drive, which has the disk's alone */
bool usb_iap_offered(void);
/* Car is USB Drive: a connection's host is shown the plain drive if it
 * chooses configuration 2 or none in time (usb.c, usb_fallback.h) */
bool usb_car_usb_drive(void);
/* iAP answers a host that chooses configuration 2: not on a connection
 * that began in USB Drive (usb_iap.c's init_connection()) */
bool usb_iap_answers(void);

/* The setting at boot and as a .cfg is loaded (settings_apply()): on, the
 * block of a fixed size taken, the audio buffer giving way, and the
 * library's table at Updating Library; off, both given back, at once or,
 * during a car's session, once it has ended (iap2_session_ended()). UI
 * thread. */
void iap2_apply(bool on);
/* SYS_IAP2_FREE, on the UI thread: a car's session over, the memory given
 * back if iPhone Mode was switched off during it */
void iap2_session_ended(void);
/* the setting's change in Settings: the table had too, at once, from its
 * copy, or made on a screen of its own (the car's) and the copy written,
 * music playing on */
void iap2_setting(bool on);
/* the setting on and its memory had */
bool usb_iap2_enabled(void);
/* The library's table of songs and playlists, read from its copy or made and
 * the copy written, at Updating Library with music stopped, while go_on
 * says; UI thread. Due with the setting on, or at the boot (at_boot) with a
 * copy there, then in memory taken for the step alone; with the setting off,
 * memory a car's session kept is given back. Drawn under Updating Library
 * (shown), the boot's logo or a screen of its own: true for the last. */
bool iap2_library_due(bool at_boot);
bool iap2_library_update(bool (*go_on)(void), bool at_boot, bool shown);

/* the USB stack's (usb_core.c), on the USB thread */
bool usb_iap2_host_is_car(void);
void usb_iap2_host_new(void);
/* advertise bcdUSB 2.10 and the USB 2.0 Extension BOS descriptor */
bool usb_iap2_bos_offered(void);
/* present as iPhone (0x12a8, "iPhone") with Audio+HID alone on Config 1:
 * either chosen manually (CAR_MODE_IPHONE_ONLY) or entered automatically
 * after a car sent 0x53 without selecting Config 2 */
bool usb_iap2_iphone_id(void);
void usb_iap2_iap_configured(void);
int usb_iap2_fallback_wait(void);
bool usb_iap2_fallback_due(void);
void usb_iap2_take_iphone_fallback(void);
void usb_iap2_cable_out(void);
/* the vendor request 0x53, answered: false to STALL it, as an iPod does */
bool usb_iap2_vendor_request(struct usb_ctrlrequest *req, uint8_t *reqdata);
/* configuration 2's name, or NULL */
const struct usb_string_descriptor *usb_iap2_config_string(void);
#define USB_STRING_INDEX_IAP2_CONFIG USB_STRING_INDEX_MAX

/* The covers' reader's (album_header.c): an iPhone Mode car's cover to
 * read, and a step of its read, which may wait for the disk (artwork.c);
 * and whether one is on its way, its ring full for now, for which the
 * reader's thread is kept rather than ended and made again for each
 * piece */
bool iap2_cover_to_read(void);
void iap2_cover_read(void);
bool iap2_cover_waits(void);

/* The iAP driver's (usb_iap.c), on its worker, "iap usb", without
 * libiap's lock: a session's start and end, as the worker opens and closes
 * libiap's */
void usb_iap2_connect(void);
void usb_iap2_disconnect(void);
/* an output report from SET_REPORT, its ID first: true when it was iAP2's,
 * the probe or a report after it, which libiap never sees */
bool usb_iap2_report(const uint8_t *report, size_t len);
/* the HID IN endpoint finished: true when the report was iAP2's */
bool usb_iap2_sent(void);
/* every tenth of a second, and when asked for sooner: true once the probe
 * has been answered, the session iAP2's and libiap quiet. It runs the jobs
 * a car's commands leave too (iap2_run_jobs()), on the worker as iAP1's */
bool usb_iap2_tick(void);
/* the probe has been answered in this session: from any thread */
bool usb_iap2_engaged(void);
/* the iAP sink's rate, as playback sets it (iap/audio.c sink_set_freq()),
 * from the thread that sets it, the audio thread's or the worker's as it
 * switches to the sink: the rate an iAP2 car is told the stream runs at */
void usb_iap2_sink_rate(unsigned long rate);
/* The work a car's commands leave that waits for playback and the disk
 * (playing the songs it chose, shuffle, repeat), on the worker */
void iap2_run_jobs(void);
#else
static inline bool usb_iap2_enabled(void) { return false; }
static inline bool usb_iap2_bos_offered(void) { return false; }
static inline bool usb_iap2_iphone_id(void) { return false; }
static inline void usb_iap2_iap_configured(void) { }
static inline void usb_iap2_cable_out(void) { }
static inline bool usb_car_usb_drive(void) { return false; }
static inline bool usb_iap_answers(void) { return true; }
static inline void car_mode_apply(int mode) { (void)mode; }
static inline void car_mode_setting(int mode) { (void)mode; }
static inline void iap2_apply(bool on) { (void)on; }
static inline void iap2_setting(bool on) { (void)on; }
static inline bool iap2_library_due(bool at_boot)
{ (void)at_boot; return false; }
static inline bool iap2_library_update(bool (*go_on)(void), bool at_boot,
                                       bool shown)
{ (void)go_on; (void)at_boot; (void)shown; return false; }
#endif

#endif /* USB_IAP2_H */
