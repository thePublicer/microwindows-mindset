/* Mindset graphics coprocessor (GCP) and palette, without the graphics BIOS.
 *
 * The GCP reads a mailbox at BFD7:4: status, global mode and the address of a command
 * of 14 words, and starts with a write to port 8300h. It takes words high byte first.
 * This fills in the command that the BIOS made when it set the mode, in the same place
 * and in the same way, so that the BIOS can go on using the GCP afterwards.
 *
 * Setting the mode is left to the BIOS. In text mode it draws the characters itself, in
 * its display interrupt, and only its own mode set stops that.
 */
#include "device.h"
#include "vgaplan4.h"
#include "gcp_mindset.h"

#define FBSEG           0xB800
#define MAILBOX         0x7D74          /* in FBSEG */
#define GCP_DONE        0x0200          /* in the status word */
#define GCP_START       0x8300
#define WAIT            ".byte 0x9B\n\t"  /* for the BUSY pin, the assembler wants an FPU for it */

/* words of the command, addresses are of whole words and shifts count from the right */
#define C_MODE          0
#define C_SRCADDR       1
#define C_SRCSHIFT      2
#define C_DSTADDR       3
#define C_DSTSHIFT      4
#define C_WIDTH         5               /* in bits */
#define C_HEIGHT        6
#define C_SRCPITCH      7
#define C_DSTPITCH      8
#define C_READMASK      9
#define C_SRCSEG        10
#define C_PATTERN       (-1)            /* word before the command, not read by the GCP itself */

#define MODE_BPP        0x0018          /* log2 of the bits per pixel, set by the BIOS */
#define MODE_SRCINC     0x0001          /* advance in the source, not set for a pattern */

/* ports */
#define DISP_DATA       0x8320
#define DISP_CTRL       0x8322          /* low 3 bits select the register to write */
#define DISP_MODE       0x0F00
#define REG_COLOR       1               /* palette index, and the border afterwards */
#define REG_PALETTE     4
#define REG_SYNC        5               /* read and written */
#define SYNC_GENLOCK    0x0200

/* BIOS flags in the segment at 40h */
#define BIOS_CHANGED    0x12
#define PALETTE_CHANGED 0x02            /* display interrupt will load the BIOS's palette */
#define BIOS_DISPLAY    0x15
#define DISPLAY_TV      0x4000
#define DISPLAY_GENLOCK 0x0200          /* loaded into REG_SYNC when the BIOS sets it */

typedef volatile unsigned int __far *FARWORD;

static FARWORD cmd;
static unsigned int cmdseg, cmdoff;     /* as the GCP wants them */
static unsigned int cmdmode;
static unsigned int bpp, pitch;

static inline __attribute__((always_inline)) unsigned int swap(unsigned int v)
{
    __asm__ ("xchg %%al, %%ah" : "+a"(v));
    return v;
}
static unsigned int inport(unsigned int port)
{
    unsigned int v;

    __asm__ volatile ("in %%dx, %%ax" : "=a"(v) : "d"(port));
    return v;
}
static void outport(unsigned int port, unsigned int v)
{
    __asm__ volatile ("out %%ax, %%dx" : : "a"(v), "d"(port));
}
/* Start the command and wait for its end, as the GCP runs beside the CPU, which may use the
 * same pixels next. Interrupts are taken meanwhile: a late one can lose a byte of a mouse
 * report, which the BIOS then reads as a jump or a key. There is a pause between reads of the
 * status, as each takes a memory cycle from the GCP. The last WAIT is for the BUSY pin.
 */
