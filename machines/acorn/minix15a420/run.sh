#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# ARM Minix 1.5.10 on an Acorn Archimedes 420: ARM2, 4 MB RAM, VIDC1a and a
# 20 MB ST506 hard disc on the HD63463.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-arm ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-arm ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-arm ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-arm ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# This Minix runs on top of Arthur 1.20 (arthur120.rom), which starts it from
# $.!Boot on the hard disc. The disks of Minix are files on that disc.
# cmos.bin has the settings of Arthur. The font and sprite memory must be 0
# and the RMA small, or Minix gets too little memory.
# -icount runs the ARM2 at a fixed pace, as Arthur times the CPU at start.
# The terminal holds the QEMU monitor.
exec "$q" \
	-name "Minix 1.5 Archimedes" \
	-M a420 -m 4M -bios arthur120.rom \
	-icount shift=7,align=on,sleep=on \
	-drive file=cmos.bin,format=raw,if=mtd \
	-drive file=hd.qcow2,format=qcow2,if=ide,index=0 \
	-nic none \
	-monitor stdio \
	"$@"
