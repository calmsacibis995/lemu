/*
 * TI AM335x Ethernet subsystem (CPSW_3G)
 *
 * A switch with three ports: port 0 is the CPU, ports 1 and 2 have a
 * wire. Here port 1 is the network card, and port 2 has nothing on it.
 * The switch's address table (ALE) keeps what is written to it, but does
 * not filter: the CPU gets every packet, as in the ALE's bypass mode.
 *
 * The DMA engine (CPDMA) works on lists of 16-byte descriptors in the
 * switch's own memory (CPPI RAM). The MDIO block talks to the PHY, a
 * LAN8710A on the BeagleBone.
 * See the AM335x Technical Reference Manual (SPRUH73), chapter 14.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/am335x.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/net/lan9118_phy.h"
#include "migration/vmstate.h"
#include "net/eth.h"
#include "net/net.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "system/dma.h"

#define CPSW_SIZE           0x4000
#define CPSW_REGS           (0x1300 / 4)
#define CPPI_RAM            0x2000
#define CPPI_RAM_SIZE       0x2000
#define CPSW_CHANNELS       8
#define CPSW_MAX_PACKET     2048

/* CPSW_SS */
#define SS_ID_VER           0x0000
#define SS_SOFT_RESET       0x0008
/* CPDMA */
#define DMA_TX_IDVER        0x0800
#define DMA_TX_CONTROL      0x0804
#define DMA_TX_TEARDOWN     0x0808
#define DMA_RX_IDVER        0x0810
#define DMA_RX_CONTROL      0x0814
#define DMA_RX_TEARDOWN     0x0818
#define DMA_SOFT_RESET      0x081c
#define DMA_STATUS          0x0824
#define DMA_RX_OFFSET       0x0828
#define DMA_TX_STAT_RAW     0x0880
#define DMA_TX_STAT_MASKED  0x0884
#define DMA_TX_MASK_SET     0x0888
#define DMA_TX_MASK_CLEAR   0x088c
#define DMA_IN_VECTOR       0x0890
#define DMA_EOI_VECTOR      0x0894
#define DMA_RX_STAT_RAW     0x08a0
#define DMA_RX_STAT_MASKED  0x08a4
#define DMA_RX_MASK_SET     0x08a8
#define DMA_RX_MASK_CLEAR   0x08ac
/* statistics */
#define STATS               0x0900
#define STATS_SIZE          0x0090
#define STAT_RX_GOOD        0x0900
#define STAT_RX_BCAST       0x0904
#define STAT_RX_MCAST       0x0908
#define STAT_RX_OCTETS      0x0930
#define STAT_TX_GOOD        0x0934
#define STAT_TX_BCAST       0x0938
#define STAT_TX_MCAST       0x093c
#define STAT_TX_OCTETS      0x0964
/* DMA state */
#define TX_HDP              0x0a00
#define RX_HDP              0x0a20
#define TX_CP               0x0a40
#define RX_CP               0x0a60
/* ALE */
#define ALE_IDVER           0x0d00
#define ALE_TBLCTL          0x0d20
#define ALE_TBLW            0x0d34      /* three words */
#define ALE_ENTRIES         1024
/* the two wires */
#define SL1_SOFT_RESET      0x0d8c
#define SL2_SOFT_RESET      0x0dcc
/* MDIO */
#define MDIO_VER            0x1000
#define MDIO_CONTROL        0x1004
#define MDIO_CONTROL_IDLE       (1u << 31)
#define MDIO_ALIVE          0x1008
#define MDIO_LINK           0x100c
#define MDIO_ACCESS0        0x1080
#define MDIO_ACCESS1        0x1088
/* the wrapper around it all */
#define WR_IDVER            0x1200
#define WR_SOFT_RESET       0x1204
#define WR_C0_RX_EN         0x1214
#define WR_C0_TX_EN         0x1218
#define WR_C0_RX_STAT       0x1244
#define WR_C0_TX_STAT       0x1248

