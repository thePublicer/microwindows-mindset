/* Mindset 640x400x2 and 640x200x4 modes: packed pixels, leftmost in the highest bits,
 * and rows that follow each other in memory. Memory surfaces are the same.
 * The graphics coprocessor (GCP) fills and copies, with the routines in tandy4.c.
 */
#include <string.h>
#include "device.h"
#include "vgaplan4.h"
#include "fb.h"
#include "genmem.h"
DEFINE_applyOpR

extern unsigned int tandy_screen_segment;
extern void gcp_fill(MWCOORD x, MWCOORD y, MWCOORD w, MWCOORD h, unsigned pattern);
extern int gcp_blit(PSD d, MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
                    PSD s, MWCOORD sx, MWCOORD sy);

/* black, a color for what would be lost on black (see GdFindColor), light gray and white */
const MWPALENTRY mwstdpal2[4] = {
    RGBDEF( 0  , 0  , 0   ),
    RGBDEF( 0  , 0  , 255 ),
    RGBDEF( 192, 192, 192 ),
    RGBDEF( 255, 255, 255 )
};

static unsigned char bpp;       /* 1 or 2 */
static unsigned char xshift;    /* pixels per byte: 1 << xshift */
static unsigned char xmask;     /* pixels per byte - 1 */
static unsigned char pmask;     /* a pixel in the lowest bits */

/* four 1-bit pixels as 2-bit masks */
static const unsigned char expand[16] = {
    0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
    0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};

