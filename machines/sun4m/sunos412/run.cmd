@echo off
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem SunOS 4.1.2 (Solaris 1.0.1) on a SPARCserver 600MP: 256 MB RAM, cg6 screen. See run.sh.
rem set RES=1152x900 before run.cmd gives another screen size.
if "%RES%"=="" set RES=1280x1024
bin\windows-%arch%\qemu-system-sparc.exe ^
 -name "Solaris 1.0.1 (SunOS 4.1.2) SPARC 600MP" ^
 -M SS-600MP -m 256 ^
 -vga cg6 -g %RES%x8 ^
 -drive file=sunos412.qcow2,if=scsi,bus=0,unit=3,format=qcow2 ^
 -nic user,model=lance,hostfwd=tcp:127.0.0.1:41223-:23,hostfwd=tcp:127.0.0.1:41214-:514 ^
 -monitor stdio ^
 %*
