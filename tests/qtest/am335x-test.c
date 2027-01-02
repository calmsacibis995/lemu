/*
 * Tests for the devices of the TI AM335x and the BeagleBone Black
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/sockets.h"
#include "qemu/timer.h"

#define MACHINE         "-machine beaglebone-black -nic none "

#define INTC            0x48200000
#define INTC_SIR_IRQ    (INTC + 0x40)
#define INTC_THRESHOLD  (INTC + 0x68)
#define INTC_MIR_CLEAR(n)  (INTC + 0x88 + (n) / 32 * 0x20)
#define INTC_MIR_SET(n)    (INTC + 0x8c + (n) / 32 * 0x20)
#define INTC_ISR_SET(n)    (INTC + 0x90 + (n) / 32 * 0x20)
#define INTC_ISR_CLEAR(n)  (INTC + 0x94 + (n) / 32 * 0x20)
#define INTC_PENDING(n)    (INTC + 0x98 + (n) / 32 * 0x20)
#define INTC_ILR(n)        (INTC + 0x100 + (n) * 4)
#define SPURIOUS        0xffffff80

#define PRCM            0x44e00000
#define TIMER_1MS       0x44e31000
#define TIMER2          0x48040000
#define UART0           0x44e09000
#define RTC             0x44e3e000
#define MMC0            0x48060000
#define I2C0            0x44e0b000
#define CPSW            0x4a100000
#define CPPI            (CPSW + 0x2000)
#define RAM             0x80000000

#define RTC_TIME        "-rtc base=2014-09-15T12:22:53,clock=vm"

static void test_intc(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);

    /* masked after reset */
    qtest_writel(qts, INTC_ISR_SET(10), 1 << 10);
    qtest_writel(qts, INTC_ISR_SET(75), 1 << 11);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);
    qtest_writel(qts, INTC_MIR_CLEAR(10), 1 << 10);
    qtest_writel(qts, INTC_MIR_CLEAR(75), 1 << 11);
    g_assert_cmphex(qtest_readl(qts, INTC_PENDING(75)), ==, 1 << 11);

    /* same priority: the lower number first */
    g_assert_cmpuint(qtest_readl(qts, INTC_SIR_IRQ), ==, 10);
    /* else the lower priority value first */
    qtest_writel(qts, INTC_ILR(10), 20 << 2);
    qtest_writel(qts, INTC_ILR(75), 5 << 2);
    g_assert_cmpuint(qtest_readl(qts, INTC_SIR_IRQ), ==, 75);
    /* the threshold keeps the rest away */
    qtest_writel(qts, INTC_THRESHOLD, 5);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);
    qtest_writel(qts, INTC_THRESHOLD, 0xff);

    /* a FIQ is not an IRQ */
    qtest_writel(qts, INTC_ILR(75), 5 << 2 | 1);
    g_assert_cmpuint(qtest_readl(qts, INTC_SIR_IRQ), ==, 10);
    g_assert_cmpuint(qtest_readl(qts, INTC + 0x44), ==, 75);

    qtest_writel(qts, INTC_ISR_CLEAR(10), 1 << 10);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);
    qtest_quit(qts);
}

/* One overflow of timer 2, at 24 MHz / 8 */
static void test_timer(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, PRCM + 0x508, 1);
    qtest_writel(qts, INTC_MIR_CLEAR(68), 1 << 4);
    qtest_writel(qts, TIMER2 + 0x40, -3000);        /* TLDR: 1 ms */
    qtest_writel(qts, TIMER2 + 0x3c, -3000);        /* TCRR */
    qtest_writel(qts, TIMER2 + 0x2c, 2);            /* overflow interrupt */
    qtest_writel(qts, TIMER2 + 0x38, 0x20 | 2 << 2 | 3);

    qtest_clock_step(qts, 500 * 1000);
    g_assert_cmpint((int32_t)qtest_readl(qts, TIMER2 + 0x3c), ==, -1500);
    g_assert_cmpuint(qtest_readl(qts, TIMER2 + 0x28), ==, 0);
    qtest_clock_step(qts, 501 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TIMER2 + 0x28), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, INTC_SIR_IRQ), ==, 68);
    g_assert_cmpint((int32_t)qtest_readl(qts, TIMER2 + 0x3c), <=, -2990);

    qtest_writel(qts, TIMER2 + 0x28, 2);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);

    /* stop: the counter stays */
    qtest_writel(qts, TIMER2 + 0x38, 0);
    qtest_writel(qts, TIMER2 + 0x3c, 1234);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TIMER2 + 0x3c), ==, 1234);
    qtest_quit(qts);
}

