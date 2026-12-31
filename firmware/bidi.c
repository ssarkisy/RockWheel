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
 * Largely based on php_hebrev by Zeev Suraski <zeev@php.net>
 * Heavily modified by Gadi Cohen aka Kinslayer <dragon@wastelands.net>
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
#include <string.h>
#include <ctype.h>
#include "file.h"
#include "lcd.h"
#include "rbunicode.h"
#include "arabjoin.h"
#include "font.h"
#include "diacritic.h"
#include "scroll_engine.h"
#include "bidi.h"

/* #define _HEB_BUFFER_LENGTH (MAX_PATH + LCD_WIDTH/2 + 3 + 2 + 2) * 2 */
#define _HEB_BLOCK_TYPE_ENG 1
#define _HEB_BLOCK_TYPE_HEB 0
#define _HEB_ORIENTATION_LTR 1
#define _HEB_ORIENTATION_RTL 0

/* ischar() now lives in bidi.h as the shared is_rtl_char() macro */
#define _isblank(c) ((c==' ' || c=='\t') ? 1 : 0)
#define _isnewline(c) ((c=='\n' || c=='\r') ? 1 : 0)
/* ctype ispunct() is only defined for unsigned char values; feeding it a
 * decoded Unicode codepoint (e.g. Hebrew final kaf U+05DA, gimel U+05D2) is
 * undefined and some libcs then mis-report it as punctuation, which trims the
 * final letter off its RTL block and throws it to the wrong end of the line.
 * Restrict the punctuation test to ASCII. */
#define _ispunct(c) ((c) < 0x80 && ispunct((int)(c)))
#define XOR(a,b) ((a||b) && !(a&&b))

#ifndef BOOTLOADER
/* True if the first strongly-directional character of the string is RTL, i.e.
 * the string should be laid out right-to-left. */
bool text_is_rtl(const unsigned char *str)
{
    while (*str)
    {
        ucschar_t c;
        const unsigned char *next = utf8decode(str, &c);
        if (is_rtl_char(c))
            return true;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
            return false;
        if (next == str)
            break;
        str = next;
    }
    return false;
}

static const arab_t * arab_lookup(ucschar_t uchar)
{
    const arab_t *a = 0;
    if (uchar >= 0x621 && uchar <= 0x63a)
        a = &(jointable[uchar - 0x621]);
    else if (uchar >= 0x640 && uchar <= 0x64a)
        a = &(jointable[uchar - 0x621 - 5]);
    else if (uchar >= 0x671 && uchar <= 0x6d5)
        a = &(jointable[uchar - 0x621 - 5 - 38]);
    else if (uchar == 0x200D) /* Support for the zero-width joiner */
        a = &zwj;
    /* the table's letters without forms, as Urdu's full stop, as they are:
       their form of 0 ended the line drawn there */
    return a && a->isolated ? a : 0;
}

bool arabic_join_letter(ucschar_t ch)
{
    return arab_lookup(ch) != 0;
}

int arabic_join_next(struct arabic_join *join, ucschar_t uchar, ucschar_t out[2])
{
    const arab_t *prev = join->prev;
    const arab_t *cur = arab_lookup(uchar);
    int n = 0;

    /* a vowel mark doesn't part the letters around it */
    if (cur == 0 && prev && IS_DIACRITIC(uchar))
        return 0;

    /* Skip non-arabic chars */
    if (cur == 0) {
        if (prev) {
            /* Finish the last char */
            if (join->connected) {
                out[n++] = prev->final;
                join->connected = false;
            } else
                out[n++] = prev->isolated;
            join->prev = 0;
        }
        out[n++] = uchar;
        return n;
    }

    /* nothing to do for arabic char if the previous was non-arabic */
    if (prev == 0) {
        join->prev = cur;
        return 0;
    }

    /* if it's LAM, check for LAM+ALEPH ligatures */
    if (prev->isolated == 0xfedd) {
        const arab_t *ligature = 0;
        switch (cur->isolated) {
            case 0xfe8d:
                ligature = &(lamaleph[0]);
                break;
            case 0xfe87:
                ligature = &(lamaleph[1]);
                break;
            case 0xfe83:
                ligature = &(lamaleph[2]);
                break;
            case 0xfe81:
                ligature = &(lamaleph[3]);
        }
        if (ligature) { /* replace the 2 glyphs by their ligature */
            join->prev = ligature;
            return 0;
        }
    }

    if (join->connected) { /* previous char has something connected to it */
        if (prev->medial && cur->final) /* Can we connect to it? */
            out[n++] = prev->medial;
        else {
            out[n++] = prev->final;
            join->connected = false;
        }
    } else {
        if (prev->initial && cur->final) { /* Can we connect to it? */
            out[n++] = prev->initial;
            join->connected = true;
        } else
            out[n++] = prev->isolated;
    }
    join->prev = cur;
    return n;
}

/* joins the text in place, and gives its length then: a ligature is shorter
   than its letters */
static int arabjoin(ucschar_t *stringprt, int length)
{
    struct arabic_join join = ARABIC_JOIN_INIT;
    ucschar_t *writeprt = stringprt;
    int marks = 0; /* of the letter that waits, written after its place */

    /* each character read before what it gives is written over it */
    for (int i = 0; i <= length; i++) {
        const ucschar_t ch = stringprt[i];
        const bool waiting = join.prev != NULL;
        ucschar_t out[2];
        const int n = arabic_join_next(&join, ch, out);
        if (waiting && IS_DIACRITIC(ch)) {
            writeprt[1 + marks++] = ch;
            continue;
        }
        for (int k = 0; k < n; k++) {
            *writeprt++ = out[k];
            if (k == 0) {
                writeprt += marks;
                marks = 0;
            }
        }
    }
    return writeprt - stringprt - 1; /* without the 0 at its end */
}

