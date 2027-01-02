#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# MINIX 3.3.0 for ARM on a BeagleBone Black (Cortex-A8, 512 MB): SD card, Ethernet, and
# the console on the serial port, which is this terminal.
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-arm ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-arm ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-arm ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-arm ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# minix330.elf has the kernel and the boot modules of the SD card (mkelf.py).
# Ctrl-A C = QEMU monitor, Ctrl-A X = quit. In MINIX shutdown -p now ends QEMU.
# Network: QEMU user networking (NAT), 10.0.2.15 by DHCP. telnet 127.0.0.1 24331
exec "$q" \
 -name "MINIX 3.3.0 ARM BEAGLEBONE" \
 -M beaglebone-black -m 512 \
 -kernel minix330.elf \
 -drive file=minix330.qcow2,format=qcow2,if=sd \
 -nic user,hostfwd=tcp:127.0.0.1:24331-:23 \
 -display none -serial mon:stdio \
 "$@"
