/*
 * gks.c: the few GKS calls that OMRON's demos in /usr/demo/gks use, on top
 * of GMW.  OMRON's own library (OMGRAPH) was a product of its own and is not
 * on this disk.  Written for LEMU from the GKS standard and the demos.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <math.h>
#include "swindow.h"

#define NWS	8
#define NTRAN	8
#define MAXP	64
#define COPY	3		/* raster operation of GMW */

typedef struct { float x, y; } Point;
typedef struct { float x0, x1, y0, y1; } Limit;

extern char *gmw_connect();

static struct { int open, active, obj, w, h; } ws[NWS];
static Limit win[NTRAN], view[NTRAN];
static int tran, lindex = 1, mindex = 1, findex = 1;
static char *chan;

/* GMW has 16 colours: 1 red 2 green 3 blue 4 yellow 7 magenta 15 black */
static int color[] = { 15, 1, 3, 2, 7, 11, 6, 4 };
#define COLOR(i)	color[((i) - 1) & 7]

gopengks(err, mem)
char *err;
long mem;
{
	int i;

	for (i = 0; i < NTRAN; i++) {
		win[i].x0 = win[i].y0 = view[i].x0 = view[i].y0 = 0.0;
		win[i].x1 = win[i].y1 = view[i].x1 = view[i].y1 = 1.0;
	}
	return 0;
}

gclosegks()
{
	return 0;
}

gopenws(n, p, type)
int n;
Window *p;
char *type;
{
	LScrnInfo s;

	if (!chan) {
		chan = gmw_connect((char *)0);
		if (!chan) {
			printf("no GMW here: start gmw or mmw first\n");
			exit(1);
		}
		gmw_change_channel(chan);
	}
	swiqls(p, &s);
	ws[n].obj = p->sw_body.sw_graph.conid;
	ws[n].w = s.lScrnSize.width;
	ws[n].h = s.lScrnSize.height;
	ws[n].open = 1;
	return 0;
}

gclosews(n)
int n;
{
	ws[n].open = 0;
	return 0;
}

gactivatews(n)
int n;
{
	ws[n].active = 1;
	return 0;
}

gdeactivatews(n)
int n;
{
	ws[n].active = 0;
	return 0;
}

gsetwindow(n, l)
int n;
Limit *l;
{
	win[n] = *l;
	return 0;
}

gsetviewport(n, l)
int n;
Limit *l;
{
	view[n] = *l;
	return 0;
}

gselnormtran(n)
int n;
{
	tran = n;
	return 0;
}

gsetlineindex(n)
int n;
{
	lindex = n;
	return 0;
}

gsetmarkerindex(n)
int n;
{
	mindex = n;
	return 0;
}

gsetfillindex(n)
int n;
{
	findex = n;
	return 0;
}

/* world coordinates to the pixels of a window: y goes up in GKS */
static int devx(k, x)
int k;
double x;
{
	Limit *w = &win[tran], *v = &view[tran];

	x = v->x0 + (x - w->x0) / (w->x1 - w->x0) * (v->x1 - v->x0);
	return (int)(x * (ws[k].w - 1) + 0.5);
}

static int devy(k, y)
int k;
double y;
{
	Limit *w = &win[tran], *v = &view[tran];

	y = v->y0 + (y - w->y0) / (w->y1 - w->y0) * (v->y1 - v->y0);
	return (int)((1.0 - y) * (ws[k].h - 1) + 0.5);
}

gpolyline(n, p)
int n;
Point *p;
{
	int i, k;

	for (k = 0; k < NWS; k++)
		if (ws[k].active)
			for (i = 1; i < n; i++)
				bitmap_object_vector(ws[k].obj,
				    devx(k, p[i - 1].x), devy(k, p[i - 1].y),
				    devx(k, p[i].x), devy(k, p[i].y),
				    COPY, COLOR(lindex));
	gmw_sync();	/* send it: the demos wait for a key without a call */
	return 0;
}

