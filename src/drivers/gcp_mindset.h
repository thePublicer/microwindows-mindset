/* Mindset graphics coprocessor and palette, see gcp_mindset.c */
void gcp_init(PSD psd);
void gcp_fill(MWCOORD x, MWCOORD y, MWCOORD w, MWCOORD h, unsigned int pattern);
int gcp_blit(PSD d, MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
             PSD s, MWCOORD sx, MWCOORD sy);
unsigned int mindset_dispmode(void);
void mindset_loadpalette(const unsigned int *colors, int ncolors);

/* text, see glyph_mindset.c */
void mindset_glyph(PSD p, PMWBLITPARMS gc);
