/* Mindset graphics coprocessor and palette, see gcp_mindset.c */
void gcp_init(PSD psd);
void gcp_fill(MWCOORD x, MWCOORD y, MWCOORD w, MWCOORD h, unsigned int pattern);
int gcp_blit(PSD d, MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
             PSD s, MWCOORD sx, MWCOORD sy);
void mindset_xor(unsigned int off, int count, int step, unsigned int value);
unsigned int mindset_dispmode(void);
void mindset_loadpalette(const unsigned int *colors, int ncolors, int border);
void mindset_genlock(void);
#define MINDSET_OPAQUE  0x0200          /* in a palette color: covers the external video */

/* mouse pointer, see cursor_mindset.c */
void mindset_showcursor(PSD psd, MWCOORD x, MWCOORD y, int width, int height,
                        const MWIMAGEBITS *image, const MWIMAGEBITS *mask,
                        MWPIXELVALHW fg, MWPIXELVALHW bg);
void mindset_hidecursor(void);

/* text, see glyph_mindset.c */
void mindset_glyph(PSD p, PMWBLITPARMS gc);
