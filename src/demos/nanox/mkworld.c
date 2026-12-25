/*
 * Make the index file of nxworld, see INDEXHDR in nxworld.c. Runs on the host, in src:
 *
 *	cc -DUNIX=1 -DSCREEN_MINDSET=1 -Iinclude -o mkworld demos/nanox/mkworld.c
 *	./mkworld images/demos/nanox/nxworld.idx
 *
 * The finished map is drawn by the code of nxworld itself. Without SCREEN_MINDSET
 * it has the size of the map on other systems. For little endian hosts only.
 */
#define IDXFILE	""			/* not used while making it */
#define main	nxworld_main
#include "nxworld.c"
#undef main

static unsigned char	picture[MAPH][MAPW];	/* index in code_colors */
static int		pencolor;

static void
point(int x, int y)
{
	if (x >= 0 && x < mapwidth && y >= 0 && y < mapheight)
		picture[y][x] = pencolor;
}

/* the same pixels as GdLine() */
static void
line(int x1, int y1, int x2, int y2)
{
	int	xdelta = abs(x2 - x1);
	int	ydelta = abs(y2 - y1);
	int	xinc = (x2 > x1) ? 1 : (x2 < x1) ? -1 : 0;
	int	yinc = (y2 > y1) ? 1 : (y2 < y1) ? -1 : 0;
	int	rem;

	point(x1, y1);
	if (xdelta >= ydelta) {
		rem = xdelta / 2;
		while (x1 != x2) {
			x1 += xinc;
			rem += ydelta;
			if (rem >= xdelta) {
				rem -= xdelta;
				y1 += yinc;
			}
			point(x1, y1);
		}
	} else {
		rem = ydelta / 2;
		while (y1 != y2) {
			y1 += yinc;
			rem += xdelta;
			if (rem >= ydelta) {
				rem -= ydelta;
				x1 += xinc;
			}
			point(x1, y1);
		}
	}
}

void
GrPoly(GR_DRAW_ID id, GR_GC_ID gc, GR_COUNT count, GR_POINT *p)
{
	for (; count > 1; count--, p++)
		line(p[0].x, p[0].y, p[1].x, p[1].y);
}

void
GrSetGCForeground(GR_GC_ID gc, GR_COLOR color)
{
	for (pencolor = 1; code_colors[pencolor] != color; pencolor++)
		continue;
}

/* used by other parts of nxworld.c only */
int GdError(const char *format, ...) { return 0; }
int GrOpen(void) { return -1; }
void GrClose(void) {}
void GrGetScreenInfo(GR_SCREEN_INFO *si) {}
GR_WINDOW_ID GrNewWindow(GR_WINDOW_ID parent, GR_COORD x, GR_COORD y, GR_SIZE width,
	GR_SIZE height, GR_SIZE bordersize, GR_COLOR background, GR_COLOR bordercolor) { return 0; }
void GrSetWMProperties(GR_WINDOW_ID wid, GR_WM_PROPERTIES *props) {}
void GrSelectEvents(GR_WINDOW_ID wid, GR_EVENT_MASK eventmask) {}
void GrMapWindow(GR_WINDOW_ID wid) {}
GR_GC_ID GrNewGC(void) { return 0; }
void GrSetGCMode(GR_GC_ID gc, int mode) {}
void GrSetGCUseBackground(GR_GC_ID gc, GR_BOOL flag) {}
void GrGetNextEvent(GR_EVENT *ep) {}
void GrClearArea(GR_WINDOW_ID wid, GR_COORD x, GR_COORD y, GR_SIZE width, GR_SIZE height,
	int exposeflag) {}
void GrRect(GR_DRAW_ID id, GR_GC_ID gc, GR_COORD x, GR_COORD y, GR_SIZE width, GR_SIZE height) {}
void GrText(GR_DRAW_ID id, GR_GC_ID gc, GR_COORD x, GR_COORD y, void *str, GR_COUNT count,
	GR_TEXTFLAGS flags) {}
