/*
 * AMD Am79C900 ILACC Ethernet controller
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The 32 bit successor of the LANCE. The PCnet chips have its descriptors as
 * software style 1, so the PCnet core does the work.
 *
 * The chip is on a big endian bus: the words of the init block and the
 * descriptors are big endian, and the data of the packets is in memory order.
 * That is so with BSWP in CSR3 set, as the manual of the AViiON wants it, and
 * also with it clear, as the PROM and DG/UX leave it. The data port is at 0,
 * the address port at 4, both in the lower half of the word.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/net/ilacc.h"
#include "migration/vmstate.h"
#include "net/net.h"
#include "pcnet.h"
#include "system/address-spaces.h"
#include "system/dma.h"

#define SWS_ILACC       0x0101          /* SSIZE32, software style 1 */
#define RAP_MASK        0x3f
#define CSR3_BSWP       0x0004

struct IlaccState {
    SysBusDevice parent_obj;

    PCNetState core;
};

static void ilacc_swap_words(uint8_t *buf, int len)
{
    for (int i = 0; i + 4 <= len; i += 4) {
        stl_be_p(buf + i, ldl_le_p(buf + i));
    }
}

/* The core has the packets in memory order only with BSWP set */
static void ilacc_set_bswp(IlaccState *s)
{
    s->core.csr[3] |= CSR3_BSWP;
}

static bool ilacc_dma_read(void *opaque, hwaddr addr, uint8_t *buf, int len,
                           int do_bswap)
{
    MemTxResult r = dma_memory_read(&address_space_memory, addr, buf, len,
                                    MEMTXATTRS_UNSPECIFIED);

    if (!do_bswap) {
        ilacc_swap_words(buf, len);
    }
    return r == MEMTX_OK;
}

static bool ilacc_dma_write(void *opaque, hwaddr addr, uint8_t *buf, int len,
                            int do_bswap)
{
    if (!do_bswap) {
        ilacc_swap_words(buf, len);
    }
    return dma_memory_write(&address_space_memory, addr, buf, len,
                            MEMTXATTRS_UNSPECIFIED) == MEMTX_OK;
}

static uint64_t ilacc_read(void *opaque, hwaddr addr, unsigned size)
{
    IlaccState *s = opaque;
    uint32_t val = pcnet_ioport_readw(&s->core, addr & 4 ? 2 : 0) & 0xffff;

    return extract32(val, (4 - size - (addr & 3)) * 8, size * 8);
}

static void ilacc_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    IlaccState *s = opaque;

    val <<= (4 - size - (addr & 3)) * 8;
    if (addr & 4) {
        pcnet_ioport_writew(&s->core, 2, val & RAP_MASK);
    } else {
        pcnet_ioport_writew(&s->core, 0, val & 0xffff);
        ilacc_set_bswp(s);
    }
}

static const MemoryRegionOps ilacc_ops = {
    .read = ilacc_read,
    .write = ilacc_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static NetClientInfo net_ilacc_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .receive = pcnet_receive,
    .link_status_changed = pcnet_set_link_status,
};

static void ilacc_reset_hold(Object *obj, ResetType type)
{
    IlaccState *s = ILACC(obj);

    pcnet_h_reset(&s->core);
    s->core.bcr[BCR_SWS] = SWS_ILACC;
    ilacc_set_bswp(s);
}

static void ilacc_realize(DeviceState *dev, Error **errp)
{
    IlaccState *s = ILACC(dev);

    s->core.phys_mem_read = ilacc_dma_read;
    s->core.phys_mem_write = ilacc_dma_write;
    s->core.dma_opaque = dev;
    s->core.lance_loop = true;
    qemu_macaddr_default_if_unset(&s->core.conf.macaddr);
    pcnet_common_init(dev, &s->core, &net_ilacc_info);
}

const uint8_t *ilacc_mac(IlaccState *s)
{
    return s->core.conf.macaddr.a;
}

static void ilacc_init(Object *obj)
{
    IlaccState *s = ILACC(obj);

    memory_region_init_io(&s->core.mmio, obj, &ilacc_ops, s, TYPE_ILACC, 8);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->core.mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->core.irq);
}

static const VMStateDescription vmstate_ilacc = {
    .name = TYPE_ILACC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(core, IlaccState, 0, vmstate_pcnet, PCNetState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ilacc_properties[] = {
    DEFINE_NIC_PROPERTIES(IlaccState, core.conf),
};

static void ilacc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AMD Am79C900 ILACC Ethernet";
    dc->realize = ilacc_realize;
    dc->vmsd = &vmstate_ilacc;
    dc->user_creatable = false;
    device_class_set_props(dc, ilacc_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    RESETTABLE_CLASS(klass)->phases.hold = ilacc_reset_hold;
}

static const TypeInfo ilacc_types[] = {
    {
        .name = TYPE_ILACC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(IlaccState),
        .instance_init = ilacc_init,
        .class_init = ilacc_class_init,
    },
};

DEFINE_TYPES(ilacc_types)
