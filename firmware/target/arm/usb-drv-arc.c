/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Driver for ARC USBOTG Device Controller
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

#include "system.h"
#include "config.h"
#include "string.h"
#include "usb_ch9.h"
#include "usb_core.h"
#include "kernel.h"
#include "panic.h"
#include "usb_drv.h"
#include "restart_mark.h"
#include "bounded_wait.h"

/*#define LOGF_ENABLE*/
#include "logf.h"

/* USB device mode registers (Little Endian) */

#define REG_ID               (*(volatile unsigned int *)(USB_BASE+0x000))
#define REG_HWGENERAL        (*(volatile unsigned int *)(USB_BASE+0x004))
#define REG_HWHOST           (*(volatile unsigned int *)(USB_BASE+0x008))
#define REG_HWDEVICE         (*(volatile unsigned int *)(USB_BASE+0x00c))
#define REG_TXBUF            (*(volatile unsigned int *)(USB_BASE+0x010))
#define REG_RXBUF            (*(volatile unsigned int *)(USB_BASE+0x014))
#define REG_CAPLENGTH        (*(volatile unsigned char*)(USB_BASE+0x100))
#define REG_DCIVERSION       (*(volatile unsigned int *)(USB_BASE+0x120))
#define REG_DCCPARAMS        (*(volatile unsigned int *)(USB_BASE+0x124))
#define REG_USBCMD           (*(volatile unsigned int *)(USB_BASE+0x140))
#define REG_USBSTS           (*(volatile unsigned int *)(USB_BASE+0x144))
#define REG_USBINTR          (*(volatile unsigned int *)(USB_BASE+0x148))
#define REG_FRINDEX          (*(volatile unsigned int *)(USB_BASE+0x14c))
#define REG_DEVICEADDR       (*(volatile unsigned int *)(USB_BASE+0x154))
#define REG_ENDPOINTLISTADDR (*(volatile unsigned int *)(USB_BASE+0x158))
#define REG_BURSTSIZE        (*(volatile unsigned int *)(USB_BASE+0x160))
#define REG_ULPI             (*(volatile unsigned int *)(USB_BASE+0x170))
#define REG_CONFIGFLAG       (*(volatile unsigned int *)(USB_BASE+0x180))
#define REG_PORTSC1          (*(volatile unsigned int *)(USB_BASE+0x184))
#define REG_OTGSC            (*(volatile unsigned int *)(USB_BASE+0x1a4))
#define REG_USBMODE          (*(volatile unsigned int *)(USB_BASE+0x1a8))
#define REG_ENDPTSETUPSTAT   (*(volatile unsigned int *)(USB_BASE+0x1ac))
#define REG_ENDPTPRIME       (*(volatile unsigned int *)(USB_BASE+0x1b0))
#define REG_ENDPTFLUSH       (*(volatile unsigned int *)(USB_BASE+0x1b4))
#define REG_ENDPTSTATUS      (*(volatile unsigned int *)(USB_BASE+0x1b8))
#define REG_ENDPTCOMPLETE    (*(volatile unsigned int *)(USB_BASE+0x1bc))
#define REG_ENDPTCTRL0       (*(volatile unsigned int *)(USB_BASE+0x1c0))
#define REG_ENDPTCTRL1       (*(volatile unsigned int *)(USB_BASE+0x1c4))
#define REG_ENDPTCTRL2       (*(volatile unsigned int *)(USB_BASE+0x1c8))
#define REG_ENDPTCTRL(_x_)   (*(volatile unsigned int *)(USB_BASE+0x1c0+4*(_x_)))

/* Frame Index Register Bit Masks */
#define USB_FRINDEX_MASKS                      (0x3fff)

/* USB CMD  Register Bit Masks */
#define USBCMD_RUN                            (0x00000001)
#define USBCMD_CTRL_RESET                     (0x00000002)
#define USBCMD_PERIODIC_SCHEDULE_EN           (0x00000010)
#define USBCMD_ASYNC_SCHEDULE_EN              (0x00000020)
#define USBCMD_INT_AA_DOORBELL                (0x00000040)
#define USBCMD_ASP                            (0x00000300)
#define USBCMD_ASYNC_SCH_PARK_EN              (0x00000800)
#define USBCMD_SUTW                           (0x00002000)
#define USBCMD_ATDTW                          (0x00004000)
#define USBCMD_ITC                            (0x00FF0000)

/* bit 15,3,2 are frame list size */
#define USBCMD_FRAME_SIZE_1024                (0x00000000)
#define USBCMD_FRAME_SIZE_512                 (0x00000004)
#define USBCMD_FRAME_SIZE_256                 (0x00000008)
#define USBCMD_FRAME_SIZE_128                 (0x0000000C)
#define USBCMD_FRAME_SIZE_64                  (0x00008000)
#define USBCMD_FRAME_SIZE_32                  (0x00008004)
#define USBCMD_FRAME_SIZE_16                  (0x00008008)
#define USBCMD_FRAME_SIZE_8                   (0x0000800C)

/* bit 9-8 are async schedule park mode count */
#define USBCMD_ASP_00                         (0x00000000)
#define USBCMD_ASP_01                         (0x00000100)
#define USBCMD_ASP_10                         (0x00000200)
#define USBCMD_ASP_11                         (0x00000300)
#define USBCMD_ASP_BIT_POS                    (8)

/* bit 23-16 are interrupt threshold control */
#define USBCMD_ITC_NO_THRESHOLD               (0x00000000)
#define USBCMD_ITC_1_MICRO_FRM                (0x00010000)
#define USBCMD_ITC_2_MICRO_FRM                (0x00020000)
#define USBCMD_ITC_4_MICRO_FRM                (0x00040000)
#define USBCMD_ITC_8_MICRO_FRM                (0x00080000)
#define USBCMD_ITC_16_MICRO_FRM               (0x00100000)
#define USBCMD_ITC_32_MICRO_FRM               (0x00200000)
#define USBCMD_ITC_64_MICRO_FRM               (0x00400000)
#define USBCMD_ITC_BIT_POS                    (16)

/* USB STS Register Bit Masks */
#define USBSTS_INT                            (0x00000001)
#define USBSTS_ERR                            (0x00000002)
#define USBSTS_PORT_CHANGE                    (0x00000004)
#define USBSTS_FRM_LST_ROLL                   (0x00000008)
#define USBSTS_SYS_ERR                        (0x00000010) /* not used */
#define USBSTS_IAA                            (0x00000020)
#define USBSTS_RESET                          (0x00000040)
#define USBSTS_SOF                            (0x00000080)
#define USBSTS_SUSPEND                        (0x00000100)
#define USBSTS_HC_HALTED                      (0x00001000)
#define USBSTS_RCL                            (0x00002000)
#define USBSTS_PERIODIC_SCHEDULE              (0x00004000)
#define USBSTS_ASYNC_SCHEDULE                 (0x00008000)

/* USB INTR Register Bit Masks */
#define USBINTR_INT_EN                        (0x00000001)
#define USBINTR_ERR_INT_EN                    (0x00000002)
#define USBINTR_PTC_DETECT_EN                 (0x00000004)
#define USBINTR_FRM_LST_ROLL_EN               (0x00000008)
#define USBINTR_SYS_ERR_EN                    (0x00000010)
#define USBINTR_ASYN_ADV_EN                   (0x00000020)
#define USBINTR_RESET_EN                      (0x00000040)
#define USBINTR_SOF_EN                        (0x00000080)
#define USBINTR_DEVICE_SUSPEND                (0x00000100)

/* ULPI Register Bit Masks */
#define ULPI_ULPIWU                           (0x80000000)
#define ULPI_ULPIRUN                          (0x40000000)
#define ULPI_ULPIRW                           (0x20000000)
#define ULPI_ULPISS                           (0x08000000)
#define ULPI_ULPIPORT                         (0x07000000)
#define ULPI_ULPIADDR                         (0x00FF0000)
#define ULPI_ULPIDATRD                        (0x0000FF00)
#define ULPI_ULPIDATWR                        (0x000000FF)

/* Device Address bit masks */
#define USBDEVICEADDRESS_MASK                 (0xFE000000)
#define USBDEVICEADDRESS_BIT_POS              (25)

/* endpoint list address bit masks */
#define USB_EP_LIST_ADDRESS_MASK               (0xfffff800)

/* PORTSCX  Register Bit Masks */
#define PORTSCX_CURRENT_CONNECT_STATUS         (0x00000001)
#define PORTSCX_CONNECT_STATUS_CHANGE          (0x00000002)
#define PORTSCX_PORT_ENABLE                    (0x00000004)
#define PORTSCX_PORT_EN_DIS_CHANGE             (0x00000008)
#define PORTSCX_OVER_CURRENT_ACT               (0x00000010)
#define PORTSCX_OVER_CURRENT_CHG               (0x00000020)
#define PORTSCX_PORT_FORCE_RESUME              (0x00000040)
#define PORTSCX_PORT_SUSPEND                   (0x00000080)
#define PORTSCX_PORT_RESET                     (0x00000100)
#define PORTSCX_LINE_STATUS_BITS               (0x00000C00)
#define PORTSCX_PORT_POWER                     (0x00001000)
#define PORTSCX_PORT_INDICTOR_CTRL             (0x0000C000)
#define PORTSCX_PORT_TEST_CTRL                 (0x000F0000)
#define PORTSCX_WAKE_ON_CONNECT_EN             (0x00100000)
#define PORTSCX_WAKE_ON_CONNECT_DIS            (0x00200000)
#define PORTSCX_WAKE_ON_OVER_CURRENT           (0x00400000)
#define PORTSCX_PHY_LOW_POWER_SPD              (0x00800000)
#define PORTSCX_PORT_FORCE_FULL_SPEED          (0x01000000)
#define PORTSCX_PORT_SPEED_MASK                (0x0C000000)
#define PORTSCX_PORT_WIDTH                     (0x10000000)
#define PORTSCX_PHY_TYPE_SEL                   (0xC0000000)

/* bit 11-10 are line status */
#define PORTSCX_LINE_STATUS_SE0                (0x00000000)
#define PORTSCX_LINE_STATUS_JSTATE             (0x00000400)
#define PORTSCX_LINE_STATUS_KSTATE             (0x00000800)
#define PORTSCX_LINE_STATUS_UNDEF              (0x00000C00)
#define PORTSCX_LINE_STATUS_BIT_POS            (10)

/* bit 15-14 are port indicator control */
#define PORTSCX_PIC_OFF                        (0x00000000)
#define PORTSCX_PIC_AMBER                      (0x00004000)
#define PORTSCX_PIC_GREEN                      (0x00008000)
#define PORTSCX_PIC_UNDEF                      (0x0000C000)
#define PORTSCX_PIC_BIT_POS                    (14)

/* bit 19-16 are port test control */
#define PORTSCX_PTC_DISABLE                    (0x00000000)
#define PORTSCX_PTC_JSTATE                     (0x00010000)
#define PORTSCX_PTC_KSTATE                     (0x00020000)
#define PORTSCX_PTC_SE0NAK                     (0x00030000)
#define PORTSCX_PTC_PACKET                     (0x00040000)
#define PORTSCX_PTC_FORCE_EN                   (0x00050000)
#define PORTSCX_PTC_BIT_POS                    (16)

/* bit 27-26 are port speed */
#define PORTSCX_PORT_SPEED_FULL                (0x00000000)
#define PORTSCX_PORT_SPEED_LOW                 (0x04000000)
#define PORTSCX_PORT_SPEED_HIGH                (0x08000000)
#define PORTSCX_PORT_SPEED_UNDEF               (0x0C000000)
#define PORTSCX_SPEED_BIT_POS                  (26)

/* bit 28 is parallel transceiver width for UTMI interface */
#define PORTSCX_PTW                            (0x10000000)
#define PORTSCX_PTW_8BIT                       (0x00000000)
#define PORTSCX_PTW_16BIT                      (0x10000000)

