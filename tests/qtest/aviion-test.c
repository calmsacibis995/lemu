/*
 * QTest for the Data General AViiON 4600: registers of the board, interval
 * timers, real-time clock, Ethernet address, and accesses of 8 and 16 bits;
 * and the graphics, the keyboard and the mouse of the AViiON 530
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CMMU_CODE       0xfff79000
#define CMMU_IDR        0x000
#define CMMU_SAR        0x00c

#define DUART1          0xfff82000
#define DUART_MR1A      (DUART1 + 4 * 0)
#define DUART_SRA       (DUART1 + 4 * 1)
#define DUART_CRA       (DUART1 + 4 * 2)
#define SR_RXRDY        0x01
#define SR_TXRDY        0x04
#define CR_RX_ON        0x01
#define CR_TX_ON        0x04
#define CR_MR1          0x10

#define DUART2          0xfff82040
#define MOUSE_MR        (DUART2 + 4 * 0)
#define MOUSE_SR_CSR    (DUART2 + 4 * 1)
#define MOUSE_CR        (DUART2 + 4 * 2)
#define MOUSE_DATA      (DUART2 + 4 * 3)
#define MR1_8N          0x13
#define MR2_1_STOP      0x07
#define CSR_1200        0x66

#define KBD_DATA        0xfff82800
#define KBD_STATUS      0xfff82804
#define KBD_COMMAND     0xfff8280c
#define KBD_CLOCK       0xfff82810
#define KBD_TXCLOCK     0xfff82820
#define KBD_RXRDY       0x02
#define KBD_TXCLOCK_OFF 0x80
#define KBD_TX          0x01
#define KBD_DTR         0x02
#define KBD_RX          0x04
#define KBD_CHAR_NS     (1000 * 1000)

#define SRST            0xfff83100
#define IEN             0xfff84004
#define IEN_CPU1        0xfff84008
#define IEN_CPU3        0xfff84020
#define IEN_ALL         0xfff8403c
#define IST             0xfff84040
#define IST_KBD         (1u << 22)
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
#define EXIST_VIDEO     (1u << 15)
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

#define FB              0x80000000
#define FB_PIXEL(x, y)  (FB + 4 * ((y) * 4096 + (x)))
#define FB_OVERLAY_Y    4096
#define FB_REG          0xfff89000
#define FB_CSR0         (FB_REG + 0x00)
#define FB_CSR0_DIP     0x2
#define FB_CSR1         (FB_REG + 0x08)
#define FB_CSR1_DDI     0x1000
#define FB_CSR1_DDM     0x0800
#define FB_CSR1_IMK     0x0100
#define FB_CMD          (FB_REG + 0x0c)
#define FB_MASK         (FB_REG + 0x10)
#define FB_BACK         (FB_REG + 0x14)
#define FB_PARM(n)      (FB_REG + 0x40 + 4 * (n))
#define FB_DATA         (FB_REG + 0xa0)
#define OP_BITBLT       0x1
#define OP_LINE         0x2
#define OP_RXFER        0x6
#define OP_WXFER        0x7
#define ROP_COPY        0x300
#define ROP_XOR         0x600
#define ATTR_SOLID      0x00800000
#define ATTR_TRANSP     0x00400000
#define ATTR_STIPPLE    0x00200000
#define ATTR_PATTERN    0x00100000
#define ATTR_NO_CLIP    0x00010000
#define XY(x, y)        ((uint32_t)((x) & 0xffff) << 16 | ((y) & 0xffff))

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

/* -------- the workstation -------- */

static uint8_t fb_read(QTestState *qts, int x, int y)
{
    return qtest_readl(qts, FB_PIXEL(x, y));
}

/* The write of the register for the destination starts a BITBLT */
static void fb_bitblt(QTestState *qts, uint32_t cmd, uint32_t from,
                      uint32_t to, uint32_t size)
{
    qtest_writel(qts, FB_CMD, cmd | OP_BITBLT);
    qtest_writel(qts, FB_PARM(1), from);
    qtest_writel(qts, FB_PARM(4), size);
    qtest_writel(qts, FB_PARM(2), to);
}

static void fb_line(QTestState *qts, uint32_t cmd, uint32_t from, uint32_t to)
{
    qtest_writel(qts, FB_CMD, cmd | OP_LINE);
    qtest_writel(qts, FB_PARM(1), from);
    qtest_writel(qts, FB_PARM(2), to);
}