static void gcp_run(void)
{
    __asm__ volatile (
        "push %%es\n\t"
        "mov %%ax, %%es\n\t"
        WAIT
        "cli\n\t"
        "movw $0, %%es:(%%bx)\n\t"
        "sti\n\t"                       /* takes effect after the next instruction */
        "out %%ax, %%dx\n"
        "1:\n\t"
        "mov $12, %%cx\n"
        "2:\n\t"
        "loop 2b\n\t"
        "testw %1, %%es:(%%bx)\n\t"
        "jz 1b\n\t"
        WAIT
        "pop %%es"
        : : "a"(FBSEG), "i"(GCP_DONE), "b"(MAILBOX), "d"(GCP_START)
        : "cx", "cc", "memory");
}
/* call after the BIOS has set the mode */
void gcp_init(PSD psd)
{
    FARWORD box = (FARWORD)MK_FP(FBSEG, MAILBOX);

    cmdoff = box[2];
    cmdseg = box[3];
    cmd = (FARWORD)MK_FP(swap(cmdseg), swap(cmdoff));
    cmdmode = cmd[C_MODE] & MODE_BPP;
    bpp = psd->bpp;
    pitch = psd->xres / 8 * bpp;
}
/* destination and size */
static void set_dest(MWCOORD x, MWCOORD y, MWCOORD w, MWCOORD h)
{
    unsigned int bits = (unsigned int)x * bpp;

    cmd[C_DSTADDR] = swap((unsigned int)y * pitch + ((bits >> 3) & ~1));
    cmd[C_DSTSHIFT] = swap(15 - (bits & 15));
    cmd[C_WIDTH] = swap((unsigned int)w * bpp);
    cmd[C_HEIGHT] = swap(h);
    cmd[C_READMASK] = 0xFFFF;
}
/* fill on the screen, pattern is a word of pixels */
void gcp_fill(MWCOORD x, MWCOORD y, MWCOORD w, MWCOORD h, unsigned int pattern)
{
    cmd[C_PATTERN] = pattern;
    cmd[C_MODE] = cmdmode;
    cmd[C_SRCADDR] = swap(swap(cmdoff) - 2);
    cmd[C_SRCSHIFT] = swap(15);
    cmd[C_SRCPITCH] = swap(2);
    cmd[C_SRCSEG] = cmdseg;
    cmd[C_DSTPITCH] = swap(pitch);
    set_dest(x, y, w, h);
    gcp_run();
}
/* copy from the screen or a memory surface to the screen */
static void gcp_copy(MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
                     PSD s, MWCOORD sx, MWCOORD sy)
{
    unsigned int bits = (unsigned int)sx * bpp;
    unsigned int spitch = s->pitch, dpitch = pitch;
    unsigned int addr = 0, seg = FBSEG;

    if (!(s->flags & PSF_SCREEN)) {
        addr = (unsigned int)s->addr;
        __asm__ ("mov %%ds, %0" : "=r"(seg));
    } else if (dy > sy) {               /* moving down: from bottom to top */
        sy += h - 1;
        dy += h - 1;
        spitch = -spitch;
        dpitch = -dpitch;
    }
    cmd[C_MODE] = cmdmode | MODE_SRCINC;
    cmd[C_SRCADDR] = swap(addr + (unsigned int)sy * s->pitch + ((bits >> 3) & ~1));
    cmd[C_SRCSHIFT] = swap(15 - (bits & 15));
    cmd[C_SRCPITCH] = swap(spitch);
    cmd[C_SRCSEG] = swap(seg);
    cmd[C_DSTPITCH] = swap(dpitch);
    set_dest(dx, dy, w, h);
    gcp_run();
    cmd[C_DSTPITCH] = swap(pitch);      /* the BIOS expects it to stay */
}
/* copy a rectangle to the screen, returns 0 if the GCP can't */
int gcp_blit(PSD d, MWCOORD dx, MWCOORD dy, MWCOORD w, MWCOORD h,
             PSD s, MWCOORD sx, MWCOORD sy)
{
    MWCOORD x, i, step;

    if (!(d->flags & PSF_SCREEN) || w <= 0 || h <= 0 ||
        (!(s->flags & PSF_SCREEN) && (((unsigned int)s->addr | s->pitch) & 1)))
        return 0;
    if ((s->flags & PSF_SCREEN) && dy == sy && dx > sx) {
        /* to the right in the same rows: in strips that don't overlap, from the right */
        step = dx - sx;
        for (x = w; x > 0; x -= i) {
            i = x < step ? x : step;
            gcp_copy(dx+x-i, dy, i, h, s, sx+x-i, sy);
        }
    } else if (dx != sx || dy != sy || d != s)
        gcp_copy(dx, dy, w, h, s, sx, sy);
    return 1;
}
/* invert count bytes of the screen that are step apart, for the outlines of windows */
void mindset_xor(unsigned int off, int count, int step, unsigned int value)
{
    if (count <= 0)
        return;
    __asm__ volatile (
        "push %%es\n\t"
        "mov %%dx, %%es\n"
        "1:\n\t"
        "xorb %%al, %%es:(%%di)\n\t"
        "add %%bx, %%di\n\t"
        "loop 1b\n\t"
        "pop %%es"
        : "+D"(off), "+c"(count)
        : "b"(step), "a"(value), "d"(FBSEG)
        : "cc", "memory");
}
/* mode bits of the display controller */
unsigned int mindset_dispmode(void)
{
    return inport(DISP_CTRL) & DISP_MODE;
}
/*
 * Load the palette, count colors in the format of the graphics BIOS, and the color of the
 * border. With fewer than 16 colors only entries 0, 4, 8 and 12 are used, or 0 and 4, and entry 15 is
 * the border.
 */
