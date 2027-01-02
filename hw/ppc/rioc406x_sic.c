/*
 * CES SIC 6351 system interrupt controller for the RIOC 406x
 *
 * The register interface is an 8-bit interface on a 32-bit PCI bus.  The
 * implemented registers therefore occupy the low byte of each aligned word.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/ppc/rioc406x.h"
#include "qom/object.h"

#define SIC_CSR          0x000
#define SIC_SSR0         0x020
#define SIC_CLR0         0x038
#define SIC_CLR1         0x03c
#define SIC_ICR_BASE     0x100
#define SIC_ICR_END      0x1fc
#define SIC_VECTOR_BASE  0x300
#define SIC_VECTOR_END   0x3fc

#define ICR_ENABLE       0x80
#define ICR_EDGE         0x20
#define ICR_POLARITY     0x10
#define ICR_CPU          0x08
#define ICR_LEVEL        0x07

typedef struct RiocSicSourceDesc {
    uint8_t act;
    uint16_t icr;
    uint8_t ssr;
    uint8_t bit;
    uint8_t fixed_mask;
    uint8_t fixed_value;
} RiocSicSourceDesc;

/*
 * ACT values and register offsets are from sections 6.2.2 and 6.3 of the
 * RIOC 406x manual.  The unassigned ACT holes are deliberately left alone.
 */
static const RiocSicSourceDesc source_desc[RIOC_SIC_SOURCE_COUNT] = {
    [RIOC_SIC_FIFO0_EMPTY] = { 0x01, 0x120, 0, 0, 0x28, 0x00 },
    [RIOC_SIC_FIFO1_EMPTY] = { 0x02, 0x124, 0, 1, 0x28, 0x00 },
    [RIOC_SIC_FIFO2_EMPTY] = { 0x03, 0x128, 0, 2, 0x28, 0x00 },
    [RIOC_SIC_FIFO3_EMPTY] = { 0x04, 0x12c, 0, 3, 0x28, 0x00 },
    [RIOC_SIC_FIFO4_EMPTY] = { 0x05, 0x130, 0, 4, 0x28, 0x00 },
    [RIOC_SIC_FIFO5_EMPTY] = { 0x06, 0x134, 0, 5, 0x28, 0x00 },
    [RIOC_SIC_FIFO6_EMPTY] = { 0x07, 0x138, 0, 6, 0x28, 0x00 },
    [RIOC_SIC_FIFO7_EMPTY] = { 0x08, 0x13c, 0, 7, 0x28, 0x00 },
    [RIOC_SIC_FIFO0_FULL] = { 0x09, 0x140, 1, 0, 0x18, 0x10 },
    [RIOC_SIC_FIFO1_FULL] = { 0x0a, 0x144, 1, 1, 0x18, 0x10 },
    [RIOC_SIC_FIFO2_FULL] = { 0x0b, 0x148, 1, 2, 0x18, 0x10 },
    [RIOC_SIC_FIFO3_FULL] = { 0x0c, 0x14c, 1, 3, 0x18, 0x10 },
    [RIOC_SIC_FIFO4_FULL] = { 0x0d, 0x150, 1, 4, 0x18, 0x10 },
    [RIOC_SIC_FIFO5_FULL] = { 0x0e, 0x154, 1, 5, 0x18, 0x10 },
    [RIOC_SIC_FIFO6_FULL] = { 0x0f, 0x158, 1, 6, 0x18, 0x10 },
    [RIOC_SIC_FIFO7_FULL] = { 0x10, 0x15c, 1, 7, 0x18, 0x10 },
    [RIOC_SIC_LAN] = { 0x11, 0x190, 2, 0, 0x38, 0x00 },
    [RIOC_SIC_PMC2] = { 0x12, 0x18c, 2, 1, 0x38, 0x00 },
    [RIOC_SIC_PCIEXT0] = { 0x13, 0x17c, 3, 1, 0x38, 0x00 },
    [RIOC_SIC_SERIAL1] = { 0x14, 0x1a0, 2, 3, 0x38, 0x00 },
    [RIOC_SIC_SERIAL0] = { 0x15, 0x19c, 2, 4, 0x38, 0x00 },
    [RIOC_SIC_ZCIO] = { 0x16, 0x198, 2, 5, 0x38, 0x00 },
    [RIOC_SIC_MASABO] = { 0x17, 0x178, 2, 6, 0x38, 0x00 },
    [RIOC_SIC_PLX_INTO] = { 0x18, 0x174, 2, 7, 0x38, 0x00 },
    [RIOC_SIC_PCIEXT1] = { 0x19, 0x194, 2, 2, 0x38, 0x00 },
    [RIOC_SIC_CPCI_ENUM] = { 0x1a, 0x180, 4, 3, 0x38, 0x00 },
    [RIOC_SIC_INT_A] = { 0x1b, 0x100, 3, 2, 0x38, 0x00 },
    [RIOC_SIC_INT_B] = { 0x1c, 0x104, 3, 3, 0x38, 0x00 },
    [RIOC_SIC_INT_C] = { 0x1d, 0x108, 3, 4, 0x38, 0x00 },
    [RIOC_SIC_INT_D] = { 0x1e, 0x10c, 3, 5, 0x38, 0x00 },
    [RIOC_SIC_CPCI_DEG] = { 0x1f, 0x11c, 4, 4, 0x38, 0x00 },
    [RIOC_SIC_CPCI_FAL] = { 0x20, 0x164, 4, 6, 0x38, 0x00 },
    [RIOC_SIC_PCI_SERR] = { 0x22, 0x188, 4, 1, 0x38, 0x20 },
    [RIOC_SIC_PLX_SERR] = { 0x23, 0x184, 4, 2, 0x38, 0x00 },
    [RIOC_SIC_PMC1] = { 0x26, 0x170, 4, 5, 0x38, 0x00 },
    [RIOC_SIC_RTC] = { 0x28, 0x16c, 4, 7, 0x3f, 0x37 },
};

