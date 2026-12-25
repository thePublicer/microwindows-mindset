/*
 * nxjpeg - Nano-X JPEG viewer for VGA (optimized for low memory and ELKS)
 *
 * Uses PicoJPEG (MCU-by-MCU) and draws to a Nano-X VGA window. 
 * Nano X on VGA supports only 16 colors.
 * 
 * - Always decodes JPEG in "bands" (one MCU row at a time).
 * - Decodes to per-pixel palette indices (0-15) with a table of the closest
 *   colors in the EGA 16 palette, or in the screen's palette if it is smaller,
 *   then optionally smooths using neighboring bands to stabilize colors.
 * - Optional 4-level grayscale mode (-g) using VGA gray entries:
 *   indices 0, 8, 7, 15.
 * - Optional 8-level grayscale mode (-g -8) using 8 VGA gray entries
 * - Draws only what has to be redrawn and is on the screen, and decodes no
 *   more of the image than that needs.
 * - Shrinks images that are larger than the screen, unless -f is given.
 * - Logs to /tmp/nxjpeg.log
 *
 * Input JPEG image must be:
 * - baseline (SOF0), non-progressive, Huffman-coded, 8×8 DCT blocks,
 *   no arithmetic coding, no restart markers
 * - larger images than the screen are shrunk, but smaller ones are faster
 * - on Linux use:
 *   convert input.png -resize 400x400\> -colorspace RGB -strip \
 *           -sampling-factor 1x1 -define jpeg:dct-method=integer \
 *           -quality 85 -interlace none -depth 8 -type truecolor \
 *           -compress JPEG output.jpg
 *
 * Modes:
 *   Color (default):
 *     - Band-based renderer (2 bands, 1 is rendered)
 *     - EGA 16-color mapping
 *     - optional smoothing:
 *         -s0: off
 *         -s1: mild (default)
 *         -s2: medium
 *         -s3: strong
 *
 *   Grayscale (-g), the fastest:
 *     - 4 or 8 gray colors
 *     	   -default 4-level grayscale with colors (0, 8, 7, 15) 
 *         -8 option sets 8 gray colors (-m -8) improving image quality
 *     - No smoothing (keeps original sharp look)
 *
 *     - -m is accepted for compatibility and changes nothing
 *
 * For slow systems (rendering speed fast -> slow):
 *    -g (grayscale)
 *    -s0 (color, no smoothing)
 *    -s1 (default for color, smoothing level 1)
 *    -s2, -s3 (stronger smoothing, much slower)
 *
 * This program uses code or is inspired by:
 *   - https://github.com/rafael2k/elks-viewer
 *   - https://github.com/richgel999/picojpeg
 * 
 * Author(s): Anton ANDREEV
 * 
 * History:
 *   3/12/2025 version 1.0
 *   7/12/2025 version 1.1 added 8 color gray scaled mode
 *   25/12/2025 version 1.2 faster, no separate renderer for -m
 *   25/12/2025 version 1.3 shrinks images to fit the screen
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MWINCLUDECOLORS
#include "nano-X.h"
#include "nanowm.h"
#include "picojpeg.h"
#include <arch/io.h>   // for outb()
#include <unistd.h>
#include <sys/time.h>

#define MAX_WIDTH   620
#define MAX_HEIGHT  460
#define LEFT_WINDOW_MARGIN 110
#define MAX_AREA_W  320		/* a row in one request, see MAXREQUESTSZ */

/* Max MCU height from picojpeg is 16 (H2V2) */
#define MAX_MCU_H   16
#define MAX_ROWBUF  (MAX_WIDTH * MAX_MCU_H)

