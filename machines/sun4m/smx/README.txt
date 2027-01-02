MINIX 2.0.0 and MINIX 1.7.4 for SPARC (smx, Solaris-Minix; Paul Ashton, University of Canterbury, 1996) on QEMU's SPARCstation 20

smx is MINIX for the Sun: the kernel, the memory manager, the file system, the network server and all the programs are SPARC code. It has no drivers for the machine: it runs in one Solaris 2 process, its disks are files, and its Ethernet is a Solaris program. So this kit has Solaris 2.5 with OpenWindows below it.

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
The QEMU window shows the boot (Sun's OpenBoot 2.25, then Solaris) and then the Solaris login. Log in as root, no password.
Type openwin: the desktop opens with three windows, MINIX 2.0.0 (smx1), MINIX 1.7.4 (smx2) and Solaris. Log in to MINIX as root, the password is minix.
Without the desktop: smx1 or smx2 starts one of them in the terminal you type it in, also over telnet.

In Solaris:
- mlogin smx1 (or smx2) is one more login to a running MINIX. To leave it, press Ctrl-Q Ctrl-U Ctrl-I Ctrl-T.
- mcc is the C compiler for MINIX programs (gcc 2.7.2 and the libraries of MINIX 2.0.0): mcc -o hello hello.c. In MINIX, sunread /tmp/hello >hello copies it in, then chmod +x hello. sunwrite copies a file out.
- /opt/smx200 and /opt/smx174 hold the two systems: src (all the source; make image in src/tools makes the system), disks, doc (smx_ps is the manual, smx_lab_ps a course), smx1.conf and smx2.conf (memory, disks). /opt/gcc is gcc 2.7.2.

Network: the two MINIX systems have an Ethernet of their own: telnet smx2 in smx1, also ftp, rlogin and rsh. It does not reach Solaris.
Solaris is on QEMU user networking: le0 has the fixed address 10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3. Telnet: telnet localhost 24274, root without a password. The port listens on this computer only.

Screen: 1280x1024 in 256 colours. Keyboard and mouse: a Sun type 5 keyboard (US layout) and a Sun mouse. Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go. Click a window to type in it. The right button on the background has the menu, with Exit.
The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between them, Ctrl-A x quits QEMU at once. NOGRAPHIC=1 ./run.sh starts without the screen, with the console on ttya in the terminal.
To stop: shutdown now as root in each MINIX, then init 5 in Solaris. Solaris powers off and QEMU exits. If a MINIX was not shut down, its next start checks its disks.
macOS: if the binary is blocked, run xattr -cr . in this folder.

Notes
- One change to smx: src/Solaris/minix.c gives MINIX a process group of its own. Its system call is a signal to the process group, which killed a shell without job control (minix.c.orig is the original file).
- The network commands in 2.0.0 and 1.7.4 need the relay program: /etc/init.d/smx starts it at boot.

MINIX is free software since 2000 (BSD licence).
AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-sparc" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-sparc --version names the commit.
