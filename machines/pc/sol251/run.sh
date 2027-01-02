#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Solaris 2.5.1 for x86 on a PC (i440FX, one Pentium): 256 MB RAM, IDE disk, Cirrus Logic GD5446
# screen at 1280x1024 with 256 colours, AMD PCnet network (pcn).
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-i386 ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-i386 ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-i386 ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-i386 ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# The window shows the boot (Solaris's Device Configuration Assistant, then the kernel) and
#   the CDE login. The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between
#   them, Ctrl-A x quits.
#   CD=/full/path/file.iso ./run.sh   a CD on the IDE secondary master.
# Network: QEMU user networking (NAT). Solaris has the fixed address 10.0.2.15. Telnet: port 42523
#   on this host. Solaris runs without the APIC (/etc/mach): its APIC driver finds no PCI interrupts.
exec "$q" \
	-name "Solaris 2.5.1 X86 PC" \
	-M pc-i440fx-11.2 -cpu pentium -m 256 -rtc base=utc \
	-vga cirrus \
	-drive file=sol251.qcow2,if=none,id=hd,format=qcow2 \
	-device ide-hd,drive=hd,bus=ide.0,unit=0 \
	-drive "${CD:+file=$CD,format=raw,}if=none,id=cd,media=cdrom,readonly=on" \
	-device ide-cd,drive=cd,bus=ide.1,unit=0 \
	-nic user,model=pcnet,hostfwd=tcp:127.0.0.1:42523-:23 \
	-boot order=c,menu=off \
	-serial mon:stdio \
	"$@"
