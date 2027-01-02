/*
 * Motorola MC68230 parallel interface/timer (PI/T)
 *
 * Copyright (c) 2026 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_MC68230_H
#define HW_MISC_MC68230_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_MC68230 "mc68230"
OBJECT_DECLARE_SIMPLE_TYPE(MC68230State, MC68230)

enum {
    MC68230_PORT_A,
    MC68230_PORT_B,
    MC68230_PORT_C,
    MC68230_PORTS,
};

/*
 * What is wired to the ports.  Any of these may be NULL.
 *
 * pins: the levels the outside drives on a port; only the bits of its inputs
 * count.  drive: the chip has changed the levels of its outputs; pins that
 * it does not drive are 1, as with pull-up resistors.
 *
 * The other four are the handshake of port B in mode 2, with the pins H1 and
 * H2 for a byte that goes out and H3 and H4 for one that comes in.
 */
typedef struct MC68230Ops {
    uint8_t (*pins)(void *opaque, int port);
    void (*drive)(void *opaque, int port, uint8_t levels);
    bool (*can_put)(void *opaque);
    void (*put)(void *opaque, uint8_t val);
    bool (*can_get)(void *opaque);
    uint8_t (*get)(void *opaque);
} MC68230Ops;

struct MC68230State {
    SysBusDevice parent_obj;

    qemu_irq port_irq, timer_irq;
    const MC68230Ops *ops;
    void *opaque;
    uint32_t clock_hz;

    uint8_t pgcr, psrr, pivr, pacr, pbcr;
    uint8_t ddr[MC68230_PORTS], data[MC68230_PORTS];
    uint8_t edges;          /* H1S to H4S where they follow an edge */
    bool h2;                /* the level of the H2 pin */

    uint8_t tcr, tivr;
    uint32_t preload;
    uint32_t count;         /* while the timer is stopped */
    int64_t start;          /* when the running timer had its preload */
    bool zero_detect;
    QEMUTimer *timer;
};

void mc68230_connect(MC68230State *s, const MC68230Ops *ops, void *opaque);
void mc68230_set_h2(MC68230State *s, bool level);

/* The 32 registers; boards put them on every second address */
uint8_t mc68230_read(MC68230State *s, unsigned reg);
void mc68230_write(MC68230State *s, unsigned reg, uint8_t val);

#endif
