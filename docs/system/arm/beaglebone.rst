BeagleBone Black (``beaglebone-black``)
=======================================

The ``beaglebone-black`` model emulates the BeagleBone Black, a single-board
computer with a Texas Instruments AM335x (Cortex-A8) and 512 MB of memory.

Emulated devices:

- Interrupt controller
- Timers, with the 1 ms timer
- Clock and power control (PRCM) and the control module
- RTC, with the alarm that turns the board off
- UARTs
- GPIO
- I2C controllers
- SD card slot (MMC 0)
- Ethernet (CPSW) with its PHY
- On I2C bus 0: the board's EEPROM, the TPS65217 power chip with the power
  button, and the TDA19988 HDMI transmitter (registers and EDID)

Not there: a picture (the LCD controller), USB, the eMMC, the EDMA
controller, the watchdog and the PRU.

Boot options
""""""""""""

The machine has no boot ROM. Use ``-kernel`` with a Linux zImage and
``-dtb``, or with an ELF file. ``-drive if=sd`` is the SD card. QEMU needs a
card whose size is a power of two. The console is the first serial port.

``system_powerdown`` in the monitor presses the power button.

MINIX 3.3.0 runs on this machine: see ``machines/beaglebone`` in the source
tree. Linux starts too: Debian 12 (Linux 6.1) was tested up to the shell of
its installer, not with the SD card and the network.
