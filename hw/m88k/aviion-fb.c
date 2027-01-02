/*
 * Colour graphics of the Data General AViiON 530
 *
 * Copyright (c) 2027 LEMU contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The 8-bit version: one graphics controller, a Bt458, and a frame buffer of
 * 1536x1024 pixels with 8 colour and 2 overlay planes. The monitor shows
 * 1280x1024, and the rest is for fonts and patterns.
 *
 * Colour and overlay planes are in one space of 4096x8192 pixels, with the
 * overlay from line 4096 on. The CPU finds each pixel in a word of its own.
 * The commands of the controller work in the same space.
 *
 * Commands take no time here. Only a transfer between the host and the frame
 * buffer stays in progress, until the host has moved the last pixel.
 *
 * Reference: "Programming System Control and I/O Registers: AViiON 4600 and
 * 530 Series", Data General 014-002076, chapter 6.
 */

#include "qemu/osdep.h"
#include "qemu/bitmap.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/m88k/aviion-fb.h"
#include "migration/vmstate.h"
#include "ui/console.h"
#include "ui/pixel_ops.h"
#include "trace.h"

#define FB_WIDTH        1280
#define FB_HEIGHT       1024
#define FB_STRIDE       1536
#define FB_LINES        1024
#define FB_PIXELS       (FB_STRIDE * FB_LINES)
#define FB_SPACE_X      4096
#define FB_OVERLAY_Y    4096
#define FB_SIZE         (128 * MiB)     /* as the CPU sees it */

/* Registers */
#define REG_CSR0        0x00
#define REG_STOP        0x04
#define REG_CSR1        0x08
#define REG_CMD         0x0c
#define REG_MASK        0x10
#define REG_BACK        0x14
#define REG_LPAT        0x18
#define REG_PC_WID      0x1c
#define REG_CRT0        0x20
#define REG_STATE0      0x30
#define REG_PARM0       0x40
#define REG_PARM2       0x48
#define REG_PARM15      0x7c
#define REG_DATA        0xa0
#define REG_PLT0        0xa4
#define REG_PLT1        0xa8
#define REG_BLINK       0xac
#define REG_DAC_ADDR    0xc0
#define REG_DAC_PAL     0xc4
#define REG_DAC_CTL     0xc8
#define REG_DAC_OVL     0xcc

#define CSR0_BND        0x4
#define CSR0_DIP        0x2
#define CSR0_BSY        0x1

#define STOP_RST        0x4
#define STOP_RES        0x2
#define STOP_STP        0x1

#define CSR1_NMN        0x80000000
#define CSR1_CBR        (2 << 20)
#define CSR1_VBL        0x00080000      /* these three are active low */
#define CSR1_VSN        0x00040000
#define CSR1_HSN        0x00020000
#define CSR1_MST        0x00008000
#define CSR1_CLI        0x00004000
#define CSR1_CLM        0x00002000
#define CSR1_DDI        0x00001000
#define CSR1_DDM        0x00000800
#define CSR1_VBI        0x00000400
#define CSR1_VBM        0x00000200
#define CSR1_IMK        0x00000100
#define CSR1_WST        0x00000080
#define CSR1_CAUSES     (CSR1_CLI | CSR1_DDI | CSR1_VBI)
#define CSR1_CONTROL    (CSR1_NMN | CSR1_CLM | CSR1_DDM | CSR1_VBM | CSR1_IMK)

#define CRT2_FORCBLNK   0x80000000      /* 1 shows the picture */
#define CRT2_ENSYNC     0x40000000

#define CMD_SHADE       (1 << 30)
#define CMD_NO_LAST     (1 << 29)
#define CMD_PAT_RESET   (1 << 28)
#define CMD_SOLID       (1 << 23)
#define CMD_TRANSPARENT (1 << 22)
#define CMD_STIPPLE     (1 << 21)
#define CMD_PATTERN     (1 << 20)
#define CMD_WID         (1 << 19)
#define CMD_CLIP_STOP   (1 << 18)
#define CMD_CLIP_OFF    (1 << 16)
#define CMD_CLIP_OUT    (1 << 17)

enum {
    OP_NOP, OP_BITBLT, OP_LINE, OP_CLINE, OP_POLY, OP_RXFER = 6, OP_WXFER,
};

#define ROP_COPY        3

#define BLINK_BE        (1 << 26)
#define BLINK_PL        (1 << 25)
#define BLINK_PP        (1 << 24)

/* The Bt458's command register */
#define DAC_CR          6
#define DAC_CR_PALETTE  0x40            /* no overlay: the palette's colour */
#define DAC_CR_OVL_BLK  0x0c
#define DAC_CR_OVL_ON   0x03
#define DAC_READ_MASK   4
#define DAC_BLINK_MASK  5

#define DOT_CLOCK       125000000

