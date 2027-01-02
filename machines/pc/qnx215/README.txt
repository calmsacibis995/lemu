QNX 2.15C (Quantum Software Systems, 1989) with QNX Windows 2.3.5 in 256 colours at 1280x1024 (up to 2048x1536), TCP/IP and the C86 compiler, on QEMU's PC (486, 16 MB, IBM 8514/A, 64 MB IDE disk, WD8003EB Ethernet, Microsoft serial mouse)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
QNX boots by itself to QNX Windows (OPEN LOOK) in about 12 seconds, with a Shell window. There are no passwords.
Click in the QEMU window to use the mouse. Ctrl-Alt-G lets it go.
Menu: right-click the desktop. Programs has the File Manager, Shell, the QWEdit editor, the Archaic web browser, Calculator, Clock, Symbol Editor, Interface Editor, Mandelbrot, Gnuplot, Chess, Othello, Solitaire, Video Poker, Hypertext, slides and more. Click the pin to keep a menu open.
Text console: Exit in the menu ends QNX Windows. Press Enter. At Login: type / for the superuser, or qnx. win starts QNX Windows again.
Screen size: 1280x1024 at the start. For another size: Exit in the menu, press Enter, log in as /, then type win and the size, such as win 2048x1536. Sizes: 1024x768 1280x1024 1600x1200 1920x1080 1920x1200 2048x1536. To keep a size, put it in the last line (win) of /config/sys.init.
Web today: Archaic shows today's web pages on old computers. It gets them as pictures from WRP (https://github.com/tenox7/wrp): run WRP on this computer, it listens on port 8080. Then start Web Browser Archaic in the Programs menu, or type archaic HOST:PORT in a Shell window for a WRP somewhere else. Ctrl-Q quits. Source: https://github.com/tenox7/archaic
Network: SpiderTCP 5.1 on a Western Digital WD8003EB ISA card. QEMU user mode NAT: QNX is 10.0.2.15, this computer is 10.0.2.2. telnet localhost 10215 logs in (type / at Login:); the port listens on this computer only. FTP transfers do not work through NAT: ftpd has no passive mode.
QNX 2 in short: ^ is the parent directory, files or ls lists files, tsk shows the tasks, slay NAME kills one, query 3 shows the free space, ed FILE is the editor, more shows a file, locate is grep, COMMAND ? shows the help of a command. 3:/ is the hard disk. A text file ends its lines with RS (0x1e).
C: cc hello.c makes the program hello.
expl qnx2.15 tells what is new in 2.15.
No floppies: QNX 2.15 that started from the hard disk cannot read the floppy drive of QEMU. To move files, quit QEMU and use qnx2fs.py on the host (Python 3; https://github.com/tenox7/lemu, machines/pc/qnx221/tools). It needs a raw disk: qemu-img convert -O raw qnx215.qcow2 qnx215.img, then for example qnx2fs.py put -t qnx215.img hello.c /hello.c (-t for text files) or qnx2fs.py extract qnx215.img DIR, then qemu-img convert -O qcow2 qnx215.img qnx215.qcow2.
To stop, close your programs, wait a few seconds, then quit QEMU. There is no shutdown command.
An idle VM uses about 2% of a host core.
macOS: if the binary is blocked, run xattr -cr . in this folder.

Notes
- Installed from the four 360 KB floppies of QNX 2.15C with Quantum's install program. Disk: 978 cylinders, 4 heads, 32 sectors, driver disk.at.
- It boots the protected mode kernel, /netboot/os.2.15Catp, which calls itself 3.15C and has all 16 MB. The real mode kernel, os.2.15Cpcat, calls itself 2.15C and has only 640 KB: the timer task does not start then. To change: boot 3:/netboot/os.2.15Cpcat d=3:/drivers/disk.at -p +q
- rtc, date and clock come from QNX 2.21, because the rtc of 2.15 does not know a year after 1999. Without a valid date, login ends with DIVIDE exception. Some patched copies of these floppies go around that with a changed login, which then shows a wrong date. Here login is the original.
- The C86 compiler and /lib (1989) also come from the 2.21 disk: the floppies have no compiler.
- QNX Windows, SpiderTCP (/etc), the shared C libraries (/dynalib, dyna) and Archaic also come from the 2.21 disk. They run on 2.15 with no change. net starts TCP/IP, win starts QNX Windows.
- The login text shows the year 2027 as 127. files shows no year after 1995.
- Start file: /config/sys.init.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-i386" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-i386 --version names the commit.
