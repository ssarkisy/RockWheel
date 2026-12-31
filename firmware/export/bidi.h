/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 by Gadi Cohen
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
#ifndef BIDI_H
#define BIDI_H

#include <stdbool.h>

/* True for code points that belong to a right-to-left script (Hebrew, Arabic
 * and the Arabic presentation forms). Shared by the bidi engine and by callers
 * that need to know a string's direction. */
static inline bool is_rtl_char(ucschar_t c)
{
   return ((c >= 0x0590 && c <= 0x06ff) /* Hebrew + Arabic */ ||
           (c >= 0x0750 && c <= 0x077f) /* Arabic Supp */ ||
           (c >= 0x0870 && c <= 0x08ff) /* Arabic Ext B+A */ ||
           (c >= 0xfb50 && c <= 0xfdff) /* Arabic Pres A */ ||
           (c >= 0xfe70 && c <= 0xfefc) /* Arabic Pres B */
#ifdef UNICODE32
           || (c >= 0x10e60 && c <= 0x10e7f) /* Rumi Numerals */
           || (c >= 0x10ec0 && c <= 0x10eff) /* Arabic Ext C */
           || (c >= 0x1ec70 && c <= 0x1ecbf) /* Indic Siyaq Numerals */
           || (c >= 0x1ed00 && c <= 0x1ed4f) /* Ottoman Siyaq Numerals */
           || (c >= 0x1ee00 && c <= 0x1eeff) /* Arabic Mathenatical Symbols */
#endif
           );
}

/* The digits of Arabic and of Persian: of a right-to-left script, but a number
 * is written from the left in them too. */
static inline bool is_rtl_digit(ucschar_t c)
{
    return (c >= 0x0660 && c <= 0x0669) || (c >= 0x06f0 && c <= 0x06f9);
}

/* True if the string's first strongly-directional character is RTL, i.e. the
 * string should be laid out right-to-left. */
bool text_is_rtl(const unsigned char *str);

ucschar_t *bidi_l2v(const unsigned char *str, int orientation);

#ifndef BOOTLOADER
/* Arabic's letters in the forms they're drawn in, joined, as a text is read
   one character at a time: bidi_l2v() joins them so, and font_measurestring()
   measures them so, as a line is as wide as it's drawn only in those */
struct arabic_join {
    const void *prev; /* the letter whose form waits for the next character */
    bool connected;   /* it's joined to the one before it */
};
#define ARABIC_JOIN_INIT { 0, false }

/* the next character of a text, 0 at its end: what's drawn before it, two
   characters at most, into out, and their count. A letter of Arabic waits for
   the next character, all else is passed on after the letter that waited. But
   a vowel mark after a letter that waits gives nothing, and the letter waits
   on: the letters on both sides of a mark are joined. A mark has no width of
   its own, and bidi_l2v() puts it after its letter itself. */
int arabic_join_next(struct arabic_join *join, ucschar_t ch, ucschar_t out[2]);
/* a letter that waits so */
bool arabic_join_letter(ucschar_t ch);
#endif

#endif /* BIDI_H */