struct AviionFBState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    QemuConsole *con;
    qemu_irq irq;
    QEMUTimer *vbl_timer;

    uint32_t csr0, csr1, stop, cmd;
    uint32_t mask, back, lpat, pc_wid, data;
    uint32_t crt[3], state[2], parm[16];
    uint32_t plt[2], blink;
    int64_t vbl_seen;                   /* the last vertical blank in CSR1 */

    uint8_t dac_addr, dac_comp;         /* red, green, blue */
    uint8_t pal[256][3];
    uint8_t pal_ovl[4][3];
    uint8_t dac_ctl[8];

    uint32_t colour[256];               /* as on the screen */
    uint32_t colour_ovl[4];
    unsigned blink_phase;
    bool redraw;
    DECLARE_BITMAP(dirty, FB_LINES);

    uint8_t vram[FB_PIXELS];
    uint8_t ovl[FB_PIXELS];
};

/* -------- numbers in the registers -------- */

/* Coordinates and fixed-point numbers have 13 bits in each half of a word */
static int hi13(uint32_t val)
{
    return sextract32(val, 16, 13);
}

static int lo13(uint32_t val)
{
    return sextract32(val, 0, 13);
}

static uint32_t pair(int hi, int lo)
{
    return (uint32_t)hi << 16 | (lo & 0xffff);
}

/* 13 bits of integer and 13 of fraction, as one number */
static int32_t from_fixed(uint32_t val)
{
    return hi13(val) * 8192 + extract32(val, 0, 13);
}

static uint32_t to_fixed(int32_t val)
{
    return extract32(val, 13, 13) << 16 | extract32(val, 0, 13);
}

/* -------- pixels -------- */

/* The pixel at a place of the space, or NULL if no memory is there */
static uint8_t *fb_pixel(AviionFBState *s, int x, int y)
{
    uint8_t *planes = y & FB_OVERLAY_Y ? s->ovl : s->vram;

    y &= FB_OVERLAY_Y - 1;
    if (x < 0 || x >= FB_STRIDE || y >= FB_LINES) {
        return NULL;
    }
    return planes + y * FB_STRIDE + x;
}

/*
 * Write "n" pixels of one line, with the plane mask, the operation and the
 * window ID. "draw" has the pixels to leave alone as 0, or is NULL.
 */
static void fb_write_span(AviionFBState *s, int x, int y, int n,
                          const uint8_t *src, const uint8_t *draw, unsigned rop)
{
    bool overlay = y & FB_OVERLAY_Y;
    uint8_t planes = s->mask & (overlay ? 3 : 0xff);
    /* The number of an operation is its truth table */
    uint8_t r11 = -(rop & 1), r10 = -(rop >> 1 & 1);
    uint8_t r01 = -(rop >> 2 & 1), r00 = -(rop >> 3 & 1);
    uint8_t *dst, *id;

    if (x < 0) {
        n += x;
        src -= x;
        draw = draw ? draw - x : NULL;
        x = 0;
    }
    n = MIN(n, FB_STRIDE - x);
    dst = fb_pixel(s, x, y);
    if (n <= 0 || !dst) {
        return;
    }
    id = s->ovl + (dst - (overlay ? s->ovl : s->vram));

    for (int i = 0; i < n; i++) {
        uint8_t a = src[i], d = dst[i], m = planes, v;

        if (draw && !draw[i]) {
            continue;
        }
        if ((s->cmd & CMD_WID) &&
            ((id[i] ^ extract32(s->pc_wid, 8, 8)) & s->pc_wid & 3)) {
            continue;
        }
        v = (a & d & r11) | (a & ~d & r10) | (~a & d & r01) | (~a & ~d & r00);
        dst[i] = (d & ~m) | (v & m);
    }
    set_bit(y & (FB_LINES - 1), s->dirty);
}

static void fb_write_pixel(AviionFBState *s, int x, int y, uint8_t colour)
{
    fb_write_span(s, x, y, 1, &colour, NULL,
                  s->cmd & CMD_SOLID ? ROP_COPY : extract32(s->cmd, 8, 4));
}

/*
 * A pixel which is 1 or 0 in a pattern: the foreground, or else the
 * background or nothing
 */
static void fb_write_bit(AviionFBState *s, int x, int y, bool bit,
                         uint8_t fore)
{
    if (bit) {
        fb_write_pixel(s, x, y, fore);
    } else if (!(s->cmd & CMD_TRANSPARENT)) {
        fb_write_pixel(s, x, y, s->back);
    }
}

/* Whether the clipping rectangle lets a pixel through */
static bool fb_clip(AviionFBState *s, int x, int y)
{
    bool inside;

    if (s->cmd & CMD_CLIP_OFF) {
        return true;
    }
    inside = x >= hi13(s->parm[6]) && x <= hi13(s->parm[7]) &&
             y >= lo13(s->parm[6]) && y <= lo13(s->parm[7]);
    if (inside != !(s->cmd & CMD_CLIP_OUT)) {
        s->csr1 |= CSR1_CLI;
        return false;
    }
    return true;
}

/* -------- commands -------- */

