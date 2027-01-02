#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# DG/UX R4.11MU03 on a Data General AViiON 4600 (aviion4600): MC88100, 128 MB RAM.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-m88k ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-m88k ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-m88k ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-m88k ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# This terminal is the console. Log in as root, no password.
# Shut down with: init 0. At SCM> press Ctrl-A, then X.
# prom.bin is the PROM with the change for the start without a key, see
# machines/aviion/README.md. Network: QEMU user networking (NAT), 10.0.2.15.
# From this computer: telnet localhost 2388
exec "$q" \
	-name "DG/UX R4.11MU03 88100 AViiON 4600" \
	-M aviion4600 -m 128 -bios prom.bin \
	-drive file=nvram.bin,format=raw,if=mtd \
	-drive file=dgux411.qcow2,format=qcow2,if=none,id=hd \
	-device scsi-hd,drive=hd,scsi-id=0 \
	-nic user,model=ilacc,hostfwd=tcp:127.0.0.1:2388-:23 \
	-display none -serial mon:stdio \
	"$@"