/* Logging */
static FILE *logfp = NULL;
#define LOG(fmt, ...) \
    do { if (logfp) { fprintf(logfp, fmt "\n", ##__VA_ARGS__); fflush(logfp);} } while (0)

/* System palette */
static GR_PALETTE pal;
static unsigned char pixel_from_index[16];	/* on the screen */

/* Smoothing parameter */
static int smoothing = 1;

/* Grayscale flag (-g) */
static int use_gray = 0;

/* Full size flag (-f) */
static int full_size = 0;

/* 8-gray-level flag (-8) */
static int use_gray8 = 0;

/* EGA 16-color palette (unchanged) */
static const struct { unsigned char r, g, b; } ega16[16] = {
    { 0,   0,   0 }, { 0,   0,   128 }, { 0,   128, 0 },   { 0,   128, 128 },
    { 128, 0,   0 }, { 128, 0,   128 }, { 128, 64,  0 },   { 192, 192, 192 },
    { 128, 128, 128 }, { 0, 0, 255 },  { 0, 255, 0 },      { 0, 255, 255 },
    { 255, 0, 0 },  { 255, 0, 255 },  { 255, 255, 0 },     { 255, 255, 255 }
};

/* JPEG wrapper */
typedef struct { FILE *fp; } JPEG_FILE;

//static int fixed_colors[5] = { 0, 7, 8, 15, 14 };

/* Callback for PicoJPEG */
static unsigned char
pjpeg_need_bytes_callback(unsigned char *buf, unsigned char size,
                          unsigned char *actual, void *userdata)
{
    JPEG_FILE *jf = (JPEG_FILE *)userdata;
    size_t n = fread(buf, 1, size, jf->fp);
    if (n == 0 && ferror(jf->fp)) {
        *actual = 0;
        return PJPG_STREAM_READ_ERROR;
    }
    *actual = (unsigned char)n;
    return 0;
}

/* ----------------------------------------------------------- */
/* Quantization (for -g)                                       */
/* ----------------------------------------------------------- */

/* 4-level mapping */
static inline unsigned char quantize_gray4(unsigned char g)
{
    if (g < 64)   return 0;
    if (g < 128)  return 8;
    if (g < 192)  return 7;
    return 15;
}

/* 8-level grayscale quantizer */
static inline unsigned char quantize_gray8(unsigned char g)
{
    if (g < 32)   return 0;    /* black */
    if (g < 80)   return 1;    /* 64 */
    if (g < 112)  return 2;    /* 96 */
    if (g < 144)  return 8;    /* 128 (existing medium gray) */
    if (g < 176)  return 3;    /* 160 */
    if (g < 208)  return 7;    /* 192 (existing light gray) */
    if (g < 240)  return 4;    /* 224 */
    return 15;                 /* white */
}

/* ----------------------------------*/
/* VGA DAC grayscale palette loader  */
/* ----------------------------------*/
static void vga_set_palette(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    r >>= 2; g >>= 2; b >>= 2;
    outb(index, 0x3C8);
    outb(r,     0x3C9);
    outb(g,     0x3C9);
    outb(b,     0x3C9);
}

static void load_gray8_palette(void)
{
    vga_set_palette(1, 64,  64,  64);
    vga_set_palette(2, 96,  96,  96);
    vga_set_palette(3, 160, 160, 160);
    vga_set_palette(4, 224, 224, 224);
}

/* ----------------------------------------------------------- */
/* Tables from Y, Cb and Cr to pixels                          */
/* ----------------------------------------------------------- */

/* R = Y + red[Cr], G = Y - green[Cb] - green2[Cr] and B = Y + blue[Cb] */
static short red_cr[256], green_cb[256], green_cr[256], blue_cb[256];

/* R, G and B are limited to 0-255 and reduced to 4 bits with these, which have room for
 * all sums. The bits are where close_color needs them. */
#define MAXSUM 228
static unsigned short red_bits[MAXSUM + 256 + MAXSUM];
static unsigned char green_bits[MAXSUM + 256 + MAXSUM];
static unsigned char blue_bits[MAXSUM + 256 + MAXSUM];

/* pixels for 4 bits of R, G and B, found when they are first used */
#define UNKNOWN 0xFF
static unsigned char close_color[16*16*16];
static unsigned char gray_pixel[256];		/* pixels for Y with -g */

/* closest of the 16 or fewer colors, distances are from make_tables() */
static unsigned int dist[3][16][16];
static int ncolors;

static unsigned char closest(unsigned r, unsigned g, unsigned b)
{
    const unsigned int *dr = dist[0][r], *dg = dist[1][g], *db = dist[2][b];
    unsigned int bestdist = 0xFFFF;
    int best = 0;

    for (int i = 0; i < ncolors; i++) {
        unsigned int d = *dr++ + *dg++ + *db++;
        if (d < bestdist) { bestdist = d; best = i; }
    }
    return pixel_from_index[best];
}

static void make_tables(void)
{
    int i, v;

    ncolors = pal.count < 16 ? pal.count : 16;
    for (i = 0; i < ncolors; i++) {
        GR_PIXELVAL pixel;

        GrFindColor(GR_RGB(pal.palette[i].r, pal.palette[i].g, pal.palette[i].b), &pixel);
        pixel_from_index[i] = (unsigned char)pixel;
    }

    /* the squares are divided by 16 to fit in 16 bits */
    for (v = 0; v < 16; v++) {
        for (i = 0; i < ncolors; i++) {
            int c = v * 16 + 8;
            long dr = c - (ncolors < 16 ? pal.palette[i].r : ega16[i].r);
            long dg = c - (ncolors < 16 ? pal.palette[i].g : ega16[i].g);
            long db = c - (ncolors < 16 ? pal.palette[i].b : ega16[i].b);
            dist[0][v][i] = (unsigned int)(dr*dr*3 >> 4);
            dist[1][v][i] = (unsigned int)(dg*dg*6 >> 4);
            dist[2][v][i] = (unsigned int)(db*db >> 4);
        }
    }

    if (use_gray) {
        for (i = 0; i < 256; i++) {
            if (ncolors < 16)
                gray_pixel[i] = closest(i >> 4, i >> 4, i >> 4);
            else if (use_gray8)
                gray_pixel[i] = quantize_gray8(i);
            else
                gray_pixel[i] = pixel_from_index[quantize_gray4(i)];
        }
        return;
    }

    memset(close_color, UNKNOWN, sizeof(close_color));

    for (i = 0; i < 256; i++) {
        red_cr[i]   = i + ((i * 103U) >> 8) - 179;
        green_cb[i] = ((i * 88U) >> 8) - 44;
        green_cr[i] = ((i * 183U) >> 8) - 91;
        blue_cb[i]  = i + ((i * 198U) >> 8) - 227;
    }
    for (i = 0; i < MAXSUM + 256 + MAXSUM; i++) {
        v = i - MAXSUM;
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        red_bits[i] = (v >> 4) << 8;
        green_bits[i] = v & 0xF0;
        blue_bits[i] = v >> 4;
    }
}

/* ----------------------------------------------------------- */
/* The part of the image that is drawn, x2 and y2 are after it */
/* ----------------------------------------------------------- */
typedef struct { int x1, y1, x2, y2; } AREA;

/* Position of a window on the screen */
static void window_position(GR_WINDOW_ID wid, GR_COORD *x, GR_COORD *y)
{
    GR_WINDOW_INFO wi;

    *x = *y = 0;
    while (wid && wid != GR_ROOT_WINDOW_ID) {
        GrGetWindowInfo(wid, &wi);
        *x += wi.x;
        *y += wi.y;
        wid = wi.parent;
    }
}

#if SCREEN_MINDSET
#define DrawPixels(wid, gc, x, y, w, h, buf, pitch) \
    GrArea(wid, gc, x, y, w, h, (void *)(buf), MWPF_PALETTE)
#else
/* GrArea is not in every server, so draw lines of one color */
static GR_COLOR color_of(unsigned char pixel)
{
    return GR_RGB(pal.palette[pixel].r, pal.palette[pixel].g, pal.palette[pixel].b);
}

static void EmuGrArea(GR_WINDOW_ID wid, GR_GC_ID gc,
                      GR_COORD x, GR_COORD y,
                      GR_SIZE w, GR_SIZE h,
                      const unsigned char *buf,
                      GR_SIZE pitch)
{
    if (w == 0 || h == 0)
        return;

    for (int iy = 0; iy < (int)h; iy++) {
        const unsigned char *row = buf + iy * pitch;

        int run_start = 0;
        unsigned char run_idx = row[0];

        for (int ix = 1; ix < (int)w; ix++) {
            if (row[ix] != run_idx) {
                GrSetGCForeground(gc, color_of(run_idx));
                GrLine(wid, gc,
                       x + run_start, y + iy,
                       x + ix - 1,    y + iy);

                run_start = ix;
                run_idx = row[ix];
            }
        }

        GrSetGCForeground(gc, color_of(run_idx));
        GrLine(wid, gc,
               x + run_start,  y + iy,
               x + (int)w - 1, y + iy);
    }
}
#define DrawPixels EmuGrArea
#endif

/* Rows of pixels of the area to the server */
static void draw_rows(GR_WINDOW_ID wid, GR_GC_ID gc, const AREA *area,
                      const unsigned char *band, unsigned pitch, int band_y, int band_h)
{
    for (int y = band_y; y < band_y + band_h && y < area->y2; y++, band += pitch) {
        if (y < area->y1)
            continue;
        for (int x = area->x1; x < area->x2; ) {
            int w = area->x2 - x;

            if (w > MAX_AREA_W)
                w = MAX_AREA_W;
            DrawPixels(wid, gc, x, y, w, 1, band + x, w);
            x += w;
        }
    }
}

/* ----------------------------------------------------------- */
/* Band decoding + neighborhood smoothing                      */
/* ----------------------------------------------------------- */

/*
 * Pixels of w values of Y with the same color. red, green and blue point into the tables
 * at the offsets of the color.
 */
static void color_run(const unsigned char *yp, unsigned char *dst, unsigned w,
                      const unsigned short *red, const unsigned char *green,
                      const unsigned char *blue)
{
    do {
        unsigned v, c;

#ifdef __ia16__
        __asm__ (
            "mov %2, %%bx\n\t"
            "mov (%%bx), %%bl\n\t"
            "xor %%bh, %%bh\n\t"
            "mov %%bx, %%ax\n\t"
            "add %%bx, %%bx\n\t"
            "add %3, %%bx\n\t"
            "mov (%%bx), %%cx\n\t"
            "mov %%ax, %%bx\n\t"
            "add %4, %%bx\n\t"
            "or (%%bx), %%cl\n\t"
            "mov %%ax, %%bx\n\t"
            "add %5, %%bx\n\t"
            "or (%%bx), %%cl\n\t"
            "mov %%cx, %%bx\n\t"
            "mov %6(%%bx), %%al"
            : "=&c"(c), "=&a"(v) : "S"(yp), "g"(red), "g"(green), "g"(blue), "m"(close_color)
            : "bx", "cc");
        yp++;
        v &= 0xFF;
#else
        v = *yp++;
        c = red[v] | green[v] | blue[v];
        v = close_color[c];
#endif
        if (v == UNKNOWN)
            v = close_color[c] = closest(c >> 8, (c >> 4) & 15, c & 15);
        *dst++ = v;
    } while (--w);
}

/*
 * Pixels of one block in color, w x h of them. shift is 1 if two pixels of a row share a sample of
 * chroma, and with half two rows do. flat is for the same color everywhere.
 */
static void color_block(const unsigned char *yp, const unsigned char *cbp,
                        const unsigned char *crp, int shift, int half,
                        int flat, unsigned char *dst, unsigned pitch, unsigned w, unsigned h)
{
    const unsigned short *red = red_bits;
    const unsigned char *green = green_bits, *blue = blue_bits;
    unsigned lastcb = 256, lastcr = 256;

    for (unsigned y = 0; y < h; y++) {
        unsigned x = 0;

        while (x < w) {
            unsigned c = x >> shift, start = x;
            unsigned cb = cbp[c], cr = crp[c];

            if (cb != lastcb || cr != lastcr) {
                lastcb = cb;
                lastcr = cr;
                red = red_bits + MAXSUM + red_cr[cr];
                green = green_bits + MAXSUM - green_cb[cb] - green_cr[cr];
                blue = blue_bits + MAXSUM + blue_cb[cb];
            }
            if (flat)
                x = w;
            else
                do {
                    x += 1 + shift;
                    c++;
                } while (x < w && cbp[c] == cb && crp[c] == cr);
            if (x > w)
                x = w;
            color_run(yp + start, dst + start, x - start, red, green, blue);
        }
        yp += 8;
        dst += pitch;
        if (!half || (y & 1)) {
            cbp += 8;
            crp += 8;
        }
    }
}

/* ----------------------------------------------------------- */
/* Size of the picture                                         */
/* ----------------------------------------------------------- */
static unsigned image_w, image_h;       /* as drawn */

/* The decoder divides the size by 2, 4 or 8, the shift is for that. The rest is done by leaving
 * out or repeating columns and rows: these have the decoder's one for each that is drawn. */
static unsigned char x_shift, y_shift;
static unsigned short x_from[MAX_WIDTH], y_from[MAX_HEIGHT];

/* Set the tables for one direction, returns the shift */
static unsigned char make_map(unsigned short *from, unsigned size, unsigned drawn, int shrink)
{
    unsigned char shift = 0;

    if (!shrink) {
        for (unsigned i = 0; i < drawn; i++)
            from[i] = i;
        return 0;
    }
    /* better repeat every fifth than leave out nearly every second */
    while (shift < 3 && (unsigned long)(size >> (shift + 1)) * 5 >= (unsigned long)drawn * 4)
        shift++;
    for (unsigned i = 0; i < drawn; i++)
        from[i] = (unsigned long)(2 * i + 1) * size / ((unsigned long)drawn * 2) >> shift;
    return shift;
}

/* Find the size for an image of w x h on a screen of cols x rows */
static void fit_image(unsigned w, unsigned h, unsigned cols, unsigned rows)
{
    unsigned max_w = cols - CXFRAME, max_h = rows - CYFRAME - CYCAPTION;
    int shrink = 0;

    if (max_w > MAX_WIDTH) max_w = MAX_WIDTH;
    if (max_h > MAX_HEIGHT) max_h = MAX_HEIGHT;
    image_w = w;
    image_h = h;
    if (!full_size && (w > max_w || h > max_h)) {
        /* The screen is 4:3 and its pixels may not be square: a row is as high as
         * pixel_h / pixel_w columns are wide. Keep the shape of the image. */
        unsigned long pixel_w = 4UL * rows, pixel_h = 3UL * cols;

        shrink = 1;
        image_w = w < max_w ? w : max_w;
        image_h = (unsigned long)image_w * h / w * pixel_w / pixel_h;
        if (image_h > max_h) {
            image_h = max_h;
            image_w = (unsigned long)max_h * w / h * pixel_h / pixel_w;
        }
        if (!image_w) image_w = 1;
        if (!image_h) image_h = 1;
    }
    if (image_w > MAX_WIDTH) image_w = MAX_WIDTH;
    if (image_h > MAX_HEIGHT) image_h = MAX_HEIGHT;
    x_shift = make_map(x_from, w, image_w, shrink);
    y_shift = make_map(y_from, h, image_h, shrink);
}

/* The first row that is drawn from a MCU-row, or the end of the image. row is one before it. */
static unsigned first_row(const pjpeg_image_info_t *info, unsigned mcu_row, unsigned row)
{
    unsigned y = mcu_row * (info->m_MCUHeight >> y_shift);

    while (row < image_h && y_from[row] < y)
        row++;
    return row;
}

/*
 * Decode one MCU-row into a band buffer, which gets pixels.
 *
 * info  - PicoJPEG image info
 * width - pixels per row in the buffer, those to the right are not needed
 * row, rows - which rows of the drawn image it has
 *
 * Returns 0 on success, or a PicoJPEG error code.
 */
static int
decode_band_row(const pjpeg_image_info_t *info, unsigned width, unsigned row, unsigned rows,
                unsigned char *dst_band)
{
    unsigned blocks_x = info->m_MCUWidth >> 3;
    unsigned blocks_y = info->m_MCUHeight >> 3;
    unsigned block_w = 8 >> x_shift, block_h = 8 >> y_shift;
    int gray = use_gray || info->m_scanType == PJPG_GRAYSCALE;
    unsigned char chroma_flat = 3 << (blocks_x * blocks_y);
    unsigned px = 0, from_x = 0;
    unsigned from_y = rows ? y_from[row] / (block_h * blocks_y) * (block_h * blocks_y) : 0;

    if (!rows)
        width = 0;
    if (gray && !use_gray) {		/* no color in the image */
        memset(gMCUBufCb, 128, sizeof(gMCUBufCb));
        memset(gMCUBufCr, 128, sizeof(gMCUBufCr));
    }
    pjpeg_set_planes(use_gray ? PJPG_LUMA : PJPG_LUMA | PJPG_CHROMA);

    for (int mx = 0; mx < info->m_MCUSPerRow; mx++) {
        int rc;

        if (px >= width)
            pjpeg_set_planes(0);
        rc = pjpeg_decode_mcu();
        if (rc == PJPG_NO_MORE_BLOCKS)
            return 0;
        if (rc)
            return rc;

        for (unsigned bx = 0; bx < blocks_x && px < width; bx++, from_x += block_w) {
            const unsigned short *cols = x_from + px;
            unsigned char *dst = dst_band + px;
            unsigned w = 0, y = 0;

            while (px < width && x_from[px] < from_x + block_w) {
                px++;
                w++;
            }
            if (!w)
                continue;

            for (unsigned by = 0; by < blocks_y; by++) {
                unsigned block = by * blocks_x + bx;
                const unsigned char *yp = gMCUBufY + (by << 7) + (bx << 6);
                unsigned c = ((by * block_h >> 1) << 3) + (bx * block_w >> 1);
                const unsigned char *cbp = gMCUBufCb + c, *crp = gMCUBufCr + c;
                int flat = gMCUFlat & (1 << block);
                int cflat = gray || (gMCUFlat & chroma_flat) == chroma_flat;
                unsigned from = from_y + by * block_h, h = 0;

                while (y + h < rows && y_from[row + y + h] < from + block_h)
                    h++;
                if (!h)
                    continue;

                if (flat && cflat) {
                    unsigned char *d = dst;

                    if (use_gray)
                        *d = gray_pixel[*yp];
                    else
                        color_block(yp, gMCUBufCb, gMCUBufCr, 0, 0, 1, d, width, 1, 1);
                    for (unsigned char pixel = *d, i = 0; i < h; i++, d += width)
                        memset(d, pixel, w);
                } else if (!use_gray && w == block_w && h == block_h) {
                    color_block(yp, cbp, crp, blocks_x > 1, blocks_y > 1,
                                cflat, dst, width, w, h);
                } else {
                    unsigned char *d = dst;

                    for (unsigned i = 0; i < h; i++, d += width) {
                        unsigned line = y_from[row + y + i] - from;
                        const unsigned char *in = yp + (line << 3);

                        if (i && y_from[row + y + i] == y_from[row + y + i - 1])
                            memcpy(d, d - width, w);
                        else if (use_gray) {
                            for (unsigned x = 0; x < w; x++)
                                d[x] = gray_pixel[in[cols[x] - from_x]];
                        } else {
                            /* the columns that are drawn, up to 10 of a block */
                            unsigned char ys[16], cbs[16], crs[16];
                            const unsigned char *cb = cbp, *cr = crp;

                            if (!cflat) {
                                unsigned skip = (blocks_y > 1 ? line >> 1 : line) << 3;

                                cb += skip;
                                cr += skip;
                            }
                            for (unsigned x = 0; x < w; x++) {
                                unsigned col = cols[x] - from_x;

                                ys[x] = in[col];
                                if (!cflat) {
                                    if (blocks_x > 1)
                                        col >>= 1;
                                    cbs[x] = cb[col];
                                    crs[x] = cr[col];
                                }
                            }
                            if (cflat)
                                color_block(ys, cb, cr, 0, 0, 1, d, width, w, 1);
                            else
                                color_block(ys, cbs, crs, 0, 0, 0, d, width, w, 1);
                        }
                    }
                }
                y += h;
                dst += h * width;
            }
        }
    }
    return 0;
}

/*
 * Postprocess one band using its neighbors:
 *  - prev_sm  : previous band (already smoothed) of prev_h rows, 0 for first band
 *  - cur_raw  : raw current band
 *  - next_raw : next band raw (already decoded) of next_h rows, 0 for last band
 *  Output goes into out_band.
 *
 * Smoothing strength is controlled by "smoothing":
 *   1 -> mild smoothing
 *   2 -> medium smoothing
 *   3 -> strong smoothing
 *
 * This is not used with smoothing 0 and with use_gray (-g).
 */
static void smooth_band(unsigned imgw, unsigned band_h, unsigned prev_h, unsigned next_h,
						unsigned row_pitch,
						const unsigned char *prev_sm,
						const unsigned char *cur_raw,
						const unsigned char *next_raw,
						unsigned char *out_band)
{
    int base_w, neigh_w, band_w, adv;

    if (smoothing == 1) {
        base_w  = 3; neigh_w = 1; band_w = 1; adv = 2;
    } else if (smoothing == 2) {
        base_w  = 2; neigh_w = 2; band_w = 2; adv = 1;
    } else {
        base_w  = 1; neigh_w = 3; band_w = 3; adv = 0;
    }

    for (unsigned y = 0, row = 0; y < band_h; y++, row += row_pitch) {
        for (unsigned x = 0; x < imgw; x++) {
            unsigned idx = row + x;
            unsigned char center = cur_raw[idx];

            /*
             * Most pixels stay as they are, so find these first: with smoothing 1 one
             * neighbor of the same color is enough, otherwise all four of them.
             */
            if (smoothing == 1) {
                /* pixels of one color in a row have such a neighbor */
                if (x + 1 < imgw && cur_raw[idx + 1] == center) {
                    const unsigned char *in = cur_raw + idx, *end = cur_raw + row + imgw;
                    unsigned char *out = out_band + idx;

                    do {
                        *out++ = center;
                        in++;
                    } while (in < end && *in == center);
                    x = in - cur_raw - row - 1;
                    continue;
                }
                if ((y > 0 && cur_raw[idx - row_pitch] == center) ||
                    (y + 1 < band_h && cur_raw[idx + row_pitch] == center)) {
                    out_band[idx] = center;
                    continue;
                }
            } else if (x > 0 && cur_raw[idx - 1] == center &&
                       x + 1 < imgw && cur_raw[idx + 1] == center &&
                       y > 0 && cur_raw[idx - row_pitch] == center &&
                       y + 1 < band_h && cur_raw[idx + row_pitch] == center) {
                out_band[idx] = center;
                continue;
            }

            int counts[16];
            memset(counts, 0, sizeof(counts));

            counts[center] += base_w;

            if (x > 0)
                counts[cur_raw[idx - 1]] += neigh_w;
            if (x + 1 < imgw)
                counts[cur_raw[idx + 1]] += neigh_w;
            if (y > 0)
                counts[cur_raw[idx - row_pitch]] += neigh_w;
            if (y + 1 < band_h)
                counts[cur_raw[idx + row_pitch]] += neigh_w;

            if (y < prev_h)
                counts[prev_sm[idx]] += band_w;

            if (y < next_h)
                counts[next_raw[idx]] += band_w;

            int best_col = center;
            int best_votes = counts[center];

            for (int c = 0; c < 16; c++) {
                if (counts[c] > best_votes) {
                    best_votes = counts[c];
                    best_col = c;
                }
            }

            if (best_col != center && best_votes < counts[center] + adv)
                best_col = center;

            out_band[idx] = (unsigned char)best_col;
        }
    }
}

/* ----------------------------------------------------------- */
/* Renderer                                                    */
/* ----------------------------------------------------------- */

/*
 * Bands of 8 to 16 rows are drawn at once, from one or more MCU-rows. Find the end of the one
 * that starts at a MCU-row and row, returns the MCU-row after it.
 */
static unsigned next_band(const pjpeg_image_info_t *info, unsigned mcu_row, unsigned row,
                          unsigned *end)
{
    unsigned first = row, next;

    while (mcu_row < (unsigned)info->m_MCUSPerCol) {
        next = first_row(info, mcu_row + 1, row);
        if (next - first > MAX_MCU_H)
            break;
        row = next;
        mcu_row++;
        if (row - first >= 8)
            break;
    }
    *end = row;
    return mcu_row;
}

static int stream_jpeg_and_draw(const char *file, GR_WINDOW_ID wid, GR_GC_ID gc, AREA area)
{
    static unsigned char buf[3][MAX_ROWBUF];
    unsigned char *smoothed = buf[0], *cur = buf[1], *next = buf[2];
    int smooth = smoothing > 0 && !use_gray;
    unsigned prev_h = 0, cur_h = 0;             /* rows in smoothed and cur */
    unsigned mcu_row = 0, row = 0, end, skip_to = 0;
    pjpeg_image_info_t info;
    JPEG_FILE jf;
    int rc;

    jf.fp = fopen(file, "rb");
    if (!jf.fp) {
        LOG("Cannot open: %s", file);
        return -1;
    }
    rc = pjpeg_decode_init(&info, pjpeg_need_bytes_callback, &jf);
    if (rc) {
        LOG("pjpeg_decode_init rc=%d", rc);
        fclose(jf.fp);
        return -1;
    }
    pjpeg_set_shrink(x_shift, y_shift);

    /* skip the bands above the area, but smoothing uses the last of them */
    for (;;) {
        unsigned after = next_band(&info, mcu_row, row, &end);

        if (end > (unsigned)area.y1 || after >= (unsigned)info.m_MCUSPerCol)
            break;
        if (smooth) {
            unsigned end2;

            next_band(&info, after, end, &end2);
            if (end2 > (unsigned)area.y1)
                break;
        }
        mcu_row = after;
        row = end;
    }
    LOG("JPEG %dx%d MCU %dx%d, drawn %ux%u shift %d,%d, area %d,%d-%d,%d from MCU-row %u smoothing=%d use_gray=%d use_gray8=%d",
        info.m_width, info.m_height, info.m_MCUWidth, info.m_MCUHeight, image_w, image_h,
        x_shift, y_shift, area.x1, area.y1, area.x2, area.y2, mcu_row, smoothing, use_gray, use_gray8);

    for ( ; skip_to < mcu_row && !rc; skip_to++)
        rc = decode_band_row(&info, 0, 0, 0, next);

    while (!rc && mcu_row < (unsigned)info.m_MCUSPerCol) {
        unsigned after = next_band(&info, mcu_row, row, &end);
        unsigned h = end - row, r = row;
        unsigned char *tmp;

        for ( ; mcu_row < after && !rc; mcu_row++) {
            unsigned n = first_row(&info, mcu_row + 1, r);

            rc = decode_band_row(&info, area.x2, r, n - r, next + (r - row) * area.x2);
            r = n;
        }
        if (rc) {
            LOG("decode_band_row(%u) rc=%d", mcu_row - 1, rc);
            break;
        }

        if (!smooth)
            draw_rows(wid, gc, &area, next, area.x2, row, h);
        else {
            /* the band before this one can be drawn now, and the last one, too */
            if (cur_h) {
                smooth_band(area.x2, cur_h, prev_h, h, area.x2, smoothed, cur, next, smoothed);
                draw_rows(wid, gc, &area, smoothed, area.x2, row - cur_h, cur_h);
                prev_h = cur_h;
            }
            if (mcu_row >= (unsigned)info.m_MCUSPerCol || end >= image_h) {
                smooth_band(area.x2, h, prev_h, 0, area.x2, smoothed, next, next, smoothed);
                draw_rows(wid, gc, &area, smoothed, area.x2, row, h);
            }
            tmp = cur;
            cur = next;
            next = tmp;
            cur_h = h;
        }
        row = end;
        if (end >= image_h || row - (smooth ? cur_h : 0) >= (unsigned)area.y2)
            break;
    }

    fclose(jf.fp);
    LOG("stream_jpeg_and_draw: done");
    return rc ? -1 : 0;
}

/* Palette helpers */
static inline int to_ega(int r, int g, int b)
{
    int rr = (r >> 6) & 3;
    int gg = (g >> 6) & 3;
    int bb = (b >> 6) & 3;
    return (rr << 4) | (gg << 2) | bb;
}

static void VGA_WriteEGAColorRaw(int index, int ega)
{
    inb(0x3DA);
    outb(0x3C0, index & 0x1F);
    outb(0x3C0, ega & 0x3F);
}

void CustomGrSetSystemPalette(const GR_PALETTE *pal_in)
{
    if (!pal_in || pal_in->count < 16)
        return;

    for (int i = 0; i < 16; i++) {
        int ega = to_ega(
            pal_in->palette[i].r,
            pal_in->palette[i].g,
            pal_in->palette[i].b
        );
        VGA_WriteEGAColorRaw(i, ega);
    }

    inb(0x3DA);
    outb(0x3C0, 0x20);
}

static void reset_palette(void)
{
	LOG("reset_palette");
    GR_PALETTE p;

    /* 1) Restore VGA DAC entries 0..15 to canonical EGA colors */
    for (int i = 0; i < 16; i++) {
        vga_set_palette(i,
                        ega16[i].r,
                        ega16[i].g,
                        ega16[i].b);
    }

    /* 2) Restore EGA Attribute Controller mapping */
    p.count = 16;
    for (int i = 0; i < 16; i++) {
        p.palette[i].r = ega16[i].r;
        p.palette[i].g = ega16[i].g;
        p.palette[i].b = ega16[i].b;
    }
    CustomGrSetSystemPalette(&p);

}

/* ---------------------------- MAIN ----------------------------
* Arguments:
*  -sN  smoothing level (0..3)
*  -g   grayscale mode
*  -m   accepted for compatibility
*  -f   full size, do not shrink to fit the screen
*  -8   8-level grayscale palette (only with -g)
*  filename.jpg
*/
int main(int argc, char **argv)
{
    const char *file = NULL;

    logfp = fopen("/tmp/nxjpeg.log", "w");
    LOG("nxjpeg starting");

    
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] == 's') {
            int v = argv[i][2] ? (argv[i][2] - '0') : 1;
            if (v < 0) v = 0;
            if (v > 3) v = 3;
            smoothing = v;
        } else if (!strcmp(argv[i], "-g")) {
            use_gray = 1;
            LOG("Grayscale mode");
        } else if (!strcmp(argv[i], "-f")) {
            full_size = 1;
        } else if (!strcmp(argv[i], "-m")) {
            /* there is only one renderer now */
        } else if (!strcmp(argv[i], "-8")) {
            use_gray8 = 1;
            LOG("8-gray mode enabled");
        } else if (argv[i][0] != '-') {
            file = argv[i];
        }
    }

#if SCREEN_MINDSET
    use_gray8 = 0;          /* it programs a VGA */
#endif
    LOG("smoothing=%d use_gray=%d use_gray8=%d", smoothing, use_gray, use_gray8);

    if (!file) {
        LOG("ERROR: No JPEG file supplied");
        if (logfp) fclose(logfp);
        return 1;
    }

    if (GrOpen() < 0) {
        LOG("ERROR: Nano X GrOpen failed");
        if (logfp) fclose(logfp);
        return 1;
    }

    GR_SCREEN_INFO si;
    GrGetScreenInfo(&si);
    LOG("Screen %dx%d bpp=%d colors=%d",
        si.cols, si.rows, si.bpp, si.ncolors);

    pal.count = 256;
    GrGetSystemPalette(&pal);

    /* Read JPEG size */
    FILE *fp = fopen(file, "rb");
    if (!fp) {
        LOG("ERROR: Cannot open provided JPG file.");
        GrClose();
        if (logfp) fclose(logfp);
        return 1;
    }

    JPEG_FILE jf = { fp };
    pjpeg_image_info_t info;
    int rc = pjpeg_decode_init(&info, pjpeg_need_bytes_callback, &jf);
    fclose(fp);

    if (rc) {
        LOG("decode_init rc=%d", rc);
        GrClose();
        if (logfp) fclose(logfp);
        return 1;
    }

    fit_image(info.m_width, info.m_height, si.cols, si.rows);
    GR_SIZE w = image_w;
    GR_SIZE h = image_h;
    LOG("Window %dx%d", w, h);

    /* at the usual place if there is room */
    GR_COORD left_margin = LEFT_WINDOW_MARGIN;
    if (!full_size && left_margin + (int)w + CXFRAME > (int)si.cols) {
        left_margin = (int)si.cols - (int)w - CXFRAME;
        if (left_margin < 0)
            left_margin = 0;
    }

	/* set title */
	char title[40];
	const char *base = strrchr(file, '/');
	base = base ? base + 1 : file;
	snprintf(title, sizeof(title),"NXJPEG - viewing %.20s", base);
	
    GR_WINDOW_ID wid =
        GrNewWindowEx(GR_WM_PROPS_APPWINDOW,
                      title,
                      GR_ROOT_WINDOW_ID,
                      left_margin, 0, w, h,
                      BLACK);

    GrSelectEvents(wid,
        GR_EVENT_MASK_EXPOSURE |
        GR_EVENT_MASK_CLOSE_REQ);

    GrMapWindow(wid);

    GR_GC_ID gc = GrNewGC();
    make_tables();

    /* Apply 8-gray VGA DAC palette */
    if (use_gray && use_gray8) {
        LOG("Loading 8-gray VGA DAC palette");
        load_gray8_palette();
    }

    /* ---------------- Event loop ---------------- */
    while (1) {
        GR_EVENT ev;
        GrGetNextEventTimeout(&ev, 50);
    next:

        if (ev.type == GR_EVENT_TYPE_CLOSE_REQ) {
            LOG("close request received");
			if (use_gray && use_gray8)
				reset_palette();
            GrClose();
            if (logfp) fclose(logfp);
            return 0;
        }

        if (ev.type == GR_EVENT_TYPE_EXPOSURE) {
            AREA area = { ev.exposure.x, ev.exposure.y,
                          ev.exposure.x + ev.exposure.width, ev.exposure.y + ev.exposure.height };
            GR_COORD left, top;

            /* everything that waits for a redraw at once */
            for (;;) {
                GrGetNextEventTimeout(&ev, 1);
                if (ev.type != GR_EVENT_TYPE_EXPOSURE)
                    break;
                if (ev.exposure.x < area.x1) area.x1 = ev.exposure.x;
                if (ev.exposure.y < area.y1) area.y1 = ev.exposure.y;
                if (ev.exposure.x + ev.exposure.width > area.x2)
                    area.x2 = ev.exposure.x + ev.exposure.width;
                if (ev.exposure.y + ev.exposure.height > area.y2)
                    area.y2 = ev.exposure.y + ev.exposure.height;
            }

            /* there will be another event for what is moved onto the screen later */
            window_position(wid, &left, &top);
            if (area.x1 < -left) area.x1 = -left;
            if (area.y1 < -top) area.y1 = -top;
            if (area.x1 < 0) area.x1 = 0;
            if (area.y1 < 0) area.y1 = 0;
            if (area.x2 > (int)si.cols - left) area.x2 = si.cols - left;
            if (area.y2 > (int)si.rows - top) area.y2 = si.rows - top;
            if (area.x2 > (int)w) area.x2 = w;
            if (area.y2 > (int)h) area.y2 = h;

            if (area.x1 < area.x2 && area.y1 < area.y2)
                stream_jpeg_and_draw(file, wid, gc, area);
            goto next;
        }
    }
}