static const uint8_t ssr_mask[] = { 0xff, 0xff, 0xff, 0x3e, 0xfe };

static const RiocSicSourceDesc *sic_desc_for_icr(uint16_t offset)
{
    int i;

    for (i = 0; i < RIOC_SIC_SOURCE_COUNT; i++) {
        if (source_desc[i].icr == offset) {
            return &source_desc[i];
        }
    }
    return NULL;
}

static uint8_t sic_icr(const RiocSicState *s, int source)
{
    const RiocSicSourceDesc *d = &source_desc[source];

    return s->storage[d->icr >> 2] & 0xff;
}

static bool sic_physical_asserted(const RiocSicState *s, int source, int level)
{
    uint8_t icr = sic_icr(s, source);

    return (icr & ICR_POLARITY) ? !!level : !level;
}

static bool sic_source_active(const RiocSicState *s, int source)
{
    uint8_t icr = sic_icr(s, source);

    if (icr & ICR_EDGE) {
        return s->latched[source];
    }
    return sic_physical_asserted(s, source, s->input[source]);
}

static bool sic_candidate(const RiocSicState *s, int source)
{
    uint8_t icr = sic_icr(s, source);
    uint8_t level = icr & ICR_LEVEL;

    return (icr & ICR_ENABLE) && level && level > s->mask_level &&
           sic_source_active(s, source);
}

static void sic_update_irq(RiocSicState *s)
{
    bool intent = false;
    bool nmi = false;
    int i;

    for (i = 0; i < RIOC_SIC_SOURCE_COUNT; i++) {
        uint8_t level;

        if (!sic_candidate(s, i)) {
            continue;
        }
        level = sic_icr(s, i) & ICR_LEVEL;
        if (level >= 6) {
            nmi = true;
        } else {
            intent = true;
        }
    }
    if (s->output[RIOC_SIC_IRQ_INT]) {
        qemu_set_irq(s->output[RIOC_SIC_IRQ_INT], intent);
    }
    if (s->output[RIOC_SIC_IRQ_NMI]) {
        qemu_set_irq(s->output[RIOC_SIC_IRQ_NMI], nmi);
    }
}

void rioc_sic_set_input(RiocSicState *s, enum RiocSicSource source, int level)
{
    bool old_asserted;
    bool new_asserted;
    uint8_t icr;

    if (source < 0 || source >= RIOC_SIC_SOURCE_COUNT) {
        return;
    }
    old_asserted = sic_physical_asserted(s, source, s->input[source]);
    s->input[source] = !!level;
    new_asserted = sic_physical_asserted(s, source, s->input[source]);
    icr = sic_icr(s, source);

    if ((icr & ICR_EDGE) && !old_asserted && new_asserted) {
        s->latched[source] = true;
    }
    sic_update_irq(s);
}

