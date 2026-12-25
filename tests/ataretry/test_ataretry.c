/* tests/ataretry: ata.c's transfers and wakes, whole, with the PortalPlayer's
   DMA (ata-pp5020.c), against a drive the test plays behind its registers: a
   DMA transfer whose INTRQ doesn't come, a command that stays busy, a power-on
   or a reset that fails, once, twice and always; disks that are slow but
   sound. Each case checks what comes back, the data, how long it held the
   caller and what the hang catcher would have made of it. The drive forgets
   its modes at every reset, and the test ends a case as wrong if the driver
   commands it busy, off or in a mode not set, or cuts its power over data it
   hasn't written out, or less than 2 s after it was told to.

   test_ataretry [-v]   -v prints each case's result and time */
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim.h"
#include "ata-defines.h"
#include "check.h"
#include "hang.h"

/* ---- the clock and the hang catcher's second look (hang.c, D2) ---- */

#define SECOND 1000000ul
#define TICK   (SECOND / HZ)

static unsigned long now;             /* us */
static long ui_left = -1;             /* the UI's last wait for a button, or -1 */
static bool hung;

bool ata_troubled_since(long tick);

long sim_tick(void)
{
    return now / TICK;
}

unsigned long sim_usec(void)
{
    return ++now;
}

static void pass(unsigned long us)
{
    now += us;
    if (ui_left < 0)
        return;
    const long limit = HANG_UI_AWAY_S
                       + (ata_troubled_since(ui_left) ? HANG_ATA_GRACE_S : 0);
    if (sim_tick() > ui_left + limit * HZ)
        hung = true;
}

void yield(void)
{
    pass(500);
}

void sleep(int ticks)
{
    pass(ticks * TICK);
}

/* ---- the drive ---- */

enum fault
{
    NONE,
    LOST_INTRQ,  /* a transfer done, its INTRQ lost */
    HALFWAY,     /* half of it moved, then busy for good */
    STUCK,       /* busy for good */
    NOT_READY,   /* not busy, but no DRDY */
    ERROR,       /* answered with an error, UNC or ABRT */
    LATE_ERROR,  /* the same, but after 7 s of the disk's own tries */
    NO_IDENTIFY, /* a power-on or reset whose IDENTIFY is refused */
    NO_FEATURES, /* ... whose SET FEATURES are */
    IDENTIFY_STUCK, /* ... whose IDENTIFY keeps it busy for good */
    LEFT_BUSY,      /* ... set up well, then busy for good */
};

/* what goes wrong with the next few of a kind, then with all the rest */
struct faults
{
    enum fault next[10];
    enum fault rest;
};

#define FOR_GOOD ULONG_MAX
#define SECTORS  4096
#define FIRST    220538000ul /* the media's first sector's number */

enum phase { IDLE, NO_DATA, DATA_IN, DATA_OUT, DMA };

static struct
{
    /* of the drive */
    bool flash, can_sleep, can_flush;
    unsigned long on_us, reset_us, spin_us, command_us;
    unsigned long block_us;         /* PIO's, after each block */
    struct faults transfers, power_ons, resets;
    /* its state */
    bool powered, spinning, dirty;
    int multiple, dma_mode;
    enum fault state_fault;         /* of the last power-on or reset */
    uint8_t reg[ATA_REGS], before[ATA_REGS];
    uint8_t status, error;
    unsigned long busy_until;       /* 0 when not busy */
    enum phase phase;
    enum fault fault;
    bool write, intrq;
    long sector;                    /* of the media */
    int left, block, at;            /* sectors; and halfwords of the block */
    int stuck_from;                 /* busy for good from this command on */
    /* what the test counts */
    int commands, dma, pio, soft_resets, power_cuts, writes;
    unsigned long cut_at, shortest_cut, flushed_at;
} drive;

static uint16_t words[256];                 /* its IDENTIFY */
static uint8_t media[SECTORS][SECTOR_SIZE];
static uint8_t shadow[SECTORS][SECTOR_SIZE]; /* what it should hold */
static bool lit;                            /* the backlight */

static void wrong(const char *what)
{
    check_fail(__FILE__, __LINE__, what);
}

static enum fault next_fault(struct faults *f)
{
    const enum fault fault = f->next[0];
    memmove(f->next, f->next + 1, sizeof(f->next) - sizeof(f->next[0]));
    return fault != NONE ? fault : f->rest;
}

static void busy_for(unsigned long us)
{
    drive.busy_until = us == FOR_GOOD ? FOR_GOOD : now + us;
}

/* The state ATA gives a drive after a power-on, and may after a reset */
static void drive_reset(struct faults *faults, unsigned long us)
{
    drive.multiple = drive.dma_mode = 0;
    drive.phase = IDLE;
    drive.intrq = false;
    drive.error = 0;
    drive.state_fault = next_fault(faults);
    drive.status = drive.state_fault == NOT_READY ? 0 : STATUS_RDY;
    busy_for(drive.state_fault == STUCK ? FOR_GOOD : us);
}

void ide_power_enable(bool on)
{
    if (on == drive.powered)
        return;
    drive.powered = on;
    if (on)
    {
        if (now - drive.cut_at < drive.shortest_cut)
            drive.shortest_cut = now - drive.cut_at;
        drive.spinning = false;
        drive_reset(&drive.power_ons, drive.on_us);
        return;
    }
    if (drive.dirty)
        wrong("power cut over data the drive hasn't written out");
    if (now - drive.flushed_at < 2 * SECOND)
        wrong("power cut less than 2 s after a flush");
    drive.dirty = false;
    drive.power_cuts++;
    drive.cut_at = now;
}