#define ACCESS_GO           (1u << 31)
#define ACCESS_WRITE        (1u << 30)
#define ACCESS_ACK          (1u << 29)

/* the flags in a descriptor's last word */
#define DESC_SOP            (1u << 31)
#define DESC_EOP            (1u << 30)
#define DESC_OWNER          (1u << 29)
#define DESC_EOQ            (1u << 28)
#define DESC_TEARDOWN       (1u << 27)
#define DESC_PASS_CRC       (1u << 26)
#define DESC_FROM_PORT1     (1u << 16)

enum {
    IRQ_RX_THRESH, IRQ_RX, IRQ_TX, IRQ_MISC, NUM_IRQS,
};

OBJECT_DECLARE_SIMPLE_TYPE(AM335xCpswState, AM335X_CPSW)

struct AM335xCpswState {
    SysBusDevice parent_obj;

    MemoryRegion container;
    MemoryRegion iomem;
    MemoryRegion cppi;
    qemu_irq irq[NUM_IRQS];
    NICState *nic;
    NICConf conf;
    Lan9118PhyState phy;

    uint32_t regs[CPSW_REGS];
    uint32_t ram[CPPI_RAM_SIZE / 4];
    uint32_t ale[ALE_ENTRIES * 3];
    uint32_t tx_raw;                /* channels with a finished packet */
    uint32_t rx_raw;
    uint32_t tx_mask;
    uint32_t rx_mask;
};

#define REG(s, offset)      ((s)->regs[(offset) / 4])

typedef struct CpswDesc {
    uint32_t next;
    uint32_t buffer;
    uint32_t len;                   /* offset << 16 | length */
    uint32_t flags;
} CpswDesc;

const MACAddr *am335x_cpsw_get_mac(DeviceState *dev)
{
    return &AM335X_CPSW(dev)->conf.macaddr;
}

/* A descriptor's place in the CPPI RAM, from its bus address. NULL: none. */
static uint32_t *cpsw_desc(AM335xCpswState *s, uint32_t addr)
{
    uint32_t offset = addr - (s->container.addr + CPPI_RAM);

    if ((addr & 3) || offset > CPPI_RAM_SIZE - sizeof(CpswDesc)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: descriptor at 0x%08x is not in "
                      "the CPPI RAM\n", __func__, addr);
        return NULL;
    }
    return &s->ram[offset / 4];
}

static void cpsw_update_irq(AM335xCpswState *s)
{
    REG(s, WR_C0_RX_STAT) = s->rx_raw & s->rx_mask & REG(s, WR_C0_RX_EN);
    REG(s, WR_C0_TX_STAT) = s->tx_raw & s->tx_mask & REG(s, WR_C0_TX_EN);
    qemu_set_irq(s->irq[IRQ_RX], !!REG(s, WR_C0_RX_STAT));
    qemu_set_irq(s->irq[IRQ_TX], !!REG(s, WR_C0_TX_STAT));
}

