/*
 * Draw a crude map of the world using mini-X graphics on MINIX.
 * Converted from an Amiga program by Mike Groshart and Bob Dufford.
 * Author: David I. Bell
 *
 * ported to 16 bit systems by Greg Haerr
 */
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include "nano-X.h"

#if SCREEN_MINDSET
#define MAPW    310		/* fit on 320x200*/
#define MAPH    168
#else
#define MAPW    400
#define MAPH    240
#endif
#if ELKS
#define	MAPFILE	find("/usr/lib/nxworld.map")	/* or in /lib*/
#else
#define	MAPFILE	"images/demos/nanox/nxworld.map"
#endif
#ifndef IDXFILE			/* made from the map file by mkworld.c, not required */
#if ELKS
#define	IDXFILE	find("/usr/lib/nxworld.idx")
#else
#define	IDXFILE	"images/demos/nanox/nxworld.idx"
#endif
#endif

#if ELKS
/* a file in /lib, or on a second disk in /usr/lib*/
static char *find(char *path)
{
	return access(path + 4, F_OK) < 0? path: path + 4;
}
#endif

#define	SELECTBUTTON	GR_BUTTON_L
#define	COORDBUTTON	GR_BUTTON_R

/*
 * Definitions to use fixed point in place of true floating point.
 */
typedef	long	FLOAT;

#define	SCALE	128		/* fixed point scaling factor */

#define	FFMUL(a,b)	(((FLOAT)(a) * (b) + (SCALE / 2)) / SCALE)
#define	FFDIV(a,b)	(((FLOAT)(a) * SCALE) / (b))
#define	FIMUL(a,b)	((FLOAT)(a) * (b))
#define	FIDIV(a,b)	((FLOAT)(a) / (b))
#define	ITOF(a)		((FLOAT)(a) * SCALE)
#define	FTOI(a)		(((FLOAT)(a) + (SCALE / 2)) / SCALE)


#define	QSPAN	(90L*60*SCALE)	/* equator to pole (90 degrees) */
#define HSPAN	(QSPAN*2)	/* pole to pole (180 degrees) */
#define WSPAN	(QSPAN*4)	/* around equator (360 degrees) */

#define	MIN(a,b)	((a) < (b) ? (a) : (b))
#define	MAX(a,b)	((a) > (b) ? (a) : (b))
#define	ABS(n)	(((n) < 0) ? -(n) : (n))


/*
 * Structure of a point in the database file.
 */
typedef struct {
	short	Code;		/* type of point (see code_colors below) */
	short	Lat;		/* latitude in minutes */
	short	Lon;		/* longitude in minutes */
} MWPACKED DBPOINT;

#if MW_CPU_BIG_ENDIAN
#define SHORT_SWAP(p) (p = ((p & 0xff) << 8) | ((p >> 8) & 0xff))
#define DBPOINT_CONVERT(p) (SHORT_SWAP(p->Code),SHORT_SWAP(p->Lat),SHORT_SWAP(p->Lon))
#else
#define DBPOINT_CONVERT(p)	((void)p)
#endif


#define POINTSize	sizeof(DBPOINT)
#define PCount		1024		/* number of points to read at once */


/*
 * The index file has an INDEXHDR, a BLOCK for every BLOCKPOINTS points of the map file to
 * find those in view, and the finished map of the whole world as nlayers bitmaps, each
 * a LAYER followed by its rows. It is in the byte order of the map file.
 */
#define INDEXMAGIC	0x584E
#define BLOCKPOINTS	128		/* PCount is a multiple */
#define MAXBLOCKS	256

typedef struct {
	short	magic;
	short	nblocks;
	short	mapsize;	/* low 16 bits of the size of the map file */
	short	width, height;	/* size of the finished map */
	short	nlayers;
} INDEXHDR;

typedef struct {
	short	latmin, latmax;
	short	lonmin, lonmax;
	short	lat, lon;	/* last point */
	short	color;		/* index in code_colors after the last point */
} BLOCK;

