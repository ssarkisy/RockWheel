/* tests/ataretry: what ata.c and the PortalPlayer's DMA (ata-pp5020.c) call,
   played by the test (test_ataretry.c): a clock that a yield and a look at
   the drive move on, and a drive behind its registers */
#ifndef SIM_H
#define SIM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* config.h and system.h, which the headers beside them take from there */
#define __CONFIG_H__
#define __SYSTEM_H__

/* the Video's configuration (config/ipodvideo.h), or with ATARETRY_PHOTO the
   photo's and the 4G's, which have no large sectors */
#define HZ 100
#define STORAGE_ATA    0x01
#define CONFIG_STORAGE STORAGE_ATA
#define HAVE_LBA48
#define HAVE_ATA_DMA
#define HAVE_ATA_POWER_OFF
#define HAVE_HANG_CATCHER
#define HAVE_BACKLIGHT
#define HAVE_USBSTACK
#define USEC_TIMER (sim_usec())
#define SECTOR_SIZE 512
#ifdef ATARETRY_PHOTO
#define MODE_UDMA 1
#else
#define MODE_UDMA 2
#define MAX_PHYS_SECTOR_SIZE 1024
#endif

#define LED_REAL   1
#define CONFIG_LED 2
#define ROCKBOX_LITTLE_ENDIAN
#define ICODE_ATTR
#define SHAREDBSS_ATTR
#define STORAGE_INIT_ATTR
#define STORAGE_ALIGN_ATTR __attribute__((aligned(16)))
#define LIKELY(x) (x)
#define BIT_N(n) (1u << (n))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define TIME_AFTER(a, b)  ((long)(b) - (long)(a) < 0)
#define TIME_BEFORE(a, b) TIME_AFTER(b, a)
#define DRAM_START 0x10000000
#define DEBUGF(...) do { } while (0)
#define logf(...)   do { } while (0)

unsigned long sim_usec(void);
long sim_tick(void);
#define current_tick (sim_tick())
void yield(void);
void sleep(int ticks);

struct mutex { int held; };
void mutex_init(struct mutex *m);
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);

void panicf(const char *fmt, ...) __attribute__((noreturn));
void led(bool on);
bool is_backlight_on(bool ignore_always_off);
bool usb_exclusive_storage(void);
void ide_power_enable(bool on);
bool ide_powered(void);
void commit_dcache(void);
void commit_discard_dcache(void);

/* storage.h's */
enum
{
    Q_STORAGE_TICK = 1,
    Q_STORAGE_SLEEP,
    Q_STORAGE_SLEEPNOW,
    Q_STORAGE_WAKE_AHEAD,
    SYS_USB_CONNECTED,
};
#define STG_EVENT_ASSERT_ACTIVE(type) \
    (*(unsigned int *)data |= (type))
static inline int storage_event_default_handler(long id, intptr_t data,
                                                long last, unsigned int type)
{
    (void)id; (void)data; (void)last; (void)type;
    return 0;
}

/* the drive's registers */
enum
{
    ATA_DATA, ATA_ERROR, ATA_NSECTOR, ATA_SECTOR, ATA_LCYL, ATA_HCYL,
    ATA_SELECT, ATA_COMMAND, ATA_CONTROL, ATA_REGS
};
uint8_t sim_in8(int reg);
void sim_out8(int reg, uint8_t value);
uint16_t sim_in16(void);
void sim_out16(uint16_t value);
#define ATA_IN8(reg)         sim_in8(reg)
#define ATA_OUT8(reg, value) sim_out8(reg, value)
#define ATA_IN16(reg)        sim_in16()
#define ATA_OUT16(reg, value) sim_out16(value)
#define ATA_SET_PIO_TIMING
#define ATA_MAX_UDMA  MODE_UDMA
#define ATA_MAX_MWDMA 2

/* the PortalPlayer's IDE controller */
unsigned long *sim_ide0_cfg(void);
#define IDE0_CFG (*sim_ide0_cfg())
extern unsigned long IDE_DMA_CONTROL, IDE_DMA_LENGTH, IDE_DMA_ADDR;

#endif
