/*
 * QTest for the NeXT 68k machines
 *
 * Copyright (c) 2026 Natalia Portillo <claunia@claunia.com>
 *
 * Each machine starts without its ROM. The test reads SCR1, raises the
 * software interrupts through SCR2, reads the clock chip and the NVRAM
 * one bit at a time as the ROM does, copies memory with the
 * memory-to-memory DMA channels, chained, and records sound into small
 * chained buffers. It also runs the hardclock against the event counter,
 * and gives the SCSI chip a command that it does not have. Packets come in
 * faster than a slow driver takes them. A small ROM of its
 * own times the two loops the ROM and the boot programs wait in. On the Turbo
 * machines it talks to the ADB mouse: with two bytes as at the start, and
 * with the Extended Mouse Protocol, where the wheel is clicks of the
 * buttons 4 and 5.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/units.h"
#include "libqtest.h"

#define NEXT_IO         0x02000000
#define DMA_CSR         (NEXT_IO + 0x0000)
#define DMA_REGS        (NEXT_IO + 0x4000)
#define ENET            (NEXT_IO + 0x6000)
#define INT_STATUS      (NEXT_IO + 0x7000)
#define INT_MASK        (NEXT_IO + 0x7800)
#define SCR1            (NEXT_IO + 0xc000)
#define SCR2            (NEXT_IO + 0xd000)
#define KMS             (NEXT_IO + 0xe000)
#define SCSI            (NEXT_IO + 0x14000)
#define HARDCLOCK       (NEXT_IO + 0x16000)
#define HARDCLOCK_CSR   (NEXT_IO + 0x16004)
#define EVENTC          (NEXT_IO + 0x1a000)

#define INT_TIMER       0x20000000
#define HARDCLOCK_START 0xc0        /* enable, and take the new period */
#define RAM             0x04000000

/* SCR2 byte 0: software interrupts; byte 2: the clock chip's lines */
#define SCR2_SOFTINT1   0x01
#define SCR2_SOFTINT2   0x02
#define SCR2_RTCE       0x01
#define SCR2_RTCLK      0x02
#define SCR2_RTDATA     0x04

/* DMA CSR bits as the CPU writes and reads them */
#define DMA_ENABLE      0x01000000
#define DMA_COMPLETE    0x08000000
#define DMA_SETENABLE   0x00010000
#define DMA_SETSUPDATE  0x00020000
#define DMA_DEV2M       0x00040000
#define DMA_CLRCOMPLETE 0x00080000
#define DMA_RESET       0x00100000
#define DMA_SOUNDIN     0x080
#define DMA_EN_RX       0x150
#define DMA_R2M         0x1c0
#define DMA_M2R         0x1d0

/* KMS: byte 0 is the sound status, byte 2 the link, byte 3 the command */
#define SNDIN_ENABLE    0x08
#define SNDIN_OVERRUN   0x02
#define KMS_ENABLE      0x02
#define KMSCMD_REC_ON   0x0b
#define KMSCMD_REC_OFF  0x03

/* The Turbo memory controller's ADB interface */
#define TMC_ADB         0x02208000
#define ADB_CTRL        (TMC_ADB + 0x20)
#define ADB_STATUS      (TMC_ADB + 0x28)
#define ADB_CMD         (TMC_ADB + 0x30)
#define ADB_COUNT       (TMC_ADB + 0x38)
#define ADB_DATA0       (TMC_ADB + 0x80)
#define ADB_DATA1       (TMC_ADB + 0x88)
#define ADB_XMIT        0x04
#define ADB_REQUEST     0x02
#define ADB_TIMEOUT     0x04
#define ADB_MOUSE_TALK0 0x3c
#define ADB_MOUSE_TALK1 0x3d
#define ADB_MOUSE_TALK3 0x3f
#define ADB_MOUSE_LISTEN3 0x3b
#define ADB_KBD_TALK0   0x2c

typedef struct NeXTModel {
    const char *machine;
    uint32_t scr1;
    bool new_rtc;
    bool turbo;
} NeXTModel;