static void fb_bitblt(AviionFBState *s)
{
    uint8_t src[FB_SPACE_X * 2], draw[FB_SPACE_X * 2];
    int ox = hi13(s->parm[0]), oy = lo13(s->parm[0]);
    int sx = hi13(s->parm[1]) + ox, sy = lo13(s->parm[1]) + oy;
    int dx = hi13(s->parm[2]) + ox, dy = lo13(s->parm[2]) + oy;
    int w = extract32(s->parm[4], 16, 13), h = extract32(s->parm[4], 0, 13);
    unsigned plane = extract32(s->cmd, 24, 3);
    bool solid = s->cmd & CMD_SOLID;
    bool stipple = (s->cmd & CMD_STIPPLE) && !solid;
    bool transparent = stipple && (s->cmd & CMD_TRANSPARENT);
    bool pattern = s->cmd & CMD_PATTERN;
    unsigned rop = solid ? ROP_COPY : extract32(s->cmd, 8, 4);
    /* A copy which goes down starts with the last line */
    bool up = !solid && !pattern && dy > sy;

    if (solid) {
        memset(src, s->parm[3], w);
    }
    for (int j = 0; j < h; j++) {
        int row = up ? h - 1 - j : j;
        int y = sy + row;

        if (pattern) {
            y = (sy & ~31) | (y & 31);
        }
        for (int i = 0; i < w && !solid; i++) {
            int x = pattern ? (sx & ~31) | ((sx + i) & 31) : sx + i;
            const uint8_t *p = fb_pixel(s, x, y);
            uint8_t v = p ? *p : 0;

            if (stipple) {
                draw[i] = v >> plane & 1;
                v = draw[i] ? s->parm[3] : s->back;
            }
            src[i] = v;
        }
        fb_write_span(s, dx, dy + row, w, src, transparent ? draw : NULL, rop);
    }
}

/* The bit of the line pattern for the next pixel */
static bool fb_line_pattern(AviionFBState *s)
{
    return s->lpat >> extract32(s->pc_wid, 22, 5) & 1;
}

static void fb_line_pattern_next(AviionFBState *s)
{
    unsigned count = extract32(s->pc_wid, 19, 3);

    if (count < extract32(s->pc_wid, 16, 3)) {
        s->pc_wid = deposit32(s->pc_wid, 19, 3, count + 1);
    } else {
        s->pc_wid = deposit32(s->pc_wid, 19, 3, 0);
        s->pc_wid = deposit32(s->pc_wid, 22, 5,
                              extract32(s->pc_wid, 22, 5) + 1);
    }
}

/*
 * Draw from the current point on. The working registers have all that a line
 * needs, so that it can go on after a clipping boundary: the point (8), the
 * way to go (9), Bresenham's error (10) and its increments (11).
 */
static void fb_line_run(AviionFBState *s)
{
    int x = hi13(s->parm[8]), y = lo13(s->parm[8]);
    int dx = (int16_t)(s->parm[9] >> 16), dy = (int16_t)s->parm[9];
    int err = (int16_t)s->parm[10];
    int ix = s->parm[11] >> 16, iy = (uint16_t)s->parm[11];
    int32_t shade = from_fixed(s->parm[14]), step = from_fixed(s->parm[5]);
    bool xmajor = ix >= iy;
    bool more = true;

    while (more) {
        int *major = xmajor ? &dx : &dy, *minor = xmajor ? &dy : &dx;
        bool last = *major == 0;

        if (last && (s->cmd & CMD_NO_LAST)) {
            break;
        }
        if (fb_clip(s, x, y)) {
            uint8_t fore = s->cmd & CMD_SHADE ? shade >> 13 : s->parm[3];

            fb_write_bit(s, x, y, (s->cmd & CMD_SOLID) || fb_line_pattern(s),
                         fore);
        } else if (s->cmd & CMD_CLIP_STOP) {
            s->csr0 |= CSR0_BND;
            break;
        }
        fb_line_pattern_next(s);
        shade += step;
        if (last) {
            break;
        }

        /*
         * A line from B to A has the same pixels as one from A to B: at a
         * tie the minor coordinate takes the smaller number
         */
        err += xmajor ? iy : ix;
        if (err * 2 > (xmajor ? ix : iy) ||
            (err * 2 == (xmajor ? ix : iy) && *minor < 0)) {
            err -= xmajor ? ix : iy;
            *(xmajor ? &y : &x) += *minor < 0 ? -1 : 1;
            *minor -= *minor < 0 ? -1 : 1;
        }
        *(xmajor ? &x : &y) += *major < 0 ? -1 : 1;
        *major -= *major < 0 ? -1 : 1;
    }

    s->parm[8] = pair(x, y);
    s->parm[9] = pair(dx, dy);
    s->parm[10] = pair(err, err);
    s->parm[14] = to_fixed(shade);
}

static void fb_line(AviionFBState *s)
{
    int dx = hi13(s->parm[2]) - hi13(s->parm[1]);
    int dy = lo13(s->parm[2]) - lo13(s->parm[1]);

    s->parm[8] = pair(hi13(s->parm[0]) + hi13(s->parm[1]),
                      lo13(s->parm[0]) + lo13(s->parm[1]));
    s->parm[9] = pair(dx, dy);
    s->parm[10] = 0;
    s->parm[11] = pair(abs(dx), abs(dy));
    s->parm[14] = s->parm[4];
    if (s->cmd & CMD_PAT_RESET) {
        s->pc_wid = deposit32(s->pc_wid, 19, 8, 0);
    }
    fb_line_run(s);
}

