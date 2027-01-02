/*
 * Data General AViiON 530 and 4600
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One MC88100 at 33 MHz with two MC88200, on the board of the AViiON 530
 * workstation and the 4600 server.
 *
 *   00000000  RAM, at most 128 MiB; after a reset the PROM, until the
 *             program turns on the address decoder
 *   80000000  frame buffer
 *   ffc00000  PROM, 512 KiB
 *   fff00000  the CMMUs, each at its ID
 *   fff80000  MK48T12 clock and NVRAM
 *   fff82000  two SCC2692 DUARTs, and the keyboard
 *   fff84000  interrupt registers
 *   fff85000  VMEbus interrupts
 *   fff87000  utility control and status
 *   fff88000  CPU control and status, VMEbus address decoder
 *   fff89000  graphics
 *   fff8d000  SCN68562 DUSCC, and five DMA channels
 *   fff8e000  extended interrupt registers
 *   fff8f000  four interval timers, and the real-time clock
 *   fff8ff00  memory control
 *   fffb0000  NCR 53C700 SCSI
 *   fffb0100  Am79C900 ILACC Ethernet
 *
 * An access to an address without a resource is a bus error, and the PROM
 * and DG/UX find the devices that way. The VMEbus has no boards.
 *
 * The machine aviion530 is the workstation: with the 8-bit colour graphics, a
 * keyboard, and a mouse at port A of the second DUART. The PROM and DG/UX take
 * these for the console if they find them. The machine aviion4600 is the
 * server, and has its console at the first serial port.
 *
 * Reference: "Programming System Control and I/O Registers: AViiON 4600 and
 * 530 Series", Data General 014-002076.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "exec/cpu-common.h"
#include "chardev/char.h"
#include "chardev/sunkbd.h"
#include "hw/char/scn2681.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/sysbus.h"
#include "hw/m88k/aviion-fb.h"
#include "hw/m88k/aviion-kbd.h"
#include "hw/m88k/mc88200.h"
#include "hw/net/ilacc.h"
#include "hw/nvram/eeprom93xx.h"
#include "hw/scsi/ncr53c700.h"
#include "migration/vmstate.h"
#include "net/net.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "system/blockdev.h"
#include "system/qtest.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "system/system.h"
#include "target/m88k/cpu.h"
#include "trace.h"

#define TYPE_AVIION_MACHINE MACHINE_TYPE_NAME("aviion-common")
OBJECT_DECLARE_TYPE(AviionState, AviionClass, AVIION_MACHINE)

struct AviionClass {
    MachineClass parent_class;

    bool graphics;              /* and a keyboard and a mouse */
};

#define ROM_SIZE        (512 * KiB)
#define ROM_BASE        0xffc00000
#define UTIL_BASE       0xfff80000
#define UTIL_SIZE       (512 * KiB)

/*
 * The timers count at half the speed of the system clock. The manual does not
 * say so, but DG/UX takes them for this, and the PROM waits 2^24 counts for a
 * second.
 */
#define TIMER_CLOCK     16670000
#define PIT_SHIFT       8               /* the PITs count each 256 clocks */

/* Interrupt status */
#define IST_ABT         31
#define IST_ACF         30
#define IST_DTI         28
#define IST_KBD         22
#define IST_SF          20
#define IST_DUART1      17
#define IST_SWI         0x0f00000f

/* Extended interrupt status */
#define EXIST_RTC       31
#define EXIST_PIT(n)    (27 + (n))
#define EXIST_DMA(n)    (21 + (n))
#define EXIST_SCC       20
#define EXIST_LAN0      19
#define EXIST_SCSI0     17
#define EXIST_VIDEO     15
#define EXIST_DUART2    13

/* Utility control and status */
#define UCS_PUP         0x4000          /* only software sets it */
#define UCS_MASK        0x7fff
#define UCS_RESET       0x061b

/* CPU control and status */
#define CCS_VADV        0x0001
#define CCS_MADV        0x0002

/* Error */
#define ERROR_IOTO      0x8000
#define ERROR_NELA      0x4000
#define ERROR_VBE       0x1000

#define VAD_ENTRIES     2048
#define VAD_INDEX(val)  extract32(val, 21, 11)

#define WHOAMI_1CPU_2CMMU 0xa1

/* PIT and RTC command */
#define CNT_RESET       1
#define CNT_INTACK      2
#define CNT_TEST        4
#define CNT_ENABLE      8

/* The two serial EEPROMs of the board, a 93C56 each, at FFF8FF10 */
#define RESUME_DATA     (1 << 15)
#define RESUME_CLK      (1 << 14)
#define RESUME_CS       (1 << 13)
#define PERS_DATA       (1 << 11)
#define PERS_CLK        (1 << 10)
#define PERS_CS         (1 << 9)
#define EEPROM_WORDS    128

/* Both fuses of the I/O connectors are good */
#define FUSES_GOOD      0x03

/* Memory control and status */
#define MDC_MASK        0x7f
#define MDS_MASK        0x1b
#define MDS_NO_TEST     0x40            /* there is no test module */

#define NR_PITS         4
#define NR_DMA          5

typedef struct AviionPit {
    AviionState *board;
    QEMUTimer *timer;
    uint32_t count;             /* while it stands still */
    int64_t start;              /* when the count was "count" */
    uint8_t cmd;
} AviionPit;

typedef struct AviionDma {
    uint32_t sg, ad, cnt, cmd, stat;
} AviionDma;

