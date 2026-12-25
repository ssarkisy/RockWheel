/*
 * This config file is for the Apple iPod 4g Grayscale
 */

#define IPOD_ARCH 1

#define MODEL_NAME   "Apple iPod 4g Grayscale"

/* For Rolo and boot loader */
#define MODEL_NUMBER 8

/* define this if you use an ATA controller */
#define CONFIG_STORAGE STORAGE_ATA

/*define this if the ATA controller and method of USB access support LBA48 */
#define HAVE_LBA48

/* define this if you have recording possibility */
#define HAVE_RECORDING

/* Define bitmask of input sources - recordable bitmask can be defined
   explicitly if different */
#define INPUT_SRC_CAPS (SRC_CAP_MIC | SRC_CAP_LINEIN | SRC_CAP_FMRADIO)

/* define the bitmask of hardware sample rates */
#define HW_SAMPR_CAPS   (SAMPR_CAP_44)

/* define the bitmask of recording sample rates */
#define REC_SAMPR_CAPS  (SAMPR_CAP_44)




/* define this if you want album art for this target */
#define HAVE_ALBUMART

/* define this to enable bitmap scaling */
#define HAVE_BMP_SCALING

/* define this to enable JPEG decoding */
#define HAVE_JPEG

/* define this if you can invert the colours on your LCD */
#define HAVE_LCD_INVERT

/* define this if the LCD needs to be shutdown */
#define HAVE_LCD_SHUTDOWN

/* define this if you have access to the quickscreen */
#define HAVE_QUICKSCREEN

/* define this if you would like tagcache to build on this target */
#define HAVE_TAGCACHE

/* LCD dimensions */
#define LCD_WIDTH  160
#define LCD_HEIGHT 128
/* sqrt(160^2 + 128^2) / 2.0 = 102.4 */
#define LCD_DPI 102
#define LCD_DEPTH  2   /* 4 colours - 2bpp */
#define LCD_PIXELFORMAT HORIZONTAL_PACKING

/* Display colours, for screenshots and sim (0xRRGGBB) */
#define LCD_DARKCOLOR       0x000000
#define LCD_BRIGHTCOLOR     0x5a915a
#define LCD_BL_DARKCOLOR    0x000000
#define LCD_BL_BRIGHTCOLOR  0xadd8e6

#define HAVE_LCD_CONTRAST

/* LCD contrast */
#define MIN_CONTRAST_SETTING        5
#define MAX_CONTRAST_SETTING        63
#define DEFAULT_CONTRAST_SETTING    40 /* Match boot contrast */

/* define this if you can flip your LCD */
#define HAVE_LCD_FLIP

#define CONFIG_KEYPAD IPOD_4G_PAD

/* Define this to have CPU boosted while scrolling in the UI */
#define HAVE_GUI_BOOST

/* Define this to enable morse code input */
#define HAVE_MORSE_INPUT




/* define this if you have a real-time clock */
#define CONFIG_RTC RTC_PCF50605

/* Define if the device can wake from an RTC alarm */
#define HAVE_RTC_ALARM

/* Define this if you can switch on/off the accessory power supply */
#define HAVE_ACCESSORY_SUPPLY

/* Define this if you have a software controlled poweroff */
#define HAVE_SW_POWEROFF

/* The number of bytes reserved for loadable codecs */
#define CODEC_SIZE 0x80000

/* The number of bytes reserved for loadable plugins */
#define PLUGIN_BUFFER_SIZE 0x80000

/* Define this if you have the WM8975 audio codec */
#define HAVE_WM8975

#define AB_REPEAT_ENABLE
#define ACTION_WPSAB_SINGLE ACTION_WPS_BROWSE

/* define this if you have a disk storage, i.e. something
   that needs spinups and can cause skips when shaked */
#define HAVE_DISK_STORAGE

/* Define this for LCD backlight available */
#define HAVE_BACKLIGHT
#define HAVE_BACKLIGHT_BRIGHTNESS

