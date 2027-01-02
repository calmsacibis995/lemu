# MINIX 3.1.3 for the PowerPC on the Power Mac G4 (mac99)

**TL;DR** `run.sh` boots MinixPPC, the port of MINIX 3 to the iBook G4 by
Ingmar A. Alting (Vrije Universiteit, 2006), on `-M mac99,via=pmu-adb` to a
login. [loader](loader) starts his system image as it is and adapts it in
memory. It needs LEMU 67cf34eb10 (the OpenPIC's timers).

## Kit

`run.sh` and `run.cmd` start the kit `minix313mac99-lemu` (see
[README.txt](README.txt)). [../release/mkrelease.sh](../release/mkrelease.sh)
packs it:

    sh ../release/mkrelease.sh minix313 VMDIR STAGE/ppc minix313mac99-lemu.tar.lz

`VMDIR` holds `minixppc.bin` and `minix313.img`. To make them from
`minix-ppc-port-release-1.tgz` (http://download.minix3.org/iso/):

1. `minix.fs.img.tgz` has the 10 MB root file system `10MB.img`, and that has
   the system image `boot/minixppc`.
2. `loader/mk.sh minixppc OUTDIR` makes `minixppc.bin`.
3. `loader/mkdisk.py minix313.img 10MB.img` makes the disk: an Apple partition
   map with the root in partition 2, `/dev/c0d0p1`.

## The loader

It does the work of the port's boot monitor: it puts the 12 processes in
memory, makes the page table and the parameters, and calls the kernel. The
port has the addresses of one iBook G4 in it, so the loader changes 22
instructions in memory. It checks the old one first.

| Process | Change |
|---|---|
| kernel | the address of the screen (3 places) |
| kernel | the number of CPUs in the OpenPIC: a real KeyLargo says 4, QEMU's says 1, and the kernel takes that as an error |
| kernel | interrupts by edge, not level: it turns an interrupt on again before the driver has looked at the disk |
| kernel | no test messages on the lower half of the screen (7 calls): each page that the disk driver asks for made one that looked like a crash. Real errors still show |
| `at_wini` | PCI number, addresses and interrupt 13 of the KeyLargo's ATA bus (8 places) |
| `macio` | ask the PMU "system ready" once: QEMU's has no answer to it |
| `macio` | a key event is number 0x14, not 0x16 |

## Known problems

All are the port's own.

- A key press before the login prompt stops the start: the interrupt comes
  before its driver does.
- `halt` never ends and does not write the disk: `sync`, then quit.
- The console knows no escape sequences: `mined` is of no use.
- Of the 40 MINIX tests (`/home/test`, as root) 9 pass (1, 4, 5, 8, 10, 13,
  14, 16, 35), 5 report errors (2, 7, 24, 29, 37), 10 need another user or
  setuid, and the others do not end.
