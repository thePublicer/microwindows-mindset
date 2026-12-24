/*
 * Mindset Mouse Driver for ELKS
 *	The mouse is polled through BIOS INT EEh, AH=1Fh.
 * This driver is based on the PC-98 bus mouse driver, mou_pc98.c.
 *
 * Copyright (c) 1999 Greg Haerr <greg@censoft.com>
 * Portions Copyright (c) 1991 David I. Bell
 * Permission is granted to use, distribute, or modify this source,
 * provided that this copyright notice remains intact.
 *
 * environ var    default   allowed
 * MOUSE_PORT     b         a, b (controller port), none
 */
#include <stdlib.h>
#include <string.h>
#include "device.h"

#define LEFT_BUTTON	0x10
#define RIGHT_BUTTON	0x20

#define SCALE		2	/* default scaling factor for acceleration */
#define THRESH		5	/* default threshhold for acceleration */

static int	port_a;		/* mouse is in port A*/
static int	buttons;	/* current MWBUTTON_xxx*/
static int	xrel, yrel;	/* movement not yet read*/
static int	yrest;		/* less than a pixel down*/

static int	MOU_Open(MOUSEDEVICE *pmd);
static void	MOU_Close(void);
static int	MOU_GetButtonInfo(void);
static void	MOU_GetDefaultAccel(int *pscale,int *pthresh);
static int	MOU_Read(MWCOORD *dx, MWCOORD *dy, MWCOORD *dz, int *bptr);
static int	MOU_Poll(void);

MOUSEDEVICE mousedev = {
	MOU_Open,
	MOU_Close,
	MOU_GetButtonInfo,
	MOU_GetDefaultAccel,
	MOU_Read,
	MOU_Poll
};

/*
 * Get switches and movement since the last call:
 * port A in AL, BX, CX and port B in AH, DX, SI. A switch is 0 when pressed.
 */
static int
read_port(int *dx, int *dy)
{
	unsigned int ax = 0x1F00;
	int bx = 0, cx = 0, dxr = 0, si = 0;

	__asm__ volatile (
		"push %%ds\n\t"
		"push %%es\n\t"
		"push %%bp\n\t"
		"int $0xEE\n\t"
		"pop %%bp\n\t"
		"pop %%es\n\t"
		"pop %%ds"
		: "+a"(ax), "+b"(bx), "+c"(cx), "+d"(dxr), "+S"(si)
		: : "di", "cc", "memory");
	if (port_a) {
		*dx = bx;
		*dy = cx;
		return ax & 0xFF;
	}
	*dx = dxr;
	*dy = si;
	return ax >> 8;
}

/*
 * Open up the mouse device.
 */
static int
MOU_Open(MOUSEDEVICE *pmd)
{
	char	*port = getenv("MOUSE_PORT");
	int	dx, dy;

	if (port && !strcmp(port, "none"))
		return -2;		/* no mouse*/
	port_a = port && (port[0] == 'a' || port[0] == 'A');

	buttons = 0;
	xrel = yrel = 0;
	read_port(&dx, &dy);		/* discard old movement*/
	return -3;			/* no file descriptor, must be polled*/
}

/*
 * Close the mouse device.
 */
static void
MOU_Close(void)
{
}

/*
 * Get mouse buttons supported
 */
static int
MOU_GetButtonInfo(void)
{
	return MWBUTTON_L | MWBUTTON_R;
}

/*
 * Get default mouse acceleration settings
 */
static void
MOU_GetDefaultAccel(int *pscale,int *pthresh)
{
	*pscale = SCALE;
	*pthresh = THRESH;
}

/*
 * Return movement since the last read and the buttons. Doesn't block.
 */
static int
MOU_Read(MWCOORD *dx, MWCOORD *dy, MWCOORD *dz, int *bptr)
{
	MOU_Poll();
	*dx = xrel;
	*dy = yrel;
	xrel = yrel = 0;
	if (scrdev.xres == 640 && scrdev.yres == 200) {	/* pixels are twice as high*/
		*dy += yrest;
		yrest = *dy % 2;
		*dy /= 2;
	}
	*dz = 0;
	*bptr = buttons;
	return MOUSE_RELPOS;
}

/*
 * Return 1 if the mouse was moved or a button changed. Reading clears the
 * BIOS counters, so keep the movement for MOU_Read.
 */
static int
MOU_Poll(void)
{
	int	dx, dy, sw, b = 0;
	int	changed;

	sw = read_port(&dx, &dy);
	if (!(sw & LEFT_BUTTON))
		b |= MWBUTTON_L;
	if (!(sw & RIGHT_BUTTON))
		b |= MWBUTTON_R;
	changed = b != buttons;
	buttons = b;
	xrel += dx;
	yrel += dy;
	return changed || xrel || yrel;
}