static void cpsw_transmit(AM335xCpswState *s, int ch)
{
    uint8_t packet[CPSW_MAX_PACKET];
    unsigned len = 0;
    uint32_t start = 0;
    bool open = false;
    /* a list that goes in a circle must still come to an end */
    int max = CPPI_RAM_SIZE / sizeof(CpswDesc);

    if (!(REG(s, DMA_TX_CONTROL) & 1)) {
        return;
    }
    while (REG(s, TX_HDP + ch * 4) && max--) {
        uint32_t addr = REG(s, TX_HDP + ch * 4);
        uint32_t *d = cpsw_desc(s, addr);
        unsigned part;

        if (!d || !(d[3] & DESC_OWNER)) {
            REG(s, TX_HDP + ch * 4) = 0;
            break;
        }
        if (d[3] & DESC_SOP) {
            start = addr;
            len = 0;
            open = true;
        }
        part = MIN(d[2] & 0x7ff, sizeof(packet) - len);
        dma_memory_read(&address_space_memory,
                        d[1] + (d[3] & DESC_SOP ? (d[2] >> 16) & 0x7ff : 0),
                        packet + len, part, MEMTXATTRS_UNSPECIFIED);
        len += part;
        REG(s, TX_HDP + ch * 4) = d[0];
        if (!d[0]) {
            d[3] |= DESC_EOQ;
        }
        if (!(d[3] & DESC_EOP) || !open) {
            continue;
        }

        if (d[3] & DESC_PASS_CRC) {
            len -= MIN(len, 4);
        }
        if (len < ETH_ZLEN) {
            memset(packet + len, 0, ETH_ZLEN - len);
            len = ETH_ZLEN;
        }
        REG(s, STAT_TX_GOOD)++;
        REG(s, STAT_TX_OCTETS) += len + 4;
        if (is_broadcast_ether_addr(packet)) {
            REG(s, STAT_TX_BCAST)++;
        } else if (is_multicast_ether_addr(packet)) {
            REG(s, STAT_TX_MCAST)++;
        }
        qemu_send_packet(qemu_get_queue(s->nic), packet, len);

        /* the first descriptor is the one software looks at */
        d = cpsw_desc(s, start);
        d[3] &= ~DESC_OWNER;
        REG(s, TX_CP + ch * 4) = addr;
        s->tx_raw |= 1u << ch;
        open = false;
    }
    cpsw_update_irq(s);
}

/* The next free receive buffer of channel 0. NULL: none. */
static uint32_t *cpsw_rx_desc(AM335xCpswState *s)
{
    uint32_t *d;

    if (!(REG(s, DMA_RX_CONTROL) & 1) || !REG(s, RX_HDP)) {
        return NULL;
    }
    d = cpsw_desc(s, REG(s, RX_HDP));
    return d && (d[3] & DESC_OWNER) ? d : NULL;
}

static bool cpsw_can_receive(NetClientState *nc)
{
    return cpsw_rx_desc(qemu_get_nic_opaque(nc)) != NULL;
}

static ssize_t cpsw_receive(NetClientState *nc, const uint8_t *buf,
                            size_t size)
{
    AM335xCpswState *s = qemu_get_nic_opaque(nc);
    uint8_t packet[CPSW_MAX_PACKET] = { 0 };
    unsigned total, done = 0;
    uint32_t *first = NULL;
    uint32_t last = 0;

    if (size > sizeof(packet) - 4) {
        return size;
    }
    if (!cpsw_can_receive(nc)) {
        return 0;
    }
    memcpy(packet, buf, size);
    /* the packet in memory has its checksum, which is not calculated */
    total = MAX(size, ETH_ZLEN) + 4;

    while (done < total) {
        uint32_t addr = REG(s, RX_HDP);
        uint32_t *d = cpsw_rx_desc(s);
        uint32_t offset = first ? 0 : REG(s, DMA_RX_OFFSET) & 0x7ff;
        unsigned room, part;

        if (!d) {
            /* no room for the rest: the packet is lost */
            return size;
        }
        room = d[2] & 0x7ff;
        part = MIN(total - done, room > offset ? room - offset : 0);
        dma_memory_write(&address_space_memory, d[1] + offset, packet + done,
                         part, MEMTXATTRS_UNSPECIFIED);
        done += part;
        d[2] = offset << 16 | part;
        d[3] = 0;
        if (!first) {
            first = d;
        }
        if (done == total) {
            d[3] |= DESC_EOP;
        }
        if (!d[0]) {
            d[3] |= DESC_EOQ;
        }
        REG(s, RX_HDP) = d[0];
        last = addr;
    }
    first[3] |= DESC_SOP | DESC_PASS_CRC | DESC_FROM_PORT1 | total;
    REG(s, RX_CP) = last;
    s->rx_raw |= 1;

    REG(s, STAT_RX_GOOD)++;
    REG(s, STAT_RX_OCTETS) += total;
    if (is_broadcast_ether_addr(packet)) {
        REG(s, STAT_RX_BCAST)++;
    } else if (is_multicast_ether_addr(packet)) {
        REG(s, STAT_RX_MCAST)++;
    }
    cpsw_update_irq(s);
    return size;
}

