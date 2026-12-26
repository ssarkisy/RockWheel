/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009-2014 by Michael Sparmann
 * Copyright © 2010 Amaury Pouly
 * Copyright (C) 2014 by Marcin Bukat
 * Copyright (C) 2016 by Cástor Muñoz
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
#include <inttypes.h>
#include <string.h>

#include "usb-designware.h"

#include "config.h"
#include "bounded_wait.h"
#include "cpu.h"
#include "system.h"
#include "kernel.h"
#include "panic.h"
#include "power.h"
#include "usb.h"
#include "usb_drv.h"
#include "usb_ch9.h"
#include "usb_core.h"

/* Define LOGF_ENABLE to enable logf output in this file */
/*#define LOGF_ENABLE*/
#include "logf.h"

/* The ARM940T uses a subset of the ARMv4 functions, not
 * supporting clean/invalidate cache entries using MVA.
 */
#if CONFIG_CPU == S5L8701
#define DISCARD_DCACHE_RANGE(b,s)   commit_discard_dcache()
#define COMMIT_DCACHE_RANGE(b,s)    commit_dcache()
#else
#define DISCARD_DCACHE_RANGE(b,s)   discard_dcache_range(b,s)
#define COMMIT_DCACHE_RANGE(b,s)    commit_dcache_range(b,s)
#endif

/* USB_DW_PHYSADDR(x) converts the address of buffer x to one usable with DMA.
 * For example, converting a virtual address to a physical address.
 *
 * USB_DW_UNCACHEDADDR(x) is used to get an uncached pointer to a buffer.
 * If the platform doesn't support this, define NO_UNCACHED_ADDR instead.
 *
 * Define POST_DMA_FLUSH if the driver should discard DMA RX buffers after a
 * transfer completes. Needed if the CPU can speculatively fetch cache lines
 * in any way, eg. due to speculative execution / prefetching.
 */
#if CONFIG_CPU == X1000
# define USB_DW_PHYSADDR(x)     PHYSADDR(x)
# define USB_DW_UNCACHEDADDR(x) ((typeof(x))UNCACHEDADDR(x))
# define POST_DMA_FLUSH
#elif CONFIG_CPU == AS3525v2
# define USB_DW_PHYSADDR(x)     AS3525_PHYSICAL_ADDR(x)
# define USB_DW_UNCACHEDADDR(x) AS3525_UNCACHED_ADDR(x)
#elif CONFIG_CPU == S5L8701
# define USB_DW_PHYSADDR(x)     x
# define NO_UNCACHED_ADDR       /* Not known how to form uncached addresses */
#elif CONFIG_CPU == S5L8702 || CONFIG_CPU == S5L8720
# define USB_DW_PHYSADDR(x)     S5L8702_PHYSICAL_ADDR(x)
# define USB_DW_UNCACHEDADDR(x) S5L8702_UNCACHED_ADDR(x)
#elif CONFIG_CPU == STM32H743
# define USB_DW_PHYSADDR(x)     x
# define NO_UNCACHED_ADDR       /* TODO: maybe implement this */
# define POST_DMA_FLUSH
#elif !defined(USB_DW_ARCH_SLAVE)
# error "Must define USB_DW_PHYSADDR / USB_DW_UNCACHEDADDR!"
#endif

#ifndef USB_DW_TOUTCAL
#define USB_DW_TOUTCAL 0
#endif

#ifdef USB_DW_FORCE_DEVICE_MODE
#define USB_DW_FORCED_MODE FDMOD
#else
#define USB_DW_FORCED_MODE 0
#endif

#ifndef USB_DW_DCFG_SPEED
#define USB_DW_DCFG_SPEED 0
#endif

/* The core's own waits, at most: Apple's limits (iPod classic 2.0.5), whose
 * firmware goes on without what it waited for */
#define USB_DW_WAIT_US       100
#define USB_DW_RESET_WAIT_US 1000
/* ours, for an isochronous OUT packet under way: up to 0.7 ms at full speed */
#define USB_DW_SOUND_WAIT_US 2000

/* Storage receives into static buffers here (USB_STATIC_ALLOC in
 * usb_storage.c), as EP0 does everywhere, or frees its own only once its
 * endpoint has stopped (usb_drv_receiving()). */
#if CONFIG_CPU == S5L8702 || CONFIG_CPU == S5L8701 || CONFIG_CPU == AS3525v2
#define USB_DW_STATIC_STORAGE
#endif

#if defined(USB_HALT_HOLDS_TRANSFER) || defined(USB_DW_SUSPEND)
#define USB_DW_HOLDS_TRANSFERS
#endif

#define GET_DTXFNUM(ep) ((DWC_DIEPCTL(ep)>>22) & 0xf)

#define USB_DW_NUM_DIRS 2
#define USB_DW_DIR_OFF(dir) (((dir) == USB_DW_EPDIR_IN) ? 0 : 16)

enum usb_dw_epdir
{
    USB_DW_EPDIR_IN = 0,
    USB_DW_EPDIR_OUT = 1,
};

/* Internal EP state/info */
struct usb_dw_ep
{
    struct semaphore complete;
    void* req_addr;
    uint32_t req_size;
    uint32_t* addr;
    uint32_t sizeleft;
    uint32_t size;
    int8_t status;
    uint8_t active;
    uint8_t busy;
#ifdef USB_DW_HOLDS_TRANSFERS
    uint8_t held;   /* busy, but not started yet: usb_dw_start_held() */
#endif
};

#ifdef LOGF_ENABLE
static const char* const dw_dir_str[USB_DW_NUM_DIRS] =
{
    [USB_DW_EPDIR_IN]  = "IN",
    [USB_DW_EPDIR_OUT] = "OUT",
};
#endif

static struct usb_dw_ep usb_dw_ep_list[USB_NUM_ENDPOINTS][USB_DW_NUM_DIRS];

static uint8_t _ep0_buffer[64] USB_DEVBSS_ATTR __attribute__((aligned(32)));
static uint8_t* ep0_buffer; /* Uncached, unless NO_UNCACHED_ADDR is defined */

static uint32_t usb_endpoints;  /* available EPs mask */
/* A high-speed host has a polling interval's packet on microframes of one
 * parity, and an isochronous endpoint moves one only on the parity it is armed
 * for: even, or odd for the endpoints in these masks. That the host's may be
 * the other one, and that it can be changed while armed, are from PodBox by
 * AnthonyF (1e85f4ae46). */
static uint32_t iso_odd[USB_DW_NUM_DIRS];

/* For SHARED_FIFO mode this is the number of periodic Tx FIFOs
   (usually 1), otherwise it is the number of dedicated Tx FIFOs
   (not counting NPTX FIFO that is always dedicated for IN0). */
static int n_ptxfifos;

static uint32_t hw_maxbytes;
static uint32_t hw_maxpackets;
#ifdef USB_DW_SHARED_FIFO
static uint8_t hw_nptxqdepth;
static uint32_t epmis_msk;
static uint32_t ep_periodic_msk;
#endif

static bool address_status;
static bool handle_set_address(struct usb_ctrlrequest *req);

/* SET_ADDRESS status belongs to this driver, not the core EP0 machine. */
static void complete_transfer(int ep, int dir, int status, int length)
{
    if(ep == EP_CONTROL && address_status)
        return;
    usb_core_transfer_complete(ep, dir, status, length);
}

/* written in the interrupt or with it masked */
static struct usb_drv_counters counters;

/* waits for cond for usecs at most, then goes on: counted for health.log */
#define USB_DW_WAIT(cond, usecs, wait)                                  \
    ({  const bool _ended = BOUNDED_WAIT(cond, usecs);                  \
        if (!_ended)                                                    \
            counters.waits_over[wait]++;                                \
        _ended; })

/* The wait for an OUT endpoint to stop is over, and it may still be receiving.
 * The driver goes on only if the buffer stays (USB_DW_STATIC_STORAGE), as its
 * class driver frees the others next. USB audio (usb_audio.c), the only
 * isochronous one, frees its buffer on every target. */
static void usb_dw_out_not_stopped(int epnum)
{
#ifdef USB_DW_STATIC_STORAGE
    if (((DWC_DOEPCTL(epnum) >> 18) & 0x3) != EPTYP_ISOCHRONOUS)
        return;
#endif
    panicf("%s: OUT%d", __func__, epnum);
}

static struct usb_dw_ep *usb_dw_get_ep(int epnum, enum usb_dw_epdir epdir)
{
    return &usb_dw_ep_list[epnum][epdir];
}

static uint32_t usb_dw_maxpktsize(int epnum, enum usb_dw_epdir epdir)
{
    return epnum ? DWC_EPCTL(epnum, epdir) & 0x7ff : 64;
}

static uint32_t usb_dw_maxxfersize(int epnum, enum usb_dw_epdir epdir)
{
    /* EP0 can only transfer one packet at a time. */
    if(epnum == 0)
        return 64;

    uint32_t maxpktsize = usb_dw_maxpktsize(epnum, epdir);
    return CACHEALIGN_DOWN(MIN(hw_maxbytes, hw_maxpackets * maxpktsize));
}

/* Calculate number of packets (if size == 0 an empty packet will be sent) */
static uint32_t usb_dw_calc_packets(uint32_t size, uint32_t maxpktsize)
{
    return MAX(1, (size + maxpktsize - 1) / maxpktsize);
}

static int usb_dw_get_stall(int epnum, enum usb_dw_epdir epdir)
{
    return !!(DWC_EPCTL(epnum, epdir) & STALL);
}