/* bit 31-30 are port transceiver select */
#define PORTSCX_PTS_UTMI                       (0x00000000)
#define PORTSCX_PTS_CLASSIC                    (0x40000000)
#define PORTSCX_PTS_ULPI                       (0x80000000)
#define PORTSCX_PTS_FSLS                       (0xC0000000)
#define PORTSCX_PTS_BIT_POS                    (30)

/* USB MODE Register Bit Masks */
#define USBMODE_CTRL_MODE_IDLE                (0x00000000)
#define USBMODE_CTRL_MODE_DEVICE              (0x00000002)
#define USBMODE_CTRL_MODE_HOST                (0x00000003)
#define USBMODE_CTRL_MODE_RSV                 (0x00000001)
#define USBMODE_SETUP_LOCK_OFF                (0x00000008)
#define USBMODE_STREAM_DISABLE                (0x00000010)

/* Endpoint Flush Register */
#define EPFLUSH_TX_OFFSET                      (0x00010000)
#define EPFLUSH_RX_OFFSET                      (0x00000000)
/* the endpoints' IN half of ENDPTPRIME, ENDPTFLUSH and ENDPTSTATUS */
#define ENDPTS_IN                              (0xffff0000)

/* Endpoint Setup Status bit masks */
#define EPSETUP_STATUS_MASK                   (0x0000003F)
#define EPSETUP_STATUS_EP0                    (0x00000001)

/* ENDPOINTCTRLx  Register Bit Masks */
#define EPCTRL_TX_ENABLE                       (0x00800000)
#define EPCTRL_TX_DATA_TOGGLE_RST              (0x00400000)    /* Not EP0 */
#define EPCTRL_TX_DATA_TOGGLE_INH              (0x00200000)    /* Not EP0 */
#define EPCTRL_TX_TYPE                         (0x000C0000)
#define EPCTRL_TX_DATA_SOURCE                  (0x00020000)    /* Not EP0 */
#define EPCTRL_TX_EP_STALL                     (0x00010000)
#define EPCTRL_RX_ENABLE                       (0x00000080)
#define EPCTRL_RX_DATA_TOGGLE_RST              (0x00000040)    /* Not EP0 */
#define EPCTRL_RX_DATA_TOGGLE_INH              (0x00000020)    /* Not EP0 */
#define EPCTRL_RX_TYPE                         (0x0000000C)
#define EPCTRL_RX_DATA_SINK                    (0x00000002)    /* Not EP0 */
#define EPCTRL_RX_EP_STALL                     (0x00000001)

/* bit 19-18 and 3-2 are endpoint type */
#define EPCTRL_TX_EP_TYPE_SHIFT                (18)
#define EPCTRL_RX_EP_TYPE_SHIFT                (2)

/* pri_ctrl Register Bit Masks */
#define PRI_CTRL_PRI_LVL1                      (0x0000000C)
#define PRI_CTRL_PRI_LVL0                      (0x00000003)

/* si_ctrl Register Bit Masks */
#define SI_CTRL_ERR_DISABLE                    (0x00000010)
#define SI_CTRL_IDRC_DISABLE                   (0x00000008)
#define SI_CTRL_RD_SAFE_EN                     (0x00000004)
#define SI_CTRL_RD_PREFETCH_DISABLE            (0x00000002)
#define SI_CTRL_RD_PREFEFETCH_VAL              (0x00000001)

/* control Register Bit Masks */
#define USB_CTRL_IOENB                         (0x00000004)
#define USB_CTRL_ULPI_INT0EN                   (0x00000001)

/* OTGSC Register Bit Masks */
#define OTGSC_B_SESSION_VALID                  (0x00000800)
#define OTGSC_A_VBUS_VALID                     (0x00000200)
#define OTGSC_B_SESSION_END_INT                (0x00100000) /* W1C */
#define OTGSC_INTS                             (0x007f0000) /* W1C */
#define OTGSC_B_SESSION_END_INT_EN             (0x10000000)

#define QH_MULT_POS                            (30)
#define QH_ZLT_SEL                             (0x20000000)
#define QH_MAX_PKT_LEN_POS                     (16)
#define QH_IOS                                 (0x00008000)
#define QH_NEXT_TERMINATE                      (0x00000001)
#define QH_IOC                                 (0x00008000)
#define QH_MULTO                               (0x00000C00)
#define QH_STATUS_HALT                         (0x00000040)
#define QH_STATUS_ACTIVE                       (0x00000080)
#define EP_QUEUE_CURRENT_OFFSET_MASK         (0x00000FFF)
#define EP_QUEUE_HEAD_NEXT_POINTER_MASK      (0xFFFFFFE0)
#define EP_QUEUE_FRINDEX_MASK                (0x000007FF)
#define EP_MAX_LENGTH_TRANSFER               (0x4000)

#define DTD_NEXT_TERMINATE                   (0x00000001)
#define DTD_IOC                              (0x00008000)
#define DTD_MULTO_1                          (0x00000400) /* ISO: 1 packet */
#define DTD_STATUS_ACTIVE                    (0x00000080)
#define DTD_STATUS_HALTED                    (0x00000040)
#define DTD_STATUS_DATA_BUFF_ERR             (0x00000020)
#define DTD_STATUS_TRANSACTION_ERR           (0x00000008)
#define DTD_RESERVED_FIELDS                  (0x80007300)
#define DTD_ADDR_MASK                        (0xFFFFFFE0)
#define DTD_PACKET_SIZE                      (0x7FFF0000)
#define DTD_LENGTH_BIT_POS                   (16)
#define DTD_ERROR_MASK                       (DTD_STATUS_HALTED | \
                                               DTD_STATUS_DATA_BUFF_ERR | \
                                               DTD_STATUS_TRANSACTION_ERR)

#define DTD_RESERVED_LENGTH_MASK             0x0001ffff
#define DTD_RESERVED_IN_USE                  0x80000000
#define DTD_RESERVED_PIPE_MASK               0x0ff00000
#define DTD_RESERVED_PIPE_OFFSET             20
/*-------------------------------------------------------------------------*/

/* 4 transfer descriptors per endpoint allow 64k transfers, which is the usual MSC
   transfer size, so it seems like a good size */
#define NUM_TDS_PER_EP 4

struct usb_drv_ep_spec usb_drv_ep_specs[USB_NUM_ENDPOINTS]; /* filled in usb_drv_startup */
uint8_t usb_drv_ep_specs_flags = USB_ENDPOINT_SPEC_FORCE_IO_TYPE_MATCH;

/* manual: 32.13.2 Endpoint Transfer Descriptor (dTD) */
struct transfer_descriptor {
    unsigned int next_td_ptr;           /* Next TD pointer(31-5), T(0) set
                                           indicate invalid */
    unsigned int size_ioc_sts;          /* Total bytes (30-16), IOC (15),
                                           MultO(11-10), STS (7-0)  */
    unsigned int buff_ptr0;             /* Buffer pointer Page 0 */
    unsigned int buff_ptr1;             /* Buffer pointer Page 1 */
    unsigned int buff_ptr2;             /* Buffer pointer Page 2 */
    unsigned int buff_ptr3;             /* Buffer pointer Page 3 */
    unsigned int buff_ptr4;             /* Buffer pointer Page 4 */
    unsigned int reserved;
} __attribute__ ((packed));

static struct transfer_descriptor td_array[USB_NUM_ENDPOINTS*2*NUM_TDS_PER_EP]
    USB_DEVBSS_ATTR __attribute__((aligned(32)));

/* manual: 32.13.1 Endpoint Queue Head (dQH) */
struct queue_head {
    unsigned int max_pkt_length;    /* Mult(31-30) , Zlt(29) , Max Pkt len
                                       and IOS(15) */
    unsigned int curr_dtd_ptr;      /* Current dTD Pointer(31-5) */
    struct transfer_descriptor dtd; /* dTD overlay */
    unsigned int setup_buffer[2];   /* Setup data 8 bytes */
    unsigned int reserved;          /* for software use, pointer to the first TD */
    unsigned int status;            /* for software use, status of chain in progress */
    unsigned int length;            /* for software use, transfered bytes of chain in progress */
    unsigned int wait;              /* for softwate use, indicates if the transfer is blocking */
} __attribute__((packed));

static struct queue_head qh_array[USB_NUM_ENDPOINTS*2]
    USB_QHARRAY_ATTR;

static int pending_device_address = -1;

/* written in the interrupt, or in a thread with interrupts off or the
   controller stopped or silent */
static struct usb_drv_counters counters;
static long done_tick; /* the last completion's */
static bool bulk_done; /* a transfer other than control since the last bus reset */
/* A bus reset after such transfers, counted only once a transfer other than
   control is done after it: the connection went on after it. Pulling the
   cable can look like a reset to the controller, which runs on until the
   iPod sees the power gone, USB_PIN_STEADY later: counted at once, that made
   one at the end of every clean connection */
static bool reset_pending;

/* this connection's; counters.last once it ends */
static struct usb_drv_connection connection;

const struct usb_drv_counters *usb_drv_get_counters(void)
{
    return &counters;
}

static struct semaphore transfer_completion_signal[USB_NUM_ENDPOINTS*2]
    SHAREDBSS_ATTR;

static const unsigned int pipe2mask[USB_NUM_ENDPOINTS*2] = {
    0x01, 0x010000,
    0x02, 0x020000,
    0x04, 0x040000,
#if USB_NUM_ENDPOINTS > 3
    0x08, 0x080000,
#endif
#if USB_NUM_ENDPOINTS > 4
    0x10, 0x100000,
#endif
};

/*-------------------------------------------------------------------------*/
static void transfer_completed(void);
static void setup_received(void);
static void setup_taken(void);
#ifdef USB_WORK_IN_THREAD
static void take_setup(void);
static void work_thread(void);
#endif
static void sof_received(void);
static int prime_transfer(int ep_num, void* ptr, int len, bool send, bool wait);
static void prepare_td(struct transfer_descriptor* td,
        struct transfer_descriptor* previous_td, void *ptr, int len,int pipe);
static void bus_reset(void);
static void cancel_all(const char *why);
#ifdef USB_ERROR_ENDS_TRANSFER
static void fail_transfers(void);
#endif
#ifdef USB_IDLE_REPRIMES
static void idle_second(void);
#endif
static void init_control_queue_heads(void);
/*-------------------------------------------------------------------------*/
static bool address_status;
static bool handle_set_address(struct usb_ctrlrequest *req);

/* SET_ADDRESS status belongs to this driver, not the core EP0 machine. */
static void complete_transfer(int ep, int dir, int status, int length)
{
    if(ep == EP_CONTROL && address_status)
        return;
    usb_core_transfer_complete(ep, dir, status, length);
}

#ifdef USB_WORK_IN_THREAD
/* As Apple's firmware does with its USB task, a thread does the interrupts'
   work while a bulk endpoint, the disk's, is in use: the interrupt takes a
   SETUP and handles a bus reset, and leaves WORK_INTS off until the thread
   finds nothing more to do. Otherwise, or with the USB DAC's sound too, all is
   done in the interrupt: a thread here waits until decoding gives the CPU up,
   and the sound's next packet has to be primed within a millisecond.
   Changed with interrupts off. */
#define WORK_INTS (USBINTR_ERR_INT_EN | USBINTR_PTC_DETECT_EN | \
                   USBINTR_DEVICE_SUSPEND) /* the same bits in USBSTS */
static struct
{
    unsigned int bulk;  /* the bulk pipes in use, of pipe2mask[] */
    unsigned int sound; /* the isochronous ones */
    bool pending;       /* the thread has work, and WORK_INTS are off */
    bool transfers;     /* USBSTS_INT acknowledged since it last looked */
    bool setup;         /* a SETUP taken and not handled */
} work;
static struct semaphore work_wake;
static long work_stack[DEFAULT_STACK_SIZE/sizeof(long)];

