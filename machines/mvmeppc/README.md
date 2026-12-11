# PowerPC-based Motorola MVME boards

## MVME1600-001

`-M mvme1600` is a VMEmodule single board computer: an MVME1600-001 base
board with either a PowerPC 603 (MVME1603) or a 604 (MVME1604). The
memory map, the PCI and ISA devices, the board CSRs and the interrupt
routing follow Motorola's *MVME1603/MVME1604 Single Board Computer
Programmer's Reference Guide* (V1600-1A/PGX) and *Installation and Use*
manual (V1600-1A/IH3).

It boots whatever is in its 1 MB of flash, which the PM604 keeps in two
512 KB banks at `0xff000000` and `0xff080000` and repeats every 1 MB
over the top 16 MB. PPCBug is the firmware the board shipped with. Its
two ROM images are the two banks, so join them in order:

    cat ppcbug23-a.bin ppcbug23-b.bin > ppcbug.bin

    qemu-system-ppc -M mvme1600 -m 32 \
        -bios ppcbug.bin \
        -drive file=nvram.bin,if=none,id=nvram,format=raw \
        -global isa-m48t59.drive=nvram \
        -serial mon:stdio -vga std

Serial port 1 is the console of PPCBug and comes out of `-serial`.
`-drive if=pflash` takes a writable 1 MB flash image instead of a
read-only `-bios`.

## What is modelled

- MPC105 "Eagle" PCI bridge and memory controller, with the PReP address
  map A the reference guide describes.
- i82378 (IBC): the two 8259 pairs, the 8254 timer and the DMA
  controllers, and the ISA bus.
- Board CSRs at ISA I/O `0x800`: CPU configuration, software readable
  header, board configuration and DRAM size.
- M48T18 RTC with 8 KB of NVRAM (`isa-m48t59`, ports `0x74`-`0x77`).
- The PC87303 ISASIO with its configuration ports at `0x398`/`0x399`:
  COM1 at `0x3f8` on IRQ4, COM2 at `0x2f8` on IRQ3, the floppy
  controller at `0x3f0` on IRQ6/DMA2, LPT1 at `0x3bc` on IRQ7, and its
  8042 keyboard and mouse controller. Software can move or disable
  these through the configuration registers, as on the board.
- PCI: 53C810 SCSI at device 12 on IRQ14, VME2PCI at device 13 on
  IRQ11, PCnet Ethernet at device 14 on IRQ10, GD5434 video at device
  15 on IRQ15. The PMC slot is the free device 16.
- VME2PCI and the VMEchip2 register window: chip ID and revision, the
  location monitor and signal register, the board status register and
  the general purpose registers.
- The front panel: the six LEDs CHS, BFL, CPU, PCI, FUS and SYS in a
  window of their own. BFL follows the BRDFAIL pin of the CIO (Port A
  bit 6), which software sets. FUS and SYS are lit while the board has
  power and is the VMEbus system controller. There is no checkstop, so
  CHS stays dark; the CPU and PCI activity lights follow the CPU and the
  SCSI traffic on the PCI bus.
