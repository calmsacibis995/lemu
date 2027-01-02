MINIX 3.3.0 for ARM on a BeagleBone Black (TI AM335x, Cortex-A8, 512 MB, SD card, Ethernet)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+) or run.cmd (Windows 10+ x64 or arm64).
MINIX starts by itself. The login prompt comes after about 30 seconds. The console is the serial port of the board: it is your terminal, there is no window.
Log in as root. The password is minix.
C: gcc -o hello hello.c, then ./hello. This is GCC 4.5.4. Also here: make, vi, ftp, telnet, rcp, the games in /usr/games (tetris, adventure and others) and about 400 other commands, most of them from NetBSD. man NAME shows the manual.
Network: NAT, 10.0.2.15 by DHCP. MINIX has telnet and ftp, as client and as server. telnet localhost 24331 on your computer logs in to MINIX. ping NAME works, host NAME does not: that is a fault of this MINIX.
Files from the Internet: ftp -o FILE http://SERVER/PATH (no https).
To stop, type shutdown -p now as root: MINIX turns the board off and QEMU ends. reboot works too. If you quit before that, the next start checks the disk.
Keys: Ctrl-A C = QEMU monitor and back, Ctrl-A X = quit at once, Ctrl-A A = Ctrl-A.

What is this: the SD card of MINIX 3.3.0 (September 2014) from www.minix3.org. It is the first release of MINIX for ARM. Its boot loader is not used: minix330.elf has the kernel and the boot modules from the card. Changes on the card: the network driver is on, telnet and ftp start at boot, root has a password, the console is an xterm and the card is 4 GB.
The power button (system_powerdown in the monitor) does not stop MINIX: its driver sees the button, but init does nothing.
MINIX says at the start: four lines "i2c(warn)Write Error! Status=1006", because there are no expansion boards (capes), and "MUSB revision 0x00000000", because QEMU's board has no USB. Both are normal.
Not here: a picture (MINIX has a driver for the screen of the board, QEMU has no LCD controller for it), USB, clang, pkgin and ssh. No binary packages for ARM are known.
The tests of MINIX are in /usr/tests/minix-posix: ./run starts them.
The clock is in UTC. For your time zone: export TZ=CET-1CEST (for example).

Extra QEMU options are passed through, e.g. ./run.sh -serial vc -display sdl for a window in place of the terminal.
The macOS binaries are signed and notarized.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-arm" -mcp-bridge (or the one for your computer) lets an agent such as Claude Code use the serial port of the running VM. See MCP.md in the QEMU source.
MINIX: Vrije Universiteit, Amsterdam, and the MINIX 3 community (BSD licence, www.minix3.org).
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-arm --version names the commit.