gpolymarker(n, p)
int n;
Point *p;
{
	int i, k, x, y, c = COLOR(mindex), t = (mindex - 1) % 5;
#define V bitmap_object_vector
#define M(a, b, d, e) V(ws[k].obj, x + (a), y + (b), x + (d), y + (e), COPY, c)

	for (k = 0; k < NWS; k++)
		if (ws[k].active)
			for (i = 0; i < n; i++) {
				x = devx(k, p[i].x);
				y = devy(k, p[i].y);
				if (t == 0 || t == 1) {		/* + and * */
					M(-4, 0, 4, 0);
					M(0, -4, 0, 4);
				}
				if (t == 1 || t == 2) {		/* and x */
					M(-3, -3, 3, 3);
					M(-3, 3, 3, -3);
				}
				if (t == 3) {			/* box */
					M(-3, -3, 3, -3);
					M(3, -3, 3, 3);
					M(3, 3, -3, 3);
					M(-3, 3, -3, -3);
				}
				if (t == 4) {			/* diamond */
					M(-4, 0, 0, -4);
					M(0, -4, 4, 0);
					M(4, 0, 0, 4);
					M(0, 4, -4, 0);
				}
			}
	gmw_sync();
	return 0;
}

/* fill a polygon without holes or dents, line by line, and draw its edge */
static fill(k, n, x, y)
int k, n, *x, *y;
{
	int i, j, l, r, t, v, lo, hi;

	lo = hi = y[0];
	for (i = 1; i < n; i++) {
		if (y[i] < lo)
			lo = y[i];
		if (y[i] > hi)
			hi = y[i];
	}
	for (v = lo; v <= hi; v++) {
		l = 32767;
		r = -32767;
		for (i = 0; i < n; i++) {
			j = (i + 1) % n;
			if ((y[i] < v && y[j] < v) || (y[i] > v && y[j] > v))
				continue;
			if (y[i] == y[j]) {
				t = x[j];
				if (t < l)
					l = t;
				if (t > r)
					r = t;
				t = x[i];
			} else
				t = x[i] + (x[j] - x[i]) * (v - y[i]) / (y[j] - y[i]);
			if (t < l)
				l = t;
			if (t > r)
				r = t;
		}
		if (l <= r)
			bitmap_object_vector(ws[k].obj, l, v, r, v, COPY, COLOR(findex - 1));
	}
	for (i = 0; i < n; i++) {
		j = (i + 1) % n;
		bitmap_object_vector(ws[k].obj, x[i], y[i], x[j], y[j], COPY, 15);
	}
}

gfillarea(n, p)
int n;
Point *p;
{
	int i, k, x[MAXP], y[MAXP];

	if (n > MAXP)
		n = MAXP;
	for (k = 0; k < NWS; k++)
		if (ws[k].active) {
			for (i = 0; i < n; i++) {
				x[i] = devx(k, p[i].x);
				y[i] = devy(k, p[i].y);
			}
			fill(k, n, x, y);
		}
	gmw_sync();
	return 0;
}

/* a piece of a pie: its middle, where the arc begins and where it ends */
gfan(p)
Point *p;
{
	Point q[MAXP];
	double r, a, b;
	int i, n;

	a = atan2((double)(p[1].y - p[0].y), (double)(p[1].x - p[0].x));
	b = atan2((double)(p[2].y - p[0].y), (double)(p[2].x - p[0].x));
	if (b < a - 0.0001)
		b += 2 * 3.14159265;
	r = hypot((double)(p[1].x - p[0].x), (double)(p[1].y - p[0].y));
	n = (int)((b - a) * 9.0) + 1;
	if (n > MAXP - 2)
		n = MAXP - 2;
	q[0] = p[0];
	for (i = 0; i <= n; i++) {
		q[i + 1].x = p[0].x + r * cos(a + (b - a) * i / n);
		q[i + 1].y = p[0].y + r * sin(a + (b - a) * i / n);
	}
	if (b - a > 0.001)
		gfillarea(n + 2, q);
	return 0;
}

ggdp(n, p, f, data)
int n;
Point *p;
int (*f)();
char *data;
{
	return (*f)(p);
}
