QNX Software Development Platform 6.4.0 (2008) with the Photon desktop in 1280x1024 at 16-bit colour, on QEMU's PC (Pentium III, 512 MB, standard VGA, VMware mouse, 8 GB IDE disk, IDE CD-ROM, NE2000 PCI Ethernet, Ensoniq AudioPCI sound)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
QNX boots to the Photon login in about 40 seconds. User: root, no password: type root, then press Enter two times.
Mouse: seamless. The pointer goes into and out of the QEMU window with no click and no grab.
Desktop: Launch, at the bottom left, has the programs by group: Games, Internet, Utilities, Configure and others. The shelf at the right has the same groups.
Software: the full development suite on QNX itself: QNX Neutrino 6.4.0, the Photon microGUI, Firefox 2 (its name here is Bon Echo), gcc 4.2.4, g++, gdb, qcc, the Photon and system documentation in the help viewer. From the QNX 6.2.1 repository: bash, Perl 5.8, Vim 6.1, mc, Lynx, wget, OpenSSL, mpg123, madplay, xmp and unrar (/opt/bin).
Web today: Archaic shows today's web pages on old computers. It gets them as pictures from WRP (https://github.com/tenox7/wrp): run WRP on this computer, it listens on port 8080. Then, in QNX, Launch > Internet > Archaic Web Browser, or type archaic HOST:PORT in a terminal for a WRP on another computer. Ctrl-Q quits. Source: https://github.com/tenox7/archaic
Games: Columns, Solitaire, Othello, Peg, Video Poker, Doom, Heretic and Hexen (the demos).
C: gcc -o hello hello.c makes the program hello. A Photon program also needs -lph. The targets ARM, PowerPC, SH and x86 are there (this release has no MIPS): ntoarm-gcc, ntoppc-gcc, ntosh-gcc and ntox86-gcc.
Network: TCP/IP by DHCP on QEMU user mode NAT: QNX gets 10.0.2.15, this computer is 10.0.2.2. telnet localhost 22640 logs in (root, no password); the port listens on this computer only. /usr/local/bin/netretry asks DHCP again until there is an address.
CD-ROM: CD=file.iso ./run.sh starts with a CD in the drive, or type change cd0 file.iso in the QEMU monitor (the terminal that started run.sh). Then, in a terminal in QNX: mount -t cd /dev/cd0 /fs/cd0. Before you change the CD: umount /fs/cd0.
Sound: the Ensoniq AudioPCI (ES1370), /dev/snd.
Screen size: /etc/system/config/display.conf has xres, yres and pixel_format (rgb565) for the VESA driver (vesabios): 1280x1024 in 16-bit colour. argb8888 gives 32-bit colour, but then Doom, Heretic and Hexen show wrong colours. The old file is display.conf.orig. Restart QNX after a change.
Shut down: type shutdown in a terminal as root. QNX stops and the PC restarts: when the BIOS text shows, type quit in the QEMU monitor.
macOS: if the binary is blocked, run xattr -cr . in this folder.

QNX 6 notes
- The disk has one partition: Power-Safe file system, partition type 179.
- QNX 6.1 to 6.4 call the PCI BIOS and expect that the installation check keeps the register EDI. SeaBIOS clears it, and then QNX finds no PCI bus: no network and no sound. pcibios-edi.bin (run.sh loads it with -option-rom) puts the register back. Its source is pc-bios/optionrom/pcibios-edi.S in LEMU.
- Network card: the NE2000 PCI (ne2k_pci). QNX finds it by itself (devn-ne2000.so). Leave it: the drivers of the older releases do not work with QEMU's PCnet.
- /etc/rc.d/rc.local starts inetd (telnet and ftp) and vmmouse, the seamless mouse. vmmouse reads the VMware mouse in absolute mode (the backdoor at I/O port 0x5658) and gives Photon raw pointer events. It opens no pointer region: with one, the login script ph would stop the keyboard driver. It closes the PS/2 mouse port, because that port reports no button while you drag. Source: /usr/local/src/vmmouse/vmmouse.c. Build: gcc -O2 -o vmmouse vmmouse.c -lph.
- QNX asks DHCP for an address only once, at the start, and gives up after some seconds. rc.local also starts netretry (/usr/local/bin/netretry, a shell script): it looks every 10 seconds, asks again until the card has an address, and then ends. If the network program ends before that, it starts it again.
- Licence: the disk holds a licence key (/etc/qnx/license/licenses), so qcc works. gcc, g++ and all other programs do not need one.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-i386 --version names the commit. LEMU added for QNX 6: pcibios-edi.bin, repairs in the NE2000 (the receive ring, the reset) and vmmouse, the seamless mouse for Photon (machines/pc/qnx6/tools/vmmouse.c in the source).
