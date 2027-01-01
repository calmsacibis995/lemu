/*
 * QTest for the Data General AViiON 4600: registers of the board, interval
 * timers, real-time clock, Ethernet address, and accesses of 8 and 16 bits
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CMMU_CODE       0xfff79000
#define CMMU_IDR        0x000
#define CMMU_SAR        0x00c

#define DUART1          0xfff82000
#define DUART_MR1A      (DUART1 + 4 * 0)
#define DUART_SRA       (DUART1 + 4 * 1)
#define DUART_CRA       (DUART1 + 4 * 2)
#define SR_TXRDY        0x04
#define CR_TX_ON        0x04

#define SRST            0xfff83100
#define IEN             0xfff84004
#define IEN_CPU1        0xfff84008
#define IEN_CPU3        0xfff84020
#define IEN_ALL         0xfff8403c
#define IST             0xfff84040
#define SETSWI          0xfff84080
#define CLRSWI          0xfff84084
#define UCS             0xfff87000
#define UCS_PUP         0x4000
#define ERROR           0xfff88004
#define ERROR_IOTO      0x8000
#define ERROR_NELA      0x4000
#define WHOAMI          0xfff88018
#define EXIEN           0xfff8e004
#define EXIEN_CPU2      0xfff8e010
#define EXIEN_ALL       0xfff8e03c
#define EXIST           0xfff8e040
#define EXIST_RTC       (1u << 31)
#define EXIST_PIT0      (1u << 27)
#define PIT0_COUNT      0xfff8f004
#define PIT0_CMD        0xfff8f044
#define RTC_COUNT       0xfff8f084
#define RTC_CMD         0xfff8f088
#define CNT_RESET       1
#define CNT_INTACK      2
#define CNT_ENABLE      8

#define LAN_CSR         0xfffb0100
#define LAN_RAP         0xfffb0104
#define CSR0_INIT       0x0001
#define CSR0_STRT       0x0002
#define CSR0_TDMD       0x0008
#define CSR0_IDON       0x0100
#define CSR0_RINT       0x0400
#define MODE_LOOP       0x0044          /* internal loopback */
#define DESC_OWN        0x8000u
#define DESC_STP_ENP    0x0300u
#define LAN_ID          0xfffb0110
#define LAN1            0xfffb0140
#define EMPTY           0xffe00000

static QTestState *board_init(const char *args)
{
    return qtest_initf("-machine aviion4600 %s", args);
}

static void test_registers(void)
{
    QTestState *qts = board_init("");

    /* One CPU with two CMMUs */
    g_assert_cmphex(qtest_readl(qts, WHOAMI) & 0xff, ==, 0xa1);

    /* Software interrupts 7 to 4 are not next to 3 to 0 */
    qtest_writel(qts, SETSWI, 0x81);
    g_assert_cmphex(qtest_readl(qts, IST), ==, 0x08000001);
    qtest_writel(qts, CLRSWI, 0x01);
    g_assert_cmphex(qtest_readl(qts, IST), ==, 0x08000000);

    /* An empty address is a bus error, and a read of the reason clears it */
    qtest_readl(qts, EMPTY);
    g_assert_cmphex(qtest_readl(qts, ERROR), ==, ERROR_NELA);
    g_assert_cmphex(qtest_readl(qts, ERROR), ==, 0);
    qtest_readl(qts, LAN1);
    g_assert_cmphex(qtest_readl(qts, ERROR), ==, ERROR_IOTO);

    /* A reset is not a loss of power */
    g_assert_cmphex(qtest_readl(qts, UCS) & UCS_PUP, ==, 0);
    qtest_writel(qts, UCS, UCS_PUP);
    qtest_writel(qts, UCS, 0);
    g_assert_cmphex(qtest_readl(qts, UCS) & UCS_PUP, ==, UCS_PUP);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, UCS) & UCS_PUP, ==, UCS_PUP);
    g_assert_cmphex(qtest_readl(qts, IST), ==, 0);
    qtest_quit(qts);
}