bool ide_powered(void)
{
    return drive.powered;
}

static void answer_error(uint8_t error)
{
    drive.status = STATUS_RDY | STATUS_ERR;
    drive.error = error;
    drive.phase = IDLE;
    drive.intrq = true;
}

static void move(uint8_t *memory, long sector, long bytes)
{
    if (drive.write)
    {
        memcpy(media[sector], memory, bytes);
        drive.dirty = true;
        drive.writes++;
    }
    else
        memcpy(memory, media[sector], bytes);
}

/* The next block's DRQ, or the end of a command that moved its last */
static void next_block(void)
{
    drive.at = 0;
    drive.block = drive.left < drive.multiple ? drive.left : drive.multiple;
    drive.status = STATUS_RDY | (drive.left ? STATUS_DRQ : 0);
    drive.intrq = true;
    if (!drive.left)
        drive.phase = IDLE;
}

static void dma_done(void)
{
    const long bytes = (long)drive.left * SECTOR_SIZE;

    if (!(IDE0_CFG & 0x8000) || !(IDE_DMA_CONTROL & 1)
        || (long)IDE_DMA_LENGTH + 4 != bytes
        || !(IDE_DMA_CONTROL & 8) != drive.write)
    {
        wrong("a DMA command with the controller not set up for it");
        return;
    }
    if (drive.dma_mode != (0x40 | MODE_UDMA))
        wrong("a DMA command in a mode not set");
    move((uint8_t *)IDE_DMA_ADDR, drive.sector,
         drive.fault == HALFWAY ? bytes / 2 : bytes);
    if (drive.fault == HALFWAY)
    {
        busy_for(FOR_GOOD);
        return;
    }
    drive.status = STATUS_RDY;
    drive.phase = IDLE;
    drive.intrq = drive.fault != LOST_INTRQ;
}

/* What the drive has come to by now */
static void look(void)
{
    now++;
    if (!drive.busy_until || now < drive.busy_until)
        return;
    drive.busy_until = 0;
    if (drive.phase == NO_DATA)
    {
        drive.phase = IDLE;
        drive.intrq = true;
    }
    else if (drive.phase == DATA_IN || drive.phase == DATA_OUT
             || drive.phase == DMA)
    {
        if (drive.fault == ERROR || drive.fault == LATE_ERROR)
            answer_error(0x40);
        else if (drive.phase == DMA)
            dma_done();
        else
            next_block();
    }
}

static bool wide(uint8_t command)
{
    return command == 0x25 || command == 0x29 || command == 0x35
           || command == 0x39;
}

static void transfer(uint8_t command)
{
    const uint8_t *r = drive.reg, *b = drive.before;
    uint64_t lba = r[ATA_SECTOR] | r[ATA_LCYL] << 8 | r[ATA_HCYL] << 16;
    int count = r[ATA_NSECTOR];

    if (wide(command))
    {
        lba |= (uint64_t)b[ATA_SECTOR] << 24 | (uint64_t)b[ATA_LCYL] << 32
               | (uint64_t)b[ATA_HCYL] << 40;
        count |= b[ATA_NSECTOR] << 8;
    }
    else
    {
        lba |= (uint64_t)(r[ATA_SELECT] & 0xf) << 24;
        count = count ? count : 256;
    }
    if (lba == 1)
        lba = FIRST; /* ata_init()'s look for large sectors */
    if (lba < FIRST || lba + count > FIRST + SECTORS)
    {
        wrong("a transfer of sectors not asked for");
        return;
    }
    const bool dma = command == 0xc8 || command == 0xca || command == 0x25
                     || command == 0x35;
    drive.write = command == 0xca || command == 0xc5 || command == 0x35
                  || command == 0x39;
    if (dma)
        drive.dma++;
    else
        drive.pio++;
    if (!dma && !drive.multiple)
    {
        wrong("READ or WRITE MULTIPLE with no multiple mode set");
        return;
    }
    drive.sector = lba - FIRST;
    drive.left = count;
    drive.fault = next_fault(&drive.transfers);
    drive.phase = dma ? DMA : drive.write ? DATA_OUT : DATA_IN;
    if (drive.fault == HALFWAY && !dma)
        drive.fault = STUCK;
    busy_for(drive.fault == STUCK ? FOR_GOOD
             : (drive.fault == LATE_ERROR ? 7 * SECOND : drive.command_us)
               + (drive.spinning ? 0 : drive.spin_us));
    drive.spinning = true;
}

static void command(uint8_t c)
{
    if (drive.busy_until)
        wrong("a command to a busy drive");
    drive.commands++;
    drive.intrq = false;
    drive.error = 0;
    drive.status = STATUS_RDY;
    drive.phase = NO_DATA;
    drive.fault = NONE;
    busy_for(200);
    switch (c)
    {
    case 0xec: /* IDENTIFY */
        if (drive.state_fault == NO_IDENTIFY)
        {
            drive.busy_until = 0;
            answer_error(ERROR_ABRT);
            break;
        }
        drive.phase = DATA_IN;
        drive.sector = -1;
        drive.left = 1;
        if (drive.state_fault == IDENTIFY_STUCK)
            busy_for(FOR_GOOD);
        break;
    case 0xef: /* SET FEATURES */
        if (drive.state_fault == NO_FEATURES)
        {
            drive.busy_until = 0;
            answer_error(ERROR_ABRT);
        }
        else if (drive.reg[ATA_ERROR] == 0x03
                 && (drive.reg[ATA_NSECTOR] & 0xf8) == 0x40)
            drive.dma_mode = drive.reg[ATA_NSECTOR];
        break;
    case 0xc6: /* SET MULTIPLE MODE */
        drive.multiple = drive.reg[ATA_NSECTOR];
        break;
    case 0xf5: /* SECURITY FREEZE LOCK */
        break;
    case 0xe7: case 0xea: case 0xe0: /* FLUSH CACHE, STANDBY IMMEDIATE */
        drive.dirty = false;
        drive.flushed_at = now;
        if (c == 0xe0)
            drive.spinning = false;
        break;
    case 0xe1: /* IDLE IMMEDIATE */
        busy_for(drive.spinning ? 200 : drive.spin_us);
        drive.spinning = true;
        break;
    default:
        transfer(c);
        break;
    }
    if (drive.stuck_from && drive.commands >= drive.stuck_from)
        busy_for(FOR_GOOD);
}