static bool thread_works(void)
{
    return work.bulk && !work.sound;
}
#endif

static void usb_drv_ints_off(void)
{
    const int oldlevel = disable_irq_save();
    REG_USBINTR = 0;
#ifdef USB_WORK_IN_THREAD
    work.pending = work.transfers = work.setup = false;
    work.bulk = work.sound = 0;
#endif
    restore_irq(oldlevel);
}

static void usb_drv_stop(void)
{
    /* disable interrupts */
    usb_drv_ints_off();
    /* stop usb controller (disconnect) */
    REG_USBCMD &= ~USBCMD_RUN;
}

/* The controller's own waits, at most: a flush is over once a packet under
   way ends (manual: ENDPTFLUSH), well under a millisecond even for a full
   speed isochronous one, and its reset ends by itself */
#define ARC_WAIT_US 100000
/* The PP502x's PHY, ready after the controller's reset: no time documented,
   none bounded by the ipodlinux code this follows */
#define ARC_PHY_WAIT_US 500000

static void release_waiters(void);

#ifdef USB_SILENT_RECONNECT
/* no packet from the host for 3 ms, since silent_since; written in the
   interrupt */
static volatile bool silent;
static volatile long silent_since;

/* a suspend or a port change: PORTSC1 tells whether it is silent now */
static void silence_changed(unsigned int status)
{
    const bool now = REG_PORTSC1 & PORTSCX_PORT_SUSPEND;
    if (now && (!silent || (status & USBSTS_SUSPEND)))
        silent_since = current_tick;
    silent = now;
}

bool usb_drv_silent_for(long ticks)
{
    const int oldlevel = disable_irq_save();
    const bool is = silent && !TIME_BEFORE(current_tick, silent_since + ticks)
                    && (REG_PORTSC1 & PORTSCX_PORT_SUSPEND);
    restore_irq(oldlevel);
    return is;
}

void usb_drv_note_silence(void)
{
    counters.silences++;
    counters.silent_portsc = REG_PORTSC1;
    counters.silent_prime = REG_ENDPTPRIME;
    counters.silent_status = REG_ENDPTSTATUS;
}
#endif

/* Since controller_given_up(), until usb_drv_init(): no wait for the
   controller (one under way in a thread ends with it), no transfer primed,
   no SOF interrupt enabled, and no SETUP, completion or SOF it reported
   passed on to the core; a bus reset it reported still is, its teardown.
   RUN is set again only by usb_drv_init(). So a stuck one costs one bound
   in all, in its interrupt or a thread. Set with interrupts off, in the
   interrupt or a thread; volatile for a thread's wait it ends. */
static volatile bool given_up;

#ifdef USB_SILENT_RECONNECT
bool usb_drv_gave_up(void)
{
    return given_up;
}
#endif

void usb_drv_wait_given_up(const char *wait)
{
    const int oldlevel = disable_irq_save();
    counters.waits_given_up++;
    if (!counters.stuck.wait) {
        counters.stuck.wait = wait;
        counters.stuck.tick = current_tick;
    }
    restore_irq(oldlevel);
    restart_mark_flag(RESTART_F_USB_GAVE_UP, true);
}

/* before a wait's give-up stops the controller; interrupts off */
static void note_stuck(void)
{
    struct usb_drv_stuck *s = &counters.stuck;
    int pipe = 2;

    if (s->wait)
        return;
    s->registers = true;
    s->idle = current_tick - done_tick;
    s->status = REG_USBSTS;
    s->portsc = REG_PORTSC1;
    s->prime = REG_ENDPTPRIME;
    s->flush = REG_ENDPTFLUSH;
    s->ready = REG_ENDPTSTATUS;
    s->complete = REG_ENDPTCOMPLETE;
    for (int i = USB_NUM_ENDPOINTS*2 - 1; i >= 2; i--)
        if ((s->prime | s->ready) & pipe2mask[i])
            pipe = i;
    const struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];
    const struct queue_head *qh = &qh_array[pipe];
    s->pipe = pipe;
    s->td = (int)(qh->curr_dtd_ptr - (unsigned int)first)
            / (int)sizeof(*first);
    s->token = qh->dtd.size_ioc_sts;
    s->buffer = qh->dtd.buff_ptr0;
}

/* A wait for the controller given up: it is taken off the bus with its
   interrupt off, and the transfers' waiters are let go, until usb_drv_init().
   So it can't end a transfer its driver gave up, nor answer the host, which
   sees the iPod leave. The unplug's usb_enable(false) resets the block; with
   USB_SILENT_RECONNECT the USB thread does so with the cable in
   (usb_silence_look()). A second wait at its bound isn't counted. */
static void controller_given_up(const char *wait)
{
    const int oldlevel = disable_irq_save();
    const bool already = given_up;
    given_up = true;
    if (!already)
        note_stuck();
    usb_drv_stop();
    release_waiters();
    restore_irq(oldlevel);
    if (!already)
        usb_drv_wait_given_up(wait);
}

/* flushes the endpoints in mask. False, the controller given up with why as the
   reason, if that takes over ARC_WAIT_US */
static bool flush_endpoints(unsigned int mask, const char *why)
{
    if (given_up)
        return false;
    restart_mark_flag(RESTART_F_FLUSH_WAIT, true);
    REG_ENDPTFLUSH = mask;
    /* ended early by a give-up in the interrupt meanwhile */
    const bool ended = BOUNDED_WAIT(given_up || !(REG_ENDPTFLUSH & mask),
                                    ARC_WAIT_US);
    restart_mark_flag(RESTART_F_FLUSH_WAIT, false);
    if (given_up)
        return false;
    if (!ended)
        controller_given_up(why);
    return ended;
}

#ifdef USB_APPLE_POWER_ORDER
/* the PHY's bits at 0x70000028 that Apple's firmware clears at the stop. Bit 6,
   on a PP5020 only, is set as the interrupts start; its use isn't known */
#if CONFIG_CPU == PP5020
#define PHY_PP5020_RUN  0x40
#define PHY_STOP_BITS   (0x302 | PHY_PP5020_RUN)
#else
#define PHY_STOP_BITS   0x30a
#endif
#endif

#if CONFIG_CPU == PP5022 || CONFIG_CPU == PP5024 || defined(USB_PHY_TRIM_ALWAYS)
#define HAVE_PHY_TRIM
/* On a CPU which identifies as a PP5022, and on the 4G's PP5020, this must be
   done after USB is reset. False if the PHY wasn't ready after it */
static bool phy_trim(void)
{
    outl(inl(0x70000060) | 0xF, 0x70000060);
    outl(inl(0x70000028) | 0x10000, 0x70000028);
    outl(inl(0x70000028) & ~0x10000, 0x70000028);
    outl(inl(0x70000060) & ~0x20, 0x70000060);
    udelay(10);
    outl(inl(0x70000060) | 0x20, 0x70000060);
    udelay(10);
    outl((inl(0x70000060) & ~0xF) | 4, 0x70000060);
    udelay(10);
    outl(inl(0x70000060) & ~0x20, 0x70000060);
    udelay(10);
    outl(inl(0x70000060) & ~0xF, 0x70000060);
    udelay(10);
    outl(inl(0x70000060) | 0x20, 0x70000060);
    udelay(10);
    outl(inl(0x70000028) | 0x800, 0x70000028);
    outl(inl(0x70000028) & ~0x800, 0x70000028);
    return BOUNDED_WAIT(inl(0x70000028) & 0x80, ARC_PHY_WAIT_US);
}
#endif

/* false if the controller's reset didn't end or, without USB_PHY_TRIM_ALWAYS,
   its PHY wasn't ready after it */
static bool usb_drv_reset(void)
{
    int oldlevel = disable_irq_save();
    REG_USBCMD &= ~USBCMD_RUN;
    restore_irq(oldlevel);

#ifdef USB_PORTSCX_PHY_TYPE
    /* If a PHY type is specified, set it now */
    REG_PORTSC1 = (REG_PORTSC1 & ~PORTSCX_PHY_TYPE_SEL) | USB_PORTSCX_PHY_TYPE;
#endif
#ifdef USB_APPLE_POWER_ORDER
    REG_USBMODE = USBMODE_CTRL_MODE_IDLE;
#else
    sleep(HZ/20);
#endif
    REG_USBCMD |= USBCMD_CTRL_RESET;
    if (!BOUNDED_WAIT(!(REG_USBCMD & USBCMD_CTRL_RESET), ARC_WAIT_US))
        return false;

#ifdef USB_PHY_TRIM_ALWAYS
    /* only noted, and the start goes on, as in usb_power_up() for the same
       bit; Apple's firmware waits for it without a bound */
    if (!phy_trim())
        usb_drv_wait_given_up("the PHY after the reset");
#elif defined(HAVE_PHY_TRIM)
    if (!phy_trim())
        return false;
#endif
    return true;
}

#ifdef USB_SESSION_END_INT
/* the end of the cable's power: usb_drv_int() only acknowledges it, as Apple's
   firmware does */
static void set_session_end_int(bool on)
{
    REG_OTGSC = (REG_OTGSC & ~(OTGSC_INTS | OTGSC_B_SESSION_END_INT_EN))
                | (on ? OTGSC_B_SESSION_END_INT_EN : 0);
}
#endif

static void td_set_buf_ptr(struct transfer_descriptor* td, const void* ptr){
    td->buff_ptr0 = (unsigned int)ptr;
    td->buff_ptr1 = ((unsigned int)ptr & 0xfffff000) + 0x1000;
    td->buff_ptr2 = ((unsigned int)ptr & 0xfffff000) + 0x2000;
    td->buff_ptr3 = ((unsigned int)ptr & 0xfffff000) + 0x3000;
    td->buff_ptr4 = ((unsigned int)ptr & 0xfffff000) + 0x4000;
}

#ifdef USB_ONE_TD_PER_PRIME
/* A transfer in pieces: how many dTDs it has, 0 for none, and the next to
   prime. Changed with interrupts off, and stopped before every flush that ends
   a transfer, or the interrupt could prime another piece of it */
static struct { uint8_t count, next; } pieces[USB_NUM_ENDPOINTS*2];

/* before the prime: unlinks the dTDs, each with an interrupt of its own */
static void pieces_begin(int pipe, int count)
{
    struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];

    pieces[pipe].count = 0;
    if (pipe / 2 == EP_CONTROL || count < 2)
        return;
    for (int i = 0; i < count - 1; i++) {
        first[i].next_td_ptr = DTD_NEXT_TERMINATE;
        first[i].size_ioc_sts |= DTD_IOC;
    }
    pieces[pipe].count = count;
    pieces[pipe].next = 1;
}

/* links pipe's pieces again, as transfer_completed() walks the chain; false if
   it had none */
static bool pieces_stop(int pipe)
{
    struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];
    const int count = pieces[pipe].count;

    for (int i = 0; i < count - 1; i++)
        first[i].next_td_ptr = (unsigned int)&first[i + 1];
    pieces[pipe].count = 0;
    return count != 0;
}

static void pieces_stop_mask(unsigned int mask)
{
    const int oldlevel = disable_irq_save();
    for (int pipe = 0; pipe < USB_NUM_ENDPOINTS*2; pipe++)
        if (mask & pipe2mask[pipe])
            pieces_stop(pipe);
    restore_irq(oldlevel);
}

/* With interrupts off, as a piece of pipe's transfer ends: primes the next one,
   true while the transfer goes on. A piece that came short or failed ends the
   transfer */
