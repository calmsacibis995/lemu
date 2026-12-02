/*
 * Sega Dreamcast Maple bus emulation.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "qemu/osdep.h"
#include "hw/sh4/dreamcast.h"
#include "hw/sh4/dreamcast-internal.h"
#include "hw/core/qdev-properties.h"
#include "qemu/module.h"
#include "standard-headers/linux/input-event-codes.h"
#include "system/memory.h"
#include "ui/console.h"
#include "ui/input.h"

#define DC_MAPLE_BASE 0x005f6c00
#define MAPLE_DEVINFO_SIZE 112
#define MAPLE_CMD_DEVINFO 1
#define MAPLE_RESP_DEVINFO 5
#define MAPLE_RESP_DATATRF 8
#define MAPLE_CMD_GETCOND 9
#define MAPLE_FN_CONTROLLER 0
#define MAPLE_FN_KEYBOARD 6
#define DC_MAPLE_FN_CONTROLLER 0x01000000U
#define DC_MAPLE_FN_KEYBOARD 0x40000000U

static DreamcastMaple *dc_maple;

/* ------------------------------------------------------------------ */
/* Maple bus                                                           */
/* ------------------------------------------------------------------ */

#define TYPE_DREAMCAST_INPUT "dreamcast-input"

typedef struct DreamcastInput {
    DeviceState parent_obj;
} DreamcastInput;

static void dreamcast_input_class_init(ObjectClass *oc, const void *data)
{
}

static const TypeInfo dreamcast_input_info[] = {
    {
        .name          = TYPE_DREAMCAST_INPUT,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(DreamcastInput),
        .class_init    = dreamcast_input_class_init,
    },
};

DEFINE_TYPES(dreamcast_input_info)

struct DreamcastMaple {
    MemoryRegion iomem;
    DreamcastAsic *asic;
    QemuInputHandlerState *input;
    DeviceState *input_dev;
    uint32_t dmaaddr;
    uint32_t enable;
    uint32_t timeout;
    uint8_t chars[8192];
    unsigned int char_head, char_tail;
    uint16_t buttons;
    uint64_t modifiers;
};

static void dreamcast_maple_push_char(DreamcastMaple *s, uint8_t ch)
{
    unsigned int next = (s->char_head + 1) % ARRAY_SIZE(s->chars);

    if (next == s->char_tail) {
        return;
    }
    s->chars[s->char_head] = ch;
    s->char_head = next;
}

static int dreamcast_maple_get_char(DreamcastMaple *s)
{
    int ch;

    if (s->char_head == s->char_tail) {
        return -1;
    }
    ch = s->chars[s->char_tail];
    s->char_tail = (s->char_tail + 1) % ARRAY_SIZE(s->chars);
    return ch;
}

static uint16_t dreamcast_maple_get_buttons(DreamcastMaple *s)
{
    return s->buttons;
}

static void dreamcast_maple_devinfo(uint8_t *buf, uint32_t func,
                                    uint32_t function_data, const char *name)
{
    memset(buf, 0, MAPLE_DEVINFO_SIZE);
    stl_le_p(buf + 0, func);
    stl_le_p(buf + 4, function_data);
    buf[16] = 0xff;
    strncpy((char *)buf + 18, name, 29);
    stw_le_p(buf + 108, 100);
    stw_le_p(buf + 110, 500);
}

static void dreamcast_maple_write32(hwaddr addr, uint32_t val)
{
    dc_mem_write(addr, (uint8_t *)&val, sizeof(val));
}

static void dreamcast_maple_write_be32(hwaddr addr, uint32_t val)
{
    uint8_t buf[4];

    stl_be_p(buf, val);
    dc_mem_write(addr, buf, sizeof(buf));
}

static void dreamcast_maple_timeout(hwaddr addr)
{
    dreamcast_maple_write32(addr, 0xffffffffU);
}

static void dreamcast_maple_controller_response(DreamcastMaple *s, int port,
                                                 hwaddr addr)
{
    uint32_t header = (MAPLE_RESP_DATATRF << 24) |
                      (((port << 6) | 0x20) << 16) |
                      ((port << 6) << 8) | 3U;
    uint8_t data[8] = { 0, 0, 0, 0, 128, 128, 128, 128 };
    uint16_t buttons = ~dreamcast_maple_get_buttons(s);

    dreamcast_maple_write_be32(addr, header);
    dreamcast_maple_write32(addr + 4, DC_MAPLE_FN_CONTROLLER);
    data[0] = buttons & 0xff;
    data[1] = buttons >> 8;
    dc_mem_write(addr + 8, data, sizeof(data));
}