static void cpsw_set_link(NetClientState *nc)
{
    AM335xCpswState *s = qemu_get_nic_opaque(nc);

    lan9118_phy_update_link(&s->phy, nc->link_down);
}

static NetClientInfo cpsw_net_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = cpsw_can_receive,
    .receive = cpsw_receive,
    .link_status_changed = cpsw_set_link,
};

/* Stop a channel: its last completion says "torn down". */
static void cpsw_teardown(AM335xCpswState *s, bool tx, int ch)
{
    uint32_t hdp = tx ? TX_HDP : RX_HDP;
    uint32_t addr = REG(s, hdp + ch * 4);
    uint32_t *d = addr ? cpsw_desc(s, addr) : NULL;

    if (d) {
        d[3] = (d[3] & ~DESC_OWNER) | DESC_TEARDOWN | DESC_EOQ;
    }
    REG(s, hdp + ch * 4) = 0;
    REG(s, (tx ? TX_CP : RX_CP) + ch * 4) = 0xfffffffc;
    *(tx ? &s->tx_raw : &s->rx_raw) |= 1u << ch;
    cpsw_update_irq(s);
}

static void cpsw_dma_reset(AM335xCpswState *s)
{
    memset(&REG(s, DMA_TX_IDVER), 0, 0x100);
    memset(&REG(s, TX_HDP), 0, CPSW_CHANNELS * 4 * 4);
    s->tx_raw = 0;
    s->rx_raw = 0;
    s->tx_mask = 0;
    s->rx_mask = 0;
    cpsw_update_irq(s);
}

static void cpsw_mdio_access(AM335xCpswState *s, hwaddr offset,
                             uint32_t value)
{
    int phy = extract32(value, 16, 5);
    int reg = extract32(value, 21, 5);

    if (value & ACCESS_GO) {
        value &= ~(ACCESS_GO | ACCESS_ACK);
        if (phy != 0) {
            value |= 0xffff;        /* nothing answers */
        } else if (value & ACCESS_WRITE) {
            lan9118_phy_write(&s->phy, reg, value & 0xffff);
        } else {
            value = (value & ~0xffff) | lan9118_phy_read(&s->phy, reg) |
                    ACCESS_ACK;
        }
    }
    REG(s, offset) = value;
}

static uint64_t cpsw_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xCpswState *s = opaque;

    switch (offset) {
    case SS_ID_VER:
        return 0x0019010c;
    case DMA_TX_IDVER:
        return 0x00180108;
    case DMA_RX_IDVER:
        return 0x000c0108;
    case DMA_STATUS:
        return 1u << 31;            /* idle, no errors */
    case DMA_TX_STAT_RAW:
        return s->tx_raw;
    case DMA_TX_STAT_MASKED:
        return s->tx_raw & s->tx_mask;
    case DMA_TX_MASK_SET:
    case DMA_TX_MASK_CLEAR:
        return s->tx_mask;
    case DMA_RX_STAT_RAW:
        return s->rx_raw;
    case DMA_RX_STAT_MASKED:
        return s->rx_raw & s->rx_mask;
    case DMA_RX_MASK_SET:
    case DMA_RX_MASK_CLEAR:
        return s->rx_mask;
    case DMA_IN_VECTOR:
        return (s->rx_raw & s->rx_mask) << 8 | (s->tx_raw & s->tx_mask);
    case ALE_IDVER:
        return 0x00290104;
    case MDIO_VER:
        return 0x40070106;
    case MDIO_ALIVE:
        return 1;                   /* the PHY is at address 0 */
    case MDIO_LINK:
        return !s->phy.link_down;
    case WR_IDVER:
        return 0x4edb0100;
    default:
        return offset < sizeof(s->regs) ? REG(s, offset) : 0;
    }
}