static const NeXTModel models[] = {
    /* DMA revision 1, the model in bits 12-15, board revision, 25 MHz */
    { "next-computer",            0x00010102, false, false },
    { "next-station",             0x00011002, false, false },
    { "next-cube",                0x00012002, false, false },
    { "next-station-color",       0x00013002, false, false },
    /* Turbo: model 4; the stations say so in the top nibble */
    { "next-cube-turbo",          0x00004000, true,  true  },
    { "next-station-turbo",       0xf0004000, true,  true  },
    { "next-station-turbo-color", 0xf0004000, true,  true  },
};

static QTestState *next_start(const NeXTModel *m)
{
    return qtest_initf("-M %s", m->machine);
}

static void test_scr1(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);

    g_assert_cmphex(qtest_readl(qts, SCR1), ==, m->scr1);
    qtest_quit(qts);
}

static void test_softint(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);

    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & 3, ==, 0);

    /* the status shows the software interrupts, masked or not */
    qtest_writeb(qts, SCR2, SCR2_SOFTINT1);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & 3, ==, 1);
    qtest_writeb(qts, SCR2, SCR2_SOFTINT2);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & 3, ==, 2);
    qtest_writeb(qts, SCR2, 0);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & 3, ==, 0);

    /* the mask keeps what the CPU writes */
    qtest_writel(qts, INT_MASK, 0x00000001);
    g_assert_cmphex(qtest_readl(qts, INT_MASK) & 3, ==, 1);
    qtest_writel(qts, INT_MASK, 0x00000002);
    g_assert_cmphex(qtest_readl(qts, INT_MASK) & 3, ==, 2);
    /* byte writes reach the low byte of the long register */
    qtest_writeb(qts, INT_MASK + 3, 0x03);
    g_assert_cmphex(qtest_readl(qts, INT_MASK) & 3, ==, 3);
    qtest_quit(qts);
}

/* One clock of the serial line: the chip takes the bit as it goes low */
static bool rtc_clock(QTestState *qts, uint8_t base, bool bit)
{
    uint8_t d = bit ? SCR2_RTDATA : 0;

    qtest_writeb(qts, SCR2 + 2, base | SCR2_RTCE | SCR2_RTCLK | d);
    qtest_writeb(qts, SCR2 + 2, base | SCR2_RTCE | d);
    return qtest_readb(qts, SCR2 + 2) & SCR2_RTDATA;
}

/* Read n bytes from addr on: the address goes up after each byte */
static void rtc_read(QTestState *qts, uint8_t addr, uint8_t *buf, int n)
{
    uint8_t base = qtest_readb(qts, SCR2 + 2) &
                   ~(SCR2_RTCE | SCR2_RTCLK | SCR2_RTDATA);

    qtest_writeb(qts, SCR2 + 2, base | SCR2_RTCE);
    for (int i = 7; i >= 0; i--) {
        rtc_clock(qts, base, (addr >> i) & 1);
    }
    for (int b = 0; b < n; b++) {
        uint8_t v = 0;

        for (int i = 0; i < 8; i++) {
            v = (v << 1) | rtc_clock(qts, base, false);
        }
        buf[b] = v;
    }
    qtest_writeb(qts, SCR2 + 2, base);
}

static void test_rtc(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);
    uint8_t status, ram[32];
    unsigned sum = 0;

    /* status bit 7 tells the MCCS1850 from the MC68HC68T1 */
    rtc_read(qts, 0x30, &status, 1);
    g_assert_cmpint(!!(status & 0x80), ==, m->new_rtc);

    /*
     * The NVRAM: the ROM's checksum over the first 30 bytes, an end-around
     * carry sum of words, is in the last two
     */
    rtc_read(qts, 0x00, ram, sizeof(ram));
    for (int i = 0; i < 30; i += 2) {
        sum += (ram[i] << 8) | ram[i + 1];
        if (sum >= 0x10000) {
            sum -= 0x10000;
            sum += 1;
        }
    }
    g_assert_cmphex(0xffff - sum, ==, (ram[30] << 8) | ram[31]);
    /* power-on test on, which the ROM needs; boot from SCSI */
    g_assert_cmphex(ram[14], ==, 0x4b);
    g_assert_cmpint(ram[18], ==, 's');
    g_assert_cmpint(ram[19], ==, 'd');
    qtest_quit(qts);
}