/* Main LCD backlight brightness range and defaults */
#define MIN_BRIGHTNESS_SETTING      1
#define MAX_BRIGHTNESS_SETTING      31
#define DEFAULT_BRIGHTNESS_SETTING  20

/* define this if the unit uses a scrollwheel for navigation */
#define HAVE_SCROLLWHEEL
/* define to activate advanced wheel acceleration code */
#define HAVE_WHEEL_ACCELERATION
/* define from which rotation speed [degree/sec] on the acceleration starts */
#define WHEEL_ACCEL_START 270
/* define type of acceleration (1 = ^2, 2 = ^3, 3 = ^4) */
#define WHEEL_ACCELERATION 3

/* Define this if you can detect headphones */
#define HAVE_HEADPHONE_DETECTION

#define BATTERY_CAPACITY_DEFAULT 630 /* default battery capacity */
/* Battery Capacity's range, as the iPod Video's, the photo's and the
   classic's (ipodvideo.h). The default, the stock battery's, is between two
   of its steps: kept as set, as any value read from config.cfg in the range
   is, until the user chooses another */
#define BATTERY_CAPACITY_MIN 300  /* min. capacity selectable */
#define BATTERY_CAPACITY_MAX 5000 /* max. capacity selectable */
#define BATTERY_CAPACITY_INC 50   /* capacity increment */


#define CONFIG_BATTERY_MEASURE VOLTAGE_MEASURE

/* Hardware controlled charging? */
#define CONFIG_CHARGING CHARGING_MONITOR

/* define this if the unit can be powered or charged via USB */
#define HAVE_USB_POWER

/* define this if the unit can have USB charging disabled by user -
 * if USB/MAIN power is discernable and hardware doesn't compel charging */
#define HAVE_USB_CHARGING_ENABLE
#define TARGET_USB_CHARGING_DEFAULT USB_CHARGING_FORCE

/* define current usage levels */
#define CURRENT_NORMAL     100  /* MP3: ~10.5h out of 1100mAh battery  */
#define CURRENT_BACKLIGHT  20  /* FIXME: this needs adjusting */
#if defined(HAVE_RECORDING)
#define CURRENT_RECORD     35  /* FIXME: this needs adjusting */
#endif
/* The most the iPod draws from its battery, lit, playing at 80 MHz with the
   hard disk seeking. PROVISIONAL, as the classic's, from no measurement of
   the 4G's: the disk about 350, the rest about 150 (CURRENT_NORMAL's 100,
   the light, 80 MHz). The level shown on battery falls no faster than this
   would take a percent, and never rises there (powermgmt.c) */
#define CURRENT_MAX_DRAW  500
/* The battery's current as the level shown models it, the 4G measuring
   none, in mA: awake dark (playing), lit, and added at 80 MHz. About 0.85 of
   the currents estimated, 50, 70 and 30, from no measurement of the 4G's
   (powermgmt.c, level_current()). PROVISIONAL, as the estimates are */
#define LEVEL_COMP_DARK_MA  42
#define LEVEL_COMP_LIT_MA   60
#define LEVEL_COMP_BOOST_MA 25

/* Define Apple remote tuner */
#define CONFIG_TUNER IPOD_REMOTE_TUNER
#define HAVE_RDS_CAP
#define CONFIG_RDS RDS_CFG_PUSH

/* Define this if you have a PortalPlayer PP5020 */
#define CONFIG_CPU PP5020

/* Define this if you want to use the PP5020 i2c interface */
#define CONFIG_I2C I2C_PP5020

/* We're able to shut off power to the HDD */
#define HAVE_ATA_POWER_OFF

/* Turn on SMART support */
#define HAVE_ATA_SMART

/* define this if the hardware can be powered off while charging */
//#define HAVE_POWEROFF_WHILE_CHARGING

/* The start address index for ROM builds */
#define ROM_START 0x00000000

/* The size of the flash ROM */
#define FLASH_SIZE 0x100000

/* Define this to the CPU frequency */
#define CPU_FREQ      11289600

#define CONFIG_LCD LCD_IPOD2BPP