uint8_t sim_in8(int reg)
{
    if (!drive.powered)
    {
        wrong("a register read with the power off");
        return 0;
    }
    look();
    if (reg == ATA_COMMAND || reg == ATA_CONTROL)
    {
        if (reg == ATA_COMMAND)
            drive.intrq = false;
        return drive.busy_until ? STATUS_BSY : drive.status;
    }
    return reg == ATA_ERROR ? drive.error : drive.reg[reg];
}

void sim_out8(int reg, uint8_t value)
{
    if (!drive.powered)
    {
        wrong("a register written with the power off");
        return;
    }
    look();
    if (reg == ATA_COMMAND)
    {
        command(value);
        return;
    }
    if (reg == ATA_CONTROL && (drive.reg[reg] & 4) && !(value & 4))
    {
        drive.soft_resets++;
        drive_reset(&drive.resets, drive.reset_us);
    }
    drive.before[reg] = drive.reg[reg];
    drive.reg[reg] = value;
}

/* The block's next halfword, NULL for one not asked for */
static uint8_t *block_at(enum phase phase)
{
    look();
    if (drive.busy_until || drive.phase != phase
        || !(drive.status & STATUS_DRQ))
    {
        wrong("data moved without DRQ");
        return NULL;
    }
    uint8_t *const from = drive.sector < 0 ? (uint8_t *)words
                                           : (uint8_t *)(media + drive.sector);
    return from + drive.at * 2;
}

static void block_step(void)
{
    if (++drive.at < drive.block * SECTOR_SIZE / 2)
        return;
    if (drive.phase == DATA_OUT)
    {
        drive.dirty = true;
        drive.writes++;
    }
    const bool identify = drive.sector < 0;
    drive.sector += drive.block;
    drive.left -= drive.block;
    busy_for(!identify && drive.block_us ? drive.block_us
             : identify && drive.multiple && drive.state_fault == LEFT_BUSY
             ? FOR_GOOD : 50);
}

uint16_t sim_in16(void)
{
    uint16_t v = 0;
    const uint8_t *p = block_at(DATA_IN);
    if (p)
    {
        if (!drive.block)
            drive.block = 1; /* IDENTIFY's, before any multiple mode */
        memcpy(&v, p, 2);
        block_step();
    }
    return v;
}

void sim_out16(uint16_t v)
{
    uint8_t *p = block_at(DATA_OUT);
    if (p)
    {
        memcpy(p, &v, 2);
        block_step();
    }
}

unsigned long IDE_DMA_CONTROL, IDE_DMA_LENGTH, IDE_DMA_ADDR;
static unsigned long ide0_cfg;

unsigned long *sim_ide0_cfg(void)
{
    static bool within;
    if (!within)
    {
        within = true;
        look();
        within = false;
    }
    ide0_cfg = (ide0_cfg & ~8ul) | (drive.intrq ? 8 : 0);
    return &ide0_cfg;
}

/* ---- the firmware's, as far as ata.c calls it ---- */

void mutex_init(struct mutex *m)   { m->held = 0; }
void mutex_lock(struct mutex *m)   { m->held++; }
void mutex_unlock(struct mutex *m) { m->held--; }
void led(bool on)                  { (void)on; }
bool is_backlight_on(bool always)  { (void)always; return lit; }
bool usb_exclusive_storage(void)   { return false; }
void commit_dcache(void)           { }
void commit_discard_dcache(void)   { }

void panicf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

#include "ata.h"

unsigned long ata_wait_begin(void)            { return now; }
void ata_wait_yield(unsigned long begun)      { (void)begun; yield(); }
void ata_wait_done(void)                      { }
bool ata_wait_may_keep(void)                  { return false; }

bool ata_is_coldstart(void)                   { return false; }
void ata_device_init(void)                    { }
void ata_enable(bool on)                      { (void)on; }
void ata_reset(void)                          { }
void ata_set_pio_timings(int mode)            { (void)mode; }
void ata_dma_set_mode(unsigned char mode)     { (void)mode; }

/* macOS has no aliases, as ata.c's ata_keep_active() is one of ata_spin() */
#define alias(name)
#include ATARETRY_ATA
#undef alias
void ata_keep_active(void)                    { ata_spin(); }
#include ATARETRY_PP

/* ---- the cases ---- */

/* the most a UI waits for the drive before the hang catcher calls it hung */
#define LONGEST_WAIT (HANG_UI_AWAY_S + HANG_ATA_GRACE_S)

static bool verbose;
static uint8_t buffer[256 * SECTOR_SIZE + 16] __attribute__((aligned(16)));

enum kind { FLASH, DISK, OLD_CARD };

/* The user's mSATA SSD (LBA28, a sector to a block, no power management);
   Apple's 1.8" disk (LBA48, 16 sectors); a card with neither a flush nor
   power management, whose power is never cut */
