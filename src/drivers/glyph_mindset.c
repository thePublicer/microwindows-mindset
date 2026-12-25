/* Text for the Mindset's modes of 1, 2 and 4 bits per pixel, on the screen or in memory,
 * and pixels of GrArea at the end.
 *
 * A glyph is drawn in columns of one word, 16, 8 or 4 pixels: for every row the pixels of the
 * column are rotated to the lowest bits of a word and expanded with a table. The highest bits
 * of a byte are the leftmost pixels, and the first byte of a word has its left half.
 */
#include "device.h"
#include "vgaplan4.h"
#include "genmem.h"

extern unsigned int tandy_screen_segment;

/* four 1-bit pixels as 2-bit masks, in a byte */
static const unsigned char expand2[16] = {
    0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
    0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};
/* and as 4-bit masks, in a word */
static const unsigned int expand4[16] = {
    0x0000, 0x0F00, 0xF000, 0xFF00, 0x000F, 0x0F0F, 0xF00F, 0xFF0F,
    0x00F0, 0x0FF0, 0xF0F0, 0xFFF0, 0x00FF, 0x0FFF, 0xF0FF, 0xFFFF
};

/* a column, in memory for the loops below */
static unsigned int srcpitch, dstpitch;
static unsigned int pixels;             /* bits of the column in a rotated row */
static unsigned int dstmask;            /* bits of the column in the destination */
static unsigned int fgword, bgword;
static unsigned int diff;               /* fgword ^ bgword */
/* expand2 and expand4 in the colors, for text with background */
static unsigned char color2[16];
static unsigned int color4[16];

/* next row of the glyph to AX or BX, pixels in the lowest bits */
#define FETCH(reg) \
        "1:\n\t" \
        "mov (%%si), %%" reg "\n\t" \
        "add %[srcpitch], %%si\n\t" \
        "rol %%cl, %%" reg "\n\t" \
        "and %[pixels], %%" reg "\n\t"
/* 8 pixels in AL to a word in AX, tab is a table of bytes */
#define EXPAND2(tab) \
        "mov %%al, %%bl\n\t" \
        "and $15, %%bx\n\t" \
        "mov " tab "(%%bx), %%ah\n\t" \
        "mov %%al, %%bl\n\t" \
        "shr %%bl\n\t" \
        "shr %%bl\n\t" \
        "shr %%bl\n\t" \
        "shr %%bl\n\t" \
        "mov " tab "(%%bx), %%al\n\t"
/* AX is what goes to the bits in dstmask */
#define STORE \
        "xor %%es:(%%di), %%ax\n\t" \
        "and %[dstmask], %%ax\n\t" \
        "xor %%ax, %%es:(%%di)\n\t"
/* AX has the bits that get the foreground color */
#define STOREFG \
        "mov %%es:(%%di), %%dx\n\t" \
        "xor %[fgword], %%dx\n\t" \
        "and %%dx, %%ax\n\t" \
        "xor %%ax, %%es:(%%di)\n\t"
#define NEXT \
        "add %[dstpitch], %%di\n\t" \
        "dec %%ch\n\t" \
        "jnz 1b"

#define LOOP(code) \
    __asm__ volatile ( \
        "push %%es\n\t" \
        "mov %%ax, %%es\n" \
        code \
        "\n\tpop %%es" \
        : "+S"(src), "+D"(off), "+c"(count), "+a"(ax) \
        : [srcpitch]"m"(srcpitch), [dstpitch]"m"(dstpitch), [pixels]"m"(pixels), \
          [dstmask]"m"(dstmask), [fgword]"m"(fgword), [bgword]"m"(bgword), \
          [diff]"m"(diff), [color2]"m"(color2), [color4]"m"(color4), \
          [expand2]"m"(expand2), [expand4]"m"(expand4) \
        : "bx", "dx", "cc", "memory")

/* rotate is how far the rows are rotated to the left, height is at most 255 */
static void column(const unsigned char *src, unsigned int seg, unsigned int off,
                   unsigned int rotate, unsigned int height, int bpp, int usebg)
{
    unsigned int count = (height << 8) | rotate;
    unsigned int ax = seg;

    if (bpp == 4) {
        if (!usebg)
            LOOP(FETCH("bx") "mov %[expand4](%%bx), %%ax\n\t" STOREFG NEXT);
        else if (dstmask == 0xFFFF)
            LOOP(FETCH("bx") "mov %[color4](%%bx), %%ax\n\t" "mov %%ax, %%es:(%%di)\n\t" NEXT);
        else
            LOOP(FETCH("bx") "mov %[color4](%%bx), %%ax\n\t" STORE NEXT);
    } else if (bpp == 2) {
        if (!usebg)
            LOOP(FETCH("ax") EXPAND2("%[expand2]") STOREFG NEXT);
        else
            LOOP(FETCH("ax") EXPAND2("%[color2]") STORE NEXT);
    } else {
        if (!usebg)
            LOOP(FETCH("ax") "xchg %%al, %%ah\n\t" STOREFG NEXT);
        else
            LOOP(FETCH("ax") "xchg %%al, %%ah\n\t" "and %[diff], %%ax\n\t"
                "xor %[bgword], %%ax\n\t" STORE NEXT);
    }
}

