DG/UX R4.11MU06 (Data General, June 1999) on QEMU's Data General AViiON 530: Motorola 88100 at 33 MHz, 128 MB, 1280x1024 in 256 colors, SCSI disk, Ethernet

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
DG/UX boots by itself to the X login in about a minute.
Log in as root, no password: type root, press Enter, then Enter again at the password.
X.desktop 3.5 by IXI, a desktop with icons, starts after the login, with an xterm. Open an icon with a double click. To log out: File, then Exit.
The file /.Xsession starts it. For plain X11 with the Motif window manager, type mv /.Xsession /Xsession.off and log in again. The red background then is how DG/UX shows that you are root.

Programs: type the name in the xterm.
- xsysadm &: the system administration of DG/UX in windows. sysadm is the same in the terminal.
- admvdisk -o list shows the virtual disks, admpdisk -o list the physical ones.
- gcc 2.7.2 is the C compiler. dbx and perl 4 are there too.
- man shows the manual pages. More X programs: ls /usr/bin/X11.
Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go.

Network is QEMU user mode NAT: DNS and TCP from DG/UX to the Internet work. DG/UX is 10.0.2.15, this computer is 10.0.2.2.
From this computer: telnet localhost 2399. The port listens on this computer only. root has no password: passwd sets one.

Stop: init 0 as root. Wait for SCM>, then close the window, or type quit in the terminal. Do not just close the window: new files can be lost. init 6 restarts DG/UX.
The same disk also runs on the server AViiON 4600, with the console in the terminal (macOS, Linux): ./run.sh -M aviion4600 -display none -serial mon:stdio. At SCM> press Ctrl-A, then X.
X11 and X.desktop are from the CD of DG/UX 5.4R3.10, because the tape of R4.11MU06 has none.
The xdm of that CD needs a function that R4.11MU06 took out of libtrust: /usr/lib/libtrust.so.0 is the library of R4.11MU03, and only xdm uses it.
This is the last DG/UX for the 88000. The tape of this release is from https://archive.org/details/dgux-r411-mu06-june99.
The terminal holds the QEMU monitor. quit there stops QEMU at once.
CD: the drive (SCSI ID 3) is empty. In the monitor, change cd FILE.iso puts a CD in. The DG/UX CDs and the tape are at https://osarchive.dmtr.ru/os/dgux/.
The time zone is US Pacific (/etc/TIMEZONE).
Extra QEMU options are passed through, e.g. ./run.sh -display vnc=127.0.0.1:1.
prom.bin is Data General's PROM 1.22 with one byte changed, so that it starts without a key. It keeps its settings in nvram.bin. Do not delete that file: the PROM would stop at SCM>. There, b sd(ncsc(0,7),0,0)root:/dgux starts DG/UX.
There is no sound. The Windows binaries are not tested.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-m88k" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard and mouse of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-m88k --version names the commit. The machine was written with the help of Data General's manuals and of MAME's AViiON driver.