static void identify_words(enum kind kind)
{
    memset(words, 0, sizeof(words));
    words[49] = 0x2f00;
    words[53] = 0x0007;
    words[63] = 0x0007;
    words[64] = 0x0003;
    words[88] = 0x003f;
    if (kind == DISK)
    {
        memcpy(&words[27], "KM", 2); /* "MK...", each word's bytes swapped */
        memcpy(&words[28], "61", 2);
        words[47] = 0x8010;
        words[60] = 0xffff;
        words[61] = 0x0fff;
        words[80] = 0x00f8;
        words[82] = 0x006b;
        words[83] = 0x7408;
        words[85] = 0x0069;
        words[100] = 0x3000;
        words[101] = 0x1bf2;
    }
    else
    {
        words[47] = 0x8001;
        words[60] = 0x9c00;
        words[61] = 0x0ee0;
        words[80] = kind == FLASH ? 0x01fc : 0x0010;
        words[82] = 0x0001;
        words[83] = kind == FLASH ? 0x7400 : 0x4000;
        words[217] = 1;
    }
}

/* The driver as at a boot, with a drive that works, awake */
static void boot(const char *name, enum kind kind)
{
    check_case = name;
    now += 300 * SECOND; /* what the case before left in the driver is past */
    memset(&drive, 0, sizeof(drive));
    drive.flash = kind != DISK;
    drive.on_us = kind == DISK ? 1500000 : 300000;
    drive.reset_us = 20000;
    drive.spin_us = kind == DISK ? 2 * SECOND : 0;
    drive.command_us = kind == DISK ? 12000 : 300;
    drive.shortest_cut = ULONG_MAX;
    identify_words(kind);
    for (int i = 0; i < SECTORS; i++)
        for (int k = 0; k < SECTOR_SIZE; k++)
            media[i][k] = shadow[i][k] = i * 7 + k * 13 + (k >> 8);
    lit = false;
    hung = false;
    ui_left = -1;
    IDE_DMA_CONTROL = 0;
    ide0_cfg = 0;

    ide_power_enable(true);
    drive.on_us = kind == DISK ? 1500000 : 300000;
    ata_state = ATA_BOOT;
    ata_lba48 = false;
    canflush = true;
    power_off_tick = 0;
    power_on_ms = 0;
    trouble_tick = -1000 * HZ;
    CHECK_EQ(ata_init(), 0);
    CHECK_EQ(ata_state, ATA_ON);
#ifdef MAX_PHYS_SECTOR_SIZE
    ata_set_phys_sector_mult(4); /* 2048-byte sectors, as disk.c asks */
    CHECK_EQ(phys_sector_mult, 2);
    CHECK_EQ(ata_read_sectors(FIRST, 2, buffer), 0); /* the disk spins */
#else
    CHECK_EQ(ata_read_sectors(FIRST, 1, buffer), 0);
#endif
    memset(&counters, 0, sizeof(counters));
    drive.dma = drive.pio = drive.commands = drive.soft_resets = 0;
    drive.power_cuts = drive.writes = 0;
}

static double took;

static void done(const char *what, int rc, unsigned long from)
{
    took = (double)(now - from) / SECOND;
    if (verbose)
        printf("  %-46s %-14s %6d %8.2f s  resets %d, cuts %d%s\n", check_case,
               what, rc, took, drive.soft_resets, drive.power_cuts,
               hung ? ", HANG" : "");
    CHECK_EQ(ata_mutex.held, 0);
}

static int read_at(long sector, int count, int odd)
{
    const unsigned long from = now;
    memset(buffer, 0xee, sizeof(buffer));
    const int rc = ata_read_sectors(FIRST + sector, count, buffer + odd);
    done("read", rc, from);
    if (!rc)
        CHECK(!memcmp(buffer + odd, shadow[sector], count * SECTOR_SIZE));
    return rc;
}

static int write_at(long sector, int count)
{
    static uint8_t seed;
    const unsigned long from = now;
    seed += 31;
    for (int i = 0; i < count * SECTOR_SIZE; i++)
        buffer[i] = i * 3 + seed + (i >> 7);
    const int rc = ata_write_sectors(FIRST + sector, count, buffer);
    done("write", rc, from);
    if (!rc)
        memcpy(shadow[sector], buffer, count * SECTOR_SIZE);
    return rc;
}

/* nothing but what was written has changed */
static void check_media(void)
{
    CHECK(!memcmp(media, shadow, sizeof(media)));
}

static void put_to_sleep(void)
{
    ata_sleepnow();
    CHECK_EQ(ata_state, ATA_SLEEPING);
}

static void put_off(void)
{
    unsigned int active = 0;
    put_to_sleep();
    sleep(3 * HZ);
    ata_event(Q_STORAGE_TICK, (intptr_t)&active);
    CHECK_EQ(ata_state, ATA_OFF);
    CHECK(!drive.powered);
    sleep(HZ);
    drive.power_cuts = 0;
    drive.shortest_cut = ULONG_MAX;
}

/* A transfer whose drive gives no answer: retried once, the reset's modes set
   again (or the drive's own checks end it as wrong), by PIO */
