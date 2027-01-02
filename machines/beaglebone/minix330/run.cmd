@echo off
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem MINIX 3.3.0 for ARM on a BeagleBone Black: see run.sh and README.txt.
rem The console is this window. Ctrl-A C = QEMU monitor, Ctrl-A X = quit.
bin\windows-%arch%\qemu-system-arm.exe ^
 -name "MINIX 3.3.0 ARM BEAGLEBONE" ^
 -M beaglebone-black -m 512 ^
 -kernel minix330.elf ^
 -drive file=minix330.qcow2,format=qcow2,if=sd ^
 -nic user,hostfwd=tcp:127.0.0.1:24331-:23 ^
 -display none -serial mon:stdio ^
 %*