static QTestState *workstation_init(void)
{
    QTestState *qts = qtest_init("-machine aviion530");

    qtest_writel(qts, FB_MASK, 0xff);
    qtest_writel(qts, FB_PARM(0), 0);
    return qts;
}

static void test_fb_bitblt(void)
{
    QTestState *qts = workstation_init();
    const uint32_t noclip = ATTR_NO_CLIP;

    /* Fill, and only the place asked for, which is relative to the origin */
    qtest_writel(qts, FB_PARM(0), XY(100, 50));
    qtest_writel(qts, FB_PARM(3), 0x5a);
    fb_bitblt(qts, ATTR_SOLID | noclip | ROP_COPY, 0, XY(-10, 5), XY(20, 3));
    g_assert_cmphex(fb_read(qts, 90, 55), ==, 0x5a);
    g_assert_cmphex(fb_read(qts, 109, 57), ==, 0x5a);
    g_assert_cmphex(fb_read(qts, 89, 55), ==, 0);
    g_assert_cmphex(fb_read(qts, 110, 55), ==, 0);
    g_assert_cmphex(fb_read(qts, 90, 54), ==, 0);
    g_assert_cmphex(fb_read(qts, 90, 58), ==, 0);
    qtest_writel(qts, FB_PARM(0), 0);

    /* The plane mask, and an operation with the destination */
    qtest_writel(qts, FB_PIXEL(0, 0), 0x0f);
    qtest_writel(qts, FB_MASK, 0x3c);
    fb_bitblt(qts, noclip | ROP_XOR, XY(90, 55), 0, XY(1, 1));
    g_assert_cmphex(fb_read(qts, 0, 0), ==, 0x0f ^ (0x5a & 0x3c));
    qtest_writel(qts, FB_MASK, 0xff);

    /* A copy on itself, in all four directions */
    for (int i = 0; i < 4; i++) {
        int dx = i & 1 ? 1 : -1, dy = i & 2 ? 1 : -1;

        for (int n = 0; n < 16; n++) {
            qtest_writel(qts, FB_PIXEL(200 + n % 4, 200 + n / 4), n + 1);
        }
        fb_bitblt(qts, noclip | ROP_COPY, XY(200, 200),
                  XY(200 + dx, 200 + dy), XY(4, 4));
        for (int n = 0; n < 16; n++) {
            g_assert_cmphex(fb_read(qts, 200 + dx + n % 4, 200 + dy + n / 4),
                            ==, n + 1);
        }
    }

    /*
     * A stipple of plane 2 in a pattern of 32 by 32: foreground and
     * background, or only the foreground
     */
    qtest_writel(qts, FB_PIXEL(1280 + 1, 1), 4);
    qtest_writel(qts, FB_PARM(3), 0x77);
    qtest_writel(qts, FB_BACK, 0x22);
    fb_bitblt(qts, 2 << 24 | ATTR_STIPPLE | ATTR_PATTERN | noclip | ROP_COPY,
              XY(1280, 0), XY(300, 300), XY(64, 64));
    g_assert_cmphex(fb_read(qts, 301, 301), ==, 0x77);
    g_assert_cmphex(fb_read(qts, 333, 333), ==, 0x77);
    g_assert_cmphex(fb_read(qts, 332, 333), ==, 0x22);
    qtest_writel(qts, FB_PARM(3), 0x33);
    fb_bitblt(qts, 2 << 24 | ATTR_STIPPLE | ATTR_PATTERN | ATTR_TRANSP |
              noclip | ROP_COPY, XY(1280, 0), XY(400, 300), XY(64, 64));
    g_assert_cmphex(fb_read(qts, 433, 333), ==, 0x33);
    g_assert_cmphex(fb_read(qts, 432, 333), ==, 0);

    /* The overlay has two planes of its own */
    qtest_writel(qts, FB_PARM(3), 0xff);
    fb_bitblt(qts, ATTR_SOLID | noclip | ROP_COPY, 0, XY(7, FB_OVERLAY_Y),
              XY(1, 1));
    g_assert_cmphex(fb_read(qts, 7, FB_OVERLAY_Y), ==, 3);
    g_assert_cmphex(fb_read(qts, 7, 0), ==, 0);
    qtest_quit(qts);
}

