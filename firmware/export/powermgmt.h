/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Heikki Hannikainen, Uwe Freese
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
#ifndef _POWERMGMT_H_
#define _POWERMGMT_H_

#include <stdbool.h>
#include "config.h"

#define POWER_HISTORY_LEN 2*60   /* 2 hours of samples, one per minute */

enum charge_state_type
{
    /* sorted by increasing charging current (do not change!) */
#if CONFIG_CHARGING >= CHARGING_MONITOR
    CHARGE_STATE_DISABLED = -2, /* Disable charger use (safety measure) */
    CHARGE_STATE_ERROR = -1,    /* Some error occurred that should not allow
                                   turning on the charger again by software
                                   without user intervention (ie. replug) */
#endif
    DISCHARGING = 0,
#if CONFIG_CHARGING >= CHARGING_MONITOR
    TRICKLE,         /* For NiCd, battery maintenence phase */
                     /* For LiIon, low-current precharge phase */
    TOPOFF,          /* For NiCd, waiting for dead zone */
                     /* For LiIon, constant voltage phase */
    CHARGING,        /* For NiCd, main charge phase */
                     /* For LiIon, constant current phase */
#endif
};

/* tells what the charger is doing */
extern enum charge_state_type charge_state;

#if CONFIG_CHARGING
/*
 * Flag that the charger has been plugged in/removed: this is set for exactly
 * one time through the power loop when the charger has been plugged in.
 */
enum charger_input_state_type
{
    NO_CHARGER = 0,     /* No charger is present */
    CHARGER_UNPLUGGED,  /* Transitional state during CHARGER=>NO_CHARGER */
    CHARGER_PLUGGED,    /* Transitional state during NO_CHARGER=>CHARGER */
    CHARGER             /* Charger is present */
};

/* tells the state of the charge input */
extern enum charger_input_state_type charger_input_state;

#if CONFIG_CHARGING >= CHARGING_MONITOR && !defined(BOOTLOADER)
/* The charger's input and the charge since boot, for health.log, as the power
   thread's steps find them: a change shorter than a step is missed. */
#define HAVE_CHARGE_LOG
struct charge_log
{
    unsigned int came, went;  /* the input's power, SYS_CHARGER_*'s changes */
    unsigned int began;       /* the charge */
    unsigned int stopped;     /* the charge, the power still there */
    unsigned long powered, charging, fast; /* ticks with the power there, of
                                 those charging, and of those allowed 500 mA */
};
const struct charge_log *powermgmt_charge_log(void);
#endif

/* Power input status saved on the power thread each loop */
extern unsigned int power_thread_inputs;

#endif /* CONFIG_CHARGING */

enum shutdown_type
{
    SHUTDOWN_POWER_OFF,
    SHUTDOWN_REBOOT,
};

#if CONFIG_CHARGING == CHARGING_TARGET
/* Include target-specific definitions */
#include "powermgmt-target.h"
#endif

/* Start up power management thread */
void powermgmt_init(void) INIT_ATTR;
/* load user battery levels */
#define BATTERY_LEVELS_USER    ROCKBOX_DIR"/battery_levels.cfg"
void init_battery_tables(void) INIT_ATTR;

#if CONFIG_CHARGING && !defined(CURRENT_MAX_CHG)
#define CURRENT_MAX_CHG   350  /* maximum charging current */
#endif

#ifndef BATT_AVE_SAMPLES
/* slw filter constant unless otherwise specified */
#define BATT_AVE_SAMPLES 128
#endif

#ifndef BATT_CURRENT_AVE_SAMPLES
/* semi arbitrary but needs to be 'large' for the time estimation algorithm */
#define BATT_CURRENT_AVE_SAMPLES 128
#endif

#ifndef POWER_THREAD_STEP_TICKS
/* 2HZ sample rate unless otherwise specified */
#define POWER_THREAD_STEP_TICKS (HZ/2)
#endif

struct battery_tables_t {
    unsigned short * const history;
    unsigned short * const disksafe;
    unsigned short * const shutoff;
    unsigned short * const discharge;
#if CONFIG_CHARGING
    unsigned short * const charge;
#endif
    const unsigned short elems;
    bool isdefault;
};

/* Returns battery status, filtered for runtime estimation */
int battery_level(void); /* percent */
int battery_time(void); /* minutes */
int battery_voltage(void); /* filtered batt. voltage in millivolts */
/* the last raw reading, mV; -1 before the first */
int battery_voltage_read(void);
int battery_current(void); /* battery current in milliamps
                            * (may just be a rough estimate) */

/* Implemented by the target, unfiltered */
int _battery_level(void); /* percent */
int _battery_time(void); /* minutes */
int _battery_voltage(void); /* voltage in millivolts */
int _battery_current(void); /* (dis)charge current in milliamps */

#if CONFIG_CHARGING >= CHARGING_TARGET
void powermgmt_init_target(void);
void charging_algorithm_close(void);
void charging_algorithm_step(void);
#endif

#ifdef HAVE_BATTERY_SWITCH
unsigned int input_millivolts(void); /* voltage that device is running from */
#endif /* HAVE_BATTERY_SWITCH */