static void missed_interrupts(void)
{
    static const enum fault kinds[] = { LOST_INTRQ, HALFWAY, STUCK };

    for (int k = 0; k < 3; k++)
    {
        boot("read, INTRQ missed once", FLASH);
        drive.transfers.next[0] = kinds[k];
        CHECK_EQ(read_at(100, 64, 0), 0);
        CHECK(took > 10 && took < 11);
        CHECK_EQ(counters.retried[3], 1);
        CHECK_EQ(counters.failed[6], 0);
        CHECK_EQ(drive.dma, 1);
        CHECK_EQ(drive.pio, 1);
        CHECK_EQ(drive.soft_resets, 1);
        /* DMA again after it */
        CHECK_EQ(read_at(200, 64, 0), 0);
        CHECK_EQ(drive.dma, 2);
        CHECK(took < 1);

        boot("write, INTRQ missed once", FLASH);
        drive.transfers.next[0] = kinds[k];
        CHECK_EQ(write_at(100, 64), 0);
        CHECK(took > 10 && took < 11);
        check_media();

        /* a sector within a larger one is read, changed and written back; the
           read's INTRQ is missed */
        boot("write of a part, its read's INTRQ missed", FLASH);
        drive.transfers.next[0] = kinds[k];
        CHECK_EQ(write_at(21, 1), 0);
        CHECK(took < 11);
        check_media();

        boot("disk's read, INTRQ missed once", DISK);
        drive.transfers.next[0] = kinds[k];
        CHECK_EQ(read_at(100, 256, 0), 0);
        CHECK(took > 10 && took < 11);
    }

    /* the most transfers a write has: a read and a write of the part at each
       end, and the whole sectors between */
    boot("write in five, INTRQ missed in each", FLASH);
    for (int i = 0; i < 10; i += 2)
        drive.transfers.next[i] = LOST_INTRQ; /* and not in the retry after */
    CHECK_EQ(write_at(103, 8), 0);
    CHECK(took < 51);
    check_media();

    boot("read, no answer twice", FLASH);
    drive.transfers.next[0] = LOST_INTRQ;
    drive.transfers.next[1] = STUCK;
    ui_left = sim_tick();
    CHECK(read_at(100, 64, 0) < 0);
    CHECK(took > 25 && took < 26);
    CHECK(!hung); /* the reset at 10 s gives the UI its longer limit */
    ui_left = -1;
    CHECK_EQ(drive.dma + drive.pio, 2);
    CHECK_EQ(counters.failed[4], 1);
    CHECK_EQ(read_at(100, 64, 0), 0); /* reset, it reads again */

    boot("every INTRQ missed", FLASH);
    drive.transfers.rest = LOST_INTRQ; /* PIO doesn't miss it */
    for (int i = 0; i < 3; i++)
    {
        CHECK_EQ(read_at(100 + i * 64, 64, 0), 0);
        CHECK(took < 11);
    }
    CHECK_EQ(counters.retried[3], 3);

    boot("no answer to anything", FLASH);
    drive.transfers.rest = STUCK;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK(took < 26);
    CHECK(write_at(100, 64) < 0);
    CHECK(took < 12); /* the read's last try had their time */

    boot("no answer, nor to the reset", FLASH);
    drive.transfers.rest = STUCK;
    drive.resets.rest = STUCK;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK_EQ(drive.dma + drive.pio, 1);
    CHECK_EQ(drive.soft_resets, 1);
    CHECK(took > 280 && took < 281); /* the reset's 9 waits */
}

/* PIO's waits, as a disk's writes and a read to an odd address have */
static void stuck_pio(void)
{
    boot("disk's write, busy for good once", DISK);
    drive.transfers.next[0] = STUCK;
    CHECK_EQ(write_at(100, 64), 0);
    CHECK(took > 30 && took < 31);
    CHECK_EQ(counters.retried[1], 1);
    check_media();

    boot("disk's write, busy for good always", DISK);
    drive.transfers.rest = STUCK;
    CHECK(write_at(100, 64) < 0);
    CHECK_EQ(drive.pio, 2);
    CHECK(took > 45 && took < 46);

    boot("odd address, busy for good once", FLASH);
    drive.transfers.next[0] = STUCK;
    CHECK_EQ(read_at(100, 64, 1), 0);
    CHECK(took > 30 && took < 31);
}

/* A slow answer is an answer: no reset for it, and an error that came late
   isn't asked for again */
static void slow_disks(void)
{
    boot("disk's read, 9 s", DISK);
    drive.command_us = 9 * SECOND;
    CHECK_EQ(read_at(100, 64, 0), 0);
    CHECK_EQ(drive.soft_resets, 0);

    /* past the wait for INTRQ, but not the retry's for BSY */
    boot("disk's read, 12 s", DISK);
    drive.command_us = 12 * SECOND;
    CHECK_EQ(read_at(100, 64, 0), 0);
    CHECK_EQ(drive.soft_resets, 1);

    boot("disk's write, 25 s", DISK);
    drive.command_us = 25 * SECOND;
    CHECK_EQ(write_at(100, 64), 0);
    CHECK_EQ(drive.soft_resets, 0);

    boot("disk's first read, a spin-up of 9 s", DISK);
    drive.spin_us = 9 * SECOND;
    put_to_sleep();
    CHECK_EQ(read_at(100, 64, 0), 0);
    CHECK_EQ(drive.soft_resets, 1); /* the wake's */
    put_off();
    CHECK_EQ(read_at(200, 64, 0), 0);
    CHECK_EQ(drive.soft_resets, 1);

    /* the spin-up has used up the tries' time, not the drive */
    boot("disk's spin-up of 9 s, then an error", DISK);
    drive.spin_us = 9 * SECOND;
    put_to_sleep();
    drive.transfers.next[0] = ERROR;
    CHECK_EQ(write_at(100, 16), 0);
    put_to_sleep();
    drive.transfers = (struct faults){ .next = { ERROR } };
    CHECK_EQ(read_at(100, 16, 0), 0);
    CHECK(took < 10);

    boot("disk's bad sector, an error after 7 s", DISK);
    drive.transfers.rest = LATE_ERROR;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK_EQ(drive.dma + drive.pio, 1);
    CHECK(took > 7 && took < 8);

    boot("disk's bad sector, an error at once", DISK);
    drive.transfers.rest = ERROR;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK(took > 5 && took < 6);

    boot("disk's error, three times", DISK);
    drive.transfers.next[0] = drive.transfers.next[1]
        = drive.transfers.next[2] = ERROR;
    CHECK_EQ(read_at(100, 64, 0), 0);
    CHECK_EQ(drive.dma, 4); /* answered with errors, a read stays with DMA */
}

