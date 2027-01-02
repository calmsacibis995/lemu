#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Pack a MINIX kit: run.sh, run.cmd and README.txt from ../mkkit.py, the disk
# and files from VMDIR, the binaries from BINDIR
# usage: pack.sh GUEST VMDIR BINDIR OUT.tar.lz
#   GUEST   a key of ../mkkit.py -list: 11, 12, 13, 170, ... 340, vmd
#   VMDIR   holds minixGUEST.img (raw); 11, 12 and 13 also boot.img, root.img,
#           ibm-xebec-62x0822-1985.bin and xt-model.bin; 15 also minix15b.img
#           (the second disk) and boot.img; it is only read
#   BINDIR  STAGE/i386 of ../../release/stage.sh
set -e
[ $# -eq 4 ] || { echo "usage: $0 GUEST VMDIR BINDIR OUT.tar.lz" >&2; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../../.." && pwd)
g=$1 vm=$2 bin=$3 files= fw= b=
l=$(python3 "$here/../mkkit.py" -list | grep "^$g|") ||
    { echo "$0: no guest $g" >&2; exit 1; }
k=$(echo "$l" | cut -d'|' -f2)
# files that QEMU looks up by name in pc-bios; kvmvapic.bin: the option ROM
# for the CPU's local APIC
roms="kvmvapic.bin $(echo "$l" | cut -d'|' -f4)"
case $l in
*'|xt|'*) files="boot.img root.img"
    fw="ibm-xebec-62x0822-1985.bin xt-model.bin" ;;
*'|at|'*) files=boot.img b=b ;;
esac
for f in minix$g.img ${b:+minix$g$b.img} $files $fw; do
    [ -f "$vm/$f" ] || { echo "$0: no $vm/$f" >&2; exit 1; }
done
plats="macos-arm64 macos-x86_64 linux-x86_64 linux-aarch64 windows-x86_64 windows-arm64"
for p in $plats; do
    [ -d "$bin/$p" ] || { echo "$0: no $bin/$p" >&2; exit 1; }
done
out=$(cd "$(dirname "$4")" && pwd)/$(basename "$4")
# the macOS binaries must be signed with the Developer ID and notarized
sh "$here/../../release/sign-mac.sh" -c "$bin/macos-arm64"
sh "$here/../../release/sign-mac.sh" -c "$bin/macos-x86_64"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
r=$t/$k
mkdir -p "$r/bin/share/qemu/keymaps"

for x in "$g" ${b:+"$g$b"}; do
    qemu-img convert -f raw -O qcow2 "$vm/minix$x.img" "$r/minix$x.qcow2"
    chmod 644 "$r/minix$x.qcow2"
done
for x in $files; do cp "$vm/$x" "$r/"; chmod 644 "$r/$x"; done
if [ -n "$fw" ]; then
    mkdir "$r/fw"
    for x in $fw; do cp "$vm/$x" "$r/fw/"; done
    chmod 644 "$r"/fw/*
fi
python3 "$here/../mkkit.py" "$g" "$r"
sed 's/$/\r/' "$r/run.cmd" > "$t/run.cmd"
mv "$t/run.cmd" "$r/run.cmd"
cp "$top/COPYING" "$top/COPYING.LIB" "$r/bin/"
find "$top/pc-bios/keymaps" -type f ! -name meson.build \
    -exec cp {} "$r/bin/share/qemu/keymaps/" \;
for p in $plats; do
    cp -a "$bin/$p" "$r/bin/"
done
for x in $roms; do
    cp "$top/pc-bios/$x" "$r/bin/share/qemu/"
    cp "$top/pc-bios/$x" "$r/bin/windows-x86_64/share/"
    cp "$top/pc-bios/$x" "$r/bin/windows-arm64/share/"
done

COPYFILE_DISABLE=1 tar --no-mac-metadata --no-xattrs --uid 0 --gid 0 \
    --uname root --gname root -C "$t" -cf - $k | plzip -9 > "$out.tmp"
lzip -t "$out.tmp"
mv "$out.tmp" "$out"
