/*
 * NCR 53C700 SCSI I/O processor on a big endian system bus
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The model is that of the 53C710. The chip is little endian, and the board
 * swaps the bytes of the 32 bit bus: register N is at the byte address N, and
 * data goes to memory in order.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/scsi/ncr53c700.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"

static uint64_t ncr700_read(void *opaque, hwaddr addr, unsigned size)
{
    NCR700State *s = opaque;

    return ncr710_reg_read(&s->core, addr, 1);
}

static void ncr700_write(void *opaque, hwaddr addr, uint64_t val,
                         unsigned size)
{
    NCR700State *s = opaque;

    ncr710_reg_write(&s->core, addr, val, 1);
}

static const MemoryRegionOps ncr700_ops = {
    .read = ncr700_read,
    .write = ncr700_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 1,
};

static void ncr700_free_request(SCSIBus *bus, void *priv)
{
    g_free(priv);
}

static const struct SCSIBusInfo ncr700_scsi_info = {
    .tcq = true,
    .max_target = 7,
    .max_lun = 7,

    .transfer_data = ncr710_transfer_data,
    .complete = ncr710_command_complete,
    .cancel = ncr710_request_cancelled,
    .free_request = ncr700_free_request,
};

static void ncr700_reset_hold(Object *obj, ResetType type)
{
    NCR700State *s = NCR700(obj);

    ncr710_soft_reset(&s->core);
    s->core.dcntl = 0;
    s->core.dmode = 0;
}

static void ncr700_realize(DeviceState *dev, Error **errp)
{
    NCR700State *s = NCR700(dev);

    scsi_bus_init(&s->core.bus, sizeof(s->core.bus), dev, &ncr700_scsi_info);
    s->core.as = &address_space_memory;
    s->core.is_700 = true;
    s->core.scripts_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                         ncr710_scripts_timer_callback,
                                         &s->core);
}

static void ncr700_init(Object *obj)
{
    NCR700State *s = NCR700(obj);

    QTAILQ_INIT(&s->core.queue);
    memory_region_init_io(&s->mmio, obj, &ncr700_ops, s, TYPE_NCR700, 0x40);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->core.irq);
}

static const VMStateDescription vmstate_ncr700 = {
    .name = TYPE_NCR700,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(core, NCR700State, 1, vmstate_ncr710, NCR710State),
        VMSTATE_END_OF_LIST()
    }
};

static void ncr700_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "NCR 53C700 SCSI I/O processor";
    dc->realize = ncr700_realize;
    dc->vmsd = &vmstate_ncr700;
    dc->user_creatable = false;
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
    RESETTABLE_CLASS(klass)->phases.hold = ncr700_reset_hold;
}

static const TypeInfo ncr700_types[] = {
    {
        .name = TYPE_NCR700,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(NCR700State),
        .instance_init = ncr700_init,
        .class_init = ncr700_class_init,
    },
};

DEFINE_TYPES(ncr700_types)
