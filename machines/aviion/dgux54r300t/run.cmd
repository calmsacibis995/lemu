@echo off
setlocal
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem DG/UX 5.4R3.00T (C2 Trusted) on a Data General AViiON 530 (MC88100), 128 MB RAM. See README.txt and run.sh.
rem This window is the QEMU monitor.
bin\windows-%arch%\qemu-system-m88k.exe ^
 -name "DG/UX 5.4R3.00T (C2 Trusted) 88100 AViiON 530" ^
 -M aviion530 -m 128 -bios prom.bin ^
 -drive file=nvram.bin,format=raw,if=mtd ^
 -drive file=dgux54r300t.qcow2,format=qcow2,if=none,id=hd ^
 -device scsi-hd,drive=hd,scsi-id=0 ^
 -drive if=none,id=cd,media=cdrom,readonly=on ^
 -device scsi-cd,drive=cd,scsi-id=3 ^
 -nic user,model=ilacc,hostfwd=tcp:127.0.0.1:2398-:23 ^
 -monitor stdio ^
 %*