static void dma_set(QTestState *qts, unsigned ch, uint32_t next,
                    uint32_t limit, uint32_t start, uint32_t stop)
{
    qtest_writel(qts, DMA_REGS + ch + 0x0, next);
    qtest_writel(qts, DMA_REGS + ch + 0x4, limit);
    qtest_writel(qts, DMA_REGS + ch + 0x8, start);
    qtest_writel(qts, DMA_REGS + ch + 0xc, stop);
}

static void test_dma_chain(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);
    uint32_t src = RAM + 0x10000, dst1 = RAM + 0x20000, dst2 = RAM + 0x30000;
    uint8_t in[64], out[32];

    for (int i = 0; i < sizeof(in); i++) {
        in[i] = i * 7 + 1;
    }
    qtest_memwrite(qts, src, in, sizeof(in));

    /* memory to the buffer: 64 bytes; the buffer to memory: 32, then 32 */
    qtest_writel(qts, DMA_CSR + DMA_R2M, DMA_RESET);
    qtest_writel(qts, DMA_CSR + DMA_M2R, DMA_RESET);
    dma_set(qts, DMA_R2M, dst1, dst1 + 32, dst2, dst2 + 32);
    dma_set(qts, DMA_M2R, src, src + 64, 0, 0);
    qtest_writel(qts, DMA_CSR + DMA_R2M, DMA_SETSUPDATE | DMA_SETENABLE);
    qtest_writel(qts, DMA_CSR + DMA_M2R, DMA_SETENABLE);
    qtest_clock_step(qts, 1000000);

    qtest_memread(qts, dst1, out, sizeof(out));
    g_assert(!memcmp(out, in, 32));
    qtest_memread(qts, dst2, out, sizeof(out));
    g_assert(!memcmp(out, in + 32, 32));

    /* both buffers done: complete, and no longer enabled */
    g_assert_cmphex(qtest_readl(qts, DMA_CSR + DMA_R2M) &
                    (DMA_COMPLETE | DMA_ENABLE), ==, DMA_COMPLETE);
    g_assert_cmphex(qtest_readl(qts, DMA_REGS + DMA_R2M), ==, dst2 + 32);
    qtest_quit(qts);
}

/*
 * Record into two chained buffers of 128 bytes, as NeXTSTEP does. Each one
 * takes 16 ms, and the driver has that long to chain the next.
 */
