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

/* A line of text in the order and the forms it's drawn in (firmware/bidi.c,
   firmware/arabjoin.c): Persian's letters, the zero-width non-joiner within
   its words, the vowel marks, and the numbers. */

#include <stdbool.h>
#include <stdio.h>
#include "config.h"
#include "rbunicode.h"
#include "bidi.h"
#include "check.h"

/* the characters drawn for a text, from the left, 0 after the last */
#define DRAWN(text, ...) \
    do { \
        static const ucschar_t want_[] = { __VA_ARGS__ }; \
        check_drawn(text, want_, __LINE__); \
    } while (0)

static void check_drawn(const char *text, const ucschar_t *want, int line)
{
    const ucschar_t *got = bidi_l2v((const unsigned char *)text, 1);
    int i = 0;
    while (got[i] && got[i] == want[i])
        i++;
    check_count++;
    if (got[i] != want[i])
    {
        char what[128];
        snprintf(what, sizeof(what), "\"%s\": character %d is %04x, not %04x",
                 text, i, (unsigned)got[i], (unsigned)want[i]);
        check_fail(__FILE__, line, what);
    }
}

/* Persian's yeh in each of its forms, and Arabic's in its own */
static void test_yeh(void)
{
    DRAWN("ی", 0xfbfc, 0);
    DRAWN("علی", 0xfbfd, 0xfee0, 0xfecb, 0);
    DRAWN("ایران", 0xfee5, 0xfe8d, 0xfeae, 0xfbfe, 0xfe8d, 0);
    DRAWN("سیب", 0xfe90, 0xfbff, 0xfeb3, 0);
    DRAWN("علي", 0xfef2, 0xfee0, 0xfecb, 0);
}

/* The zero-width non-joiner keeps two letters apart, and the word whole */
static void test_non_joiner(void)
{
    DRAWN("می\u200cخواهم",
          0xfee2, 0xfeeb, 0xfe8d, 0xfeee, 0xfea7, 0xfbfd, 0xfee3, 0);
    DRAWN("AB می\u200cرود",
          'A', 'B', ' ', 0xfea9, 0xfeed, 0xfead, 0xfbfd, 0xfee3, 0);
    /* lam and alef are no ligature over it */
    DRAWN("ل\u200cا", 0xfe8d, 0xfedd, 0);
    /* at an end, alone, and the marks of direction */
    DRAWN("\u200cبا\u200c", 0xfe8e, 0xfe91, 0);
    DRAWN("\u200c", 0);
    DRAWN("\u200fبا\u200e", 0xfe8e, 0xfe91, 0);
    DRAWN("A\u200bB", 'A', 'B', 0);
}

/* A mark stands after its letter, from the right, and parts no letters */
static void test_marks(void)
{
    DRAWN("محمّد", 0xfeaa, 0x651, 0xfee4, 0xfea4, 0xfee3, 0);
    /* two on one letter, on the last, and on a ligature's lam */
    DRAWN("بَّب", 0xfe90, 0x651, 0x64e, 0xfe91, 0);
    DRAWN("بً", 0x64b, 0xfe8f, 0);
    DRAWN("سلَام", 0xfee1, 0x64e, 0xfefc, 0xfeb3, 0);
    DRAWN("بَ\u200cب", 0xfe8f, 0x64e, 0xfe8f, 0);
    /* without a letter that waits, as before */
    DRAWN("e\u0301a", 'e', 0x301, 'a', 0);
}

/* A number reads from the left, its words from the right */
static void test_numbers(void)
{
    DRAWN("۱۳۹۹", 0x6f1, 0x6f3, 0x6f9, 0x6f9, 0);
    DRAWN("سال ۱۳۹۹", 0x6f1, 0x6f3, 0x6f9, 0x6f9, ' ',
          0xfedd, 0xfe8e, 0xfeb3, 0);
    DRAWN("٤٥ ب", 0xfe8f, ' ', 0x664, 0x665, 0);
    DRAWN("ب ۱۲:۳۴", 0x6f1, 0x6f2, ':', 0x6f3, 0x6f4, ' ', 0xfe8f, 0);
    /* two numbers are two words, and a stop at the end is no part of one */
    DRAWN("۱۲ ۳۴", 0x6f3, 0x6f4, ' ', 0x6f1, 0x6f2, 0);
    DRAWN("۱۲. ب", 0xfe8f, ' ', '.', 0x6f1, 0x6f2, 0);
    DRAWN("ب 12", 0xfe8f, ' ', '1', '2', 0);
}

/* what was right before */
static void test_others(void)
{
    DRAWN("", 0);
    DRAWN("Song (Live)", 'S', 'o', 'n', 'g', ' ', '(', 'L', 'i', 'v', 'e',
          ')', 0);
    DRAWN("שלום AB", 0x5dd, 0x5d5, 0x5dc, 0x5e9, ' ', 'A', 'B', 0);
    /* a ligature is one character of two */
    DRAWN("سلام", 0xfee1, 0xfefc, 0xfeb3, 0);
    DRAWN("سلام AB", 0xfee1, 0xfefc, 0xfeb3, ' ', 'A', 'B', 0);
}

int main(void)
{
    test_yeh();
    test_non_joiner();
    test_marks();
    test_numbers();
    test_others();
    return check_done("bidi");
}