/* The registers of an 8 bit chip, one in the low byte of each word */
typedef struct AviionLane {
    MemoryRegion io;
    MemoryRegion *chip;
} AviionLane;

struct AviionState {
    MachineState parent_obj;

    M88KCPU cpu;
    MC88200State cmmu_code, cmmu_data;
    SCN2681State duart[2];
    NCR700State scsi;
    DeviceState *rtc, *lan;
    AviionFBState *fb;          /* NULL on a server */
    AviionKbdState *kbd;
    uint8_t lanid[8];

    MemoryRegion rom, rom_low, empty, util;
    AviionLane duart_lane[2], rtc_lane;

    qemu_irq cpu_irq;
    uint32_t ist, ien;
    uint32_t exist, exien;
    uint32_t ien_other[3], exien_other[3];  /* of the CPUs that are missing */

    uint32_t virl, viv;
    uint8_t gcs[16];
    uint32_t ucs, basad;
    uint32_t ccs, error, extad, extam, rvad;
    uint8_t vad[VAD_ENTRIES];

    AviionPit pit[NR_PITS];
    uint32_t rtc_cmd, rtc_test;
    int64_t rtc_start;
    QEMUTimer *rtc_timer;

    AviionDma dma[NR_DMA];
    uint32_t mdc, dle, eeprom_reg, config;
    eeprom_t *resume, *personality;
    uint8_t duscc[64];
};

/* -------- interrupts -------- */

static void aviion_irq_update(AviionState *s)
{
    bool level = (s->ist & s->ien) || (s->exist & s->exien);

    trace_aviion_irq(s->ist, s->ien, s->exist, s->exien, level);
    qemu_set_irq(s->cpu_irq, level);
}

static void aviion_set_ist(void *opaque, int n, int level)
{
    AviionState *s = opaque;

    s->ist = deposit32(s->ist, n, 1, !!level);
    aviion_irq_update(s);
}

static void aviion_set_exist(void *opaque, int n, int level)
{
    AviionState *s = opaque;

    s->exist = deposit32(s->exist, n, 1, !!level);
    aviion_irq_update(s);
}

/* Software interrupts 7 to 4, and 3 to 0, are apart in IST */
static uint32_t aviion_swi_bits(uint32_t val)
{
    return (val & 0x0f) | (val & 0xf0) << 20;
}

/* -------- interval timers, and the real-time clock -------- */

static int64_t aviion_clocks(void)
{
    return muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), TIMER_CLOCK,
                    NANOSECONDS_PER_SECOND);
}

static int64_t aviion_clocks_to_ns(int64_t clocks)
{
    return muldiv64(clocks, NANOSECONDS_PER_SECOND, TIMER_CLOCK) + 1;
}

/* In test mode each read adds one to each of the nibbles */
static uint32_t aviion_test_count(uint32_t val)
{
    return ((val & 0x77777777) + 0x11111111) ^ (val & 0x88888888);
}

static bool aviion_pit_runs(AviionPit *p)
{
    return (p->cmd & (CNT_ENABLE | CNT_TEST)) == CNT_ENABLE;
}

static uint32_t aviion_pit_count(AviionPit *p)
{
    if (!aviion_pit_runs(p)) {
        return p->count;
    }
    return (p->count + ((aviion_clocks() - p->start) >> PIT_SHIFT)) & 0xffffff;
}

static void aviion_pit_start(AviionPit *p)
{
    p->start = aviion_clocks();
    timer_mod(p->timer, aviion_clocks_to_ns(p->start +
                            ((int64_t)(0x1000000 - p->count) << PIT_SHIFT)));
}

/*
 * The counter goes on from 0: nothing loads the period again. DG/UX needs
 * that for the time that the processes have used. It looks how much is left
 * of their slice, and just after the interrupt that is less than nothing.
 */
static void aviion_pit_expired(void *opaque)
{
    AviionPit *p = opaque;
    AviionState *s = p->board;

    p->start += (int64_t)(0x1000000 - p->count) << PIT_SHIFT;
    p->count = 0;
    timer_mod(p->timer, aviion_clocks_to_ns(p->start +
                                            (0x1000000LL << PIT_SHIFT)));
    aviion_set_exist(s, EXIST_PIT(p - s->pit), 1);
}

static void aviion_pit_command(AviionPit *p, uint32_t val)
{
    AviionState *s = p->board;
    uint32_t count = val & CNT_RESET ? 0 : aviion_pit_count(p);
    bool ran = aviion_pit_runs(p);

    trace_aviion_pit(p - s->pit, val, count);
    if (val & CNT_INTACK) {
        aviion_set_exist(s, EXIST_PIT(p - s->pit), 0);
    }
    p->cmd = val & (CNT_ENABLE | CNT_TEST);
    if (ran && aviion_pit_runs(p) && !(val & CNT_RESET)) {
        return;
    }
    p->count = count;
    if (aviion_pit_runs(p)) {
        aviion_pit_start(p);
    } else {
        timer_del(p->timer);
    }
}

static uint32_t aviion_pit_read(AviionPit *p)
{
    uint32_t val = aviion_pit_count(p);

    if (p->cmd & CNT_TEST) {
        p->count = aviion_test_count(val) & 0xffffff;
    }
    return val << PIT_SHIFT;
}

static void aviion_pit_write(AviionPit *p, uint32_t val)
{
    p->count = val >> PIT_SHIFT;
    if (aviion_pit_runs(p)) {
        aviion_pit_start(p);
    }
}