static void test_sound_in(const void *data)
{
    const NeXTModel *m = data;
    /* wav has no input: with one, the samples would come in host time */
    QTestState *qts = qtest_initf("-audiodev wav,id=snd,path=/dev/null "
                                  "-M %s,audiodev=snd", m->machine);
    const uint32_t buf = RAM + 0x10000;
    const uint32_t csr = DMA_CSR + DMA_SOUNDIN;
    uint8_t out[128 * 4];

    qtest_memset(qts, buf, 0x55, sizeof(out));
    qtest_writeb(qts, KMS + 2, KMS_ENABLE);
    qtest_writel(qts, csr, DMA_RESET);
    dma_set(qts, DMA_SOUNDIN, buf, buf + 128, buf + 128, buf + 256);
    qtest_writel(qts, csr, DMA_DEV2M | DMA_SETSUPDATE | DMA_SETENABLE);
    qtest_writeb(qts, KMS, SNDIN_ENABLE);
    qtest_writeb(qts, KMS + 3, KMSCMD_REC_ON);
    qtest_writel(qts, KMS + 4, 0);

    for (int i = 0; i < 2; i++) {
        /* one buffer is done and the other is not */
        qtest_clock_step(qts, i ? 16 * 1000 * 1000 : 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, csr) & (DMA_COMPLETE | DMA_ENABLE),
                        ==, DMA_COMPLETE | DMA_ENABLE);
        g_assert_cmphex(qtest_readl(qts, DMA_REGS + DMA_SOUNDIN),
                        ==, buf + 128 * (i + 1));
        g_assert_cmphex(qtest_readb(qts, KMS) & SNDIN_OVERRUN, ==, 0);
        /* chain another */
        qtest_writel(qts, DMA_REGS + DMA_SOUNDIN + 0x8, buf + 128 * (i + 2));
        qtest_writel(qts, DMA_REGS + DMA_SOUNDIN + 0xc, buf + 128 * (i + 3));
        qtest_writel(qts, csr, DMA_DEV2M | DMA_SETSUPDATE | DMA_CLRCOMPLETE);
    }

    /* the driver chains no more: the last buffer fills, and then overrun */
    qtest_clock_step(qts, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, csr) & (DMA_COMPLETE | DMA_ENABLE),
                    ==, DMA_COMPLETE);
    /*
     * A driver that read the CSR before the channel stopped goes on
     * chaining: that must not take away the interrupt that says so.
     */
    qtest_writel(qts, csr, DMA_DEV2M | DMA_SETSUPDATE | DMA_CLRCOMPLETE);
    g_assert_cmphex(qtest_readl(qts, csr) & (DMA_COMPLETE | DMA_ENABLE),
                    ==, DMA_COMPLETE);
    g_assert_cmphex(qtest_readb(qts, KMS) & SNDIN_OVERRUN, ==, SNDIN_OVERRUN);

    /* nobody plays into it: silence, in mu-law */
    qtest_memread(qts, buf, out, sizeof(out));
    for (int i = 0; i < sizeof(out); i++) {
        g_assert_cmphex(out[i], ==, 0xff);
    }
    qtest_writeb(qts, KMS + 3, KMSCMD_REC_OFF);
    qtest_writel(qts, KMS + 4, 0);
    qtest_quit(qts);
}

/*
 * A ROM that measures its two delay loops with the event counter. They must
 * not be faster than on the real machine: the boot gives up on a disk that
 * answers later than that.
 */
#define PROG_ROM_BASE   0x01000000
#define PROG_START      0x100
#define PROG_US1        (RAM + 0x1000)
#define PROG_D0_1       (RAM + 0x1004)
#define PROG_US2        (RAM + 0x1008)
#define PROG_D0_2       (RAM + 0x100c)
#define PROG_RESULT     (RAM + 0x1010)
#define PROG_GOOD       0x600d600d

static const uint16_t prog_delay[] = {
    0x207c, 0x0201, 0xa000,                 /* moveal #EVENTC,%a0 */
    0x2810,                                 /* movel %a0@,%d4 */
    0x203c, 0x0000, 0x2710,                 /* movel #10000,%d0 */
    0x5380,                                 /* 1: subql #1,%d0 */
    0x4a80,                                 /* tstl %d0 */
    0x6efa,                                 /* bgts 1b */
    0x2a10,                                 /* movel %a0@,%d5 */
    0x9a84,                                 /* subl %d4,%d5 */
    0x0285, 0x000f, 0xffff,                 /* andil #0xfffff,%d5 */
    0x23c5, 0x0400, 0x1000,                 /* movel %d5,PROG_US1 */
    0x23c0, 0x0400, 0x1004,                 /* movel %d0,PROG_D0_1 */
    0x2810,                                 /* movel %a0@,%d4 */
    0x203c, 0x0012, 0x9c40,                 /* movel #0x129c40,%d0 */
    0x51c8, 0xfffe,                         /* 1: dbf %d0,1b */
    0x2a10,                                 /* movel %a0@,%d5 */
    0x9a84,                                 /* subl %d4,%d5 */
    0x0285, 0x000f, 0xffff,                 /* andil #0xfffff,%d5 */
    0x23c5, 0x0400, 0x1008,                 /* movel %d5,PROG_US2 */
    0x23c0, 0x0400, 0x100c,                 /* movel %d0,PROG_D0_2 */
    0x23fc, 0x600d, 0x600d, 0x0400, 0x1010, /* movel #PROG_GOOD,PROG_RESULT */
    0x60fe,                                 /* bras . */
};

