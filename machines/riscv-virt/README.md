# RISC-V virt

`qemu-system-riscv64 -M virt` runs 64-bit RISC-V guests.

| Guest | Folder |
|---|---|
| xv6, MIT's teaching Unix: with TCP/IP, a screen and the Archaic browser, and MIT's own one | `xv6` |

The folder has a `run.sh` for ready-made files next to it.
`release/mkrelease.sh` packs it into a kit: see `../release/README.md`.

## xv6

`run.sh` needs `kernel` and `fs.img`, `run-mit.sh` needs `kernel-mit` and
`fs-mit.img`. To make them, in a Linux container with `make`, `perl` and
`gcc-riscv64-linux-gnu`:

    git clone https://github.com/mit-pdos/xv6-riscv mit
    make -C mit TOOLPREFIX=riscv64-linux-gnu- kernel/kernel fs.img

    git clone https://github.com/pandax381/xv6-riscv-net net
    cd net
    git checkout 449c80d671
    git apply .../machines/riscv-virt/xv6/xv6-riscv-lemu.patch
    make TOOLPREFIX=riscv64-linux-gnu- kernel/kernel fs.img
    (cd .../archaic/src && sh mkxv6 .../net)     # github.com/tenox7/archaic
    make TOOLPREFIX=riscv64-linux-gnu- fs.img    # again, with archaic

What the patch adds:

- `kernel/gfx.c`: a 1024 x 768 screen (ramfb, set up through fw_cfg) in the
  4 MB above `PHYSTOP`, with a text console, and virtio-input for a keyboard
  and a tablet on `virtio-mmio-bus.2` and `.3`. Without these devices xv6 has
  only its serial console, as before.
- `gfx()`: a program takes the screen, copies pixels to it and reads events
  (Linux's codes). The console comes back when it exits. `waitio()` waits for
  a socket, an event or some ticks. See `kernel/gfx.h`.
- `kernel/serial.c`: the second serial port as the file `serial`, for the
  serial gateway (`-chardev bbs,id=gw,dir=FOLDER -serial chardev:gw`), with
  the programs `get`, `put` (YMODEM) and `term`. `start.c` looks in the device
  tree if the port is there. The file `keys` gives the console's keys one at a
  time.
- `kernel/vt.h`: the screen's console is a VT100 of 80 columns, for telnet and
  ssh in `term`.
- Programs can read the `time` counter (10 MHz).
- TCP: a new source port for each connection (slirp still has the old one),
  RST ends a connection, closed connections are freed, segments out of order
  are dropped, and one hart at a time takes packets from the queue: with two,
  segments changed places and each page took seconds. When the table of
  connections is full, the oldest one in TIME-WAIT goes.
- Ethernet: each packet, in or out, lost a page of memory (4 KB).
- `ifconfig net0 ADDRESS netmask MASK gateway ADDRESS`, and `init` sets the
  address for QEMU's user network.
- Kernel stacks of 4 pages: the network runs on them, in interrupts too.

The devices must be modern virtio (`-global virtio-mmio.force-legacy=false`),
each on its own bus number, and the network device without checksum and
segmentation offload.

## xv6 for x86-64

Its kit is in `../pc/xv6`. The patch there has the same TCP/IP, system calls and
programs, for an e1000 network card, QEMU's `-vga std` and its vmmouse:

    git clone https://github.com/jserv/xv6-x86_64 x64
    cd x64
    git checkout 117208b
    git apply .../machines/pc/xv6/xv6-x86_64.patch
    make HOST_CC=gcc CROSS_COMPILE=x86_64-linux-gnu-
    (cd .../archaic/src && sh mkxv6 .../x64)
    make HOST_CC=gcc CROSS_COMPILE=x86_64-linux-gnu- fs.img
