@echo off
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem MINIX 2.0.0 and 1.7.4 for SPARC (smx) under Solaris 2.5 on a SPARCstation 20 (sun4m): 512 MB RAM, CG14 screen at 1280x1024. See run.sh.
rem The terminal holds ttya and the QEMU monitor: Ctrl-A c switches, Ctrl-A x quits.
bin\windows-%arch%\qemu-system-sparc.exe ^
 -name "Minix 2.0.0 SPARC SS-20" ^
 -M SS-20 -bios ss20-obp-2.25.bin -m 512 ^
 -vga cg14 -serial mon:stdio ^
 -drive file=nvram.bin,if=none,id=nvram,format=raw -global sysbus-m48t08.drive=nvram ^
 -drive file=smx.qcow2,if=scsi,bus=0,unit=3,format=qcow2 ^
 -nic user,model=lance,hostname=sol25,hostfwd=tcp:127.0.0.1:24274-:23 ^
 %*