#ifdef USB_DW_SUSPEND
static struct
{
    bool on;    /* the bus silent: what is asked of an endpoint is held */
    bool told;  /* by usb_drv_suspended_for() */
    long since; /* tick */
} suspend;

/* Starts the PHY's clock again, which the endpoints' registers need. On a bus
   still suspended it stays on until the next suspend. */
static void usb_dw_run_phy_clock(void)
{
    if (DWC_PCGCCTL & STOPPCLK)
    {
        DWC_PCGCCTL = 0;
        udelay(800); /* as Apple's firmware waits */
    }
}
#else
static inline void usb_dw_run_phy_clock(void) {}
#endif

static void usb_dw_set_stall(int epnum, enum usb_dw_epdir epdir, int stall)
{
    usb_dw_run_phy_clock();
    if (stall)
    {
        DWC_EPCTL(epnum, epdir) |= STALL;
    }
    else
    {
        DWC_EPCTL(epnum, epdir) &= ~STALL;
        DWC_EPCTL(epnum, epdir) |= SETD0PIDEF;
    }
}

static void usb_dw_set_address(uint8_t address)
{
    DWC_DCFG = (DWC_DCFG & ~(0x7f0)) | DAD(address);
}

static void usb_dw_wait_for_ahb_idle(unsigned long usecs)
{
    USB_DW_WAIT(DWC_GRSTCTL & AHBIDL, usecs, USB_DW_WAIT_AHB);
}

#ifdef USB_DW_SHARED_FIFO
static unsigned usb_dw_bytes_in_txfifo(int epnum, uint32_t *sentbytes)
{
    uint32_t size = usb_dw_get_ep(epnum, USB_DW_EPDIR_IN)->size;
    if (sentbytes) *sentbytes = size;
    uint32_t dieptsiz = DWC_DIEPTSIZ(epnum);
    uint32_t packetsleft = (dieptsiz >> 19) & 0x3ff;
    if (!packetsleft) return 0;
    uint32_t maxpktsize = usb_dw_maxpktsize(epnum, USB_DW_EPDIR_IN);
    uint32_t packets = usb_dw_calc_packets(size, maxpktsize);
    uint32_t bytesleft = dieptsiz & 0x7ffff;
    uint32_t bytespushed = size - bytesleft;
    uint32_t bytespulled = (packets - packetsleft) * maxpktsize;

    if (sentbytes) *sentbytes = bytespulled;
    return bytespushed - bytespulled;
}
#endif

#ifdef USB_DW_ARCH_SLAVE
/* Read one packet/token from Rx FIFO */
static void usb_dw_handle_rxfifo(void)
{
    uint32_t rxsts = DWC_GRXSTSP;
    uint32_t pktsts = (rxsts >> 17) & 0xf;

    switch (pktsts)
    {
        case PKTSTS_OUTRX:
        case PKTSTS_SETUPRX:
        {
            int ep = rxsts & 0xf;
            uint32_t words = (((rxsts >> 4) & 0x7ff) + 3) >> 2;

            /* Annoyingly, we need to special-case EP0. */
            if(ep == 0)
            {
                uint32_t* addr = (uint32_t*)ep0_buffer;
                while (words--)
                    *addr++ = DWC_DFIFO(0);
            }
            else
            {
                struct usb_dw_ep* dw_ep = usb_dw_get_ep(ep, USB_DW_EPDIR_OUT);
                if (dw_ep->busy)
                {
                    while (words--)
                        *dw_ep->addr++ = DWC_DFIFO(0);
                }
                else
                {
                    /* Discard data */
                    while (words--)
                        (void) DWC_DFIFO(0);
                }
            }

            break;
        }
        case PKTSTS_OUTDONE:
        case PKTSTS_SETUPDONE:
        case PKTSTS_GLOBALOUTNAK:
        default:
            break;
    }
}

#ifdef USB_DW_SHARED_FIFO
static void usb_dw_try_push(int epnum)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, USB_DW_EPDIR_IN);

    if (!dw_ep->busy)
        return;

    if (epmis_msk & (1 << epnum))
        return;

    uint32_t wordsleft = ((DWC_DIEPTSIZ(epnum) & 0x7ffff) + 3) >> 2;
    if (!wordsleft) return;

    /* Get fifo space for NPTXFIFO or PTXFIFO */
    uint32_t fifospace;
    int dtxfnum = GET_DTXFNUM(epnum);
    if (dtxfnum)
    {
        uint32_t fifosize = DWC_DIEPTXF(dtxfnum - 1) >> 16;
        fifospace = fifosize - ((usb_dw_bytes_in_txfifo(epnum, NULL) + 3) >> 2);
    }
    else
    {
        uint32_t gnptxsts = DWC_GNPTXSTS;
        fifospace = ((gnptxsts >> 16) & 0xff) ? (gnptxsts & 0xffff) : 0;
    }

    uint32_t maxpktsize = usb_dw_maxpktsize(epnum, USB_DW_EPDIR_IN);
    uint32_t words = MIN((maxpktsize + 3) >> 2, wordsleft);

    if (fifospace >= words)
    {
        wordsleft -= words;
        while (words--)
            DWC_DFIFO(epnum) = *dw_ep->addr++;
    }

    if (wordsleft)
        DWC_GINTMSK |= (dtxfnum ? PTXFE : NPTXFE);
}

#else /* !USB_DW_SHARED_FIFO */
static void usb_dw_handle_dtxfifo(int epnum)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, USB_DW_EPDIR_IN);

    if (!dw_ep->busy)
        return;

    uint32_t wordsleft = ((DWC_DIEPTSIZ(epnum) & 0x7ffff) + 3) >> 2;

    while (wordsleft)
    {
        uint32_t words = wordsleft;
        uint32_t fifospace = DWC_DTXFSTS(epnum) & 0xffff;

        if (fifospace < words)
        {
            /* We push whole packets to read consistent info on DIEPTSIZ
               (i.e. when FIFO size is not maxpktsize multiplo). */
            uint32_t maxpktwords = usb_dw_maxpktsize(epnum, USB_DW_EPDIR_IN) >> 2;
            words = (fifospace / maxpktwords) * maxpktwords;
        }

        if (!words)
            break;

        wordsleft -= words;
        while (words--)
            DWC_DFIFO(epnum) = *dw_ep->addr++;
    }

    if (!wordsleft)
        DWC_DIEPEMPMSK &= ~(1 << GET_DTXFNUM(epnum));
}
#endif /* !USB_DW_SHARED_FIFO */
#endif /* USB_DW_ARCH_SLAVE */

static void usb_dw_flush_fifo(uint32_t fflsh, int fnum)
{
#ifdef USB_DW_ARCH_SLAVE
    /* Rx queue must be emptied before flushing Rx FIFO */
    if (fflsh & RXFFLSH)
        while (DWC_GINTSTS & RXFLVL)
            usb_dw_handle_rxfifo();
#else
    /* Wait for any DMA activity to stop */
    usb_dw_wait_for_ahb_idle(USB_DW_WAIT_US);
#endif
    DWC_GRSTCTL = TXFNUM(fnum) | fflsh;
    USB_DW_WAIT(!(DWC_GRSTCTL & fflsh), USB_DW_WAIT_US, USB_DW_WAIT_FIFO);
    udelay(1);  /* Wait 3 PHY cycles */
}

/* These are the conditions that must be met so that the application can
 * disable an endpoint avoiding race conditions:
 *
 * 1) The endpoint must be enabled when EPDIS is written, otherwise the
 *    core will never raise EPDISD interrupt (thus EPDIS remains enabled).
 *
 * 2) - Periodic (SHARED_FIFO) or dedicated (!SHARED_FIFO) IN endpoints:
 *      IN NAK must be effective, to ensure that the core is not going
 *      to disable the EP just before EPDIS is written.
 *    - Non-periodic (SHARED_FIFO) IN endpoints: use usb_dw_nptx_unqueue().
 *    - OUT endpoints: GONAK must be effective, this also ensures that the
 *      core is not going to disable the EP.
 */
static void usb_dw_disable_ep(int epnum, enum usb_dw_epdir epdir)
{
    if (!epnum && (epdir == USB_DW_EPDIR_OUT))
        return;  /* The application cannot disable OUT0 */

    if (DWC_EPCTL(epnum, epdir) & EPENA)
    {
        const bool sound = epdir == USB_DW_EPDIR_OUT
            && ((DWC_DOEPCTL(epnum) >> 18) & 0x3) == EPTYP_ISOCHRONOUS;
        DWC_EPCTL(epnum, epdir) |= EPDIS;
        if (!USB_DW_WAIT(!(DWC_EPCTL(epnum, epdir) & EPDIS),
                         sound ? USB_DW_SOUND_WAIT_US : USB_DW_WAIT_US,
                         USB_DW_WAIT_DISABLE)
            && epdir == USB_DW_EPDIR_OUT)
            usb_dw_out_not_stopped(epnum);
    }
}

static bool usb_dw_gonak_in_effect(void)
{
    if (DWC_GINTSTS & GOUTNAKEFF)
        return true;
#ifdef USB_DW_ARCH_SLAVE
    /* Pull Rx queue until GLOBALOUTNAK token is received. */
    if (DWC_GINTSTS & RXFLVL)
        usb_dw_handle_rxfifo();
#endif
    return false;
}

