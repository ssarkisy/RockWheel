/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2007 by Björn Stenberg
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
#ifndef _USB_DRV_H
#define _USB_DRV_H
#include "usb_ch9.h"
#include "kernel.h"

/** USB initialisation flow:
 * usb_init()
 *    -> usb_init_device()
 *       -> [soc specific one-time init]
 *       -> usb_drv_startup()
 * .....
 * [USB is plugged]
 * usb_enable(true)
 *    -> soc specific controller/clock init
 *    -> usb_core_init()
 *       -> usb_drv_init()
 *          -> usb_drv_int_enable(true)  [only if controller needs soc specific code for interrupt]
 *       -> for each usb driver, driver.init()
 * #ifdef USB_DETECT_BY_REQUEST
 *   [rockbox waits until first control request before proceeding]
 * #endif
 * [rockbox decides which usb drivers to enable, based on user preference and buttons]
 * -> if not exclusive mode, usb_attach()
 * -> if exclusive mode, usb_attach() call be called at any point starting from now
 *    (but after threads have acked usb mode and disk have been unmounted)
 * for each enabled driver
 *    -> driver.request_endpoints()
 *    -> driver.set_first_interface()
 * [usb controller/core start answering requests]
 * .....
 * [USB is unplugged]
 * usb_enable(false)
 *    -> usb_core_exit()
 *       -> for each enabled usb driver, driver.disconnect()
 *       -> usb_drv_exit()
 *          -> usb_drv_int_enable(false)  [ditto]
 *    -> soc specific controller/clock deinit */

/* endpoint allocation:
 * there are two ways to implement endpoint allocation.
 * 1. define usb_drv_ep_specs and usb_drv_ep_specs_flags in the driver.
 *    this is the simplest option when the types accepted by each endpoint are mutually independent.
 *    these variables are set only once during driver initialization and should not be modified afterward.
 * 2. define usb_drv_ep_alloc_ctx and implement usb_drv_ep_reset_alloc_ctx and usb_drv_ep_allocate in the driver.
 *    if the available endpoint types change based on allocation status,
 *    these functions can be overridden to allow the driver to track the endpoint state.
 * */

#ifndef usb_drv_ep_alloc_ctx
/* option 1 */
#define USB_ENDPOINT_TYPE_ANY  (-1)
#define USB_ENDPOINT_TYPE_NONE (-2)
struct usb_drv_ep_spec {
    int8_t type[2]; /* USB_ENDPOINT_TYPE_{ANY,NONE} USB_ENDPOINT_XFER_* */
};
extern struct usb_drv_ep_spec usb_drv_ep_specs[USB_NUM_ENDPOINTS];

#define USB_ENDPOINT_SPEC_FORCE_IO_TYPE_MATCH (1 << 0)
#define USB_ENDPOINT_SPEC_IO_EXCLUSIVE        (1 << 1)
extern uint8_t usb_drv_ep_specs_flags;

struct usb_drv_ep_alloc_ctx {
    int8_t type[USB_NUM_ENDPOINTS][2];
    int max_packet_size[USB_NUM_ENDPOINTS][2];
};
#else
/* option 2 */
void usb_drv_ep_reset_alloc_ctx(struct usb_drv_ep_alloc_ctx* ctx);
bool usb_drv_ep_allocate(struct usb_drv_ep_alloc_ctx* ctx, int ep, int type, int max_packet_size);
#endif

void usb_drv_ep_init(const struct usb_drv_ep_alloc_ctx* ctx, int ep);
void usb_drv_ep_deinit(const struct usb_drv_ep_alloc_ctx* ctx, int ep);

/* one-time initialisation of the USB driver */
void usb_drv_startup(void);
void usb_drv_int_enable(bool enable); /* Target implemented */
/* enable and initialise the USB controller */
void usb_drv_init(void);
/* stop and disable and the USB controller */
void usb_drv_exit(void);
void usb_drv_int(void); /* Call from target INT handler */
void usb_drv_stall(int endpoint, bool stall,bool in);
bool usb_drv_stalled(int endpoint,bool in);
int usb_drv_send(int endpoint, void* ptr, int length);
int usb_drv_send_nonblocking(int endpoint, void* ptr, int length);
#ifdef CPU_PP502x
/* an IN transfer the host has not collected is still the controller's */
bool usb_drv_send_queued(int endpoint);
#endif
int usb_drv_recv_blocking(int endpoint, void* ptr, int length);
int usb_drv_recv_nonblocking(int endpoint, void* ptr, int length);
/* the status of a disk's transfer that an error ended, not the host
   (USB_ERROR_ENDS_TRANSFER) */