static bool pieces_next(int pipe)
{
    struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];
    const int count = pieces[pipe].count;
    const int next = pieces[pipe].next;

    if (!count)
        return false;
    const unsigned int sts = first[next - 1].size_ioc_sts;
    if (sts & DTD_STATUS_ACTIVE)
        return true;
    if (next < count && !(sts & (DTD_ERROR_MASK | DTD_PACKET_SIZE))) {
        struct queue_head *qh = &qh_array[pipe];
        pieces[pipe].next = next + 1;
        qh->dtd.next_td_ptr = (unsigned int)&first[next];
        qh->dtd.size_ioc_sts &= ~(QH_STATUS_HALT | QH_STATUS_ACTIVE);
        /* not |=, which could prime again a pipe whose prime just ended */
        REG_ENDPTPRIME = pipe2mask[pipe];
        return true;
    }
    for (int i = next; i < count; i++)
        first[i].size_ioc_sts &= ~DTD_STATUS_ACTIVE;
    pieces_stop(pipe);
    return false;
}
#endif /* USB_ONE_TD_PER_PRIME */

/* since usb_drv_init(), a transfer to the host was still primed as its endpoint
   was let go or the controller stopped */
static bool stopped_sending;

bool usb_drv_stopped_sending(void)
{
    return stopped_sending;
}

/* Flushes what is primed in mask before its endpoints or RUN go off, as Apple's
   firmware does, and again while ENDPTSTATUS has it: a flush leaves an endpoint
   whose packet is under way. At the bound the controller is given up. */
static void unprime(unsigned int mask, const char *why)
{
    if (given_up)
        return;
#ifdef USB_ONE_TD_PER_PRIME
    pieces_stop_mask(mask);
#endif
    const unsigned int primed = (REG_ENDPTPRIME | REG_ENDPTSTATUS) & mask;
    if (!primed)
        return;
    if (primed & ENDPTS_IN)
        stopped_sending = true;
    if (!BOUNDED_WAIT(!flush_endpoints(primed, why)
                      || !((REG_ENDPTPRIME | REG_ENDPTSTATUS) & primed),
                      ARC_WAIT_US))
        controller_given_up(why);
}

#ifdef USB_NO_INT_THRESHOLD
/* USBCMD's interrupt threshold (USBCMD_ITC_*). With interrupts off, as RUN is
   in the same register and a give-up in the interrupt may clear it */
static void set_int_threshold(unsigned int itc)
{
    const int oldlevel = disable_irq_save();
    if (!given_up)
        REG_USBCMD = (REG_USBCMD & ~USBCMD_ITC) | itc;
    restore_irq(oldlevel);
}
#endif

/* One-time driver startup init */
void usb_drv_startup(void)
{
    /* Initialize all the signal objects once */
    int i;
    for(i=0;i<USB_NUM_ENDPOINTS*2;i++) {
        semaphore_init(&transfer_completion_signal[i], 1, 0);
    }
#ifdef USB_WORK_IN_THREAD
    semaphore_init(&work_wake, 1, 0);
    /* the highest priority: no thread it wakes with interrupts off may run
       before it waits */
    create_thread(work_thread, work_stack, sizeof(work_stack), 0, "usb driver"
                  IF_PRIO(, PRIORITY_REALTIME_1) IF_COP(, CPU));
#endif

    /* Fill the endpoint spec table */
    usb_drv_ep_specs[0].type[DIR_OUT] = USB_ENDPOINT_XFER_CONTROL;
    usb_drv_ep_specs[0].type[DIR_IN] = USB_ENDPOINT_XFER_CONTROL;
    for(int i = 1; i < USB_NUM_ENDPOINTS; i += 1) {
        usb_drv_ep_specs[i].type[DIR_OUT] = USB_ENDPOINT_TYPE_ANY;
        usb_drv_ep_specs[i].type[DIR_IN] = USB_ENDPOINT_TYPE_ANY;
    }
}

#ifdef LOGF_ENABLE
#define XFER_DIR_STR(dir) ((dir) ? "IN" : "OUT")
#define XFER_TYPE_STR(type) \
    ((type) == USB_ENDPOINT_XFER_CONTROL ? "CTRL" : \
     ((type) == USB_ENDPOINT_XFER_ISOC ? "ISOC" : \
      ((type) == USB_ENDPOINT_XFER_BULK ? "BULK" : \
       ((type) == USB_ENDPOINT_XFER_INT ? "INTR" : "INVL"))))
#endif

#ifdef USB_DISK_IN_FROM_TOP
/* An unused direction gets the type of the used one beside it, or that one's
   data toggle isn't defined (manual: 32.9.5.18, the caution) */
static unsigned int unused_partner_type(unsigned int ctrl, int ep_dir,
                                        int type)
{
    if (ep_dir == DIR_IN) {
        if (!(ctrl & EPCTRL_RX_ENABLE))
            ctrl = (ctrl & ~EPCTRL_RX_TYPE) | type << EPCTRL_RX_EP_TYPE_SHIFT;
    }
    else if (!(ctrl & EPCTRL_TX_ENABLE))
        ctrl = (ctrl & ~EPCTRL_TX_TYPE) | type << EPCTRL_TX_EP_TYPE_SHIFT;
    return ctrl;
}
#endif

static void init_endpoint(int ep, int type, int mps) {
    const int ep_num = EP_NUM(ep);
    const int ep_dir = EP_DIR(ep);

    logf("ep init: %d %s %s", ep_num, XFER_DIR_STR(ep_dir), XFER_TYPE_STR(type));

    struct queue_head* qh;
    unsigned int ctrl = REG_ENDPTCTRL(ep_num);
    if(ep_dir == DIR_IN) {
        ctrl &= ~EPCTRL_TX_TYPE;
        ctrl |= EPCTRL_TX_DATA_TOGGLE_RST | EPCTRL_TX_ENABLE | type << EPCTRL_TX_EP_TYPE_SHIFT;
        qh = &qh_array[ep_num * 2 + 1];
    } else {
        ctrl &= ~EPCTRL_RX_TYPE;
        ctrl |= EPCTRL_RX_DATA_TOGGLE_RST | EPCTRL_RX_ENABLE | type << EPCTRL_RX_EP_TYPE_SHIFT;
        qh = &qh_array[ep_num * 2];
    }
#ifdef USB_DISK_IN_FROM_TOP
    ctrl = unused_partner_type(ctrl, ep_dir, type);
#endif
    REG_ENDPTCTRL(ep_num) = ctrl;

    if(mps == -1) {
        if(type == USB_ENDPOINT_XFER_ISOC) {
            mps = 1024;
        } else {
            mps = usb_drv_port_speed() ? 512 : 64;
        }
    }
    if(type == USB_ENDPOINT_XFER_ISOC)
        /* FIXME: we can adjust the number of packets per frame, currently use one */
        qh->max_pkt_length = mps << QH_MAX_PKT_LEN_POS | QH_ZLT_SEL | 1 << QH_MULT_POS;
    else
        qh->max_pkt_length = mps << QH_MAX_PKT_LEN_POS | QH_ZLT_SEL;

    qh->dtd.next_td_ptr = QH_NEXT_TERMINATE;
}


/* manual: 32.14.1 Device Controller Initialization */
void usb_drv_init(void)
{
    /* a connection's first reset begins it: left set from the last
       connection, this counted that reset as one of a connection in use */
    bulk_done = false;
    reset_pending = false;
    given_up = false;
    stopped_sending = false;
#ifdef USB_WORK_IN_THREAD
    work.bulk = work.sound = 0;
#endif
    memset(&connection, 0, sizeof(connection));
#ifdef USB_SILENT_RECONNECT
    silent = false;
#endif
    /* USB core decides */
    if (!usb_drv_reset())
    {
        controller_given_up("the reset at the start");
        return;
    }

    REG_USBMODE = USBMODE_CTRL_MODE_DEVICE;

#ifdef USB_NO_HIGH_SPEED
    /* Force device to full speed */
    /* See 32.9.5.9.2 */
    REG_PORTSC1 |= PORTSCX_PORT_FORCE_FULL_SPEED;
#endif

    init_control_queue_heads();
    memset(td_array, 0, sizeof td_array);

    REG_ENDPOINTLISTADDR = (unsigned int)qh_array;
    REG_DEVICEADDR = 0;
#ifdef USB_SESSION_END_INT
    set_session_end_int(true);
#endif

    /* enable USB interrupts */
    REG_USBINTR =
        USBINTR_INT_EN |
        USBINTR_ERR_INT_EN |
        USBINTR_PTC_DETECT_EN |
#if defined(USB_NO_INT_THRESHOLD) || defined(USB_SILENT_RECONNECT)
        USBINTR_DEVICE_SUSPEND |
#endif
        USBINTR_RESET_EN;

#ifdef PHY_PP5020_RUN
    outl(inl(0x70000028) | PHY_PP5020_RUN, 0x70000028);
#endif

    usb_drv_int_enable(true);

    /* go go go */
    REG_USBCMD |= USBCMD_RUN;
#ifdef USB_NO_INT_THRESHOLD
    set_int_threshold(USBCMD_ITC_NO_THRESHOLD);
#endif

    logf("usb_drv_init() finished");
    logf("usb id %x", REG_ID);
    logf("usb dciversion %x", REG_DCIVERSION);
    logf("usb dccparams %x", REG_DCCPARAMS);

    /* now a bus reset will occur. see bus_reset() */

#ifndef USB_DISK_IN_FROM_TOP
    /* manual: 32.9.5.18 (Caution): Leaving an unconfigured endpoint control
     * will cause undefined behavior for the data pid tracking on the active
     * endpoint/direction. */
    for(int ep_num=1;ep_num<USB_NUM_ENDPOINTS;ep_num++) {
        init_endpoint(ep_num | USB_DIR_IN, USB_ENDPOINT_XFER_BULK, -1);
        init_endpoint(ep_num | USB_DIR_OUT, USB_ENDPOINT_XFER_BULK, -1);
    }
#endif
}

static void connection_ended(void)
{
    connection.portsc = REG_PORTSC1;
    counters.last = connection;
    /* a single reset can be the cable's end, with a charger too */
    if (!connection.addresses && (connection.setups || connection.resets > 1))
        counters.unaddressed++;
}

void usb_drv_exit(void)
{
    /* before the flush: an interrupt could prime again */
    usb_drv_ints_off();
    connection_ended();
    unprime(~0u, "the flush at the stop");
    cancel_all("the flush at the stop");
#ifdef USB_SESSION_END_INT
    set_session_end_int(false);
#endif
#ifdef USB_APPLE_POWER_ORDER
    /* before RUN, as in Apple's firmware */
    outl(inl(0x70000028) & ~PHY_STOP_BITS, 0x70000028);
#endif
    usb_drv_stop();

    /* TODO : is one of these needed to save power ?
    REG_PORTSC1 |= PORTSCX_PHY_LOW_POWER_SPD;
    REG_USBCMD |= USBCMD_CTRL_RESET;
    */

    usb_drv_int_enable(false);

#ifdef USB_APPLE_POWER_ORDER
    /* before usb_enable() stops its clocks; that resets the block of a
       controller given up */
    if (!given_up) {
        REG_USBCMD |= USBCMD_CTRL_RESET;
        if (!BOUNDED_WAIT(!(REG_USBCMD & USBCMD_CTRL_RESET), ARC_WAIT_US))
            controller_given_up("the reset at the stop");
#ifdef USB_PHY_TRIM_ALWAYS
        else if (!phy_trim())
            controller_given_up("the PHY at the stop");
#endif
    }
#endif
}