/* The counter was val now: interrupt when it rolls over */
static void aviion_rtc_set(AviionState *s, uint32_t val)
{
    s->rtc_start = aviion_clocks() - val;
    timer_mod(s->rtc_timer, aviion_clocks_to_ns(s->rtc_start + (1LL << 32)));
}

static void aviion_rtc_expired(void *opaque)
{
    AviionState *s = opaque;

    s->rtc_start += 1LL << 32;
    timer_mod(s->rtc_timer, aviion_clocks_to_ns(s->rtc_start + (1LL << 32)));
    if (!(s->rtc_cmd & CNT_TEST)) {
        aviion_set_exist(s, EXIST_RTC, 1);
    }
}

static uint32_t aviion_rtc_read(AviionState *s)
{
    uint32_t val = s->rtc_test;

    if (s->rtc_cmd & CNT_TEST) {
        s->rtc_test = aviion_test_count(val);
        return val;
    }
    return aviion_clocks() - s->rtc_start;
}

static void aviion_rtc_command(AviionState *s, uint32_t val)
{
    if (val & CNT_RESET) {
        aviion_rtc_set(s, 0);
        s->rtc_test = 0;
    }
    if (val & CNT_INTACK) {
        aviion_set_exist(s, EXIST_RTC, 0);
    }
    s->rtc_cmd = val & CNT_TEST;
}

/* -------- memory control -------- */

static uint32_t aviion_mds(AviionState *s)
{
    /* The number of 16 MiB modules: they come in pairs */
    uint32_t modules = MACHINE(s)->ram_size / (16 * MiB);

    /*
     * Bit 2 is 0: the jumper APEX_TEST2 is in, and the PROM skips its long
     * tests after power-up. One is that of the error correction of the
     * memory, which isn't modelled.
     */
    return ((8 - modules) & 7) << 13 | MDS_NO_TEST | (s->mdc & MDS_MASK);
}

static void aviion_map_rom_low(AviionState *s)
{
    memory_region_set_enabled(&s->rom_low, !(s->ccs & CCS_MADV));
}

/* -------- the registers of the board -------- */

static bool aviion_dma_reg(AviionState *s, hwaddr addr, uint32_t **reg)
{
    AviionDma *d = &s->dma[(addr >> 8) & 7];

    switch (addr & 0xff) {
    case 0x04:
        *reg = &d->sg;
        return true;
    case 0x08:
        *reg = &d->ad;
        return true;
    case 0x10:
        *reg = &d->cnt;
        return true;
    case 0x20:
        *reg = &d->cmd;
        return true;
    case 0x40:
        *reg = &d->stat;
        return true;
    }
    return false;
}

/* The register of CPU 1, 2 or 3 among those for each CPU: 0, 1 or 2 */
static int aviion_cpu_index(hwaddr addr)
{
    return ctz32(extract32(addr, 3, 3));
}

static int aviion_pit_index(hwaddr addr)
{
    return ctz32(extract32(addr, 2, 4));
}

/* A word; false if there is nothing at the address */
static bool aviion_reg_read(AviionState *s, hwaddr addr, uint32_t *val)
{
    uint32_t *reg;

    switch (addr) {
    case 0x2800 ... 0x2820:
        if (s->kbd) {
            *val = aviion_kbd_read(s->kbd, addr - 0x2800);
        } else {
            /* The UART is there, the fuse is good, and nobody answers */
            *val = addr == 0x2804 ? 0x45 : 0;
        }
        return true;
    case 0x3100:
        *val = 0xffffffff;
        return true;
    case 0x4004:
    case 0x403c:
        *val = s->ien;
        return true;
    case 0x4008:
    case 0x4010:
    case 0x4020:
        *val = s->ien_other[aviion_cpu_index(addr)];
        return true;
    case 0x4040:
        *val = s->ist;
        return true;
    case 0x4088:
        *val = 0;
        return true;
    case 0x5000:
        *val = s->virl;
        return true;
    case 0x5004 ... 0x501c:
        *val = 0x100;           /* nobody answers: no vector */
        return true;
    case 0x5020:
        *val = s->viv;
        return true;
    case 0x6000 ... 0x600c:
        *val = ldl_be_p(&s->gcs[addr & 0xc]);
        return true;
    case 0x7000:
        *val = s->ucs;
        return true;
    case 0x7004:
        *val = s->basad;
        return true;
    case 0x8000:
        *val = s->ccs;
        return true;
    case 0x8004:
        *val = s->error;
        s->error = 0;
        return true;
    case 0x8010:
        *val = s->extad;
        return true;
    case 0x8014:
        *val = s->extam;
        return true;
    case 0x8018:
        *val = WHOAMI_1CPU_2CMMU;
        return true;
    case 0x802c:
        *val = s->vad[VAD_INDEX(s->rvad)];
        return true;
    case 0x9000 ... 0x94fc:
        /*
         * For all controllers of the board, and then for each of the three:
         * the 8-bit board has only the first. The PROM finds out that there
         * are no graphics without a bus error.
         */
        *val = s->fb && addr < 0x9200 ? aviion_fb_read(s->fb, addr & 0xfc) : 0;
        return true;
    case 0xd000 ... 0xd0fc:
        *val = s->duscc[(addr >> 2) & 63];
        return true;
    case 0xd800 ... 0xdcfc:
        if (!aviion_dma_reg(s, addr, &reg)) {
            return false;
        }
        *val = *reg;
        return true;
    case 0xdf00 ... 0xdf04:
        *val = 0;
        return true;
    case 0xe004:
    case 0xe03c:
        *val = s->exien;
        return true;
    case 0xe008:
    case 0xe010:
    case 0xe020:
        *val = s->exien_other[aviion_cpu_index(addr)];
        return true;
    case 0xe040:
        *val = s->exist;
        return true;
    case 0xf004:
    case 0xf008:
    case 0xf010:
    case 0xf020:
        *val = aviion_pit_read(&s->pit[aviion_pit_index(addr)]);
        return true;
    case 0xf044:
    case 0xf048:
    case 0xf050:
    case 0xf060:
        *val = s->pit[aviion_pit_index(addr)].cmd;
        return true;
    case 0xf084:
        *val = aviion_rtc_read(s);
        return true;
    case 0xf088:
        *val = s->rtc_cmd;
        return true;
    case 0xff00:
        *val = aviion_mds(s);
        return true;
    case 0xff04:
        *val = 0x8080;
        return true;
    case 0xff08:
        *val = 0;
        return true;
    case 0xff0c:
        *val = 0xf800;
        return true;
    case 0xff10:
        *val = (s->eeprom_reg & ~(RESUME_DATA | PERS_DATA)) |
               (eeprom93xx_read(s->resume) ? RESUME_DATA : 0) |
               (eeprom93xx_read(s->personality) ? PERS_DATA : 0);
        return true;
    case 0xfffc:
        *val = s->config;
        return true;
    case 0x30040:
        *val = FUSES_GOOD * 0x01010101;
        return true;
    case 0x30110 ... 0x3012c:
        *val = s->lanid[(addr - 0x30110) >> 2] * 0x01010101;
        return true;
    }
    return false;
}

