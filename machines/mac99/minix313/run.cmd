@echo off
setlocal
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
rem MINIX 3.1.3 for the PowerPC (MinixPPC, 2006) on a Power Mac G4 (mac99). See run.sh.
rem In MINIX type sync, then close the window.
bin\windows-%arch%\qemu-system-ppc.exe ^
 -name "MINIX 3.1.3 PPC MAC99" ^
 -M mac99,via=pmu-adb -m 256 ^
 -g 1024x768x8 ^
 -kernel minixppc.bin ^
 -drive file=minix313.img,format=raw,media=disk,if=ide,index=0 ^
 -nic none ^
 -monitor stdio ^
 %*