/* colors as words of pixels */
static void setcolors(MWPIXELVAL fg, MWPIXELVAL bg, int bpp)
{
    static int oldbpp;
    static const unsigned int unit[5] = { 0, 0xFFFF, 0x5555, 0, 0x1111 };
    unsigned int mask = (1 << bpp) - 1;
    unsigned int f = ((unsigned int)fg & mask) * unit[bpp];
    unsigned int b = ((unsigned int)bg & mask) * unit[bpp];
    int i;

    if (bpp == oldbpp && f == fgword && b == bgword)
        return;
    oldbpp = bpp;
    fgword = f;
    bgword = b;
    diff = f ^ b;
    for (i = 0; i < 16; i++) {
        color2[i] = b ^ (diff & expand2[i]);
        color4[i] = b ^ (diff & expand4[i]);
    }
}

/*
 * Draw a 1-bit glyph, in words with the leftmost pixel in the highest bit. 0 bits are
 * left alone, or drawn in the background color with usebg. The engine has clipped it.
 */
void mindset_glyph(PSD p, PMWBLITPARMS gc)
{
    int bpp = p->bpp;
    int log = bpp >> 1;                         /* log2 of bpp */
    unsigned int perbyte = 8 >> log, perword = 16 >> log;
    const unsigned char *row = (const unsigned char *)gc->data +
        gc->src_pitch * (unsigned int)gc->srcy;
    unsigned int dst = (unsigned int)gc->dsty * p->pitch;
    unsigned int seg = tandy_screen_segment;
    unsigned int x = gc->dstx, srcx = gc->srcx;
    int left;

    if (!(p->flags & PSF_SCREEN)) {
        dst += (unsigned int)p->addr;
        __asm__ ("mov %%ds, %0" : "=r"(seg));
    }
    setcolors(gc->fg_pixelval, gc->bg_pixelval, bpp);
    srcpitch = gc->src_pitch;
    dstpitch = p->pitch;

    for (left = gc->width; left > 0; ) {
        const unsigned char *src = row + ((srcx >> 4) << 1);
        unsigned int off = dst + (x >> (3 - log));
        unsigned int skip = x & (perbyte - 1);  /* pixels left alone in the word */
        unsigned int n = perword - skip;        /* and drawn */
        unsigned int in = srcx & 15;
        unsigned int bits, rotate;
        int height;

        if (n > left)
            n = left;
        if (n > 16 - in)
            n = 16 - in;
        if (skip + n <= perbyte && x >= perbyte) {
            off--;                              /* not beyond the last byte of the screen */
            skip += perbyte;
        }
        /* the n pixels in the lowest perword bits */
        bits = (0xFFFFU >> (16 - n)) << (perword - skip - n);
        rotate = (in + perword - skip) & 15;
        pixels = bits;
        if (bpp == 4) {
            dstmask = expand4[bits];
            pixels <<= 1;                       /* index of words */
            rotate = (rotate + 1) & 15;
        } else if (bpp == 2)
            dstmask = expand2[bits >> 4] | (expand2[bits & 15] << 8);
        else
            dstmask = (bits >> 8) | (bits << 8);

        for (height = gc->height; height > 0; height -= 255) {
            column(src, seg, off, rotate, height > 255 ? 255 : height, bpp, gc->usebg);
            if (height > 255) {
                src += 255 * srcpitch;
                off += 255 * dstpitch;
            }
        }
        x += n;
        srcx += n;
        left -= n;
    }
}

/* Draw pixels that have a byte each, for GdArea. */
void mindset_area(PSD p, PMWBLITPARMS gc)
{
    int bpp = p->bpp;
    int log = 3 - (bpp >> 1);                   /* log2 of pixels in a byte */
    unsigned int last = (1 << log) - 1;
    const unsigned char *row = (const unsigned char *)gc->data +
        gc->src_pitch * (unsigned int)gc->srcy + gc->srcx;
    unsigned int dst = (unsigned int)gc->dsty * p->pitch + ((unsigned int)gc->dstx >> log);
    unsigned int seg = tandy_screen_segment;
    int height;

    if (!(p->flags & PSF_SCREEN)) {
        dst += (unsigned int)p->addr;
        __asm__ ("mov %%ds, %0" : "=r"(seg));
    }
    for (height = gc->height; height > 0; height--) {
        const unsigned char *src = row;
        unsigned int off = dst, x = gc->dstx;
        int left = gc->width;

        while (left > 0) {
            unsigned int n = last + 1, value = 0, mask = 0;

            if (bpp == 4 && !(x & 1) && left > 1) {
                n = left >> 1;
                left &= 1;
                __asm__ volatile (
                    "push %%es\n\t"
                    "push %%ds\n\t"
                    "mov %3, %%es\n\t"
                    "push %%ss\n\t"           /* the compiler may use DS for the screen */
                    "pop %%ds\n\t"
                    "cld\n"
                    "1:\tlodsw\n\t"
                    "shl %%al\n\t"
                    "shl %%al\n\t"
                    "shl %%al\n\t"
                    "shl %%al\n\t"
                    "or %%ah, %%al\n\t"
                    "stosb\n\t"
                    "loop 1b\n\t"
                    "pop %%ds\n\t"
                    "pop %%es"
                    : "+S"(src), "+D"(off), "+c"(n) : "r"(seg) : "ax", "cc", "memory");
                x = 0;
                continue;
            }
            do {                                /* a byte */
                value <<= bpp;
                mask <<= bpp;
                if (n + (x & last) <= last + 1 && left > 0) {
                    value |= *src++;
                    mask |= (1 << bpp) - 1;
                    left--;
                }
            } while (--n);
            {
                FARADDR a = MK_FP(seg, off);

                *a = (*a & ~mask) | value;
            }
            off++;
            x = 0;
        }
        row += gc->src_pitch;
        dst += p->pitch;
    }
}