void rioc_sic_set_mask(RiocSicState *s, uint8_t level, bool update_on_iack)
{
    s->mask_level = level & ICR_LEVEL;
    s->update_mask_on_iack = update_on_iack;
    sic_update_irq(s);
}

static int sic_best_source(RiocSicState *s)
{
    int best = -1;
    int i;

    for (i = 0; i < RIOC_SIC_SOURCE_COUNT; i++) {
        uint8_t level;

        if (!sic_candidate(s, i)) {
            continue;
        }
        level = sic_icr(s, i) & ICR_LEVEL;
        if (best < 0 || level > (sic_icr(s, best) & ICR_LEVEL) ||
            (level == (sic_icr(s, best) & ICR_LEVEL) &&
             source_desc[i].act < source_desc[best].act)) {
            best = i;
        }
    }
    return best;
}

uint8_t rioc_sic_iack(RiocSicState *s)
{
    int best = sic_best_source(s);
    uint8_t vector;

    if (best < 0) {
        s->csr = 0;
        return s->storage[SIC_VECTOR_BASE >> 2] & 0xff;
    }

    s->csr = source_desc[best].act;
    if (sic_icr(s, best) & ICR_EDGE) {
        s->latched[best] = false;
    }
    if (s->update_mask_on_iack) {
        s->mask_level = sic_icr(s, best) & ICR_LEVEL;
    }
    vector = s->storage[(SIC_VECTOR_BASE + source_desc[best].act * 4) >> 2] &
             0xff;
    sic_update_irq(s);
    return vector;
}

static uint32_t sic_status_word(const RiocSicState *s, unsigned ssr)
{
    uint32_t val = 0;
    int i;

    if (ssr >= ARRAY_SIZE(ssr_mask)) {
        return 0;
    }
    for (i = 0; i < RIOC_SIC_SOURCE_COUNT; i++) {
        if (source_desc[i].ssr == ssr && !sic_source_active(s, i)) {
            val |= 1U << source_desc[i].bit;
        }
    }
    return val & ssr_mask[ssr];
}

static uint32_t sic_read_word(RiocSicState *s, hwaddr offset)
{
    const RiocSicSourceDesc *d;

    if (offset == SIC_CSR) {
        return s->csr;
    }
    if (offset >= SIC_SSR0 && offset <= 0x30 && !(offset & 3)) {
        return sic_status_word(s, (offset - SIC_SSR0) >> 2);
    }
    if (offset == SIC_CLR0 || offset == SIC_CLR1) {
        return 0;
    }
    if (offset >= SIC_ICR_BASE && offset <= SIC_ICR_END && !(offset & 3)) {
        d = sic_desc_for_icr(offset);
        if (d) {
            return sic_icr(s, d - source_desc);
        }
    }
    if (offset >= SIC_VECTOR_BASE && offset <= SIC_VECTOR_END &&
        !(offset & 3)) {
        return s->storage[offset >> 2] & 0xff;
    }
    return s->storage[offset >> 2];
}

static void sic_write_word(RiocSicState *s, hwaddr offset, uint32_t val)
{
    const RiocSicSourceDesc *d;
    int i;

    if (offset == SIC_CSR) {
        s->csr = val & 0x3f;
        s->storage[offset >> 2] = s->csr;
        return;
    }
    if (offset >= SIC_SSR0 && offset <= 0x30 && !(offset & 3)) {
        return; /* source status is read-only */
    }
    if (offset == SIC_CLR0) {
        for (i = 0; i < 8; i++) {
            if (val & (1U << i)) {
                s->latched[RIOC_SIC_FIFO0_FULL + i] = false;
            }
        }
        sic_update_irq(s);
        return;
    }
    if (offset == SIC_CLR1) {
        if (val & 0x80) {
            s->latched[RIOC_SIC_PCI_SERR] = false;
        }
        if (val & 0x04) {
            s->latched[RIOC_SIC_PMC1] = false;
        }
        sic_update_irq(s);
        return;
    }
    if (offset >= SIC_ICR_BASE && offset <= SIC_ICR_END && !(offset & 3)) {
        d = sic_desc_for_icr(offset);
        if (d) {
            int source = d - source_desc;
            uint8_t old = sic_icr(s, source);
            uint8_t writable = 0xff & ~d->fixed_mask & ~0x40;
            uint8_t new = (old & ~writable) | (val & writable) |
                          d->fixed_value;

            s->storage[offset >> 2] = new;
            if ((new & ICR_EDGE) &&
                sic_physical_asserted(s, source, s->input[source])) {
                s->latched[source] = true;
            }
            sic_update_irq(s);
            return;
        }
    }
    if (offset >= SIC_VECTOR_BASE && offset <= SIC_VECTOR_END &&
        !(offset & 3)) {
        s->storage[offset >> 2] = val & 0xff;
        return;
    }
    s->storage[offset >> 2] = val;
}

