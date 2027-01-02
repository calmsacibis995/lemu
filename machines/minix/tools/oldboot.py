#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Repair the MINIX 1.1, 1.2 and 1.3 boot floppies for the XT hard disk kits.
usage: oldboot.py 11|12|13 IN.img OUT.img
  11: NOP (a stray LOCK prefix that a 386 and up refuse), root floppy in drive 1
  12: root floppy in drive 1, 17 sectors a track (was 25, for an RLL controller)
  13: root floppy in drive 1, 17 sectors a track
"""
import sys,re
P={'11':[(0x4697,0xf0,0x90)],'12':[(o,0x19,0x11) for o in(0x305e,0x3083,0x30b0,0x30c1,0x3a72,0x3abe)],'13':[(o,0x19,0x11) for o in(0x226c,0x228b,0x2295,0x22ad,0x2a84,0x2ac2)]+[(0xeb63,0,1)]}
v,i,o=sys.argv[1:]; d=bytearray(open(i,'rb').read())
for a,old,new in P[v]:
    assert d[a] in(old,new),(hex(a),hex(d[a])); d[a]=new
if v!='13':
    m=[x.start() for x in re.finditer(rb'\xb8[\x00\x01]\x02\x50\xe8..\x83\xc4\x06',d,re.S)]; assert len(m)==2,m
    for a in m: d[a+1]=1      # BOOT_DEV 0x0200 -> 0x0201 in load_ram()
open(o,'wb').write(d)
