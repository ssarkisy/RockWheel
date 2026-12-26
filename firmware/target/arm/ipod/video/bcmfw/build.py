#!/usr/bin/env python3
#***************************************************************************
#               __________                   __    __________
#    Open       \______   \_______    ____  |  | __\______   \  ____  ___  ___
#    Source      |     ___/\_  __ \  /  _ \ |  |/ / |    |  _/ /  _ \ \  \/  /
#    Player      |    |     |  | \/ (  <_> )|    <  |    |   \(  <_> ) >    <
#    Firmware    |____|     |__|     \____/ |__|_ \ |______  / \____/ /__/\_ \
#                                                \/        \/               \/
#
# Copyright (C) 2026 prokopto-dev
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
# KIND, either express or implied.
#
#***************************************************************************
"""Build bcmvideo.bin, the iPod Video's program for its video chip.

Usage: build.py [--check] [--map FILE]
  --check  write nothing, fail if bcmvideo.bin isn't what the sources make

Needs vc4-elf-gcc (README.md).  From ProkBox5g's bcmfw/build.py and
mkvideo.py, cut down to this one image.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, 'tools'))
import vc2cc as C  # noqa: E402

DRIVER = os.path.join(os.path.dirname(HERE), 'h264-bcm.c')
IMAGE = os.path.join(HERE, 'bcmvideo.bin')

# In the image's order.  cavlc_vc2.S comes ahead of what is compiled: while
# vc2cc settles the lengths of that code, this one's short branches still
# reach.
SOURCES = ['crt0.S', 'h264/cavlc_vc2.S', 'main.c', 'lcd.c', 'panels.c',
           'timer.c', 'clock.c', 'push.S', 'spinprobe.S', 'dma.c',
           'hostproto.c', 'video/video.c', 'video/disp.c',
           'video/disp_kernels.S', 'video/show.c', 'h264/h264.c', 'h264/ps.c',
           'h264/slice.c', 'h264/mb.c', 'h264/cavlc.c', 'h264/mvpred.c',
           'h264/intra.c', 'h264/idct.c', 'h264/mc.c', 'h264/inter.c',
           'h264/deblock.c', 'h264/tables.c', 'h264/vlc_tables.c',
           'h264/vpu_kernels.S', 'park.S', 'video/jobs_bcm.c',
           'video/jobs_kernels.S', 'jobs/jref.c', 'video/bschk.c',
           'video/bschk_kernels.S']
LIBRARY = ['lib/string.c']

FLAGS = ['-I' + HERE, '-DBCMFW_VIDEO=1', '-DBCMFW_IDLE_SLEEP=1',
         '-DBCMFW_IDLE_GATED=1', '-DBCMFW_IDLE_DOORBELL=1', '-DBCMFW_AAC=0',
         '-DBCMFW_JOBS=1', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
         '-Wno-unused-parameter',
         # never turn a copy/clear loop into a call to memcpy/memset
         '-fno-tree-loop-distribute-patterns']
VIDEO_FLAGS = ['-I' + os.path.join(HERE, 'h264'), '-I' + os.path.join(HERE, 'video'),
               '-DH264_VPU=1', '-DH264_VPU_MC=1', '-DH264_VPU_IDCT=1',
               '-DH264_VPU_DBK=1', '-DH264_VPU_INTRA=1',
               '-DH264_PROG_WORD=0x1C4',        # video.h VIDEO_MB_PROG
               '-DH264_TICK_CLOCK=0x10001804',  # hw.h TIMER_CLO
               '-I' + os.path.join(HERE, 'jobs'), '-DJREF_HOOKS=1', '-DJREF_EXT=1']
ENTRY = 0x200                   # config.h BCMFW_ENTRY
# what the image shows to an overlay, as in ProkBox5g; none is shipped here
EXPORTS = ['bcmfw_service', 'jv_store16', 'jv_store16_12', 'jv_store16_8']


def jobs_value(name):
    text = open(os.path.join(HERE, 'jobs.h')).read()
    return int(re.search(r'^#define\s+%s\s+(\w+)' % name, text, re.M).group(1), 0)


def library():
    return [(os.path.basename(s) + '.s', C.compile_c(os.path.join(HERE, s), '-O2', FLAGS))
            for s in LIBRARY]


def build():
    return C.build([os.path.join(HERE, s) for s in SOURCES] + library(), '-O2', base=0,
                   extra=FLAGS + VIDEO_FLAGS, libs=[], entry=ENTRY, no_float=True,
                   conservative=True, exports=(EXPORTS, jobs_value('J_OVL_ABI')))


def crc32(data):
    """crc_32() of the firmware: MSB first, no final inversion"""
    crc = 0xffffffff
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = (crc << 1 ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
    return crc


def main(argv):
    try:
        prog = build()
    except FileNotFoundError as e:
        print('build: %s' % e, file=sys.stderr)
        return 2
    data = prog.load_image()
    data += b'\0' * (-len(data) % 4)
    if '--map' in argv:
        f = io.StringIO()
        prog.write_map(f)
        open(argv[argv.index('--map') + 1], 'w').write(f.getvalue())
    size, crc = len(data), crc32(data)
    text = open(DRIVER).read()
    known = '#define PROGRAM_SIZE    %d\n#define PROGRAM_CRC     0x%08x\n' % (size, crc)
    if '--check' in argv:
        ok = open(IMAGE, 'rb').read() == data and known in text
        print('build: bcmvideo.bin %s' % ('is up to date' if ok else 'is stale'))
        return 0 if ok else 1
    with open(IMAGE, 'wb') as f:
        f.write(data)
    print('bcmvideo.bin: %d bytes, crc %08x' % (size, crc))
    if known not in text:
        print('h264-bcm.c wants:\n%s' % known, end='')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
