@echo off
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem ARM Minix 1.5.10 on an Acorn Archimedes 420: ARM2, 4 MB RAM, a 20 MB ST506 hard disc. See run.sh and README.txt.
bin\windows-%arch%\qemu-system-arm.exe ^
 -name "Minix 1.5 Archimedes" ^
 -M a420 -m 4M -bios arthur120.rom ^
 -icount shift=7,align=on,sleep=on ^
 -drive file=cmos.bin,format=raw,if=mtd ^
 -drive file=hd.qcow2,format=qcow2,if=ide,index=0 ^
 -nic none ^
 -monitor stdio ^
 %*