#if defined(HAVE_BATTERY_SWITCH) || defined(HAVE_RESET_BATTERY_FILTER)
/* Set the filtered battery voltage (to adjust it before beginning a charge
 * cycle for instance where old, loaded readings will likely be invalid).
 * Also readjust when battery switch is opened or closed.
 */
void reset_battery_filter(int millivolts);
#endif /* HAVE_BATTERY_SWITCH || HAVE_RESET_BATTERY_FILTER */

/* The level shown holds still on battery (powermgmt.c's level_hold()); its
 * fall is paced by CURRENT_MAX_DRAW, the target's largest draw in mA. */
#if defined(CURRENT_MAX_DRAW) && !defined(BOOTLOADER) && \
    CONFIG_CHARGING >= CHARGING_MONITOR && \
    (CONFIG_BATTERY_MEASURE == VOLTAGE_MEASURE)
#define HAVE_BATTERY_LEVEL_HOLD
#endif

#ifdef HAVE_BATTERY_LEVEL_HOLD
/* .resume.cfg's "battery shown": the level shown when a power-off, restart or
   ROLO was requested (battery_level_keep()), plus BATTERY_LEVEL_KEPT_INPUT
   after a power-off on a power input (HAVE_POWEROFF_WHILE_CHARGING); -1 for
   none, as at every other save. */
extern int battery_level_kept;
#define BATTERY_LEVEL_KEPT_INPUT 1000
/* At boot, after .resume.cfg is read: shows the kept level again at once
   unless the last session crashed; once the filter settles, the measurement
   replaces it if more than 20 % off. A level kept on a power input counts
   only at a boot on one while charging. Sets battery_level_kept to -1. */
void battery_level_restore(bool crashed);
/* Keeps the level shown for the next boot (battery_level_kept). The shutdown
   calls it; on a power input it marks the level at a classic's power-off,
   keeps it plain at a classic's restart and drops it on the other models. A
   ROLO's caller calls it too, writes it with the status and sets
   battery_level_kept to -1 if the restart fails. */
void battery_level_keep(void);
/* For health.log: what battery_level_restore() did with the level kept */
enum battery_boot_use
{
    BATTERY_BOOT_UNREAD,       /* not run yet */
    BATTERY_BOOT_NONE,         /* none kept */
    BATTERY_BOOT_SHOWN,        /* shown at once */
    BATTERY_BOOT_CRASHED,      /* not: the last session ended in a crash */
    BATTERY_BOOT_LATE,         /* not: the hold had begun */
    BATTERY_BOOT_ON_BATTERY,   /* not: kept on an input, the boot on battery */
    BATTERY_BOOT_NOT_CHARGING, /* not: kept on an input, the charger not
                                  charging */
};
/* battery_level_restore()'s run: when, the level (-1 for none), whether kept
   on a power input, the use, power_input_status()'s bits as the power thread
   last read them, and charging_state() */
struct battery_boot
{
    long tick;
    int level;
    bool input;
    enum battery_boot_use use;
    unsigned int inputs;
    bool charging;
};
const struct battery_boot *battery_level_boot(void);
/* For health.log: level, the compensated filter's on level_table; stock, the
   plain filter's on the target's tables; the compensation, mV, and its
   resistance, mOhm. Returns false while battery_levels.cfg's tables are in
   use, which are not compensated. */
bool battery_level_comp(int *level, int *stock, int *comp_mv, int *r_mohm);
#endif

/* read unfiltered battery info */
void battery_read_info(int *voltage, int *level);

/* Tells if the battery level is safe for disk writes */
bool battery_level_safe(void);

void set_poweroff_timeout(int timeout);
#if BATTERY_CAPACITY_INC > 0
void set_battery_capacity(int capacity); /* set local battery capacity value */
#endif
int get_battery_capacity(void); /* get local battery capacity value */

void set_sleeptimer_duration(int minutes);
bool get_sleep_timer_active(void);
int get_sleep_timer(void);
/* The Sleep Timer runs out now, as at the end of its minutes: for the app's
   End of Chapter, whose music has paused or ended by itself (playback.c) */
void sleep_timer_run_out(void);
void set_keypress_restarts_sleep_timer(bool enable);
void handle_auto_poweroff(void);
void set_car_adapter_mode(bool setting);
void reset_poweroff_timer(void);
#ifdef HAVE_IDLE_SLEEP
/* A held Play: sleep with the music paused. Callable from the button tick. */
void sys_sleep(void);
/* A Play held past that sleep: power off from it, all saved. From the button
   tick; on a power input the iPod stays asleep. */
void sys_sleep_poweroff(void);
/* Turn Off After Sleep: hours of sleep on battery before the power-off, -1
   for never. Under 20 % it powers off after 10 minutes regardless. */
void set_sleep_poweroff(int hours);
/* Whether a press ending now may have begun in the sleep and woken the iPod:
   still asleep, or awake for under a second, which covers a press shorter
   than REPEAT_START plus the waking step (POWER_THREAD_STEP_TICKS). A menu's
   Sleep or Turn Off then ignores the Select that woke it. */