/*
 * A triangle with a flat top or bottom, line by line, until one of the two
 * edges ends. The registers then are ready for the next part of a polygon.
 */
static void fb_poly(AviionFBState *s)
{
    int ox = hi13(s->parm[0]), oy = lo13(s->parm[0]);
    int sx = hi13(s->parm[9]), sy = lo13(s->parm[9]);
    int32_t left = from_fixed(s->parm[10]), right = from_fixed(s->parm[11]);
    int32_t shade = from_fixed(s->parm[13]), step = from_fixed(s->parm[4]);
    unsigned n1 = extract32(s->parm[14], 16, 13);
    unsigned n2 = extract32(s->parm[14], 0, 13);
    unsigned plane = extract32(s->cmd, 24, 3);

    for (;;) {
        int x = (left >> 13) + 1;
        int first = MAX(x, -ox), last = MIN(right >> 13, FB_STRIDE - ox);
        int32_t c;

        shade += step * (x - sx);
        sx = x;
        c = shade + step * (first - x);
        for (x = first; x <= last; x++, c += step) {
            uint8_t fore = (s->cmd & (CMD_SHADE | CMD_SOLID)) == CMD_SHADE ?
                           c >> 13 : s->parm[3];
            bool bit = true;

            if (!fb_clip(s, ox + x, oy + sy)) {
                continue;
            }
            if ((s->cmd & (CMD_STIPPLE | CMD_SOLID)) == CMD_STIPPLE) {
                int px = hi13(s->parm[15]), py = lo13(s->parm[15]);
                const uint8_t *p = fb_pixel(s,
                                     (px & ~31) | ((px + ox + x) & 31),
                                     (py & ~31) | ((py + oy + sy) & 31));

                bit = p && (*p >> plane & 1);
            }
            fb_write_bit(s, ox + x, oy + sy, bit, fore);
        }

        sy++;
        shade += from_fixed(s->parm[5]);
        n1 = (n1 - 1) & 0x1fff;
        n2 = (n2 - 1) & 0x1fff;
        if (!n1 || !n2) {
            break;
        }
        left += from_fixed(s->parm[1]);
        right += from_fixed(s->parm[2]);
    }

    s->parm[9] = pair(sx, sy);
    s->parm[10] = to_fixed(left);
    s->parm[11] = to_fixed(right);
    s->parm[13] = to_fixed(shade);
    s->parm[14] = pair(n1, n2);
}

/* -------- transfers with the host -------- */

static void fb_irq_update(AviionFBState *s);

static void fb_done(AviionFBState *s)
{
    s->csr0 &= ~CSR0_DIP;
    s->csr1 |= CSR1_DDI;
    fb_irq_update(s);
}

/* The current point is in working register 8, and what is left in 9 */
static void fb_xfer_start(AviionFBState *s)
{
    s->parm[8] = pair(hi13(s->parm[0]) + hi13(s->parm[2]),
                      lo13(s->parm[0]) + lo13(s->parm[2]));
    s->parm[9] = s->parm[4] & 0x1fff1fff;
    s->parm[10] = s->parm[9] >> 16;
    s->parm[11] = s->parm[8] >> 16;
    if (s->parm[9] >> 16 && s->parm[9] & 0xffff) {
        s->csr0 |= CSR0_DIP;
    } else {
        fb_done(s);
    }
}

static void fb_xfer_next(AviionFBState *s)
{
    int x = hi13(s->parm[8]) + 1, y = lo13(s->parm[8]);
    unsigned w = (s->parm[9] >> 16) - 1, h = s->parm[9] & 0xffff;

    if (!w) {
        x = lo13(s->parm[11]);
        y++;
        w = s->parm[10];
        h--;
    }
    s->parm[8] = pair(x, y);
    s->parm[9] = pair(w, h);
    if (!h) {
        fb_done(s);
    }
}

static void fb_data_write(AviionFBState *s, uint32_t val)
{
    int x = hi13(s->parm[8]), y = lo13(s->parm[8]);

    s->data = val;
    if (!(s->csr0 & CSR0_DIP) || (s->cmd & 0xf) != OP_WXFER) {
        return;
    }
    if (fb_clip(s, x, y)) {
        if (!(s->cmd & CMD_STIPPLE)) {
            fb_write_pixel(s, x, y, val);
        } else {
            fb_write_bit(s, x, y, (s->cmd & CMD_SOLID) || (val & 1),
                         s->parm[3]);
        }
    }
    fb_xfer_next(s);
}

static uint32_t fb_data_read(AviionFBState *s)
{
    if ((s->csr0 & CSR0_DIP) && (s->cmd & 0xf) == OP_RXFER) {
        const uint8_t *p = fb_pixel(s, hi13(s->parm[8]), lo13(s->parm[8]));

        s->data = p ? *p : 0;
        fb_xfer_next(s);
    }
    return s->data;
}

