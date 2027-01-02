# BeagleBone Black

**TL;DR** `minix330/run.sh` boots MINIX 3.3.0 for ARM on `-M beaglebone-black`
to a login on the serial port, with the network. The machine is new in LEMU:
its devices are listed in
[docs/system/arm/beaglebone.rst](../../docs/system/arm/beaglebone.rst).

| Guest | State |
|---|---|
| MINIX 3.3.0 (`minix330`) | multi-user, network, GCC, reboot, power off |
| Linux 6.1 (Debian 12's armhf installer: `vmlinuz`, `initrd.gz`, `am335x-boneblack.dtb`) | starts to its shell on the serial port; that installer has no driver modules for the SD card and the Ethernet port |

## Kit

[minix330/run.sh](minix330/run.sh) and [run.cmd](minix330/run.cmd) start the
kit `minix330arm-lemu` (see [README.txt](minix330/README.txt)).
[release/mkrelease.sh](release/mkrelease.sh) packs it from the one build of
[../release](../release/README.md):

    sh release/mkrelease.sh minix330 VMDIR STAGE/arm minix330arm-lemu.tar.lz

`VMDIR` holds `minix330.qcow2`, the SD card, and `minix330.elf`.

## Making the card

From `minix_arm_sd_bbxm-3.3.0.img` (www.minix3.org, 2 GB). It was made for the
BeagleBoard-xM, and the BeagleBone Black starts from it too.

1. `qemu-img convert` to qcow2 and `qemu-img resize` to 4G: QEMU wants a card
   whose size is a power of two.
2. Copy the files of the first partition (FAT, sector 2048) to a folder, then
   `minix330/mkelf.py minix330.elf FOLDER`. U-Boot loads the kernel and eleven
   modules to fixed addresses and calls the kernel with a command line.
   `mkelf.py` puts all of it in one ELF file for `-kernel`. The console is
   `tty00` here; `tty02`, as in the card's `uEnv.txt`, is the one of the
   BeagleBoard-xM, and with it init finds no console.
3. In MINIX:
   - `/etc/inet.conf`: `eth0 lan8710a 0 { default; };`
   - `/etc/rc.daemons`: `daemonize tcpd telnet in.telnetd` and
     `daemonize tcpd ftp /usr/libexec/ftpd`
   - `/etc/ttys`: the type of `console` and `ttyp*` is `xterm`, `ttyp*` are
     `secure` (else root can't log in over telnet), `ttyc1` to `ttyc3` are off
   - `/etc/ftpusers`: `root allow`
   - `passwd`

`dd` of MINIX takes `bs=65536`, not `bs=1m`: that writes single bytes.

## Tests

The tests of MINIX are in `/usr/tests/minix-posix`; `./run` starts them.
Results on `-M beaglebone-black`:

| Tests | Result |
|---|---|
| 1 to 42, 44 to 46, 49, 50, 52 to 56, 58 to 61, 63 to 69, 72, 73, 76 to 78, sh1, sh2, interp, mfs, vnd | pass |
| isofs | MINIX skips it: "Currently known to be failing" |
| 48 | fails: it wants the address `static.minix3.org` had in 2014 |
| 75 | fails at times: the kernel counts CPU time in 32 bits, which overflow after 4.3 s at 1000 ticks a second |
| 47, 51, 57, 62 | not run: they are for x86 only |
| 43, 70, 71, 74, 79 | not finished: stopped after 5 to 10 minutes each, without an error |

Tests that only compute or make system calls are slow: on a busy Mac 45 needed
a quarter of an hour, and 70 makes ten million calls.

The qtest `am335x-test` checks the devices without a guest.