bool powermgmt_waking(void);
bool powermgmt_asleep(void);
/* auto_sleep: the idle sleep and its power-off; lower_clock: the lower clock
   while asleep (SLEEP_LOWER_CLOCK_DEFAULT) */
void powermgmt_set_sleep_options(bool auto_sleep, bool lower_clock);
/* power thread only: enters or ends the sleep */
void powermgmt_sleep_now(bool on);
#ifdef HAVE_SLEEP_32KHZ
/* misc.c reports SYS_SLEEP_FLUSH's flush done, with its event's data; the
   32 kHz sleep waits for it */
void powermgmt_sleep_flushed(long flush);
#endif
#endif
#ifdef HAVE_SLEEP_LOG
/* A sleep's battery for health.log: at its start, each hour on battery and
   at its end. The power thread keeps numbers only. */
#define SLEEP_LOG_HOURS 24
#define SLEEP_LOG_KEPT  2   /* ended sleeps not yet written */
enum
{
    SLEEP_BY_OTHER = 0,
    SLEEP_BY_IDLE,
    SLEEP_BY_PLAY,          /* sys_sleep(): a held Play or a menu */
    SLEEP_BY_TIMER,         /* the Sleep Timer */
};
enum
{
    SLEEP_END_USE = 0,      /* woken: a use, music, a power input */
    SLEEP_END_ASLEEP,       /* going on: USB connected meanwhile */
    SLEEP_END_OFF,          /* going on, a power-off on its way: */
    SLEEP_END_OFF_HOURS,    /* ...Turn Off After Sleep's hours */
    SLEEP_END_OFF_LOW,      /* ...a low battery's 10 minutes */
    SLEEP_END_OFF_HELD,     /* ...a Play held on */
};
struct sleep_log_battery
{
    short mv;               /* the filter's voltage */
    signed char shown;      /* the level shown, % */
    signed char measured;   /* the voltage's level, %; -1 unknown */
};
struct sleep_log
{
    long begun, ended;      /* current_tick; a running sleep's copy
                               ends now */
    unsigned char cause;    /* SLEEP_BY_ */
    unsigned char end;      /* SLEEP_END_ */
    unsigned char off_why;  /* the power-off it asked for, SLEEP_END_OFF_ */
    bool powered;           /* on a power input at some time of it */
    unsigned char hours;    /* hourly_mv taken, on battery from its start */
    struct sleep_log_battery start, stop;
    short hourly_mv[SLEEP_LOG_HOURS];
#ifdef HAVE_SLEEP_32KHZ
    /* its time at 32 kHz (sleep32.h), which current_tick doesn't count:
       begun and ended leave it out, the hours count it */
    long deep_ticks;
    unsigned short deep_n;  /* times there */
    /* what woke it there each time, by SLEEP32_BY_'s bits in their order;
       several may come at once */
    unsigned short deep_woke[8];
    unsigned char deep_last; /* the last time's SLEEP32_BY_ */
    unsigned char deep_why;  /* the last refusal's SLEEP32_WHY_, or
                                SLEEP32_WHY_NONE */
    /* the battery read at once as it first went there and as it last
       woke: the filter takes no reading there */
    short deep_mv_first, deep_mv_last;
    signed char deep_level_first, deep_level_last; /* their levels, % */
    /* the wheel's wake: sleep32.h's struct sleep32_press, and press_next,
       its next packet as the sleep ended */
    unsigned char press_query, press_next, press_held, press_tries;
    unsigned short press_usec;
#endif
};
/* Copies up to max ended sleeps not yet written, oldest first, and with
   going_on a copy of the running one (end not SLEEP_END_USE) while USB is
   connected or a power-off is on its way; returns their number. A sleep's
   own flush (SYS_SLEEP_FLUSH) passes going_on false, as its sleep has just
   begun. Call from a thread on the CPU, as health.log's flush does. */
int powermgmt_sleep_log(struct sleep_log *logs, int max, bool going_on);
/* drops the ended sleeps the last call gave, once written */
void powermgmt_sleep_log_written(void);
#endif
void cancel_shutdown(void);
void shutdown_hw(enum shutdown_type sd_type);
void sys_poweroff(void);
void sys_reboot(void);
/* Returns true if the system should force shutdown for some reason -
 * eg. low battery */
bool query_force_shutdown(void);
#ifdef HAVE_ACCESSORY_SUPPLY
void accessory_supply_set(bool);
#ifdef HAVE_ACCESSORY_SUPPLY_SLEEP
/* The dock's supply, if the setting has it on: on awake, ECO asleep, and off at
   the power-off, with the dock's serial pads driven low. From any thread; the
   last call wins. */
enum accessory_supply_state
{
    ACCESSORY_SUPPLY_AWAKE = 0,
    ACCESSORY_SUPPLY_ASLEEP,
    ACCESSORY_SUPPLY_POWEROFF,
};
void accessory_supply_set_state(enum accessory_supply_state state);
/* the supply's register as last written, -1 before the first write, for the
   accessory log */
int accessory_supply_written(void);
#endif
#endif
#ifdef HAVE_LINEOUT_POWEROFF
void lineout_set(bool);
#endif

#endif /* _POWERMGMT_H_ */