typedef struct {
	short	color;		/* index in code_colors */
	short	x, y, width, height;
} LAYER;

static	INDEXHDR	indexhdr;	/* magic is 0 if not usable */
static	BLOCK		blocks[MAXBLOCKS];
static	DBPOINT		pointbuf[PCount];	/* static to avoid large stack usage*/

/*
 * The following variables are the scaling factors to be used when drawing
 * points.  However, they are larger than the true value by a factor of 60.
 * This is done because without real floating point, their true values are
 * too small to be accurate enough.  I cannot just increase the fixed point
 * precision because that causes overflows.  What a pain!
 */
static	FLOAT		X_Scale;
static	FLOAT		Y_Scale;

/*
 * Other variables.
 */
static	FLOAT		Latitude, Longitude;	/* current center of view */
static	FLOAT		zoom;		/* current zoom scaling factor */

static	FLOAT		latradius;	/* half of view of latitide */
static	FLOAT		longradius;	/* half of view of longitude */
static	FLOAT		viewlong;	/* amount of longitide in view */
static	FLOAT		viewlat;	/* amount of latitude in view */

static	GR_SIZE		mapwidth;	/* width of map in pixels */
static	GR_SIZE		mapheight;	/* height of map in pixels */
static	GR_COORD	mapxorig;	/* one half of map width */
static	GR_COORD	mapyorig;	/* one half of map height */
static	GR_COORD	selectx;	/* x position of current selection */
static	GR_COORD	selecty;	/* y position of current selection */
static	GR_COORD	selectptrx;	/* x position of pointer in selection */
static	GR_COORD	selectptry;	/* y position of pointer in selection */
static	GR_SIZE		selectwidth;	/* width of current selection */
static	GR_SIZE		selectheight;	/* height of current selection */
static	int		selectmode;	/* selection mode */
static	GR_BOOL		selectvisible;	/* TRUE if selection is visible on screen */
static	GR_SIZE		selectxscale;	/* x scaling factor for selection rectangle */
static	GR_SIZE		selectyscale;	/* y scaling factor for selection rectangle */
static	GR_BOOL		coordvisible;	/* TRUE if coordinates are visible on screen */
static	GR_BOOL		coordenabled;	/* TRUE if coordinate display is enabled */
static	GR_COORD	coordx;		/* x position of coordinates */
static	GR_COORD	coordy;		/* y position of coordinates */
static	GR_COORD	ptrx;		/* latest x position of pointer */
static	GR_COORD	ptry;		/* latest y position of pointer */
static	char		coordstring[32];	/* coordinate string */

static	GR_WINDOW_ID	mainwid;	/* main window id */
static	GR_WINDOW_ID	mapwid;		/* window id for map */
static	GR_GC_ID	mapgc;		/* GC used for drawing map */
static	GR_GC_ID	xorgc;		/* GC used for rubber banding */



/*
 * Current selection mode
 */
#define	SELECT_NONE	0
#define	SELECT_SCALE	1
#define	SELECT_MOVE	2

/*
 * Order of color table (indexed by type of point):
 *	unused
 *	continents
 *	countries
 *	unused
 *	USA states
 *	islands
 *	lakes
 *	rivers
 */
static	GR_COLOR	code_colors[] = {
	BLACK, GREEN, RED, BLACK, BROWN, GREEN, BLUE, BLUE
};


static void checkevent(void);
static void doexposure(GR_EVENT_EXPOSURE *ep);
static void dobuttondown(GR_EVENT_BUTTON *bp);
static void dobuttonup(GR_EVENT_BUTTON *bp);
static void doposition(GR_EVENT_MOUSE *mp);
static void dokeydown(GR_EVENT_KEYSTROKE *kp);
static void showselection(GR_BOOL show);
static void showcoords(GR_BOOL show);
static void mintostr(char *buf, long minutes);
static void setzoom(FLOAT newzoom);
static void load(char *fn);

