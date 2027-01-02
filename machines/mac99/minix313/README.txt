MINIX 3.1.3 for the PowerPC (MinixPPC, 2006) on a Power Mac G4 (256 MB, 1024x768 screen, IDE disk)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
MINIX starts in a few seconds. Wait for "ibook login:" before you press a key: a key in the first seconds stops the start. If that happens, close the window and start again.
Log in as root. There is no password.
The console is the upper half of the screen. The port keeps the lower half for messages of the kernel, and it is empty when all is well.
Commands: ls /bin /usr/bin shows them, about 100: sh, cat, cp, dd, find, grep, ls, mkfs, sort, stty, tar, who and others. The editor is ed; mined does not work on this console, which knows no screen codes. Programs of the MINIX tests are in /home/test.
Date: date 0102271530 sets 2 January 2027, 15:30. The clock starts in 1970.
To stop, type sync, then close the window. halt does not work in this port: it never ends and does not save.
Ctrl-C can end the login shell too: then log in again.

What is this: Ingmar A. Alting moved MINIX 3 from the PC to the PowerPC for his master's thesis at the Vrije Universiteit, Amsterdam, and published it in September 2006. No later release of MINIX runs on the PowerPC. He made it for one computer, the Apple iBook G4. Here a small boot loader starts his system image, without changes on disk, and changes 22 instructions in memory: 15 for the addresses of this Power Mac, and 7 that printed test messages of the port on the lower half of the screen.
Not in this port: a C compiler, a network, floppies, a shutdown that works. Some of the MINIX tests fail or hang. It was a research project.

Extra QEMU options are passed through, e.g. ./run.sh -display vnc=127.0.0.1:1. The terminal holds the QEMU monitor.
The macOS binaries are signed and notarized.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-ppc" -mcp-bridge (or the one for your computer) lets an agent such as Claude Code see the screen and type on the keyboard of the running VM. See MCP.md in the QEMU source.
MINIX: Andrew S. Tanenbaum and the Vrije Universiteit, Amsterdam (BSD licence). PowerPC port: Ingmar A. Alting. The port, its sources and the thesis: http://download.minix3.org/iso/minix-ppc-port-release-1.tgz
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-ppc --version names the commit.
