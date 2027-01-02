#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make one ELF file of the MINIX 3.3.0 boot modules, for QEMU's -kernel.

usage: mkelf.py OUT DIR [BOARD_NAME]

DIR holds kernel.bin and the other modules, as the first (FAT) partition of
the SD card does. On the real board U-Boot loads each one to a fixed address
and calls the kernel with its command line. OUT has them all in place, and a
few instructions that do the call. ARGS in the environment is another command
line.
"""
import os
import struct
import sys

MODS = [("kernel.bin", 0x80200000), ("ds.elf", 0x82000000), ("rs.elf", 0x82800000),
        ("pm.elf", 0x83000000), ("sched.elf", 0x83800000), ("vfs.elf", 0x84000000),
        ("memory.elf", 0x84800000), ("tty.elf", 0x85000000), ("mfs.elf", 0x85800000),
        ("vm.elf", 0x86000000), ("pfs.elf", 0x86800000), ("init.elf", 0x87000000)]
STUB = 0x81f00000

out, d = sys.argv[1:3]
board = sys.argv[3] if len(sys.argv) > 3 else "A335BNLT"
args = os.environ.get("ARGS", "console=tty00 rootdevname=c0d0p1 verbose=0 hz=1000")
args += " board_name=" + board

# mov r0, #2; add r1, pc, #8 (argv); ldr pc, [pc, #0]; 0; kernel; argv: a0, a1, 0
a0 = STUB + 32
a1 = a0 + 8
stub = struct.pack("<8I", 0xe3a00002, 0xe28f1008, 0xe59ff000, 0, 0x80200000, a0, a1, 0)
stub += b"minix\0\0\0" + args.encode() + b"\0"

segs = [(STUB, stub)]
for name, addr in MODS:
    for n in (name, name.replace(".elf", "")):
        p = os.path.join(d, n)
        if os.path.exists(p):
            segs.append((addr, open(p, "rb").read()))
            break
    else:
        sys.exit("no " + name)
segs.sort()
off = 52 + 32 * len(segs)
ph = body = b""
for addr, data in segs:
    data += bytes(-len(data) % 4)
    ph += struct.pack("<8I", 1, off + len(body), addr, addr, len(data), len(data), 7, 4)
    body += data
eh = b"\x7fELF\1\1\1" + bytes(9) + struct.pack("<HHIIIIIHHHHHH", 2, 40, 1, STUB, 52, 0,
        0x05000000, 52, 32, len(segs), 0, 0, 0)
open(out, "wb").write(eh + ph + body)
print(out, len(eh + ph + body), "bytes,", len(segs), "segments;", args)
