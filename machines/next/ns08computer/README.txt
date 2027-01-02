NeXTSTEP 0.8 on the NeXT Computer (68030 at 25 MHz, 68882, 16 MB, 1120x832 screen with 4 greys, SCSI disk, Ethernet, DSP56001)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
The machine starts from NeXT's ROM 1.2 (Rev_1.2.bin), which boots the disk; within a minute the desktop comes up, logged in as me.
The disk is an installation made with the Previous emulator.
Shells: the Terminal application.
Click in the QEMU window to grab the mouse; Ctrl-Alt-G (Ctrl-Option-G on a Mac) lets it go. The NeXT pointer speeds up a lot with fast moves.
Keys: the Command keys are the host's Windows keys (Command on a Mac); Alt (Option) is NeXT's Alternate.
Sound plays on the host's default sound output.
Extra QEMU options are passed through, e.g. ./run.sh -display vnc=127.0.0.1:1.
The terminal holds the QEMU monitor. quit there stops QEMU at once: shut the guest down first, or its disk may need a check at the next boot.
Network: none. This release has no Internet programs (no route, inetd or telnet) and its kernel refuses them, so NeXTSTEP 0.9 is the first kit with a network.
Shut down: press F10 (fn-F10 on most Mac keyboards), the NeXT's Power key, and click Save or Don't Save. The machine turns itself off and QEMU exits. Or as root, halt, then quit in the monitor.
nvram.bin holds the NVRAM: the boot command, the Ethernet address, volume and brightness.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-m68k" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-m68k --version names the commit.
