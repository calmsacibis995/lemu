#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Pack a kit of the Data General AViiON 530: the disk, the NVRAM, the PROM,
# run.sh, run.cmd, README.txt and qemu-system-m88k for macOS, Linux and Windows.
# dgux411: DG/UX R4.11MU03. dgux411mu06: R4.11MU06. dgux54r310: 5.4R3.10.
# dgux54r300: 5.4R3.00. dgux54r300t: 5.4R3.00T, the C2 Trusted one.
# VMDIR holds dgux.img (raw), nvram.bin and prom.bin, the PROM in the CPU's byte
# order with the change for the start without a key (../README.md).
# VMDIR is only read. The pack converts the disk to qcow2. The NVRAM is in the
# kit because it has the boot path.
# BINDIR is STAGE/m88k from ../../release/stage.sh.
# OUT names the kit: the folder inside is its file name without .tar.lz.
# usage: mkrelease.sh dgux411|dgux411mu06|dgux54r310|dgux54r300|dgux54r300t VMDIR BINDIR OUT.tar.lz
set -e
usage() { echo "usage: $0 dgux411|dgux411mu06|dgux54r310|dgux54r300|dgux54r300t VMDIR BINDIR OUT.tar.lz" >&2; exit 1; }
[ $# -eq 4 ] || usage
case $1 in
dgux411|dgux411mu06|dgux54r310|dgux54r300|dgux54r300t) ;;
*) usage ;;
esac
os=$1
shift
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../../.." && pwd)
vm=$1 bin=$2 kit=$here/../$os
for f in dgux.img nvram.bin prom.bin; do
    [ -f "$vm/$f" ] || { echo "$0: no $vm/$f" >&2; exit 1; }
done
plats="macos-arm64 macos-x86_64 linux-x86_64 linux-aarch64 windows-x86_64 windows-arm64"
for p in $plats; do
    [ -d "$bin/$p" ] || { echo "$0: no $bin/$p" >&2; exit 1; }
done
case $3 in
*.tar.lz) name=$(basename "$3" .tar.lz) ;;
*) echo "OUT must end in .tar.lz" >&2; exit 1 ;;
esac
out=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
# the macOS binaries must be signed with the Developer ID and notarized
sh "$here/../../release/sign-mac.sh" -c "$bin/macos-arm64"
sh "$here/../../release/sign-mac.sh" -c "$bin/macos-x86_64"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
r=$t/$name
mkdir -p "$r/bin/share/qemu/keymaps"

qemu-img convert -f raw -O qcow2 "$vm/dgux.img" "$r/$os.qcow2"
cp "$vm/nvram.bin" "$vm/prom.bin" "$r/"
chmod 644 "$r/$os.qcow2" "$r/nvram.bin" "$r/prom.bin"
cp "$kit/run.sh" "$kit/README.txt" "$r/"
sed 's/$/\r/' "$kit/run.cmd" > "$r/run.cmd"
cp "$top/COPYING" "$top/COPYING.LIB" "$r/bin/"
find "$top/pc-bios/keymaps" -type f ! -name meson.build \
    -exec cp {} "$r/bin/share/qemu/keymaps/" \;
for p in $plats; do
    cp -a "$bin/$p" "$r/bin/"
done

COPYFILE_DISABLE=1 tar --no-mac-metadata --no-xattrs --uid 0 --gid 0 \
    --uname root --gname root -C "$t" -cf - "$name" | plzip -9 > "$out.tmp"
lzip -t "$out.tmp"
mv "$out.tmp" "$out"
ls -l "$out"
