Solaris 1.1.1 (SunOS 4.1.3_U1) on QEMU's SPARCstation 10 (SuperSPARC, 256 MB, cg3 graphics, SCSI disk, Lance network, DBRI sound)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
Log in as root, no password, at the console in the QEMU window (about 30 s after the start), telnet localhost 41333 or rsh localhost port 41334. Telnet and rsh let root in without a password. Both ports listen on this computer only.
Type openwin for OpenWindows 3, or sunview for SunView. The screen is 1280x1024 with 256 colours. RES=1152x900 ./run.sh gives another size, such as 1024x768 or 1600x1200 (Windows: set RES=1152x900, then run.cmd). The text console uses the top part of a big screen.

Installed:
- All of SunOS 4.1.3_U1 from Sun's CD, with Sun C (cc), the man pages, the games and the demos.
- 53 of Sun's patches for 4.1.3_U1: the kernel, libc, NFS, OpenWindows, security and more. The kernel is GENERIC, built from the patched objects.
- In /usr/local: gcc, g++ and g77 2.95.3, GNU make 3.75 (gmake), binutils 2.9.1, gdb 5.2.1, bash 2.05b, coreutils 5.0, gawk, sed, grep, tar (gtar), gzip, less, bison, flex, top and wget.
- Browsers: netscape (Navigator 4.61), netscape1 (Netscape 1.0) and mosaic (NCSA Mosaic 2.7b4). Start them in a cmdtool under OpenWindows. SunOS has no name server set up, so they need addresses such as http://10.0.2.2/ (this computer).
- Archaic 0.15, a web browser that works through WRP: run WRP 4.14.1 or newer (https://github.com/tenox7/wrp) on your computer, then type sunview at the console and archaic in its shelltool. It finds WRP at 10.0.2.2:8080 (setenv WRP in root's .cshrc). Ctrl-Q quits. The source is in /usr/local/src/archaic.
- Micropolis, the city game, for SunView: type micropolis in the shelltool. Source: https://github.com/tenox7/micropolis-sunview.
- SunView games: 2048, bubble, flap, mines, snake, sokoban and tetris. The sources of all but mines and sokoban are in /home/games.

Sound: SunOS plays its sound (/dev/audio) on this computer's sound output. Try /usr/demo/SOUND/play -v 100 /usr/demo/SOUND/sounds/spacemusic.au: SunOS starts with a low volume, and -v 100 is full.
Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go. In OpenWindows, click a window to type in it. Right after OpenWindows or SunView starts, the pointer stands still for the first moment of mouse movement: SunOS is checking the mouse's line speed.
CD-ROM: CD=/full/path/file.iso ./run.sh puts a CD in a drive at SCSI target 6. In SunOS: mount -rt hsfs /dev/sr0 /mnt.
Extra QEMU options are passed through, e.g. ./run.sh -display vnc=127.0.0.1:1.
The terminal holds the QEMU monitor. quit there stops QEMU at once.
Network is QEMU user mode NAT: SunOS is 10.0.2.15 (hostname sunos413u1), the gateway and this computer are 10.0.2.2. SunOS 4 has no DHCP: the address is in /etc/hosts, the gateway in /etc/defaultrouter.
An idle SunOS uses a few percent of one host core: QEMU halts the CPU in SunOS's idle loop (-M SS-10,sunos-idle=off turns that off).
Run shutdown -h now as root. QEMU exits when SunOS has halted.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-sparc" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-sparc --version names the commit.