static bool aviion_reg_write(AviionState *s, hwaddr addr, uint32_t val)
{
    uint32_t *reg;

    switch (addr) {
    case 0x2800 ... 0x2820:
        if (s->kbd) {
            aviion_kbd_write(s->kbd, addr - 0x2800, val);
        }
        return true;
    case 0x9000 ... 0x94fc:
        if (s->fb && addr < 0x9200) {
            aviion_fb_write(s->fb, addr & 0xfc, val);
        }
        return true;
    case 0x3100:
        for (int i = 0; i < 2; i++) {
            if (!(val & (1 << i))) {
                device_cold_reset(DEVICE(&s->duart[i]));
            }
        }
        return true;
    case 0x3104:                        /* speaker */
    case 0x3108:                        /* watchdog */
        return true;
    case 0x403c:
        for (int i = 0; i < ARRAY_SIZE(s->ien_other); i++) {
            s->ien_other[i] = val;
        }
        /* fall through */
    case 0x4004:
        s->ien = val;
        break;
    case 0x4008:
    case 0x4010:
    case 0x4020:
        s->ien_other[aviion_cpu_index(addr)] = val;
        return true;
    case 0x4080:
        s->ist |= aviion_swi_bits(val);
        break;
    case 0x4084:
        s->ist &= ~aviion_swi_bits(val);
        break;
    case 0x408c:
        return true;
    case 0x5000:
        s->virl = val & 7;
        return true;
    case 0x5020:
        s->viv = val & 0xff;
        return true;
    case 0x6000 ... 0x600c:
        stl_be_p(&s->gcs[addr & 0xc], val);
        return true;
    case 0x7000:
        s->ucs = (val & UCS_MASK) | (s->ucs & UCS_PUP);
        return true;
    case 0x7004:
        s->basad = val;
        return true;
    case 0x700c:
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        return true;
    case 0x8000:
        s->ccs = val & (CCS_MADV | CCS_VADV);
        aviion_map_rom_low(s);
        return true;
    case 0x8010:
        s->extad = val & 0xff;
        return true;
    case 0x8014:
        s->extam = val & 0xff;
        return true;
    case 0x8028:
        s->vad[VAD_INDEX(val)] = val & 3;
        s->rvad = val;
        return true;
    case 0x802c:
        s->rvad = val;
        return true;
    case 0xd000 ... 0xd0fc:
        s->duscc[(addr >> 2) & 63] = val;
        return true;
    case 0xd800 ... 0xdcfc:
        if (!aviion_dma_reg(s, addr, &reg)) {
            return false;
        }
        *reg = val;
        return true;
    case 0xdf00 ... 0xdf04:
        return true;
    case 0xe03c:
        for (int i = 0; i < ARRAY_SIZE(s->exien_other); i++) {
            s->exien_other[i] = val;
        }
        /* fall through */
    case 0xe004:
        s->exien = val;
        break;
    case 0xe008:
    case 0xe010:
    case 0xe020:
        s->exien_other[aviion_cpu_index(addr)] = val;
        return true;
    case 0xf004:
    case 0xf008:
    case 0xf010:
    case 0xf020:
        aviion_pit_write(&s->pit[aviion_pit_index(addr)], val);
        return true;
    case 0xf044:
    case 0xf048:
    case 0xf050:
    case 0xf060:
        aviion_pit_command(&s->pit[aviion_pit_index(addr)], val);
        return true;
    case 0xf07c:
        for (int i = 0; i < NR_PITS; i++) {
            aviion_pit_command(&s->pit[i], val);
        }
        return true;
    case 0xf084:
        aviion_rtc_set(s, val);
        s->rtc_test = val;
        return true;
    case 0xf088:
        aviion_rtc_command(s, val);
        return true;
    case 0xff00:
        s->mdc = val & MDC_MASK;
        return true;
    case 0xff04:
        s->dle = val;
        return true;
    case 0xff10:
        s->eeprom_reg = val;
        eeprom93xx_write(s->resume, !!(val & RESUME_CS), !!(val & RESUME_CLK),
                         !!(val & RESUME_DATA));
        eeprom93xx_write(s->personality, !!(val & PERS_CS),
                         !!(val & PERS_CLK), !!(val & PERS_DATA));
        return true;
    case 0xfffc:
        s->config = val & 0x1fffffff;
        return true;
    default:
        return false;
    }
    aviion_irq_update(s);
    return true;
}

