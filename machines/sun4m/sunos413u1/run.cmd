@echo off
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem SunOS 4.1.3_U1 (Solaris 1.1.1B) on a SPARCstation 10: 256 MB RAM, cg3 screen, sound. See run.sh.
rem set RES=1152x900 before run.cmd gives another screen size.
if "%RES%"=="" set RES=1280x1024
bin\windows-%arch%\qemu-system-sparc.exe ^
 -name "Solaris 1.1.1 (SunOS 4.1.3_U1) SPARC SS-10" ^
 -M SS-10 -m 256 ^
 -vga cg3 -g %RES%x8 ^
 -drive file=sunos413u1.qcow2,if=scsi,bus=0,unit=3,format=qcow2 ^
 -nic user,model=lance,hostfwd=tcp:127.0.0.1:41333-:23,hostfwd=tcp:127.0.0.1:41334-:514 ^
 -monitor stdio ^
 %*
