#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# DG/UX 5.4R3.00T (C2 Trusted) on a Data General AViiON 530 (aviion530): MC88100, 128 MB RAM, 256 colors.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-m88k ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-m88k ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-m88k ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-m88k ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# Log in as proto, password aviion1. For root: su, password aviion1.
# Shut down with: init 0. At SCM> close the window.
# prom.bin is the PROM with the change for the start without a key, see
# machines/aviion/README.md. This terminal is the QEMU monitor.
# Network: QEMU user networking (NAT), DG/UX is 10.0.2.15.
# From this computer: telnet localhost 2398 (not for proto, until you allow it)
exec "$q" \
	-name "DG/UX 5.4R3.00T (C2 Trusted) 88100 AViiON 530" \
	-M aviion530 -m 128 -bios prom.bin \
	-drive file=nvram.bin,format=raw,if=mtd \
	-drive file=dgux54r300t.qcow2,format=qcow2,if=none,id=hd \
	-device scsi-hd,drive=hd,scsi-id=0 \
	-drive if=none,id=cd,media=cdrom,readonly=on \
	-device scsi-cd,drive=cd,scsi-id=3 \
	-nic user,model=ilacc,hostfwd=tcp:127.0.0.1:2398-:23 \
	-monitor stdio \
	"$@"
