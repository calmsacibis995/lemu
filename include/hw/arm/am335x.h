/*
 * TI AM335x (Sitara) system-on-chip, as on the BeagleBone
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_AM335X_H
#define HW_ARM_AM335X_H

#include "hw/core/qdev.h"
#include "net/net.h"
#include "qom/object.h"
#include "system/memory.h"
#include "target/arm/cpu.h"

#define AM335X_SDRAM_BASE       0x80000000

#define AM335X_NUM_IRQS         128
#define AM335X_NUM_TIMERS       7
#define AM335X_NUM_UARTS        6
#define AM335X_NUM_I2C          3
#define AM335X_NUM_GPIOS        4

#define AM335X_IRQ_NMI          7

#define TYPE_AM335X_INTC        "am335x-intc"
#define TYPE_AM335X_PRCM        "am335x-prcm"
#define TYPE_AM335X_SCM         "am335x-scm"
#define TYPE_AM335X_TIMER       "am335x-timer"
#define TYPE_AM335X_TIMER_1MS   "am335x-timer-1ms"
#define TYPE_AM335X_UART        "am335x-uart"
#define TYPE_AM335X_MMC         "am335x-mmc"
#define TYPE_AM335X_I2C         "am335x-i2c"
#define TYPE_AM335X_GPIO        "am335x-gpio"
#define TYPE_AM335X_RTC         "am335x-rtc"
#define TYPE_AM335X_CPSW        "am335x-cpsw"

/* clock outputs of the PRCM, one for each timer */
#define AM335X_PRCM_NUM_CLKS    8

/* parts of the BeagleBone boards, on I2C bus 0 */
#define TYPE_TPS65217           "tps65217"
#define TYPE_TDA19988           "tda19988"
#define TYPE_TDA19988_CEC       "tda19988-cec"

#define TYPE_AM335X "am335x"
OBJECT_DECLARE_SIMPLE_TYPE(AM335xState, AM335X)

struct AM335xState {
    DeviceState parent_obj;

    ARMCPU cpu;
    DeviceState *intc;
    DeviceState *prcm;
    DeviceState *scm;
    DeviceState *timer[AM335X_NUM_TIMERS];
    DeviceState *timer_1ms;
    DeviceState *uart[AM335X_NUM_UARTS];
    DeviceState *mmc0;
    DeviceState *i2c[AM335X_NUM_I2C];
    DeviceState *gpio[AM335X_NUM_GPIOS];
    DeviceState *rtc;
    DeviceState *cpsw;

    MemoryRegion sram;
    MemoryRegion ocmc_ram;
};

/* Tell the control module the MAC address in the chip's fuses. */
void am335x_scm_set_mac(DeviceState *dev, const MACAddr *mac);

/* The MAC address the Ethernet switch was given. */
const MACAddr *am335x_cpsw_get_mac(DeviceState *dev);

#endif
