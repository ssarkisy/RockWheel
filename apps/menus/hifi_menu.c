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

#include <stdio.h>
#include "config.h"
#include "menu.h"
#include "icon.h"
#include "iap.h"
#include "lang.h"
#include "settings.h"
#include "action.h"
#include "exported_menus.h"

#define HIFI_MENU_MAX_TONES 8

static int hifi_tone_list(void)
{
    struct opt_items items[HIFI_MENU_MAX_TONES];
    int count = iap_hifi_tone_count();
    if (count > HIFI_MENU_MAX_TONES)
        count = HIFI_MENU_MAX_TONES;
    for (int i = 0; i < count; i++)
    {
        items[i].string = (const unsigned char *)iap_hifi_tone_name(i);
        items[i].voice_id = -1;
    }
    int choice = iap_hifi_get_tone();
    const int old = choice;
    set_option(str(LANG_HIFI_TONE_CONTROL), &choice, RB_INT, items, count,
               NULL);
    if (choice != old)
    {
        iap_hifi_set_tone(choice);
        settings_save();
    }
    return 0;
}

static char *hifi_tone_row_name(int selected_item, void *data,
                                char *buffer, size_t buffer_len)
{
    (void)selected_item;
    (void)data;
    snprintf(buffer, buffer_len, "%s\t%s", str(LANG_HIFI_TONE_CONTROL),
             iap_hifi_tone_name(iap_hifi_get_tone()));
    return buffer;
}

MENUITEM_FUNCTION_DYNTEXT(hifi_tone_item, 0, hifi_tone_list,
                          hifi_tone_row_name, NULL, NULL,
                          NULL, Icon_NOICON);
MENUITEM_SETTING(hifi_wps_item, &global_settings.hifi_wps_mode, NULL);
MENUITEM_SETTING(hifi_backlight_item, &global_settings.hifi_backlight, NULL);
#ifdef HAVE_LCD_COLOR
MENUITEM_SETTING(hifi_night_item, &global_settings.hifi_disable_night, NULL);
#endif

MAKE_MENU(speakers_menu, ID2P(LANG_SPEAKERS), NULL, Icon_NOICON,
          &hifi_tone_item,
          &hifi_wps_item,
#ifdef HAVE_BACKLIGHT
          &hifi_backlight_item,
#endif
#ifdef HAVE_LCD_COLOR
          &hifi_night_item,
#endif
          );
