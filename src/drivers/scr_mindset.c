/*
 * Mindset Screen Driver for ELKS
 *	For the Mindset (M1001) and Mindset II, 16 color, 320x200 resolution
 *	Uses the graphics BIOS, INT EFh, for mode and palette.
 *
 * This driver is based on the Tandy driver, scr_tandy.c, and shares its drawing
 * routines in tandy4.c. The mode has the same packed pixels, high nibble first,
 * but the rows follow each other in memory.
 *
 *	Copyright (c) 1999 Greg Haerr <greg@censoft.com>
 */

#include <linuxmt/ntty.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include "device.h"
#include "vgaplan4.h"
#include "genmem.h"
#include "genfont.h"

/* INT EFh functions*/
#define SET_MODE	0x0000
#define GET_MODE	0x0100
#define SET_PALETTE	0x0A00
#define GET_BUFFER	0x0E00

#define MODE_320x200x16	2

/* Mindset driver entry points*/
static PSD  MINDSET_open(PSD psd);
static void MINDSET_close(PSD psd);
static void MINDSET_getscreeninfo(PSD psd, PMWSCREENINFO psi);
static void MINDSET_setpalette(PSD psd, int first, int count, MWPALENTRY *pal);

unsigned int tandy_screen_segment;	/* used by tandy4.c */
static int console_fd;			/* console locked for graphics*/

/* The memory blitter reads packed, high-nibble-first 4bpp rows.*/
int
GdCalcMemGCAlloc(PSD psd, int width, int height, int planes, int bpp,
	unsigned int *size, unsigned int *pitch)
{
	unsigned int row;

	*size = *pitch = 0;
	if (!planes) planes = psd->planes;
	if (!bpp) bpp = psd->bpp;
	if (planes != 1 || bpp != 4 || width <= 0 || height <= 0)
		return 0;
	row = (((unsigned int)width + 7) / 8) * 4;
	if ((unsigned int)height > 32767U / row)	/* size is an int*/
		return 0;
	*pitch = row;
	*size = row * height;
	return 1;
}

static MWBOOL
MINDSET_mapmemgc(PSD psd, MWCOORD w, MWCOORD h, int planes, int bpp,
	MWIMGDATFMT format, unsigned int pitch, int size, void *pixels)
{
	if (planes != 1 || bpp != 4 || format != MWIF_PAL4 || psd->palsize > 16)
		return 0;
	return gen_mapmemgc(psd, w, h, planes, bpp, format, pitch, size, pixels);
}

SCREENDEVICE	scrdev = {
	0, 0, 0, 0, 0, 0, 0, NULL, 0, NULL, 0, 0, 0, 0, 0, 0,
	gen_fonts,
	MINDSET_open,
	MINDSET_close,
	MINDSET_setpalette,
	MINDSET_getscreeninfo,
	gen_allocatememgc,
	MINDSET_mapmemgc,
	gen_freememgc,
	0,				/* gen_setportrait*/
	NULL,				/* PreSelect*/
};

/* call graphics BIOS, returns BX. ES:BX is a pointer into our data segment*/
static unsigned int
gbios(unsigned int ax, unsigned int bx, unsigned int cx, unsigned int dx, unsigned int *pax)
{
	__asm__ volatile (
		"push %%ds\n\t"
		"push %%es\n\t"
		"push %%bp\n\t"
		"push %%ds\n\t"
		"pop %%es\n\t"
		"int $0xEF\n\t"
		"pop %%bp\n\t"
		"pop %%es\n\t"
		"pop %%ds"
		: "+a"(ax), "+b"(bx), "+c"(cx), "+d"(dx)
		: : "si", "di", "cc", "memory");
	if (pax)
		*pax = ax;
	return bx;
}

static PSD
MINDSET_open(PSD psd)
{
	extern PSUBDRIVER tandyplan4[4];
	extern int tandy_init(PSD);
	unsigned int mode;

	/*
	 * Lock console, kernel saves the text and restores it when we end.
	 * The shell gives a background program no stdin, so try stdout and stderr.
	 */
	for (console_fd = 0; console_fd < 3; console_fd++)
		if (ioctl(console_fd, DCGET_GRAPH) >= 0)
			break;
	if (console_fd == 3) {
		EPRINTF("Mindset: must be started from the screen's console\n");
		return NULL;
	}

	gbios(SET_MODE | MODE_320x200x16, 0, 0, 0, NULL);
	gbios(GET_MODE, 0, 0, 0, &mode);
	if ((mode & 0xFF) != MODE_320x200x16) {
		MINDSET_close(psd);
		EPRINTF("Mindset: BIOS did not enter graphics mode\n");
		return NULL;
	}
	tandy_screen_segment = gbios(GET_BUFFER, 0, 0, 0, NULL);

	psd->xres = psd->xvirtres = 320;
	psd->yres = psd->yvirtres = 200;
	psd->planes = 1;
	psd->pixtype = MWPF_PALETTE;
	psd->flags = PSF_SCREEN;
	psd->bpp = 4;
	psd->ncolors = 16;
	psd->data_format = MWIF_PAL4;
	set_subdriver(psd, tandyplan4[0]);

	tandy_init(psd);		/* sets psd->pitch*/
	return psd;
}

static void
MINDSET_close(PSD psd)
{
	ioctl(console_fd, DCREL_GRAPH);		/* kernel sets text mode and restores text*/
}

static void
MINDSET_getscreeninfo(PSD psd, PMWSCREENINFO psi)
{
	psi->rows = psd->yvirtres;
	psi->cols = psd->xvirtres;
	psi->planes = psd->planes;
	psi->bpp = psd->bpp;
	psi->data_format = psd->data_format;
	psi->ncolors = psd->ncolors;
	psi->pixtype = psd->pixtype;
	psi->fonts = NUMBER_FONTS;

	/* 320x200 */
	psi->xdpcm = 13;	/* assumes screen width of 24 cm*/
	psi->ydpcm = 11;	/* assumes screen height of 18 cm*/
}

/*
 * A palette entry has the color for a monitor in the top 4 bits, IRGB, and the
 * one for a TV in the low 9 bits, BBBGGGRRR.
 */
static void
MINDSET_setpalette(PSD psd, int first, int count, MWPALENTRY *pal)
{
	unsigned int hw[16];
	int i, r, g, b, level;

	if (first < 0 || first > 15)
		return;
	if (count > 16 - first)
		count = 16 - first;
	for (i = 0; i < count; i++) {
		r = pal[i].r;
		g = pal[i].g;
		b = pal[i].b;
		hw[i] = ((b >> 5) << 6) | ((g >> 5) << 3) | (r >> 5);
		if (r > 0xC0 || g > 0xC0 || b > 0xC0 || (r > 0x40 && g > 0x40 && b > 0x40
		    && r < 0x80 && g < 0x80 && b < 0x80)) {
			hw[i] |= 0x8000;	/* bright*/
			level = 0x80;
		} else
			level = 0x40;
		if (r > level) hw[i] |= 0x4000;
		if (g > level) hw[i] |= 0x2000;
		if (b > level) hw[i] |= 0x1000;
	}
	gbios(SET_PALETTE, (unsigned int)hw, count, first, NULL);	/* border is color 0*/
}