static void cpsw_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xCpswState *s = opaque;
    uint32_t *entry;
    int ch;

    if (offset >= sizeof(s->regs)) {
        return;
    }

    switch (offset) {
    case SS_SOFT_RESET:
    case SL1_SOFT_RESET:
    case SL2_SOFT_RESET:
    case WR_SOFT_RESET:
        break;                      /* done at once: reads as 0 */
    case DMA_SOFT_RESET:
        if (value & 1) {
            cpsw_dma_reset(s);
        }
        break;
    case DMA_TX_TEARDOWN:
        cpsw_teardown(s, true, value & 7);
        break;
    case DMA_RX_TEARDOWN:
        cpsw_teardown(s, false, value & 7);
        break;
    case DMA_TX_CONTROL:
        REG(s, offset) = value;
        for (ch = CPSW_CHANNELS - 1; ch >= 0; ch--) {
            cpsw_transmit(s, ch);
        }
        break;
    case DMA_RX_CONTROL:
        REG(s, offset) = value;
        qemu_flush_queued_packets(qemu_get_queue(s->nic));
        break;
    case DMA_TX_MASK_SET:
        s->tx_mask |= value & 0xff;
        cpsw_update_irq(s);
        break;
    case DMA_TX_MASK_CLEAR:
        s->tx_mask &= ~value;
        cpsw_update_irq(s);
        break;
    case DMA_RX_MASK_SET:
        s->rx_mask |= value & 0xff;
        cpsw_update_irq(s);
        break;
    case DMA_RX_MASK_CLEAR:
        s->rx_mask &= ~value;
        cpsw_update_irq(s);
        break;
    case STATS ... STATS + STATS_SIZE - 4:
        REG(s, offset) -= MIN(value, REG(s, offset));
        break;
    case TX_HDP ... TX_HDP + 0x1c:
        REG(s, offset) = value;
        cpsw_transmit(s, (offset - TX_HDP) / 4);
        break;
    case RX_HDP ... RX_HDP + 0x1c:
        REG(s, offset) = value;
        qemu_flush_queued_packets(qemu_get_queue(s->nic));
        break;
    case TX_CP ... TX_CP + 0x1c:
        /* software says how far it got: the interrupt ends if that is all */
        if (value == REG(s, offset)) {
            s->tx_raw &= ~(1u << (offset - TX_CP) / 4);
            cpsw_update_irq(s);
        }
        break;
    case RX_CP ... RX_CP + 0x1c:
        if (value == REG(s, offset)) {
            s->rx_raw &= ~(1u << (offset - RX_CP) / 4);
            cpsw_update_irq(s);
        }
        break;
    case ALE_TBLCTL:
        entry = &s->ale[(value & (ALE_ENTRIES - 1)) * 3];
        if (value & (1u << 31)) {
            memcpy(entry, &REG(s, ALE_TBLW), 12);
        } else {
            memcpy(&REG(s, ALE_TBLW), entry, 12);
        }
        REG(s, offset) = value & (ALE_ENTRIES - 1);
        break;
    case MDIO_CONTROL:
        REG(s, offset) = value | MDIO_CONTROL_IDLE;
        break;
    case MDIO_ACCESS0:
    case MDIO_ACCESS1:
        cpsw_mdio_access(s, offset, value);
        break;
    case WR_C0_RX_EN:
    case WR_C0_TX_EN:
        REG(s, offset) = value;
        cpsw_update_irq(s);
        break;
    case WR_C0_RX_STAT:
    case WR_C0_TX_STAT:
        break;
    default:
        REG(s, offset) = value;
        break;
    }
}