static void fb_start(AviionFBState *s)
{
    unsigned op = s->cmd & 0xf;

    trace_aviion_fb_command(s->cmd, s->parm[0], s->parm[1], s->parm[2],
                            s->parm[3], s->parm[4]);
    s->csr0 &= ~(CSR0_BND | CSR0_DIP);
    switch (op) {
    case OP_BITBLT:
        fb_bitblt(s);
        break;
    case OP_LINE:
        fb_line(s);
        break;
    case OP_CLINE:
        fb_line_run(s);
        break;
    case OP_POLY:
        fb_poly(s);
        break;
    case OP_RXFER:
    case OP_WXFER:
        fb_xfer_start(s);
        return;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "aviion-fb: command 0x%08x\n", s->cmd);
        return;
    }
    fb_done(s);
}

/* -------- palette -------- */

static void fb_update_colours(AviionFBState *s)
{
    uint8_t cr = s->dac_ctl[DAC_CR];
    uint8_t mask = s->dac_ctl[DAC_READ_MASK];

    if (s->blink_phase) {
        mask &= ~s->dac_ctl[DAC_BLINK_MASK];
    }
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = s->pal[i & mask];

        s->colour[i] = rgb_to_pixel32(c[0], c[1], c[2]);
    }
    for (int i = 0; i < 4; i++) {
        unsigned n = i & cr & DAC_CR_OVL_ON;
        const uint8_t *c;

        if (s->blink_phase) {
            n &= ~((cr & DAC_CR_OVL_BLK) >> 2);
        }
        c = s->pal_ovl[n];
        /* The top byte says that this is not a transparent pixel */
        s->colour_ovl[i] = n || !(cr & DAC_CR_PALETTE) ?
                           0xff000000 | rgb_to_pixel32(c[0], c[1], c[2]) : 0;
    }
    s->redraw = true;
}

static void fb_dac_next(AviionFBState *s)
{
    if (++s->dac_comp == 3) {
        s->dac_comp = 0;
        s->dac_addr++;
    }
}

static uint32_t fb_dac_read(AviionFBState *s, unsigned reg)
{
    uint8_t val;

    switch (reg) {
    case REG_DAC_ADDR:
        return s->dac_addr;
    case REG_DAC_PAL:
        val = s->pal[s->dac_addr][s->dac_comp];
        fb_dac_next(s);
        return val;
    case REG_DAC_CTL:
        return s->dac_ctl[s->dac_addr & 7];
    default:
        val = s->pal_ovl[s->dac_addr & 3][s->dac_comp];
        fb_dac_next(s);
        return val;
    }
}

static void fb_dac_write(AviionFBState *s, unsigned reg, uint8_t val)
{
    switch (reg) {
    case REG_DAC_ADDR:
        s->dac_addr = val;
        s->dac_comp = 0;
        return;
    case REG_DAC_PAL:
        s->pal[s->dac_addr][s->dac_comp] = val;
        fb_dac_next(s);
        break;
    case REG_DAC_CTL:
        s->dac_ctl[s->dac_addr & 7] = val;
        break;
    default:
        s->pal_ovl[s->dac_addr & 3][s->dac_comp] = val;
        fb_dac_next(s);
        break;
    }
    fb_update_colours(s);
}

/*
 * The controller copies a palette from the frame buffer: 256 pixels are a
 * line of it, with red, green and blue of a colour next to each other
 */
static void fb_load_palette(AviionFBState *s, unsigned n)
{
    int x0 = s->plt[n] >> 16 & 0xf00, y0 = s->plt[n] & 0x1ff8;
    unsigned rows = extract32(s->blink, 27, 3);

    for (unsigned i = 0; i < MIN(rows * 256, 768); i++) {
        const uint8_t *p = fb_pixel(s, x0 + (i & 255), y0 + (i >> 8));

        s->pal[i / 3][i % 3] = p ? *p : 0;
    }
    fb_update_colours(s);
}

/* -------- vertical blank, and interrupts -------- */

static bool fb_sync_on(AviionFBState *s)
{
    return s->crt[2] & CRT2_ENSYNC;
}

static int64_t fb_line_ns(AviionFBState *s)
{
    unsigned units = (s->crt[0] >> 24 | (s->crt[1] & 1) << 8) + 2;

    return units * 8ULL * NANOSECONDS_PER_SECOND / DOT_CLOCK;
}

static unsigned fb_total_lines(AviionFBState *s)
{
    return extract32(s->crt[1], 13, 12) + 1;
}

static unsigned fb_shown_lines(AviionFBState *s)
{
    return ((s->crt[1] >> 25) | (s->crt[2] & 31) << 7) + 1;
}

/* How many vertical blanks have begun, and the time of the next one */
static int64_t fb_blanks(AviionFBState *s, int64_t *next)
{
    int64_t frame = fb_line_ns(s) * fb_total_lines(s);
    int64_t shown = fb_line_ns(s) * fb_shown_lines(s);
    int64_t n = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - shown) / frame + 1;

    if (next) {
        *next = n * frame + shown;
    }
    return n;
}