static void usb_dw_gonak_effective(bool enable)
{
    if (enable)
    {
        if (!(DWC_DCTL & GONSTS))
            DWC_DCTL |= SGONAK;

        /* Wait for global OUT NAK effective. Without it the endpoint's own
         * disable, next, is what tells whether it stopped. */
        USB_DW_WAIT(usb_dw_gonak_in_effect(), USB_DW_WAIT_US,
                    USB_DW_WAIT_OUT_NAK);
    }
    else
    {
        /* Whatever its status says: a late NAK would take effect after this and
         * hold every OUT endpoint. */
        DWC_DCTL |= CGONAK;
    }
}

static void usb_dw_set_innak_effective(int epnum)
{
    if (~DWC_DIEPCTL(epnum) & NAKSTS)
    {
        /* Wait for IN NAK effective avoiding race conditions, if the
         * endpoint is disabled by the core (or it was already disabled)
         * then INEPNE is never raised.
         */
        DWC_DIEPCTL(epnum) |= SNAK;
        USB_DW_WAIT(!(DWC_DIEPCTL(epnum) & EPENA)
                    || (DWC_DIEPINT(epnum) & INEPNE), USB_DW_WAIT_US,
                    USB_DW_WAIT_IN_NAK);
    }
}

#ifdef USB_DW_SHARED_FIFO
static void usb_dw_ginak_effective(bool enable)
{
    if (enable)
    {
        if (!(DWC_DCTL & GINSTS))
            DWC_DCTL |= SGINAK;

        /* Wait for global IN NAK effective */
        int tmo = 50;
        while (~DWC_GINTSTS & GINAKEFF)
        {
            if (!tmo--) panicf("%s: failed!", __func__);
            udelay(1);
        }
#ifndef USB_DW_ARCH_SLAVE
        /* Wait for any DMA activity to stop. */
        usb_dw_wait_for_ahb_idle(USB_DW_WAIT_US);
#endif
    }
    else
    {
        if (DWC_DCTL & GINSTS)
            DWC_DCTL |= CGINAK;
    }
}

static void usb_dw_nptx_unqueue(int epnum)
{
    uint32_t reenable_msk = 0;

    usb_dw_ginak_effective(true);

    /* Disable EPs */
    for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
    {
        if (usb_endpoints & ~ep_periodic_msk & (1 << ep))
        {
            /* Disable */
            if (~DWC_DIEPCTL(ep) & EPENA)
                continue;
            DWC_DIEPCTL(ep) |= EPDIS|SNAK;

            /* Adjust */
            uint32_t packetsleft = (DWC_DIEPTSIZ(ep) >> 19) & 0x3ff;
            if (!packetsleft) continue;

            struct usb_dw_ep* dw_ep = usb_dw_get_ep(ep, USB_DW_EPDIR_IN);
            uint32_t sentbytes;
            uint32_t bytesinfifo = usb_dw_bytes_in_txfifo(ep, &sentbytes);

#ifdef USB_DW_ARCH_SLAVE
            dw_ep->addr -= (bytesinfifo + 3) >> 2;
#else
            (void) bytesinfifo;
            DWC_DIEPDMA(ep) = USB_DW_PHYSADDR((uint32_t)(dw_ep->addr) + sentbytes);
#endif
            DWC_DIEPTSIZ(ep) = PKTCNT(packetsleft) | (dw_ep->size - sentbytes);

            /* Do not re-enable the EP we are going to unqueue */
            if (ep == epnum)
                continue;

            /* Mark EP to be re-enabled later */
            reenable_msk |= (1 << ep);
        }
    }

    /* Flush NPTXFIFO */
    usb_dw_flush_fifo(TXFFLSH, 0);

    /* Re-enable EPs */
    for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
        if (reenable_msk & (1 << ep))
            DWC_DIEPCTL(ep) |= EPENA|CNAK;

#ifdef USB_DW_ARCH_SLAVE
    if (reenable_msk)
        DWC_GINTMSK |= NPTXFE;
#endif

    usb_dw_ginak_effective(false);
}
#endif /* USB_DW_SHARED_FIFO */

static void usb_dw_flush_endpoint(int epnum, enum usb_dw_epdir epdir)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);
    usb_dw_run_phy_clock();
    dw_ep->busy = false;
#ifdef USB_DW_HOLDS_TRANSFERS
    dw_ep->held = false;
#endif
    dw_ep->status = -1;
    semaphore_release(&dw_ep->complete);

    if (DWC_EPCTL(epnum, epdir) & EPENA)
    {
        if (epdir == USB_DW_EPDIR_IN)
        {
            /* We are shutting down an endpoint that might still have IN
             * packets in the FIFO. Disable the endpoint, wait for things
             * to settle, and flush the relevant FIFO.
             */
            int dtxfnum = GET_DTXFNUM(epnum);

#ifdef USB_DW_SHARED_FIFO
            if (!dtxfnum)
            {
                usb_dw_nptx_unqueue(epnum);
            }
            else
#endif
            {
                /* Wait for IN NAK effective to avoid race conditions
                   while shutting down the endpoint. */
                usb_dw_set_innak_effective(epnum);

                /* Disable the EP we are going to flush */
                usb_dw_disable_ep(epnum, epdir);

                /* Flush it all the way down! */
                usb_dw_flush_fifo(TXFFLSH, dtxfnum);

#if !defined(USB_DW_SHARED_FIFO) && defined(USB_DW_ARCH_SLAVE)
                DWC_DIEPEMPMSK &= ~(1 << dtxfnum);
#endif
            }
        }
        else
        {
            /* We are waiting for an OUT packet on this endpoint, which
             * might arrive any moment. Assert a global output NAK to
             * avoid race conditions while shutting down the endpoint.
             * Global output NAK also flushes the Rx FIFO.
             */
            usb_dw_gonak_effective(true);
            usb_dw_disable_ep(epnum, epdir);
            usb_dw_gonak_effective(false);
        }
    }

    /* At this point the endpoint is disabled, SNAK it (in case it is not
     * already done), it is needed for Tx shared FIFOs (to not to raise
     * unwanted EPMIS interrupts) and recomended for dedicated FIFOs.
     */
    DWC_EPCTL(epnum, epdir) |= SNAK;

#ifdef USB_DW_SHARED_FIFO
    if (epdir == USB_DW_EPDIR_IN)
    {
        epmis_msk &= ~(1 << epnum);
        if (!epmis_msk)
            DWC_DIEPMSK &= ~ITTXFE;
    }
#endif

    /* Clear all channel interrupts to avoid to process
       pending tokens for the flushed EP. */
    DWC_EPINT(epnum, epdir) = DWC_EPINT(epnum, epdir);
}

static void usb_dw_unconfigure_ep(int epnum, enum usb_dw_epdir epdir)
{
    uint32_t epctl = 0;

    if (epdir == USB_DW_EPDIR_IN)
    {
#ifdef USB_DW_SHARED_FIFO
#ifndef USB_DW_ARCH_SLAVE
        int next;
        for (next = epnum + 1; next < USB_NUM_ENDPOINTS; next++)
            if (usb_endpoints & (1 << next))
                break;
        epctl = NEXTEP(next % USB_NUM_ENDPOINTS);
#endif
        ep_periodic_msk &= ~(1 << epnum);
#endif
    }

    usb_dw_flush_endpoint(epnum, epdir);
    DWC_EPCTL(epnum, epdir) = epctl;
}

static void usb_dw_configure_ep(const struct usb_drv_ep_alloc_ctx* ctx, int epnum, enum usb_dw_epdir epdir, int type, int maxpktsize)
{
    uint32_t epctl = SETD0PIDEF|EPTYP(type)|USBAEP|maxpktsize;
    iso_odd[epdir] &= ~(1 << epnum);
    usb_dw_run_phy_clock();

    if (epdir == USB_DW_EPDIR_IN && ctx->assigned_txfifos[epnum] > 0)
    {
#ifdef USB_DW_SHARED_FIFO
        ep_periodic_msk |= (1 << epnum);
#ifndef USB_DW_ARCH_SLAVE
        epctl |= DWC_DIEPCTL(epnum) & NEXTEP(0xf);
#endif
#endif
        epctl |= DTXFNUM(ctx->assigned_txfifos[epnum]);
    }

    DWC_EPCTL(epnum, epdir) = epctl;
}

