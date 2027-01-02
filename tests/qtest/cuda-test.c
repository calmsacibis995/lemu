/*
 * QTest for the Cuda, the Power Macs' keyboard controller (-M g3beige)
 *
 * The Cuda polls the ADB keyboard and offers what it got as a packet, which
 * the CPU reads byte by byte through the VIA's shift register. A busy CPU can
 * take longer for that than the time between two polls: the next key must
 * wait then, and not replace the packet.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "hw/pci/pci_regs.h"
#include "qobject/qdict.h"

#define PCI_ADDR        0xfec00000      /* Grackle */
#define PCI_DATA        0xfee00000
#define MACIO_DEVFN     (16 << 3)
#define MACIO_BAR       0x80000000
#define VIA(r)          (MACIO_BAR + 0x16000 + (r) * 0x200)

#define VIA_B           0
#define VIA_DIRB        2
#define VIA_SR          10
#define VIA_ACR         11
#define TREQ            0x08            /* these three are active low */
#define TACK            0x10
#define TIP             0x20
#define SR_EXT          0x0c
#define SR_OUT          0x10

#define ADB_PACKET      0
#define CUDA_PACKET     1
#define CUDA_AUTOPOLL   1

#define MS              (1000 * 1000)

static void key(QTestState *qts, const char *code, bool down)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'key', 'data': { 'down': %i, 'key': {"
        "    'type': 'qcode', 'data': %s } } } ] } }", down, code);
}

static void pci_write(QTestState *qts, int reg, uint32_t val)
{
    qtest_writel(qts, PCI_ADDR, bswap32(0x80000000 | MACIO_DEVFN << 8 | reg));
    qtest_writel(qts, PCI_DATA, bswap32(val));
}

static void toggle(QTestState *qts, uint8_t bits)
{
    qtest_writeb(qts, VIA(VIA_B), qtest_readb(qts, VIA(VIA_B)) ^ bits);
    qtest_clock_step(qts, MS / 10);
}

static void idle(QTestState *qts)
{
    qtest_writeb(qts, VIA(VIA_B), TIP | TACK);
    qtest_clock_step(qts, MS / 10);
}

static bool packet_waits(QTestState *qts)
{
    return !(qtest_readb(qts, VIA(VIA_B)) & TREQ);
}

/* read bytes first to last of a packet; idle() ends it */
static void read_bytes(QTestState *qts, uint8_t *buf, int first, int last)
{
    int i;

    qtest_writeb(qts, VIA(VIA_ACR), SR_EXT);
    for (i = first; i <= last; i++) {
        toggle(qts, i ? TACK : TIP);
        buf[i] = qtest_readb(qts, VIA(VIA_SR));
    }
}

static void send_packet(QTestState *qts, const uint8_t *buf, int len)
{
    int i;

    qtest_writeb(qts, VIA(VIA_ACR), SR_EXT | SR_OUT);
    for (i = 0; i < len; i++) {
        qtest_writeb(qts, VIA(VIA_SR), buf[i]);
        toggle(qts, i ? TACK : TIP);
    }
    idle(qts);
}

static QTestState *start(void)
{
    static const uint8_t autopoll[] = { CUDA_PACKET, CUDA_AUTOPOLL, 1 };
    QTestState *qts = qtest_init("-M g3beige -display none");
    uint8_t reply[3];

    pci_write(qts, PCI_BASE_ADDRESS_0, MACIO_BAR);
    pci_write(qts, PCI_COMMAND, PCI_COMMAND_MEMORY);
    qtest_writeb(qts, VIA(VIA_DIRB), TIP | TACK);
    idle(qts);
    send_packet(qts, autopoll, sizeof(autopoll));
    g_assert_true(packet_waits(qts));
    read_bytes(qts, reply, 0, 2);
    idle(qts);
    g_assert_cmphex(reply[0], ==, CUDA_PACKET);
    g_assert_cmphex(reply[1], ==, 0);
    g_assert_cmphex(reply[2], ==, CUDA_AUTOPOLL);
    g_assert_false(packet_waits(qts));
    return qts;
}

/* a whole packet for an ADB keycode */
static void assert_key(const uint8_t *p, uint8_t code)
{
    g_assert_cmphex(p[0], ==, ADB_PACKET);
    g_assert_cmphex(p[1], ==, 0x40);    /* polled */
    g_assert_cmphex(p[2], ==, 0x2c);    /* talk register 0 of the keyboard */
    g_assert_cmphex(p[3], ==, code);
    g_assert_cmphex(p[4], ==, 0xff);
}

static void next_key(QTestState *qts, uint8_t code)
{
    uint8_t p[5];

    qtest_clock_step(qts, 30 * MS);
    g_assert_true(packet_waits(qts));
    read_bytes(qts, p, 0, 4);
    idle(qts);
    assert_key(p, code);
}

/* the keyboard has more while the CPU is in the middle of a packet */
static void test_slow_read(void)
{
    QTestState *qts = start();
    uint8_t p[5];

    key(qts, "l", true);
    key(qts, "l", false);
    key(qts, "shift", false);
    qtest_clock_step(qts, 30 * MS);
    g_assert_true(packet_waits(qts));
    read_bytes(qts, p, 0, 2);
    qtest_clock_step(qts, 100 * MS);
    read_bytes(qts, p, 3, 4);
    idle(qts);
    assert_key(p, 0x25);
    next_key(qts, 0xa5);
    next_key(qts, 0xb8);
    qtest_clock_step(qts, 100 * MS);
    g_assert_false(packet_waits(qts));
    qtest_quit(qts);
}

/* the CPU comes late for the first packet */
static void test_late_read(void)
{
    QTestState *qts = start();

    key(qts, "l", true);
    key(qts, "l", false);
    qtest_clock_step(qts, 200 * MS);
    next_key(qts, 0x25);
    next_key(qts, 0xa5);
    qtest_clock_step(qts, 100 * MS);
    g_assert_false(packet_waits(qts));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/cuda/slow-read", test_slow_read);
    qtest_add_func("/cuda/late-read", test_late_read);
    return g_test_run();
}