/* handles the interrupts in status other than a bus reset; interrupts off */
static void handle_interrupts(unsigned int status)
{
    /* usb transaction interrupt */
    if (status & USBSTS_INT) {
        REG_USBSTS = USBSTS_INT;

        /* a control packet? */
        if (REG_ENDPTSETUPSTAT & EPSETUP_STATUS_EP0) {
            setup_received();
        }
#ifdef USB_WORK_IN_THREAD
        else if (work.setup)
            setup_taken();
#endif

        if (REG_ENDPTCOMPLETE && !given_up)
            transfer_completed();
    }

    /* error interrupt */
    if (status & USBSTS_ERR) {
        REG_USBSTS = USBSTS_ERR;
        counters.error_ints++;
        logf("usb error int");
#ifdef USB_ERROR_ENDS_TRANSFER
        fail_transfers();
#endif
    }

    /* port change */
    if (status & USBSTS_PORT_CHANGE) {
        REG_USBSTS = USBSTS_PORT_CHANGE;
    }

#if defined(USB_NO_INT_THRESHOLD) || defined(USB_SILENT_RECONNECT)
    if (status & USBSTS_SUSPEND) {
        REG_USBSTS = USBSTS_SUSPEND;
        connection.suspends++;
    }
#endif
#ifdef USB_SILENT_RECONNECT
    if (status & (USBSTS_PORT_CHANGE | USBSTS_SUSPEND))
        silence_changed(status);
#endif

    /* sof */
    if (status & USBSTS_SOF) {
        REG_USBSTS = USBSTS_SOF;
        if (!given_up)
            sof_received();
    }
}

#ifdef USB_WORK_IN_THREAD
/* in the interrupt: wakes the thread for its part of status, returns the
   rest */
static unsigned int leave_to_thread(unsigned int status)
{
    if (!thread_works() || !(status & (WORK_INTS | USBSTS_INT)))
        return status;

    REG_USBINTR &= ~WORK_INTS;
    if (status & USBSTS_INT) {
        REG_USBSTS = USBSTS_INT;
        if (REG_ENDPTSETUPSTAT & EPSETUP_STATUS_EP0) {
            take_setup();
            REG_ENDPTFLUSH = pipe2mask[0] | pipe2mask[1];
        }
        work.transfers = true;
    }
    if (!work.pending) {
        work.pending = true;
        semaphore_release(&work_wake);
    }
    return status & ~(WORK_INTS | USBSTS_INT);
}

static void do_work(void)
{
    int oldlevel = disable_irq_save();
    while (work.pending) {
        unsigned int status = REG_USBSTS & WORK_INTS;
        if (work.transfers)
            status |= USBSTS_INT;
        work.transfers = false;
        if (status)
            handle_interrupts(status);
        else {
            work.pending = false;
            REG_USBINTR |= WORK_INTS;
        }
        restore_irq(oldlevel);
        oldlevel = disable_irq_save();
    }
    restore_irq(oldlevel);
}

static void work_thread(void)
{
    while (1) {
#ifdef USB_IDLE_REPRIMES
        if (semaphore_wait(&work_wake, thread_works() ? HZ : TIMEOUT_BLOCK)
                == OBJ_WAIT_TIMEDOUT) {
            idle_second();
            continue;
        }
#else
        semaphore_wait(&work_wake, TIMEOUT_BLOCK);
#endif
        do_work();
    }
}
#endif /* USB_WORK_IN_THREAD */

void usb_drv_int(void)
{
    unsigned int usbintr = REG_USBINTR; /* Only watch enabled ints */
    unsigned int status = REG_USBSTS & usbintr;

#ifdef USB_SESSION_END_INT
    if (REG_OTGSC & OTGSC_B_SESSION_END_INT)
        REG_OTGSC = REG_OTGSC;
#endif

    /* Reset invalidates all old completions, including the audio ring.
     * Do not dispatch a simultaneous SOF or IOC using stale descriptors. */
    if (status & USBSTS_RESET) {
        connection.resets++;
        if (bulk_done) {
            reset_pending = true;
            bulk_done = false;
        }
        REG_USBSTS = status;
#ifdef USB_SILENT_RECONNECT
        silent = false;
#endif
#ifdef USB_WORK_IN_THREAD
        work.transfers = work.setup = false;
#endif
        bus_reset();
        address_status = false;
        usb_core_bus_reset();
        return;
    }

#if 0
    if (status & USBSTS_INT) logf("int: usb ioc");
    if (status & USBSTS_ERR) logf("int: usb err");
    if (status & USBSTS_PORT_CHANGE) logf("int: portchange");
    if (status & USBSTS_RESET) logf("int: reset");
#endif

#ifdef USB_WORK_IN_THREAD
    status = leave_to_thread(status);
#endif
    handle_interrupts(status);
}

bool usb_drv_stalled(int endpoint,bool in)
{
    if(in) {
        return ((REG_ENDPTCTRL(EP_NUM(endpoint)) & EPCTRL_TX_EP_STALL)!=0);
    }
    else {
        return ((REG_ENDPTCTRL(EP_NUM(endpoint)) & EPCTRL_RX_EP_STALL)!=0);
    }

}

#ifdef USB_CLEAR_HALT_ENDS_TRANSFER
static unsigned int td_length(const struct transfer_descriptor *td)
{
    return td->reserved & DTD_RESERVED_LENGTH_MASK;
}

static unsigned int td_left(const struct transfer_descriptor *td)
{
    return (td->size_ioc_sts & DTD_PACKET_SIZE) >> DTD_LENGTH_BIT_POS;
}

#ifdef USB_CLEAR_HALT_REPRIMES
static void td_fail(int pipe, int status);

/* pipe's dTD that the controller is at, NULL if none of its own */
static struct transfer_descriptor *td_current(int pipe)
{
    struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];

    for (int i = 0; i < NUM_TDS_PER_EP; i++)
        if (qh_array[pipe].curr_dtd_ptr == (unsigned int)&first[i])
            return &first[i];
    return NULL;
}

/* nothing of pipe's current dTD moved yet: its whole length left */
static bool td_untouched(int pipe)
{
    const struct transfer_descriptor *td = td_current(pipe);
    const struct queue_head *qh = &qh_array[pipe];

    return td && (td->reserved & DTD_RESERVED_IN_USE) &&
           (td->size_ioc_sts & DTD_STATUS_ACTIVE) &&
           (qh->dtd.size_ioc_sts & DTD_STATUS_ACTIVE) &&
           td_left(&qh->dtd) == td_length(td);
}

/* After pipe's flush: primes its current dTD, untouched before the flush, again
   unless it ended. If a packet of it moved meanwhile, the transfer fails, as
   that packet would move twice */
static void td_prime_again(int pipe)
{
    struct transfer_descriptor *td = td_current(pipe);
    struct queue_head *qh = &qh_array[pipe];

    if (!td || !(td->size_ioc_sts & DTD_STATUS_ACTIVE))
        return;
    if (td_left(&qh->dtd) != td_length(td)) {
#ifdef USB_ONE_TD_PER_PRIME
        pieces_stop(pipe);
#endif
        td_fail(pipe, USB_TRANSFER_ERROR);
        return;
    }
    qh->dtd.next_td_ptr = (unsigned int)td;
    qh->dtd.size_ioc_sts &= ~(QH_STATUS_HALT | QH_STATUS_ACTIVE);
    REG_ENDPTPRIME = pipe2mask[pipe];
}
#endif

#ifdef USB_IDLE_REPRIMES
/* The driver's thread wasn't woken for a second: flushes what is primed on the
   disk's endpoints and primes it again, as Apple's firmware does on a PP5022.
   Left alone are a dTD already begun, which would start over, and one still
   there after the flush, with a packet under way */
static void idle_second(void)
{
    const int oldlevel = disable_irq_save();
    unsigned int mask = 0;

    if (thread_works() && !work.pending && !given_up) {
        for (int p = 2; p < USB_NUM_ENDPOINTS*2; p++)
            if ((work.bulk & REG_ENDPTSTATUS & pipe2mask[p]) &&
                td_untouched(p))
                mask |= pipe2mask[p];
        if (mask && flush_endpoints(mask, "an idle second's flush")) {
            mask &= ~REG_ENDPTSTATUS;
            for (int p = 2; p < USB_NUM_ENDPOINTS*2; p++)
                if (mask & pipe2mask[p])
                    td_prime_again(p);
        }
    }
    restore_irq(oldlevel);
}
#endif

/* the last dTD of pipe's chain retired */
static bool td_chain_retired(int pipe)
{
    const struct transfer_descriptor *td = &td_array[pipe*NUM_TDS_PER_EP];

    for (int i = 1; i < NUM_TDS_PER_EP &&
                    td->next_td_ptr != DTD_NEXT_TERMINATE; i++)
        td++;
    return !(td->size_ioc_sts & DTD_STATUS_ACTIVE);
}

/* After pipe's flush, with its dTDs linked: ends its transfer as failed with
   status and the length moved. The completion bit of a dTD retired before the
   flush is cleared, or it would end the transfer a second time */
static void td_fail(int pipe, int status)
{
    struct queue_head *qh = &qh_array[pipe];
    struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];
    int length = 0;

    for (int i = 0; i < NUM_TDS_PER_EP; i++) {
        const struct transfer_descriptor *td = &first[i];
        const bool under_way = (td->size_ioc_sts & DTD_STATUS_ACTIVE) &&
                               qh->curr_dtd_ptr == (unsigned int)td;
        length += td_length(td) - td_left(under_way ? &qh->dtd : td);
        if (td->next_td_ptr == DTD_NEXT_TERMINATE)
            break;
    }
    REG_ENDPTCOMPLETE = pipe2mask[pipe];
    memset(first, 0, NUM_TDS_PER_EP * sizeof(*first));
    qh->status = status;
    if (qh->wait) {
        qh->wait = 0;
        semaphore_release(&transfer_completion_signal[pipe]);
    }
    complete_transfer(pipe / 2, pipe % 2 ? USB_DIR_IN : USB_DIR_OUT,
                      qh->status, length);
}

/* CLEAR_FEATURE(ENDPOINT_HALT) as in Apple's firmware: clears the halt, ends
   the endpoint's transfer as failed and resets the toggle; with
   USB_CLEAR_HALT_REPRIMES, transfers primed on the others and not begun are
   flushed and primed again.
   False for an endpoint that isn't bulk, left to the caller: the HID and audio
   drivers don't start a failed transfer again. ep_num is from the host and may
   not exist. */
static bool clear_halt(int ep_num, bool in)
{
    if (ep_num >= USB_NUM_ENDPOINTS)
        return true;
    const unsigned int type = (REG_ENDPTCTRL(ep_num) >>
        (in ? EPCTRL_TX_EP_TYPE_SHIFT : EPCTRL_RX_EP_TYPE_SHIFT)) & 0x3;
    if (ep_num == EP_CONTROL || type != USB_ENDPOINT_XFER_BULK)
        return false;

    const int pipe = ep_num * 2 + (in ? 1 : 0);
    const unsigned int mask = pipe2mask[pipe];
    const int oldlevel = disable_irq_save();

    REG_ENDPTCTRL(ep_num) &= in ? ~EPCTRL_TX_EP_STALL : ~EPCTRL_RX_EP_STALL;

    const unsigned int primed = REG_ENDPTSTATUS | REG_ENDPTPRIME;
    bool under_way = primed & mask;
#ifdef USB_ONE_TD_PER_PRIME
    /* between two of its pieces too */
    if (pieces_stop(pipe))
        under_way = true;
#endif
    unsigned int others = 0;
#ifdef USB_CLEAR_HALT_REPRIMES
    for (int p = 2; p < USB_NUM_ENDPOINTS*2; p++)
        if (p != pipe && (primed & pipe2mask[p]) && td_untouched(p))
            others |= pipe2mask[p];
#endif

    if (flush_endpoints(mask | others, "a CLEAR_FEATURE's flush")) {
        REG_ENDPTCTRL(ep_num) |= in ? EPCTRL_TX_DATA_TOGGLE_RST
                                    : EPCTRL_RX_DATA_TOGGLE_RST;
        /* one done by now is the interrupt's to complete */
        if (under_way && !((REG_ENDPTCOMPLETE & mask) &&
                           td_chain_retired(pipe)))
            td_fail(pipe, DTD_STATUS_HALTED);
#ifdef USB_CLEAR_HALT_REPRIMES
        for (int p = 2; p < USB_NUM_ENDPOINTS*2; p++)
            if (others & pipe2mask[p])
                td_prime_again(p);
#endif
    }
    restore_irq(oldlevel);
    return true;
}