/* 1000 ticks of exactly 1 ms on average, from a 32768 Hz clock */
static void test_timer_1ms(void)
{
    QTestState *qts = qtest_init(MACHINE);
    int ticks = 0;

    qtest_writel(qts, PRCM + 0x528, 1);
    qtest_writel(qts, TIMER_1MS + 0x48, 232000);    /* TPIR */
    qtest_writel(qts, TIMER_1MS + 0x4c, -768000);   /* TNIR */
    qtest_writel(qts, TIMER_1MS + 0x2c, 0xffffffe0);
    qtest_writel(qts, TIMER_1MS + 0x28, 0xffffffe0);
    qtest_writel(qts, TIMER_1MS + 0x1c, 2);
    qtest_writel(qts, TIMER_1MS + 0x24, 3);

    for (int i = 0; i < 10 * 1000; i++) {
        qtest_clock_step(qts, 100 * 1000);
        if (qtest_readl(qts, TIMER_1MS + 0x18) & 2) {
            qtest_writel(qts, TIMER_1MS + 0x18, 2);
            ticks++;
        }
    }
    g_assert_cmpint(ticks, >=, 999);
    g_assert_cmpint(ticks, <=, 1001);
    qtest_quit(qts);
}

static void test_uart(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, UART0 + 0x0c, 0x03);
    qtest_writel(qts, UART0 + 0x10, 0x03);          /* MCR: DTR, RTS */

    /* configuration mode B: EFR and XON/XOFF take the place of FCR, MCR */
    qtest_writel(qts, UART0 + 0x0c, 0xbf);
    qtest_writel(qts, UART0 + 0x08, 0x10);
    qtest_writel(qts, UART0 + 0x10, 0x11);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x08), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x10), ==, 0x11);
    qtest_writel(qts, UART0 + 0x0c, 0x03);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x10), ==, 0x03);

    /* with EFR bit 4 and MCR bit 6: TCR and TLR, not MSR and SPR */
    qtest_writel(qts, UART0 + 0x1c, 0xa5);
    qtest_writel(qts, UART0 + 0x10, 0x43);
    qtest_writel(qts, UART0 + 0x1c, 0x77);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x1c), ==, 0x77);
    qtest_writel(qts, UART0 + 0x10, 0x03);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x1c), ==, 0xa5);

    qtest_writel(qts, UART0 + 0x54, 2);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x58), ==, 1);
    g_assert_cmphex(qtest_readl(qts, UART0 + 0x20), ==, 7);
    qtest_quit(qts);
}

static void rtc_unlock(QTestState *qts)
{
    qtest_writel(qts, RTC + 0x6c, 0x83e70b13);
    qtest_writel(qts, RTC + 0x70, 0x95a4f1e0);
}

static void test_rtc(void)
{
    QTestState *qts = qtest_init(MACHINE RTC_TIME);

    g_assert_cmphex(qtest_readl(qts, RTC + 0x14), ==, 0x14);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x10), ==, 0x09);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x0c), ==, 0x15);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x08), ==, 0x12);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x04), ==, 0x22);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x00), ==, 0x53);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x18), ==, 1);

    /* locked */
    qtest_writel(qts, RTC + 0x14, 0x20);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x14), ==, 0x14);
    rtc_unlock(qts);
    qtest_writel(qts, RTC + 0x40, 0);               /* stop */
    qtest_writel(qts, RTC + 0x14, 0x20);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x14), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x00), ==, 0x53);
    qtest_writel(qts, RTC + 0x40, 1);               /* run */
    qtest_clock_step(qts, 7 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x00), ==, 0x00);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x04), ==, 0x23);
    qtest_quit(qts);
}

static void i2c_start(QTestState *qts, int addr, int count, uint32_t con)
{
    qtest_writel(qts, I2C0 + 0x28, 0x7fff);
    qtest_writel(qts, I2C0 + 0xac, addr);
    qtest_writel(qts, I2C0 + 0x98, count);
    qtest_writel(qts, I2C0 + 0xa4, 0x8403 | con);
}

static void i2c_read(QTestState *qts, int addr, const uint8_t *reg,
                     int reg_len, uint8_t *buf, int len)
{
    i2c_start(qts, addr, reg_len, 1 << 9);
    for (int i = 0; i < reg_len; i++) {
        g_assert_cmphex(qtest_readl(qts, I2C0 + 0x24) & 0x12, ==, 0x10);
        qtest_writel(qts, I2C0 + 0x9c, reg[i]);
    }
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0x24) & 0x1006, ==, 0x0004);

    i2c_start(qts, addr, len, 0);
    for (int i = 0; i < len; i++) {
        g_assert_cmphex(qtest_readl(qts, I2C0 + 0x24) & 0x0a, ==, 0x08);
        buf[i] = qtest_readl(qts, I2C0 + 0x9c);
    }
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0x24) & 0x100e, ==, 0x0004);
}

