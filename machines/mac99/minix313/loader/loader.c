/*
 * Starts MinixPPC (MINIX 3.1.3 for the PowerPC, by Ingmar A. Alting, 2006) on
 * the mac99 machine. It does the work of the original boot monitor for an iBook
 * G4 (src/drivers/arch/ppc/monitor/second/bootminix.c): put the processes of
 * the system image in place, make the page table and jump to the kernel.
 *
 * The image file stays as it is. Some instructions in memory are changed for
 * this machine, where the original has the addresses of the iBook G4: the
 * screen, the registers of the disk controller, and its interrupt.
 *
 * Copyright (c) 2026 the LEMU authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

extern const u8 image[], image_end[];
void go(u32 entry, u32 *args);
void flush(u32 start, u32 end);
void tlbflush(void);

#define AOUT_ADDR 0x01400000	/* a.out headers for the kernel, 20 MB */
#define PT_ADDR   0x08000000	/* page table, 128 MB */
#define PT_SIZE   0x00200000
#define MAX_MEM   0x04000000	/* the original uses 64 MB */
#define KMEM      0x10000000	/* the kernel's data is linked to this address */
#define CLICK     0x1000
#define align(a)  (((a) + CLICK - 1) & ~(CLICK - 1))
#define PROCS     16

struct exec { u8 magic[2], flags, cpu, hdrlen, unused; u16 version;
	u32 text, data, bss, entry, total, syms, trsize, drsize, tbase, dbase, pad[2]; };
struct hdr { char name[64]; struct exec ex; };
_Static_assert(sizeof(struct exec) == 48 + 8 || sizeof(struct exec) == 48, "a.out");

static u32 sr(int n) { return n ? 0x30000000 | n * 0x10 : 0x20000000; }
static inline u32 in32le(u32 a) { u32 v; __asm__ volatile("lwbrx %0,0,%1; eieio" : "=r"(v) : "r"(a)); return v; }
static inline void out32le(u32 a, u32 v) { __asm__ volatile("stwbrx %0,0,%1; eieio" :: "r"(v), "r"(a)); }
static inline void out16le(u32 a, u16 v) { __asm__ volatile("sthbrx %0,0,%1; eieio" :: "r"(v), "r"(a)); }
static inline u8 in8(u32 a) { u8 v = *(volatile u8 *)a; __asm__ volatile("eieio"); return v; }
static inline void out8(u32 a, u8 v) { *(volatile u8 *)a = v; __asm__ volatile("eieio"); }

static u32 macio, escc;

static void putch(int c)
{
	int n = 100000;
	if (!escc) return;
	if (c == '\n') putch('\r');
	while (!(in8(escc + 0x20) & 4) && --n) ;
	out8(escc + 0x30, c);
}
static void puts_(const char *s) { while (*s) putch(*s++); }
static void hex(u32 v) { int i; for (i = 28; i >= 0; i -= 4) putch("0123456789abcdef"[v >> i & 15]); }
static void stop(const char *s) { puts_("loader: "); puts_(s); putch('\n'); for (;;) ; }

/* The main PCI bus of the UniNorth: 0xf2800000 address, 0xf2c00000 data. */
static u32 pci(int dev, int reg)
{
	out32le(0xf2800000, 1u << dev | reg);
	return in32le(0xf2c00000 + (reg & 4));
}
static void pciw(int dev, int reg, u32 v)
{
	out32le(0xf2800000, 1u << dev | reg);
	out32le(0xf2c00000 + (reg & 4), v);
}

static void copy(u32 to, const u8 *from, u32 n) { u8 *t = (u8 *)to; while (n--) *t++ = *from++; }
static void zero(u32 to, u32 n) { u8 *t = (u8 *)to; while (n--) *t++ = 0; }

static char kenv[512];
static int klen;
static void add(const char *s) { while (*s) kenv[klen++] = *s++; }
static void end(void) { kenv[klen++] = 0; }
static void addhex(u32 v) { int i, on = 0; for (i = 28; i >= 0; i -= 4) { int d = v >> i & 15;
	if (d || on || !i) { kenv[klen++] = "0123456789abcdef"[d]; on = 1; } } }

static void patch(u32 base, u32 off, u32 old, u32 new)
{
	u32 *p = (u32 *)(base + off);
	if (*p != old) { hex(off); hex(*p); stop(" unexpected instruction"); }
	*p = new;
}

