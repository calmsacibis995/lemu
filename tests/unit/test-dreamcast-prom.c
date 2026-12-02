/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast-prom.h"

static void test_trapa_instruction_encoding(void)
{
    g_assert_cmphex(dreamcast_trapa_op(0), ==, 0xc300);
    g_assert_cmphex(dreamcast_trapa_op(1), ==, 0xc301);
    g_assert_cmphex(dreamcast_trapa_op(2), ==, 0xc302);
    g_assert_cmphex(dreamcast_trapa_op(12), ==, 0xc30c);
    g_assert_cmphex(dreamcast_trapa_op(17), ==, 0xc311);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dreamcast/prom/trapa-instruction",
                    test_trapa_instruction_encoding);
    return g_test_run();
}