static void test_i2c(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint8_t zero[2] = { 0, 0 };
    uint8_t buf[12];

    /* the board's name in its EEPROM */
    i2c_read(qts, 0x50, zero, 2, buf, 12);
    g_assert_cmpmem(buf, 12, "\xaa\x55\x33\xee" "A335BNLT", 12);

    /* the power management chip, and the power button */
    i2c_read(qts, 0x24, zero, 1, buf, 1);
    g_assert_cmphex(buf[0], ==, 0xe2);
    qtest_writel(qts, INTC_MIR_CLEAR(7), 1 << 7);
    qtest_qmp_assert_success(qts, "{'execute': 'system_powerdown'}");
    while (qtest_readl(qts, INTC_SIR_IRQ) != 7) {
        qtest_clock_step(qts, 1000);
    }
    i2c_read(qts, 0x24, (const uint8_t[]) { 2 }, 1, buf, 1);
    g_assert_cmphex(buf[0] & 0x0f, ==, 0x04);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);

    /* nothing at this address */
    i2c_start(qts, 0x54, 1, 1 << 9);
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0x24) & 0x1012, ==, 0x0002);
    qtest_quit(qts);
}

/* Linux and MINIX turn the board off like this. */
static void test_power_off(void)
{
    QTestState *qts = qtest_init(MACHINE RTC_TIME);

    i2c_start(qts, 0x24, 2, 1 << 9);
    qtest_writel(qts, I2C0 + 0x9c, 0x0a);           /* STATUS: OFF */
    qtest_writel(qts, I2C0 + 0x9c, 0x80);

    rtc_unlock(qts);
    for (int i = 0; i < 6; i++) {                   /* alarm in 3 seconds */
        qtest_writel(qts, RTC + 0x80 + i * 4, qtest_readl(qts, RTC + i * 4) +
                     (i == 0 ? 3 : 0));
    }
    qtest_writel(qts, RTC + 0x48, 0x10);
    qtest_writel(qts, RTC + 0x98, 1 << 16);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x44) & 0x80, ==, 0);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    qtest_qmp_eventwait(qts, "SHUTDOWN");
    qtest_quit(qts);
}

static void mmc_command(QTestState *qts, int cmd, uint32_t arg, int flags)
{
    qtest_writel(qts, MMC0 + 0x230, 0xffffffff);
    qtest_writel(qts, MMC0 + 0x208, arg);
    qtest_writel(qts, MMC0 + 0x20c, cmd << 24 | flags << 16);
    g_assert_cmphex(qtest_readl(qts, MMC0 + 0x230) & 0xffff0001, ==, 1);
}

static uint8_t crc7(const uint8_t *data, int len)
{
    uint8_t crc = 0;

    while (len--) {
        uint8_t d = *data++;

        for (int i = 0; i < 8; i++, d <<= 1) {
            crc <<= 1;
            if ((d ^ crc) & 0x80) {
                crc ^= 0x09;
            }
        }
    }
    return crc & 0x7f;
}

/* A 136-bit response is there with all its 128 bits. */
static void test_mmc(void)
{
    g_autofree char *img = NULL;
    uint8_t cid[16];
    QTestState *qts;
    int fd = g_file_open_tmp("qtest.XXXXXX", &img, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 64 * 1024 * 1024), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE "-drive if=sd,format=raw,file=%s", img);

    qtest_writel(qts, MMC0 + 0x228, 0x0c00);        /* power on, 3.0 V */
    qtest_writel(qts, MMC0 + 0x22c, 0x0005);        /* clock on */
    qtest_writel(qts, MMC0 + 0x234, 0xffffffff);
    mmc_command(qts, 0, 0, 0x00);
    mmc_command(qts, 8, 0x1aa, 0x1a);
    g_assert_cmphex(qtest_readl(qts, MMC0 + 0x210) & 0xfff, ==, 0x1aa);
    do {
        mmc_command(qts, 55, 0, 0x1a);
        mmc_command(qts, 41, 0x40ff8000, 0x02);
        qtest_clock_step(qts, 10 * 1000 * 1000);
    } while (!(qtest_readl(qts, MMC0 + 0x210) & (1u << 31)));
    mmc_command(qts, 2, 0, 0x09);

    for (int i = 0; i < 4; i++) {
        stl_be_p(cid + i * 4, qtest_readl(qts, MMC0 + 0x21c - i * 4));
    }
    g_assert_cmpmem(cid + 3, 5, "QEMU!", 5);
    g_assert_cmphex(cid[15], ==, crc7(cid, 15) << 1 | 1);
    qtest_quit(qts);
    unlink(img);
}

