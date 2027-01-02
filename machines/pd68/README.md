# PD68 Monoboard (pd68)

**TL;DR** `-M pd68` is the PD68 Monoboard, a Norwegian VMEbus computer board of
the middle of the 1980s with a 68000. Whitesmiths Idris 3.11 starts from its
hard disk and runs multi-user, with an ANSI C compiler and its kernel sources.

It needs the EPROM: `pd68.rom`, 32 KB, the monitor SNACKSbug 2.1.

## Quick start

    qemu-system-m68k -M pd68 -bios pd68.rom -kernel idrisk1a \
        -drive if=ide,file=hd.img,format=raw \
        -display none -serial mon:stdio

`idrisk1a` is the kernel, a file from the disk's source folder. The console is
the terminal; Ctrl-A C switches to the QEMU monitor.

- `root>`: one user. `date 9901011200` sets the clock (years 70 to 99), Ctrl-D
  starts multi-user mode. Log in as `root`, no password.
- `sync`, then Ctrl-A X: stop.

Without `-kernel` you get the monitor; `HE` lists its commands. The real
computer started like this, from a floppy with the kernel file on it:

    FR1 FE4 0 ED
    G 1008

## Options

| Option | Default | Use |
|---|---|---|
| `-m` | 3584K | up to 3584 KB; kernel 3.11 needs about 2 MB |
| `-kernel` | none | a Whitesmiths object file, started in place of the EPROM |
| `-drive if=ide` | none | hard disks 0 and 1: raw, 512 bytes in a sector |
| `-drive if=floppy` | none | floppy drives 0 and 1: raw, 819200 bytes (80 x 2 x 10 x 512) |
| `-serial` | the terminal | ports 0 (console) and 1 (`tty1`) |

## Code

`hw/m68k/pd68.c` is the board. The chips: `hw/char/scn2661.c` (serial),
`hw/misc/mc68230.c` (SASI port and timer), `hw/block/wd1002shd.c` (the SASI
hard disk controller), `hw/block/wd1772.c` (the WD2797 floppy controller).