static void test_fb_line(void)
{
    QTestState *qts = workstation_init();

    /* A line, with the part outside the rectangle left out */
    qtest_writel(qts, FB_PARM(0), XY(10, 10));
    qtest_writel(qts, FB_PARM(3), 0x42);
    qtest_writel(qts, FB_PARM(6), XY(12, 0));
    qtest_writel(qts, FB_PARM(7), XY(16, 100));
    fb_line(qts, ATTR_SOLID | ROP_COPY, XY(0, 0), XY(8, 4));
    for (int i = 0; i <= 8; i++) {
        /* A tie goes to the smaller number */
        g_assert_cmphex(fb_read(qts, 10 + i, 10 + i / 2), ==,
                        i >= 2 && i <= 6 ? 0x42 : 0);
    }

    /* The same pixels from the other end: XOR takes all of them away */
    fb_line(qts, ATTR_SOLID | ATTR_NO_CLIP | ROP_COPY, XY(0, 20), XY(8, 23));
    qtest_writel(qts, FB_REG + 0x18, 0xffffffff);
    fb_line(qts, ATTR_NO_CLIP | ROP_XOR, XY(8, 23), XY(0, 20));
    for (int y = 30; y < 34; y++) {
        for (int x = 10; x < 19; x++) {
            g_assert_cmphex(fb_read(qts, x, y), ==, 0);
        }
    }
    qtest_quit(qts);
}

static void test_fb_transfer(void)
{
    QTestState *qts = workstation_init();

    qtest_writel(qts, EXIEN, 0);
    qtest_writel(qts, FB_CSR1, FB_CSR1_DDM | FB_CSR1_IMK);

    /* To the frame buffer: 2 lines of 3 pixels */
    qtest_writel(qts, FB_CMD, ATTR_NO_CLIP | ROP_COPY | OP_WXFER);
    qtest_writel(qts, FB_PARM(4), XY(3, 2));
    qtest_writel(qts, FB_PARM(2), XY(20, 30));
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex(qtest_readl(qts, FB_CSR0) & FB_CSR0_DIP, ==,
                        FB_CSR0_DIP);
        g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_VIDEO, ==, 0);
        qtest_writel(qts, FB_DATA, 0x10 + i);
    }
    g_assert_cmphex(qtest_readl(qts, FB_CSR0) & FB_CSR0_DIP, ==, 0);
    g_assert_cmphex(qtest_readl(qts, FB_CSR1) & FB_CSR1_DDI, ==, FB_CSR1_DDI);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_VIDEO, ==, EXIST_VIDEO);
    qtest_writel(qts, FB_CSR1, 0);
    g_assert_cmphex(qtest_readl(qts, EXIST) & EXIST_VIDEO, ==, 0);
    g_assert_cmphex(fb_read(qts, 22, 30), ==, 0x12);
    g_assert_cmphex(fb_read(qts, 20, 31), ==, 0x13);
    g_assert_cmphex(fb_read(qts, 23, 30), ==, 0);

    /* And back */
    qtest_writel(qts, FB_CMD, ATTR_NO_CLIP | ROP_COPY | OP_RXFER);
    qtest_writel(qts, FB_PARM(4), XY(3, 2));
    qtest_writel(qts, FB_PARM(2), XY(20, 30));
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex(qtest_readl(qts, FB_DATA) & 0xff, ==, 0x10 + i);
    }
    g_assert_cmphex(qtest_readl(qts, FB_CSR0) & FB_CSR0_DIP, ==, 0);
    qtest_quit(qts);
}

static uint8_t kbd_read(QTestState *qts)
{
    qtest_clock_step(qts, KBD_CHAR_NS);
    g_assert_cmphex(qtest_readl(qts, KBD_STATUS) & KBD_RXRDY, ==, KBD_RXRDY);
    g_assert_cmphex(qtest_readl(qts, IST) & IST_KBD, ==, IST_KBD);
    return qtest_readl(qts, KBD_DATA);
}

/*
 * Hold the clock, load the byte, and let the clock go. The board says when the
 * byte is out. The PROM sets DTR before that. DG/UX sets it after the clock,
 * and that can be after the byte.
 */