/* Nothing answers, and the board ends the access with an error */
static MemTxResult aviion_bus_error(AviionState *s, hwaddr addr, bool write,
                                    uint16_t why)
{
    trace_aviion_bus_error(write ? "write" : "read", addr);
    s->error |= why;
    return MEMTX_ERROR;
}

/*
 * Where the bytes of an access are in the word. The chip with SRST is on both
 * halves of the bus: DG/UX uses it with 16 bits at the address of the word.
 */
static unsigned aviion_lanes(hwaddr addr, unsigned size)
{
    return addr >> 8 == 0x31 ? 0 : (4 - size - (addr & 3)) * 8;
}

static MemTxResult aviion_util_read(void *opaque, hwaddr addr, uint64_t *data,
                                    unsigned size, MemTxAttrs attrs)
{
    AviionState *s = opaque;
    unsigned shift = aviion_lanes(addr, size);
    uint32_t val = 0;

    if (!aviion_reg_read(s, addr & ~3, &val)) {
        *data = 0;
        return aviion_bus_error(s, UTIL_BASE + addr, false,
                                addr >= 0x30000 ? ERROR_IOTO : ERROR_NELA);
    }
    trace_aviion_read(UTIL_BASE + addr, val, size);
    *data = val >> shift;
    return MEMTX_OK;
}

