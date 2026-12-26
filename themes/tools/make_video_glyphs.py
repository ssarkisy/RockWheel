#!/usr/bin/env python3
"""The film on the tile of a video's row without a cover (apps/gui/line.c), as the note is an album's. For the iPod
classic's 36 pixel tile, where Videos is:

    themes/tools/make_video_glyphs.py [<preview>.bmp's start]

writes apps/gui/video_glyphs.h, masks in the format of an anti-aliased font's glyphs, as make_list_glyphs.py's. The
firmware gives them the note's colours. Each theme's is the film of its Videos pane: Classic's upright, with two frames;
Modern's and Neo's a frame lying, Neo's glass tinted; Dieter's lying and empty, with round holes. Everything is drawn
here, with straight edges on whole pixels."""
import os
import sys

from make_list_glyphs import c_array, coverage, nibbles, preview
from make_menu_icons import in_round_rect

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', '..', 'apps', 'gui', 'video_glyphs.h')
GLASS = 0.28            # of the ink, on Neo's window


def box(x, y, b):
    return in_round_rect(x, y, *b)


def in_play(x, y, left, top, w, h):
    """a triangle pointing right"""
    return 0 <= x - left <= w and abs(y - top - h / 2) <= h / 2 * (1 - (x - left) / w)


def classic(x, y):
    """22 x 22: two edges with five holes each, and two windows between them"""
    if not box(x, y, (0, 0, 22, 22, 1.2)):
        return False
    if box(x, y, (4, 2, 18, 10, 0.6)) or box(x, y, (4, 12, 18, 20, 0.6)):
        return False
    edge = min(x, 22 - x)
    return not (1 <= edge <= 3 and any(2 + 4 * i <= y <= 4 + 4 * i for i in range(5)))


def film_lying(x, y, r, hole):
    """22 x 18: a frame with five holes over it and five under it. 1 on the film, None in the window"""
    if not box(x, y, (0, 0, 22, 18, r)):
        return 0
    if box(x, y, (2, 4, 20, 14, 1)):
        return None
    edge = min(y, 18 - y)
    return not any(box(x, edge, (2 + 4 * i, 1, 4 + 4 * i, 3, hole)) for i in range(5))


def modern(x, y, glass=0):
    ink = film_lying(x, y, 2.6, 0.5)
    return ink if ink is not None else 1 if in_play(x, y, 8.6, 6, 6, 6) else glass


def neo(x, y):
    return modern(x, y, GLASS)


def dieter(x, y):
    return film_lying(x, y, 2, 1) or 0


THEMES = (('classic', classic, 22, 22), ('modern', modern, 22, 18), ('neo', neo, 22, 18), ('dieter', dieter, 22, 18))


def main():
    out = ['/* Made by themes/tools/make_video_glyphs.py: made anew when that changes, not',
           '   edited. Alpha as an anti-aliased font\'s glyphs have it. */',
           '#ifndef _VIDEO_GLYPHS_H_', '#define _VIDEO_GLYPHS_H_']
    for theme, sign, w, h in THEMES:
        name = '%s_film' % theme
        cov = coverage(sign, w, h)
        out += ['#define %s_W %d' % (name.upper(), w), '#define %s_H %d' % (name.upper(), h),
                'static const unsigned char %s_alpha[] = {' % name, c_array(nibbles(cov)), '};']
        if len(sys.argv) > 1:
            preview(cov, '%s-%s.bmp' % (sys.argv[1], name))
    out += ['#endif /* _VIDEO_GLYPHS_H_ */', '']
    with open(OUT, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out))


if __name__ == '__main__':
    main()
