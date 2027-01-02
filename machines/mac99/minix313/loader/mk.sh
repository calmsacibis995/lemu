#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Make minixppc.bin, for -kernel: the loader with the system image in it.
# usage: mk.sh MINIXPPC OUTDIR
#   MINIXPPC  boot/minixppc of the port's 10 MB root file system
# needs LLVM's clang, llvm-objcopy and ld.lld (LLVM and LLD name them)
set -e
[ $# -eq 2 ] || { echo "usage: $0 MINIXPPC OUTDIR" >&2; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
L=${LLVM:-/opt/homebrew/opt/llvm/bin} D=${LLD:-/opt/homebrew/opt/lld/bin/ld.lld}
F="--target=powerpc-none-elf -mcpu=7400 -mno-altivec -ffreestanding -fno-builtin -O2 -Wall -fno-pic"
[ "$1" -ef "$2/minixppc" ] || cp "$1" "$2/minixppc"
cd "$2"
"$L/clang" $F -I. -c "$here/start.S" -o start.o
"$L/clang" $F -c "$here/loader.c" -o loader.o
"$D" -m elf32ppc -T "$here/link.ld" -e _start start.o loader.o -o minixppc.elf
"$L/llvm-objcopy" -O binary minixppc.elf minixppc.bin
