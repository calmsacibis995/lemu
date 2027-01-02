@echo off
setlocal
cd /d "%~dp0"
rem the QEMU for x64 or ARM64 Windows
set arch=x86_64
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set arch=arm64
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set arch=arm64
bin\windows-%arch%\qemu-system-i386.exe ^
 -name "QNX 6.5.0 SP1 PENTIUM3 PC" ^
 -M pc,vmport=on -cpu pentium3 -m 512 ^
 -serial none -parallel none -global isa-fdc.fallback=144 ^
 -rtc base=localtime ^
 -vga std ^
 -option-rom pcibios-edi.bin ^
 -global piix3-ide.bios-bus-master=on ^
 -drive file=qnx650.qcow2,if=none,id=hd0,format=qcow2 ^
 -device ide-hd,drive=hd0,bus=ide.0,unit=0 ^
 -drive if=none,id=cd0,media=cdrom,readonly=on ^
 -device ide-cd,drive=cd0,bus=ide.1,unit=0 ^
 -nic user,model=ne2k_pci,hostfwd=tcp:127.0.0.1:22650-:23 ^
 -device ES1370,addr=5 ^
 -monitor stdio ^
 %*