static void test_delay_loop(const void *data)
{
    const NeXTModel *m = data;
    bool is_030 = !strcmp(m->machine, "next-computer");
    size_t size = is_030 ? 64 * KiB : 128 * KiB;
    int mhz = m->turbo ? 33 : 25;
    g_autofree uint8_t *rom = g_malloc0(size);
    g_autofree char *path = NULL;
    g_autoptr(GError) err = NULL;
    QTestState *qts;
    uint32_t result = 0;
    int fd, i;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    stl_be_p(rom, RAM + 0x10000);
    stl_be_p(rom + 4, PROG_ROM_BASE + PROG_START);
    for (i = 0; i < ARRAY_SIZE(prog_delay); i++) {
        stw_be_p(rom + PROG_START + 2 * i, prog_delay[i]);
    }
    fd = g_file_open_tmp("next-XXXXXX", &path, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, rom, size), ==, size);
    close(fd);

    qts = qtest_initf("-M %s -accel tcg -bios %s", m->machine, path);
    for (i = 0; i < 1000 && !result; i++) {
        g_usleep(10 * 1000);
        result = qtest_readl(qts, PROG_RESULT);
    }
    g_assert_cmphex(result, ==, PROG_GOOD);
    /* 10 cycles a round on the 68030, 4 on the 68040 */
    g_assert_cmphex(qtest_readl(qts, PROG_D0_1), ==, 0);
    g_assert_cmpint(qtest_readl(qts, PROG_US1), >=,
                    (is_030 ? 10 : 4) * 9990 / mhz);
    /* 6 on the 68030, 4 on the 68040; only the low word counts */
    g_assert_cmphex(qtest_readl(qts, PROG_D0_2), ==, 0x12ffff);
    g_assert_cmpint(qtest_readl(qts, PROG_US2), >=,
                    (is_030 ? 6 : 4) * 39990 / mhz);
    qtest_quit(qts);
    unlink(path);
}

/* The hardclock counts microseconds, and so does the event counter */
static void test_hardclock(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);
    uint32_t start;

    qtest_writeb(qts, HARDCLOCK, 1000 >> 8);
    qtest_writeb(qts, HARDCLOCK + 1, 1000 & 0xff);
    start = qtest_readl(qts, EVENTC);
    qtest_writeb(qts, HARDCLOCK_CSR, HARDCLOCK_START);

    qtest_clock_step(qts, 990 * 1000);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & INT_TIMER, ==, 0);
    qtest_clock_step(qts, 10 * 1000);
    g_assert_cmpuint(qtest_readl(qts, EVENTC) - start, ==, 1000);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & INT_TIMER, ==, INT_TIMER);

    /* reading the CSR takes the interrupt, and the next period goes on */
    qtest_readb(qts, HARDCLOCK_CSR);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & INT_TIMER, ==, 0);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & INT_TIMER, ==, INT_TIMER);

    /* off: no more of them */
    qtest_writeb(qts, HARDCLOCK_CSR, 0);
    qtest_clock_step(qts, 5000 * 1000);
    g_assert_cmphex(qtest_readl(qts, INT_STATUS) & INT_TIMER, ==, 0);
    qtest_quit(qts);
}

/*
 * NeXTSTEP 1.0 loses its time when the event counter wraps between the start
 * of the clock and the first interrupt taken: a near wrap comes at the start.
 */