/* a byte with all pixels of one color */
static unsigned char solid(MWPIXELVAL c)
{
    if (bpp == 1)
        return (c & 1) ? 0xFF : 0;
    return (unsigned char)(c & 3) * 0x55;
}
static FARADDR pixeladdr(PSD p, MWCOORD x, MWCOORD y)
{
    unsigned off = (unsigned)y * p->pitch + ((unsigned)x >> xshift);

    if (p->flags & PSF_SCREEN)
        return MK_FP(tandy_screen_segment, off);
    return (FARADDR)(p->addr + off);
}
static unsigned pixelshift(MWCOORD x)
{
    unsigned n = xmask - (x & xmask);

    return bpp == 1 ? n : n << 1;
}
static MWPIXELVAL readpixel(PSD p, MWCOORD x, MWCOORD y)
{
    return (*pixeladdr(p,x,y) >> pixelshift(x)) & pmask;
}
static void putpixel(PSD p, MWCOORD x, MWCOORD y, MWPIXELVAL c, int op)
{
    FARADDR a = pixeladdr(p,x,y);
    unsigned shift = pixelshift(x);
    unsigned char old = *a;
    unsigned value = op == MWROP_COPY ? c : applyOpR(op,c,(old>>shift)&pmask);

    *a = (old & ~(pmask<<shift)) | ((value & pmask)<<shift);
}
static void drawpixel(PSD p, MWCOORD x, MWCOORD y, MWPIXELVAL c)
{
    putpixel(p,x,y,c,gr_mode);
}
/* raster modes work on each bit, so on whole bytes too. Only the bits in mask change */
static void putbyte(FARADDR a, unsigned char value, unsigned char mask)
{
    unsigned char old = *a;

    if (gr_mode != MWROP_COPY)
        value = applyOpR(gr_mode, value, old);
    *a = (old & ~mask) | (value & mask);
}
static void hline(PSD p, MWCOORD x, MWCOORD end, MWCOORD y, MWPIXELVAL c)
{
    FARADDR a;
    unsigned char cc = solid(c), first, last;
    int n;

    if (x > end)
        return;
    a = pixeladdr(p,x,y);
    n = (end >> xshift) - (x >> xshift);        /* bytes after the first */
    first = 0xFF >> (bpp == 1 ? (x & 7) : (x & 3) << 1);
    last = 0xFF << pixelshift(end);
    if (n == 0) {
        putbyte(a, cc, first & last);
        return;
    }
    putbyte(a++, cc, first);
    if (gr_mode == MWROP_COPY)
        while (--n) *a++ = cc;
    else
        while (--n) putbyte(a++, cc, 0xFF);
    putbyte(a, cc, last);
}
static void vline(PSD p, MWCOORD x, MWCOORD y, MWCOORD end, MWPIXELVAL c)
{
    FARADDR a = pixeladdr(p,x,y);
    unsigned char cc = solid(c), mask = pmask << pixelshift(x);

    for (; y <= end; y++, a += p->pitch)
        putbyte(a, cc, mask);
}
static void fillrect(PSD p, MWCOORD x1, MWCOORD y1, MWCOORD x2, MWCOORD y2, MWPIXELVAL c)
{
    if ((p->flags & PSF_SCREEN) && gr_mode == MWROP_COPY && y2 > y1 && x2 >= x1)
        gcp_fill(x1, y1, x2 - x1 + 1, y2 - y1 + 1, solid(c) * 0x101u);
    else
        gen_fillrect(p, x1, y1, x2, y2, c);
}
static void blit(PSD d, MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
                 PSD s, MWCOORD sx, MWCOORD sy, int op)
{
    MWCOORD i, j, x, y;
    MWPIXELVAL c;
    int transparent = op == MWROP_SRCTRANSCOPY;
    int backward = d==s && (dy>sy || (dy==sy && dx>sx));

    if (op > MWROP_SIMPLE_MAX) op = MWROP_COPY;
    if (op == MWROP_COPY && !transparent && gcp_blit(d, dx, dy, w, h, s, sx, sy))
        return;
    for (j=0; j<h; ++j) {
        y = backward ? h-1-j : j;
        for (i=0; i<w; ++i) {
            x = backward ? w-1-i : i;
            c = readpixel(s,sx+x,sy+y);
            if (!transparent || c != s->transcolor)
                putpixel(d,dx+x,dy+y,c,op);
        }
    }
}
/* text, see maskblit in tandy4.c: a destination byte at a time, 8 or 4 pixels */
static void maskblit(PSD p, PMWBLITPARMS gc)
{
    const unsigned char *row = (const unsigned char *)gc->data + gc->src_pitch * (unsigned)gc->srcy;
    unsigned char fg = solid(gc->fg_pixelval), bg = solid(gc->bg_pixelval);
    int per = xmask + 1, y;

    for (y = 0; y < gc->height; y++, row += gc->src_pitch) {
        FARADDR a = pixeladdr(p, gc->dstx, gc->dsty + y);
        unsigned pos = gc->srcx;                /* next source pixel */
        int skip = gc->dstx & xmask;            /* pixels left alone in the first byte */
        int left = gc->width;

        while (left > 0) {
            const MWIMAGEBITS *s = (const MWIMAGEBITS *)row + (pos >> 4);
            unsigned k = pos & 15, bits;
            int n = per - skip;                 /* pixels in this byte */
            unsigned char mask;

            if (n > left) n = left;
            bits = (unsigned)s[0] << k;
            if (k + n > 16) bits |= (unsigned)s[1] >> (16 - k);
            bits = (bits >> 8) >> skip;         /* 8 pixels from the highest bit */
            mask = ((0xFF00u >> n) & 0xFF) >> skip;
            if (bpp == 2) {
                bits = expand[(bits >> 4) & 15];
                mask = expand[mask >> 4];
            }
            if (gc->usebg)
                *a = (*a & ~mask) | (((fg & bits) | (bg & ~bits)) & mask);
            else {
                mask &= bits;
                *a = (*a & ~mask) | (fg & mask);
            }
            a++;
            pos += n;
            left -= n;
            skip = 0;
        }
    }
}
static SUBDRIVER packed12 = {
    drawpixel, readpixel, hline, vline, fillrect, blit,
    0, 0, 0, 0, maskblit
};
PSUBDRIVER mindset12_init(PSD p)
{
    bpp = p->bpp;
    xshift = bpp == 1 ? 3 : 2;
    xmask = (1 << xshift) - 1;
    pmask = (1 << bpp) - 1;
    p->pitch = p->xres >> xshift;
    p->addr = 0;
    p->size = 0;
    return &packed12;
}