int
main(int argc, char **argv)
{
	GR_WM_PROPERTIES wmprops;
	GR_SCREEN_INFO	si;

	if (access(MAPFILE, F_OK) < 0) {
		GrError("Missing map file: %s\n", MAPFILE);
		return 1;
	}

	if (GrOpen() < 0)
		return 1;

	GrGetScreenInfo(&si);
#if SCREEN_MINDSET
	if (si.ncolors <= 4) {		/* dark colors would be black*/
		int i;

		for (i = 0; i < sizeof(code_colors)/sizeof(code_colors[0]); i++)
			if (code_colors[i] != BLACK)
				code_colors[i] = WHITE;
	}
#endif

#if __ECOS	/* 240x320 screen*/
	COLS = si.cols - 10;
	ROWS = si.rows - 40;
#endif
	mainwid = GrNewWindow(GR_ROOT_WINDOW_ID, -1, -1, MAPW, MAPH, 0, BLACK, BLACK);

	mapwidth = MAPW - 2;
	mapheight = MAPH - 2;
	mapxorig = mapwidth / 2;
	mapyorig = mapheight / 2;
	selectxscale = 4;
	selectyscale = 3;
	coordx = 0;
	coordy = MAPW - 1;
	mapwid = GrNewWindow(mainwid, 1, 1, mapwidth, mapheight, 1, BLACK, WHITE);
	wmprops.flags = GR_WM_FLAGS_PROPS | GR_WM_FLAGS_TITLE;
	wmprops.props = GR_WM_PROPS_CAPTION | GR_WM_PROPS_CLOSEBOX | GR_WM_PROPS_BORDER;
	wmprops.title = "World";
	GrSetWMProperties(mainwid, &wmprops);

	GrSelectEvents(mainwid, GR_EVENT_MASK_EXPOSURE | GR_EVENT_MASK_CLOSE_REQ);
	GrSelectEvents(mapwid, GR_EVENT_MASK_EXPOSURE |
		GR_EVENT_MASK_BUTTON_DOWN | GR_EVENT_MASK_BUTTON_UP |
		GR_EVENT_MASK_MOUSE_POSITION | GR_EVENT_MASK_KEY_DOWN);

	GrMapWindow(mainwid);
	GrMapWindow(mapwid);

	mapgc = GrNewGC();
	GrSetGCUseBackground(mapgc, GR_FALSE);
	xorgc = GrNewGC();
	GrSetGCMode(xorgc, GR_MODE_XOR);

	Longitude = ITOF(0);
	Latitude = ITOF(0);
	setzoom(ITOF(1));

	while (1)
		checkevent();
}


static void
checkevent(void)
{
	GR_EVENT	event;

	GrGetNextEvent(&event);
	switch (event.type) {
		case GR_EVENT_TYPE_EXPOSURE:
			doexposure(&event.exposure);
			break;
		case GR_EVENT_TYPE_BUTTON_DOWN:
			dobuttondown(&event.button);
			break;
		case GR_EVENT_TYPE_BUTTON_UP:
			dobuttonup(&event.button);
			break;
		case GR_EVENT_TYPE_MOUSE_POSITION:
			doposition(&event.mouse);
			break;
		case GR_EVENT_TYPE_KEY_DOWN:
			dokeydown(&event.keystroke);
			break;
		case GR_EVENT_TYPE_CLOSE_REQ:
			GrClose();
			exit(0);
	}
}


static void
doexposure(GR_EVENT_EXPOSURE *ep)
{
	if (ep->wid != mapwid)
		return;

	/* removed: helps with blink with nanowm*/
	/*GrClearWindow(mapwid, GR_FALSE);*/
	selectvisible = GR_FALSE;
	coordvisible = GR_FALSE;
	load(MAPFILE);
	showselection(GR_TRUE);
	showcoords(GR_TRUE);
}


