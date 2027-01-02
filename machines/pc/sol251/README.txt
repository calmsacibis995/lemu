Solaris 2.5.1 for x86 on QEMU's PC (i440FX, one Pentium, 256 MB, Cirrus Logic GD5446 graphics, IDE disk, AMD PCnet network)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
The QEMU window shows the boot and, after half a minute to a minute, the CDE login. Log in as root, no password.
Telnet: telnet localhost 42523, root without a password. The port listens on this computer only.
The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between them, Ctrl-A x quits QEMU at once.
Screen: 1280x1024 with 256 colours. OpenWindows is the other desktop: choose it under Options > Session at the login.
Keyboard and mouse: a PC keyboard (US layout) and a PS/2 mouse. Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go.

Installed:
- Solaris 2.5.1 (May 1996) for x86, the Entire Distribution, with Driver Update 11 and its video drivers.
- The last Recommended patch cluster (September 2004, kernel Generic_103641-42).
- CDE 1.0.2 from the Desktop 1.1 CD, with Motif and the developer files.
- Packages by Tim Hentenaar in /usr/local: GCC and G++ 3.4.6, GNU make 4.1 (gmake too), gdb 7.9, bash 4.3.42, perl 5.22, tar, gzip, bzip2, xz, m4, OpenSSL 1.0.2d and OpenSSH 6.9p1. The assembler for GCC is GNU as 2.25, with objdump and readelf. g++ links with the static libstdc++: C++ exceptions do not work with the shared one here.
- The SSH server is not started at boot. /etc/init.d/sshd start starts it and makes its keys the first time. Give root a password first (passwd).
- Netscape Navigator 4.79: type netscape.
- Archaic 0.15, a web browser that works through WRP: run WRP 4.14.1 or newer (https://github.com/tenox7/wrp) on your computer, then type archaic in a dtterm. It finds WRP at 10.0.2.2:8080. The source is in /usr/local/src/archaic.
/usr/local/bin and /usr/ccs/bin are on everyone's PATH (/etc/profile, /etc/.login and CDE).
Network is QEMU user mode NAT: pcn0 has the fixed address 10.0.2.15, gateway 10.0.2.2 (this computer), DNS 10.0.2.3.
Solaris runs without its APIC driver (pcplusmp is out of /etc/mach): it does not find the interrupts of PCI cards in QEMU's tables.
CD-ROM: CD=/full/path/file.iso ./run.sh puts a CD on the IDE secondary master. The volume manager mounts it on /cdrom.
Solaris halts the CPU when it has nothing to do (the idle module by Tim Hentenaar), so an idle VM needs little of this computer.
Run init 5 as root: Solaris halts at "Type any key to continue"; then close the window, or press Ctrl-A x in the terminal.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-i386 --version names the commit.
