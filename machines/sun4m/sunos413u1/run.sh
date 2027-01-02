#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# SunOS 4.1.3_U1 Revision B (Solaris 1.1.1B, 1994) on a SPARCstation 10: 256 MB RAM, a cg3 screen and
# sound. -M SS-5 works too, without sound.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-sparc ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-sparc ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-sparc ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-sparc ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# The disk is at SCSI target 3, which SunOS calls sd0. The firmware is LEMU's OpenBIOS
# (bin/share/qemu). Notes: machines/sun4m/README.md in the QEMU source.
#   RES=1152x900 ./run.sh    another screen size (default 1280x1024)
#   CD=/full/path/file.iso ./run.sh
#                            a CD in a drive at SCSI target 6, which SunOS calls sr0. The drive
#                            has blocks of 512 bytes, as Sun's drives: SunOS can't read others.
# An idle SunOS halts the CPU (sunos-idle is on by default).
# Network: QEMU user networking (NAT). SunOS has the fixed address 10.0.2.15:
# telnet port 41333 and rsh port 41334 on this host.
# The terminal holds the QEMU monitor.
exec "$q" \
	-name "Solaris 1.1.1 (SunOS 4.1.3_U1) SPARC SS-10" \
	-M SS-10 -m 256 \
	-vga cg3 -g "${RES:-1280x1024}x8" \
	-drive file=sunos413u1.qcow2,if=scsi,bus=0,unit=3,format=qcow2 \
	${CD:+-drive "file=$CD,if=none,id=cd,media=cdrom,readonly=on,format=raw"} \
	${CD:+-device scsi-cd,drive=cd,scsi-id=6,physical_block_size=512} \
	-nic user,model=lance,hostfwd=tcp:127.0.0.1:41333-:23,hostfwd=tcp:127.0.0.1:41334-:514 \
	-monitor stdio \
	"$@"