/* A last try has one limit for all its blocks, and those in a row share it */
static void slow_blocks(void)
{
    static const struct { enum kind kind; int block_ms; } slow[] = {
        { DISK, 3000 }, { DISK, 6000 }, { FLASH, 1000 }, { FLASH, 200 },
    };

    for (int i = 0; i < 4; i++)
    {
        boot("no answer, then blocks too slow", slow[i].kind);
        drive.transfers.next[0] = STUCK;
        drive.block_us = slow[i].block_ms * 1000ul;
        ui_left = sim_tick();
        CHECK(read_at(100, 256, 0) < 0);
        CHECK(took < 26);
        CHECK(!hung);
        CHECK_EQ(drive.dma + drive.pio, 2);
    }

    /* slow, but within it */
    boot("no answer, then slow blocks", DISK);
    drive.transfers.next[0] = STUCK;
    drive.block_us = 850000;
    CHECK_EQ(read_at(100, 256, 0), 0);
    CHECK(took > 23 && took < 25);

    /* the first try has none: as long as the blocks come */
    boot("disk's write, 6 s a block", DISK);
    drive.block_us = 6 * SECOND;
    CHECK_EQ(write_at(100, 256), 0);
    CHECK(took > 96 && took < 97);
    CHECK_EQ(drive.soft_resets, 0);
    check_media();
    CHECK_EQ(read_at(100, 256, 1), 0);
    CHECK_EQ(drive.soft_resets, 0);

    for (int request = 0; request < 2; request++)
    {
        boot(request ? "a request in three on a bad stretch"
                     : "three reads on a bad stretch", DISK);
        for (int i = 0; i < 10; i += 2)
            drive.transfers.next[i] = STUCK;
        drive.block_us = 14 * SECOND;
        ui_left = sim_tick();
        if (request)
            read_at(101, 4, 0);
        else
            for (int i = 0; i < 3; i++)
                CHECK_EQ(read_at(100 + i * 2, 2, 0) < 0, i > 0);
        CHECK(!hung);
        /* after two minutes a try has its full time again */
        ui_left = -1;
        sleep(120 * HZ);
        memset(&drive.transfers, 0, sizeof(drive.transfers));
        drive.transfers.next[0] = STUCK;
        CHECK_EQ(read_at(200, 2, 0), 0);
    }

    /* the resets' time is counted too, the one after the last try's as well */
    for (int stuck = 0; stuck < 2; stuck++)
    for (int s = 5; s <= 30; s += 5)
    {
        boot(stuck ? "no answer to anything, resets slow"
                   : "INTRQ missed, the reset slow", DISK);
        drive.reset_us = s * SECOND - SECOND / 10;
        if (stuck)
            drive.transfers.rest = STUCK;
        else
            drive.transfers.next[0] = LOST_INTRQ;
        ui_left = sim_tick();
        CHECK_EQ(read_at(100, 64, 0) == 0, !stuck && s <= 15);
        CHECK(!hung);
        CHECK(took < 10 + s + 15);

        boot("the same after a wake of 25 s", DISK);
        put_off();
        drive.on_us = 23 * SECOND;
        drive.reset_us = s * SECOND;
        if (stuck)
            drive.transfers.rest = STUCK;
        else
            drive.transfers.next[0] = LOST_INTRQ;
        ui_left = sim_tick();
        read_at(100, 64, 0);
        CHECK(!hung || 35 + s >= LONGEST_WAIT);
    }
}

/* ata_transfer_sectors()'s own error, without the part ata-common.c adds */
static int transfer_error(int rc)
{
#ifdef MAX_PHYS_SECTOR_SIZE
    return rc / 10;
#else
    return rc;
#endif
}