static uint64_t sic_read(void *opaque, hwaddr addr, unsigned size)
{
    RiocSicState *s = opaque;
    uint32_t word = sic_read_word(s, addr & ~3);
    unsigned shift = (addr & 3) * 8;
    uint64_t mask = size == 4 ? 0xffffffffU : MAKE_64BIT_MASK(0, size * 8);

    return (word >> shift) & mask;
}

static void sic_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    RiocSicState *s = opaque;
    hwaddr aligned = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = size == 4 ? 0xffffffffU : MAKE_64BIT_MASK(0, size * 8);
    uint32_t old = sic_read_word(s, aligned);
    uint32_t new = (old & ~(mask << shift)) |
                   (((uint32_t)val & mask) << shift);

    sic_write_word(s, aligned, new);
}

static const MemoryRegionOps sic_ops = {
    .read = sic_read,
    .write = sic_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static uint64_t sic_iack_read(void *opaque, hwaddr addr, unsigned size)
{
    RiocSicState *s = opaque;

    return rioc_sic_iack(s) & (size == 4 ? 0xff : MAKE_64BIT_MASK(0, size * 8));
}

static void sic_iack_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    qemu_log_mask(LOG_GUEST_ERROR, "rioc406x: SIC IACK port is read-only\n");
}

static const MemoryRegionOps sic_iack_ops = {
    .read = sic_iack_read,
    .write = sic_iack_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 4,
    .impl.max_access_size = 4,
};

static void rioc_sic_input_handler(void *opaque, int pin, int level)
{
    rioc_sic_set_input(RIOC_SIC(opaque), pin, level);
}

static void rioc_sic_reset(DeviceState *dev)
{
    RiocSicState *s = RIOC_SIC(dev);
    int i;

    memset(s->storage, 0, sizeof(s->storage));
    memset(s->input, 0, sizeof(s->input));
    memset(s->latched, 0, sizeof(s->latched));
    s->csr = 0x3f;
    s->mask_level = 0;
    s->update_mask_on_iack = false;

    for (i = 0; i < RIOC_SIC_SOURCE_COUNT; i++) {
        const RiocSicSourceDesc *d = &source_desc[i];
        bool active_high = d->fixed_value & ICR_POLARITY;

        s->storage[d->icr >> 2] = d->fixed_value;
        s->storage[(SIC_VECTOR_BASE + d->act * 4) >> 2] = d->act;
        /* Active-low inputs idle high; active-high inputs idle low. */
        s->input[i] = active_high ? 0 : 1;
        if (i <= RIOC_SIC_FIFO7_EMPTY) {
            /* All message FIFOs start empty. */
            s->input[i] = active_high ? 1 : 0;
        }
    }
    s->storage[SIC_CSR >> 2] = s->csr;
    sic_update_irq(s);
}

static void rioc_sic_realize(DeviceState *dev, Error **errp)
{
    RiocSicState *s = RIOC_SIC(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    qdev_init_gpio_in(dev, rioc_sic_input_handler, RIOC_SIC_SOURCE_COUNT);
    qdev_init_gpio_out(dev, s->output, ARRAY_SIZE(s->output));
    sysbus_init_mmio(sbd, &s->iack);
    sysbus_init_mmio(sbd, &s->regs);
}

static void rioc_sic_instance_init(Object *obj)
{
    RiocSicState *s = RIOC_SIC(obj);

    memory_region_init_io(&s->iack, obj, &sic_iack_ops, s,
                          "rioc-sic-iack", 0x400);
    memory_region_init_io(&s->regs, obj, &sic_ops, s,
                          "rioc-sic-regs", 0x400);
}

static void rioc_sic_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = rioc_sic_realize;
    device_class_set_legacy_reset(dc, rioc_sic_reset);
}

static const TypeInfo rioc_sic_types[] = {
    {
        .name = TYPE_RIOC406X_SIC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RiocSicState),
        .instance_init = rioc_sic_instance_init,
        .class_init = rioc_sic_class_init,
    },
};

DEFINE_TYPES(rioc_sic_types)