/* Takes out the characters that are never drawn, and gives the length left.
   They are of neither direction: a zero-width non-joiner, which Persian has
   within words, split a word in two runs and put its halves in the wrong
   order. Only after the letters are joined, as it keeps two apart. */
static int drop_invisible(ucschar_t *text, int length)
{
    int kept = 0;
    for (int i = 0; i < length; i++)
        if (!font_char_invisible(text[i]))
            text[kept++] = text[i];
    text[kept] = 0;
    return kept;
}

/* what may stand between two digits of one number, a time or a date */
static bool parts_digits(ucschar_t c)
{
    return c == '.' || c == ',' || c == ':' || c == '/'
        || c == 0x066b || c == 0x066c;
}

/* Turns round each number in the digits of Arabic or Persian: the run it's in
   is turned round after, and the number reads from the left again */
static void turn_numbers(ucschar_t *text, int length)
{
    for (int i = 0; i < length; i++) {
        if (!is_rtl_digit(text[i]))
            continue;
        int end = i + 1;
        while (end < length
               && (is_rtl_digit(text[end])
                   || (parts_digits(text[end]) && end + 1 < length
                       && is_rtl_digit(text[end + 1]))))
            end++;
        for (int a = i, b = end - 1; a < b; a++, b--) {
            const ucschar_t c = text[a];
            text[a] = text[b];
            text[b] = c;
        }
        i = end - 1;
    }
}
#endif /* !BOOTLOADER */

ucschar_t *bidi_l2v(const unsigned char *str, int orientation)
{
    static ucschar_t utf_buf[SCROLL_LINE_SIZE];
    ucschar_t *target, *tmp;
#ifndef BOOTLOADER
    static ucschar_t bidi_buf[SCROLL_LINE_SIZE];
    ucschar_t *heb_str; /* *broken_str */
    int block_start, block_end, block_type, block_length, i;
    int length;
#endif
    /*
    long max_chars=0;
    int begin, end, char_count, orig_begin;

    tmp = str;
    */
    target = tmp = utf_buf;
    while (*str && target < &utf_buf[SCROLL_LINE_SIZE-1])
        str = utf8decode(str, target++);
    *target = 0;

#ifdef BOOTLOADER
    (void)orientation;
    return utf_buf;

#else /* !BOOTLOADER */
    if (target == utf_buf) /* empty string */
        return target;

    /* properly join any arabic chars */
    length = arabjoin(utf_buf, target - utf_buf);
    length = drop_invisible(utf_buf, length);
    if (length == 0) /* nothing in it is drawn */
        return utf_buf;
    turn_numbers(utf_buf, length);

    block_start=block_end=block_length=0;

    heb_str = bidi_buf;
    if (orientation) {
        target = heb_str;
    } else {
        target = heb_str + length;
        *target = 0;
        target--;
    }

    if (is_rtl_char(*tmp))
        block_type = _HEB_BLOCK_TYPE_HEB;
    else
        block_type = _HEB_BLOCK_TYPE_ENG;

    do {
        while((XOR(is_rtl_char(*(tmp+1)),block_type)
               || _isblank(*(tmp+1)) || _ispunct(*(tmp+1))
               || *(tmp+1)=='\n')
              && block_end < length-1) {
                tmp++;
                block_end++;
                block_length++;
        }

        if (block_type != orientation) {
            while ((_isblank(*tmp) || _ispunct(*tmp))
                   && *tmp!='/' && *tmp!='-' && block_end>block_start) {
                tmp--;
                block_end--;
            }
        }

        for (i=block_start; i<=block_end; i++) {
            *target = (block_type == orientation) ?
                      *(utf_buf+i) : *(utf_buf+block_end-i+block_start);
            if (block_type!=orientation) {
                switch (*target) {
                case '(':
                    *target = ')';
                    break;
                case ')':
                    *target = '(';
                    break;
                default:
                    break;
                }
            }
            target += orientation ? 1 : -1;
        }
        block_type = !block_type;
        block_start=block_end+1;
    } while(block_end<length-1);

    *target = 0;

#if 0 /* Is this code really necessary? */
    broken_str = utf_buf;
    begin=end=length-1;
    target = broken_str;

    while (1) {
        char_count=0;
        while ((!max_chars || char_count<max_chars) && begin>0) {
            char_count++;
            begin--;
            if (begin<=0 || _isnewline(heb_str[begin])) {
                while(begin>0 && _isnewline(heb_str[begin-1])) {
                    begin--;
                    char_count++;
                }
                break;
            }
        }
        if (char_count==max_chars) { /* try to avoid breaking words */
            int new_char_count = char_count;
            int new_begin = begin;

            while (new_char_count>0) {
                if (_isblank(heb_str[new_begin]) ||
                    _isnewline(heb_str[new_begin])) {
                    break;
                }
                new_begin++;
                new_char_count--;
            }
            if (new_char_count>0) {
                char_count=new_char_count;
                begin=new_begin;
            }
        }
        orig_begin=begin;

        /* if (_isblank(heb_str[begin])) {
            heb_str[begin]='\n';
        } */

        /* skip leading newlines */
        while (begin<=end && _isnewline(heb_str[begin])) {
            begin++;
        }

        /* copy content */
        for (i=begin; i<=end; i++) {
            *target = heb_str[i];
            target++;
        }

        for (i=orig_begin; i<=end && _isnewline(heb_str[i]); i++) {
            *target = heb_str[i];
            target++;
        }
        begin=orig_begin;

        if (begin<=0) {
            *target = 0;
            break;
        }
        begin--;
        end=begin;
    }
    return broken_str;
#endif
    return heb_str;
#endif /* !BOOTLOADER */
}