static void usb_dw_reset_endpoints(void)
{
    /* Initial state for all endpoints, setting OUT EPs as not busy
     * will discard all pending data (if any) on the flush stage.
     */
    for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
    {
        for (int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
        {
            struct usb_dw_ep* dw_ep = usb_dw_get_ep(ep, dir);
            dw_ep->active = !ep;
            dw_ep->busy = false;
#ifdef USB_DW_HOLDS_TRANSFERS
            dw_ep->held = false;
#endif
            dw_ep->status = -1;
            semaphore_release(&dw_ep->complete);
        }
    }

#if CONFIG_CPU == S5L8701
    /*
     * Workaround for spurious -EPROTO when receiving bulk data on Nano2G.
     *
     * The Rx FIFO and Rx queue are currupted by the received (corrupted)
     * data, must be flushed, otherwise the core can not set GONAK effective.
     */
    usb_dw_flush_fifo(RXFFLSH, 0);
#endif

    /* Flush and initialize EPs, includes disabling USBAEP on all EPs
     * except EP0 (USB HW core keeps EP0 active on all configurations).
     */
    for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
    {
        if (usb_endpoints & (1 << (ep + 16)))
            usb_dw_unconfigure_ep(ep, USB_DW_EPDIR_OUT);
        if (usb_endpoints & (1 << ep))
            usb_dw_unconfigure_ep(ep, USB_DW_EPDIR_IN);
    }

#ifdef USB_DW_SHARED_FIFO
    ep_periodic_msk = 0;
#endif
}

#ifdef USB_DW_EP0_OWN_BUFFER
/* whether a SETUP came since endpoint 0 was armed (usb_dw_ep0_recv()); its
   interrupt may be still to come */
static bool usb_dw_setup_came(void)
{
    return (DWC_DOEPTSIZ(0) & STUPCNT(3)) != STUPCNT(3);
}
#endif

void usb_drv_iso_other_parity(int endpoint, bool send)
{
    const int ep = EP_NUM(endpoint);
    const enum usb_dw_epdir dir = send ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT;
    const int oldlevel = disable_irq_save();
#ifdef USB_DW_SUSPEND
    const bool on = !suspend.on; /* else the registers have no clock */
#else
    const bool on = true;
#endif
    if (on && usb_dw_get_ep(ep, dir)->active)
    {
        iso_odd[dir] ^= 1 << ep;
        if (DWC_EPCTL(ep, dir) & EPENA)
            DWC_EPCTL(ep, dir) |= iso_odd[dir] & (1 << ep) ? SETD1PIDOF
                                                           : SETD0PIDEF;
    }
    restore_irq(oldlevel);
}

static void usb_dw_epstart(int epnum, enum usb_dw_epdir epdir,
                           void* buf, uint32_t size)
{
    if ((uint32_t)buf & ((epdir == USB_DW_EPDIR_IN) ? 3 : CACHEALIGN_SIZE-1))
        logf("%s: %s%d %p unaligned", __func__, dw_dir_str[epdir], epnum, buf);

    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);
    uint32_t xfersize = MIN(size, usb_dw_maxxfersize(epnum, epdir));

    dw_ep->addr = (uint32_t*)buf;
    dw_ep->size = xfersize;
    dw_ep->sizeleft = size;
    dw_ep->status = -1;
    dw_ep->busy = true;

#ifdef USB_DW_EP0_OWN_BUFFER
    if (epnum == 0 && epdir == USB_DW_EPDIR_OUT)
    {
        /* under way already, into ep0_buffer (usb_dw_ep0_recv()) */
        DWC_DOEPCTL(0) |= CNAK;
        return;
    }
#endif

    uint32_t maxpktsize = usb_dw_maxpktsize(epnum, epdir);
    uint32_t packets = usb_dw_calc_packets(xfersize, maxpktsize);
    uint32_t eptsiz = PKTCNT(packets) | xfersize;
    uint32_t nak = CNAK;

    if (epdir == USB_DW_EPDIR_IN)
    {
#ifndef USB_DW_ARCH_SLAVE
        COMMIT_DCACHE_RANGE(buf, xfersize);
#endif
#ifdef USB_DW_SHARED_FIFO
        eptsiz |= MCCNT((ep_periodic_msk >> epnum) & 1);
#else
        /* Dedicated FIFO mode still requires a non-zero multi-count for
         * periodic IN endpoints. MCCNT(0) transmits no packets. */
        uint32_t eptype = (DWC_DIEPCTL(epnum) >> 18) & 0x3;
        if (eptype == EPTYP_ISOCHRONOUS || eptype == EPTYP_INTERRUPT)
            eptsiz |= MCCNT(packets);  /* rarely, if ever, not 1 */
#endif

    }
    else
    {
#ifndef USB_DW_ARCH_SLAVE
        DISCARD_DCACHE_RANGE(buf, xfersize);
#endif
    }

#ifndef USB_DW_ARCH_SLAVE
    DWC_EPDMA(epnum, epdir) = USB_DW_PHYSADDR((uint32_t)buf);
#endif
    DWC_EPTSIZ(epnum, epdir) = eptsiz;
    if (((DWC_EPCTL(epnum, epdir) >> 18) & 0x3) == EPTYP_ISOCHRONOUS)
    {
        /*
         * Handle frame scheduling for isochronous endpoints.
         *
         * TODO: this needs to take into account the endpoint's bInterval,
         * and currently will not work for USB 2.0 endpoints that require
         * one packet per microframe. For slower USB 2.0 endpoints data is
         * only transferred on *even* microframes, until the class driver has
         * the other ones tried (usb_drv_iso_other_parity()).
         * This also breaks for USB 1.0 endpoints with bInterval > 1 for
         * the same reason.
         */
        const bool even = usb_drv_port_speed()
                          ? !(iso_odd[epdir] & (1 << epnum))
                          : usb_drv_get_frame_number() & 1;
        if (even)
            DWC_EPCTL(epnum, epdir) |= EPENA | nak | SETD0PIDEF;
        else
            DWC_EPCTL(epnum, epdir) |= EPENA | nak | SETD1PIDOF;
    }
    else
    {
#ifdef USB_DW_EP0_OWN_BUFFER
        /* An answer to a request given up: the new SETUP's interrupt drops it.
         * Before the start and once more after it, as in Apple's firmware
         * (iPod classic 2.0.5). */
        if (!epnum && usb_dw_setup_came())
            return;
#endif
        DWC_EPCTL(epnum, epdir) |= EPENA | nak;
#ifdef USB_DW_EP0_OWN_BUFFER
        if (!epnum && usb_dw_setup_came())
            DWC_DIEPCTL(0) |= SNAK;
#endif
    }

#ifdef USB_DW_ARCH_SLAVE
    /* Enable interrupts to start pushing data into the FIFO */
    if ((epdir == USB_DW_EPDIR_IN) && dw_ep->size > 0)
#ifdef USB_DW_SHARED_FIFO
        DWC_GINTMSK |= ((ep_periodic_msk & (1 << epnum)) ? PTXFE : NPTXFE);
#else
        DWC_DIEPEMPMSK |= (1 << GET_DTXFNUM(epnum));
#endif
#endif
}

#ifdef USB_DW_HOLDS_TRANSFERS
static bool usb_dw_is_bulk(int epnum, enum usb_dw_epdir epdir)
{
    return ((DWC_EPCTL(epnum, epdir) >> 18) & 0x3) == EPTYP_BULK;
}

static bool usb_dw_must_hold(int epnum, enum usb_dw_epdir epdir)
{
#ifdef USB_DW_SUSPEND
    if (suspend.on)
        return true;
#endif
#ifdef USB_HALT_HOLDS_TRANSFER
    return usb_dw_is_bulk(epnum, epdir) && usb_dw_get_stall(epnum, epdir);
#else
    (void)epnum;
    (void)epdir;
    return false;
#endif
}

static void usb_dw_start_held(int epnum, enum usb_dw_epdir epdir)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);
    if (dw_ep->held && !usb_dw_must_hold(epnum, epdir))
    {
        dw_ep->held = false;
        usb_dw_epstart(epnum, epdir, dw_ep->req_addr, dw_ep->req_size);
    }
}
#endif

static int usb_dw_transfer(int epnum, enum usb_dw_epdir epdir,
                           void* buf, uint32_t size)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);

    if (!dw_ep->active)
    {
        logf("%s: %s%d inactive", __func__, dw_dir_str[epdir], epnum);
        return -1;
    }
    /* Do not program a stale hardware endpoint. usb_dw_epstart() uses the
     * packet size as a divisor, so zero cannot be allowed through even if
     * the software endpoint still appears active. */
    if (epnum && usb_dw_maxpktsize(epnum, epdir) == 0)
    {
        logf("%s: %s%d unconfigured", __func__, dw_dir_str[epdir], epnum);
        return -1;
    }
    if (dw_ep->busy)
        logf("%s: %s%d busy", __func__, dw_dir_str[epdir], epnum);

    dw_ep->req_addr = buf;
    dw_ep->req_size = size;
#ifdef USB_DW_HOLDS_TRANSFERS
    if (usb_dw_must_hold(epnum, epdir))
    {
        dw_ep->status = -1;
        dw_ep->busy = dw_ep->held = true;
        return 0;
    }
#endif
    usb_dw_epstart(epnum, epdir, buf, size);
    return 0;
}

static void usb_dw_ep0_recv(void)
{
#ifndef USB_DW_ARCH_SLAVE
#ifdef NO_UNCACHED_ADDR
    DISCARD_DCACHE_RANGE(&_ep0_buffer[0], 64);
#endif
    DWC_DOEPDMA(0) = USB_DW_PHYSADDR((uint32_t)&_ep0_buffer[0]);
#endif
#ifdef USB_DW_EP0_OWN_BUFFER
    DWC_DOEPTSIZ(0) = STUPCNT(3) | PKTCNT(1) | 64;
#else
    DWC_DOEPTSIZ(0) = STUPCNT(1) | PKTCNT(1) | 64;
#endif
    DWC_DOEPCTL(0) |= EPENA | SNAK;
}

static void usb_dw_abort_endpoint(int epnum, enum usb_dw_epdir epdir)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);
    if (dw_ep->busy)
    {
        usb_dw_flush_endpoint(epnum, epdir);
        complete_transfer(epnum, (epdir == USB_DW_EPDIR_OUT) ?
                                        USB_DIR_OUT : USB_DIR_IN, -1, 0);
    }
}

#ifdef USB_HALT_HOLDS_TRANSFER
/* Sets or clears a bulk endpoint's halt as Apple's firmware does (iPod classic
 * 2.0.5): the transfer under way ends as failed first, its FIFO flushed. A
 * transfer asked for during the halt is held until the host clears it. False
 * for the other endpoints: HID's and USB audio's drivers wouldn't start a
 * failed transfer again. */