static void kbd_write(QTestState *qts, uint8_t val, bool dtr_first)
{
    qtest_writel(qts, KBD_TXCLOCK, 1);
    qtest_writel(qts, KBD_CLOCK, 0);
    qtest_writel(qts, KBD_COMMAND, KBD_TX);
    qtest_writel(qts, KBD_DATA, val);
    qtest_writel(qts, KBD_TXCLOCK, 0);
    if (dtr_first) {
        qtest_writel(qts, KBD_COMMAND, KBD_TX | KBD_DTR);
    }
    qtest_writel(qts, KBD_CLOCK, 1);
    if (dtr_first) {
        g_assert_cmphex(qtest_readl(qts, KBD_STATUS) & KBD_TXCLOCK_OFF, ==, 0);
    }
    qtest_clock_step(qts, KBD_CHAR_NS);
    if (!dtr_first) {
        g_assert_cmphex(qtest_readl(qts, KBD_STATUS) & KBD_TXCLOCK_OFF, ==, 0);
        qtest_writel(qts, KBD_COMMAND, KBD_TX | KBD_DTR);
    }
    g_assert_cmphex(qtest_readl(qts, KBD_STATUS) & KBD_TXCLOCK_OFF, ==,
                    KBD_TXCLOCK_OFF);
    qtest_writel(qts, KBD_COMMAND, KBD_RX);
    qtest_writel(qts, KBD_CLOCK, 1);
}

static void send_key(QTestState *qts, const char *key, bool down)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'key', 'data': { 'down': %i, 'key':"
        "    { 'type': 'qcode', 'data': %s } } } ] } }", down, key);
}

static void test_keyboard(void)
{
    QTestState *qts = workstation_init();

    /* Scan code set 3, and a break code for each key */
    kbd_write(qts, 0xf0, true);
    g_assert_cmphex(kbd_read(qts), ==, 0xfa);
    kbd_write(qts, 3, false);
    g_assert_cmphex(kbd_read(qts), ==, 0xfa);
    kbd_write(qts, 0xf8, true);
    g_assert_cmphex(kbd_read(qts), ==, 0xfa);
    g_assert_cmphex(qtest_readl(qts, IST) & IST_KBD, ==, 0);

    send_key(qts, "a", true);
    g_assert_cmphex(kbd_read(qts), ==, 0x1c);

    /* The keyboard keeps its codes as long as the clock is held */
    qtest_writel(qts, KBD_CLOCK, 0);
    send_key(qts, "a", false);
    qtest_clock_step(qts, 10 * KBD_CHAR_NS);
    g_assert_cmphex(qtest_readl(qts, KBD_STATUS) & KBD_RXRDY, ==, 0);
    qtest_writel(qts, KBD_CLOCK, 1);
    g_assert_cmphex(kbd_read(qts), ==, 0xf0);
    g_assert_cmphex(kbd_read(qts), ==, 0x1c);
    qtest_quit(qts);
}

/* Five bytes at 1200 baud: the buttons, which are 0 if down, and two moves */
static void test_mouse(void)
{
    QTestState *qts = workstation_init();
    uint8_t packet[5];

    qtest_writel(qts, MOUSE_CR, CR_MR1);
    qtest_writel(qts, MOUSE_MR, MR1_8N);
    qtest_writel(qts, MOUSE_MR, MR2_1_STOP);
    qtest_writel(qts, MOUSE_SR_CSR, CSR_1200);
    qtest_writel(qts, MOUSE_CR, CR_RX_ON);
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'btn', 'data': { 'down': true, 'button': 'left' } },"
        "  { 'type': 'rel', 'data': { 'axis': 'x', 'value': 5 } },"
        "  { 'type': 'rel', 'data': { 'axis': 'y', 'value': 3 } } ] } }");
    for (int i = 0; i < ARRAY_SIZE(packet); i++) {
        for (int ms = 0; !(qtest_readl(qts, MOUSE_SR_CSR) & SR_RXRDY); ms++) {
            g_assert_cmpint(ms, <, 100);
            qtest_clock_step(qts, 1000 * 1000);
        }
        packet[i] = qtest_readl(qts, MOUSE_DATA);
    }
    g_assert_cmphex(packet[0], ==, 0x83);
    g_assert_cmpint((int8_t)packet[1] + (int8_t)packet[3], ==, 5);
    g_assert_cmpint((int8_t)packet[2] + (int8_t)packet[4], ==, -3);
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
    qtest_add_func("/aviion530/bitblt", test_fb_bitblt);
    qtest_add_func("/aviion530/line", test_fb_line);
    qtest_add_func("/aviion530/transfer", test_fb_transfer);
    qtest_add_func("/aviion530/keyboard", test_keyboard);
    qtest_add_func("/aviion530/mouse", test_mouse);

    return g_test_run();
}
