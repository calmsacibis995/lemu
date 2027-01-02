# Data General AViiON 530 and 4600

| Machine | |
|---|---|
| `-M aviion530` | the workstation: 8-bit colour graphics of 1280x1024, keyboard, mouse |
| `-M aviion4600` | the server: the console is the first serial port |

Both are `qemu-system-m88k`, with the same board: one MC88100 at 33 MHz, two
MC88200, 128 MiB RAM, NCR 53C700 SCSI, Am79C900 (ILACC) Ethernet and serial
ports. They run DG/UX 5.4R3.00 (also the C2 Trusted one, 5.4R3.00T), 5.4R3.10,
R4.11MU03 and R4.11MU06, and the 530 runs its X server, Motif and xdm. The 5.4
releases also have X.desktop.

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

The serial ports are the console, port A, port B and, on the 4600 only, the
mouse port.

For the workstation: `-M aviion530`, without `-display none -serial
mon:stdio`. The PROM and DG/UX then take the screen and the keyboard as the
console.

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
| `b st(ncsc(0,7),4)` | boot the tape |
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

## Kits

`dgux411/` (R4.11MU03), `dgux411mu06/`, `dgux54r310/`, `dgux54r300/` and
`dgux54r300t/` have the run scripts of the portable kits,
`release/mkrelease.sh` packs them (see `../release/README.md`). The kits have
the disk of an installed system, which starts X on the 530, and their
`prom.bin` has the change above.

## DG/UX 5.4R3.00 and 5.4R3.10

- Install on the 530: boot the CD-ROM and choose "Install Software" and "All
  steps". Make `root` and `usr` larger than the installer wants to
  (400000 and 1400000 blocks do).
- The CD-ROM has X11, and the installer builds a kernel with the graphics.
- Then set the run level, as for R4.11. DG/UX starts with the graphical login.
- `/usr/opt/xdt/RUN` starts X.desktop 3.5 (IXI), which is on these CD-ROMs.
- 5.4R3.00T has no login for root, and some failed ones lock the account. Log
  in as `proto`, with the password that the installer asked for, and use `su`.

## X.desktop at the login

xdm runs `.Xsession` in the home directory of the user, if there is one, and
else `/usr/lib/X11/xdm/system.Xsession` (mwm and an xterm). So X.desktop needs
no other user, only this file, with mode 755:

    #!/bin/sh
    PATH=${PATH}:/usr/bin/X11; export PATH
    mwm &
    xterm &
    /usr/opt/xdt/bin/xdt3 || wait

The session ends with X.desktop (File, Exit). X.desktop writes in the home
directory. `proto` of 5.4R3.00T has `/` there and may not write in it: make
`/home/proto`, give it to user 50 and group 100, and put its name under
`*home_directory` in `/etc/tcb/aa/user/proto/attr_svc/base`.

## DG/UX R4.11MU03

- Install: boot the CD-ROM and choose the full release, not the "update only"
  one that the installer offers first.
- Then set the run level in `/etc/inittab`: `def:3:initdefault:`. Without it
  DG/UX starts in single user mode.
- The Ethernet is `dgen0`. Addresses are in `/etc/hosts` and
  `/etc/tcpip.params`.
- Stop: `init 0`, wait for `SCM>`, then quit LEMU. Restart: `init 6`.
- A kernel that was made on the 4600 has no graphics. For the 530, put the
  lines `kbd()` and `grfx()` into the system file in `/var/Build` and build
  the kernel again. It also boots on the 4600.
- The CD-ROM has only an update of X11. Load the packages `X11`, `X11.sde` and
  `X11.man` from the CD-ROM of 5.4R3.10 with `admpackage -o load`, and then
  `admpackage -o setup`. If that was on the 4600, xdm has no screen: copy
  `Xservers.proto` to `Xservers` in `/var/X11/xdm`.
- There is no X.desktop: the release notice says that it is a separate product
  from R4.11 on.

## DG/UX R4.11MU06

- The last DG/UX for the 88000 (June 1999). It is on tape, in
  <https://archive.org/details/dgux-r411-mu06-june99>: one file for each tape
  file. Put them in one SIMH tape image, in their order, as records of 512
  bytes, with a tape mark after each file, and use it as the tape drive:

      -drive file=dgux411mu06.tap,format=raw,if=none,id=t0 \
      -device scsi-tape,scsi-id=4,drive=t0

- Install: boot the tape and choose "Install Software" and "All steps". On the
  530 the installer builds a kernel with the graphics.
- The rest is as for R4.11MU03. The tape has no X11 at all.
- The `xdm` of 5.4R3.10 starts, but ends at the login, and X with it: it calls
  `aa_get_session_kit`, which MU06 took out of `/usr/lib/libtrust.so.1`. Copy
  that library from R4.11MU03 to `/usr/lib/libtrust.so.0`, and change the name
  in `/usr/opt/X11/bin/xdm` from `libtrust.so.1` to `libtrust.so.0`.

## Idle

LEMU knows the idle loops of the DG/UX kernels above and sleeps in them.
`-global mc88100-m88k-cpu.idle-detect=off` turns that off.

## Graphics

- `hw/m88k/aviion-fb.c`: the graphics controller with its frame buffer of
  1536x1024 pixels, two overlay planes and a Bt458. Commands take no time.
- The X server of DG/UX uses BITBLT, LINE and the transfers. CLINE, POLY, the
  shading and the interrupts are made from the manual, and no program has
  tried them yet.
- `hw/m88k/aviion-kbd.c`: a PC/AT keyboard (scan code set 3) at an SCN2661.
- The mouse is a serial one of five bytes at 1200 baud, at the second DUART.
- Trace events: `aviion_fb_*` and `aviion_kbd_*`.

## Not there

- The 24-bit graphics with the Z buffer.
- The synchronous serial ports (68562), the DMA channels and the speaker.
- The error correction of the memory. The PROM has a long test of it, so the
  machine has the jumper in that skips the long tests, and the PROM warns
  about that.
- VMEbus boards, the second Ethernet and the SCSI of the expansion board.
- More than one CPU.

Test: `tests/qtest/aviion-test.c`.