static uint8_t dreamcast_maple_keycode(int ch, int *shift)
{
    *shift = 0;
    if (ch >= 'a' && ch <= 'z') {
        return 4 + ch - 'a';
    }
    if (ch >= 'A' && ch <= 'Z') {
        *shift = 2;
        return 4 + ch - 'A';
    }
    if (ch >= '1' && ch <= '9') {
        return 0x1e + ch - '1';
    }
    if (ch >= 1 && ch <= 26) {
        *shift = 1;
        return 4 + ch - 1;
    }
    switch (ch) {
    case '0': return 0x27;
    case '\r':
    case '\n': return 0x28;
    case 27: return 0x29;
    case '\b': return 0x2a;
    case '\t': return 0x2b;
    case ' ': return 0x2c;
    case '-': return 0x2d;
    case '=': return 0x2e;
    case '[': return 0x2f;
    case '\\': return 0x31;
    case ']': return 0x32;
    case ';': return 0x33;
    case ':': return 0x34;
    case ',': return 0x36;
    case '.': return 0x37;
    case '/': return 0x38;
    case '+': return 0x57;
    case '!': *shift = 2; return 0x1e;
    case '@': *shift = 2; return 0x1f;
    case '#': *shift = 2; return 0x20;
    case '$': *shift = 2; return 0x21;
    case '%': *shift = 2; return 0x22;
    case '^': *shift = 2; return 0x23;
    case '&': *shift = 2; return 0x24;
    case '*': *shift = 2; return 0x25;
    case '(': *shift = 2; return 0x26;
    case ')': *shift = 2; return 0x27;
    case '_': *shift = 2; return 0x2d;
    case '|': *shift = 2; return 0x31;
    case '{': *shift = 2; return 0x2f;
    case '}': *shift = 2; return 0x32;
    case '"': *shift = 2; return 0x1f;
    case '<': *shift = 2; return 0x36;
    case '>': *shift = 2; return 0x37;
    case '?': *shift = 2; return 0x38;
    default: return 0;
    }
}

static void dreamcast_maple_keyboard_response(DreamcastMaple *s, int port,
                                               hwaddr addr)
{
    uint32_t header = (MAPLE_RESP_DATATRF << 24) |
                      (((port << 6) | 0x20) << 16) |
                      ((port << 6) << 8) | 3U;
    uint8_t data[8] = { 0 };
    int ch = dreamcast_maple_get_char(s);
    int shift = 0;

    dreamcast_maple_write_be32(addr, header);
    dreamcast_maple_write32(addr + 4, DC_MAPLE_FN_KEYBOARD);
    if (ch >= 0) {
        data[2] = dreamcast_maple_keycode(ch, &shift);
        data[0] = shift;
    }
    dc_mem_write(addr + 8, data, sizeof(data));
}

static void dreamcast_maple_dma(DreamcastMaple *s)
{
    uint32_t addr = s->dmaaddr;
    uint32_t receive_addr;
    uint8_t buf[16];
    if (!s->enable) {
        return;
    }

    for (;;) {
        int port, last, cmd, datalen;
        uint32_t cond;

        dc_mem_read(addr, buf, 8);
        port = buf[2];
        last = buf[3] & 0x80;
        receive_addr = lduw_le_p(buf + 4) | (lduw_le_p(buf + 6) << 16);
        addr += 8;

        dc_mem_read(addr, buf, 4);
        cmd = buf[0];
        datalen = buf[3];
        addr += 4;

        if (port > 3 || (receive_addr & 0xe000001f)) {
            break;
        }

        switch (cmd) {
        case MAPLE_CMD_DEVINFO:
            if (port == 0 || port == 2) {
                uint8_t devinfo[MAPLE_DEVINFO_SIZE];
                uint32_t resp = (MAPLE_RESP_DEVINFO << 24) |
                                (((port << 6) | 0x20) << 16) |
                                ((port << 6) << 8) |
                                (MAPLE_DEVINFO_SIZE / 4);

                if (port == 0) {
                    dreamcast_maple_devinfo(devinfo, DC_MAPLE_FN_CONTROLLER,
                                            0xfe060f00, "Dreamcast Controller");
                } else {
                    dreamcast_maple_devinfo(devinfo, DC_MAPLE_FN_KEYBOARD,
                                            2, "Keyboard");
                }
                dreamcast_maple_write_be32(receive_addr, resp);
                dc_mem_write(receive_addr + 4, devinfo,
                                          sizeof(devinfo));
            } else {
                dreamcast_maple_timeout(receive_addr);
            }
            break;

        case MAPLE_CMD_GETCOND:
            dc_mem_read(addr, buf, 4);
            cond = ldl_le_p(buf);
            if (cond & DC_MAPLE_FN_CONTROLLER) {
                dreamcast_maple_controller_response(s, port, receive_addr);
            } else if (cond & DC_MAPLE_FN_KEYBOARD) {
                dreamcast_maple_keyboard_response(s, port, receive_addr);
            } else {
                dreamcast_maple_timeout(receive_addr);
            }
            break;

        default:
            dreamcast_maple_timeout(receive_addr);
            break;
        }

        addr += datalen * 4;
        if (last) {
            break;
        }
    }

    s->dmaaddr = addr;
    dreamcast_asic_trigger(s->asic, DC_ASIC_MAPLE_DMA_DONE);
}

static uint64_t dreamcast_maple_read(void *opaque, hwaddr addr, unsigned size)
{
    DreamcastMaple *s = opaque;

    switch (addr) {
    case 0x04:
        return s->dmaaddr;
    case 0x14:
        return s->enable;
    case 0x18:
        return 0;
    case 0x80:
        return s->timeout << 16;
    default:
        return 0;
    }
}

