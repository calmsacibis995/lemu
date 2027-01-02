#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Pack a Power Mac G4 (mac99) kit: the disk, run.sh, run.cmd, README.txt, OpenBIOS, the
# VGA ROM with its Mac OS driver, and qemu-system-ppc for macOS, Linux and Windows.
# machten414: Power MachTen 4.1.4 on Mac OS 9.2.2. VMDIR holds the disk disk.qcow2, as
# the user's VM folder does. It is only read. The pack converts the disk again, which
# leaves out the zeroed free space.
# minix313: MINIX 3.1.3 for the PowerPC. VMDIR holds minixppc.bin and minix313.img.
# BINDIR is STAGE/ppc from ../../release/stage.sh.
# OUT names the kit: the folder inside is its file name without .tar.lz.
# usage: mkrelease.sh machten414|minix313 VMDIR BINDIR OUT.tar.lz
set -e
[ $# -eq 4 ] || { echo "usage: $0 machten414|minix313 VMDIR BINDIR OUT.tar.lz" >&2; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../../.." && pwd)
os=$1 vm=$2 bin=$3
case $os in
machten414) files=disk.qcow2 share="qemu_vga.ndrv" ;;
minix313) files="minixppc.bin minix313.img" share= ;;
*) echo "unknown OS: $os" >&2; exit 1 ;;
esac
for f in $files; do
    [ -f "$vm/$f" ] || { echo "$0: no $vm/$f" >&2; exit 1; }
done
plats="macos-arm64 macos-x86_64 linux-x86_64 linux-aarch64 windows-x86_64 windows-arm64"
for p in $plats; do
    [ -d "$bin/$p" ] || { echo "$0: no $bin/$p" >&2; exit 1; }
done
case $4 in
*.tar.lz) name=$(basename "$4" .tar.lz) ;;
*) echo "OUT must end in .tar.lz" >&2; exit 1 ;;
esac
out=$(cd "$(dirname "$4")" && pwd)/$(basename "$4")
# the macOS binaries must be signed with the Developer ID and notarized
sh "$top/machines/release/sign-mac.sh" -c "$bin/macos-arm64"
sh "$top/machines/release/sign-mac.sh" -c "$bin/macos-x86_64"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
r=$t/$name
mkdir -p "$r/bin/share/qemu/keymaps"

if [ "$os" = machten414 ]; then
    qemu-img convert -O qcow2 "$vm/disk.qcow2" "$r/$os.qcow2"
    chmod 644 "$r/$os.qcow2"
else
    for f in $files; do cp "$vm/$f" "$r/"; chmod 644 "$r/$f"; done
fi
cp "$here/../$os/run.sh" "$here/../$os/README.txt" "$r/"
sed 's/$/\r/' "$here/../$os/run.cmd" > "$r/run.cmd"
cp "$top/COPYING" "$top/COPYING.LIB" "$r/bin/"
find "$top/pc-bios/keymaps" -type f ! -name meson.build \
    -exec cp {} "$r/bin/share/qemu/keymaps/" \;
for p in $plats; do
    cp -a "$bin/$p" "$r/bin/"
done
for d in "$r/bin/share/qemu" "$r/bin/windows-x86_64/share" "$r/bin/windows-arm64/share"; do
    mkdir -p "$d"
    for f in openbios-ppc vgabios-stdvga.bin $share; do
        cp "$top/pc-bios/$f" "$d/"
    done
done

COPYFILE_DISABLE=1 tar --no-mac-metadata --no-xattrs --uid 0 --gid 0 \
    --uname root --gname root -C "$t" -cf - "$name" | plzip -9 > "$out.tmp"
lzip -t "$out.tmp"
mv "$out.tmp" "$out"