static MemTxResult aviion_util_write(void *opaque, hwaddr addr, uint64_t val,
                                     unsigned size, MemTxAttrs attrs)
{
    AviionState *s = opaque;
    unsigned shift = aviion_lanes(addr, size);

    trace_aviion_write(UTIL_BASE + addr, val, size);
    /* The global control registers are bytes, unlike the others */
    if (addr >= 0x6000 && addr < 0x6010) {
        for (int i = 0; i < size; i++) {
            s->gcs[(addr + i) & 15] = val >> ((size - 1 - i) * 8);
        }
        return MEMTX_OK;
    }
    if (!aviion_reg_write(s, addr & ~3, val << shift)) {
        return aviion_bus_error(s, UTIL_BASE + addr, true,
                                addr >= 0x30000 ? ERROR_IOTO : ERROR_NELA);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps aviion_util_ops = {
    .read_with_attrs = aviion_util_read,
    .write_with_attrs = aviion_util_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static bool aviion_is_vme(hwaddr addr)
{
    return addr >= 0x40000000 && addr < 0xff000000;
}

static MemTxResult aviion_empty_read(void *opaque, hwaddr addr, uint64_t *data,
                                     unsigned size, MemTxAttrs attrs)
{
    *data = 0;
    return aviion_bus_error(opaque, addr, false,
                            aviion_is_vme(addr) ? ERROR_VBE : ERROR_NELA);
}

static MemTxResult aviion_empty_write(void *opaque, hwaddr addr, uint64_t val,
                                      unsigned size, MemTxAttrs attrs)
{
    return aviion_bus_error(opaque, addr, true,
                            aviion_is_vme(addr) ? ERROR_VBE : ERROR_NELA);
}

static const MemoryRegionOps aviion_empty_ops = {
    .read_with_attrs = aviion_empty_read,
    .write_with_attrs = aviion_empty_write,
    .endianness = DEVICE_BIG_ENDIAN,
};

/* -------- chips with 8 data lines -------- */

static uint64_t aviion_lane_read(void *opaque, hwaddr addr, unsigned size)
{
    AviionLane *lane = opaque;
    uint64_t val = 0;

    /* Only an access that has the low byte of the word gets to the chip */
    if ((addr & 3) + size == 4) {
        memory_region_dispatch_read(lane->chip, addr >> 2, &val, MO_8,
                                    MEMTXATTRS_UNSPECIFIED);
    }
    return val & 0xff;
}

static void aviion_lane_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    AviionLane *lane = opaque;

    if ((addr & 3) + size == 4) {
        memory_region_dispatch_write(lane->chip, addr >> 2, val & 0xff, MO_8,
                                     MEMTXATTRS_UNSPECIFIED);
    }
}

static const MemoryRegionOps aviion_lane_ops = {
    .read = aviion_lane_read,
    .write = aviion_lane_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void aviion_lane_init(AviionState *s, AviionLane *lane,
                             DeviceState *dev, const char *name, hwaddr addr,
                             unsigned regs)
{
    lane->chip = sysbus_mmio_get_region(SYS_BUS_DEVICE(dev), 0);
    memory_region_init_io(&lane->io, OBJECT(s), &aviion_lane_ops, lane, name,
                          regs * 4);
    memory_region_add_subregion_overlap(get_system_memory(), addr, &lane->io,
                                        1);
}

/* -------- PROM -------- */

/* Each of the four chips has one byte of the words, the first one the MSB */
static const char * const rom_chips[] = {
    "11513_X02_92-05_P28F010@DIP32.BIN", "11514_X02_92-06_P28F010@DIP32.BIN",
    "11515_X02_92-05_P28F010@DIP32.BIN", "11516_X02_92-05_P28F010@DIP32.BIN",
};

static void aviion_load_rom(AviionState *s)
{
    uint8_t *rom = memory_region_get_ram_ptr(&s->rom);
    const char *firmware = MACHINE(s)->firmware;

    memset(rom, 0xff, ROM_SIZE);

    if (firmware) {
        g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS, firmware);

        if (!path || load_image_size(path, rom, ROM_SIZE) != ROM_SIZE) {
            error_report("could not load the PROM '%s': it has 512 KiB",
                         firmware);
            exit(1);
        }
        return;
    }

    for (int chip = 0; chip < ARRAY_SIZE(rom_chips); chip++) {
        g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS,
                                               rom_chips[chip]);
        g_autofree uint8_t *buf = g_malloc(ROM_SIZE / 4);

        if (!path || load_image_size(path, buf, ROM_SIZE / 4) !=
                     ROM_SIZE / 4) {
            if (qtest_enabled()) {
                return;
            }
            error_report("could not load the PROM: it needs the files %s, "
                         "%s, %s and %s (see -L), or one file with -bios",
                         rom_chips[0], rom_chips[1], rom_chips[2],
                         rom_chips[3]);
            exit(1);
        }
        for (int i = 0; i < ROM_SIZE / 4; i++) {
            rom[i * 4 + chip] = buf[i];
        }
    }
}

/* -------- machine -------- */

static void aviion_machine_reset(MachineState *machine, ResetType type)
{
    AviionState *s = AVIION_MACHINE(machine);

    s->ccs = 0;
    aviion_map_rom_low(s);
    qemu_devices_reset(type);

    s->ist = s->ien = 0;
    s->exist = s->exien = 0;
    memset(s->ien_other, 0, sizeof(s->ien_other));
    memset(s->exien_other, 0, sizeof(s->exien_other));
    s->virl = s->viv = 0;
    memset(s->gcs, 0, sizeof(s->gcs));
    /* Only the loss of power clears it */
    s->ucs = UCS_RESET | (s->ucs & UCS_PUP);
    s->error = 0;
    for (int i = 0; i < NR_PITS; i++) {
        timer_del(s->pit[i].timer);
        s->pit[i].count = 0;
        s->pit[i].cmd = 0;
    }
    s->rtc_cmd = s->rtc_test = 0;
    aviion_rtc_set(s, 0);
    memset(s->dma, 0, sizeof(s->dma));
    memset(s->duscc, 0, sizeof(s->duscc));
    s->mdc = s->dle = s->eeprom_reg = s->config = 0;
    aviion_irq_update(s);

    cpu_reset(CPU(&s->cpu));
}

static void aviion_init_cpu(AviionState *s)
{
    static const struct {
        const char *name;
        uint8_t id;
    } cmmu[] = { { "cmmu-code", 0x79 }, { "cmmu-data", 0x78 } };
    MC88200State *state[] = { &s->cmmu_code, &s->cmmu_data };

    object_initialize_child(OBJECT(s), "cpu", &s->cpu,
                            MACHINE(s)->cpu_type);
    s->cpu.cmmu_code = &s->cmmu_code;
    s->cpu.cmmu_data = &s->cmmu_data;

    for (int i = 0; i < ARRAY_SIZE(cmmu); i++) {
        object_initialize_child(OBJECT(s), cmmu[i].name, state[i],
                                TYPE_MC88200);
        qdev_prop_set_uint8(DEVICE(state[i]), "id", cmmu[i].id);
    }
    mc88200_set_cpu(&s->cmmu_code, CPU(&s->cpu), 1 << MMU_CODE_USER_IDX,
                    1 << MMU_CODE_SUPER_IDX);
    mc88200_set_cpu(&s->cmmu_data, CPU(&s->cpu), 1 << MMU_DATA_USER_IDX,
                    1 << MMU_DATA_SUPER_IDX);

    qdev_realize(DEVICE(&s->cpu), NULL, &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&s->cmmu_code), &error_fatal);
    sysbus_realize(SYS_BUS_DEVICE(&s->cmmu_data), &error_fatal);
    s->cpu_irq = qdev_get_gpio_in(DEVICE(&s->cpu), 0);
}

static void aviion_init_duarts(AviionState *s, qemu_irq *ist, qemu_irq *exist)
{
    static const hwaddr base[] = { 0xfff82000, 0xfff82040 };
    static const char * const name[] = { "duart1", "duart2" };
    Chardev *mouse = serial_hd(3);

    if (AVIION_MACHINE_GET_CLASS(s)->graphics) {
        mouse = qemu_chardev_new("aviion-mouse", TYPE_CHARDEV_SUNMOUSE, NULL,
                                 NULL, &error_abort);
    }
    for (int i = 0; i < 2; i++) {
        DeviceState *dev;

        object_initialize_child(OBJECT(s), name[i], &s->duart[i],
                                TYPE_SCN2681);
        dev = DEVICE(&s->duart[i]);
        /* The console and port A; the mouse and port B */
        qdev_prop_set_chr(dev, "chrA", i ? mouse : serial_hd(0));
        qdev_prop_set_chr(dev, "chrB", serial_hd(i ? 2 : 1));
        sysbus_realize(SYS_BUS_DEVICE(dev), &error_fatal);
        sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                           i ? exist[EXIST_DUART2] : ist[IST_DUART1]);
        /* CTS and carrier detect, of both channels: a terminal is there */
        for (int pin = 0; pin < 4; pin++) {
            qemu_irq_lower(qdev_get_gpio_in_named(dev, "ip", pin));
        }
        aviion_lane_init(s, &s->duart_lane[i], dev, name[i], base[i], 16);
    }
}

