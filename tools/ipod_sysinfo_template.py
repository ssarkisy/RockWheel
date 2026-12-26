#!/usr/bin/env python3
"""Makes firmware/usbstack/ipod_sysinfo_5g.h from the SysInfoExtended an
iPod Video's own firmware gives (ipodpatcher --dump-xml in disk mode): the
XML as a C string, with the iPod's serial number, FireWire GUID and RAM
left as @SERIAL@, @GUID@ and @RAM@ for usb_storage.c to fill in.

    tools/ipod_sysinfo_template.py SysInfoExtended firmware/usbstack/ipod_sysinfo_5g.h

The photo format 1024 (320x240) is added to the album art's formats, as it
is in the list of images but for BackColor, white, in Rotation's place, as
the album art's own have it: Finder then writes each cover at 240x240 as
well, which the main menu shows, and takes no other added format. With
Rotation it stops at the first cover wider than 4:3 and writes none after it
(firmware/common/ipod_description.c, the same rule for a file on the disk).

With --classic, ipod_sysinfo_6g.h from an iPod classic's, as utils/ipodvpd
reads it in Apple's disk mode: nothing added, as Finder writes the
classic's 320x320 covers (1060) anyway, and RAM left as @RAM@ only if the
description has the key. Its header has no IPOD_SYSINFO_PROVISIONAL, which
the provisional one in the tree has to keep the classic the plain drive.

    tools/ipod_sysinfo_template.py --classic SysInfoExtended firmware/usbstack/ipod_sysinfo_6g.h
"""
import re
import sys

args = sys.argv[1:]
classic = bool(args) and args[0] == '--classic'
if classic:
    args = args[1:]
src, dst = args
xml = open(src, encoding='utf-8').read()

ALBUM_ART_FORMAT = '1024'
art = xml.index('<key>AlbumArt</key>')
art_end = xml.index('</array>', art)
if not classic:
    assert '<key>%s</key>' % ALBUM_ART_FORMAT not in xml[art:art_end], \
        "not Apple's own: the album art has " + ALBUM_ART_FORMAT
    spec = re.search(r'<key>%s</key>\s*<dict>.*?</dict>\s*' % ALBUM_ART_FORMAT,
                     xml[:art], re.S)
    assert spec, 'no image format ' + ALBUM_ART_FORMAT
    entry, n = re.subn(r'<key>Rotation</key>(\s*)<integer>0</integer>',
                       r'<key>BackColor</key>\1<string>FFFFFFFF</string>',
                       spec.group(0))
    assert n == 1, 'Rotation'
    xml = xml[:art_end] + entry + xml[art_end:]

for key, token in (('SerialNumber', '@SERIAL@'), ('FireWireGUID', '@GUID@')):
    xml, n = re.subn(r'(<key>%s</key>\s*<string>)[^<]*(</string>)' % key,
                     r'\g<1>%s\g<2>' % token, xml)
    assert n == 1, key
xml, n = re.subn(r'(<key>RAM</key>\s*<integer>)\d+(</integer>)',
                 r'\g<1>@RAM@\g<2>', xml)
assert n == 1 or (classic and n == 0), 'RAM'

if classic:
    out = ['/* Made by tools/ipod_sysinfo_template.py --classic from the',
           '   SysInfoExtended of an iPod classic, as its disk mode gave it',
           '   (utils/ipodvpd); @SERIAL@, @GUID@%s are the iPod\'s own. */'
           % (' and @RAM@' if n else ''),
           'static const char ipod_xml_template[] =']
else:
    out = ['/* Made by tools/ipod_sysinfo_template.py from the SysInfoExtended of',
           '   an iPod Video 5.5G with Apple\'s firmware 1.3, as its disk mode gave',
           '   it, with the photo format 1024 added to the album art\'s, BackColor in',
           '   Rotation\'s place; @SERIAL@, @GUID@ and @RAM@ are the iPod\'s own. */',
           'static const char ipod_xml_template[] =']
# within the pages usb_storage.c gives it in (IPOD_XML_PAGE, IPOD_XML_PAGES),
# with room for the iPod's values, longer than their tokens
assert len(xml.encode('utf-8')) + 64 <= 0xf8 * 62, 'too long for the pages'
for line in xml.splitlines(keepends=True):
    esc = line.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n')
    out.append('"%s"' % esc)
out[-1] += ';'
open(dst, 'w', encoding='utf-8').write('\n'.join(out) + '\n')