static const MemoryRegionOps cpsw_ops = {
    .read = cpsw_read,
    .write = cpsw_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static uint64_t cppi_read(void *opaque, hwaddr offset, unsigned size)
{
    AM335xCpswState *s = opaque;

    return s->ram[offset / 4];
}

static void cppi_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    AM335xCpswState *s = opaque;

    s->ram[offset / 4] = value;
    /* a buffer given back to a full list: packets may be waiting for it */
    if ((offset & 0xc) == 0xc && (value & DESC_OWNER) &&
        cpsw_rx_desc(s) == &s->ram[(offset & ~0xf) / 4]) {
        qemu_flush_queued_packets(qemu_get_queue(s->nic));
    }
}

static const MemoryRegionOps cppi_ops = {
    .read = cppi_read,
    .write = cppi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void cpsw_reset(DeviceState *dev)
{
    AM335xCpswState *s = AM335X_CPSW(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->ale, 0, sizeof(s->ale));
    REG(s, MDIO_CONTROL) = MDIO_CONTROL_IDLE | 0x010000ff;
    cpsw_dma_reset(s);
    lan9118_phy_reset(&s->phy);
}

static const VMStateDescription vmstate_cpsw = {
    .name = TYPE_AM335X_CPSW,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, AM335xCpswState, CPSW_REGS),
        VMSTATE_UINT32_ARRAY(ram, AM335xCpswState, CPPI_RAM_SIZE / 4),
        VMSTATE_UINT32_ARRAY(ale, AM335xCpswState, ALE_ENTRIES * 3),
        VMSTATE_UINT32(tx_raw, AM335xCpswState),
        VMSTATE_UINT32(rx_raw, AM335xCpswState),
        VMSTATE_UINT32(tx_mask, AM335xCpswState),
        VMSTATE_UINT32(rx_mask, AM335xCpswState),
        VMSTATE_END_OF_LIST()
    }
};

static void cpsw_realize(DeviceState *dev, Error **errp)
{
    AM335xCpswState *s = AM335X_CPSW(dev);

    if (!sysbus_realize(SYS_BUS_DEVICE(&s->phy), errp)) {
        return;
    }
    qemu_macaddr_default_if_unset(&s->conf.macaddr);
    s->nic = qemu_new_nic(&cpsw_net_info, &s->conf,
                          object_get_typename(OBJECT(dev)), dev->id,
                          &dev->mem_reentrancy_guard, s);
    qemu_format_nic_info_str(qemu_get_queue(s->nic), s->conf.macaddr.a);
}

static void cpsw_init(Object *obj)
{
    AM335xCpswState *s = AM335X_CPSW(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    object_initialize_child(obj, "phy", &s->phy, TYPE_LAN9118_PHY);
    memory_region_init(&s->container, obj, TYPE_AM335X_CPSW, CPSW_SIZE);
    memory_region_init_io(&s->iomem, obj, &cpsw_ops, s, "am335x-cpsw.regs",
                          CPPI_RAM);
    memory_region_add_subregion(&s->container, 0, &s->iomem);
    memory_region_init_io(&s->cppi, obj, &cppi_ops, s, "am335x-cpsw.cppi",
                          CPPI_RAM_SIZE);
    memory_region_add_subregion(&s->container, CPPI_RAM, &s->cppi);
    sysbus_init_mmio(sbd, &s->container);
    for (int i = 0; i < NUM_IRQS; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
    }
}

static const Property cpsw_properties[] = {
    DEFINE_NIC_PROPERTIES(AM335xCpswState, conf),
};

static void cpsw_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AM335x Ethernet switch";
    dc->realize = cpsw_realize;
    dc->vmsd = &vmstate_cpsw;
    device_class_set_legacy_reset(dc, cpsw_reset);
    device_class_set_props(dc, cpsw_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo am335x_cpsw_types[] = {
    {
        .name = TYPE_AM335X_CPSW,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AM335xCpswState),
        .instance_init = cpsw_init,
        .class_init = cpsw_class_init,
    },
};

DEFINE_TYPES(am335x_cpsw_types)