#ifdef USB_ERROR_ENDS_TRANSFER
static bool pipe_is_bulk(int pipe)
{
    const int ep_num = pipe / 2;
    return ep_num != EP_CONTROL &&
           ((REG_ENDPTCTRL(ep_num) >>
             (pipe % 2 ? EPCTRL_TX_EP_TYPE_SHIFT : EPCTRL_RX_EP_TYPE_SHIFT))
            & 0x3) == USB_ENDPOINT_XFER_BULK;
}

/* The errors of pipe's transfer, from its dTDs and the overlay. td_fail()
   clears the dTDs, so none are of an earlier transfer */
static unsigned int td_errors(int pipe)
{
    const struct transfer_descriptor *first = &td_array[pipe*NUM_TDS_PER_EP];
    unsigned int errors = 0;

    if (!(first->reserved & DTD_RESERVED_IN_USE))
        return 0;
    for (int i = 0; i < NUM_TDS_PER_EP; i++) {
        errors |= first[i].size_ioc_sts;
        if (qh_array[pipe].curr_dtd_ptr == (unsigned int)&first[i])
            errors |= qh_array[pipe].dtd.size_ioc_sts;
    }
    return errors & DTD_ERROR_MASK;
}

/* The controller's error interrupt, with interrupts off: flushes and fails the
   disk's transfers as Apple's firmware does, on the PP5020 all that are primed,
   on the PP5022 those that show an error. transfer_completed() ends one that is
   done */
static void fail_transfers(void)
{
    static const char why[] = "a failed transfer's flush";
#if CONFIG_CPU == PP5020
    bool all = true;
#ifdef USB_WORK_IN_THREAD
    all = !work.sound; /* with sound, one of its packets may have failed */
#endif
#endif

    for (int pipe = 2; pipe < USB_NUM_ENDPOINTS*2; pipe++) {
        const unsigned int mask = pipe2mask[pipe];
        if (!pipe_is_bulk(pipe))
            continue;
        if (!td_errors(pipe)
#if CONFIG_CPU == PP5020
            && !(all && ((REG_ENDPTSTATUS | REG_ENDPTPRIME) & mask))
#endif
           )
            continue;
#ifdef USB_ONE_TD_PER_PRIME
        pieces_stop(pipe);
#endif
        if (!BOUNDED_WAIT(!flush_endpoints(mask, why) ||
                          !((REG_ENDPTPRIME | REG_ENDPTSTATUS) & mask),
                          ARC_WAIT_US))
            controller_given_up(why);
        if (given_up)
            return;
        if (!((REG_ENDPTCOMPLETE & mask) && td_chain_retired(pipe)))
            td_fail(pipe, USB_TRANSFER_ERROR);
    }
}
#endif /* USB_ERROR_ENDS_TRANSFER */
#endif /* USB_CLEAR_HALT_ENDS_TRANSFER */

void usb_drv_stall(int endpoint, bool stall, bool in)
{
    int ep_num = EP_NUM(endpoint);

    logf("%sstall %d", stall ? "" : "un", ep_num);

#ifdef USB_CLEAR_HALT_ENDS_TRANSFER
    if (!stall && clear_halt(ep_num, in))
        return;
#endif

    if(in) {
        if (stall) {
            REG_ENDPTCTRL(ep_num) |= EPCTRL_TX_EP_STALL;
        }
        else {
            /* CLEAR_FEATURE(ENDPOINT_HALT) also resets the data toggle.
             * EP0 owns its toggle through SETUP, not these register bits. */
            REG_ENDPTCTRL(ep_num) = (REG_ENDPTCTRL(ep_num) & ~EPCTRL_TX_EP_STALL) |
                (ep_num ? EPCTRL_TX_DATA_TOGGLE_RST : 0);
        }
    }
    else {
        if (stall) {
            REG_ENDPTCTRL(ep_num) |= EPCTRL_RX_EP_STALL;
        }
        else {
            REG_ENDPTCTRL(ep_num) = (REG_ENDPTCTRL(ep_num) & ~EPCTRL_RX_EP_STALL) |
                (ep_num ? EPCTRL_RX_DATA_TOGGLE_RST : 0);
        }
    }
}

int usb_drv_send_nonblocking(int endpoint, void* ptr, int length)
{
    return prime_transfer(EP_NUM(endpoint), ptr, length, true, false);
}

#ifdef CPU_PP502x
/* still the controller's to send: the host has not collected it */
bool usb_drv_send_queued(int endpoint)
{
    const unsigned int mask = pipe2mask[EP_NUM(endpoint) * 2 + 1];
    return (REG_ENDPTPRIME | REG_ENDPTSTATUS) & mask;
}
#endif

int usb_drv_send(int endpoint, void* ptr, int length)
{
    return prime_transfer(EP_NUM(endpoint), ptr, length, true, true);
}

int usb_drv_recv_nonblocking(int endpoint, void* ptr, int length)
{
    //logf("usbrecv(%x, %d)", ptr, length);
    return prime_transfer(EP_NUM(endpoint), ptr, length, false, false);
}

int usb_drv_recv_blocking(int endpoint, void* ptr, int length)
{
    return prime_transfer(EP_NUM(endpoint), ptr, length, false, true);
}

int usb_drv_port_speed(void)
{
    return (REG_PORTSC1 & 0x08000000) ? 1 : 0;
}

int usb_drv_get_frame_number(void)
{
    /* the lower 3 bits store the microframe (in HS mode), discard them */
    return (REG_FRINDEX & USB_FRINDEX_MASKS) >> 3;
}

#ifdef USB_LOOKS_FOR_ADAPTER
int usb_drv_lines(void)
{
    return (REG_PORTSC1 & PORTSCX_LINE_STATUS_BITS)
            >> PORTSCX_LINE_STATUS_BIT_POS;
}
#endif

bool usb_drv_connected(void)
{
    return (REG_PORTSC1 &
        (PORTSCX_PORT_SUSPEND | PORTSCX_CURRENT_CONNECT_STATUS))
            == PORTSCX_CURRENT_CONNECT_STATUS;
}

bool usb_drv_powered(void)
{
    /* true = bus 4V4 ok */
    return (REG_OTGSC & OTGSC_A_VBUS_VALID) ? true : false;
}

static void reset_endpoint(int endpoint, bool send, const char *why)
{
    int pipe = EP_NUM(endpoint) * 2 + (send ? 1 : 0);
#ifdef USB_ONE_TD_PER_PRIME
    pieces_stop_mask(pipe2mask[pipe]);
#endif
    flush_endpoints(pipe2mask[pipe], why);
}

void usb_drv_reset_endpoint(int endpoint, bool send)
{
    reset_endpoint(endpoint, send, "an endpoint's flush");
}

void usb_drv_set_test_mode(int mode)
{
    if (given_up)
        return;
    switch(mode){
        case 0:
            REG_PORTSC1 &= ~PORTSCX_PORT_TEST_CTRL;
            break;
        case 1:
            REG_PORTSC1 |= PORTSCX_PTC_JSTATE;
            break;
        case 2:
            REG_PORTSC1 |= PORTSCX_PTC_KSTATE;
            break;
        case 3:
            REG_PORTSC1 |= PORTSCX_PTC_SE0NAK;
            break;
        case 4:
            REG_PORTSC1 |= PORTSCX_PTC_PACKET;
            break;
        case 5:
            REG_PORTSC1 |= PORTSCX_PTC_FORCE_EN;
            break;
    }
    if (!usb_drv_reset())
    {
        controller_given_up("a test mode's reset");
        return;
    }
    REG_USBCMD |= USBCMD_RUN;
}

/* batched request api  */
static struct transfer_descriptor batch_td_array[USB_BATCH_SLOTS] USB_DEVBSS_ATTR __attribute__((aligned(32)));

static uint8_t batch_ep = 0;
static uint8_t batch_write_cursor;
static bool batch_stopped;
static usb_drv_batch_get_more batch_get_more;

static int ep_to_pipe_index(uint8_t ep) {
    const int ep_num = EP_NUM(ep);
    const int ep_dir = EP_DIR(ep);
    const int pipe = ep_num * 2 + (ep_dir == DIR_IN ? 1 : 0);
    return pipe;
}

int usb_drv_batch_init(int ep, usb_drv_batch_get_more get_more) {
    logf("batch init");
    if(batch_ep != 0) {
        logf("batch function not available");
        return -1;
    }
    batch_ep = ep;
    batch_get_more = get_more;
    return 0;
}

int usb_drv_batch_deinit() {
    logf("batch deinit");
    usb_drv_batch_stop();
    batch_ep = 0;
    return 0;
}

/* An isochronous IN dTD that retires with a transaction error and its whole
 * length left was never sent. At high speed a few do (against a Volvo XC40,
 * about one a second under load, always at a frame boundary), and each one
 * dropped is heard as a click. If the dTD after it has not been sent either,
 * nothing has gone out of order yet: flush the endpoint, arm the same dTD
 * with the same buffer again, point the dQH back at it and prime, so the
 * ring carries on from the lost packet. A packet is resent at most
 * BATCH_MAX_RESENDS times so the ring cannot stall on it.
 * Returns whether the dTD at the write cursor was re-armed. */
#define BATCH_MAX_RESENDS 3
static int8_t batch_resent_slot = -1;
static uint8_t batch_resent_tries;

static bool batch_resend_lost(unsigned int sts) {
    struct transfer_descriptor* const td = &batch_td_array[batch_write_cursor];
    struct transfer_descriptor* const next =
        &batch_td_array[(batch_write_cursor + 1) % USB_BATCH_SLOTS];

    const bool was_resent = batch_resent_slot == batch_write_cursor;
    batch_resent_slot = -1;

    if(!(sts & DTD_STATUS_TRANSACTION_ERR) || !(sts & DTD_PACKET_SIZE))
        return false;
    if(!was_resent)
        batch_resent_tries = 0;
    if(batch_resent_tries >= BATCH_MAX_RESENDS)
        return false;
    if(!(next->size_ioc_sts & DTD_STATUS_ACTIVE))
        return false; /* later data already went out; resending would reorder */

    const int pipe = ep_to_pipe_index(batch_ep);
    const unsigned int mask = pipe2mask[pipe];
    struct queue_head* const qh = &qh_array[pipe];

    if (!flush_endpoints(mask, "an audio packet's flush"))
        return false;

    /* buffer pointers are untouched by the controller; only rearm the token */
    td->size_ioc_sts = (sts & DTD_PACKET_SIZE) | DTD_MULTO_1 |
                       DTD_STATUS_ACTIVE;
    qh->dtd.next_td_ptr  = (unsigned int)td;
    qh->dtd.size_ioc_sts = 0;
    REG_ENDPTPRIME |= mask;

    batch_resent_slot = batch_write_cursor;
    batch_resent_tries++;
    return true;
}

/* returns whether priming is needed */
static bool batch_fill_tds(void) {
    while(!(batch_td_array[batch_write_cursor].size_ioc_sts & DTD_STATUS_ACTIVE)) {
        /* a dTD never armed since batch_start has all status bits clear */
        const unsigned int sts =
            batch_td_array[batch_write_cursor].size_ioc_sts;
        if(sts != 0 && batch_resend_lost(sts))
            break;
        if(given_up)
            return false;
        /* batch_get_more may call batch_stop() through:
        *  - batch_get_more()
        *   - pcm_play_dma_complete_callback()
        *    - sink_stop()
        *     - usb_drv_batch_stop() */
        const void* ptr;
        size_t len;
        batch_get_more(&ptr, &len);
        if(len == 0 || batch_stopped) {
            return false;
        }

        struct transfer_descriptor* td = &batch_td_array[batch_write_cursor];
        td_set_buf_ptr(td, ptr);
        /* one packet per dTD, stated in MultO as Linux' chipidea udc does
         * for isochronous IN */
        td->size_ioc_sts = (len << DTD_LENGTH_BIT_POS) | DTD_MULTO_1 |
                           DTD_STATUS_ACTIVE;
        batch_write_cursor = (batch_write_cursor + 1)  % USB_BATCH_SLOTS;
    }
    return true;
}

