Solaris 2.6 for x86 on QEMU's PC (i440FX, one Pentium, 256 MB, Cirrus Logic GD5446 graphics, IDE disk, AMD PCnet network)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
The QEMU window shows the boot and, after half a minute to a minute, the CDE login. Log in as root, no password.
Telnet: telnet localhost 44623, root without a password. The port listens on this computer only.
The terminal holds ttya and the QEMU monitor: Ctrl-A c switches between them, Ctrl-A x quits QEMU at once.
Screen: 1280x1024 with 256 colours. OpenWindows is the other desktop: choose it under Options > Session at the login.
Keyboard and mouse: a PC keyboard (US layout) and a PS/2 mouse. Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go.

Installed:
- Solaris 2.6 5/98 for x86, the Entire Distribution, with CDE 1.2.
- The last Recommended patch cluster (2.6_x86 of 3 January 2006: kernel Generic_105182-38).
- 76 packages of the TGCware collection (jupiterrise.com) in /usr/tgcware: GCC and G++ 4.3.6, GNU make 3.82, gdb 7.8, binutils 2.25, bash 4.4, Perl 5.28, Python 2.7.18 (python2.7), Tcl/Tk 8.4, Git 2.53, Vim 8.2 (vim, and gvim with Motif), Emacs 24.5, OpenSSL 3.5, OpenSSH 10.7p2, curl 8.19, wget, rsync, Lynx, Links, screen, GNU coreutils, sed, grep, awk and tar (the names start with g: gls, gsed, ggrep, ggawk, gtar), gzip, bzip2, xz, lzip, zip, autoconf, automake, libtool, bison, flex and more.
- The SSH server is not started at boot. To use it, first give root a password (passwd root), then run /etc/init.d/tgc_sshd start: it makes its own keys. Telnet and rsh work without it.
- Netscape Navigator 4.79: type netscape.
- Archaic 0.15, a web browser that works through WRP: run WRP 4.14.1 or newer (https://github.com/tenox7/wrp) on your computer, then type archaic in a dtterm. It finds WRP at 10.0.2.2:8080. The source is in /usr/local/src/archaic.
/usr/tgcware/bin, /usr/local/bin and /usr/ccs/bin are on everyone's PATH (/etc/profile, /etc/.login and CDE).
Network is QEMU user mode NAT: pcn0 has the fixed address 10.0.2.15, gateway 10.0.2.2 (this computer), DNS 10.0.2.3.
Solaris runs without its APIC driver (pcplusmp is out of /etc/mach): it does not find the interrupts of PCI cards in QEMU's tables.
CD-ROM: CD=/full/path/file.iso ./run.sh puts a CD on the IDE secondary master. The volume manager mounts it on /cdrom.
Solaris halts the CPU when it has nothing to do (the idle module by Tim Hentenaar), so an idle VM needs little of this computer.
Run init 5 as root: Solaris halts at "Type any key to continue"; then close the window, or press Ctrl-A x in the terminal.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-i386 --version names the commit.