static void fb_irq_update(AviionFBState *s)
{
    uint32_t on = s->csr1 & CSR1_CAUSES & (s->csr1 & CSR1_CONTROL) << 1;

    qemu_set_irq(s->irq, on && (s->csr1 & CSR1_IMK));
}

/* Run the timer only if something happens at the vertical blank */
static void fb_vbl_update(AviionFBState *s)
{
    bool irq = (s->csr1 & (CSR1_VBM | CSR1_IMK)) == (CSR1_VBM | CSR1_IMK);

    if (fb_sync_on(s) && (irq || (s->blink & (BLINK_BE | BLINK_PL)))) {
        int64_t next;

        fb_blanks(s, &next);
        timer_mod(s->vbl_timer, next);
    } else {
        timer_del(s->vbl_timer);
    }
}

/* Note in CSR1 that there was a vertical blank since the last look */
static void fb_vbl_look(AviionFBState *s)
{
    if (fb_sync_on(s)) {
        int64_t n = fb_blanks(s, NULL);

        if (n != s->vbl_seen) {
            s->vbl_seen = n;
            s->csr1 |= CSR1_VBI;
        }
    }
}

static void fb_vbl(void *opaque)
{
    AviionFBState *s = opaque;

    if (s->blink & BLINK_PL) {
        fb_load_palette(s, !!(s->blink & BLINK_PP));
        s->blink &= ~BLINK_PL;
    } else if (s->blink & BLINK_BE) {
        unsigned left = extract32(s->blink, 16, 8);

        if (left > 1) {
            s->blink = deposit32(s->blink, 16, 8, left - 1);
        } else {
            unsigned n = !!(s->blink & BLINK_PP);

            fb_load_palette(s, n);
            s->blink = deposit32(s->blink, 16, 8,
                                 extract32(s->blink, n * 8, 8));
            s->blink ^= BLINK_PP;
        }
    }
    fb_vbl_look(s);
    fb_irq_update(s);
    fb_vbl_update(s);
}

static uint32_t fb_csr1_read(AviionFBState *s)
{
    uint32_t val = CSR1_VBL | CSR1_VSN | CSR1_HSN;

    fb_vbl_look(s);
    if (fb_sync_on(s)) {
        int64_t line_ns = fb_line_ns(s);
        int64_t t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) %
                    (line_ns * fb_total_lines(s));
        unsigned line = t / line_ns;
        unsigned unit = (t % line_ns) * (DOT_CLOCK / 8) /
                        NANOSECONDS_PER_SECOND;

        if (line >= fb_shown_lines(s)) {
            val &= ~CSR1_VBL;
        }
        if (line >= extract32(s->crt[2], 5, 12) &&
            line < extract32(s->crt[1], 1, 12)) {
            val &= ~CSR1_VSN;
        }
        if (unit < extract32(s->crt[0], 0, 7) + 2) {
            val &= ~CSR1_HSN;
        }
    }
    return val | s->csr1 | CSR1_CBR | CSR1_MST | CSR1_WST;
}

/* -------- registers -------- */

static void fb_soft_reset(AviionFBState *s)
{
    s->csr0 = 0;
    s->csr1 = 0;
    s->cmd = 0;
    s->state[0] = s->state[1] = 0;
    s->blink &= ~(BLINK_BE | BLINK_PL);
    s->crt[2] &= ~(CRT2_FORCBLNK | CRT2_ENSYNC);
    s->redraw = true;
}

static void fb_stop_write(AviionFBState *s, uint32_t val)
{
    s->stop = val & (STOP_STP | STOP_RST);
    if (val & STOP_RST) {
        fb_soft_reset(s);
    } else if (val & STOP_RES) {
        /* Only a transfer can be stopped: bit 0 of STATE1 says so */
        if (s->state[1] & 1) {
            s->csr0 |= CSR0_DIP;
        }
        s->state[1] = 0;
        s->stop = 0;
    } else if (val & STOP_STP) {
        s->state[1] = !!(s->csr0 & CSR0_DIP);
        s->csr0 &= ~CSR0_DIP;
    }
}

uint32_t aviion_fb_read(AviionFBState *s, unsigned reg)
{
    uint32_t val;

    switch (reg) {
    case REG_CSR0:
        val = s->csr0;
        break;
    case REG_STOP:
        val = s->stop;
        break;
    case REG_CSR1:
        val = fb_csr1_read(s);
        break;
    case REG_CMD:
        val = s->cmd;
        break;
    case REG_MASK:
        val = s->mask;
        break;
    case REG_BACK:
        val = s->back;
        break;
    case REG_LPAT:
        val = s->lpat;
        break;
    case REG_PC_WID:
        val = s->pc_wid;
        break;
    case REG_CRT0 ... REG_CRT0 + 8:
        val = s->crt[(reg - REG_CRT0) >> 2];
        break;
    case REG_STATE0 ... REG_STATE0 + 4:
        val = s->state[(reg - REG_STATE0) >> 2];
        break;
    case REG_PARM0 ... REG_PARM15:
        val = s->parm[(reg - REG_PARM0) >> 2];
        break;
    case REG_DATA:
        return fb_data_read(s);
    case REG_PLT0:
    case REG_PLT1:
        val = s->plt[reg == REG_PLT1];
        break;
    case REG_BLINK:
        val = s->blink;
        break;
    case REG_DAC_ADDR ... REG_DAC_OVL:
        val = fb_dac_read(s, reg);
        break;
    default:
        val = 0;
        break;
    }
    trace_aviion_fb_read(reg, val);
    return val;
}

