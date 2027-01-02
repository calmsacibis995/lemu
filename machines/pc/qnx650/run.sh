#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
cd "$(dirname "$0")" || exit 1
case "$(uname -s)-$(uname -m)" in
Darwin-arm64) q=bin/macos-arm64/qemu-system-i386 ;;
Darwin-x86_64) q=bin/macos-x86_64/qemu-system-i386 ;;
Linux-x86_64) q=bin/linux-x86_64/qemu-system-i386 ;;
Linux-aarch64) q=bin/linux-aarch64/qemu-system-i386 ;;
*) echo "No QEMU binary for $(uname -sm)" >&2; exit 1 ;;
esac
# QNX 6.5.0 SP1 with Photon: a Pentium III with 512 MB, a standard VGA
# (Photon's VESA driver, 1024x768), the VMware mouse (vmport, absolute), an
# 8 GB IDE disk, an IDE CD-ROM, an NE2000 PCI on QEMU's user network and an
# Ensoniq AudioPCI (ES1370).
# No -nodefaults: with it the sound card has no sound output. The isa-fdc
# setting takes the floppy drive away.
# pcibios-edi.bin is an option ROM that keeps EDI over the PCI BIOS check:
# QNX 6.1 to 6.4 find no PCI bus without it.
# The sound card is in PCI slot 5, so that it has its own interrupt (10). In
# slot 4 it shares 11 with the NE2000: QNX can then hang on it.
# CD=file.iso ./run.sh puts a CD in the drive.
exec "$q" \
 -name "QNX 6.5.0 SP1 PENTIUM3 PC" \
 -M pc,vmport=on -cpu pentium3 -m 512 \
 -serial none -parallel none -global isa-fdc.fallback=144 \
 -rtc base=localtime \
 -vga std \
 -option-rom pcibios-edi.bin \
 -global piix3-ide.bios-bus-master=on \
 -drive file=qnx650.qcow2,if=none,id=hd0,format=qcow2 \
 -device ide-hd,drive=hd0,bus=ide.0,unit=0 \
 -drive "if=none,id=cd0,media=cdrom,readonly=on${CD:+,file=$CD}" \
 -device ide-cd,drive=cd0,bus=ide.1,unit=0 \
 -nic user,model=ne2k_pci,hostfwd=tcp:127.0.0.1:22650-:23 \
 -device ES1370,addr=5 \
 -monitor stdio \
 "$@"