static void test_eventc_settle(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = qtest_initf("-M %s", m->machine);

    /* 8 ms before the wrap */
    qtest_writel(qts, EVENTC, 0);
    qtest_clock_step(qts, (0x100000 - 8000) * 1000LL);
    g_assert_cmpuint(qtest_readl(qts, EVENTC), ==, 0x100000 - 8000);
    /* not with a short period */
    qtest_writeb(qts, HARDCLOCK, 15000 >> 8);
    qtest_writeb(qts, HARDCLOCK + 1, 15000 & 0xff);
    qtest_writeb(qts, HARDCLOCK_CSR, HARDCLOCK_START);
    g_assert_cmpuint(qtest_readl(qts, EVENTC), ==, 0x100000 - 8000);
    qtest_writeb(qts, HARDCLOCK_CSR, 0);

    qtest_clock_step(qts, 0x100000 * 1000LL);
    qtest_writeb(qts, HARDCLOCK, 0xff);
    qtest_writeb(qts, HARDCLOCK + 1, 0xff);
    qtest_writeb(qts, HARDCLOCK_CSR, HARDCLOCK_START);
    g_assert_cmpuint(qtest_readl(qts, EVENTC), ==, 0);

    /* and not while somebody takes the interrupts */
    qtest_clock_step(qts, (0x100000 - 9000) * 1000LL);
    qtest_readb(qts, HARDCLOCK_CSR);
    qtest_clock_step(qts, 1000 * 1000);
    qtest_writeb(qts, HARDCLOCK_CSR, HARDCLOCK_START);
    g_assert_cmpuint(qtest_readl(qts, EVENTC), ==, 0x100000 - 8000);
    qtest_quit(qts);
}

static void test_scsi_illegal(const void *data)
{
    const NeXTModel *m = data;
    QTestState *qts = next_start(m);

    /* as the ROM's extended SCSI test does */
    qtest_readb(qts, SCSI + 5);
    qtest_writeb(qts, SCSI + 3, 0xff);
    g_assert_cmphex(qtest_readb(qts, SCSI + 5), ==, 0x40);
    /* and reading takes it */
    g_assert_cmphex(qtest_readb(qts, SCSI + 5), ==, 0);
    qtest_quit(qts);
}

/* Ask a device for a register: how many bytes came, the first four here */
static int adb_talk(QTestState *qts, uint8_t cmd, uint32_t *data)
{
    qtest_writel(qts, ADB_CMD, cmd);
    qtest_writel(qts, ADB_CTRL, ADB_XMIT);
    if (qtest_readl(qts, ADB_STATUS) & ADB_TIMEOUT) {
        return 0;
    }
    *data = qtest_readl(qts, ADB_DATA0);
    return qtest_readl(qts, ADB_COUNT) / 8;
}

static void adb_mouse_handler(QTestState *qts, uint8_t handler)
{
    qtest_writel(qts, ADB_CMD, ADB_MOUSE_LISTEN3);
    qtest_writel(qts, ADB_COUNT, 16);
    qtest_writel(qts, ADB_DATA0, 0x03000000 | handler << 16);
    qtest_writel(qts, ADB_CTRL, ADB_XMIT);
}

static void adb_wheel(QTestState *qts, const char *button)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'btn', 'data': { 'down': true, 'button': %s } },"
        "  { 'type': 'btn', 'data': { 'down': false, 'button': %s } }"
        "] } }", button, button);
}

static void adb_move(QTestState *qts, int dx)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'rel', 'data': { 'axis': 'x', 'value': %d } } ] } }",
        dx);
}

static void adb_key(QTestState *qts, const char *key, bool down)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'key', 'data': { 'down': %i,"
        "    'key': { 'type': 'qcode', 'data': %s } } } ] } }",
        down, key);
}

/* The power key goes to the clock chip, other keys to the software */
static void test_adb_power(const void *data)
{
    static const char *const power[] = { "power", "f10", "delete" };
    QTestState *qts = next_start(data);
    uint32_t d;
    int i;

    for (i = 0; i < ARRAY_SIZE(power); i++) {
        adb_key(qts, power[i], true);
        g_assert_cmpint(adb_talk(qts, ADB_KBD_TALK0, &d), ==, 0);
        adb_key(qts, power[i], false);
        g_assert_cmpint(adb_talk(qts, ADB_KBD_TALK0, &d), ==, 0);
    }
    adb_key(qts, "backspace", true);
    g_assert_cmpint(adb_talk(qts, ADB_KBD_TALK0, &d), ==, 2);
    g_assert_cmphex(d, ==, 0x33ff0000);
    qtest_quit(qts);
}