int usb_drv_batch_start(void) {
    logf("batch start");

    /* reset variables */
    batch_write_cursor = 0;
    batch_stopped = false;
    batch_resent_slot = -1;

    /* chain tds */
    memset(batch_td_array, 0, sizeof(struct transfer_descriptor) * USB_BATCH_SLOTS);
    for(int i = 0; i < USB_BATCH_SLOTS; i += 1) {
        struct transfer_descriptor* td = &batch_td_array[i];
        td->next_td_ptr = (unsigned int)&batch_td_array[(i + 1) % USB_BATCH_SLOTS];
    }

    /* configure queue head */
    const int pipe = ep_to_pipe_index(batch_ep);
    struct queue_head* const qh = &qh_array[pipe];

    qh->curr_dtd_ptr = (unsigned int)&batch_td_array[0]; /* or error check in sof_received may read random location */
    qh->dtd.next_td_ptr = (unsigned int)&batch_td_array[0];
    qh->dtd.size_ioc_sts = 0;

    /* pull initial buffers */
    batch_fill_tds();

#ifdef USB_NO_INT_THRESHOLD
    /* a SOF comes every 125 us at high speed: its interrupt every 1 ms, a
       packet's time */
    set_int_threshold(USBCMD_ITC_8_MICRO_FRM);
#endif
    /* monitor sof */
    if (!given_up)
        REG_USBINTR |= USBINTR_SOF_EN;
    return 0;
}

int usb_drv_batch_stop(void) {
    batch_stopped = true;

    /* disable sof interrupt */
    REG_USBINTR &= ~USBINTR_SOF_EN;
#ifdef USB_NO_INT_THRESHOLD
    set_int_threshold(USBCMD_ITC_NO_THRESHOLD);
#endif

    /* break the chain */
    /* terminating qh->dtd.next_td_ptr is not reliable */
    for(int i = 0; i < USB_BATCH_SLOTS; i += 1) {
        struct transfer_descriptor* td = &batch_td_array[i];
        td->next_td_ptr = DTD_NEXT_TERMINATE;
    }

    /* flush endpoint */
    const int pipe = ep_to_pipe_index(batch_ep);
    flush_endpoints(pipe2mask[pipe], "the audio's flush");

    return 0;
}

#if defined(LOGF_ENABLE) && defined(ROCKBOX_HAS_LOGF)
void usb_drv_dump_regs(void) {
    logf("==== register dump %ld ====", current_tick);
    logf("USBSTS         0x%08X", REG_USBSTS);
    logf("ENDPTSETUPSTAT 0x%08X", REG_ENDPTSETUPSTAT);
    logf("ENDPTPRIME     0x%08X", REG_ENDPTPRIME);
    logf("ENDPTFLUSH     0x%08X", REG_ENDPTFLUSH);
    logf("ENDPTSTATUS    0x%08X", REG_ENDPTSTATUS);
    logf("ENDPTCOMPLETE  0x%08X", REG_ENDPTCOMPLETE);
    logf("ENDPTCTRL0     0x%08X", REG_ENDPTCTRL0);
    logf("ENDPTCTRL1     0x%08X", REG_ENDPTCTRL1);
    logf("ENDPTCTRL2     0x%08X", REG_ENDPTCTRL2);
}

static void dump_td_array(struct queue_head* qh, struct transfer_descriptor* tds, size_t size) {
    void* current = (void*)qh->curr_dtd_ptr;
    void* next = (void*)qh->dtd.next_td_ptr;

    logf("==== td dump %ld n=%p c=%p ====", current_tick, next, current);
    for(int i = 0; i < size; i += 1) {
        int len = (tds[i].size_ioc_sts & DTD_PACKET_SIZE) >> DTD_LENGTH_BIT_POS;
        char sts[] = {
            &tds[i] == current ? 'c' : ' ',
            &tds[i] == next ? 'n' : ' ',
            i == batch_write_cursor ? 'w' : ' ',
            '\0',
        };
        logf("%s td[%02d] status=0x%08X len=%d", sts, i, tds[i].size_ioc_sts, len);
    }
}

void usb_drv_dump_tds(int ep) {
    const int pipe = ep_to_pipe_index(ep);
    struct queue_head* const qh = &qh_array[pipe];
    dump_td_array(qh, &td_array[pipe * NUM_TDS_PER_EP], NUM_TDS_PER_EP);
}

void usb_drv_batch_dump_tds(void) {
    const int pipe = ep_to_pipe_index(batch_ep);
    struct queue_head* const qh = &qh_array[pipe];
    dump_td_array(qh, batch_td_array, USB_BATCH_SLOTS);
}
#endif

static void sof_received(void) {
    if(batch_ep == 0) {
        /* should not happen */
        return;
    }

    const int pipe = ep_to_pipe_index(batch_ep);
    const unsigned int mask = pipe2mask[pipe];
    struct queue_head* const qh = &qh_array[pipe];
    struct transfer_descriptor* const td = (void*)qh->curr_dtd_ptr;
    if(td->size_ioc_sts & DTD_ERROR_MASK) {
        /* lost packets are resent by batch_fill_tds() */
        logf("td error status=0x%08X", td->size_ioc_sts);
    }

    /* do refill, then prime only an endpoint that has run out of active
     * dTDs: they are chained in a ring, which the controller follows by
     * itself while it is executing */
    if(batch_fill_tds() && !(REG_ENDPTSTATUS & mask)) {
        REG_ENDPTPRIME |= mask;
    }
}

/*-------------------------------------------------------------------------*/

/* the USB DAC's isochronous endpoints, not iAP's batch */
static bool pipe_is_sound(int pipe)
{
    const unsigned int ctrl = REG_ENDPTCTRL(pipe / 2);
    const int type = pipe % 2
        ? (ctrl & EPCTRL_TX_TYPE) >> EPCTRL_TX_EP_TYPE_SHIFT
        : (ctrl & EPCTRL_RX_TYPE) >> EPCTRL_RX_EP_TYPE_SHIFT;
    return pipe / 2 != EP_CONTROL && type == USB_ENDPOINT_XFER_ISOC
           && !(batch_ep != 0 && pipe == ep_to_pipe_index(batch_ep));
}

/* manual: 32.14.5.2 */
static int prime_transfer(int ep_num, void* ptr, int len, bool send, bool wait)
{
    int rc = 0;
    int pipe = ep_num * 2 + (send ? 1 : 0);
    unsigned int mask = pipe2mask[pipe];
    struct queue_head* qh = &qh_array[pipe];
    unsigned int us;
    struct transfer_descriptor *new_td, *cur_td, *prev_td;
    bool sound;

    int oldlevel = disable_irq_save();
    if (given_up) {
        rc = -6;
        goto pt_error;
    }
    sound = pipe_is_sound(pipe);
    /* A packet the host hasn't taken holds an isochronous IN endpoint, and a
       prime over it never ends (from PodBox by AnthonyF, 3c5c2d7171). */
    if (sound && send && (REG_ENDPTSTATUS & mask)
        && !flush_endpoints(mask, "an old packet's flush")) {
        rc = -6;
        goto pt_error;
    }
#ifdef USB_WORK_IN_THREAD
    if (ep_num == EP_CONTROL && work.setup) { /* an older SETUP's answer */
        rc = -4;
        goto pt_error;
    }
#endif
/*
    if (send && ep_num > EP_CONTROL) {
        logf("usb: sent %d bytes", len);
    }
*/
    qh->status = 0;
    qh->wait = wait;

    new_td=&td_array[pipe*NUM_TDS_PER_EP];
    cur_td=new_td;
    prev_td=0;
    int tdlen;

    do
    {
        tdlen=MIN(len,16384);
        prepare_td(cur_td, prev_td, ptr, tdlen,pipe);
        ptr+=tdlen;
        prev_td=cur_td;
        cur_td++;
        len-=tdlen;
    }
    while(len>0);
#ifdef USB_ONE_TD_PER_PRIME
    pieces_begin(pipe, cur_td - new_td);
#endif
    //logf("starting ep %d %s",ep_num,send?"send":"receive");

    qh->dtd.next_td_ptr = (unsigned int)new_td;
    qh->dtd.size_ioc_sts &= ~(QH_STATUS_HALT | QH_STATUS_ACTIVE);

#ifdef USB_ONE_TD_PER_PRIME
    /* pieces_next() leaves its prime under way */
    REG_ENDPTPRIME = mask;
#else
    REG_ENDPTPRIME |= mask;
#endif

    if(ep_num == EP_CONTROL && (REG_ENDPTSETUPSTAT & EPSETUP_STATUS_EP0)) {
        /* 32.14.3.2.2 */
        logf("new setup arrived");
        rc = -4;
        goto pt_error;
    }

    /* Interrupts are off, so current_tick does not advance: count the
     * timeout (at least 250ms) in microsecond delays instead. Sound's is
     * 1ms, as every packet meanwhile is lost. */
    for (us = 0; (REG_ENDPTPRIME & mask); us++) {
        if (REG_USBSTS & USBSTS_RESET) {
            rc = -1;
            goto pt_error;
        }

        if (us >= (sound ? 1000u : 250000u)) {
            logf("prime timeout");
            rc = -2;
            goto pt_error;
        }

        udelay(1);
    }

    if (!(REG_ENDPTSTATUS & mask)) {
        if(REG_ENDPTCOMPLETE & mask)
        {
            logf("endpoint completed fast! %d %d %x", ep_num, pipe, qh->dtd.size_ioc_sts & 0xff);
        }
        else
        {
            logf("no prime! %d %d %x", ep_num, pipe, qh->dtd.size_ioc_sts & 0xff);
            rc = -3;
            goto pt_error;
        }
    }
    if(ep_num == EP_CONTROL && (REG_ENDPTSETUPSTAT & EPSETUP_STATUS_EP0)) {
        /* 32.14.3.2.2 */
        logf("new setup arrived");
        rc = -4;
        goto pt_error;
    }

    restore_irq(oldlevel);

    if (wait) {
        /* wait for transfer to finish */
        semaphore_wait(&transfer_completion_signal[pipe], TIMEOUT_BLOCK);
        if(qh->status!=0) {
            /* No need to cancel wait here since it was done and the signal
             * came. */
            return -5;
        }
        //logf("all tds done");
    }

pt_error:
    if(rc<0) {
        /* -1 is a bus reset come in between and -4 a new SETUP: neither
           is the controller's doing */
        if(rc == -2 || rc == -3)
            counters.prime_failed++;
        restore_irq(oldlevel);
    }

    /* Error status must make sure an abandoned wakeup signal isn't left */
    if (rc < 0 && wait) {
        /* Cancel wait */
        qh->wait = 0;
        /* Make sure to remove any signal if interrupt fired before we zeroed
         * qh->wait. Could happen during a bus reset for example. */
        semaphore_wait(&transfer_completion_signal[pipe], TIMEOUT_NOBLOCK);
    }

    return rc;
}

/* the transfers waited for ended, halted */
static void release_waiters(void)
{
    int i;
    for(i=0;i<USB_NUM_ENDPOINTS*2;i++) {
        if(qh_array[i].wait) {
            qh_array[i].wait=0;
            qh_array[i].status=DTD_STATUS_HALTED;
            semaphore_release(&transfer_completion_signal[i]);
        }
    }
}

