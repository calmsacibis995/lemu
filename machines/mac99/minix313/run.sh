#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# MINIX 3.1.3 for the PowerPC (MinixPPC, 2006) on a Power Mac G4 (mac99): 256 MB, VGA at
# 1024x768, ADB keyboard on the PMU, IDE disk.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-ppc ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-ppc ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-ppc ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-ppc ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# minixppc.bin has the boot loader and the system image: see
# machines/mac99/minix313/README.md in the QEMU source. This MINIX has no driver for a network card.
# The terminal holds the QEMU monitor. In MINIX type sync, then close the window.
exec "$q" \
	-name "MINIX 3.1.3 PPC MAC99" \
	-M mac99,via=pmu-adb -m 256 \
	-g 1024x768x8 \
	-kernel minixppc.bin \
	-drive file=minix313.img,format=raw,media=disk,if=ide,index=0 \
	-nic none \
	-monitor stdio \
	"$@"