static void test_adb_wheel(const void *data)
{
    QTestState *qts = next_start(data);
    uint32_t d;
    int i;

    /* as the mouse starts: two bytes, no wheel, no register 1 */
    adb_wheel(qts, "wheel-down");
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 0);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK1, &d), ==, 0);
    adb_move(qts, -3);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 2);
    g_assert_cmphex(d, ==, 0x80fd0000);

    /* a handler it does not have changes nothing, the extended one does */
    adb_mouse_handler(qts, 3);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK3, &d), ==, 2);
    g_assert_cmphex(d & 0x00ff0000, ==, 0x00020000);
    adb_mouse_handler(qts, 4);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK3, &d), ==, 2);
    g_assert_cmphex(d & 0x00ff0000, ==, 0x00040000);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK1, &d), ==, 8);
    g_assert_cmphex(qtest_readl(qts, ADB_DATA1), ==, 0x00c80105);

    /* the wheel from before is gone; the motion has its sign in byte 3 */
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 0);
    adb_move(qts, -3);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 4);
    g_assert_cmphex(d, ==, 0x80fd8f8f);

    /* two steps down, one with motion, then one up */
    adb_wheel(qts, "wheel-down");
    adb_wheel(qts, "wheel-down");
    adb_move(qts, 5);
    g_assert_cmpint(adb_talk(qts, ADB_KBD_TALK0, &d), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADB_STATUS) & ADB_REQUEST, !=, 0);
    static const uint32_t down[] = {
        0x80858808, 0x80808888, 0x80808808, 0x80808888
    };
    for (i = 0; i < ARRAY_SIZE(down); i++) {
        g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 4);
        g_assert_cmphex(d, ==, down[i]);
    }
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADB_STATUS) & ADB_REQUEST, ==, 0);
    adb_wheel(qts, "wheel-up");
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 4);
    g_assert_cmphex(d, ==, 0x80808088);

    /* back to two bytes, in the middle of a click */
    adb_mouse_handler(qts, 2);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 0);
    adb_move(qts, 1);
    g_assert_cmpint(adb_talk(qts, ADB_MOUSE_TALK0, &d), ==, 2);
    qtest_quit(qts);
}

static void enet_send(int fd, uint8_t fill)
{
    struct {
        uint32_t len;
        uint8_t data[100];
    } QEMU_PACKED pkt = { .len = cpu_to_be32(100) };

    memset(pkt.data, fill, sizeof(pkt.data));
    memset(pkt.data, 0xff, 6);
    g_assert_cmpint(send(fd, &pkt, sizeof(pkt), 0), ==, sizeof(pkt));
}

/* Until a packet ended (true), or for 15 ms of virtual time */
static bool enet_wait(QTestState *qts, uint32_t mask, uint32_t val)
{
    for (int i = 0; i < 30; i++) {
        if ((qtest_readl(qts, DMA_CSR + DMA_EN_RX) & mask) == val) {
            return true;
        }
        g_usleep(5000);
        qtest_clock_step(qts, 500 * 1000);
    }
    return false;
}

/*
 * Three packets in a row, and a driver that is slow to look at them. The
 * channel has one register for the end of a packet: the second one waits
 * until the driver has taken the first, but not forever.
 */