/*
 * Two 93C56: the "resume" says what the board is, the "personality" holds
 * the identity of the computer.
 */
static void aviion_init_eeproms(AviionState *s)
{
    uint16_t *data;

    s->resume = eeprom93xx_new(NULL, EEPROM_WORDS);
    data = eeprom93xx_data(s->resume);
    memset(data, 0xff, EEPROM_WORDS * 2);
    data[0x38] = 5;                     /* the format: 005-0378 64xx */
    data[0x39] = 0x0378;
    data[0x3a] = 0x6400;

    s->personality = eeprom93xx_new(NULL, EEPROM_WORDS);
    data = eeprom93xx_data(s->personality);
    memset(data, 0xff, EEPROM_WORDS * 2);
}

static void aviion_init_scsi(AviionState *s, qemu_irq irq)
{
    SysBusDevice *sbd;

    object_initialize_child(OBJECT(s), "scsi", &s->scsi, TYPE_NCR700);
    sbd = SYS_BUS_DEVICE(&s->scsi);
    sysbus_realize(sbd, &error_fatal);
    sysbus_mmio_map(sbd, 0, 0xfffb0000);
    sysbus_connect_irq(sbd, 0, irq);
    scsi_bus_legacy_handle_cmdline(&s->scsi.core.bus);
}

static void aviion_init_lan(AviionState *s, qemu_irq irq)
{
    SysBusDevice *sbd;
    const uint8_t *mac;

    s->lan = qdev_new(TYPE_ILACC);
    qemu_configure_nic_device(s->lan, true, "ilacc");
    sbd = SYS_BUS_DEVICE(s->lan);
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_mmio_map(sbd, 0, 0xfffb0100);
    sysbus_connect_irq(sbd, 0, irq);

    /* The PROM with the address, and a sum for its even and its odd bytes */
    mac = ilacc_mac(ILACC(s->lan));
    memcpy(s->lanid, mac, 6);
    s->lanid[6] = mac[0] + mac[2] + mac[4];
    s->lanid[7] = mac[1] + mac[3] + mac[5];
}

static void aviion_init_graphics(AviionState *s, qemu_irq video, qemu_irq kbd)
{
    DeviceState *dev = qdev_new(TYPE_AVIION_FB);

    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, 0x80000000);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, video);
    s->fb = AVIION_FB(dev);

    dev = qdev_new(TYPE_AVIION_KBD);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, kbd);
    s->kbd = AVIION_KBD(dev);
}

static const VMStateDescription vmstate_aviion_pit = {
    .name = "aviion-pit",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, AviionPit),
        VMSTATE_UINT32(count, AviionPit),
        VMSTATE_INT64(start, AviionPit),
        VMSTATE_UINT8(cmd, AviionPit),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_aviion_dma = {
    .name = "aviion-dma",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(sg, AviionDma),
        VMSTATE_UINT32(ad, AviionDma),
        VMSTATE_UINT32(cnt, AviionDma),
        VMSTATE_UINT32(cmd, AviionDma),
        VMSTATE_UINT32(stat, AviionDma),
        VMSTATE_END_OF_LIST()
    }
};

static int aviion_post_load(void *opaque, int version_id)
{
    AviionState *s = opaque;

    aviion_map_rom_low(s);
    aviion_irq_update(s);
    return 0;
}

static const VMStateDescription vmstate_aviion = {
    .name = "aviion",
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = aviion_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ist, AviionState),
        VMSTATE_UINT32(ien, AviionState),
        VMSTATE_UINT32(exist, AviionState),
        VMSTATE_UINT32(exien, AviionState),
        VMSTATE_UINT32(virl, AviionState),
        VMSTATE_UINT32(viv, AviionState),
        VMSTATE_UINT8_ARRAY(gcs, AviionState, 16),
        VMSTATE_UINT32(ucs, AviionState),
        VMSTATE_UINT32(basad, AviionState),
        VMSTATE_UINT32(ccs, AviionState),
        VMSTATE_UINT32(error, AviionState),
        VMSTATE_UINT32(extad, AviionState),
        VMSTATE_UINT32(extam, AviionState),
        VMSTATE_UINT32(rvad, AviionState),
        VMSTATE_UINT8_ARRAY(vad, AviionState, VAD_ENTRIES),
        VMSTATE_STRUCT_ARRAY(pit, AviionState, NR_PITS, 1, vmstate_aviion_pit,
                             AviionPit),
        VMSTATE_UINT32(rtc_cmd, AviionState),
        VMSTATE_UINT32(rtc_test, AviionState),
        VMSTATE_INT64(rtc_start, AviionState),
        VMSTATE_TIMER_PTR(rtc_timer, AviionState),
        VMSTATE_STRUCT_ARRAY(dma, AviionState, NR_DMA, 1, vmstate_aviion_dma,
                             AviionDma),
        VMSTATE_UINT32(mdc, AviionState),
        VMSTATE_UINT32(dle, AviionState),
        VMSTATE_UINT32(eeprom_reg, AviionState),
        VMSTATE_UINT32(config, AviionState),
        VMSTATE_UINT8_ARRAY(duscc, AviionState, 64),
        VMSTATE_UINT32_ARRAY_V(ien_other, AviionState, 3, 2),
        VMSTATE_UINT32_ARRAY_V(exien_other, AviionState, 3, 2),
        VMSTATE_END_OF_LIST()
    }
};