void GrBitmap(GR_DRAW_ID id, GR_GC_ID gc, GR_COORD x, GR_COORD y, GR_SIZE width,
	GR_SIZE height, GR_BITMAP *imagebits) {}

static void
writelayer(FILE *fp, int color)
{
	LAYER	l;
	int	x, y, x1 = MAPW, y1 = MAPH, x2 = -1, y2 = -1;

	for (y = 0; y < mapheight; y++)
		for (x = 0; x < mapwidth; x++)
			if (picture[y][x] == color) {
				x1 = MIN(x1, x);
				x2 = MAX(x2, x);
				y1 = MIN(y1, y);
				y2 = MAX(y2, y);
			}
	if (x2 < 0)
		return;
	l.color = color;
	l.x = x1;
	l.y = y1;
	l.width = x2 - x1 + 1;
	l.height = y2 - y1 + 1;
	fwrite(&l, sizeof(l), 1, fp);
	for (y = y1; y <= y2; y++)
		for (x = 0; x < l.width; x += 16) {
			unsigned short	word = 0;
			int		i;

			for (i = 0; i < 16; i++)
				if (x + i < l.width && picture[y][x1 + x + i] == color)
					word |= 0x8000 >> i;
			fwrite(&word, sizeof(word), 1, fp);
		}
	indexhdr.nlayers++;
}

int
main(int argc, char **argv)
{
	FILE		*fp;
	DBPOINT		p;
	BLOCK		*bp = blocks;
	long		n = 0;
	int		color = 0;

	if (argc != 2) {
		fprintf(stderr, "Usage: mkworld indexfile\n");
		return 1;
	}
	if ((fp = fopen(MAPFILE, "rb")) == NULL) {
		perror(MAPFILE);
		return 1;
	}
	for (; fread(&p, POINTSize, 1, fp) == 1; n++) {
		bp = &blocks[n / BLOCKPOINTS];
		if (n / BLOCKPOINTS >= MAXBLOCKS) {
			fprintf(stderr, "Too many points\n");
			return 1;
		}
		if (n % BLOCKPOINTS == 0) {
			bp->latmin = bp->latmax = p.Lat;
			bp->lonmin = bp->lonmax = p.Lon;
		}
		bp->latmin = MIN(bp->latmin, p.Lat);
		bp->latmax = MAX(bp->latmax, p.Lat);
		bp->lonmin = MIN(bp->lonmin, p.Lon);
		bp->lonmax = MAX(bp->lonmax, p.Lon);
		bp->lat = p.Lat;
		bp->lon = p.Lon;
		if (p.Code > 5)
			color = p.Code / 1000;
		if (code_colors[color] == BLACK) {	/* load() ignores these points */
			fprintf(stderr, "Point %ld has no color\n", n);
			return 1;
		}
		bp->color = color;
	}
	fclose(fp);

	mapwidth = MAPW - 2;
	mapheight = MAPH - 2;
	mapxorig = mapwidth / 2;
	mapyorig = mapheight / 2;
	setzoom(ITOF(1));
	load(MAPFILE);

	if ((fp = fopen(argv[1], "wb")) == NULL) {
		perror(argv[1]);
		return 1;
	}
	indexhdr.magic = INDEXMAGIC;
	indexhdr.nblocks = (n + BLOCKPOINTS - 1) / BLOCKPOINTS;
	indexhdr.mapsize = (short)(n * POINTSize);
	indexhdr.width = mapwidth;
	indexhdr.height = mapheight;
	fwrite(&indexhdr, sizeof(indexhdr), 1, fp);
	fwrite(blocks, sizeof(BLOCK), indexhdr.nblocks, fp);
	for (color = 1; color < 8; color++)
		writelayer(fp, color);
	rewind(fp);
	fwrite(&indexhdr, sizeof(indexhdr), 1, fp);	/* with nlayers */
	if (fclose(fp)) {
		perror(argv[1]);
		return 1;
	}
	return 0;
}
