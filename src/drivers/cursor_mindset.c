/* Mouse pointer for the Mindset, drawn a byte at a time straight into screen memory.
 * All three modes have packed pixels, leftmost in the highest bits, and rows that follow
 * each other. devmouse.c does the same through DrawPixel, which takes a frame or more.
 */
#include "device.h"
#include "vgaplan4.h"
#include "gcp_mindset.h"

#define FBSEG           0xB800
#define MAXBYTES        (MWMAX_CURSOR_SIZE / 2 + 1)     /* in a row, 2 pixels per byte */

/* pixels under the pointer, as whole bytes */
static unsigned char saved[MWMAX_CURSOR_SIZE * MAXBYTES];
static unsigned int savoff, savpitch;
static int savbytes, savrows;
static unsigned char leftmask, rightmask;       /* pixels of the pointer in the outer bytes */

/* bits of a mask to pixels of 4 or 2 bits */
static const unsigned char expand4[4] = { 0, 0x0F, 0xF0, 0xFF };
static const unsigned char expand2[16] = {
    0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
    0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};

static void copybytes(unsigned int dseg, unsigned int doff, unsigned int sseg,
                      unsigned int soff, int n)
{
    __asm__ volatile (
        "push %%ds\n\t"
        "push %%es\n\t"
        "mov %%dx, %%es\n\t"
        "mov %%ax, %%ds\n\t"
        "cld\n\t"
        "rep movsb\n\t"
        "pop %%es\n\t"
        "pop %%ds"
        : "+D"(doff), "+S"(soff), "+c"(n)
        : "d"(dseg), "a"(sseg)
        : "cc", "memory");
}

static unsigned int dataseg(void)
{
    unsigned int seg;

    __asm__ ("mov %%ds, %0" : "=r"(seg));
    return seg;
}

/* restore what was under the pointer */
void mindset_hidecursor(void)
{
    unsigned int off = savoff, ds = dataseg();
    unsigned char *p = saved;
    int rows;

    for (rows = savrows; rows > 0; rows--) {
        unsigned char __far *a = (unsigned char __far *)MK_FP(FBSEG, off);
        int last = savbytes - 1;

        /* pixels beside the pointer may have been drawn since, keep them */
        p[0] = (p[0] & leftmask) | (a[0] & ~leftmask);
        p[last] = (p[last] & rightmask) | (a[last] & ~rightmask);
        copybytes(FBSEG, off, ds, (unsigned int)p, savbytes);
        off += savpitch;
        p += savbytes;
    }
    savrows = 0;
}

/* save what is under the pointer and draw it, parts may be off the screen */
void mindset_showcursor(PSD psd, MWCOORD x, MWCOORD y, int width, int height,
                        const MWIMAGEBITS *image, const MWIMAGEBITS *mask,
                        MWPIXELVALHW fg, MWPIXELVALHW bg)
{
    int bpp = psd->bpp;
    int xshift = bpp == 4 ? 1 : 4 - bpp;        /* pixels per byte: 2, 4 or 8 */
    int ppb = 1 << xshift;
    int skip = x & (ppb - 1);                   /* pixels left of the pointer in its byte */
    int first = x >> xshift;                    /* also rounds down when negative */
    int last = (x + width - 1) >> xshift;
    int words = (width + 15) >> 4;
    const unsigned char *expand = bpp == 4 ? expand4 : expand2;
    unsigned char fgbyte, bgbyte;
    unsigned int row, ds = dataseg();
    unsigned char *p = saved;
    int w, i, col;

    savrows = 0;
    if (y < 0) {
        image -= y * words;
        mask -= y * words;
        height += y;
        y = 0;
    }
    if (height > psd->yvirtres - y)
        height = psd->yvirtres - y;
    leftmask = 0xFF >> (skip * bpp);
    rightmask = 0xFF << ((-(x + width) & (ppb - 1)) * bpp);
    if (first < 0) {
        first = 0;
        leftmask = 0xFF;
    }
    if (last >= (int)psd->pitch) {
        last = psd->pitch - 1;
        rightmask = 0xFF;
    }
    if (height <= 0 || first > last)
        return;

    fgbyte = fg * (bpp == 4 ? 0x11 : bpp == 2 ? 0x55 : 0xFF);
    bgbyte = bg * (bpp == 4 ? 0x11 : bpp == 2 ? 0x55 : 0xFF);
    savpitch = psd->pitch;
    row = (unsigned int)y * savpitch;
    savoff = row + first;
    savbytes = last - first + 1;
    savrows = height;

    for (; height > 0; height--) {
        copybytes(ds, (unsigned int)p, FBSEG, row + first, savbytes);
        p += savbytes;
        col = x >> xshift;
        for (w = 0; w < words; w++, col += 16 >> xshift) {
            unsigned int m = *mask++, c = *image++;
            unsigned int m2 = 0, c2 = 0;

            if (w == words - 1)         /* no bits right of the pointer */
                m &= 0xFFFF << (-width & 15);
            if (!m)
                continue;
            if (skip) {
                m2 = m << (16 - skip);
                c2 = c << (16 - skip);
                m >>= skip;
                c >>= skip;
            }
            i = col;
            for (;;) {
                while (m) {
                    unsigned char mb = m >> (16 - ppb);

                    if (mb && i >= first && i <= last) {
                        unsigned char __far *a = (unsigned char __far *)MK_FP(FBSEG, row + i);
                        unsigned char cb = c >> (16 - ppb);

                        if (bpp != 1) {
                            mb = expand[mb];
                            cb = expand[cb];
                        }
                        *a = (*a & ~mb) | (mb & ((cb & bgbyte) | (~cb & fgbyte)));
                    }
                    m <<= ppb;
                    c <<= ppb;
                    i++;
                }
                if (!m2)
                    break;
                m = m2;
                c = c2;
                m2 = 0;
                i = col + (16 >> xshift);
            }
        }
        row += savpitch;
    }
}