static void aviion_init(MachineState *machine)
{
    AviionState *s = AVIION_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    qemu_irq *ist = qemu_allocate_irqs(aviion_set_ist, s, 32);
    qemu_irq *exist = qemu_allocate_irqs(aviion_set_exist, s, 32);
    DriveInfo *dinfo;

    if (!machine->ram_size || machine->ram_size > 128 * MiB ||
        !QEMU_IS_ALIGNED(machine->ram_size, 32 * MiB)) {
        error_report("the board has 32, 64, 96 or 128 MiB of RAM");
        exit(1);
    }

    s->rtc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, aviion_rtc_expired, s);
    for (int i = 0; i < NR_PITS; i++) {
        s->pit[i].board = s;
        s->pit[i].timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, aviion_pit_expired,
                                       &s->pit[i]);
    }

    aviion_init_cpu(s);

    /* Memories, and the addresses with nothing */
    memory_region_init_io(&s->empty, OBJECT(s), &aviion_empty_ops, s,
                          "aviion.empty", 4 * GiB);
    memory_region_add_subregion_overlap(sysmem, 0, &s->empty, -2);
    memory_region_init_io(&s->util, OBJECT(s), &aviion_util_ops, s,
                          "aviion.registers", UTIL_SIZE);
    memory_region_add_subregion_overlap(sysmem, UTIL_BASE, &s->util, -1);
    memory_region_add_subregion(sysmem, 0, machine->ram);

    memory_region_init_rom(&s->rom, NULL, "aviion.prom", ROM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, ROM_BASE, &s->rom);
    memory_region_init_alias(&s->rom_low, OBJECT(s), "aviion.prom-low",
                             &s->rom, 0, ROM_SIZE);
    memory_region_add_subregion_overlap(sysmem, 0, &s->rom_low, 1);
    aviion_load_rom(s);

    /* Clock and NVRAM */
    s->rtc = qdev_new("sysbus-m48t02");
    qdev_prop_set_int32(s->rtc, "base-year", 1900);
    dinfo = drive_get(IF_MTD, 0, 0);
    if (dinfo) {
        qdev_prop_set_drive_err(s->rtc, "drive", blk_by_legacy_dinfo(dinfo),
                                &error_fatal);
    }
    sysbus_realize_and_unref(SYS_BUS_DEVICE(s->rtc), &error_fatal);
    aviion_lane_init(s, &s->rtc_lane, s->rtc, "aviion.rtc", 0xfff80000,
                     2 * KiB);

    aviion_init_duarts(s, ist, exist);
    aviion_init_eeproms(s);
    aviion_init_scsi(s, exist[EXIST_SCSI0]);
    aviion_init_lan(s, exist[EXIST_LAN0]);
    if (AVIION_MACHINE_GET_CLASS(s)->graphics) {
        aviion_init_graphics(s, exist[EXIST_VIDEO], ist[IST_KBD]);
    }

    vmstate_register(NULL, 0, &vmstate_aviion, s);
}

/* The jumper on the CD-ROM drives for 512 byte blocks is in */
static GlobalProperty aviion_disk_props[] = {
    { "scsi-hd", "quirk_mode_page_set_block_size", "on" },
    { "scsi-cd", "quirk_mode_page_set_block_size", "on" },
    { "scsi-cd", "logical_block_size", "512" },
    { "scsi-cd", "physical_block_size", "512" },
};

static void aviion_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->init = aviion_init;
    mc->reset = aviion_machine_reset;
    mc->default_cpu_type = M88K_CPU_TYPE_NAME("mc88100");
    mc->default_ram_id = "aviion.ram";
    mc->default_ram_size = 128 * MiB;
    mc->default_nic = TYPE_ILACC;
    mc->block_default_type = IF_SCSI;
    mc->no_parallel = 1;
    mc->no_cdrom = 1;
    mc->no_floppy = 1;
}

/* An abstract class has no compat_props */
static void aviion_model_init(ObjectClass *oc, const char *desc, bool graphics)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = desc;
    compat_props_add(mc->compat_props, aviion_disk_props,
                     G_N_ELEMENTS(aviion_disk_props));
    AVIION_MACHINE_CLASS(oc)->graphics = graphics;
}

static void aviion530_class_init(ObjectClass *oc, const void *data)
{
    aviion_model_init(oc, "Data General AViiON 530 workstation (MC88100)",
                      true);
}

static void aviion4600_class_init(ObjectClass *oc, const void *data)
{
    aviion_model_init(oc, "Data General AViiON 4600 server (MC88100)", false);
}

static const TypeInfo aviion_types[] = {
    {
        .name = TYPE_AVIION_MACHINE,
        .parent = TYPE_MACHINE,
        .abstract = true,
        .instance_size = sizeof(AviionState),
        .class_size = sizeof(AviionClass),
        .class_init = aviion_class_init,
    }, {
        .name = MACHINE_TYPE_NAME("aviion530"),
        .parent = TYPE_AVIION_MACHINE,
        .class_init = aviion530_class_init,
    }, {
        .name = MACHINE_TYPE_NAME("aviion4600"),
        .parent = TYPE_AVIION_MACHINE,
        .class_init = aviion4600_class_init,
    },
};

DEFINE_TYPES(aviion_types)