static void test_cpsw(void)
{
    uint8_t out[64], in[64], got[256];
    uint32_t be_len;
    int sv[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    qts = qtest_initf("-machine beaglebone-black "
                      "-nic socket,fd=%d,mac=52:54:00:12:34:56", sv[1]);

    /* the MAC address is in the control module */
    g_assert_cmphex(qtest_readl(qts, 0x44e10634), ==, 0x12005452);
    g_assert_cmphex(qtest_readl(qts, 0x44e10630), ==, 0x5634);

    /* the PHY answers at address 0 only */
    qtest_writel(qts, CPSW + 0x1080, 1u << 31 | 2 << 21);
    g_assert_cmphex(qtest_readl(qts, CPSW + 0x1080) & 0xa000ffff, ==,
                    0x20000007);
    qtest_writel(qts, CPSW + 0x1080, 1u << 31 | 2 << 21 | 1 << 16);
    g_assert_cmphex(qtest_readl(qts, CPSW + 0x1080) & 0xa0000000, ==, 0);

    qtest_writel(qts, INTC_MIR_CLEAR(41), 3 << 9);
    qtest_writel(qts, CPSW + 0x888, 1);
    qtest_writel(qts, CPSW + 0x8a8, 1);
    qtest_writel(qts, CPSW + 0x1214, 1);
    qtest_writel(qts, CPSW + 0x1218, 1);
    qtest_writel(qts, CPSW + 0x804, 1);
    qtest_writel(qts, CPSW + 0x814, 1);

    /* send a packet from two buffers */
    for (int i = 0; i < 64; i++) {
        out[i] = i;
        in[i] = 255 - i;
    }
    qtest_memwrite(qts, RAM + 0x1000, out, 20);
    qtest_memwrite(qts, RAM + 0x2000, out + 20, 44);
    qtest_writel(qts, CPPI + 0x1000, CPPI + 0x1010);
    qtest_writel(qts, CPPI + 0x1004, RAM + 0x1000);
    qtest_writel(qts, CPPI + 0x1008, 20);
    qtest_writel(qts, CPPI + 0x100c, 5u << 29 | 64);
    qtest_writel(qts, CPPI + 0x1010, 0);
    qtest_writel(qts, CPPI + 0x1014, RAM + 0x2000);
    qtest_writel(qts, CPPI + 0x1018, 44);
    qtest_writel(qts, CPPI + 0x101c, 1u << 30 | 1u << 29);
    qtest_writel(qts, CPSW + 0xa00, CPPI + 0x1000);

    g_assert_cmpint(recv(sv[0], &be_len, 4, MSG_WAITALL), ==, 4);
    g_assert_cmpint(ntohl(be_len), ==, 64);
    g_assert_cmpint(recv(sv[0], got, 64, MSG_WAITALL), ==, 64);
    g_assert_cmpmem(got, 64, out, 64);
    g_assert_cmphex(qtest_readl(qts, CPPI + 0x100c) >> 29 & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, CPPI + 0x101c) >> 28 & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, 42);
    g_assert_cmphex(qtest_readl(qts, CPSW + 0xa40), ==, CPPI + 0x1010);
    qtest_writel(qts, CPSW + 0xa40, CPPI + 0x1010);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);

    /* a packet that waits for a buffer */
    be_len = htonl(64);
    g_assert_cmpint(send(sv[0], &be_len, 4, 0), ==, 4);
    g_assert_cmpint(send(sv[0], in, 64, 0), ==, 64);
    qtest_writel(qts, CPPI + 0, 0);
    qtest_writel(qts, CPPI + 4, RAM + 0x3000);
    qtest_writel(qts, CPPI + 8, 1536);
    qtest_writel(qts, CPPI + 12, 1u << 29);
    qtest_writel(qts, CPSW + 0xa20, CPPI);
    while (qtest_readl(qts, INTC_SIR_IRQ) != 41) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readl(qts, CPPI + 12) & 0xf00007ff, ==,
                    0xd0000000 | 68);
    qtest_memread(qts, RAM + 0x3000, got, 64);
    g_assert_cmpmem(got, 64, in, 64);
    g_assert_cmphex(qtest_readl(qts, CPSW + 0xa20), ==, 0);
    qtest_writel(qts, CPSW + 0xa60, CPPI);
    g_assert_cmphex(qtest_readl(qts, INTC_SIR_IRQ), ==, SPURIOUS);

    qtest_quit(qts);
    close(sv[0]);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/am335x/intc", test_intc);
    qtest_add_func("/am335x/timer", test_timer);
    qtest_add_func("/am335x/timer-1ms", test_timer_1ms);
    qtest_add_func("/am335x/uart", test_uart);
    qtest_add_func("/am335x/rtc", test_rtc);
    qtest_add_func("/am335x/i2c", test_i2c);
    qtest_add_func("/am335x/power-off", test_power_off);
    qtest_add_func("/am335x/mmc", test_mmc);
    qtest_add_func("/am335x/cpsw", test_cpsw);
    return g_test_run();
}