static void
dobuttondown(GR_EVENT_BUTTON *bp)
{
	if (bp->wid != mapwid)
		return;

	if (bp->changebuttons & SELECTBUTTON) {
		showselection(GR_FALSE);
		selectx = bp->x;
		selecty = bp->y;
		selectptrx = bp->x;
		selectptry = bp->y;
		selectwidth = 0;
		selectheight = 0;
		selectmode = SELECT_SCALE;
		showselection(GR_TRUE);
	}

	if (bp->changebuttons & COORDBUTTON) {
		showcoords(GR_FALSE);
		ptrx = bp->x;
		ptry = bp->y;
		coordenabled = GR_TRUE;
		showcoords(GR_TRUE);
	}
}


static void
dobuttonup(GR_EVENT_BUTTON *bp)
{
	if (bp->wid != mapwid)
		return;

	if (bp->changebuttons & COORDBUTTON) {
		showcoords(GR_FALSE);
		coordenabled = GR_FALSE;
	}

	if (bp->changebuttons & SELECTBUTTON) {
		showselection(GR_FALSE);
		if (selectmode == SELECT_NONE)
			return;
		selectmode = SELECT_NONE;
		if (selectwidth <= 0)
			return;
		Longitude +=
			FIDIV(FIMUL(viewlong, selectx - mapxorig), mapwidth);
		Latitude -=
			FIDIV(FIMUL(viewlat, selecty - mapyorig), mapheight);
		setzoom(FIDIV(FIMUL(zoom, mapwidth), selectwidth));
		GrClearWindow(mapwid, GR_TRUE);
	}
}


static void
doposition(GR_EVENT_MOUSE *mp)
{
	GR_SIZE	temp;

	if (mp->wid != mapwid)
		return;

	if (coordenabled) {
		showcoords(GR_FALSE);
		ptrx = mp->x;
		ptry = mp->y;
		showcoords(GR_TRUE);
	}

	showselection(GR_FALSE);
	switch (selectmode) {
		case SELECT_SCALE:
			selectwidth = ABS(mp->x - selectx) * 2 + 1;
			selectheight = ABS(mp->y - selecty) * 2 + 1;
			temp = ((long) selectwidth) * selectyscale
				/ selectxscale;
			if (selectheight < temp)
				selectheight = temp;
			temp = ((long) selectheight) * selectxscale
				/ selectyscale;
			if (selectwidth < temp)
				selectwidth = temp;
			break;

		case SELECT_MOVE:
			selectx += (mp->x - selectptrx);
			selecty += (mp->y - selectptry);
			break;
	}

	selectptrx = mp->x;
	selectptry = mp->y;
	showselection(GR_TRUE);
}


static void
dokeydown(GR_EVENT_KEYSTROKE *kp)
{
	if (kp->wid != mapwid)
		return;

	if (selectmode != SELECT_NONE) {
		switch (kp->ch) {
			case 's':	/* scale selection */
				selectmode = SELECT_SCALE;
				break;

			case 'm':	/* move selection */
				selectmode = SELECT_MOVE;
				break;

			case '\033':	/* cancel selection */
			case 'c':
				showselection(GR_FALSE);
				selectmode = SELECT_NONE;
				break;
		}
		return;
	}

	switch (kp->ch) {
		case 'q':		/* quit */
		case 'Q':
			GrClose();
			exit(0);

		case 'r':		/* redraw total map */
		case 't':
		case ' ':
		case '\n':
			Longitude = ITOF(0);
			Latitude = ITOF(0);
			setzoom(ITOF(1));
			GrClearWindow(mapwid, GR_TRUE);
	}
}


/*
 * Draw or erase the current selection if any is defined.
 * The selection is a rectangle centered on a specified point, and with a
 * specified width and height.  Drawing and erasing the selection are the
 * same drawing operation because of the XOR operation.
 */
static void
showselection(GR_BOOL show)
{
	if ((show == 0) == (selectvisible == 0))
		return;
	if (selectmode == SELECT_NONE)
		return;
	GrRect(mapwid, xorgc, selectx - selectwidth / 2,
		selecty - selectheight / 2, selectwidth, selectheight);
	selectvisible = show;
}