void aviion_fb_write(AviionFBState *s, unsigned reg, uint32_t val)
{
    if (reg == REG_DATA) {
        fb_data_write(s, val);
        return;
    }
    trace_aviion_fb_write(reg, val);
    switch (reg) {
    case REG_CSR0:
        s->csr0 = (s->csr0 & ~CSR0_BND) | (val & CSR0_BND);
        break;
    case REG_STOP:
        fb_stop_write(s, val);
        break;
    case REG_CSR1:
        fb_vbl_look(s);
        s->csr1 = (val & CSR1_CONTROL) | (s->csr1 & val & CSR1_CAUSES);
        fb_irq_update(s);
        fb_vbl_update(s);
        break;
    case REG_CMD:
        s->cmd = val;
        if ((val & 0xf) == OP_CLINE) {
            fb_start(s);
        }
        break;
    case REG_MASK:
        s->mask = val;
        break;
    case REG_BACK:
        s->back = val;
        break;
    case REG_LPAT:
        s->lpat = val;
        break;
    case REG_PC_WID:
        s->pc_wid = val & 0x07ffffff;
        break;
    case REG_CRT0 ... REG_CRT0 + 8:
        s->crt[(reg - REG_CRT0) >> 2] = val;
        s->redraw = true;
        fb_vbl_update(s);
        break;
    case REG_STATE0 ... REG_STATE0 + 4:
        s->state[(reg - REG_STATE0) >> 2] = val;
        break;
    case REG_PARM0 ... REG_PARM15:
        s->parm[(reg - REG_PARM0) >> 2] = val;
        if (reg == REG_PARM2 && (s->cmd & 0xf) != OP_NOP &&
            (s->cmd & 0xf) != OP_CLINE) {
            fb_start(s);
        }
        break;
    case REG_PLT0:
    case REG_PLT1:
        s->plt[reg == REG_PLT1] = val;
        break;
    case REG_BLINK:
        s->blink = val;
        fb_vbl_update(s);
        break;
    case REG_DAC_ADDR ... REG_DAC_OVL:
        fb_dac_write(s, reg, val);
        break;
    }
}

/* -------- the frame buffer, as the CPU sees it -------- */

static uint64_t fb_mem_read(void *opaque, hwaddr addr, unsigned size)
{
    AviionFBState *s = opaque;
    const uint8_t *p = fb_pixel(s, addr >> 2 & (FB_SPACE_X - 1), addr >> 14);

    return p && (addr & 3) + size == 4 ? *p : 0;
}

static void fb_mem_write(void *opaque, hwaddr addr, uint64_t val,
                         unsigned size)
{
    AviionFBState *s = opaque;
    unsigned x = addr >> 2 & (FB_SPACE_X - 1), y = addr >> 14;
    uint8_t *p = fb_pixel(s, x, y);
    uint8_t planes = s->mask & (y & FB_OVERLAY_Y ? 3 : 0xff);

    /* A pixel is in the low byte of its word */
    if (p && (addr & 3) + size == 4) {
        *p = (*p & ~planes) | (val & planes);
        set_bit(y & (FB_LINES - 1), s->dirty);
    }
}