void mindset_loadpalette(const unsigned int *colors, int ncolors, int border)
{
    volatile unsigned char __far *changed = (volatile unsigned char __far *)MK_FP(0x40, BIOS_CHANGED);
    int tv = *(FARWORD)MK_FP(0x40, BIOS_DISPLAY) & DISPLAY_TV;
    unsigned int entry[16], ctrl, v;
    unsigned int wait = 0xFFFF;
    int i;

    for (i = 0; i < 16; i++) {
        if (ncolors == 16)
            v = colors[i];
        else if (i == 0)
            v = colors[0];
        else if (ncolors == 2)
            v = colors[i == 4];
        else
            v = colors[(i & 3) ? border : i >> 2];
        if (!tv)                        /* 4 bits for a monitor take the place of the low ones */
            v = (((v << 4) | (v >> 12)) & ~0x0200) | (v & 0x0200);
        entry[i] = swap(v);
    }

    /* after a mode set the display interrupt loads the BIOS's own palette, let it go first */
    while ((*changed & PALETTE_CHANGED) && --wait)
        continue;

    __asm__ volatile ("cli");           /* the display interrupt selects registers too */
    ctrl = inport(DISP_CTRL);
    v = ctrl & 0xEFF8;
    outport(DISP_CTRL, v | REG_COLOR);
    outport(DISP_DATA, 0);
    outport(DISP_CTRL, v | REG_PALETTE);
    for (i = 0; i < 16; i++)            /* the index advances by itself */
        outport(DISP_DATA, entry[i]);
    outport(DISP_CTRL, v | REG_COLOR);
    outport(DISP_DATA, swap(ncolors == 16 ? border : 15));
    outport(DISP_CTRL, ctrl);
    __asm__ volatile ("sti");
}
/*
 * Lock the display to the external video, which shows through the colors without
 * MINDSET_OPAQUE. The kernel ends it with the graphics mode.
 */
void mindset_genlock(void)
{
    unsigned int ctrl, v;

    __asm__ volatile (
        "cli\n\t"                       /* the display interrupt uses these, too */
        "push %%es\n\t"
        "mov %0, %%es\n\t"
        "orw %1, %%es:(%2)\n\t"
        "pop %%es"
        : : "a"(0x40), "i"(DISPLAY_GENLOCK), "b"(BIOS_DISPLAY) : "cc", "memory");
    ctrl = inport(DISP_CTRL);
    outport(DISP_CTRL, (ctrl & 0xEF88) | (REG_SYNC << 4) | REG_SYNC);
    v = inport(DISP_DATA);
    outport(DISP_DATA, v | SYNC_GENLOCK);
    outport(DISP_CTRL, ctrl);
    __asm__ volatile ("sti");
}