#define USB_TRANSFER_ERROR 0x08
/* SET_ADDRESS is owned by the driver, including its status stage. */
static inline bool usb_drv_is_set_address(const struct usb_ctrlrequest *req)
{
    return req->bRequestType == (USB_TYPE_STANDARD | USB_RECIP_DEVICE) &&
           req->bRequest == USB_REQ_SET_ADDRESS;
}
void usb_drv_reset_endpoint(int endpoint, bool send);
bool usb_drv_powered(void);
int usb_drv_port_speed(void);
void usb_drv_cancel_all_transfers(void);
void usb_drv_set_test_mode(int mode);
bool usb_drv_connected(void);

#if CONFIG_USBOTG == USBOTG_ARC
/* A connection as the controller saw it, from usb_drv_init() to
   usb_drv_exit() */
struct usb_drv_connection
{
    unsigned int resets;        /* bus resets; the cable's end can look like
                                   one */
    unsigned int setups;        /* control requests come in */
    unsigned int addresses;     /* SET_ADDRESS done, its status taken */
    unsigned int suspends;      /* times the bus went silent */
    unsigned long portsc;       /* PORTSC1 at its end, the PHY still on */
};

/* The driver's first wait given up since boot, and the controller's state then,
   before RUN went off */
struct usb_drv_stuck
{
    const char *wait;       /* what for; NULL: none given up */
    long tick;
    bool registers;         /* whether those below were read: only if the
                               controller was given up with the wait */
    long idle;              /* ticks since the last transfer's end */
    unsigned long status;   /* USBSTS; 0x10: its bus master met an error */
    unsigned long portsc, prime, flush, ready, complete;
    int pipe;               /* twice the endpoint, 1 more for IN: the first
                               with a transfer but control, else the disk's
                               OUT; its dTD's place in the transfer, and
                               the dQH's copy of its token and buffer */
    int td;
    unsigned long token, buffer;
};

/* What went wrong on the bus since boot (usb-drv-arc.c), which nothing else
   tells: a computer that gets no answer just resets the device and goes on */
struct usb_drv_counters
{
    unsigned int resets;        /* bus resets after a transfer other than
                                   control was done (bulk for the disk),
                                   counted once such a transfer follows:
                                   of a connection in use, not those it
                                   begins with nor the unplugging */
    unsigned int error_ints;    /* the controller's error interrupts */
    unsigned int halted;        /* such transfers that ended halted, */
    unsigned int buffer_errors; /* with data not taken or given in time, */
    unsigned int xact_errors;   /* or with no good answer from the host */
    unsigned int prime_failed;  /* transfers the controller didn't take */
    unsigned int waits_given_up; /* waits for the controller or its PHY
                                    given up at their bound */
    unsigned int unaddressed;   /* connections a computer reset or asked
                                   something but gave no address */
    unsigned int silences;      /* the bus silent amid a disk's command
                                   (usb_drv_note_silence()), and at the last
                                   one PORTSC1, ENDPTPRIME, ENDPTSTATUS */
    unsigned long silent_portsc, silent_prime, silent_status;
    struct usb_drv_stuck stuck;
    struct usb_drv_connection last; /* the last one that ended */
};
const struct usb_drv_counters *usb_drv_get_counters(void);
/* A wait for the controller or its PHY given up at its bound, in any
   context: counted, named if the first, and marked in a restart's record */
void usb_drv_wait_given_up(const char *wait);
/* A transfer to the host was still primed as the last connection's endpoints
   or controller stopped: its packets may have been stuck */
bool usb_drv_stopped_sending(void);
#ifdef USB_SILENT_RECONNECT
/* True if the bus has been silent for at least ticks: the computer sleeps or
   has shut the port. Needs the controller's clocks on. */
bool usb_drv_silent_for(long ticks);
/* counts such a silence amid a disk command, before the bus is left */
void usb_drv_note_silence(void);
/* True if the controller was given up in this connection, not just a wait for
   the PHY: it is off the bus until the next usb_drv_init() */