/* A wake that fails has the power cut for a second and put back, once */
static void failed_wakes(void)
{
    static const struct { enum fault fault; int step; } steps[] = {
        { STUCK, -1 }, { NOT_READY, -5 }, { NO_IDENTIFY, -5 },
        { IDENTIFY_STUCK, -5 }, { NO_FEATURES, -80 },
    };
    const int faults = sizeof(steps) / sizeof(steps[0]);
    for (int kind = FLASH; kind <= DISK; kind++)
    for (int s = 0; s < faults; s++)
    for (int write = 0; write < 2; write++)
    {
        const int sector = write ? 121 : 100, count = write ? 1 : 64;

        boot("power-on failed once", kind);
        CHECK_EQ(write_at(300, 8), 0);
        put_off();
        drive.power_ons.next[0] = steps[s].fault;
        CHECK_EQ(write ? write_at(sector, count)
                       : read_at(sector, count, 0), 0);
        CHECK(took < 37);
        CHECK_EQ(drive.power_cuts, 1);
        CHECK(drive.shortest_cut >= SECOND);
        CHECK_EQ(counters.wakes_again, 1);
        CHECK(counters.wake_from_off);
        CHECK_EQ(counters.wake_steps[0], steps[s].step);
        CHECK_EQ(counters.wake_steps[1], 0);
        CHECK_EQ(counters.failed[1], 0);
        CHECK_EQ(ata_state, ATA_ON);
        check_media();

        boot("power-on failed always", kind);
        put_off();
        drive.power_ons.rest = steps[s].fault;
        const int rc = write ? write_at(sector, count)
                             : read_at(sector, count, 0);
        CHECK_EQ(transfer_error(rc), steps[s].step * 100 - 2);
        CHECK(took < LONGEST_WAIT);
        CHECK_EQ(drive.power_cuts, 1);
        CHECK_EQ(counters.failed[1], 1);
        CHECK_EQ(counters.wake_steps[1], steps[s].step);
        CHECK_EQ(ata_state, ATA_OFF);
        /* one that refuses has its power cut again for the next; one busy is
           given two minutes to be ready before that */
        drive.power_ons.rest = NONE;
        if (steps[s].fault != NO_IDENTIFY && steps[s].fault != NO_FEATURES)
        {
            CHECK(read_at(100, 64, 0) < 0);
            CHECK_EQ(drive.power_cuts, 1);
            CHECK(took < 31);
            sleep(120 * HZ);
        }
        CHECK_EQ(read_at(100, 64, 0), 0);
        CHECK_EQ(drive.power_cuts, 2);

        boot("wake from sleep failed once", kind);
        CHECK_EQ(write_at(300, 8), 0);
        put_to_sleep();
        drive.resets.next[0] = steps[s].fault;
        CHECK_EQ(write ? write_at(sector, count)
                       : read_at(sector, count, 0), 0);
        CHECK(took < 37);
        CHECK_EQ(drive.power_cuts, 1);
        CHECK(!counters.wake_from_off);
        check_media();

        boot("wake from sleep failed, by power too", kind);
        put_to_sleep();
        drive.resets.next[0] = drive.power_ons.next[0] = steps[s].fault;
        CHECK((write ? write_at(sector, count)
                     : read_at(sector, count, 0)) < 0);
        CHECK(took < LONGEST_WAIT);
        CHECK_EQ(ata_state, ATA_OFF);
        sleep(120 * HZ);
        CHECK_EQ(read_at(100, 64, 0), 0);
    }

    /* a sleep that leads to no power-off cuts none: its data may be unwritten */
    boot("wake from sleep failed, power never cut", OLD_CARD);
    CHECK_EQ(write_at(300, 8), 0);
    put_to_sleep();
    drive.resets.next[0] = STUCK;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK_EQ(drive.power_cuts, 0);
    CHECK_EQ(counters.wakes_again, 0);
}

/* A drive that takes longer after a power-on than both tries of a wake wait:
   the next ones go on with that power-on, and so find it ready */
static void slow_wakes(void)
{
    static const struct { int ready_s, wakes; } times[] = {
        { 20, 1 }, { 35, 2 }, { 60, 3 }, { 100, 4 },
    };

    for (int kind = FLASH; kind <= DISK; kind++)
    for (int t = 0; t < 4; t++)
    {
        boot("a drive ready long after its power-on", kind);
        CHECK_EQ(write_at(300, 8), 0);
        put_off();
        drive.on_us = times[t].ready_s * SECOND;
        int wakes = 1;
        while (read_at(100, 64, 0) < 0 && wakes < 9)
        {
            CHECK(took < LONGEST_WAIT);
            CHECK_EQ(ata_state, ATA_OFF);
            wakes++;
        }
        CHECK_EQ(wakes, times[t].wakes);
        CHECK_EQ(drive.power_cuts, wakes > 1);
        CHECK_EQ(write_at(200, 64), 0);
        check_media();
        /* the usual wake again */
        put_off();
        drive.on_us = 300000;
        CHECK_EQ(read_at(100, 64, 0), 0);
        CHECK(took < 4);
    }

    /* found ready, it reads at once: no sign of flash (ata_flash.h) */
    boot("a disk of no known model, ready long after its power-on", DISK);
    memset(&words[27], 0, 40);
    words[27] = 'A' << 8 | 'B';
    CHECK_EQ(ata_soft_reset(), 0); /* its words read again */
    put_off();
    drive.on_us = 35 * SECOND;
    drive.spin_us = SECOND / 4;
    CHECK(read_at(100, 64, 0) < 0);
    sleep(60 * HZ);
    CHECK_EQ(read_at(100, 64, 0), 0);
    CHECK(took > 0.4 && took < 0.9);
    CHECK_EQ(ata_power_on_ms(), 0);
    CHECK(!ata_flash_by_power_on());
}

/* As the screen lights: the storage thread wakes flash, and the UI, back from
   its button at once, waits for the disk's lock */
static void wakes_ahead(void)
{
    static const enum fault faults[] = { STUCK, NO_IDENTIFY, IDENTIFY_STUCK };

    for (int f = 0; f < 3; f++)
    for (int always = 0; always < 2; always++)
    for (int kind = FLASH; kind <= DISK; kind++)
    {
        boot(always ? "wake ahead failed always" : "wake ahead failed once",
             kind);
        put_off();
        if (always)
            drive.power_ons.rest = faults[f];
        else
            drive.power_ons.next[0] = faults[f];
        const unsigned long from = now;
        ui_left = sim_tick() + 5;
        ata_event(Q_STORAGE_WAKE_AHEAD, kind == DISK);
        done("wake ahead", 0, from);
        CHECK(!hung);
        CHECK_EQ(ata_state, always ? ATA_OFF : ATA_ON);
        CHECK_EQ(counters.wakes_again, 1);
        ui_left = -1;
        drive.power_ons.rest = NONE;
        sleep(120 * HZ);
        CHECK_EQ(read_at(100, 64, 0), 0);
    }
}