/* All CPUs have their enable registers, also those that are missing */
static void test_enables(void)
{
    QTestState *qts = board_init("");

    qtest_writel(qts, IEN_ALL, 0x11);
    qtest_writel(qts, IEN, 0x22);
    qtest_writel(qts, IEN_CPU3, 0x33);
    g_assert_cmphex(qtest_readl(qts, IEN), ==, 0x22);
    g_assert_cmphex(qtest_readl(qts, IEN_CPU1), ==, 0x11);
    g_assert_cmphex(qtest_readl(qts, IEN_CPU3), ==, 0x33);

    qtest_writel(qts, EXIEN_ALL, 0x44);
    qtest_writel(qts, EXIEN, 0x55);
    g_assert_cmphex(qtest_readl(qts, EXIEN), ==, 0x55);
    g_assert_cmphex(qtest_readl(qts, EXIEN_CPU2), ==, 0x44);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, IEN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EXIEN_CPU2), ==, 0);
    qtest_quit(qts);
}

static void test_lan_id(void)
{
    static const uint8_t id[] = {
        0x08, 0x00, 0x1b, 0x12, 0x34, 0x56, 0x08 + 0x1b + 0x34, 0x12 + 0x56,
    };
    QTestState *qts = board_init("-nic user,mac=08:00:1b:12:34:56");

    for (int i = 0; i < ARRAY_SIZE(id); i++) {
        g_assert_cmphex(qtest_readb(qts, LAN_ID + 4 * i), ==, id[i]);
        g_assert_cmphex(qtest_readb(qts, LAN_ID + 4 * i + 3), ==, id[i]);
    }
    qtest_quit(qts);
}

/* The CPU takes its bytes from the word, as DG/UX does with SSR and SRST */
static void test_narrow(void)
{
    QTestState *qts = board_init("");
    uint32_t idr = qtest_readl(qts, CMMU_CODE + CMMU_IDR);

    g_assert_cmphex(idr >> 24, ==, 0x79);
    g_assert_cmphex(qtest_readw(qts, CMMU_CODE + CMMU_IDR), ==, idr >> 16);
    g_assert_cmphex(qtest_readw(qts, CMMU_CODE + CMMU_IDR + 2), ==,
                    idr & 0xffff);
    qtest_writel(qts, CMMU_CODE + CMMU_SAR, 0x12345678);
    g_assert_cmphex(qtest_readb(qts, CMMU_CODE + CMMU_SAR + 1), ==, 0x34);

    /* Only a 0 in the bit of the DUART resets it */
    qtest_writel(qts, DUART_CRA, CR_TX_ON);
    g_assert_cmphex(qtest_readl(qts, DUART_SRA) & SR_TXRDY, ==, SR_TXRDY);
    qtest_writew(qts, SRST, 0xfff7);
    qtest_writew(qts, SRST, 0xffff);
    g_assert_cmphex(qtest_readl(qts, DUART_SRA) & SR_TXRDY, ==, SR_TXRDY);
    qtest_writew(qts, SRST, 0xfffe);
    qtest_writew(qts, SRST, 0xffff);
    g_assert_cmphex(qtest_readl(qts, DUART_SRA) & SR_TXRDY, ==, 0);
    qtest_quit(qts);
}

