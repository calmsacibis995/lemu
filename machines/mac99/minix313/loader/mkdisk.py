#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make the disk of MinixPPC: an Apple partition map, and the root file system
in partition 2.

usage: mkdisk.py OUT.img ROOT.img [MB]
"""
import struct
import sys

out, root = sys.argv[1:3]
mb = int(sys.argv[3]) if len(sys.argv) > 3 else 16
with open(root, 'rb') as f:
    fs = f.read()
sectors, start, size = mb * 2048, 64, len(fs) // 512


def entry(count, first, length, name, kind):
    return struct.pack('>HHIII32s32sIII', 0x504d, 0, count, first, length,
                       name.encode(), kind.encode(), 0, length,
                       0x33).ljust(512, b'\0')


parts = [(1, 63, 'Apple', 'Apple_partition_map'),
         (start, size, 'MinixPPC', 'Apple_UNIX_SVR2')]
if sectors > start + size:
    parts.append((start + size, sectors - start - size, 'Extra', 'Apple_Free'))
with open(out, 'wb') as f:
    f.write(struct.pack('>HHI', 0x4552, 512, sectors).ljust(512, b'\0'))
    for p in parts:
        f.write(entry(len(parts), *p))
    f.seek(start * 512)
    f.write(fs)
    f.truncate(sectors * 512)