/* USB On-the-go */
#define CONFIG_USBOTG USBOTG_ARC

/* enable these for the experimental usb stack */
#define HAVE_USBSTACK
#define USB_VENDOR_ID 0x05ac
#define USB_PRODUCT_ID 0x1203
#define HAVE_USB_HID_MOUSE

#if !defined(SIMULATOR) && !defined(BOOTLOADER)
/* The USB controller, its PHY and the memory bus are set up as in Apple's
   firmware for the 4G (3.1.1). A switch without a comment is described in
   ipodvideo.h. */
#define USB_KEEP_XMB_RAM_CFG
#define USB_ONE_TD_PER_PRIME
#define USB_READ_IN_IRAM
/* the two halves take all the internal RAM above the core's */
#define USB_READ_BUFFER_SIZE (1024*24)
#define USB_WRITE_IN_IRAM
#define USB_KEEP_7000002C
#define USB_CLEAR_HALT_ENDS_TRANSFER
#define USB_ERROR_ENDS_TRANSFER
#define USB_HALT_SHORT_DATA
#define USB_CBW_AFTER_CSW
#define USB_OVERLAP_FROM (128*512)
#define USB_BULK_RESET_WAIT
#define USB_DISK_IN_FROM_TOP
#define USB_NO_INT_THRESHOLD
#define USB_WORK_IN_THREAD
#define USB_SESSION_END_INT
#define USB_KEEP_SETUP_AT_RESET
#define USB_FLUSH_ALL_AGAIN
#define USB_APPLE_POWER_ORDER
/* the PHY gets its two pulses, and its trim after each reset of the
   controller, on this PP5020 too; Apple's firmware for the other PP iPods
   does that on a PP5022 alone (usb-fw-pp502x.c, usb-drv-arc.c). Needs
   USB_APPLE_POWER_ORDER */
#define USB_PHY_TRIM_ALWAYS
/* the chip's supply DCDC1 is a step higher while USB's clocks are on
   (usb-fw-pp502x.c). Needs USB_APPLE_POWER_ORDER */
#define USB_RAISES_DCDC1
#define USB_SILENT_RECONNECT
#define USB_PIN_STEADY (2*HZ/5)
#define USB_LOOKS_FOR_ADAPTER
#define USB_LOGS_PLUGS
#endif

/* Define this if you have adjustable CPU frequency */
#define HAVE_ADJUSTABLE_CPU_FREQ

/* Define this if you can read an absolute wheel position */
#define HAVE_WHEEL_POSITION

#define HAVE_HARDWARE_CLICK

#ifndef BOOTLOADER
/* 19 thread slots with the 17, the most in use at once. 14 threads are made
   at boot: main, the second core's, backlight, storage, USB, USB driver,
   scroll, power, database, audio, buffering, codec, playlist, serial iAP. 5
   come on demand: MP3's on the second core, a voice file's, the iAP worker of
   a car or dock over USB, the dircache's while it builds, a resident
   plugin's. A thread that can't be made costs MP3 its second core or a car
   its iAP */
#define TARGET_EXTRA_THREADS 2
#endif

#define BOOTFILE_EXT "ipod"
#define BOOTFILE "rockbox." BOOTFILE_EXT

#define ICODE_ATTR_TREMOR_NOT_MDCT

#define IPOD_ACCESSORY_PROTOCOL
#define HAVE_IAP_MULTIPORT
#define HAVE_SERIAL

// #define IRAM_LCDFRAMEBUFFER IBSS_ATTR /* put the lcd frame buffer in IRAM */


/* reads by DMA, and writes to flash; a hard disk is written by PIO */
#ifndef BOOTLOADER
#define HAVE_ATA_DMA
/* bits 16-18 of the disk's DMA control (ata-pp5020.c), from Apple's 3.1.1;
   for flash alone, 0 with a hard disk */
#define ATA_DMA_RANGE 5
#endif

/* Define this, if you can switch on/off the lineout */
#define HAVE_LINEOUT_POWEROFF

/* Define this if a programmable hotkey is mapped */
#define HAVE_HOTKEY