static void test_timers(void)
{
    QTestState *qts = board_init("");

    /*
     * 1000 counts of 256 clocks at 16.67 MHz are 15.36 ms. Then the counter
     * goes on from 0.
     */
    qtest_writel(qts, PIT0_CMD, CNT_RESET | CNT_ENABLE);
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, PIT0_COUNT, -1000u << 8);
        qtest_clock_step(qts, 15300 * 1000);
        g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_PIT0, ==, 0);
        qtest_clock_step(qts, 70 * 1000);
        g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_PIT0, ==, EXIST_PIT0);
        qtest_writel(qts, PIT0_CMD, CNT_INTACK | CNT_ENABLE);
        g_assert_cmphex(qtest_readl(qts, PIT0_COUNT), <, 2 << 8);
    }
    qtest_clock_step(qts, 100 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_PIT0, ==, 0);

    /* The clock counts all the time, and interrupts when it rolls over */
    qtest_writel(qts, RTC_COUNT, -16670000u);
    qtest_clock_step(qts, 999 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_RTC, ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTC_COUNT), >, -17000u);
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_RTC, ==, EXIST_RTC);
    g_assert_cmphex(qtest_readl(qts, RTC_COUNT), <, 17000);
    qtest_writel(qts, RTC_CMD, CNT_INTACK);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_RTC, ==, 0);
    qtest_quit(qts);
}

static void lan_write(QTestState *qts, int csr, uint16_t val)
{
    qtest_writel(qts, LAN_RAP, csr);
    qtest_writel(qts, LAN_CSR, val);
}

static uint16_t lan_read(QTestState *qts, int csr)
{
    qtest_writel(qts, LAN_RAP, csr);
    return qtest_readl(qts, LAN_CSR);
}

/*
 * The words of the init block and the descriptors are big endian, and the
 * packets are in memory order, also with BSWP clear in CSR3, as DG/UX has it.
 */
static void test_lan_order(void)
{
    /* above the PROM, which is also at 0 after a reset */
    enum { INIT = 0x101000, RX_RING = 0x101100, TX_RING = 0x101200,
           RX_BUF = 0x102000, TX_BUF = 0x103000, LEN = 64, SIZE = 1536 };
    /* The address is that at the start of the packet, 02:03:04:05:06:07 */
    const uint32_t init[] = { MODE_LOOP, 0x05040302, 0x0706, 0, 0, RX_RING,
                              TX_RING };
    const uint32_t rx[] = { RX_BUF, DESC_OWN << 16 | (uint16_t)-SIZE, 0, 0 };
    const uint32_t tx[] = { TX_BUF, (DESC_OWN | DESC_STP_ENP) << 16 |
                            (uint16_t)-LEN, 0, 0 };
    QTestState *qts = board_init("-nic none");
    uint8_t out[LEN], in[LEN];

    for (int i = 0; i < LEN; i++) {
        out[i] = i + 2;
    }
    for (int i = 0; i < ARRAY_SIZE(init); i++) {
        qtest_writel(qts, INIT + 4 * i, init[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(rx); i++) {
        qtest_writel(qts, RX_RING + 4 * i, rx[i]);
        qtest_writel(qts, TX_RING + 4 * i, tx[i]);
    }
    qtest_memwrite(qts, TX_BUF, out, LEN);

    lan_write(qts, 1, INIT & 0xffff);
    lan_write(qts, 2, INIT >> 16);
    lan_write(qts, 3, 0x218);
    lan_write(qts, 4, 0x45);
    lan_write(qts, 0, CSR0_INIT);
    g_assert_cmphex(lan_read(qts, 0) & CSR0_IDON, ==, CSR0_IDON);
    lan_write(qts, 0, CSR0_STRT | CSR0_TDMD);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(lan_read(qts, 0) & CSR0_RINT, ==, CSR0_RINT);

    g_assert_cmphex(qtest_readl(qts, RX_RING + 4) >> 16 & DESC_OWN, ==, 0);
    qtest_memread(qts, RX_BUF, in, LEN);
    g_assert_cmpmem(in, LEN, out, LEN);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/aviion/registers", test_registers);
    qtest_add_func("/aviion/enables", test_enables);
    qtest_add_func("/aviion/lan-id", test_lan_id);
    qtest_add_func("/aviion/lan-order", test_lan_order);
    qtest_add_func("/aviion/narrow", test_narrow);
    qtest_add_func("/aviion/timers", test_timers);

    return g_test_run();
}
