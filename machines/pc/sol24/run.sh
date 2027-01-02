#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Solaris 2.4 for x86 on a PC (i440FX, one Pentium): 128 MB RAM, IDE disk, Cirrus Logic GD5434
# screen at 1280x1024 with 256 colours, WD8003 Ethernet card (smc).
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-i386 ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-i386 ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-i386 ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-i386 ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# The window shows the boot (Solaris's second boot program, then the kernel) and
#   the CDE login. The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between
#   them, Ctrl-A x quits.
#   CD=/full/path/file.iso ./run.sh   a CD on the IDE secondary master.
# Network: QEMU user networking (NAT). Solaris has the fixed address 10.0.2.15. Telnet: port 44423
#   on this host.
exec "$q" \
	-name "Solaris 2.4 X86 PC" \
	-M pc-i440fx-11.2 -cpu pentium -m 128 -rtc base=utc \
	-vga none -device cirrus-vga-gd5434 \
	-drive file=sol24.qcow2,if=none,id=hd,format=qcow2 \
	-device ide-hd,drive=hd,bus=ide.0,unit=0 \
	-drive "${CD:+file=$CD,format=raw,}if=none,id=cd,media=cdrom,readonly=on" \
	-device ide-cd,drive=cd,bus=ide.1,unit=0 \
	-netdev user,id=n0,hostfwd=tcp:127.0.0.1:44423-:23 -device wd8003,netdev=n0 \
	-boot order=c,menu=off \
	-serial mon:stdio \
	"$@"
