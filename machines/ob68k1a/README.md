# Omnibyte OB68K1A (ob68k1a)

**TL;DR** `-M ob68k1a` is the Omnibyte OB68K1A, a Multibus computer board of
1982 with a 68000. Whitesmiths Idris/S68K 2.1 of January 1983, an early UNIX
work-alike, installs from its five floppies and runs multi-user from the hard
disk.

It needs the boot ROM: the file `/boot/cbootob` of the first Idris floppy.

## Quick start

    qemu-system-m68k -M ob68k1a -bios cbootob \
        -drive if=ide,file=hd.img,format=raw \
        -drive if=floppy,file=disk0.img,format=raw,readonly=on \
        -rtc base=1999-01-01T12:00:00 \
        -display none -serial mon:stdio

Make `hd.img` with 35651584 zero bytes: four file systems of 17408 blocks. The
console is the terminal; Ctrl-A C switches to the QEMU monitor.

- `boot: select disk unit (0-3)`: 0 is the hard disk, 2 the floppy.
- `>`: type the kernel's name, `idris` on the hard disk.
- `#`: one user. Ctrl-D starts multi-user mode. Log in as `root`, no password.
- `sync`, then Ctrl-A X: stop.

Install: follow the file `Guide.ob` on the first floppy. To change the floppy,
use `change floppy0 disk1.img raw` in the QEMU monitor. `Install` takes three
minutes, 30 on the real board.

Idris knows the years 1970 to 1999. 1999 has the days of 2027: take 28 years
off until the year fits.

## Options

| Option | Default | Use |
|---|---|---|
| `-m` | 512K | 128 KB to 8 MB, in steps of 64 KB |
| `-bios` | none | the Idris boot ROM (at fe4000), or 32 KB with MACSbug at fe0000 |
| `-drive if=ide` | none | hard disks 0 and 1: raw, 512 bytes in a sector |
| `-drive if=floppy` | none | 8-inch floppy drives 0 and 1: raw, the sectors in their order |
| `-serial` | the terminal | ports 0 (console) and 1 (`tty1`) |
| `-rtc base=` | now | the MSM5832 calendar clock, which `calclk` reads |

## Code

`hw/m68k/ob68k1a.c` is the board and the clock. The chips:
`hw/char/mc6850.c` (serial), `hw/timer/mc6840.c` (timer),
`hw/misc/mc68230.c` (parallel ports), `hw/block/sms5001.c` (the Scientific
Micro Systems disk controller).
