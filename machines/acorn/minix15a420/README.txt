ARM Minix 1.5.10 on an Acorn Archimedes 420 (ARM2 at 8 MHz, 4 MB, VIDC1a and a 20 MB ST506 hard disc)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).

The Archimedes starts Arthur 1.20, and Arthur starts Minix. At the menu of Minix press = to start.
Log in as root. There is no password. The other user, ast, has the password Wachtwoord.

What is this: in 1990 and 1991 Martin Patzel moved Minix 1.5.10 from the PC to the Archimedes, with virtual memory. He published only his changes to the source, and the program to build it was Acorn's C compiler on Arthur. No disk of it is known. So this disk was built again in 2027 from Tanenbaum's source and Patzel's changes, with a modern cross compiler. /usr/src/CHANGES.ARM has the repairs that it needed.

Use: about 150 commands of Minix 1.5: sh, elvis (vi), mined, ed, sed, bawk, make, m4, nroff, patch, tar, and aclock, a clock.
Not here: a C compiler (Minix 1.5 has none for the ARM), ps (use F1), and the floppy, serial port, printer and network, which the port does not have.
The source of this Minix is in /usr/src.
Keys: F1 shows the processes, F2 the memory. Ctrl-Alt-F12 stops Minix and goes back to Arthur: type sync first.
Under Arthur, the disks of Minix are files: $.Minix.drive0100 is the hard disk (/dev/hd0) and $.Minix.drive0200 the swap space. *Run $.!Boot starts Minix again.
To stop: type sync, wait for the prompt, then close the window or type quit in the terminal. This Minix has no shutdown command.

Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go.
Extra QEMU options are passed through, e.g. ./run.sh -display vnc=127.0.0.1:1. The terminal holds the QEMU monitor.
The ARM2 runs at a fixed pace (-icount): Arthur times the processor when it starts.
The macOS binaries are signed and notarized.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-arm" -mcp-bridge (or the one for your computer) lets an agent such as Claude Code see the screen and type on the keyboard of the running VM. See MCP.md in the QEMU source.
Minix: Andrew S. Tanenbaum, 1987-1991. ARM port: Martin Patzel, 1990-1991. aclock: Antoni Sawicki.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-arm --version names the commit.