/*
 * Draw or erase the coordinate string of the current pointer position.
 * Both of these are the same operation because of the XOR operation.
 */
static void
showcoords(GR_BOOL show)
{
	long	curlong;
	long	curlat;
	FLOAT	ptrlat;
	FLOAT	ptrlong;

	if (((show == 0) == (coordvisible == 0)) || !coordenabled)
		return;

	if (show) {
		ptrlat = FIDIV(FIMUL(viewlat, ptry), mapheight - 1);
		ptrlong = FIDIV(FIMUL(viewlong, ptrx), mapwidth - 1);

		curlat = FTOI(Latitude + latradius - ptrlat);
		curlong = FTOI(Longitude - longradius + ptrlong);

		if (curlong > 180*60)
			curlong -= 360*60;
		if (curlong < -180*60)
			curlong += 360*60;

		mintostr(coordstring, curlong);
		strcat(coordstring, "  ");
		mintostr(coordstring + strlen(coordstring), curlat);
	}

	GrText(mapwid, xorgc, coordx, coordy, coordstring, -1, GR_TFBOTTOM);
	coordvisible = show;
}


/*
 * Convert minutes to a string of the form "ddd'mm" and store it
 * into the indicated buffer.
 */
static void
mintostr(char *buf, long minutes)
{
	if (minutes < 0) {
		minutes = -minutes;
		*buf++ = '-';
	}
	sprintf(buf, "%d'%02d", (int)minutes / 60, (int)minutes % 60);
}


#if 0
/*
 * Convert "ddd'mm" to mins
 */
static long
degtomin(char *s)
{
	int	deg, minutes;
	char	str[10],*strchr(),*cp;

	strcpy(str,s);
	if (cp = strchr(str,'\047')) {
		*cp = '\0';
		minutes = atoi(++cp);
	} else
		minutes = 0;
	if ((deg = atoi(str)) < 0)
		minutes = -minutes;
	return(deg * 60 + minutes);
}
#endif


/*
 * Set the scale factors for the given zoom factor.
 * The factors 3 and 4 are here to compensate for the screen aspect ratio.
 */
static void
setzoom(FLOAT newzoom)
{
	zoom = newzoom;

	Y_Scale = FIDIV(FIMUL(zoom, mapheight * 3), 180 * 4);
	X_Scale = FIDIV(FIMUL(zoom, mapwidth), 360);

	viewlong = FFDIV(WSPAN, zoom);
	viewlat = FFDIV(HSPAN * 4 / 3, zoom);
	longradius = FIDIV(viewlong, 2);
	latradius = FIDIV(viewlat, 2);
}


/*
 * Pixels are found without arithmetic, as there are many points and long multiplies and
 * divides are slow on 16 bit systems.  For each axis a table has the lowest coordinate,
 * in minutes, of every pixel in view.  Points near each other are few entries apart.
 */
typedef struct {
	short	*bound;		/* bound[i] is the lowest coordinate of pixel i - orig */
	int	last;		/* last entry */
	int	orig;		/* entry of the center of view */
	int	cur;		/* entry of the last point */
	short	min, max;	/* coordinates in view */
	FLOAT	center;
	FLOAT	scale;
} AXIS;

static	short	xbound[MAPW + 4];
static	short	ybound[MAPH + 4];
static	AXIS	xaxis;
static	AXIS	yaxis;

/* divide rounding down, b is positive */
static long
floordiv(long a, long b)
{
	return (a >= 0) ? a / b : -((-a + b - 1) / b);
}

static short
toshort(long n)
{
	return (n > 32767) ? 32767 : (n < -32767) ? -32767 : n;
}

/* pixels from the center of view, for any coordinate */
static int
scalepoint(AXIS *ap, int coord)
{
	FLOAT	n = ITOF(coord) - ap->center;

	return FTOI(FFMUL(n, ap->scale)) / 60;
}