bool usb_drv_gave_up(void);
#endif
#elif CONFIG_USBOTG == USBOTG_DESIGNWARE
/* The driver's waits for its core, each with a limit */
enum usb_dw_wait
{
    USB_DW_WAIT_RESET,          /* the core's reset */
    USB_DW_WAIT_AHB,            /* its DMA idle */
    USB_DW_WAIT_FIFO,           /* a FIFO's flush */
    USB_DW_WAIT_DISABLE,        /* an endpoint's */
    USB_DW_WAIT_OUT_NAK,        /* the NAK of every OUT endpoint in effect */
    USB_DW_WAIT_IN_NAK,         /* an IN endpoint's */
    USB_DW_WAITS
};
/* What went wrong on the bus since boot (usb-designware.c), as the ARC's */
struct usb_drv_counters
{
    unsigned int resets;        /* bus resets of a connection in use, as
                                   the ARC's counts them */
    unsigned int ahb_errors;    /* the endpoints' DMA's AHB errors */
    unsigned int timeouts;      /* control transfers to the host that it
                                   didn't take in time */
    unsigned int waits_over[USB_DW_WAITS]; /* waits at their limit, gone on
                                              from without what they were for */
    unsigned int hw_refused;    /* connections kept off the bus, the core not
                                   the one its driver is set up for */
#ifdef USB_DW_SUSPEND
    unsigned int suspends;      /* told by usb_drv_suspended_for() */
#endif
#ifdef USB_DW_FIFOS_FROM_HW
#define USB_DW_FIFOS 9
    uint16_t fifos[USB_DW_FIFOS]; /* the FIFOs' words: receive, EP0, the IN
                                     endpoints'; 0 unless sized so */
#endif
};
const struct usb_drv_counters *usb_drv_get_counters(void);
/* True if the endpoint is still receiving. After usb_drv_reset_endpoint() that
   means it didn't stop, and the controller may yet write to its buffer. */
bool usb_drv_receiving(int endpoint);
#ifdef USB_DW_SUSPEND
/* true, once for each suspend, if the bus has been suspended for ticks */
bool usb_drv_suspended_for(long ticks);
#endif
#endif
#ifdef USB_LOOKS_FOR_ADAPTER
/* The data lines' state: 0 both low, 3 both high, which no computer has. Needs
   USB's clocks on and the PP502x's PHY awake, not the controller running. */
int usb_drv_lines(void);
#endif
#ifdef USB_HAS_ISOCHRONOUS
/* returns the last received frame number (the 11-bit number contained in the last SOF):
 * - full-speed: the host sends one SOF every 1ms (so 1000 SOF/s)
 * - high-speed: the hosts sends one SOF every 125us but each consecutive 8 SOF have the same frame
 *   number
 * thus in all mode, the frame number can be interpreted as the current millisecond *in USB time*. */
int usb_drv_get_frame_number(void);
#if CONFIG_USBOTG == USBOTG_DESIGNWARE
/* An isochronous endpoint moves packets on microframes of one parity; for one
 * the host doesn't seem to serve, the other is tried from now on, until the
 * endpoint's next setup. From a thread or the tick's interrupt. */
void usb_drv_iso_other_parity(int endpoint, bool send);
#else
static inline void usb_drv_iso_other_parity(int endpoint, bool send)
{
    (void)endpoint;
    (void)send;
}
#endif
#endif

/* batched request api is for workloads that perform very high-frequency,
 * performance-sensitive isochronous transactions continuously.
 * this api allows multiple transaction requests to be buffered in udc driver.
 * so that it can maximize the controller's performance. */

/* called when usb system requires more buffer */
typedef void(*usb_drv_batch_get_more)(const void** ptr, size_t* len);

/* prepare request queue */
int usb_drv_batch_init(int ep, usb_drv_batch_get_more get_more);
/* destroy request queue */
int usb_drv_batch_deinit(void);
/* start processing */
int usb_drv_batch_start(void);
/* stop processing */
int usb_drv_batch_stop(void);

/* USB_STRING_INITIALIZER(u"Example String") */
#define USB_STRING_INITIALIZER(S) { \
    sizeof(struct usb_string_descriptor) + sizeof(S) - sizeof(*S), \
    USB_DT_STRING, \
    S \
}

#endif /* _USB_DRV_H */