static const MemoryRegionOps fb_mem_ops = {
    .read = fb_mem_read,
    .write = fb_mem_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* -------- screen -------- */

static void fb_draw_line(AviionFBState *s, uint32_t *dst, unsigned line)
{
    const uint8_t *pix = s->vram + line * FB_STRIDE;
    const uint8_t *ovl = s->ovl + line * FB_STRIDE;

    for (unsigned x = 0; x < FB_WIDTH; x++) {
        uint32_t c = s->colour_ovl[ovl[x]];

        dst[x] = c ? c : s->colour[pix[x]];
    }
}

/* The Bt458 blinks with the vertical sync */
static void fb_update_blink(AviionFBState *s)
{
    static const uint8_t cycle[4][2] = {
        { 16, 64 }, { 16, 32 }, { 32, 64 }, { 64, 128 },
    };
    uint8_t cr = s->dac_ctl[DAC_CR];
    const uint8_t *c = cycle[cr >> 4 & 3];
    unsigned phase = 0;

    if (s->dac_ctl[DAC_BLINK_MASK] || (cr & DAC_CR_OVL_BLK)) {
        phase = fb_blanks(s, NULL) % c[1] >= c[0];
    }
    if (phase != s->blink_phase) {
        s->blink_phase = phase;
        fb_update_colours(s);
    }
}

static bool fb_update(void *opaque)
{
    AviionFBState *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->con);
    bool shown = (s->crt[2] & CRT2_FORCBLNK) && fb_sync_on(s);
    unsigned y0 = extract32(s->crt[2], 17, 12);
    int first = -1;

    fb_update_blink(s);
    for (int y = 0; y <= FB_HEIGHT; y++) {
        unsigned line = (y0 + y) % FB_LINES;

        if (y < FB_HEIGHT && (s->redraw || test_bit(line, s->dirty))) {
            uint32_t *dst = (uint32_t *)((uint8_t *)surface_data(surface) +
                                         y * surface_stride(surface));

            if (shown) {
                fb_draw_line(s, dst, line);
            } else {
                memset(dst, 0, FB_WIDTH * sizeof(*dst));
            }
            if (first < 0) {
                first = y;
            }
        } else if (first >= 0) {
            qemu_console_update(s->con, 0, first, FB_WIDTH, y - first);
            first = -1;
        }
    }
    bitmap_zero(s->dirty, FB_LINES);
    s->redraw = false;
    return true;
}

static void fb_invalidate(void *opaque)
{
    AviionFBState *s = opaque;

    s->redraw = true;
}

static const GraphicHwOps fb_hw_ops = {
    .invalidate = fb_invalidate,
    .gfx_update = fb_update,
};

/* -------- device -------- */

static void fb_reset_hold(Object *obj, ResetType type)
{
    AviionFBState *s = AVIION_FB(obj);

    fb_soft_reset(s);
    s->stop = 0;
    s->dac_addr = s->dac_comp = 0;
    timer_del(s->vbl_timer);
    qemu_irq_lower(s->irq);
    fb_update_colours(s);
}

static void fb_realize(DeviceState *dev, Error **errp)
{
    AviionFBState *s = AVIION_FB(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    memory_region_init_io(&s->mmio, OBJECT(dev), &fb_mem_ops, s, "aviion-fb",
                          FB_SIZE);
    sysbus_init_mmio(sbd, &s->mmio);
    sysbus_init_irq(sbd, &s->irq);
    s->vbl_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, fb_vbl, s);
    s->con = qemu_graphic_console_create(dev, 0, &fb_hw_ops, s);
    qemu_console_resize(s->con, FB_WIDTH, FB_HEIGHT);
}

static int fb_post_load(void *opaque, int version_id)
{
    AviionFBState *s = opaque;

    if (s->dac_comp > 2) {
        return -EINVAL;
    }
    for (int i = 0; i < FB_PIXELS; i++) {
        s->ovl[i] &= 3;
    }
    fb_update_colours(s);
    return 0;
}

static const VMStateDescription vmstate_fb = {
    .name = TYPE_AVIION_FB,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = fb_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(vbl_timer, AviionFBState),
        VMSTATE_UINT32(csr0, AviionFBState),
        VMSTATE_UINT32(csr1, AviionFBState),
        VMSTATE_UINT32(stop, AviionFBState),
        VMSTATE_UINT32(cmd, AviionFBState),
        VMSTATE_UINT32(mask, AviionFBState),
        VMSTATE_UINT32(back, AviionFBState),
        VMSTATE_UINT32(lpat, AviionFBState),
        VMSTATE_UINT32(pc_wid, AviionFBState),
        VMSTATE_UINT32(data, AviionFBState),
        VMSTATE_UINT32_ARRAY(crt, AviionFBState, 3),
        VMSTATE_UINT32_ARRAY(state, AviionFBState, 2),
        VMSTATE_UINT32_ARRAY(parm, AviionFBState, 16),
        VMSTATE_UINT32_ARRAY(plt, AviionFBState, 2),
        VMSTATE_UINT32(blink, AviionFBState),
        VMSTATE_INT64(vbl_seen, AviionFBState),
        VMSTATE_UINT8(dac_addr, AviionFBState),
        VMSTATE_UINT8(dac_comp, AviionFBState),
        VMSTATE_UINT8_2DARRAY(pal, AviionFBState, 256, 3),
        VMSTATE_UINT8_2DARRAY(pal_ovl, AviionFBState, 4, 3),
        VMSTATE_UINT8_ARRAY(dac_ctl, AviionFBState, 8),
        VMSTATE_BUFFER(vram, AviionFBState),
        VMSTATE_BUFFER(ovl, AviionFBState),
        VMSTATE_END_OF_LIST()
    }
};

static void fb_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->desc = "Data General AViiON 530 colour graphics";
    dc->realize = fb_realize;
    dc->vmsd = &vmstate_fb;
    dc->user_creatable = false;
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    RESETTABLE_CLASS(oc)->phases.hold = fb_reset_hold;
}

static const TypeInfo fb_types[] = {
    {
        .name = TYPE_AVIION_FB,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(AviionFBState),
        .class_init = fb_class_init,
    },
};

DEFINE_TYPES(fb_types)