static void
setaxis(AXIS *ap, short *bound, int size, FLOAT center, FLOAT radius, FLOAT scale)
{
	int	i;
	long	n;

	ap->bound = bound;
	ap->orig = size / 2 + 1;
	ap->last = size + 3;
	ap->cur = ap->orig;
	ap->center = center;
	ap->scale = scale;
	ap->min = toshort(-floordiv(radius - center, SCALE));
	ap->max = toshort(floordiv(center + radius, SCALE));

	/* solves scalepoint() >= i - orig, which rounds towards the center */
	for (i = 1; i < ap->last; i++) {
		n = i - ap->orig;
		if (n > 0)
			n = -floordiv(-(n * 60 * SCALE * SCALE - (SCALE / 2) * (SCALE + 1)), scale);
		else
			n = floordiv((n - 1) * 60 * SCALE * SCALE - (SCALE / 2) * (SCALE + 1), scale) + 1;
		ap->bound[i] = toshort(-floordiv(-(n + center), SCALE));
	}
	ap->bound[0] = -32767 - 1;
	ap->bound[ap->last] = 32767;
}

/* the same as scalepoint(), for a coordinate in view */
static int
findpixel(AXIS *ap, int coord)
{
	register short	*bp = ap->bound + ap->cur;
	short		*end;

	if (coord < *bp) {
		end = ap->bound + 16;
		while (bp >= end && coord < bp[-16])
			bp -= 16;
		while (coord < *bp)
			bp--;
	} else if (coord >= bp[1]) {
		end = ap->bound + ap->last - 16;
		while (bp <= end && coord >= bp[16])
			bp += 16;
		while (coord >= bp[1])
			bp++;
	}
	ap->cur = bp - ap->bound;
	return ap->cur - ap->orig;
}

/*
 * Lines are collected and sent together, as each request takes the server much longer
 * than drawing a short line.
 */
#define	MAXPOINTS	120	/* must fit in MAXREQUESTSZ on ELKS */

static	GR_POINT	points[MAXPOINTS];
static	int		npoints;
static	int		stepx, stepy;	/* last line if one pixel long, or 0,0 */

static void
flushlines(void)
{
	if (npoints == 1)		/* a single point */
		points[npoints++] = points[0];
	if (npoints)
		GrPoly(mapwid, mapgc, npoints, points);
	npoints = 0;
}

static void
moveto(int x, int y)
{
	flushlines();
	points[0].x = x;
	points[0].y = y;
	npoints = 1;
	stepx = stepy = 0;
}

static void
lineto(int x, int y)
{
	GR_POINT	*lp;
	int		dx, dy;

	if (npoints == 0) {
		moveto(x, y);
		return;
	}
	lp = &points[npoints - 1];
	dx = x - lp->x;
	dy = y - lp->y;
	if (dx == 0 && dy == 0)
		return;
	if (dx < -1 || dx > 1 || dy < -1 || dy > 1)
		dx = dy = 0;
	else if (dx == stepx && dy == stepy) {	/* goes on straight */
		lp->x = x;
		lp->y = y;
		return;
	}
	if (npoints == MAXPOINTS) {
		int	oldx = lp->x;
		int	oldy = lp->y;

		moveto(oldx, oldy);
		lp = points;
	}
	stepx = dx;
	stepy = dy;
	lp[1].x = x;
	lp[1].y = y;
	npoints++;
}


/* read the header and blocks of the index file, once */
static void
loadindex(int fh)
{
	static GR_BOOL	done;
	struct stat	st;
	int		fd, size;

	if (done)
		return;
	done = GR_TRUE;
	fd = open(IDXFILE, O_RDONLY);
	if (fd < 0)
		return;
	if (read(fd, &indexhdr, sizeof(indexhdr)) != sizeof(indexhdr) ||
	    indexhdr.magic != INDEXMAGIC || indexhdr.nblocks <= 0 ||
	    indexhdr.nblocks > MAXBLOCKS || fstat(fh, &st) < 0 ||
	    (short)st.st_size != indexhdr.mapsize ||
	    (st.st_size / POINTSize + BLOCKPOINTS - 1) / BLOCKPOINTS != indexhdr.nblocks)
		indexhdr.magic = 0;
	else {
		size = indexhdr.nblocks * sizeof(BLOCK);
		if (read(fd, blocks, size) != size)
			indexhdr.magic = 0;
	}
	close(fd);
}