/* A UI that began to wait just after a wake did still has its longer limit
   once the wake, or the spin-up in the transfer after it, has ended */
static void long_waits(void)
{
    static const struct { const char *name; int on_s, reset_s, spin_s; }
        waits[] = { { "power-on of 25 s", 25, 0, 0 },
                    { "reset of 25 s", 0, 25, 0 },
                    { "spin-up of 25 s", 0, 0, 25 } };

    for (int kind = FLASH; kind <= DISK; kind++)
    for (int w = 0; w < 3; w++)
    for (int ahead = 0; ahead < 2; ahead++)
    {
        if (kind == FLASH && waits[w].spin_s)
            continue;
        boot(waits[w].name, kind);
        lit = waits[w].reset_s;
        if (waits[w].on_s)
            put_off();
        else
            put_to_sleep();
        if (waits[w].on_s)
            drive.on_us = waits[w].on_s * SECOND;
        if (waits[w].reset_s)
            drive.reset_us = waits[w].reset_s * SECOND;
        if (waits[w].spin_s)
            drive.spin_us = waits[w].spin_s * SECOND;
        ui_left = sim_tick() + 5;
        if (ahead)
        {
            const unsigned long from = now;
            ata_event(Q_STORAGE_WAKE_AHEAD, kind == DISK);
            done("wake ahead", 0, from);
        }
        else
            CHECK_EQ(write_at(200, 64), 0); /* another thread's; a disk's
                                               is by PIO, with no limit of
                                               10 s for INTRQ */
        CHECK(took > 25 && took < 28);
        CHECK_EQ(ata_state, ATA_ON);
        CHECK_EQ(read_at(100, 64, 0), 0);
        CHECK(!hung);
        CHECK_EQ(drive.power_cuts, 0);
    }

    boot("a wake that fails with no second try", FLASH);
    put_off();
    drive.power_ons.rest = STUCK;
    CHECK(read_at(100, 64, 0) < 0);
    ui_left = sim_tick() + 5;
    CHECK(read_at(100, 64, 0) < 0);
    CHECK(took > 30 && took < 31);
    sleep(1);
    CHECK(!hung);

    boot("a drive busy again after its wake", FLASH);
    put_off();
    drive.power_ons.next[0] = LEFT_BUSY;
    ui_left = sim_tick() + HZ; /* the wake over */
    CHECK_EQ(transfer_error(read_at(100, 64, 0)), -3);
    CHECK(took > 30 && took < 31);
    sleep(1);
    CHECK(!hung);
}

#ifdef MAX_PHYS_SECTOR_SIZE
/* ata_init()'s read of sector 1 wakes the drive anew: failed for good, the
   setup ends with an error rather than go on in modes the cut has lost */
static void boot_read(void)
{
    boot("boot, the read of sector 1 can't wake the drive", DISK);
    words[106] = 0x6001;
    ata_state = ATA_BOOT;
    CHECK_EQ(ata_init(), 0);
    CHECK_EQ(phys_sector_mult, 1);

    /* its IDENTIFY, freeze lock and five features go well */
    drive.commands = 0;
    drive.stuck_from = 8;
    drive.power_ons.rest = STUCK;
    ata_state = ATA_BOOT;
    CHECK_EQ(ata_init(), -72);
    CHECK_EQ(ata_state, ATA_OFF);
}
#endif

static unsigned int rnd_state = 1;
static unsigned int rnd(unsigned int n)
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return (rnd_state >> 16) % n;
}

/* Reads and writes of any part among sleeps, power-offs and faults, one at a
   time: each is retried, and the media is as written */
static void any_order(void)
{
    static const enum fault transfers[] = { NONE, LOST_INTRQ, HALFWAY, STUCK,
                                            ERROR };
    static const enum fault wakes[] = { NONE, STUCK, NOT_READY, NO_IDENTIFY,
                                        NO_FEATURES, IDENTIFY_STUCK };

    for (int kind = FLASH; kind <= DISK; kind++)
    {
        boot("any order", kind);
        const bool said = verbose;
        verbose = false;
        for (int i = 0; i < 3000; i++)
        {
            const int count = 1 + rnd(40), sector = rnd(SECTORS - count);

            memset(&drive.transfers, 0, sizeof(drive.transfers));
            memset(&drive.power_ons, 0, sizeof(drive.power_ons));
            memset(&drive.resets, 0, sizeof(drive.resets));
            lit = rnd(2);
            switch (ata_state == ATA_ON ? rnd(4) : 3)
            {
            case 0: put_to_sleep(); break;
            case 1: lit = false; put_off(); break;
            default: break;
            }
            /* one fault each, as another in its retry may fail it */
            if (ata_state == ATA_OFF && rnd(2))
                drive.power_ons.next[0] = wakes[rnd(6)];
            else if (ata_state == ATA_SLEEPING && rnd(2))
                drive.resets.next[0] = wakes[rnd(6)];
            else
                drive.transfers.next[0] = transfers[rnd(5)];
            if (rnd(2))
                CHECK_EQ(read_at(sector, count, rnd(3)), 0);
            else
                CHECK_EQ(write_at(sector, count), 0);
            if (check_failed)
                break;
        }
        verbose = said;
        check_media();
    }
}

int main(int argc, char **argv)
{
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    check_time_limit(60);
    missed_interrupts();
    stuck_pio();
    slow_disks();
    slow_blocks();
    failed_wakes();
    slow_wakes();
    wakes_ahead();
    long_waits();
#ifdef MAX_PHYS_SECTOR_SIZE
    boot_read();
#endif
    any_order();
    return check_done(ATARETRY_LABEL);
}