static bool usb_dw_bulk_halt(int epnum, enum usb_dw_epdir epdir, bool halt)
{
    /* the number may be the host's */
    if (!epnum || epnum >= USB_NUM_ENDPOINTS
        || !usb_dw_get_ep(epnum, epdir)->active || !usb_dw_is_bulk(epnum, epdir))
        return false;

    if (!usb_dw_get_ep(epnum, epdir)->held)
        usb_dw_abort_endpoint(epnum, epdir);
    usb_dw_set_stall(epnum, epdir, halt);
    usb_dw_start_held(epnum, epdir);
    return true;
}
#endif

#ifdef USB_DW_SUSPEND
/* As in Apple's firmware for the iPod classic (2.0.5), the transfers of the
 * disk's endpoints fail and the PHY's clock stops. HID's and USB audio's stay
 * as they are: their drivers wouldn't start a failed transfer again. */
static void usb_dw_suspend(void)
{
    if (suspend.on || !(DWC_DSTS & SUSPSTS))
        return;
    for (int ep = 1; ep < USB_NUM_ENDPOINTS; ep++)
        for (int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
        {
            const struct usb_dw_ep *dw_ep = usb_dw_get_ep(ep, dir);
            if (dw_ep->active && !dw_ep->held && usb_dw_is_bulk(ep, dir))
                usb_dw_abort_endpoint(ep, dir);
        }
    suspend.on = true;
    suspend.told = false;
    suspend.since = current_tick;
    DWC_PCGCCTL = STOPPCLK;
}

static void usb_dw_resume(void)
{
    usb_dw_run_phy_clock();
    suspend.on = false;
    for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
        for (int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
            usb_dw_start_held(ep, dir);
}

bool usb_drv_suspended_for(long ticks)
{
    const int oldlevel = disable_irq_save();
    /* a wake-up its interrupt didn't tell */
    if (suspend.on && !(DWC_DSTS & SUSPSTS))
        usb_dw_resume();
    const bool lasted = suspend.on && !suspend.told
                        && !TIME_BEFORE(current_tick, suspend.since + ticks);
    if (lasted)
    {
        suspend.told = true;
        counters.suspends++;
    }
    restore_irq(oldlevel);
    return lasted;
}
#endif

/* written in the interrupt, and cleared by usb_dw_init() with it masked */
static bool bulk_done; /* a transfer other than control since the last bus reset */
/* A bus reset after such transfers, counted only once a transfer other than
   control is done after it, as the ARC's driver counts them: the
   connection went on after it, not one that the cable's pull ended */
static bool reset_pending;

const struct usb_drv_counters *usb_drv_get_counters(void)
{
    return &counters;
}

/* an endpoint's interrupts, told: an AHB error of its DMA */
static inline void usb_dw_count_epints(uint32_t epints)
{
    if (epints & AHBERR)
        counters.ahb_errors++;
}

static void usb_dw_handle_xfer_complete(int epnum, enum usb_dw_epdir epdir)
{
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, epdir);
    bool is_ep0out = (epnum == 0 && epdir == USB_DW_EPDIR_OUT);

    if (!dw_ep->busy)
    {
        if(is_ep0out)
            usb_dw_ep0_recv();
        return;
    }

    uint32_t bytes_left = DWC_EPTSIZ(epnum, epdir) & 0x7ffff;
#ifdef USB_DW_EP0_OWN_BUFFER
    uint32_t transferred = (is_ep0out ? 64 : dw_ep->size) - bytes_left;
#else
    uint32_t transferred = dw_ep->size - bytes_left;
#endif

    if(transferred > dw_ep->sizeleft)
    {
        /* Host sent more data than expected.
         * Shouldn't happen for IN endpoints. */
        dw_ep->status = -2;
#ifdef USB_DW_EP0_OWN_BUFFER
        if (is_ep0out)
        {
            /* what was asked for, and ready for the next SETUP */
            memcpy(dw_ep->addr, ep0_buffer, dw_ep->size);
            usb_dw_ep0_recv();
        }
#endif
        goto complete;
    }

    if(is_ep0out)
    {
#if !defined(USB_DW_ARCH_SLAVE) && defined(NO_UNCACHED_ADDR) && defined(POST_DMA_FLUSH)
        DISCARD_DCACHE_RANGE(ep0_buffer, 64);
#endif
#if defined(USB_DW_ARCH_SLAVE) || defined(USB_DW_EP0_OWN_BUFFER)
        memcpy(dw_ep->addr, ep0_buffer, transferred);
#endif
        usb_dw_ep0_recv();
    }

    dw_ep->sizeleft -= transferred;

    /* Start a new transfer if there is still more to go */
    if(bytes_left == 0 && dw_ep->sizeleft > 0)
    {
#ifndef USB_DW_ARCH_SLAVE
        dw_ep->addr += (dw_ep->size >> 2); /* offset in words */
#endif
        usb_dw_epstart(epnum, epdir, dw_ep->addr, dw_ep->sizeleft);
        return;
    }

    if(epdir == USB_DW_EPDIR_IN)
    {
        /* SNAK the disabled EP, otherwise IN tokens for this
           EP could raise unwanted EPMIS interrupts. Useful for
           usbserial when there is no data to send. */
        DWC_DIEPCTL(epnum) |= SNAK;

#ifdef USB_DW_SHARED_FIFO
        /* See usb-s5l8701.c */
        if (usb_dw_config.use_ptxfifo_as_plain_buffer)
        {
            int dtxfnum = GET_DTXFNUM(epnum);
            if (dtxfnum)
                usb_dw_flush_fifo(TXFFLSH, dtxfnum);
        }
#endif
    }
    else
    {
#if !defined(USB_DW_ARCH_SLAVE) && defined(POST_DMA_FLUSH)
        /* On EP0 OUT we do not DMA into the request buffer,
         * so do not discard the cache in this case. */
        if(!is_ep0out)
            DISCARD_DCACHE_RANGE(dw_ep->req_addr, dw_ep->req_size);
#endif
    }

    dw_ep->status = 0;
    if (epnum)
    {
        if (reset_pending)
            counters.resets++;
        reset_pending = false;
        bulk_done = true;
    }

  complete:
    dw_ep->busy = false;
    semaphore_release(&dw_ep->complete);

    int total_bytes = dw_ep->req_size - dw_ep->sizeleft;
    complete_transfer(epnum, (epdir == USB_DW_EPDIR_OUT) ?
                USB_DIR_OUT : USB_DIR_IN, dw_ep->status, total_bytes);
}

/* false if none came since endpoint 0 was armed */
static bool usb_dw_handle_setup_received(void)
{
    uint32_t last = 0;
#ifdef USB_DW_EP0_OWN_BUFFER
    /* The last of them is the host's request, as in Apple's firmware (iPod
     * classic 2.0.5): each takes 8 bytes off the size left. */
    last = 64 - 8 - (DWC_DOEPTSIZ(0) & 0x7f);
    if (last > 64 - 8 || last % 8)
        return false;
#endif
#if !defined(USB_DW_ARCH_SLAVE) && defined(NO_UNCACHED_ADDR) && defined(POST_DMA_FLUSH)
    DISCARD_DCACHE_RANGE(ep0_buffer, 64);
#endif
    struct usb_ctrlrequest req;
    memcpy(&req, ep0_buffer + last, sizeof(struct usb_ctrlrequest));
    /* Abort both old data/status directions before delivering the new SETUP.
     * Flush does not report completions, so notify the core explicitly once. */
    usb_dw_flush_endpoint(0, USB_DW_EPDIR_IN);
    usb_dw_flush_endpoint(0, USB_DW_EPDIR_OUT);
    usb_core_control_cancelled();
    usb_dw_ep0_recv();

    if(!handle_set_address(&req))
        usb_core_setup_received(&req);
    return true;
}

#ifdef USB_DW_SHARED_FIFO
static int usb_dw_get_epmis(void)
{
    unsigned epmis;
    uint32_t gnptxsts = DWC_GNPTXSTS;

    if (((gnptxsts >> 16) & 0xff) >= hw_nptxqdepth)
        return -1;  /* empty queue */

    /* Get the EP on the top of the queue, 0 < idx < number of available
       IN endpoints */
    uint32_t idx = (gnptxsts >> 27) & 0xf;
    for (epmis = 0; epmis < USB_NUM_ENDPOINTS; epmis++)
        if ((usb_endpoints & (1 << epmis)) && !idx--)
            break;

    /* The maximum EP mismatch counter is configured, so we verify all NPTX
       queue entries, 4 bits per entry, first entry at DTKQNR1[11:8] */
    uint32_t volatile *dtknqr = &DWC_DTKNQR1;
    for (int i = 2; i < hw_nptxqdepth + 2; i++)
        if (((*(dtknqr+(i>>3)) >> ((i & 0x7)*4)) & 0xf) == epmis)
            return -1;

    return epmis;
}

static void usb_dw_handle_token_mismatch(void)
{
    usb_dw_ginak_effective(true);
    int epmis = usb_dw_get_epmis();
    if (epmis >= 0)
    {
        /* The EP is disabled, unqueued, and reconfigured to re-reenable it
           later when a token is received, (or it will be cancelled by
           timeout if it was a blocking request). */
        usb_dw_nptx_unqueue(epmis);

        epmis_msk |= (1 << epmis);
        if (epmis_msk)
            DWC_DIEPMSK |= ITTXFE;

        /* Be sure the status is clear */
        DWC_DIEPINT(epmis) = ITTXFE;

        /* Must disable NAK to allow to get ITTXFE interrupts for this EP */
        DWC_DIEPCTL(epmis) |= CNAK;
    }
    usb_dw_ginak_effective(false);
}
#endif /* USB_DW_SHARED_FIFO */

static void usb_dw_iepint(int ep)
{
    uint32_t epints = DWC_DIEPINT(ep);
    DWC_DIEPINT(ep) = epints;
    usb_dw_count_epints(epints);

    if (epints & TOC)
    {
        counters.timeouts++;
        usb_dw_abort_endpoint(ep, USB_DW_EPDIR_IN);
    }

#ifdef USB_DW_SHARED_FIFO
    if (epints & ITTXFE)
    {
        if (epmis_msk & (1 << ep))
        {
            DWC_DIEPCTL(ep) |= EPENA;
            epmis_msk &= ~(1 << ep);
            if (!epmis_msk)
                DWC_DIEPMSK &= ~ITTXFE;
        }
    }

#elif defined(USB_DW_ARCH_SLAVE)
    if (epints & TXFE)
    {
        usb_dw_handle_dtxfifo(ep);
    }
#endif

    if (epints & XFRC)
    {
        usb_dw_handle_xfer_complete(ep, USB_DW_EPDIR_IN);
    }
}

static void usb_dw_oepint(int ep)
{
    uint32_t epints = DWC_DOEPINT(ep);
    DWC_DOEPINT(ep) = epints;
    usb_dw_count_epints(epints);

    if (!ep)
    {
        if (epints & STUP)
        {
            /* SETUP cancelled the old transfer, including any XFRC captured
             * in this interrupt snapshot. Do not complete the new request. */
            if (usb_dw_handle_setup_received())
                return;
            /* taken already: what it asked for is still to come */
            if (!(epints & XFRC) && !(DWC_DOEPCTL(0) & EPENA))
            {
                usb_dw_ep0_recv();
                if (usb_dw_get_ep(0, USB_DW_EPDIR_OUT)->busy)
                    DWC_DOEPCTL(0) |= CNAK;
            }
        }

        if (epints & XFRC)
        {
#ifndef USB_DW_EP0_OWN_BUFFER /* it may come with the data's own XFRC */
            if(epints & STATUSRECVD)
            {
                /* At the end of a control write's data phase, the
                 * controller writes a spurious OUTDONE token to the
                 * FIFO and raises StatusRecvd | XferCompl.
                 *
                 * We do not need or want this -- we've already handled
                 * the data phase by this point -- but EP0 is stopped
                 * as a side effect of XferCompl, so we need to restart
                 * it to keep receiving packets. */
                usb_dw_ep0_recv();
            }
            else
#endif
            if(!(epints & SETUPRECVD))
            {
                /* Only call this for normal data packets. Setup
                 * packets use the STUP interrupt handler instead. */
                usb_dw_handle_xfer_complete(0, USB_DW_EPDIR_OUT);
            }
        }
    }
    else
    {
        if (epints & XFRC)
        {
            usb_dw_handle_xfer_complete(ep, USB_DW_EPDIR_OUT);
        }
    }
}

static void usb_dw_irq(void)
{
    int ep;
    uint32_t gintsts = DWC_GINTSTS & DWC_GINTMSK;

#ifdef USB_DW_SUSPEND
    /* before anything else is done to the core */
    if (gintsts & WKUINT)
        DWC_GINTSTS = WKUINT;
    if (gintsts & USBRST)
    {
        usb_dw_run_phy_clock();
        suspend.on = false; /* what is held goes with the reset */
    }
    else if (gintsts & WKUINT)
        usb_dw_resume();
#endif

#ifdef USB_DW_ARCH_SLAVE
    /* Handle one packet at a time, the IRQ will re-trigger if there's
       something left. */
    if (gintsts & RXFLVL)
    {
        usb_dw_handle_rxfifo();
    }
#endif

#ifdef USB_DW_SHARED_FIFO
    if (gintsts & EPMIS)
    {
        usb_dw_handle_token_mismatch();
        DWC_GINTSTS = EPMIS;
    }

#ifdef USB_DW_ARCH_SLAVE
    if (gintsts & PTXFE)
    {
        /* First disable the IRQ, it will be re-enabled later if there
           is anything left to be done. */
        DWC_GINTMSK &= ~PTXFE;
        /* Check all periodic endpoints for anything to be transmitted */
        for (ep = 1; ep < USB_NUM_ENDPOINTS; ep++)
            if (usb_endpoints & ep_periodic_msk & (1 << ep))
                usb_dw_try_push(ep);
    }

    if (gintsts & NPTXFE)
    {
        /* First disable the IRQ, it will be re-enabled later if there
           is anything left to be done. */
        DWC_GINTMSK &= ~NPTXFE;
        /* Check all non-periodic endpoints for anything to be transmitted */
        for (ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
            if (usb_endpoints & ~ep_periodic_msk & (1 << ep))
                usb_dw_try_push(ep);
    }
#endif /* USB_DW_ARCH_SLAVE */
#endif /* USB_DW_SHARED_FIFO */

    if (gintsts & (OEPINT | IEPINT))
    {
        uint32_t daint = DWC_DAINT & DWC_DAINTMSK;
        uint32_t daint_out = daint >> 16;
        uint32_t daint_in = daint & 0xffff;
        for (ep = 0; ep < USB_NUM_ENDPOINTS && daint_in; ep++, daint_in >>= 1)
        {
            if (daint_in & 1)
            {
                usb_dw_iepint(ep);
            }
        }

        for (ep = 0; ep < USB_NUM_ENDPOINTS && daint_out; ep++, daint_out >>= 1)
        {
            if (daint_out & 1)
            {
                usb_dw_oepint(ep);
            }
        }
    }

    if (gintsts & USBRST)
    {
        DWC_GINTSTS = USBRST;
        if (bulk_done)
            reset_pending = true;
        bulk_done = false;
        usb_dw_set_address(0);
        usb_dw_reset_endpoints();
        address_status = false;
        usb_core_bus_reset();
    }

    if (gintsts & ENUMDNE)
    {
        DWC_GINTSTS = ENUMDNE;
        usb_dw_ep0_recv();
    }

#ifdef USB_DW_SUSPEND
    if (gintsts & USBSUSP)
    {
        DWC_GINTSTS = USBSUSP;
        usb_dw_suspend();
    }
#endif
}

/* false if the core isn't one this driver and its target's configuration are
   made for, or doesn't answer */
static bool usb_dw_check_hw(void)
{
    uint32_t ghwcfg2 = DWC_GHWCFG2;
    uint32_t ghwcfg3 = DWC_GHWCFG3;
    uint32_t ghwcfg4 = DWC_GHWCFG4;
    const struct usb_dw_config *c = &usb_dw_config;
    int hw_numeps;
    int hw_maxtxfifos;  /* periodic or dedicated */
    const char *err;

    hw_numeps = ((ghwcfg2 >> 10) & 0xf) + 1;

    if (hw_numeps < USB_NUM_ENDPOINTS)
    {
        err = "USB_NUM_ENDPOINTS too big";
        goto refuse;
    }
    /* HWCFG registers are not checked to detect the PHY, if an option
       is not supported then the related bits should be Read-Only. */
    DWC_GUSBCFG = c->phytype;
    if (DWC_GUSBCFG != c->phytype)
    {
        err = "PHY type not supported";
        goto refuse;
    }
#ifndef USB_DW_ARCH_SLAVE
    if (((ghwcfg2 >> 3) & 3) != 2)
    {
        err = "internal DMA not supported";
        goto refuse;
    }
#endif
#ifdef USB_DW_SHARED_FIFO
    if ((ghwcfg4 >> 25) & 1)
    {
        err = "shared TxFIFO not supported";
        goto refuse;
    }
    hw_maxtxfifos = ghwcfg4 & 0xf;
    hw_nptxqdepth = (1 << (((ghwcfg2 >> 22) & 3) + 1));
#else
    if (!((ghwcfg4 >> 25) & 1))
    {
        err = "dedicated TxFIFO not supported";
        goto refuse;
    }
    hw_maxtxfifos = (ghwcfg4 >> 26) & 0xf;
#endif
    hw_maxbytes = (1 << (((ghwcfg3 >> 0) & 0xf) + 11)) - 1;
    hw_maxpackets = (1 << (((ghwcfg3 >> 4) & 0x7) + 4)) - 1;
    uint16_t hw_fifomem = ghwcfg3 >> 16;

    /* Configure FIFOs, sizes are 32-bit words, we will need at least
       one periodic or dedicated Tx FIFO (really the periodic Tx FIFO
       is not needed if !USB_ENABLE_HID). */
    if (c->rx_fifosz + c->nptx_fifosz + c->ptx_fifosz > hw_fifomem)
    {
        err = "insufficient FIFO memory";
        goto refuse;
    }
    n_ptxfifos = (hw_fifomem - c->rx_fifosz - c->nptx_fifosz) / c->ptx_fifosz;
    if (n_ptxfifos > hw_maxtxfifos) n_ptxfifos = hw_maxtxfifos;

    logf("%s():", __func__);
    logf(" HW version: %4lx, num EPs: %d", DWC_GSNPSID & 0xffff, hw_numeps);
    logf(" FIFO mem=%d rx=%d nptx=%d ptx=%dx%d", hw_fifomem,
                    c->rx_fifosz, c->nptx_fifosz, n_ptxfifos, c->ptx_fifosz);

    return true;

refuse:
    (void)err; /* without logf */
    logf("%s: %s", __func__, err);
    counters.hw_refused++;
    return false;
}

#ifdef USB_DW_FIFOS_FROM_HW
/* Sizes the FIFOs, in words, as Apple's firmware for the iPod classic (2.0.5)
 * does, from the core's own parameters: its endpoints, its memory and, right
 * after its reset, its FIFOs' start addresses, which Apple's takes for the
 * most words each may have. The first IN endpoint's is the largest, the others
 * share the rest. False, nothing written, if the FIFOs are of a fixed size or
 * one would be too small for a packet: the configuration's sizes are used
 * then. */
static bool usb_dw_set_hw_fifos(void)
{
    const uint32_t ghwcfg1 = DWC_GHWCFG1;
    const uint32_t ghwcfg2 = DWC_GHWCFG2;
    const uint32_t ghwcfg4 = DWC_GHWCFG4;
    const uint32_t packet = 512 / 4;
    const int eps = MIN((ghwcfg2 >> 10) & 0xf, 8);
    const int control_eps = (ghwcfg4 >> 16) & 0xf;
    const int max_ins = (ghwcfg4 >> 26) & 0xf;
    uint32_t in[USB_DW_FIFOS - 2];
    int ins = 0, outs = 0;

    if (!(ghwcfg2 & (1 << 19)))
        return false; /* of a fixed size */

    for (int ep = 1; ep < eps; ep++)
    {
        const int dir = (ghwcfg1 >> (2 * ep)) & 3; /* 0: both, 1: IN, 2: OUT */
        ins += dir == 0 || dir == 1;
        outs += dir == 0 || dir == 2;
    }
    if (ins < 1 || ins > max_ins)
        return false;

    uint32_t left = DWC_GHWCFG3 >> 16;
    const uint32_t rx = MIN(4U * control_eps + 2U * outs + 0x110, DWC_GRXFSIZ);
    if (rx > left)
        return false;
    left -= rx;
    const uint32_t ep0 = MIN(MIN(0x20, DWC_TX0FSIZ & 0xffff), left);
    left -= ep0;
    const uint32_t most = DWC_DIEPTXF(0) & 0xffff;
    in[0] = MIN(MIN(0x200, left), most);
    left -= in[0];
    const uint32_t share = MIN(left / MAX(ins - 1, 1), most);
    for (int i = 1; i < ins; i++)
    {
        in[i] = i < ins - 1 ? share : MIN(left, most);
        left -= in[i];
    }

    if (rx < 2 * packet || ep0 < 64 / 4)
        return false;
    for (int i = 0; i < ins; i++)
        if (in[i] < packet)
            return false;

    uint32_t start = rx + ep0;
    DWC_GRXFSIZ = rx;
    DWC_TX0FSIZ = (ep0 << 16) | rx;
    for (int i = 0; i < ins; i++)
    {
        DWC_DIEPTXF(i) = (in[i] << 16) | start;
        start += in[i];
    }
    n_ptxfifos = ins;

    counters.fifos[0] = rx;
    counters.fifos[1] = ep0;
    for (int i = 0; i < ins; i++)
        counters.fifos[2 + i] = in[i];
    return true;
}
#endif

static void usb_dw_set_fifos(void)
{
    const struct usb_dw_config *c = &usb_dw_config;

#ifdef USB_DW_FIFOS_FROM_HW
    if (usb_dw_set_hw_fifos())
        return;
#endif
    DWC_GRXFSIZ = c->rx_fifosz;
#ifdef USB_DW_SHARED_FIFO
    DWC_GNPTXFSIZ = (c->nptx_fifosz << 16) | c->rx_fifosz;
#else
    DWC_TX0FSIZ = (c->nptx_fifosz << 16) | c->rx_fifosz;
#endif
    for (int i = 0; i < n_ptxfifos; i++)
        DWC_DIEPTXF(i) = (c->ptx_fifosz << 16) |
                        (c->nptx_fifosz + c->rx_fifosz + c->ptx_fifosz*i);
}

/* The whole core, its PHY clock on */
static void usb_dw_reset_core(void)
{
#ifdef USB_DW_PHY_STEPS
    usb_dw_target_phy_step(USB_DW_PHY_RESET);
#endif
#ifdef USB_DW_RESET_AT_EXIT
    /* off the bus, both lines low once the pull-up is off */
    DWC_DCTL = SDIS;
    BOUNDED_WAIT(!(DWC_HPRT & HPRT_LINES), USB_DW_RESET_WAIT_US);
#endif
    usb_dw_wait_for_ahb_idle(USB_DW_RESET_WAIT_US);
    DWC_GRSTCTL = CSRST;
    USB_DW_WAIT(!(DWC_GRSTCTL & CSRST), USB_DW_RESET_WAIT_US,
                USB_DW_WAIT_RESET);
    usb_dw_wait_for_ahb_idle(USB_DW_RESET_WAIT_US);
#ifdef USB_DW_RESET_AT_EXIT
    DWC_DCTL = SDIS; /* the reset may have cleared it */
    udelay(1000);
#endif
}

static void usb_dw_init(void)
{
    static bool initialized = false;
    const struct usb_dw_config *c = &usb_dw_config;

    if (!initialized)
    {
#if !defined(USB_DW_ARCH_SLAVE) && !defined(NO_UNCACHED_ADDR)
        ep0_buffer = USB_DW_UNCACHEDADDR(&_ep0_buffer[0]);
#else
        /* DMA is not used so we can operate on cached addresses */
        ep0_buffer = &_ep0_buffer[0];
#endif

        for (int ep = 0; ep < USB_NUM_ENDPOINTS; ep++)
            for (int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
                semaphore_init(&usb_dw_get_ep(ep, dir)->complete, 1, 0);

        initialized = true;
    }

    /* Disable IRQ during setup */
    usb_dw_target_disable_irq();

    /* a connection's first reset begins it: left set from the last
       connection, this counted that reset as one of a connection in use */
    bulk_done = false;
    reset_pending = false;
#ifdef USB_DW_SUSPEND
    suspend.on = false;
#endif

    /* Enable OTG clocks */
    usb_dw_target_enable_clocks();

    /* Enable PHY clocks */
    DWC_PCGCCTL = 0;

    if (!usb_dw_check_hw())
    {
        /* off the bus, its interrupt masked, until the next connection */
        DWC_DCTL = SDIS;
        return;
    }

    /* Configure PHY type (must be done before reset) */
#ifndef USB_DW_TURNAROUND
    /*
     * Turnaround time (in PHY clocks) = 4*AHB clocks + 1*PHY clock,
     * worst cases are:
     *  16-bit UTMI+: PHY=30MHz, AHB=30Mhz -> 5
     *  8-bit UTMI+:  PHY=60MHz, AHB=30MHz -> 9
     */
    int USB_DW_TURNAROUND = (c->phytype == DWC_PHYTYPE_UTMI_16) ? 5 : 9;
#endif
    uint32_t gusbcfg = c->phytype|TRDT(USB_DW_TURNAROUND)|USB_DW_TOUTCAL|USB_DW_FORCED_MODE;
    DWC_GUSBCFG = gusbcfg;

    udelay(100);
    usb_dw_reset_core();

    usb_dw_set_fifos();
    /*
     * According to p428 of the design guide, we need to ensure that
     * fifos are flushed before continuing.
     */
    usb_dw_flush_fifo(TXFFLSH|RXFFLSH, 0x10);

    /* Configure the core */
    DWC_GUSBCFG = gusbcfg;

    uint32_t gahbcfg = GINT;
#ifdef USB_DW_ARCH_SLAVE
#ifdef USB_DW_SHARED_FIFO
    if (c->use_ptxfifo_as_plain_buffer)
        gahbcfg |= PTXFELVL;
#endif
    if (c->disable_double_buffering)
        gahbcfg |= TXFELVL;
#else
    gahbcfg |= HBSTLEN(c->ahb_burst_len)|DMAEN;
#endif
    DWC_GAHBCFG = gahbcfg;

    DWC_DCFG = NZLSOHSK | USB_DW_DCFG_SPEED;
#ifdef USB_DW_SHARED_FIFO
    /* Set EP mismatch counter to the maximum */
    DWC_DCFG |= EPMISCNT(0x1f);
#endif

#if !defined(USB_DW_ARCH_SLAVE) && !defined(USB_DW_SHARED_FIFO)
    if (c->ahb_threshold)
        DWC_DTHRCTL = ARPEN|RXTHRLEN(c->ahb_threshold)|RXTHREN;
#endif

    /* Set up interrupts; AHB errors only to be counted (health.log), as
       their transfer would otherwise go by unseen */
    DWC_DOEPMSK = STUP|XFRC|AHBERR;
    DWC_DIEPMSK = TOC|XFRC|AHBERR;

    /* Unmask all available endpoints */
    DWC_DAINTMSK = 0xffffffff;
    usb_endpoints = DWC_DAINTMSK;

    uint32_t gintmsk = USBRST|ENUMDNE|IEPINT|OEPINT;
#ifdef USB_DW_SUSPEND
    gintmsk |= USBSUSP|WKUINT;
#endif
#ifdef USB_DW_ARCH_SLAVE
    gintmsk |= RXFLVL;
#endif
#ifdef USB_DW_SHARED_FIFO
    gintmsk |= EPMIS;
#endif
    DWC_GINTMSK = gintmsk;

    usb_dw_reset_endpoints();

    /* Soft disconnect */
    DWC_DCTL = SDIS;

    usb_dw_target_clear_irq();
    usb_dw_target_enable_irq();

    /* Soft reconnect */
    udelay(3000);
    DWC_DCTL &= ~SDIS;
#ifdef USB_DW_PHY_STEPS
    usb_dw_target_phy_step(USB_DW_PHY_ON_BUS);
#endif
}

static void usb_dw_exit(void)
{
#if defined(USB_DW_RESET_AT_EXIT) || defined(USB_DW_SUSPEND)
    usb_dw_target_disable_irq();
    DWC_PCGCCTL = 0; /* the boot or a silent bus may have left it stopped */
    udelay(800);
#endif
#ifdef USB_DW_SUSPEND
    suspend.on = false;
#endif

    /* Soft disconnect */
    DWC_DCTL = SDIS;
    udelay(10);
#ifdef USB_DW_PHY_STEPS
    usb_dw_target_phy_step(USB_DW_PHY_OFF_BUS);
#endif

#ifdef USB_DW_RESET_AT_EXIT
    DWC_GINTMSK = 0;
    DWC_GAHBCFG &= ~GINT;
    usb_dw_reset_core();
#endif

    DWC_PCGCCTL = 1; /* Stop Phy clock */

    /* Disable IRQs */
    usb_dw_target_disable_irq();

    /* Disable clocks */
    usb_dw_target_disable_clocks();
}


/*
 * API functions
 */

/* Cancel transfers on configured EPs */
void usb_drv_cancel_all_transfers()
{
    usb_dw_target_disable_irq();
    usb_dw_run_phy_clock();
    for (int ep = 1; ep < USB_NUM_ENDPOINTS; ep++)
        for (int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
            if (usb_endpoints & (1 << (ep + USB_DW_DIR_OFF(dir))))
                if (usb_dw_get_ep(ep, dir)->active)
                {
                    //usb_dw_flush_endpoint(ep, dir);
                    usb_dw_abort_endpoint(ep, dir);
                    DWC_EPCTL(ep, dir) |= SETD0PIDEF;
                }
    usb_dw_target_enable_irq();
}

/* A transfer of the endpoint dropped, as if never started, its completion
   never told; the data toggle and a halt kept (Bulk-Only Mass Storage
   Reset, usb_storage.c). The endpoint can take the next at once. */
void usb_drv_reset_endpoint(int endpoint, bool send)
{
    const int ep = EP_NUM(endpoint);
    const enum usb_dw_epdir dir = send ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT;
    if (!ep || !(usb_endpoints & (1 << (ep + USB_DW_DIR_OFF(dir)))))
        return;
    usb_dw_target_disable_irq();
    if (usb_dw_get_ep(ep, dir)->active)
        usb_dw_flush_endpoint(ep, dir);
    usb_dw_target_enable_irq();
}

bool usb_drv_receiving(int endpoint)
{
    return (DWC_DOEPCTL(EP_NUM(endpoint)) & EPENA) != 0;
}

bool usb_drv_stalled(int endpoint, bool in)
{
    return usb_dw_get_stall(EP_NUM(endpoint),
                    in ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT);
}

void usb_drv_stall(int endpoint, bool stall, bool in)
{
    usb_dw_target_disable_irq();
#ifdef USB_HALT_HOLDS_TRANSFER
    if (!usb_dw_bulk_halt(EP_NUM(endpoint),
                    in ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT, stall))
#endif
    usb_dw_set_stall(EP_NUM(endpoint),
                    in ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT, stall);
    usb_dw_target_enable_irq();
}

int usb_drv_port_speed(void)
{
    return ((DWC_DSTS & 0x6) == 0);
}

void usb_drv_set_test_mode(int mode)
{
    (void)mode;
    /* Ignore this for now */
}

void usb_attach(void)
{
}

void usb_drv_init(void)
{
    usb_dw_init();
}

void usb_drv_exit(void)
{
    usb_dw_exit();
}

#ifdef USB_LOOKS_FOR_ADAPTER
int usb_drv_lines(void)
{
    return (DWC_HPRT & HPRT_LINES) >> 10;
}
#endif

void INT_USB_FUNC(void)
{
    usb_dw_irq();
}

void usb_drv_ep_reset_alloc_ctx(struct usb_drv_ep_alloc_ctx* ctx)
{
    memset(ctx, 0, sizeof(*ctx));
}

bool usb_drv_ep_allocate(struct usb_drv_ep_alloc_ctx* ctx, int ep, int type, int max_packet_size)
{
    const uint8_t epnum = EP_NUM(ep);
    const uint8_t epdir = EP_DIR(ep);

    if(ep == EP_CONTROL)
    {
        return false;
    }

    enum usb_dw_epdir dwdir = epdir == DIR_IN ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT;
    if(!(usb_endpoints & (1 << (epnum + USB_DW_DIR_OFF(dwdir)))))
    {
        return false;
    }

    bool need_fifo = epdir == DIR_IN;
#ifdef USB_DW_SHARED_FIFO
    /* in shared fifo mode, only periodic endpoints need dedicated fifo */
    need_fifo &= type == USB_ENDPOINT_XFER_ISOC || type == USB_ENDPOINT_XFER_INT;
#endif
    if(!need_fifo)
    {
        goto ok;
    }

    for (int fnum = 1; fnum <= n_ptxfifos; fnum++)
    {
        if (~ctx->txfifo_usage & (1 << fnum))
        {
            ctx->txfifo_usage |= 1 << fnum;
            ctx->assigned_txfifos[epnum] = fnum;
            goto ok;
        }
    }

    return false;

ok:
    ctx->type[epnum][epdir] = type;
    ctx->max_packet_size[epnum][epdir] = max_packet_size;
    return true;
}

void usb_drv_ep_init(const struct usb_drv_ep_alloc_ctx* ctx, int ep)
{
    const int epnum = EP_NUM(ep);
    const int epdir_ = EP_DIR(ep);
    const int type = ctx->type[epnum][epdir_];

    enum usb_dw_epdir epdir = (epdir_ == DIR_IN) ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT;
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(EP_NUM(ep), epdir);

    int mps = ctx->max_packet_size[epnum][epdir_];
    if(mps == -1)
    {
        if(type == EPTYP_ISOCHRONOUS)
        {
            mps = usb_drv_port_speed() ? 1024 : 1023;
        }
        else
        {
            mps = usb_drv_port_speed() ? 512 : 64;
        }
    }

    usb_dw_target_disable_irq();
    usb_dw_configure_ep(ctx, epnum, epdir, type, mps);
    usb_dw_target_enable_irq();

    dw_ep->active = true;
}

void usb_drv_ep_deinit(const struct usb_drv_ep_alloc_ctx* ctx, int ep)
{
    (void)ctx;
    enum usb_dw_epdir epdir = (EP_DIR(ep) == DIR_IN) ? USB_DW_EPDIR_IN : USB_DW_EPDIR_OUT;
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(EP_NUM(ep), epdir);

    usb_dw_target_disable_irq();
    usb_dw_unconfigure_ep(EP_NUM(ep), epdir);
    usb_dw_target_enable_irq();

    dw_ep->active = false;
}

int usb_drv_recv_nonblocking(int endpoint, void* ptr, int length)
{
    int rc;

    usb_dw_target_disable_irq();
    rc = usb_dw_transfer(EP_NUM(endpoint), USB_DW_EPDIR_OUT, ptr, length);
    usb_dw_target_enable_irq();
    return rc;
}

int usb_drv_send_nonblocking(int endpoint, void *ptr, int length)
{
    int rc;

    usb_dw_target_disable_irq();
    rc = usb_dw_transfer(EP_NUM(endpoint), USB_DW_EPDIR_IN, ptr, length);
    usb_dw_target_enable_irq();
    return rc;
}

int usb_drv_send(int endpoint, void *ptr, int length)
{
    int epnum = EP_NUM(endpoint);
    struct usb_dw_ep* dw_ep = usb_dw_get_ep(epnum, USB_DW_EPDIR_IN);

    semaphore_wait(&dw_ep->complete, 0);

    int rc = usb_drv_send_nonblocking(endpoint, ptr, length);
    if (rc < 0)
        return rc;

    if (semaphore_wait(&dw_ep->complete, HZ) == OBJ_WAIT_TIMEDOUT)
    {
        usb_dw_target_disable_irq();
        usb_dw_abort_endpoint(epnum, USB_DW_EPDIR_IN);
        usb_dw_target_enable_irq();
    }

    return dw_ep->status;
}

int usb_drv_get_frame_number(void)
{
    /*
     * SOFFN is a 14-bit microframe number for high-speed hosts and
     * a plain frame number for full-speed hosts.
     */
    if (usb_drv_port_speed())
        return (DWC_DSTS >> 11) & 0x7FF;
    else
        return (DWC_DSTS >> 8) & 0x3FFF;
}

static bool handle_set_address(struct usb_ctrlrequest *req)
{
    address_status = false;
    if(!usb_drv_is_set_address(req))
        return false;

    const uint8_t address = req->wValue & 0x7f;
    address_status = true;
    /* Already in the IRQ handler: avoid the public IRQ-mask wrappers. */
    for(int ep = 1; ep < USB_NUM_ENDPOINTS; ep++)
        for(int dir = 0; dir < USB_DW_NUM_DIRS; dir++)
            if((usb_endpoints & (1 << (ep + USB_DW_DIR_OFF(dir)))) &&
               usb_dw_get_ep(ep, dir)->active) {
                usb_dw_abort_endpoint(ep, dir);
                DWC_EPCTL(ep, dir) |= SETD0PIDEF;
            }
    usb_dw_set_address(address);
    usb_dw_transfer(0, USB_DW_EPDIR_IN, NULL, 0);
    usb_core_notify_set_address(address);
    return true;
}
