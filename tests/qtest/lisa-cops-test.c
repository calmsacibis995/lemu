/*
 * QTest for the Lisa's keyboard processor, the COPS (-M lisa210)
 *
 * The COPS puts a byte on port A of the keyboard VIA and gives an edge on
 * CA1. XENIX reads the byte, which clears CA1's flag, and then clears the
 * flag once more. When an interrupt comes in between, the next byte is there
 * by then, and its flag goes unread: the COPS must tell the CPU again.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define IO_WIN          0x30000000      /* where the machine puts the I/O space */
#define KBD_VIA(r)      (IO_WIN + 0xdd81 + (r) * 2)
#define VIA_ORA         1       /* with the handshake on CA2 */
#define VIA_PCR         12
#define VIA_IFR         13
#define IFR_CA1         0x02
#define IFR_CA2         0x01

#define MS              (1000 * 1000)

static void key(QTestState *qts, const char *code, bool down)
{
    qtest_qmp_assert_success(qts,
        "{ 'execute': 'input-send-event', 'arguments': { 'events': ["
        "  { 'type': 'key', 'data': { 'down': %i, 'key': {"
        "    'type': 'qcode', 'data': %s } } } ] } }", down, code);
}

static bool byte_waits(QTestState *qts)
{
    return qtest_readb(qts, KBD_VIA(VIA_IFR)) & IFR_CA1;
}

/* XENIX's interrupt handler: read the byte, then clear the flags */
static uint8_t read_byte(QTestState *qts, int64_t between)
{
    uint8_t v = qtest_readb(qts, KBD_VIA(VIA_ORA));

    if (between) {
        qtest_clock_step(qts, between);
    }
    qtest_writeb(qts, KBD_VIA(VIA_IFR), IFR_CA1 | IFR_CA2);
    return v;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-M lisa210 -display none");

    /* CA1: positive edge, CA2: read handshake, as XENIX sets them */
    qtest_writeb(qts, KBD_VIA(VIA_PCR), 0x09);
    while (qtest_clock_step(qts, 5 * MS), byte_waits(qts)) {
        read_byte(qts, 0);
    }
    return qts;
}

/* each byte comes once, when nothing gets lost */
static void test_keys(void)
{
    QTestState *qts = start();
    uint8_t down;

    key(qts, "y", true);
    key(qts, "y", false);
    qtest_clock_step(qts, 1 * MS);
    g_assert_true(byte_waits(qts));
    /* it stays until the CPU reads it, however long that takes */
    qtest_clock_step(qts, 100 * MS);
    g_assert_true(byte_waits(qts));
    down = read_byte(qts, 0);
    g_assert_cmphex(down & 0x80, ==, 0x80);
    qtest_clock_step(qts, 1 * MS);
    g_assert_true(byte_waits(qts));
    g_assert_cmphex(read_byte(qts, 0), ==, down & 0x7f);
    qtest_clock_step(qts, 100 * MS);
    g_assert_false(byte_waits(qts));
    qtest_quit(qts);
}

/* the flag of the second byte is cleared with the first one's */
static void test_lost_flag(void)
{
    QTestState *qts = start();
    uint8_t down;

    key(qts, "y", true);
    key(qts, "y", false);
    qtest_clock_step(qts, 1 * MS);
    g_assert_true(byte_waits(qts));
    down = read_byte(qts, 1 * MS);
    g_assert_false(byte_waits(qts));
    /* the COPS still holds the second byte, and says so again */
    qtest_clock_step(qts, 30 * MS);
    g_assert_true(byte_waits(qts));
    g_assert_cmphex(read_byte(qts, 0), ==, down & 0x7f);
    qtest_clock_step(qts, 100 * MS);
    g_assert_false(byte_waits(qts));
    /* and the keyboard goes on */
    key(qts, "a", true);
    qtest_clock_step(qts, 1 * MS);
    g_assert_true(byte_waits(qts));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/lisa/cops/keys", test_keys);
    qtest_add_func("/lisa/cops/lost-flag", test_lost_flag);
    return g_test_run();
}
