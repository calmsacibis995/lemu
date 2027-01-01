# MINIX on PCs

Kits of the PC versions of MINIX, 1.1 (1987) to 3.3.0 (2014).
`mkkit.py` has one table with the options, the README text and the notes of
each version. It writes run.sh, run.cmd and README.txt:

    python3 mkkit.py -list             # the versions
    python3 mkkit.py 204 DIR           # the files of one kit
    sh release/pack.sh 204 VMDIR STAGE/i386 OUT/minix204x86-lemu.tar.lz

MacMinix 1.5 is in [../q800](../q800).

## Machines

| MINIX | Machine | Why |
|---|---|---|
| 1.1, 1.2, 1.3 | IBM PC XT ([../xt](../xt)): boot floppy in A, root floppy in B, `/usr` on a 10 MB Xebec disk | The kernels have an XT disk driver. The model byte at FFFFE must be FE: on an AT they use the AT disk interrupt (`xt-model.bin`, `-device loader`). `isa-fdc.no-wrap-seek=on`, or each track ends with "Unrecoverable disk error". `isa-serial.thre-kick=off`, or the kernel hangs at the start. |
| 1.7.0 | 486, WD8003E | It has no NE2000 driver. |
| 1.7.1 to 2.0.4 | 486, NE2000 (ISA) | |
| 3.1.0, 3.1.1 | Pentium III, NE2000 (ISA), `-icount shift=3` | They time the IDE disk with short loops. A fast host is too fast for them. |
| 3.1.2 to 3.2.1 | Pentium III, NE2000 (PCI), Cirrus GD5446 | X.org hangs in the video BIOS of the standard VGA. |
| 3.3.0 | Pentium III, NE2000 (PCI) | |

- `ata_no_dma=1` is set in the boot monitor of 3.1.2 and 3.1.3.
- The PCI NE2000 needs `dp8390_arg='DPETH0=pci'` in /usr/etc/rc.local
  (3.1.2 to 3.1.6), or `dp8390_0_arg` and a line `eth0 dp8390 0 { default; };`
  in /etc/inet.conf (3.1.7 and up).
- `/etc/rc.daemons.dist` copied to `/etc/rc.daemons` starts telnet, ftp and
  rsh (3.1.2 and up). 3.2.0 and up let root in only when /etc/ttys has
  `secure` for ttyp*.

## The disks of MINIX 1.1 to 1.3

These versions have no installer for a hard disk. `tools/` makes the disks
from the floppy images:

- `mkmfs.py` makes one file system from the files of many floppies.
- `xtdisk.py` puts file systems in an XT disk image.
- `oldboot.py` changes the boot floppy: root in drive B, and 17 sectors a
  track (the 1.2 and 1.3 floppies on the net are for RLL disks with 25).
- `mfs.py` lists and reads MINIX file systems (V1, V2, V3). `zero` clears the
  free space before a kit is packed.