static void test_enet_burst(const void *data)
{
    const NeXTModel *m = data;
    const uint32_t csr = DMA_CSR + DMA_EN_RX, saved = DMA_REGS + 0x140;
    const uint32_t buf = RAM + 0x10000, mask = DMA_COMPLETE | DMA_ENABLE;
    QTestState *qts;
    int fd[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, fd), ==, 0);
    qts = qtest_initf("-M %s -audio none -nic socket,fd=%d", m->machine,
                      fd[1]);
    qtest_writeb(qts, ENET + 4, m->turbo ? 0x84 : 0x02);
    qtest_writeb(qts, ENET + 5, m->turbo ? 0x81 : 0x03);
    qtest_writeb(qts, ENET + 6, 0);
    qtest_writel(qts, csr, DMA_RESET);
    dma_set(qts, DMA_EN_RX, buf, buf + 0x600, buf + 0x1000, buf + 0x1600);
    qtest_writel(qts, csr, DMA_DEV2M | DMA_SETSUPDATE | DMA_SETENABLE);

    enet_send(fd[0], 0xa1);
    enet_send(fd[0], 0xb2);
    g_assert_true(enet_wait(qts, DMA_COMPLETE, DMA_COMPLETE));
    g_assert_false(enet_wait(qts, mask, DMA_COMPLETE));
    g_assert_cmphex(qtest_readb(qts, buf + 99), ==, 0xa1);
    g_assert_cmphex(qtest_readb(qts, buf + 0x1000 + 99), ==, 0);
    g_assert_cmphex(qtest_readl(qts, saved + 4), ==, buf + 104);

    /* the driver takes it and chains the next buffer: here is the second */
    qtest_writel(qts, DMA_REGS + DMA_EN_RX + 0x8, buf + 0x2000);
    qtest_writel(qts, DMA_REGS + DMA_EN_RX + 0xc, buf + 0x2600);
    qtest_writel(qts, csr, DMA_DEV2M | DMA_SETSUPDATE | DMA_CLRCOMPLETE);
    g_assert_true(enet_wait(qts, DMA_COMPLETE, DMA_COMPLETE));
    g_assert_cmphex(qtest_readb(qts, buf + 0x1000 + 99), ==, 0xb2);
    g_assert_cmphex(qtest_readl(qts, saved + 4), ==, buf + 0x1000 + 104);

    /* it does not look any more: the third comes all the same */
    enet_send(fd[0], 0xc3);
    if (!enet_wait(qts, mask, DMA_COMPLETE)) {
        g_assert_true(enet_wait(qts, mask, DMA_COMPLETE));
    }
    g_assert_cmphex(qtest_readb(qts, buf + 0x2000 + 99), ==, 0xc3);

    qtest_quit(qts);
    close(fd[0]);
    close(fd[1]);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    for (int i = 0; i < ARRAY_SIZE(models); i++) {
        const NeXTModel *m = &models[i];
        g_autofree char *scr1 = g_strdup_printf("next/%s/scr1", m->machine);
        g_autofree char *intr = g_strdup_printf("next/%s/softint",
                                                m->machine);
        g_autofree char *rtc = g_strdup_printf("next/%s/rtc", m->machine);
        g_autofree char *snd = g_strdup_printf("next/%s/sound-in",
                                               m->machine);
        g_autofree char *clk = g_strdup_printf("next/%s/hardclock",
                                               m->machine);
        g_autofree char *evc = g_strdup_printf("next/%s/eventc-settle",
                                               m->machine);
        g_autofree char *ill = g_strdup_printf("next/%s/scsi-illegal",
                                               m->machine);
        g_autofree char *dly = g_strdup_printf("next/%s/delay-loop",
                                               m->machine);
        g_autofree char *net = g_strdup_printf("next/%s/enet-burst",
                                               m->machine);

        if (!qtest_has_machine(m->machine)) {
            continue;
        }
        qtest_add_data_func(scr1, m, test_scr1);
        qtest_add_data_func(intr, m, test_softint);
        qtest_add_data_func(rtc, m, test_rtc);
        qtest_add_data_func(snd, m, test_sound_in);
        qtest_add_data_func(clk, m, test_hardclock);
        qtest_add_data_func(evc, m, test_eventc_settle);
        qtest_add_data_func(ill, m, test_scsi_illegal);
        qtest_add_data_func(dly, m, test_delay_loop);
        qtest_add_data_func(net, m, test_enet_burst);
        if (m->turbo) {
            g_autofree char *adb = g_strdup_printf("next/%s/adb-wheel",
                                                   m->machine);
            g_autofree char *pwr = g_strdup_printf("next/%s/adb-power",
                                                   m->machine);

            qtest_add_data_func(adb, m, test_adb_wheel);
            qtest_add_data_func(pwr, m, test_adb_power);
        }
        /* the Turbo DMA does not do memory to memory here */
        if (!m->turbo) {
            g_autofree char *dma = g_strdup_printf("next/%s/dma-chain",
                                                   m->machine);

            qtest_add_data_func(dma, m, test_dma_chain);
        }
    }
    return g_test_run();
}
