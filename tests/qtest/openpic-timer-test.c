/*
 * QTest for the global timers of the OpenPIC in the KeyLargo (-M mac99)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "hw/pci/pci_regs.h"

#define PCI_ADDR        0xf2800000      /* UniNorth, the main bus */
#define PCI_DATA        0xf2c00000
#define MACIO_BAR       0x80000000
#define PIC(r)          (MACIO_BAR + 0x40000 + (r))

#define TFRR            0x010f0         /* ticks a second */
#define TCCR            0x01100         /* of timer 0: current count */
#define TBCR            0x01110         /* base count; bit 31 stops it */
#define TVPR            0x01120         /* vector and priority */
#define TDR             0x01130         /* destination */
#define CTPR            0x20080         /* of CPU 0: task priority */
#define IACK            0x200a0
#define EOI             0x200b0

#define MASKED          0x80000000
#define VECTOR          0x3f
#define SPURIOUS        0xff
#define TICKS           69333           /* 60 Hz */

static uint32_t pci_read(QTestState *qts, int dev, int reg)
{
    qtest_writel(qts, PCI_ADDR, bswap32(1u << dev | reg));
    return bswap32(qtest_readl(qts, PCI_DATA + (reg & 4)));
}

static void pci_write(QTestState *qts, int dev, int reg, uint32_t val)
{
    qtest_writel(qts, PCI_ADDR, bswap32(1u << dev | reg));
    qtest_writel(qts, PCI_DATA + (reg & 4), bswap32(val));
}

static uint32_t pic_read(QTestState *qts, int reg)
{
    return bswap32(qtest_readl(qts, PIC(reg)));
}

static void pic_write(QTestState *qts, int reg, uint32_t val)
{
    qtest_writel(qts, PIC(reg), bswap32(val));
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-M mac99 -nic none");
    int dev;

    for (dev = 11; dev < 32; dev++) {
        if (pci_read(qts, dev, PCI_CLASS_REVISION) >> 8 == 0xff0000) {
            break;
        }
    }
    g_assert_cmpint(dev, <, 32);
    pci_write(qts, dev, PCI_BASE_ADDRESS_0, MACIO_BAR);
    pci_write(qts, dev, PCI_COMMAND, PCI_COMMAND_MEMORY);
    return qts;
}

/* the timer fires at the frequency in TFRR, again and again */
static void test_interrupt(void)
{
    QTestState *qts = start();
    int64_t period;
    int i;

    g_assert_cmphex(pic_read(qts, TVPR) & MASKED, ==, MASKED);
    period = TICKS * 1000000000LL / pic_read(qts, TFRR);

    pic_write(qts, TVPR, 9 << 16 | VECTOR);
    pic_write(qts, TDR, 1);
    pic_write(qts, CTPR, 0);
    pic_write(qts, TBCR, TICKS);
    for (i = 0; i < 3; i++) {
        qtest_clock_step(qts, period * 9 / 10);
        g_assert_cmphex(pic_read(qts, IACK), ==, SPURIOUS);
        qtest_clock_step(qts, period / 10 + 1000);
        g_assert_cmphex(pic_read(qts, IACK), ==, VECTOR);
        pic_write(qts, EOI, 0);
    }

    pic_write(qts, TBCR, 0x80000000 | TICKS);
    qtest_clock_step(qts, period * 2);
    g_assert_cmphex(pic_read(qts, IACK), ==, SPURIOUS);
    qtest_quit(qts);
}

/* the count goes down from the base count */
static void test_count(void)
{
    QTestState *qts = start();
    uint32_t count;

    pic_write(qts, TBCR, TICKS);
    qtest_clock_step(qts, TICKS / 2 * 1000000000LL / pic_read(qts, TFRR));
    count = pic_read(qts, TCCR) & 0x7fffffff;
    g_assert_cmpint(count, >, TICKS / 2 - 10);
    g_assert_cmpint(count, <, TICKS / 2 + 10);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/openpic/timer/interrupt", test_interrupt);
    qtest_add_func("/openpic/timer/count", test_count);
    return g_test_run();
}