/* draw the whole world from the bitmaps in the index file, FALSE if there are none */
static GR_BOOL
drawworld(void)
{
	LAYER		layer;
	int		fd, i, n, pitch, rows;
	GR_BOOL		ok = GR_FALSE;

	if (indexhdr.magic != INDEXMAGIC || zoom != ITOF(1) || Latitude || Longitude ||
	    indexhdr.width != mapwidth || indexhdr.height != mapheight)
		return GR_FALSE;
	fd = open(IDXFILE, O_RDONLY);
	if (fd < 0)
		return GR_FALSE;
	lseek(fd, (long)(sizeof(INDEXHDR) + indexhdr.nblocks * sizeof(BLOCK)), SEEK_SET);
	for (i = 0; i < indexhdr.nlayers; i++) {
		if (read(fd, &layer, sizeof(layer)) != sizeof(layer))
			goto out;
		GrSetGCForeground(mapgc, code_colors[layer.color]);
		pitch = GR_BITMAP_SIZE(layer.width, 1) * sizeof(GR_BITMAP);
		rows = sizeof(pointbuf) / pitch;
		while (layer.height > 0) {
			n = MIN(rows, layer.height);
			if (read(fd, pointbuf, n * pitch) != n * pitch)
				goto out;
			GrBitmap(mapwid, mapgc, layer.x, layer.y, layer.width, n,
				(GR_BITMAP *)pointbuf);
			layer.y += n;
			layer.height -= n;
		}
	}
	ok = GR_TRUE;
out:
	close(fd);
	return ok;
}

/* TRUE if some point of a block may be in view, perhaps wrapped around */
static GR_BOOL
blockinview(BLOCK *bp)
{
	long	shift;

	if (bp->latmin > yaxis.max || bp->latmax < yaxis.min)
		return GR_FALSE;
	for (shift = -360L*60; shift <= 360L*60; shift += 360L*60)
		if (bp->lonmin + shift <= xaxis.max && bp->lonmax + shift >= xaxis.min)
			return GR_TRUE;
	return GR_FALSE;
}


/*
 * Read the database file and draw the world.
 */