static void cancel_all(const char *why)
{
#ifdef USB_ONE_TD_PER_PRIME
    pieces_stop_mask(~0u);
#endif
#ifdef USB_FLUSH_ALL_AGAIN
    /* a flush leaves an endpoint whose packet was under way */
    if (!BOUNDED_WAIT(!flush_endpoints(~0u, why)
                      || !(REG_ENDPTPRIME | REG_ENDPTSTATUS), ARC_WAIT_US))
        controller_given_up(why);
#else
    flush_endpoints(~0u, why);
#endif
#ifdef USB_ONE_TD_PER_PRIME
    /* Clears the completion bits: with the dTDs cleared below, the interrupt
       of a piece that ended in the flush would take the transfer for one
       done, of no bytes. */
    REG_ENDPTCOMPLETE = REG_ENDPTCOMPLETE;
#endif

    memset(td_array, 0, sizeof td_array);
    release_waiters();
}

void usb_drv_cancel_all_transfers(void)
{
    cancel_all("the core's flush");
}

void usb_drv_ep_init(const struct usb_drv_ep_alloc_ctx* ctx, int ep) {
    const int ep_num = EP_NUM(ep);
    const int ep_dir = EP_DIR(ep);
    init_endpoint(ep, ctx->type[ep_num][ep_dir], ctx->max_packet_size[ep_num][ep_dir]);
#ifdef USB_WORK_IN_THREAD
    const unsigned int mask = pipe2mask[ep_num * 2 + (ep_dir == DIR_IN ? 1 : 0)];
    if (ctx->type[ep_num][ep_dir] == USB_ENDPOINT_XFER_BULK)
        work.bulk |= mask;
    else if (ctx->type[ep_num][ep_dir] == USB_ENDPOINT_XFER_ISOC)
        work.sound |= mask;
#endif
}

void usb_drv_ep_deinit(const struct usb_drv_ep_alloc_ctx* ctx, int ep) {
    (void)ctx;
    int ep_num = EP_NUM(ep);
    int ep_dir = EP_DIR(ep);

    logf("ep deinit: %d %s", ep_num, XFER_DIR_STR(ep_dir));

    unprime(pipe2mask[ep_num * 2 + (ep_dir == DIR_IN ? 1 : 0)],
            "an endpoint's flush");
#ifdef USB_WORK_IN_THREAD
    work.bulk &= ~pipe2mask[ep_num * 2 + (ep_dir == DIR_IN ? 1 : 0)];
    work.sound &= ~pipe2mask[ep_num * 2 + (ep_dir == DIR_IN ? 1 : 0)];
#endif
    if(ep_dir == DIR_IN) {
        REG_ENDPTCTRL(ep_num) &= ~EPCTRL_TX_ENABLE & ~EPCTRL_TX_TYPE;
    } else {
        REG_ENDPTCTRL(ep_num) &= ~EPCTRL_RX_ENABLE & ~EPCTRL_RX_TYPE;
    }
}

static void prepare_td(struct transfer_descriptor* td,
                       struct transfer_descriptor* previous_td,
                       void *ptr, int len,int pipe)
{
    //logf("adding a td : %d",len);
    /* FIXME td allow iso packets per frame override but we don't use it here */
    memset(td, 0, sizeof(struct transfer_descriptor));
    td->next_td_ptr = DTD_NEXT_TERMINATE;
    td->size_ioc_sts = (len<< DTD_LENGTH_BIT_POS) |
        DTD_STATUS_ACTIVE | DTD_IOC;
    td_set_buf_ptr(td, ptr);
    td->reserved |= DTD_RESERVED_LENGTH_MASK & len;
    td->reserved |= DTD_RESERVED_IN_USE;
    td->reserved |= (pipe << DTD_RESERVED_PIPE_OFFSET);

    if (previous_td != 0) {
        previous_td->next_td_ptr=(unsigned int)td;
        previous_td->size_ioc_sts&=~DTD_IOC;
    }
}

static unsigned int setup_data[2];

/* the controller's SETUP copied, and acknowledged */
static void take_setup(void)
{
    connection.setups++;
    setup_data[0] = qh_array[0].setup_buffer[0];
    setup_data[1] = qh_array[0].setup_buffer[1];
    REG_ENDPTSETUPSTAT = EPSETUP_STATUS_EP0;
#ifdef USB_WORK_IN_THREAD
    work.setup = true;
#endif
}

static void setup_received(void)
{
    take_setup();
    setup_taken();
}

static void setup_taken(void)
{
    int i;
#ifdef USB_WORK_IN_THREAD
    work.setup = false;
#endif

    /* A new SETUP cancels both halves of the old control transfer. Flush
     * only EP0: cancelling storage/HID here would lose unrelated traffic.
     * Discard its completion bits before the core primes the new request. */
    reset_endpoint(EP_CONTROL, false, "a SETUP's flush");
    reset_endpoint(EP_CONTROL, true, "a SETUP's flush");
    if (given_up)
        return;
    REG_ENDPTCOMPLETE = pipe2mask[0] | pipe2mask[1];

    /* Stop pending control transfers */
    for(i=0;i<2;i++) {
        if(qh_array[i].wait) {
            qh_array[i].wait=0;
            qh_array[i].status=DTD_STATUS_HALTED;
            semaphore_release(&transfer_completion_signal[i]);
        }
    }

    usb_core_control_cancelled();

    struct usb_ctrlrequest *req = (struct usb_ctrlrequest*)setup_data;

    /* A new setup packet supersedes any unfinished SET_ADDRESS request. */
    pending_device_address = -1;

    if(!handle_set_address(req))
        usb_core_setup_received(req);
}

static void transfer_completed(void)
{
    int ep;
    unsigned int mask = REG_ENDPTCOMPLETE;
    REG_ENDPTCOMPLETE = mask;
    done_tick = current_tick;

    for (ep=0; ep<USB_NUM_ENDPOINTS; ep++) {
        int dir;
        for (dir=0; dir<2; dir++) {
            int pipe = ep * 2 + dir;
            if (mask & pipe2mask[pipe]) {
                struct queue_head* qh = &qh_array[pipe];
#ifdef USB_ONE_TD_PER_PRIME
                if (pieces_next(pipe))
                    continue;
#endif

                int length=0;
#ifdef USB_ERROR_ENDS_TRANSFER
                unsigned int errors = 0;
#endif
                struct transfer_descriptor* td=&td_array[pipe*NUM_TDS_PER_EP];
                /* A packet that ends after the bits were cleared above sets
                   its own again for the transfer this pass reports: sound's
                   is reported once (from PodBox by AnthonyF, aebca97087). */
                struct transfer_descriptor *const sound_td =
                    pipe_is_sound(pipe) ? td : NULL;
                if (sound_td && !(sound_td->reserved & DTD_RESERVED_IN_USE))
                    continue;
                while(td!=(struct transfer_descriptor*)DTD_NEXT_TERMINATE && td!=0)
                {
                    /* It seems that the controller sets the pipe bit to one even if the TD
                     * dosn't have the IOC bit set. So we have the rely the active status bit
                     * to check that all the TDs of the transfer are really finished and let
                     * the transfer continue if it's no the case */
                    if(td->size_ioc_sts & DTD_STATUS_ACTIVE)
                    {
                        logf("skip half finished transfer");
                        goto Lskip;
                    }
                    if(ep != EP_CONTROL) {
                        if(td->size_ioc_sts & DTD_STATUS_HALTED)
                            counters.halted++;
                        if(td->size_ioc_sts & DTD_STATUS_DATA_BUFF_ERR)
                            counters.buffer_errors++;
                        if(td->size_ioc_sts & DTD_STATUS_TRANSACTION_ERR)
                            counters.xact_errors++;
                    }
#ifdef USB_ERROR_ENDS_TRANSFER
                    errors |= td->size_ioc_sts & DTD_ERROR_MASK;
#endif
                    length += ((td->reserved & DTD_RESERVED_LENGTH_MASK) -
                        ((td->size_ioc_sts & DTD_PACKET_SIZE) >> DTD_LENGTH_BIT_POS));
                    td=(struct transfer_descriptor*) td->next_td_ptr;
                }
                if (sound_td)
                    sound_td->reserved &= ~DTD_RESERVED_IN_USE;
#ifdef USB_ERROR_ENDS_TRANSFER
                if (errors && pipe_is_bulk(pipe)) {
                    qh->status = USB_TRANSFER_ERROR;
                    memset(&td_array[pipe*NUM_TDS_PER_EP], 0,
                               NUM_TDS_PER_EP * sizeof(*td));
                }
#endif
                if (ep == EP_CONTROL && dir == DIR_IN &&
                    pending_device_address >= 0 &&
                    qh->status == 0 && length == 0) {
                    REG_DEVICEADDR =
                        pending_device_address << USBDEVICEADDRESS_BIT_POS;
                    usb_core_notify_set_address(pending_device_address);
                    pending_device_address = -1;
                    connection.addresses++;
                }

                if(qh->wait) {
                    qh->wait=0;
                    semaphore_release(&transfer_completion_signal[pipe]);
                }
                if(ep != EP_CONTROL) {
                    bulk_done = true;
                    if (reset_pending) {
                        counters.resets++;
                        reset_pending = false;
                    }
                }

                complete_transfer(ep, dir?USB_DIR_IN:USB_DIR_OUT,
                        qh->status, length);
                Lskip:
                continue;
            }
        }
    }
}

/* manual: 32.14.2.1 Bus Reset */
static void bus_reset(void)
{
    int i;
    logf("usb bus_reset");

    REG_USBINTR &= ~USBINTR_SOF_EN;
#ifdef USB_NO_INT_THRESHOLD
    set_int_threshold(USBCMD_ITC_NO_THRESHOLD);
#endif
    batch_stopped = true;

    REG_DEVICEADDR = 0;
    pending_device_address = -1;
    REG_ENDPTSETUPSTAT = REG_ENDPTSETUPSTAT;
    REG_ENDPTCOMPLETE  = REG_ENDPTCOMPLETE;

    for (i=0; i<100; i++) {
        if (!REG_ENDPTPRIME)
            break;

        if (REG_USBSTS & USBSTS_RESET) {
            logf("usb: double reset");
            return;
        }

        udelay(100);
    }
    if (REG_ENDPTPRIME) {
        logf("usb: short reset timeout");
    }

    cancel_all("a bus reset's flush");

    if (!(REG_PORTSC1 & PORTSCX_PORT_RESET)) {
        logf("usb: slow reset!");
    }
}

/* manual: 32.14.4.1 Queue Head Initialization */
static void init_control_queue_heads(void)
{
    memset(qh_array, 0, sizeof qh_array);

    /*** control ***/
    qh_array[EP_CONTROL].max_pkt_length = 64 << QH_MAX_PKT_LEN_POS | QH_IOS | QH_ZLT_SEL;
    qh_array[EP_CONTROL].dtd.next_td_ptr = QH_NEXT_TERMINATE;
    qh_array[EP_CONTROL+1].max_pkt_length = 64 << QH_MAX_PKT_LEN_POS | QH_ZLT_SEL;
    qh_array[EP_CONTROL+1].dtd.next_td_ptr = QH_NEXT_TERMINATE;
}

static bool handle_set_address(struct usb_ctrlrequest *req)
{
    address_status = false;
    if(!usb_drv_is_set_address(req))
        return false;

    const uint8_t address = req->wValue & 0x7f;
    address_status = true;
    /* Capture before sending; the completion IRQ writes DEVICEADDR and
     * notifies the core after the successful zero-length status packet. */
    pending_device_address = address;
    cancel_all("a SET_ADDRESS's flush");
    usb_drv_send_nonblocking(EP_CONTROL, NULL, 0);
    return true;
}
