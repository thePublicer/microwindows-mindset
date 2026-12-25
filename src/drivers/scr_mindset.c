/*
 * Mindset Screen Driver for ELKS
 *	For the Mindset (M1001) and Mindset II
 *	Sets the mode with the graphics BIOS, INT EFh, and does the rest without
 *	it, see gcp_mindset.c.
 *
 * environ var    default   allowed
 * MODE           320x200   320x200 (16 colors), 640x200 (4 colors),
 *                          640x400 (2 colors, interlaced)
 * GENLOCK        not set   any: show external video as the desktop
 *
 * With GENLOCK, one color is only used for the video: dark magenta of 16 colors and blue
 * of 4. With 2 colors all black is video.
 *
 * This driver is based on the Tandy driver, scr_tandy.c, and shares its drawing
 * routines in tandy4.c. The mode has the same packed pixels, high nibble first,
 * but the rows follow each other in memory. The other modes use mindset12.c.
 *
 *	Copyright (c) 1999 Greg Haerr <greg@censoft.com>
 */

#include <linuxmt/ntty.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include "device.h"
#include "vgaplan4.h"
#include "genmem.h"
#include "genfont.h"
#include "gcp_mindset.h"

/* BIOS modes, and what the display controller has in them*/
#define MODE_320x200x16	2
#define DISP_320x200x16	0x0100
#define MODE_640x200x4	4
#define DISP_640x200x4	0x0000
#define MODE_640x400x2	6
#define DISP_640x400x2	0x0A00

#define FRAMEBUFFER_SEG	0xB800

/* Mindset driver entry points*/
static PSD  MINDSET_open(PSD psd);
static void MINDSET_close(PSD psd);
static void MINDSET_getscreeninfo(PSD psd, PMWSCREENINFO psi);
static void MINDSET_setpalette(PSD psd, int first, int count, MWPALENTRY *pal);

unsigned int tandy_screen_segment;	/* used by tandy4.c */
int mindset_videopixel = -1;		/* color that shows external video*/
static int console_fd;			/* console locked for graphics*/

/* Memory surfaces have packed pixels like the screen, in rows of whole dwords.*/
int
GdCalcMemGCAlloc(PSD psd, int width, int height, int planes, int bpp,
	unsigned int *size, unsigned int *pitch)
{
	unsigned int row;

	*size = *pitch = 0;
	if (!planes) planes = psd->planes;
	if (!bpp) bpp = psd->bpp;
	if (planes != 1 || bpp != scrdev.bpp || width <= 0 || height <= 0)
		return 0;
	row = (((unsigned int)width * bpp + 31) / 32) * 4;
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
	if (planes != 1 || bpp != scrdev.bpp || format != scrdev.data_format || psd->palsize > 16)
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

/*
 * Set the mode with the graphics BIOS, the only use of it. In text mode it draws the
 * characters in its display interrupt, and this stops it.
 */
static void
setmode(unsigned int mode)
{
	__asm__ volatile (
		"push %%ds\n\t"
		"push %%es\n\t"
		"push %%bp\n\t"
		"int $0xEF\n\t"
		"pop %%bp\n\t"
		"pop %%es\n\t"
		"pop %%ds"
		: "+a"(mode)
		: : "bx", "cx", "dx", "si", "di", "cc", "memory");
}

static PSD
MINDSET_open(PSD psd)
{
	extern PSUBDRIVER tandyplan4[4], memplan4[4];
	extern int tandy_init(PSD);
	extern PSUBDRIVER mindset12_init(PSD);
	char *modestr = getenv("MODE");
	unsigned int newmode, dispmode;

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

	psd->xres = 640;
	psd->yres = 200;
	if (modestr && !strcmp(modestr, "640x400")) {
		newmode = MODE_640x400x2;
		dispmode = DISP_640x400x2;
		psd->yres = 400;
		psd->bpp = 1;
		psd->data_format = MWIF_PAL1;
	} else if (modestr && !strcmp(modestr, "640x200")) {
		newmode = MODE_640x200x4;
		dispmode = DISP_640x200x4;
		psd->bpp = 2;
		psd->data_format = MWIF_PAL2;
	} else {
		newmode = MODE_320x200x16;
		dispmode = DISP_320x200x16;
		psd->xres = 320;
		psd->bpp = 4;
		psd->data_format = MWIF_PAL4;
	}

	if (getenv("GENLOCK"))
		mindset_videopixel = psd->bpp == 4 ? 5 : psd->bpp - 1;

	setmode(newmode);
	if (mindset_dispmode() != dispmode) {
		MINDSET_close(psd);
		EPRINTF("Mindset: BIOS did not enter graphics mode\n");
		return NULL;
	}
	gcp_init(psd);
	tandy_screen_segment = FRAMEBUFFER_SEG;

	psd->xvirtres = psd->xres;
	psd->yvirtres = psd->yres;
	psd->planes = 1;
	psd->pixtype = MWPF_PALETTE;
	psd->flags = PSF_SCREEN;
	psd->ncolors = 1 << psd->bpp;
	if (psd->bpp == 4)
		tandy_init(psd);	/* sets psd->pitch*/
	else
		tandyplan4[0] = memplan4[0] = mindset12_init(psd);
	set_subdriver(psd, tandyplan4[0]);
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

	psi->xdpcm = psd->xvirtres / 24;	/* assumes screen width of 24 cm*/
	psi->ydpcm = psd->yvirtres / 18;	/* assumes screen height of 18 cm*/
}

/*
 * A palette entry has the color for a monitor in the top 4 bits, IRGB, and the
 * one for a TV in the low 9 bits, BBBGGGRRR.
 */
static void
MINDSET_setpalette(PSD psd, int first, int count, MWPALENTRY *pal)
{
	static unsigned int hw[16];
	int i, r, g, b, level;

	if (first < 0 || first > 15)
		return;
	if (count > 16 - first)
		count = 16 - first;
	for (i = first; count-- > 0; i++, pal++) {
		r = pal->r;
		g = pal->g;
		b = pal->b;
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
		if (i != mindset_videopixel) hw[i] |= MINDSET_OPAQUE;
	}
	if (mindset_videopixel >= 0) {
		mindset_loadpalette(hw, psd->ncolors, mindset_videopixel);
		mindset_genlock();
	} else
		mindset_loadpalette(hw, psd->ncolors, 0);
}
