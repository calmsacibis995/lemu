/*
 * QTest testcase for ne2000 NIC
 *
 * Copyright (c) 2014 SUSE LINUX Products GmbH
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/iov.h"
#include "qemu/module.h"
#include "qemu/sockets.h"
#include "libqos/qgraph.h"
#include "libqos/pci.h"

typedef struct QNe2k_pci QNe2k_pci;

struct QNe2k_pci {
    QOSGraphObject obj;
    QPCIDevice dev;
};

static void *ne2k_pci_get_driver(void *obj, const char *interface)
{
    QNe2k_pci *ne2k_pci = obj;

    if (!g_strcmp0(interface, "pci-device")) {
        return &ne2k_pci->dev;
    }

    fprintf(stderr, "%s not present in ne2k_pci\n", interface);
    g_assert_not_reached();
}

static void *ne2k_pci_create(void *pci_bus, QGuestAllocator *alloc, void *addr)
{
    QNe2k_pci *ne2k_pci = g_new0(QNe2k_pci, 1);
    QPCIBus *bus = pci_bus;

    qpci_device_init(&ne2k_pci->dev, bus, addr);
    ne2k_pci->obj.get_driver = ne2k_pci_get_driver;

    return &ne2k_pci->obj;
}

#define NE_CMD      0x00
#define NE_PSTART   0x01
#define NE_PSTOP    0x02
#define NE_BNRY     0x03
#define NE_RBCR0    0x0a
#define NE_RBCR1    0x0b
#define NE_RCR      0x0c
#define NE_CURR     0x07    /* page 1 */
#define RING_START  0x46
#define RING_STOP   0x50

static uint8_t ne2k_curr(QPCIDevice *dev, QPCIBar bar)
{
    uint8_t curr;

    qpci_io_writeb(dev, bar, NE_CMD, 0x62); /* page 1, start */
    curr = qpci_io_readb(dev, bar, NE_CURR);
    qpci_io_writeb(dev, bar, NE_CMD, 0x22);
    return curr;
}

static void ne2k_send(int fd, size_t size)
{
    g_autofree uint8_t *frame = g_malloc0(size);
    uint32_t len = htonl(size);
    struct iovec iov[] = {
        { .iov_base = &len, .iov_len = sizeof(len) },
        { .iov_base = frame, .iov_len = size },
    };

    memset(frame, 0xff, 6); /* broadcast */
    g_assert_cmpint(iov_send(fd, iov, 2, 0, sizeof(len) + size), ==,
                    sizeof(len) + size);
}

static void ne2k_wait_curr(QPCIDevice *dev, QPCIBar bar, uint8_t old,
                           uint8_t new)
{
    int i;

    for (i = 0; i < 500 && ne2k_curr(dev, bar) == old; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(ne2k_curr(dev, bar), ==, new);
}

/*
 * A frame that would fill the ring up to the boundary page must not get in:
 * with the current page equal to the boundary, the ring looks empty and the
 * next frame overwrites the ones that the guest has not read. It waits until
 * the guest moves the boundary.
 */
static void test_ring_full(void *obj, void *data, QGuestAllocator *alloc)
{
    QNe2k_pci *ne2k_pci = obj;
    QPCIDevice *dev = &ne2k_pci->dev;
    int *sv = data;
    QPCIBar bar;
    int i;

    qpci_device_enable(dev);
    bar = qpci_iomap(dev, 0, NULL);
    qpci_io_writeb(dev, bar, NE_CMD, 0x21); /* page 0, stop */
    qpci_io_writeb(dev, bar, NE_RCR, 0x04); /* accept broadcast */
    qpci_io_writeb(dev, bar, NE_PSTART, RING_START);
    qpci_io_writeb(dev, bar, NE_PSTOP, RING_STOP);
    qpci_io_writeb(dev, bar, NE_BNRY, RING_START);
    qpci_io_writeb(dev, bar, NE_CMD, 0x61); /* page 1 */
    qpci_io_writeb(dev, bar, NE_CURR, RING_START + 1);
    qpci_io_writeb(dev, bar, NE_CMD, 0x22); /* page 0, start */

    /* 3 of the 9 free pages */
    ne2k_send(sv[0], 600);
    ne2k_wait_curr(dev, bar, RING_START + 1, RING_START + 4);

    /* the other 6, then one that would overwrite the first */
    ne2k_send(sv[0], 1514);
    ne2k_send(sv[0], 600);
    for (i = 0; i < 20; i++) {
        g_usleep(10 * 1000);
        g_assert_cmphex(ne2k_curr(dev, bar), ==, RING_START + 4);
    }

    /* the guest reads the first frame: room for the second, not the third */
    qpci_io_writeb(dev, bar, NE_BNRY, RING_START + 3);
    ne2k_wait_curr(dev, bar, RING_START + 4, RING_START);
    /* and the second */
    qpci_io_writeb(dev, bar, NE_BNRY, RING_STOP - 1);
    ne2k_wait_curr(dev, bar, RING_START, RING_START + 3);
}

static void ne2k_sockets_clear(void *sv)
{
    close(((int *)sv)[0]);
    g_free(sv);
}

static void *ne2k_sockets_init(GString *cmd_line, void *arg)
{
    int *sv = g_new(int, 2);

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), !=, -1);
    g_string_append_printf(cmd_line, " -netdev socket,fd=%d,id=ring0 ", sv[1]);
    g_test_queue_destroy(ne2k_sockets_clear, sv);
    return sv;
}

static void ne2000_register_nodes(void)
{
    QOSGraphTestOptions test_opts = {
        .before = ne2k_sockets_init,
        .edge.extra_device_opts = "netdev=ring0",
    };
    QOSGraphEdgeOptions opts = {
        .extra_device_opts = "addr=04.0",
    };
    add_qpci_address(&opts, &(QPCIAddress) { .devfn = QPCI_DEVFN(4, 0) });

    qos_node_create_driver("ne2k_pci", ne2k_pci_create);
    qos_node_consumes("ne2k_pci", "pci-bus", &opts);
    qos_node_produces("ne2k_pci", "pci-device");
#ifndef _WIN32
    qos_add_test("ring-full", "ne2k_pci", test_ring_full, &test_opts);
#endif
}

libqos_init(ne2000_register_nodes);
