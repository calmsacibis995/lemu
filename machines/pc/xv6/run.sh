#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# xv6 for x86-64 (MIT's teaching Unix, 64-bit port) on a PC: 2 CPUs, 512 MB, VGA,
# an e1000 network card on NAT (127.0.0.1:10908 is xv6's port 7, for tcpecho) and two
# IDE disks: xv6.img (boot block and kernel) and fs.img (the files).
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-x86_64 ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-x86_64 ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-x86_64 ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-x86_64 ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# The shell is in the window and in the terminal. Ctrl-A c = QEMU monitor, Ctrl-A x = quit.
# Second serial port: the LEMU serial gateway (-chardev bbs). In xv6: get FILE, put FILE, term.
# BBS_DIR: the folder for the files.
dir=${BBS_DIR:-files}
mkdir -p files
exec "$q" \
 -name "xv6 X86_64 PC" \
 -M pc -m 512 -smp 2 \
 -drive file=xv6.img,index=0,media=disk,format=raw \
 -drive file=fs.img,index=1,media=disk,format=raw \
 -vga std \
 -nic user,model=e1000,hostfwd=tcp:127.0.0.1:10908-:7 \
 -serial mon:stdio \
 -chardev "bbs,id=gateway,dir=$dir" -serial chardev:gateway \
 "$@"
