# Intel Cyclone EP80960BB (experimental)

`qemu-system-i960 -M cyclone` is a small LEMU model of an Intel Cyclone
EP80960BB evaluation board with an 80960KB (Kx) CPU module: one i960KB
CPU, RAM, a boot ROM at address 0, and one 16C550 serial port. It loads
an ELF (`EM_960`) or raw image with `-kernel`. A raw image loads at the
start of DRAM, `0xa0000000`; an ELF loads at its own addresses and enters
at its entry point.

Memory map:

- `0x00000000` 256 KiB boot ROM
- `0xa0000000` DRAM (`-m 2` to `-m 32`, default 2 MiB)
- `0xb0000000` 16C550 serial port, registers spaced 4 bytes apart

`-bios FILE` loads a raw boot ROM image at `0x00000000`. The image must
fit in 256 KiB and begin with a valid i960 Initialization Message (IMI)
header. The first eight 32-bit little-endian words are: SAT pointer,
PRCB pointer, checksum word, starting instruction pointer, and four
check words. The one's-complement sum of the eight words must be
`0xffffffff`. Without `-bios`, the ROM contains a small valid IMI header
that jumps to a branch-to-self loop. With `-kernel`, the machine enters
the kernel directly and does not run the boot ROM.

The serial port is clocked at 1.8432 MHz and its interrupt line is wired
to CPU pin INT1, as on the Cyclone Kx board, but the CPU does not deliver
external interrupts yet, so guests must poll the UART.

## Limits

This is not a complete Cyclone or i960 emulation. The CPU interprets the
80960KB integer instruction set and the common loads, stores, branches,
calls, register frames, arithmetic, logical, bit, shift, compare, and
integer multiply/divide instructions. It has a flat 32-bit address space
with no MMU, no floating point unit, no instruction cache, no trace or
fault machinery, and no external interrupt delivery. The Z8536 CIO
counter/timers, expansion flash, SCSI, Ethernet, and other Cyclone
devices are not modelled. A full monitor ROM or operating system does
not run yet.
