# Data General AViiON 4600

`qemu-system-m88k -M aviion4600`: the AViiON 4600 server, which is the board
of the AViiON 530 workstation without graphics. One MC88100 at 33 MHz, two
MC88200, 128 MiB RAM, NCR 53C700 SCSI, Am79C900 (ILACC) Ethernet and four
serial ports. It runs DG/UX R4.11MU03.

## Start

The PROM chips are not in this tree. Put the four files (version 1.22, the
names are those of MAME's set `aviion4600`) in one folder and give it with
`-L`, or give all as one file, in the CPU's byte order, with `-bios`.

    truncate -s 2048 nvram.bin
    qemu-system-m88k -M aviion4600 -L roms \
        -drive file=nvram.bin,format=raw,if=mtd \
        -drive file=dgux.img,format=raw,if=none,id=hd \
        -device scsi-hd,drive=hd,scsi-id=0 \
        -drive file=dgux411.iso,format=raw,if=none,id=cd,media=cdrom,readonly=on \
        -device scsi-cd,drive=cd,scsi-id=3 \
        -nic user -display none -serial mon:stdio

The console is the first serial port. The others are port A, port B and the
mouse port.

| SCSI ID | |
|---|---|
| 0 | the system disk |
| 3 | the CD-ROM drive |
| 4 | the tape drive |

RAM: 32, 64, 96 or 128 MiB.

At the PROM's prompt `SCM>`:

| Command | |
|---|---|
| `b sd(ncsc(),3)` | boot the CD-ROM |
| `b sd(ncsc(0,7),0,0)root:/dgux` | boot DG/UX from the disk |
| `f`, then `1` | set the boot path. After that, `b` alone boots it |
| `h` | help |

The PROM drops a key that comes while it still prints. A script must wait for
the echo of each key.

### Start without a key

The PROM boots by itself only if all its long tests passed, and the machine
has the jumper in that skips them (see below). To get it, set the boot path
and change one word of the PROM file for `-bios`, so that the way around the
tests also says that they passed:

| Offset | Old | New |
|---|---|---|
| 0x5774 | `60 21 02 7c` | `60 21 02 70` |

## DG/UX R4.11MU03

- Install: boot the CD-ROM and choose the full release, not the "update only"
  one that the installer offers first.
- Then set the run level in `/etc/inittab`: `def:3:initdefault:`. Without it
  DG/UX starts in single user mode.
- The Ethernet is `dgen0`. Addresses are in `/etc/hosts` and
  `/etc/tcpip.params`.
- Stop: `init 0`, wait for `SCM>`, then quit LEMU. Restart: `init 6`.
- LEMU knows the idle loop of its kernel and sleeps in it.
  `-global mc88100-m88k-cpu.idle-detect=off` turns that off.

## Not there

- The graphics, keyboard and mouse of the 530. The PROM sees a server.
- The synchronous serial ports (68562), the DMA channels and the speaker.
- The error correction of the memory. The PROM has a long test of it, so the
  machine has the jumper in that skips the long tests, and the PROM warns
  about that.
- VMEbus boards, the second Ethernet and the SCSI of the expansion board.
- More than one CPU.

Test: `tests/qtest/aviion-test.c`.
