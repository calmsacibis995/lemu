Solaris 2.4 for x86 on QEMU's PC (i440FX, one Pentium, 128 MB, Cirrus Logic GD5434 graphics, IDE disk, WD8003 Ethernet card)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
The QEMU window shows the boot and, after half a minute to a minute, the CDE login. Log in as root, no password.
Telnet: telnet localhost 44423, root without a password. The port listens on this computer only.
The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between them, Ctrl-A x quits QEMU at once.
Screen: 1280x1024 with 256 colours. OpenWindows is the other desktop: choose it under Options > Session at the login.
Keyboard and mouse: a PC keyboard (US layout) and a PS/2 mouse. Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go.

Installed:
- Solaris 2.4 for x86, the Entire Distribution, with the video drivers of Driver Update 10.
- 105 patches (the kernel is Generic_101946-64). Without them, 2.4 stops at boot when the clock says 2027.
- CDE 1.0.2 from the Desktop 1.1 CD, with Motif and the developer files.
- Tools of 1996, built for 2.4 at Duke University, in /usr/pkg, with links in /usr/local/bin: GCC and G++ 2.7.1 with libg++, GNU make (gmake), gdb 4.15.1, XEmacs 19.14, Perl 5.003, Python 1.4, groff, bison, flex, autoconf, gtar, less, xv, xfig, gnuplot, gs and ghostview, xbombs (mines), xboard, NCSA Mosaic 2.7b4, Lynx 2.6, ncftp, pine, mc, mtools and more. A tool with the same name as one of Solaris has a g in front: gls, gfind, gawk.
- Newer tools from the Solaris 2.5.1 kit (by Tim Hentenaar): bash 4.3.42, gzip, bzip2, gm4, OpenSSL 1.0.2d and OpenSSH 6.9p1. prngd makes their random numbers.
- /usr/local/lib/compat24 holds a small library with the functions that programs for 2.5 expect and 2.4 lacks. The start scripts in /usr/local/bin load it. Its source is next to it.
- Vim 7.2, built here from source.
- Close xfig before you log out or stop Solaris: the X server of 2.4 crashes at its end when xfig is open, and the text screen is then unreadable until the next start.
- The SSH server is not started at boot. /etc/init.d/sshd start starts it and makes its keys the first time. Give root a password first (passwd).
- Netscape Navigator 4.76: type netscape.
- Archaic 0.15, a web browser that works through WRP: run WRP 4.14.1 or newer (https://github.com/tenox7/wrp) on your computer, then type archaic in a dtterm. It finds WRP at 10.0.2.2:8080. The source is in /usr/local/src/archaic.
/usr/local/bin and /usr/ccs/bin are on everyone's PATH (/etc/profile, /etc/.login and CDE).
Network is QEMU user mode NAT: smc0 has the fixed address 10.0.2.15, gateway 10.0.2.2 (this computer), DNS 10.0.2.3.
CD-ROM: CD=/full/path/file.iso ./run.sh puts a CD on the IDE secondary master. The volume manager mounts it on /cdrom.
Solaris halts the CPU when it has nothing to do (the idle module by Tim Hentenaar), so an idle VM needs little of this computer.
Run init 5 as root: Solaris halts at "Type any key to continue"; then close the window, or press Ctrl-A x in the terminal.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-i386 --version names the commit.