static void dreamcast_maple_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    DreamcastMaple *s = opaque;

    switch (addr) {
    case 0x04:
        s->dmaaddr = val;
        break;
    case 0x14:
        s->enable = val;
        break;
    case 0x18:
        if (val == 1) {
            dreamcast_maple_dma(s);
        }
        break;
    case 0x80:
        s->timeout = (val >> 16) & 0xffff;
        break;
    case 0x8c:
        if (val == 0x6155404f || val == 0x61557f00) {
            s->enable = 0;
        }
        break;
    default:
        break;
    }
}

static const MemoryRegionOps dreamcast_maple_ops = {
    .read = dreamcast_maple_read,
    .write = dreamcast_maple_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
};

static int dreamcast_linux_key_to_ascii(unsigned int key, uint64_t modifiers)
{
    int shift = !!(modifiers & ((1ULL << 42) | (1ULL << 54)));
    int ch;

    if (key >= KEY_A && key <= KEY_Z) {
        ch = 'a' + key - KEY_A;
    } else if (key >= KEY_1 && key <= KEY_9) {
        ch = '1' + key - KEY_1;
    } else if (key >= KEY_0 && key <= KEY_0) {
        ch = '0';
    } else {
        switch (key) {
        case KEY_SPACE: ch = ' '; break;
        case KEY_ENTER: ch = '\n'; break;
        case KEY_BACKSPACE: ch = '\b'; break;
        case KEY_TAB: ch = '\t'; break;
        case KEY_ESC: ch = 27; break;
        case KEY_MINUS: ch = '-'; break;
        case KEY_EQUAL: ch = '='; break;
        case KEY_LEFTBRACE: ch = '['; break;
        case KEY_RIGHTBRACE: ch = ']'; break;
        case KEY_SEMICOLON: ch = ';'; break;
        case KEY_APOSTROPHE: ch = '\''; break;
        case KEY_COMMA: ch = ','; break;
        case KEY_DOT: ch = '.'; break;
        case KEY_SLASH: ch = '/'; break;
        default: return -1;
        }
    }
    return shift ? toupper(ch) : ch;
}

static void dreamcast_maple_input_event(DeviceState *dev, QemuConsole *src,
                                        QemuInputEvent *evt)
{
    DreamcastMaple *s = dc_maple;
    unsigned int key;
    uint16_t bits = 0;

    if (!s || evt->type != INPUT_EVENT_KIND_KEY) {
        return;
    }
    key = evt->key.key;
    if (key < 64) {
        if (evt->key.down) {
            s->modifiers |= 1ULL << key;
        } else {
            s->modifiers &= ~(1ULL << key);
        }
    }
    if (evt->key.down) {
        int ch = dreamcast_linux_key_to_ascii(key, s->modifiers);

        if (ch >= 0) {
            dreamcast_maple_push_char(s, ch);
        }
    }

    switch (key) {
    case KEY_A: bits = 0x0004; break; /* A button */
    case KEY_B: bits = 0x0002; break; /* B button */
    case KEY_C: bits = 0x0001; break; /* C button */
    case KEY_D: bits = 0x0800; break; /* D button */
    case KEY_X: bits = 0x0400; break; /* X button */
    case KEY_Y: bits = 0x0200; break; /* Y button */
    case KEY_Z: bits = 0x0100; break; /* Z button */
    case KEY_S: bits = 0x0008; break; /* Start */
    case KEY_8: bits = 0x0010; break; /* up */
    case KEY_2: bits = 0x0020; break; /* down */
    case KEY_4: bits = 0x0040; break; /* left */
    case KEY_6: bits = 0x0080; break; /* right */
    default: break;
    }
    if (bits) {
        if (evt->key.down) {
            s->buttons |= bits;
        } else {
            s->buttons &= ~bits;
        }
    }
}

static const QemuInputHandler dreamcast_maple_input_handler = {
    .name  = "Dreamcast Maple",
    .mask  = INPUT_EVENT_MASK_KEY,
    .event = dreamcast_maple_input_event,
};

DreamcastMaple *dreamcast_maple_init(MemoryRegion *sysmem,
                                     DreamcastAsic *asic,
                                     QemuConsole *con)
{
    DreamcastMaple *s = g_new0(DreamcastMaple, 1);

    s->asic = asic;
    dc_maple = s;
    memory_region_init_io(&s->iomem, NULL, &dreamcast_maple_ops, s,
                          "dreamcast.maple", 0x100);
    memory_region_add_subregion(sysmem, DC_MAPLE_BASE, &s->iomem);

    s->input_dev = qdev_new(TYPE_DREAMCAST_INPUT);
    s->input_dev->id = g_strdup("dreamcast-maple");
    s->input = qemu_input_handler_register(s->input_dev,
                                           &dreamcast_maple_input_handler);
    if (con) {
        qemu_input_handler_bind(s->input, "dreamcast-pvr", 0, &error_abort);
    }
    return s;
}