int main(void)
{
	static u32 text[PROCS], data[PROCS], pend[PROCS];
	struct exec *aout = (struct exec *)AOUT_ADDR;
	u32 addr = 0, fb = 0, vga = 0, i, args[6], *pt, kpages, ide, screen;
	const u8 *p;
	int n = 0, dev;

	for (dev = 11; dev < 32; dev++) {
		u32 id = pci(dev, 0), cls = pci(dev, 8) >> 8;
		if (id == 0xffffffff) continue;
		if ((id & 0xffff) == 0x106b && cls >> 8 == 0xff00) macio = pci(dev, 0x10) & ~15u;
		if (cls >> 8 == 0x0300) { fb = pci(dev, 0x10) & ~15u; vga = pci(dev, 0x18) & ~15u; pciw(dev, 4, pci(dev, 4) | 3); }
	}
	if (macio) escc = macio + 0x13000;
	puts_("\nMinixPPC loader: mac-io "); hex(macio); puts_(" screen "); hex(fb); puts_(" regs "); hex(vga); putch('\n');
	if (!macio || !fb || !vga) stop("no mac-io or no VGA");

	/* 1024x768, 8 bits. Minix wants the screen at an address that ends with
	 * 8000: show the picture from line 32 on. */
	out16le(vga + 0x508, 0);
	out16le(vga + 0x502, 1024); out16le(vga + 0x504, 768); out16le(vga + 0x506, 8);
	out16le(vga + 0x508, 0x41);
	out16le(vga + 0x50c, 1024); out16le(vga + 0x510, 0); out16le(vga + 0x512, 32);
	screen = fb + 0x8000;

	for (p = image; p < image_end && n < PROCS; n++) {
		const struct hdr *h = (const struct hdr *)p;
		const u8 *src = p + 64 + 48;
		if (h->ex.magic[0] != 1 || h->ex.magic[1] != 3) stop("bad image");
		text[n] = addr;
		addr = align(addr + h->ex.text);
		data[n] = addr;
		/* the kernel's stack is in its own bss */
		pend[n] = align(addr + h->ex.data + h->ex.bss + (n ? h->ex.total - h->ex.data - h->ex.bss : 0));
		copy(text[n], src, h->ex.text);
		zero(text[n] + h->ex.text, data[n] - text[n] - h->ex.text);
		copy(data[n], src + h->ex.text, h->ex.data);
		zero(data[n] + h->ex.data, pend[n] - data[n] - h->ex.data);
		copy((u32)aout + n * 48, (const u8 *)&h->ex, 48);
		*(u32 *)((u32)aout + n * 48 + 28) = text[n];	/* a_syms = load address */
		hex(text[n]); putch(' '); hex(data[n]); putch(' '); hex(pend[n]); putch(' '); puts_(h->name); putch('\n');

		if (n == 0) {		/* kernel: kscreen.c, bt.c */
			patch(0, 0x14060, 0x3ca09c06, 0x3ca00000 | ((fb >> 16) + 6));
			patch(0, 0x140d0, 0x3c609c06, 0x3c600000 | ((fb >> 16) + 6));
			patch(0, 0x1ae90, 0x3ce09c00, 0x3ce00000 | fb >> 16);
			/* openpic.c: a real KeyLargo says it is made for 4 CPUs (3 in the
			 * register), LEMU's says 1 (0), and the kernel takes 0 as an error */
			patch(0, 0x1ee98, 0x5464c6fe, 0x38800003);
			/* openpic.c: edge, not level. The kernel turns an interrupt on again
			 * before the driver has looked at the disk, so level never ends */
			patch(0, 0x1e8b4, 0x64000040, 0x60000000);
			/* No debug prints. They look like a crash: "Exception, DSI for
			 * process SYSTEM" (exception.c: it maps a page for the disk
			 * driver), "dequeue() already unready process" (proc.c) and the
			 * start messages (main.c, kscreen.c). Real errors still show. */
			patch(0, 0x1240c, 0x4bff8cc1, 0x60000000);
			patch(0, 0x12424, 0x4bff8ca9, 0x60000000);
			patch(0, 0x12690, 0x4bff8a3d, 0x60000000);
			patch(0, 0x126b0, 0x4bff8a1d, 0x60000000);
			patch(0, 0x07fc4, 0x48003109, 0x60000000);
			patch(0, 0x06c18, 0x480044b5, 0x60000000);
			patch(0, 0x140ac, 0x48007515, 0x60000000);
		}
		if (n == 11) {		/* macio: via.c, for LEMU's PMU. It has no answer to
					 * "system ready": ask once, do not loop. And the number
					 * of a key event is 0x14, not 0x16 */
			patch(text[n], 0x2330, 0x4182ffe8, 0x60000000);
			patch(text[n], 0x14c4, 0x2f800016, 0x2f800014);
		}
		if (n == 10) {		/* at_wini: ata.c, for the first ATA bus of the KeyLargo */
			ide = macio + 0x20000;
			patch(text[n], 0x2a60, 0x3880003b, 0x38800022);			/* PCI id */
			patch(text[n], 0x2a94, 0x480033d1, 0x38600000);			/* it is on already */
			patch(text[n], 0x2ab0, 0x80fc0078, 0x38e01000);			/* size */
			patch(text[n], 0x2ab8, 0x80dc0074, 0x3cc00000 | ide >> 16);	/* address */
			patch(text[n], 0x2aec, 0x39282000, 0x39280000);			/* registers */
			patch(text[n], 0x2b08, 0x39082160, 0x39080160);			/* control */
			patch(text[n], 0x1ce8, 0x38600027, 0x38600000 | 13);		/* interrupt */
			patch(text[n], 0x1d04, 0x38800027, 0x38800000 | 13);
		}
		addr = pend[n];
		p = src + h->ex.text + h->ex.data;
	}
	flush(0, addr);

	add("rootdev=770"); end(); add("ramimagedev=770"); end(); add("ramsize=0"); end();
	add("processor=740"); end(); add("bus=at"); end(); add("video=vga"); end(); add("chrome=color"); end();
	add("label=AT"); end(); add("controller=c0"); end(); add("image=boot/minixppc"); end();
	add("powerpc=video(1024,0x"); addhex(screen); add(",768) openpic(-1,0x"); addhex(macio + 0x40000);
	add(",262144) macio(47,0x"); addhex(macio + 0x16000); add(",81920) pci(-1,0xf0000000,33554432)"); end();
	add("memory=0:"); addhex(addr); add(","); addhex(addr); add(":"); addhex(MAX_MEM - addr); end(); end();

	/* Page table, segments, BATs: as the original monitor leaves them. */
	pt = (u32 *)PT_ADDR;
	for (i = 0; i < PT_SIZE / 4; i++) pt[i] = 0x1ef7dead;
	kpages = (pend[0] - data[0]) / 0x1000;
	for (i = 0; i < kpages; i++) {
		u32 ea = KMEM + i * 0x1000, vsid = sr(1) & 0xffffff;
		u32 hash = (vsid & 0x7ffff) ^ (ea >> 12 & 0xffff);
		u32 *g = (u32 *)(PT_ADDR + (hash & (PT_SIZE / 64 - 1)) * 64), k;
		for (k = 0; k < 8 && g[2 * k] >> 31; k++) ;
		if (k == 8) stop("page group full");
		g[2 * k + 1] = (data[0] + i * 0x1000) | 0x10;
		g[2 * k] = 0x80000000 | vsid << 7 | (ea >> 22 & 0x3f);
	}
	__asm__ volatile("sync");
#define BAT(u, l, vu, vl) __asm__ volatile("mtspr " #u ",%0; mtspr " #l ",%1; isync" :: "r"(vu), "r"(vl))
	BAT(530, 531, 0, 0); BAT(532, 533, 0, 0); BAT(534, 535, 0, 0);
	BAT(538, 539, 0, 0); BAT(540, 541, 0, 0); BAT(542, 543, 0, 0);
	BAT(528, 529, 0xff << 2 | 2, 0x12);	/* instructions: 32 MB */
	BAT(536, 537, 0x1ff << 2 | 2, 0x12);	/* data: 64 MB */
	__asm__ volatile("sync; mtsdr1 %0; sync" :: "r"(PT_ADDR | 0x1f));
	for (i = 0; i < 16; i++) __asm__ volatile("mtsrin %0,%1" :: "r"(sr(i)), "r"(i << 28));
	tlbflush();

	puts_("starting the kernel\n");
	args[0] = sr(0); args[1] = sr(1); args[2] = (u32)kenv; args[3] = sizeof kenv;
	args[4] = AOUT_ADDR; args[5] = data[0];
	go(((struct exec *)AOUT_ADDR)->entry, args);
	return 0;
}