static void
load(char *fn)
{
	register DBPOINT	*pp;
	DBPOINT		*pend;
	int		lon, lat;
	int		prevlon = 0, prevlat = 0;
	int		oldlong = 0;
	int		wrapmin, wrapmax;	/* half around the world from the center */
	int		lonmin = 1, lonmax = 0;	/* what is on the same pixel as the last point */
	int		latmin = 0, latmax = 0;
	GR_COORD	xnew, ynew;
	GR_BOOL		is_out;
	GR_BOOL		was_out;
	GR_BOOL		newseg;
	GR_COLOR	oldcolor;
	GR_COLOR	newcolor;
	int		n;
	int		fh;
	int		block = 0;
	BLOCK		*bp;

	oldcolor = -1;
	was_out = GR_FALSE;
	newseg = GR_FALSE;

	fh = open(fn, O_RDONLY);
	if (fh < 0) {
		GrClose();
		GrError("Cannot open %s\n", fn);
		exit(1);
	}

	loadindex(fh);
	if (drawworld()) {
		close(fh);
		return;
	}

	setaxis(&xaxis, xbound, mapwidth, Longitude, longradius, X_Scale);
	setaxis(&yaxis, ybound, mapheight, Latitude, latradius, Y_Scale);
	wrapmin = toshort(-floordiv(HSPAN - Longitude, SCALE));
	wrapmax = toshort(floordiv(Longitude + HSPAN, SCALE));

	for (;;) {
		n = PCount;
		if (indexhdr.magic == INDEXMAGIC) {
			/* points are only skipped when the one before is outside, too */
			n = block;
			while (was_out && block < indexhdr.nblocks && !blockinview(&blocks[block]))
				block++;
			if (block >= indexhdr.nblocks)
				break;
			if (block != n) {
				lseek(fh, (long)block * (BLOCKPOINTS * POINTSize), SEEK_SET);
				bp = &blocks[block - 1];
				prevlon = bp->lon;	/* oldlong is kept, as below */
				prevlat = bp->lat;
				if (prevlon < wrapmin)
					prevlon += 360*60;
				else if (prevlon > wrapmax)
					prevlon -= 360*60;
				newcolor = code_colors[bp->color];
				if (newcolor != oldcolor) {
					flushlines();
					oldcolor = newcolor;
					GrSetGCForeground(mapgc, oldcolor);
				}
			}
			/* read the blocks in view that follow, too */
			n = 0;
			do {
				block++;
				n += BLOCKPOINTS;
			} while (n < PCount && block < indexhdr.nblocks && blockinview(&blocks[block]));
		}
		if ((n = read(fh, pointbuf, n * POINTSize)) <= 0)
			break;
		for (pp = pointbuf,pend = pointbuf + n/POINTSize; pp < pend; pp++)
		{
			DBPOINT_CONVERT(pp);
			lon = pp->Lon;
			lat = pp->Lat;

			/* most points don't leave the pixel, skip them early */
			if (lon >= lonmin && lon <= lonmax &&
			    lat >= latmin && lat <= latmax && pp->Code <= 5) {
				oldlong = lon;
				continue;
			}
			lonmin = 1;
			lonmax = 0;

			if (pp->Code > 5) {
				newcolor = code_colors[pp->Code / 1000];
				if (newcolor != oldcolor) {
					flushlines();
					oldcolor = newcolor;
					GrSetGCForeground(mapgc, oldcolor);
				}
				newseg = GR_TRUE;
			}

			if (oldcolor == BLACK) {
				newseg = GR_FALSE;
				continue;
			}

			/* wrap around for East-West */
			if (lon < wrapmin)
				lon += 360*60;
			else if (lon > wrapmax)
				lon -= 360*60;

			/* ignore points outside magnified area */
			is_out = lon < xaxis.min || lon > xaxis.max ||
				lat < yaxis.min || lat > yaxis.max;
			if (is_out && was_out) {
				prevlon = lon;
				prevlat = lat;
				newseg = GR_FALSE;
				continue;
			}

			/* scale points w/in area, and the first outside */
			if (is_out) {
				xnew = mapxorig + scalepoint(&xaxis, lon);
				ynew = mapyorig - scalepoint(&yaxis, lat);
			} else {
				xnew = mapxorig + findpixel(&xaxis, lon);
				ynew = mapyorig - findpixel(&yaxis, lat);

				n = lon - pp->Lon;
				lonmin = MAX(xbound[xaxis.cur], xaxis.min) - n;
				lonmax = MIN(xbound[xaxis.cur + 1] - 1, xaxis.max) - n;
				latmin = MAX(ybound[yaxis.cur], yaxis.min);
				latmax = MIN(ybound[yaxis.cur + 1] - 1, yaxis.max);
			}
			n = oldlong - pp->Lon;

			/* if new segment, move to place */
			if (newseg || n > 180*60 || n < -180*60)
				moveto(xnew, ynew);
			else {
				if (was_out)
					moveto(mapxorig + scalepoint(&xaxis, prevlon),
						mapyorig - scalepoint(&yaxis, prevlat));
				lineto(xnew, ynew);
			}
			oldlong = pp->Lon;
			prevlon = lon;
			prevlat = lat;
			was_out = is_out;
			newseg = GR_FALSE;
		}
	}
	flushlines();
	close(fh);
}

/* END CODE */
