xv6 for x86-64, MIT's teaching Unix in its 64-bit PC port, with TCP/IP, a screen and the Archaic web browser, on QEMU's PC (2 CPUs, 512 MB, VGA, two IDE disks)

Run ./run.sh (macOS 26+ arm64 or 13+ x86_64, Linux x86_64/aarch64 with glibc 2.34+ and X11/XWayland) or run.cmd (Windows 10+ x64 or arm64).
xv6 starts in a second and shows the shell, $. There is no login. The shell is in the window and in the terminal at the same time.
Commands: ls shows them all. cat README, echo hi > f, wc f, mkdir d, grep xv6 README, ls | wc. There is no editor, no ps and no man.
Ctrl-P lists the processes. Ctrl-D in the shell starts a new shell.
To stop, close the window or press Ctrl-A x in the terminal. xv6 has no shutdown command. Its file system has a log: nothing breaks.
usertests runs xv6's own tests in about a minute, once on each new disk. The lines "trap 14" and "allocuvm out of memory" in it belong to the tests. The end must be ALL TESTS PASSED.

Web: archaic is a web browser. It needs WRP, a small proxy, on your computer: https://github.com/tenox7/wrp, for example docker run --rm -p 8080:8080 tenox7/wrp
Then type archaic in xv6. It looks for WRP at 10.0.2.2:8080, which is your computer's port 8080. Elsewhere: archaic HOST:PORT (a number, xv6 has no DNS). Ctrl-Q quits Archaic.
Network: 10.0.2.15 on QEMU user mode NAT. init sets it at the start. ifconfig shows it. ifconfig net0 ADDRESS netmask MASK gateway ADDRESS changes it.
tcpecho answers what you send: type tcpecho in xv6, then telnet 127.0.0.1 10908 on your computer.
Mouse: the pointer is absolute, and the window never grabs it. Only Archaic uses it.

Files and other computers: xv6's second serial port has LEMU's serial gateway.
- get FILE copies a file from this kit's files folder into xv6, put FILE copies one from xv6 to it. A file of xv6 has at most 266 KB and a name of 14 characters.
- term opens the gateway's prompt, lemu>. help lists its commands: dir, telnet HOST, ssh USER@HOST. Ctrl-\ ends term.
- BBS_DIR=/some/folder ./run.sh takes another folder. Give xv6-riscv64-lemu the same folder, and the two exchange files.

Your own xv6: xv6.img and fs.img are the files that make writes. Copy yours over them.

What is in it
- jserv/xv6-x86_64 (commit 117208b, 2023-07-22), https://github.com/jserv/xv6-x86_64: Brian Swetland's 64-bit port of MIT's xv6, kept up by Jim Huang. MIT itself has only a 32-bit x86 xv6 (no longer developed) and a RISC-V one.
- Changes: the TCP/IP stack microps by YAMAMOTO Masaya (from https://github.com/pandax381/xv6-riscv-net), a driver for the e1000 network card, a graphics mode (Bochs VBE, 1024 x 768), a mouse driver (vmmouse), a driver for the second serial port (COM2) with get, put and term, a VT100 on the screen for telnet and ssh, larger files (266 KB), a larger file system (8 MB) and larger kernel stacks. Each start of a program lost 8 KB of memory: repaired. The patch: https://github.com/tenox7/lemu, machines/pc/xv6/xv6-x86_64.patch.
- archaic: https://github.com/tenox7/archaic.
- LICENSE-xv6: the licence of xv6 (MIT). Built with GCC 14.2.
xv6 has no X11.
An idle VM uses about 1% of a host core.
macOS: if the binary is blocked, run xattr -cr . in this folder.

AI agents (macOS, Linux): in this folder, claude mcp add lemu -s user -- "$PWD/bin/macos-arm64/qemu-system-x86_64" -mcp-bridge (on an Intel Mac bin/macos-x86_64, on Linux bin/linux-x86_64 or bin/linux-aarch64) lets an agent such as Claude Code see the screen and use the keyboard, mouse and serial ports of the running VM. See MCP.md in the QEMU source.
QEMU source: https://github.com/tenox7/lemu branch master (GPLv2, see bin/COPYING). qemu-system-x86_64 --version names the commit.
