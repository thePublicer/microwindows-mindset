/*   
 * nxterm - terminal emulator for Nano-X
 *
 * (C) 1994,95,96 by Torsten Scherer (TeSche)
 * itschere@techfak.uni-bielefeld.de
 *
 * - quite some changes for W1R1
 * - yet more changes for W1R2
 *
 * TeSche 01/96:
 * - supports W_ICON & W_CLOSE
 * - supports /etc/utmp logging for SunOS4 and Linux
 * - supports catching of console output for SunOS4
 * Phx 02-06/96:
 * - supports NetBSD-Amiga
 * Eero 11/97:
 * - unsetenv(DISPLAY), setenv(LINES, COLUMNS).
 * - Add new text modes (you need to use terminfo...).
 * Eero 2/98:
 * - Implemented fg/bgcolor setting.  With monochrome server it changes
 *   bgmode variable, which tells in which mode to draw to screen
 *   (M_CLEAR/M_DRAW) and affects F_REVERSE settings.
 * - Added a couple of checks.
 * 1/23/10 ghaerr
 *  added support for UNIX98 ptys (Linux default)
 *  added ngterm terminal type and environment variable
 *
 * TODO:
 * - Allocate and set sensible window palette for fg/bg color setting.
 * - add scroll-region ('cs') command. Fairly many programs
 *   can take advantage of that.
 * - Add xterm like mouse event to terminfo key event conversion... :)
 *
 * Georg 16th Nov 2013:
 * - Added ANSI emulation with color support and scrolling region support
 *   tested the emulation with the Nano editor.
 *   made ANSI the default, select vt52 with -5 command line switch
 * - 8th Dec 2013: improved ANSI emulation and Nano support 
 * - 15th Dec 2013: added reading program from command line for Linux
 *   use double quotes when calling from a script e.g.:
 *   bin/nano-X & bin/nxterm "ls -l *.sh >test.log" & sleep 10000
 */

#define GR_COLOR_WHITESMOKE MWRGB(245, 245, 245)
#define GR_COLOR_GAINSBORO MWRGB(220, 220, 220)
#define GR_COLOR_ANTIQUEWHITE MWRGB(250, 235, 215)
#define GR_COLOR_BLANCHEDALMOND MWRGB(255, 235, 205)
#define GR_COLOR_LAVENDER MWRGB(230, 230, 250)
#define GR_COLOR_WHITE MWRGB(255, 255, 255)

#define _XOPEN_SOURCE 600
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MWINCLUDECOLORS
#include "nano-X.h"
#include "nxterm.h"
#include "uni_std.h"

#if UNIX
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#endif

#if ELKS
#define stdcol 80
#define stdrow 25
#define KBDBUF 1024
#else
#define stdcol 80
#define stdrow 50
#define KBDBUF 10240
#endif

#define TITLE "nxterm"
#define stdforeground BLACK
#define stdbackground LTGRAY
//#define stdbackground GR_COLOR_GAINSBORO
//#define stdbackground BLUE
#define LINEBUF stdcol

/*
 * globals
 */
GR_WINDOW_ID w1;                /* id for window */
GR_WINDOW_ID grip;              /* invisible, in the bottom right corner */
GR_GC_ID gc1;                   /* graphics context */
GR_FONT_ID regFont;
/* GR_FONT_ID boldFont; */
GR_SCREEN_INFO si;              /* screen info */
GR_FONT_INFO fi;                /* Font Info */

#define fonh fi.height
#define fonw fi.maxwidth

GR_WINDOW_INFO wi;
GR_GC_INFO gi;
GR_BOOL havefocus = GR_FALSE;
pid_t   pid;
short   winw, winh;
int     termfd;
int     visualbell;
int     largefont;              /* don't use the small font */
int     fgcolor[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11};
int     bgcolor[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11};
int     scrolledFlag;           /* set when screen has been scrolled up */
int     isMaximized = 0;

int     scrolltop;
int     scrollbottom;
int     ReverseMode = 0;
int     semicolonflag = 0;
int     nobracket = 0;
int     roundbracket = 0;
int     savex;
int     savey;
char   *startprogram;

/* the terminal code, almost like VT52 */
#define ANSI 0
#define VT52 1
int     termtype = ANSI;
int     bgmode, escstate, curx, cury, curon, curvis;
int     savx, savy, wrap, style;
int     wrapnext;               /* last column written, next character wraps */
int     col, row, colmask = 0x7f, rowmask = 0x7f;
int     sbufcnt = 0;
int     sbufx, sbufy;
char    lineBuffer[LINEBUF + 1];
char   *sbuf = lineBuffer;

int     term_init(void);
void    sflush(void);
void    sadd(char c);
void    show_cursor(void);
void    draw_cursor(void);
void    hide_cursor(void);
void    vscrollup(int lines);
void    vscrolldown(int lines);
void    esc5(unsigned char c);
void    esc4(unsigned char c);
void    esc3(unsigned char c);
void    esc2(unsigned char c);
void    esc1(unsigned char c);
void    esc0(unsigned char c);
void    esc100(unsigned char c);
//ANSI codes
void    printc(unsigned char c);
void    init(void);
void    term(void);
void    usage(void);
int     do_special_key(unsigned char *buffer, int key, int modifiers);
int     do_special_key_ansi(unsigned char *buffer, int key, int modifiers);
void    pos_xaxis(int c);       /* cursor position x axis for ansi */
void    pos_yaxis(int c);       /* cursor position x axis for ansi */
void    rendition(int escvalue);

/* ************************************************************************* */

/*
 * What is in the window, to draw it again after it was covered or outside the screen.
 * Output only changes this. When all that was read is done, update() scrolls the window
 * once for all lines and draws what changed.
 * Coordinates are in pixels but always of whole characters.
 */
static int      maxcol, maxrow;                 /* largest window on this screen */
static char     **cells;                        /* rows of maxcol characters */
static unsigned char **attrs;                   /* color numbers, foreground in high bits */
static unsigned char (*changed)[2];             /* first column to draw, and after the last */
static int      shift, shifttop, shiftbottom;   /* rows to scroll up, or down if negative */
static GR_COLOR colors[16];                     /* colors in use, by number */
static int      ncolors;
static int      fgnum, bgnum;                   /* current colors */
static int      gcfg = -1, gcbg = -1;           /* colors in gc1, -1 if others */
static int      offbottom;                      /* window extends below the screen */
static char     *wrapped;                       /* text goes on in the next row */

/*
 * The left button selects text and copies it when released, the right button pastes.
 * The text is in a file, for all windows, and here in case the disk is full. Positions
 * are between characters, counted from the top left, col to a row.
 */
#define CLIPFILE    "/tmp/clipboard"
#define EVENTS      (GR_EVENT_MASK_BUTTON_DOWN | GR_EVENT_MASK_BUTTON_UP | \
                    GR_EVENT_MASK_EXPOSURE | GR_EVENT_MASK_KEY_DOWN | \
                    GR_EVENT_MASK_FOCUS_IN | GR_EVENT_MASK_FOCUS_OUT | \
                    GR_EVENT_MASK_UPDATE | GR_EVENT_MASK_CLOSE_REQ)

static char     *clip;
static int      clipsize;
static int      cliplen, pastepos;              /* pasting if pastepos < cliplen */
static int      selecting;                      /* left button is down */
static int      selected;                       /* selection is shown */
static int      selstart, selend;

/*
 * The window is resized by dragging the grip. An outline shows the new size, in whole
 * characters. The window manager may set any size, which is then rounded.
 */
#define GRIP        8                           /* size in pixels */
#define GRIP_EVENTS (GR_EVENT_MASK_BUTTON_DOWN | GR_EVENT_MASK_BUTTON_UP)
#define MINCOL      16
#define MINROW      3

static int      sizing;                         /* button is down on the grip */
static int      newcol, newrow;
static int      left, top;                      /* of the window on the screen */
static int      gripx, gripy;                   /* from the button to the corner */

static int
color_number(GR_COLOR c)
{
    int     i;

    for (i = 0; i < ncolors; i++)
        if (colors[i] == c)
            return i;
    if (ncolors < 16)
        ncolors++;
    else {
        i = 15;
        gcfg = gcbg = -1;                       /* number has another color now */
    }
    colors[i] = c;
    return i;
}

static void
set_foreground(GR_COLOR c)
{
    fgnum = color_number(c);
}

static void
set_background(GR_COLOR c)
{
    bgnum = color_number(c);
}

/* keep the current colors, others may be set for a while to fill */
static void
save_colors(void)
{
    gi.foreground = colors[fgnum];
    gi.background = colors[bgnum];
}

/* columns x to end of a row must be drawn */
static void
mark(int y, int x, int end)
{
    unsigned char *p = changed[y];

    if (p[0] >= p[1]) {
        p[0] = x;
        p[1] = end;
        return;
    }
    if (x < p[0])
        p[0] = x;
    if (end > p[1])
        p[1] = end;
}

/* fill with the foreground color */
static void
fill_cells(int x, int y, int w, int h)
{
    int     cx = x / fonw, cy = y / fonh;
    int     cw = w / fonw, last = (y + h) / fonh;

    if (cy < 0)
        cy = 0;
    if (cx < 0 || cx >= col || cw <= 0)
        return;
    if (cw > col - cx)
        cw = col - cx;
    if (last > row)
        last = row;
    for (; cy < last; cy++) {
        memset(&cells[cy][cx], ' ', cw);
        memset(&attrs[cy][cx], (fgnum << 4) | fgnum, cw);
        mark(cy, cx, cx + cw);
        if (cx + cw == col)
            wrapped[cy] = 0;
    }
}

/* columns x to the last one of the buffer, also those not shown */
static void
blank(int y, int x)
{
    memset(&cells[y][x], ' ', maxcol - x);
    memset(&attrs[y][x], color_number(stdbackground) * 0x11, maxcol - x);
    wrapped[y] = 0;
}

static void
init_cells(void)
{
    int     y;

    for (y = 0; y < maxrow; y++)
        blank(y, 0);
}

/* get memory for the largest window */
static int
alloc_cells(void)
{
    char    *p;
    int     y;

    maxcol = (si.cols - 4) / fonw;
    maxrow = (si.rows - 30) / fonh;
    if (maxcol > 250)                           /* they are in bytes */
        maxcol = 250;
    if (maxrow > 125)
        maxrow = 125;
    clipsize = maxrow * (maxcol + 1);
    cells = malloc(maxrow * sizeof(*cells));
    attrs = malloc(maxrow * sizeof(*attrs));
    changed = calloc(maxrow, sizeof(*changed));
    wrapped = malloc(maxrow);
    clip = malloc(clipsize);
    p = malloc(maxrow * maxcol * 2);
    if (!cells || !attrs || !changed || !wrapped || !clip || !p)
        return -1;
    for (y = 0; y < maxrow; y++) {
        cells[y] = p + y * maxcol;
        attrs[y] = (unsigned char *)p + (maxrow + y) * maxcol;
    }
    return 0;
}

static void
clear_cells(void)
{
    int     y;

    init_cells();
    for (y = 0; y < row; y++)
        mark(y, 0, col);
}

static void
draw_text(int x, int y, char *str, int n)
{
    int     cx = x / fonw, cy = y / fonh;

    if (cx < 0 || cy < 0 || cx >= col || cy >= row)
        return;
    if (n > col - cx)
        n = col - cx;
    memcpy(&cells[cy][cx], str, n);
    memset(&attrs[cy][cx], (fgnum << 4) | bgnum, n);
    mark(cy, cx, cx + n);
    if (cx + n == col)
        wrapped[cy] = 0;
}

static void
set_colors(int fg, int bg)
{
    if (fg != gcfg)
        GrSetGCForeground(gc1, colors[gcfg = fg]);
    if (bg != gcbg)
        GrSetGCBackground(gc1, colors[gcbg = bg]);
}

static void
invert_rect(int x, int y, int w, int h)
{
    GrSetGCMode(gc1, GR_MODE_XOR);
    GrSetGCForeground(gc1, WHITE);
    GrFillRect(w1, gc1, x, y, w, h);
    GrSetGCMode(gc1, GR_MODE_COPY);
    gcfg = -1;
}

/* show or hide a part of the selection, in either order */
static void
invert(int from, int to)
{
    int     x, n;

    if (from > to) {
        n = from;
        from = to;
        to = n;
    }
    for (; from < to; from += n) {
        x = from % col;
        n = to - from;
        if (x == 0 && n >= col) {               /* all full rows at once */
            n -= n % col;
            invert_rect(0, from / col * fonh, winw, n / col * fonh);
        } else {
            if (n > col - x)
                n = col - x;
            invert_rect(x * fonw, from / col * fonh, n * fonw, fonh);
        }
    }
}

static void
hide_selection(void)
{
    if (selected)
        invert(selstart, selend);
    selected = 0;
}

/* draw columns x to end of a row from the buffer, without cursor */
static void
draw_row(int y, int x, int end)
{
    int     n, len, fg, bg;
    int     from = y * col + x, to = y * col + end;

    if (y == cury && curx >= x && curx < end)
        curvis = 0;
    for (; x < end; x += n) {
        bg = attrs[y][x] & 15;
        fg = -1;
        len = 0;                                /* without spaces at the end */
        for (n = 0; x + n < end && (attrs[y][x + n] & 15) == bg; n++) {
            if (cells[y][x + n] == ' ')
                continue;
            if (fg >= 0 && attrs[y][x + n] >> 4 != fg)
                break;
            fg = attrs[y][x + n] >> 4;
            len = n + 1;
        }
        if (len) {
            set_colors(fg, bg);
            GrText(w1, gc1, x * fonw, y * fonh, &cells[y][x], len, GR_TFTOP);
        }
        if (len < n) {
            set_colors(bg, bg);
            GrFillRect(w1, gc1, (x + len) * fonw, y * fonh, (n - len) * fonw, fonh);
        }
    }
    if (selected) {
        n = selstart < selend ? selstart : selend;
        if (from < n)
            from = n;
        n = selstart + selend - n;
        if (to > n)
            to = n;
        if (from < to)
            invert(from, to);
    }
}

/* make the window the same as the buffer */
static void
update(void)
{
    int     y, h = shiftbottom - shifttop;
    int     from = shifttop, to = shifttop;

    if (shift) {
        if (shift > 0) {
            from += shift;
            h -= shift;
        } else {
            to -= shift;
            h += shift;
        }
        /* what is covered by another window or outside the screen can't be copied */
        if (!havefocus || offbottom)
            for (y = shifttop; y < shiftbottom; y++)
                mark(y, 0, col);
        else if (h > 0)
            GrCopyArea(w1, gc1, 0, to * fonh, winw, h * fonh, w1, 0, from * fonh, MWROP_COPY);
        shift = 0;
    }
    for (y = 0; y < row; y++)
        if (changed[y][0] < changed[y][1]) {
            draw_row(y, changed[y][0], changed[y][1]);
            changed[y][0] = changed[y][1] = 0;
        }
}

/* move rows top to bottom up by n, or down if n is negative. The rest is left to fill */
static void
move_rows(int top, int bottom, int n)
{
    int     from, to, h;

    if (top < 0)
        top = 0;
    if (bottom > row)
        bottom = row;
    h = bottom - top - (n > 0 ? n : -n);
    if (h <= 0 || n == 0)
        return;
    if (shift && (top != shifttop || bottom != shiftbottom || (shift > 0) != (n > 0)))
        update();
    shifttop = top;
    shiftbottom = bottom;
    shift += n;
    from = to = top;
    if (n > 0)
        from += n;
    else
        to -= n;
    memmove(cells[to], cells[from], h * maxcol);
    memmove(attrs[to], attrs[from], h * maxcol);
    memmove(changed[to], changed[from], h * sizeof(changed[0]));
    memmove(&wrapped[to], &wrapped[from], h);
}

/* draw again what an exposure event asks for */
static void
expose(GR_EVENT_EXPOSURE *ev)
{
    int     y = ev->y / fonh, last = (ev->y + ev->height + fonh - 1) / fonh;

    if (y < 0)
        y = 0;
    for (; y < last && y < row; y++)
        draw_row(y, 0, col);
}

/* where the window is, and if it extends below the screen. Positions are relative to parents */
static void
check_offscreen(void)
{
    GR_WINDOW_INFO info;
    GR_WINDOW_ID wid = w1;

    left = top = 0;
    while (wid && wid != GR_ROOT_WINDOW_ID) {
        GrGetWindowInfo(wid, &info);
        left += info.x;
        top += info.y;
        wid = info.parent;
    }
    offbottom = top + winh > si.rows;
}

/* tell the programs, the shell and vi ask for it. ELKS sends SIGWINCH, too */
static void
send_size(void)
{
#ifdef TIOCSWINSZ
    struct winsize ws;

    ws.ws_col = col;
    ws.ws_row = row;
    ws.ws_xpixel = ws.ws_ypixel = 0;
    ioctl(termfd, TIOCSWINSZ, &ws);
#endif
}

/*
 * Change the size of the text. The left part stays, and the rows down to the cursor, if
 * there are too many. The window must be drawn again.
 */
static void
set_size(int c, int r)
{
    int     y, n = cury - (r - 1);

    if (n > 0) {
        memmove(cells[0], cells[n], r * maxcol);
        memmove(attrs[0], attrs[n], r * maxcol);
        cury -= n;
    }
    for (y = 0; y < maxrow; y++)
        blank(y, y >= r || y >= row ? 0 : c < col ? c : col);
    if (curx >= c)
        curx = c - 1;
    savx = savy = savex = savey = 0;
    wrapnext = 0;
    col = c;
    row = r;
    winw = c * fonw;
    winh = r * fonh;
    scrolltop = 0;
    scrollbottom = r;
    curvis = 0;
    selected = 0;
    if (selecting) {
        selecting = 0;
        GrSelectEvents(w1, EVENTS);
    }
    GrMoveWindow(grip, winw - GRIP, winh - GRIP);
    send_size();
}

static int
limit(int n, int min, int max)
{
    return n > max ? max : n < min ? min : n;
}

/* use the size that the window has now. Events may tell an older one */
static void
check_size(void)
{
    GR_WINDOW_INFO info;
    int     y, c, r;

    GrGetWindowInfo(w1, &info);
    if (info.width == winw && info.height == winh)
        return;
    c = limit(info.width / fonw, MINCOL, maxcol);
    r = limit(info.height / fonh, MINROW, maxrow);
    set_size(c, r);
    if (info.width != winw || info.height != winh)
        GrResizeWindow(w1, winw, winh);         /* is exposed again */
    else {
        for (y = 0; y < row; y++)
            mark(y, 0, col);
        update();
    }
}

/* draw or remove the outline */
static void
outline(void)
{
    GrSetGCMode(gc1, GR_MODE_XOR | GR_MODE_EXCLUDECHILDREN);
    GrSetGCForeground(gc1, WHITE);
    GrRect(GR_ROOT_WINDOW_ID, gc1, left - 1, top - 1, newcol * fonw + 2, newrow * fonh + 2);
    GrSetGCMode(gc1, GR_MODE_COPY);
    gcfg = -1;
}

static void
grip_move(int x, int y)
{
    int     c = limit((x + gripx - left + fonw / 2) / fonw, MINCOL, maxcol);
    int     r = limit((y + gripy - top + fonh / 2) / fonh, MINROW, maxrow);

    if (c == newcol && r == newrow)
        return;
    outline();
    newcol = c;
    newrow = r;
    outline();
}

static void
grip_button(GR_EVENT_BUTTON *ev, int down)
{
    if (!(ev->changebuttons & GR_BUTTON_L) || down == sizing)
        return;
    if (down) {
        check_offscreen();
        gripx = left + winw - ev->rootx;
        gripy = top + winh - ev->rooty;
        newcol = col;
        newrow = row;
    } else
        grip_move(ev->rootx, ev->rooty);        /* movement may not have been sent yet */
    outline();
    sizing = down;
    GrSelectEvents(grip, down ? GRIP_EVENTS | GR_EVENT_MASK_MOUSE_POSITION : GRIP_EVENTS);
    if (!down && (newcol != col || newrow != row)) {
        set_size(newcol, newrow);
        GrResizeWindow(w1, winw, winh);
    }
}

void
sflush(void)
{
    if (sbufcnt) {
        draw_text(sbufx * fonw, sbufy * fonh, sbuf, sbufcnt);
        sbufcnt = 0;
    }
}

void
sadd(char c)
{
    if (sbufcnt == LINEBUF)
        sflush();

    if (!sbufcnt) {
        sbufx = curx;
        sbufy = cury;
    }
    sbuf[sbufcnt++] = c;
}

void
show_cursor(void)
{
    invert_rect(curx * fonw, cury * fonh + 1, fonw, fonh - 1);
}

void
draw_cursor(void)
{
    if (curon)
        if (!curvis) {
            curvis = 1;
            show_cursor();
        }
}
void
hide_cursor(void)
{
    if (curvis) {
        curvis = 0;
        show_cursor();
    }
}

void
vscrollup(int lines)
{
    hide_cursor();
    move_rows(scrolltop, scrollbottom, lines);
    set_foreground(gi.background);
    fill_cells(0, (scrollbottom - lines) * fonh, winw, lines * fonh);
    set_foreground(gi.foreground);
}

void
vscrolldown(int lines)
{
    hide_cursor();
    move_rows(scrolltop, scrollbottom, -lines);
    set_foreground(gi.background);
    fill_cells(0, scrolltop * fonh, winw, lines * fonh);
    set_foreground(gi.foreground);
}

void
esc5(unsigned char c)
{                               /* setting background color */
    set_background(c);
    save_colors();
    escstate = 0;
}

void
esc4(unsigned char c)
{                               /* setting foreground color */
    set_foreground(c);
    save_colors();
    escstate = 0;
}

void
esc3(unsigned char c)
{                               /* cursor position x axis */
    curx = (c - 32) & colmask;
    if (curx >= col)
        curx = col - 1;
    else if (curx < 0)
        curx = 0;
    escstate = 0;
}

void
esc2(unsigned char c)
{                               /* cursor position y axis */
    cury = (c - 32) & rowmask;
    if (cury >= row)
        cury = row - 1;
    else if (cury < 0)
        cury = 0;
    escstate = 3;
}

/* various control codes */
void
esc1(unsigned char c)
{
    escstate = 0;

    /* detect ANSI / VT100 codes */
    if (c == '[') {
        escstate = 10;
        return;
    }
    if (c == '(') {
        escstate = 10;
        roundbracket = 1;
        return;
    }
    if (termtype == ANSI) {
        /*
         * no bracket code - just ESC+letter so read no further char just do
         * esc100 and terminate ESC state to read new sequence or unescaped
         * chars.
         */
        nobracket = 1;
        esc100(c);
        escstate = 0;
        return;
    }
    //now vt52 codes
    if (c < 'b' || c > 'f')
        wrapnext = 0;
    switch (c) {
    case 'A':                  /* cursor up */
        hide_cursor();
        if ((cury -= 1) < 0)
            cury = 0;
        break;

    case 'B':                  /* cursor down */
        hide_cursor();
        if ((cury += 1) >= row)
            cury = row - 1;
        break;

    case 'C':                  /* cursor right */
        hide_cursor();
        if ((curx += 1) >= col)
            curx = col - 1;
        break;

    case 'D':                  /* cursor left */
        hide_cursor();
        if ((curx -= 1) < 0)
            curx = 0;
        break;

    case 'E':                  /* clear screen & home */
        clear_cells();
        curx = 0;
        cury = 0;
        break;

    case 'H':                  /* cursor home */
        curx = 0;
        cury = 0;
        break;

    case 'I':                  /* reverse index */
        scrolledFlag = 1;
        if ((cury -= 1) < 0) {
            cury = 0;
            vscrollup(1);
        }
        break;

    case 'J':                  /* erase to end of page */
        if (cury < row - 1) {
            set_foreground(gi.background);
            fill_cells(0, (cury + 1) * fonh, winw, (row - 1 - cury) * fonh);
            set_foreground(gi.foreground);
        }
        set_foreground(gi.background);
        fill_cells(curx * fonw, cury * fonh, (col - curx) * fonw, fonh);
        set_foreground(gi.foreground);
        break;

    case 'K':                  /* erase to end of line */
        set_foreground(gi.background);
        fill_cells(curx * fonw, cury * fonh, (col - curx) * fonw, fonh);
        set_foreground(gi.foreground);
        break;

    case 'L':                  /* insert line */
        if (cury < row - 1)
            vscrollup(1);
        curx = 0;
        break;

    case 'M':                  /* delete line */
        if (cury < row - 1)
            vscrollup(1);
        curx = 0;
        break;

    case 'Y':                  /* position cursor */
        escstate = 2;
        break;

    case 'b':                  /* set foreground color */
        escstate = 4;
        break;

    case 'c':                  /* set background color */
        escstate = 5;
        break;

    case 'd':                  /* erase beginning of display */
        /* w_setmode(win, bgmode); */
        if (cury > 0) {
            set_foreground(gi.background);
            fill_cells(0, 0, winw, cury * fonh);
            set_foreground(gi.foreground);
        }
        if (curx > 0) {
            set_foreground(gi.background);
            fill_cells(0, cury * fonh, curx * fonw, fonh);
            set_foreground(gi.foreground);
        }
        break;

    case 'e':                  /* enable cursor */
        curon = 1;
        break;

    case 'f':                  /* disable cursor */
        curon = 0;
        break;

    case 'j':                  /* save cursor position */
        savx = curx;
        savy = cury;
        break;

    case 'k':                  /* restore cursor position */
        curx = savx;
        cury = savy;
        break;

    case 'l':                  /* erase entire line */
        set_foreground(gi.background);
        fill_cells(0, cury * fonh, winw, fonh);
        set_foreground(gi.foreground);
        curx = 0;
        break;

    case 'o':                  /* erase beginning of line */
        if (curx > 0) {
            set_foreground(gi.background);
            fill_cells(0, cury * fonh, curx * fonw, fonh);
            set_foreground(gi.foreground);
        }
        break;

    case 'p':                  /* enter reverse video mode */
        if (!ReverseMode) {
            set_foreground(gi.background);
            set_background(gi.foreground);
            ReverseMode = 1;
        }
        break;

    case 'q':                  /* exit reverse video mode */
        if (ReverseMode) {
            set_foreground(gi.foreground);
            set_background(gi.background);
            ReverseMode = 0;
        }
        break;

    case 'v':                  /* enable wrap at end of line */
        wrap = 1;
        break;

    case 'w':                  /* disable wrap at end of line */
        wrap = 0;
        break;

#if UNUSED
        /* and these are the extentions not in VT52 */
    case 'G':                  /* clear all attributes */
        break;

    case 'g':                  /* enter bold mode */
        /* GrSetGCFont(gc1, boldFont); */
        break;

    case 'h':                  /* exit bold mode */
        /* GrSetGCFont(gc1, regFont); */
        break;

    case 'i':                  /* enter underline mode */
        break;

    case 'm':                  /* exit underline mode */
        break;

    case 'n':                  /* enter italic mode */
        break;

    case 'r':                  /* exit italic mode */
        break;

    case 's':                  /* enter light mode */
        break;

    case 't':                  /* exit ligth mode */
        break;
#endif

    default:                   /* unknown escape sequence */
        break;
    }
}

void
pos_xaxis(int c)
{
    curx = c;
    if (curx >= col)
        curx = col - 1;
    else if (curx < 0)
        curx = 0;
}

void
pos_yaxis(int c)
{
    cury = c;
    if (cury >= scrollbottom)
        cury = scrollbottom - 1;
    else if (cury < scrolltop)
        cury = scrolltop - 1;
}

void
rendition(int escvalue)
{
    if (escvalue == 0) {                //reset to default
        set_foreground(stdforeground);
        set_background(stdbackground);
        ReverseMode = 0;
    } else if (escvalue == 7) {         //inverse
        if (!ReverseMode) {
            set_foreground(gi.background);
            set_background(gi.foreground);
            ReverseMode = 1;
        }
    } else if (escvalue == 27) {        //inverse off
        if (ReverseMode) {
            set_foreground(gi.foreground);
            set_background(gi.background);
            ReverseMode = 0;
        }
    } else if ((escvalue > 29) && (escvalue < 38)) {
        switch (escvalue) {
        case 30:
            set_foreground(BLACK);
            break;
        case 31:
            set_foreground(RED);
            break;
        case 32:
            set_foreground(GREEN);
            break;
        case 33:
            set_foreground(BROWN);
            break;
        case 34:
            set_foreground(BLUE);
            break;
        case 35:
            set_foreground(MAGENTA);
            break;
        case 36:
            set_foreground(CYAN);
            break;
        case 37:
            set_foreground(WHITE);
            break;
        case 39:
            set_foreground(stdforeground);
            break;
        }
    } else if ((escvalue > 39) && (escvalue < 49)) {
        switch (escvalue) {
        case 40:
            set_background(BLACK);
            break;
        case 41:
            set_background(RED);
            break;
        case 42:
            set_background(GREEN);
            break;
        case 43:
            set_background(BROWN);
            break;
        case 44:
            set_background(BLUE);
            break;
        case 45:
            set_background(MAGENTA);
            break;
        case 46:
            set_background(CYAN);
            break;
        case 47:
            set_background(WHITE);
            break;
        case 49:
            set_background(stdbackground);
            break;
        }
    }
}

/* various ANSI control codes */
void
esc100(unsigned char c)
{
    int     y;
    char    buf[32];
    //leave escstate = 10 till done.This states gets this function called.
    static int escvalue1, escvalue2, escvalue3;
    static char valuebuffer[4];         /* up to 3 digits */

    if (c == '?')
        return;

    if (nobracket == 1) {
    } else if (roundbracket == 1) {         // just remove ESC(B for set US ASCII
    } else if ((c > 0x2F) && (c < ':')) {   //is it a number ?
        y = strlen(valuebuffer);
        if (y < 3) {
            valuebuffer[y] = c;
            valuebuffer[y + 1] = '\0';
        }
        return;
    } else if (c == ';') {
        if (semicolonflag == 0) {
            escvalue1 = atoi(valuebuffer);
            semicolonflag++;
            valuebuffer[0] = '\0';
            return;
        } else if (semicolonflag == 1) {
            escvalue2 = atoi(valuebuffer);
            semicolonflag++;
            valuebuffer[0] = '\0';
            return;
        }
    } else if (((c > '@') && (c < '[')) ||
               ((c > 0x60) && (c < '{'))) { //is it a letter ?
        if (semicolonflag == 0) {
            escvalue1 = atoi(valuebuffer);
            escvalue2 = 0;
            escvalue3 = 0;
        } else if (semicolonflag == 1) {
            escvalue2 = atoi(valuebuffer);
            escvalue3 = 0;
        } else if (semicolonflag == 2) {
            escvalue3 = atoi(valuebuffer);
        }
        escstate = 0;
        valuebuffer[0] = '\0';
    } else
        return;
    // letter received, now interpret the ESC sequence
    /*
     * the cursor positions: cury,curx are zero based, so 0,0 is home
     * position also if command asks to position to 5 this has to be 4 y
     * is the row/line position, x is the column position fonh =
     * fi.height = height of character or line in pixel fonw =
     * fi.maxwidth = width of character in pixel winw = width of line in
     * pixel winh = height of screen in pixel col = number of columns for
     * current screen width row = number of lines for current screen
     * height scrolltop, scrollbottom = upper and lower scroll region
     * limit in lines/rows
     */
    // GrError("\n\nC:%c,val1:%d,val2:%d,val3:%d,scflag:%d,curx:%d,cury:%d,nobracket:%d\n", c, escvalue1, escvalue2, escvalue3, semicolonflag, curx, cury, nobracket);

    if (nobracket == 1) {
        if (c == '8') {
            //Restore cursor
            // HOME will reduce by one below, so add here !
            escvalue1 = savey + 1;
            escvalue2 = savex + 1;
            c = 'H';                    //position cursor
        } else if (c == '7') {          //save cursor
            savex = curx;
            savey = cury;
            c = '!';                    //done, so invalid code
        } else if (c == 'M') {
            // reverse index, same as cursor up but scroll display at top
            if (cury <= scrolltop) {
                escvalue1 = 1;
                c = 'L';
                //insert line
                //cury--;
                //vscrolldown(1);
                //c = '!';
            } else {
                cury--;
                pos_yaxis(cury);
                c = '!';                //invalid code
            }

        } else if (c == 'D') {
            //index, same as cursor down but scroll display at bottom
            if ((cury + 1) > scrollbottom) {
                escvalue1 = 1;
                c = 'M';
                //delete line
                //vscrollup(1);
                //c = '!';
            } else {
                cury++;
                pos_yaxis(cury);
                c = '!';                //invalid code
            }
        }
    }
    nobracket = 0;
    if (roundbracket == 1) {    /* remove ESC(B for set to US ASCII */
        c = 0;
        roundbracket = 0;
    }
    if (c && c != 'K' && c != 'm' && c != 'n' && c != 'h' && c != 'l')
        wrapnext = 0;
    switch (c) {
    case 'A':                  /* cursor up */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((cury -= escvalue1) < 0)
            cury = scrolltop - 1;
        break;

    case 'B':                  /* cursor down */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((cury += escvalue1) >= row)
            cury = scrollbottom - 1;
        break;

    case 'C':                  /* cursor right */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((curx += escvalue1) >= col)
            curx = col - 1;
        break;

    case 'D':                  /* cursor left */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((curx -= escvalue1) < 0)
            curx = 0;
        break;

    case 'J':
        if (escvalue1 == 0) {
            //erase from current cursor to end of page / scrollbottom
            if (cury < scrollbottom - 1) {
                //erase area below current line
                set_foreground(gi.background);
                fill_cells(0, (cury + 1) * fonh, winw,
                           (scrollbottom - 1 - cury) * fonh);
                set_foreground(gi.foreground);
            }
            //erase from cursor to end of line
            set_foreground(gi.background);
            fill_cells(curx * fonw, cury * fonh, (col - curx) * fonw, fonh);
            set_foreground(gi.foreground);
            break;
        } else if (escvalue1 == 1) {
            //erase from home / scrolltop to cursor
            if (cury < scrollbottom - 1) {
                //erase area from top to line above current line
                set_foreground(gi.background);
                fill_cells(0, scrolltop, winw, (cury + 1) * fonh);
                set_foreground(gi.foreground);
            }
            //erase from beginning of line to cursor position
            set_foreground(gi.background);
            fill_cells(0, cury * fonh, curx * fonw, fonh);
            set_foreground(gi.foreground);
            break;
        } else if (escvalue1 == 2) {
            //erase entire page - leave cursor untouched
            //GrClearWindow(w1, 0);
            //erase just the scrolling area
            set_foreground(gi.background);
            fill_cells(0, scrolltop, winw, (scrollbottom) * fonh);
            set_foreground(gi.foreground);
            break;
        }
        break;

    case 'K':                  /* erase to end of line */
        if (escvalue1 == 0) {
            //erase from current cursor to end of line
            set_foreground(gi.background);
            fill_cells(curx * fonw, cury * fonh, (col - curx) * fonw, fonh);
            set_foreground(gi.foreground);
            break;
        } else if (escvalue1 == 1) {
            //erase from beginning of line to cursor
            set_foreground(gi.background);
            fill_cells(0, cury * fonh, curx * fonw, fonh);
            set_foreground(gi.foreground);
            break;
        } else if (escvalue1 == 2) {
            //erase entire line - leave cursor untouched
            set_foreground(gi.background);
            fill_cells(0, cury * fonh, winw, fonh);
            set_foreground(gi.foreground);
            break;
        }
        break;

    case 'P':                  /* erase after and including the cursor */
        if (escvalue1 == 0)
            escvalue1 = 1;
        set_foreground(gi.background);
        //copy remaining chars on line to cursor position
        if (escvalue1 > col - curx)
            escvalue1 = col - curx;
        y = col - curx - escvalue1;
        memmove(&cells[cury][curx], &cells[cury][curx + escvalue1], y);
        memmove(&attrs[cury][curx], &attrs[cury][curx + escvalue1], y);
        mark(cury, curx, col);
        //clear space at end of line
        fill_cells((col - escvalue1) * fonw, cury * fonh, (escvalue1) * fonw,
                    fonh);
        set_foreground(gi.foreground);
        break;

    case 'L':                  /* insert lines */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        //copy from cursor the number of lines down
        move_rows(cury, row, -escvalue1);
        //clear number of lines starting at cursor position
        set_foreground(gi.background);
        fill_cells(0, cury*fonh, winw, escvalue1*fonh);
        set_foreground(gi.foreground);
        break;

    case 'M':                   /* delete lines */
        if (escvalue1 == 0)
            escvalue1 = 1;
        move_rows(cury, scrollbottom, escvalue1);

        //clear number of lines starting from scrollbottom up
        set_foreground(gi.background);
        fill_cells(0, (scrollbottom - escvalue1) * fonh, winw, escvalue1 * fonh);
        set_foreground(gi.foreground);
        break;

    case 'S':                  /* scroll page up number of lines */
        if (escvalue1 == 0)
            escvalue1 = 1;
        vscrollup(escvalue1);
        break;

    case 'T':                  /* scroll page down number of lines */
        if (escvalue1 == 0)
            escvalue1 = 1;
        vscrolldown(escvalue1);
        break;

    case 'H':                  /* position cursor */
    case 'f':                  /* position cursor */
        if (escvalue1 > 0)
            escvalue1--;
        if (escvalue2 > 0)
            escvalue2--;
        pos_yaxis(escvalue1);
        pos_xaxis(escvalue2);
        break;

    case 'E':                  /* lines down, col=1 */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((cury += escvalue1) >= scrollbottom)
            cury = scrollbottom - 1;
        curx = 0;
        break;

    case 'F':                  /* lines up, col=1 */
        if (escvalue1 == 0)
            escvalue1 = 1;
        hide_cursor();
        if ((cury -= escvalue1) < 0)
            cury = 0;
        curx = 0;
        break;

    case 'd':                  /* position cursor to row */
        if (escvalue1 > 0)
            escvalue1--;
        pos_yaxis(escvalue1);
        break;

    case '`':                  /* position cursor to col */
    case 'G':                  /* position cursor to col */
        if (escvalue1 > 0)
            escvalue1--;
        pos_xaxis(escvalue1);
        break;

    case 'e':                  /* move cursor down rows */
        if (escvalue1 > 0)
            escvalue1--;
        pos_yaxis(escvalue1 + cury);
        break;

    case 'a':                  /* move cursor right columns */
        if (escvalue1 > 0)
            escvalue1--;
        pos_xaxis(escvalue1 + curx);
        break;

    case 'm':                  /* Set graphics rendition */
        /*
         * may be more values, do just up to three here foreground colors run
         * from 30 to 37, background from 40 to 47
         */
        rendition(escvalue1);
        if (escvalue2 != 0)
            rendition(escvalue2);
        if (escvalue3 != 0)
            rendition(escvalue3);
        escvalue1 = 0;
        escvalue2 = 0;
        escvalue3 = 0;
        save_colors();
        break;

    case 's':                  /* save cursor position */
        savx = curx;
        savy = cury;
        break;

    case 'u':                  /* restore cursor position */
        curx = savx;
        cury = savy;
        break;

    case 'r':                  /* set scrolling region */
        if (escvalue2 > row)            /* program doesn't know a new size yet */
            escvalue2 = row;
        if ((escvalue1 > -1) && (escvalue2 <= (winh - 1))) {
            scrolltop = escvalue1;
            scrollbottom = escvalue2;
        }
        break;

    case 'h':                  /* enable private modes - e.g. wrap at end of line */
        if (escvalue1 == 7)
            wrap = 1;
        if (escvalue1 == 25)
            curon = 1;
        break;

    case 'l':                  /* disable private modes - e.g. wrap at end of line */
        if (escvalue1 == 7)
            wrap = 0;
        if (escvalue1 == 25)
            curon = 0;
        break;

    case 'n':                  /* DSR device status report */
#if ELKS
        strcpy(buf, "\033[");
        strcat(buf, itoa(cury + 1));
        strcat(buf, ";");
        strcat(buf, itoa(curx + 1));
        strcat(buf, "R");
#else
        sprintf(buf, "\033[%d;%dR", cury + 1, curx + 1);
#endif
        write(termfd, buf, strlen(buf));
        break;
    default:                   /* unknown escape sequence */
        break;
    }
    //GrError("end-C:%c,val1:%d,val2:%d,val3:%d,scflag:%d,curx:%d,cury:%d\n", c,escvalue1,escvalue2,escvalue3,semicolonflag,curx,cury);
}

/*
 * un-escaped character print routine
 */

void
esc0(unsigned char c)
{
    switch (c) {
    case 0:
        /*
         * printing \000 on a terminal means "do nothing". But since we use
         * \000 as string terminator none of the characters that follow were
         * printed.
         * 
         * perl -e 'printf("a%ca", 0);'
         * 
         * said 'a' in a wterm, but should say 'aa'. This bug screwed up most
         * ncurses programs.
         */
        break;

    case 7:                    /* bell */
        if (visualbell) {
            /* w_setmode(win, M_INVERS); */
            /* w_pbox(win, 0, 0, winw, winh); */
            /* w_test(win, 0, 0); */
            /* w_pbox(win, 0, 0, winw, winh); */
        } else
            GrBell();
        break;

    case 8:                    /* backspace */
        sflush();
        hide_cursor();
        wrapnext = 0;
        if (--curx < 0)
            curx = 0;
        pos_xaxis(curx);
        break;

    case 9:                    /* tab */
        {
            int     borg, i;

            borg = (((curx >> 3) + 1) << 3);
            if (borg >= col)
                borg = col - 1;
            borg = borg - curx;
            for (i = 0; i < borg; ++i)
                sadd(' ');
            if ((curx = ((curx >> 3) + 1) << 3) >= col)
                curx = col - 1;
            pos_xaxis(curx);
        }
        break;

    case 10:                   /* line feed */
        sflush();
        wrapnext = 0;
        //have to scroll before moving cursor, so reduce and add again
        if (++cury >= scrollbottom) {
            cury--;
            vscrollup(1);
            cury++;
            cury = scrollbottom - 1;
        }
        pos_yaxis(cury);
        break;

    case 13:                   /* carriage return */
        sflush();
        wrapnext = 0;
        curx = 0;
        pos_xaxis(curx);
        break;

    case 27:                   /* escape */
        sflush();
        semicolonflag = 0;
        escstate = 1;
        break;

    case 127:                  /* delete */
        break;

    default:                   /* any printable char */
        /* wrap only now, as the console does, a full line may be followed by CR LF */
        if (wrapnext) {
            wrapnext = 0;
            wrapped[cury] = 1;
            curx = 0;
            if (++cury >= scrollbottom) {
                vscrollup(1);
                cury = scrollbottom - 1;
            }
        }
        sadd(c);
        if (++curx >= col) {
            sflush();
            curx = col - 1;
            wrapnext = wrap;
        }
        break;
    }
}

void
printc(unsigned char c)
{
    switch (escstate) {
    case 0:
        esc0(c);
        break;

    case 1:
        sflush();
        esc1(c);
        break;

    case 2:
        sflush();
        esc2(c);
        break;

    case 3:
        sflush();
        esc3(c);
        break;

    case 4:
        sflush();
        esc4(c);
        break;

    case 5:
        sflush();
        esc5(c);
        break;

    case 10:
        sflush();
        esc100(c);
        break;

    default:
        escstate = 0;
        break;
    }
}

void
init(void)
{
    curx = savx = 0;
    cury = savy = 0;
    wrap = 1;
    wrapnext = 0;
    curon = 1;
    curvis = 0;
    escstate = 0;
}

/* position in the text next to a point, which may be outside the window */
static int
position(int x, int y)
{
    if (y < 0)
        return 0;
    if (y >= winh)
        return row * col;
    x = x < 0 ? 0 : (x + fonw / 2) / fonw;
    return y / fonh * col + (x > col ? col : x);
}

/* move the end of the selection */
static void
select_to(int x, int y)
{
    int     end = position(x, y);

    invert(selend, end);
    selend = end;
}

/* copy the selected text */
static void
copy(void)
{
    int     from = selstart, to = selend;
    int     y, x, end, last, fd, n;

    if (from > to) {
        from = selend;
        to = selstart;
    }
    n = 0;
    while (from < to) {
        y = from / col;
        x = from % col;
        end = to - y * col;
        if (end > col)
            end = col;
        from = y * col + end;
        if (!wrapped[y]) {                      /* without the empty end of the row */
            for (last = col; last > x && cells[y][last - 1] == ' '; last--)
                continue;
            if (end > last)
                end = last;
        }
        for (; x < end; x++)
            clip[n++] = (unsigned char)cells[y][x] < ' ' ? ' ' : cells[y][x];
        if (from < to && !wrapped[y])
            clip[n++] = '\n';
    }
    cliplen = pastepos = n;

    /* no file is better than an old one or a part, if it can't be written */
    unlink(CLIPFILE);
    fd = open(CLIPFILE, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        n = write(fd, clip, cliplen);
        if (close(fd) < 0 || n != cliplen)
            unlink(CLIPFILE);
    }
}

/* start to paste, without control characters except for Return and Tab */
static void
paste(void)
{
    int     fd, i, n;

    fd = open(CLIPFILE, O_RDONLY);
    if (fd >= 0) {
        cliplen = read(fd, clip, clipsize);
        if (cliplen < 0)
            cliplen = 0;
        close(fd);
    }
    for (i = n = 0; i < cliplen; i++) {
        if (clip[i] == '\n')
            clip[i] = '\r';
        if ((unsigned char)clip[i] >= ' ' || clip[i] == '\r' || clip[i] == '\t')
            clip[n++] = clip[i];
    }
    cliplen = n;
    pastepos = 0;
}

/* as much as the program takes for now, it may wait for its output to be read first */
static void
send_paste(void)
{
    int     n = write(termfd, clip + pastepos, cliplen - pastepos);

    if (n > 0)
        pastepos += n;
}

static void
button(GR_EVENT_BUTTON *ev, int down)
{
    if (ev->changebuttons & GR_BUTTON_L) {
        if (down) {
            hide_selection();
            selstart = selend = position(ev->x, ev->y);
            selecting = selected = 1;
        } else if (selecting) {
            select_to(ev->x, ev->y);            /* movement may not have been sent yet */
            selecting = 0;
            if (selstart != selend)
                copy();
        }
        /* movement is only sent while it is needed */
        GrSelectEvents(w1, down ? EVENTS | GR_EVENT_MASK_MOUSE_POSITION : EVENTS);
    }
    if (down && (ev->changebuttons & GR_BUTTON_R) && !selecting)
        paste();
}

/*
 * general code...
 */
void
term(void)
{
    long    in, l;
    GR_EVENT_KEYSTROKE *kp;
    int     bufflen;
    int     gotexpose = 0;
    GR_EVENT wevent;
    unsigned char buf[KBDBUF];

    if (startprogram) {
        usleep(1000);
        write(termfd, startprogram, strlen(startprogram));
        write(termfd, "\r", 1);
    }
    while (42) {
        if (havefocus)
            draw_cursor();

        if (pastepos < cliplen)
            send_paste();
        if (pastepos < cliplen)
            GrGetNextEventTimeout(&wevent, 50L);
        else
            GrGetNextEvent(&wevent);

        switch (wevent.type) {
        case GR_EVENT_TYPE_CLOSE_REQ:
            GrClose();
            exit(0);
            break;

        case GR_EVENT_TYPE_KEY_DOWN:
            /* deal with special keys */
            kp = (GR_EVENT_KEYSTROKE *) & wevent;
            if (kp->ch & MWKEY_NONASCII_MASK)
                if (termtype == ANSI) {
                    bufflen = do_special_key_ansi(buf, kp->ch, kp->modifiers);
                } else {
                    bufflen = do_special_key(buf, kp->ch, kp->modifiers);
                }
            else {
                *buf = kp->ch & 0xff;
                bufflen = 1;
            }
            pastepos = cliplen;     /* a key stops pasting */
            if (bufflen > 0)
                write(termfd, buf, bufflen);
            break;

        case GR_EVENT_TYPE_BUTTON_DOWN:
        case GR_EVENT_TYPE_BUTTON_UP:
            if (wevent.button.wid == grip)
                grip_button(&wevent.button, wevent.type == GR_EVENT_TYPE_BUTTON_DOWN);
            else
                button(&wevent.button, wevent.type == GR_EVENT_TYPE_BUTTON_DOWN);
            break;

        case GR_EVENT_TYPE_MOUSE_POSITION:
            if (wevent.mouse.wid == grip) {
                if (sizing)
                    grip_move(wevent.mouse.rootx, wevent.mouse.rooty);
            } else if (selecting)
                select_to(wevent.mouse.x, wevent.mouse.y);
            break;

        case GR_EVENT_TYPE_FOCUS_IN:
            havefocus = GR_TRUE;
            break;

        case GR_EVENT_TYPE_FOCUS_OUT:
            havefocus = GR_FALSE;
            hide_cursor();
            break;

        case GR_EVENT_TYPE_UPDATE:
            /*
             * if we get temporarily unmapped (moved), set cursor state off.
             */
            if (wevent.update.utype == GR_UPDATE_UNMAPTEMP)
                hide_cursor();
            else if (wevent.update.utype == GR_UPDATE_MAP ||
                     wevent.update.utype == GR_UPDATE_MOVE ||
                     wevent.update.utype == GR_UPDATE_SIZE) {
                check_size();
                check_offscreen();
            }
            break;

        case GR_EVENT_TYPE_EXPOSURE:
            if (!gotexpose) {
                GrRegisterInput(termfd);
                gotexpose = GR_TRUE;
            } else
                expose(&wevent.exposure);
            break;

        case GR_EVENT_TYPE_FDINPUT:
            if (!gotexpose)
                break;          /* wait until mapped before reading */
            if (sizing)
                outline();      /* may be on the text */
            hide_cursor();
            hide_selection();
            if ((in = read(termfd, buf, sizeof(buf))) > 0) {
                for (l = 0; l < in; l++) {
                    printc(buf[l]);
                }
                sflush();
                update();
            }
            if (selecting) {
                selected = 1;
                invert(selstart, selend);
            }
            if (sizing)
                outline();
            break;
        case GR_EVENT_TYPE_NONE:
        case GR_EVENT_TYPE_TIMEOUT:
            break;
        default:
            hide_cursor();
            break;
        }
    }
}

//handle vt52 keys here
int 
do_special_key(unsigned char *buffer, int key, int modifier)
{
    int     len;
    char   *str, locbuff[32];

    switch (key) {
    case MWKEY_LEFT:
        str = "\033D";
        len = 2;
        break;
    case MWKEY_RIGHT:
        str = "\033C";
        len = 2;
        break;
    case MWKEY_UP:
        if (scrolledFlag) {
            str = "";
            len = 0;
            scrolledFlag = 0;
        } else {
            str = "\033A";
            len = 2;
        }
        break;
    case MWKEY_DOWN:
        str = "\033B";
        len = 2;
        break;
    case MWKEY_KP0:
        str = "\033\077\160";
        len = 3;
        break;
    case MWKEY_KP1:
        str = "\033\077\161";
        len = 3;
        break;
    case MWKEY_KP2:
        str = "\033\077\162";
        len = 3;
        break;
    case MWKEY_KP3:
        str = "\033\077\163";
        len = 3;
        break;
    case MWKEY_KP4:
        str = "\033\077\164";
        len = 3;
        break;
    case MWKEY_KP5:
        str = "\033\077\165";
        len = 3;
        break;
    case MWKEY_KP6:
        str = "\033\077\166";
        len = 3;
        break;
    case MWKEY_KP7:
        str = "\033\077\167";
        len = 3;
        break;
    case MWKEY_KP8:
        str = "\033\077\170";
        len = 3;
        break;
    case MWKEY_KP9:
        str = "\033\077\161";
        len = 3;
        break;
    case MWKEY_KP_PERIOD:
        str = "\033\077\156";
        len = 3;
        break;
    case MWKEY_KP_ENTER:
        str = "\033\077\115";
        len = 3;
        break;
    case MWKEY_DELETE:
        str = "\033C\177";
        len = 3;
        break;
    case MWKEY_F1...MWKEY_F12:
        if (modifier & MWKMOD_LMETA) {
            /* we set background color */
            locbuff[0] = 033;
            locbuff[1] = 'c';
            locbuff[2] = (char)bgcolor[key - MWKEY_F1];
            locbuff[3] = '\0';
            str = locbuff;
            len = 3;
        } else if (modifier & MWKMOD_RMETA) {
            /* we set foreground color */
            locbuff[0] = 033;
            locbuff[1] = 'b';
            locbuff[2] = (char)fgcolor[key - MWKEY_F1];
            locbuff[3] = '\0';
            str = locbuff;
            len = 3;
        } else {
            switch (key) {
            case MWKEY_F1:
                str = "\033Y";
                len = 2;
                break;
            case MWKEY_F2:
                str = "\033P";
                len = 2;
                break;
            case MWKEY_F3:
                str = "\033Q";
                len = 2;
                break;
            case MWKEY_F4:
                str = "\033R";
                len = 2;
                break;
            case MWKEY_F5:
                str = "\033S";
                len = 2;
                break;
            case MWKEY_F6:
                str = "\033T";
                len = 2;
                break;
            case MWKEY_F7:
                str = "\033U";
                len = 2;
                break;
            case MWKEY_F8:
                str = "\033V";
                len = 2;
                break;
            case MWKEY_F9:
                str = "\033W";
                len = 2;
                break;
            case MWKEY_F10:
                str = "\033X";
                len = 2;
                break;
            }
        }
        /* fall thru */
    default:
        len = 0;
    }
    buffer[0] = '\0';
    if (len > 0)
        strcpy((char *)buffer, str);
    return len;
}

int 
do_special_key_ansi(unsigned char *buffer, int key, int modifier)
{
    int     len;
    char   *str, locbuff[32];

    switch (key) {
    case MWKEY_LEFT:
        str = "\033[D";
        len = 3;
        break;
    case MWKEY_RIGHT:
        str = "\033[C";
        len = 3;
        break;
    case MWKEY_UP:
        if (scrolledFlag) {
            str = "";
            len = 0;
            scrolledFlag = 0;
        } else {
            str = "\033[A";
            len = 3;
        }
        break;
    case MWKEY_DOWN:
        str = "\033[B";
        len = 3;
        break;
    case MWKEY_HOME:
        str = "\033[H";
        len = 3;
        break;
    case MWKEY_INSERT:
        str = "\033[2~";
        len = 4;
        break;
    case MWKEY_KP0:
        str = "\033Op";
        len = 3;
        break;
    case MWKEY_END:
        str = "\033[F";
        len = 3;
        break;
    case MWKEY_KP1:
        str = "\033Oq";
        len = 3;
        break;
    case MWKEY_KP2:
        str = "\033Or";
        len = 3;
        break;
    case MWKEY_PAGEDOWN:
        str = "\033[6~";
        len = 4;
        break;
    case MWKEY_KP3:
        str = "\033Os";
        len = 3;
        break;
    case MWKEY_KP4:
        str = "\033Ot";
        len = 3;
        break;
    case MWKEY_KP5:
        str = "\033Ou";
        len = 3;
        break;
    case MWKEY_KP6:
        str = "\033Ov";
        len = 3;
        break;
    case MWKEY_KP7:
        str = "\033Ow";
        len = 3;
        break;
    case MWKEY_KP8:
        str = "\033Ox";
        len = 3;
        break;
    case MWKEY_PAGEUP:
        str = "\033[5~";
        len = 4;
        break;
    case MWKEY_KP9:
        str = "\033Oy";
        len = 3;
        break;
        /*
         * case MWKEY_KP_PERIOD: str="\033On"; len=3; break;
         */
    case MWKEY_KP_ENTER:
        str = "\033OM";
        len = 3;
        break;
    case MWKEY_KP_PERIOD:
    case MWKEY_DELETE:
        str = "\033[3~";
        len = 4;
        break;
    case MWKEY_F1...MWKEY_F12:
        if (modifier & MWKMOD_LMETA) {
            /* we set background color */
            locbuff[0] = 033;
            locbuff[1] = 'c';
            locbuff[2] = (char)bgcolor[key - MWKEY_F1];
            locbuff[3] = '\0';
            str = locbuff;
            len = 3;
        } else if (modifier & MWKMOD_RMETA) {
            /* we set foreground color */
            locbuff[0] = 033;
            locbuff[1] = 'b';
            locbuff[2] = (char)fgcolor[key - MWKEY_F1];
            locbuff[3] = '\0';
            str = locbuff;
            len = 3;
        } else {
            switch (key) {
            case MWKEY_F1:
                str = "\033OP";
                len = 3;
                break;
            case MWKEY_F2:
                str = "\033OQ";
                len = 3;
                break;
            case MWKEY_F3:
                str = "\033OR";
                len = 3;
                break;
            case MWKEY_F4:
                str = "\033OS";
                len = 3;
                break;
            case MWKEY_F5:
                str = "\033[15~";
                len = 5;
                break;
            case MWKEY_F6:
                str = "\033[17~";
                //this is correct
                    len = 5;
                break;
            case MWKEY_F7:
                str = "\033[18~";
                len = 5;
                break;
            case MWKEY_F8:
                str = "\033[19~";
                len = 5;
                break;
            case MWKEY_F9:
                str = "\033[20~";
                len = 5;
                break;
            case MWKEY_F10:
                str = "\033[21~";
                len = 5;
                break;
            case MWKEY_F11:
                str = "\033[22~";
                len = 5;
                break;
            case MWKEY_F12:
                str = "\033[23~";
                len = 5;
                break;
            }
        }
        /* fall thru */
    default:
        len = 0;
    }
    buffer[0] = '\0';
    if (len > 0)
        strcpy((char *)buffer, str);
    return len;
}

void
usage(void)
{
    GrError("usage: nxterm [-5] [-v] [-l] [command]\n");
    exit(1);
}

static void *
mysignal(int signum, void *handler)
{
    struct sigaction sa, so;

    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(signum, &sa, &so);

    return so.sa_handler;
}

#if UNUSED
void
maximize(void)
{
    static short x0, y0, w, h, w_max, h_max;

    if (!isMaximized) {
        w_max = si.cols - wi.bordersize;
        h_max = si.rows - wi.bordersize;
        GrMoveWindow(w1, 0, 0);
        GrResizeWindow(w1, w_max, h_max);
        isMaximized = 1;
    } else {
        GrResizeWindow(w1, w, h);
        GrMoveWindow(w1, x0, y0);
        isMaximized = 0;
    }
}

#endif

static void
sigpipe(int sig)
{
    GrClose();
    kill(-pid, SIGHUP);
    _exit(sig);
}

static void
sigchild(int sig)
{
    GrClose();
    _exit(sig);
}

static void
sigquit(int sig)
{
    signal(sig, SIG_IGN);
    GrClose();
    kill(-pid, SIGHUP);
}

int 
main(int argc, char **argv)
{
    GR_CURSOR_ID c1;
    GR_BITMAP bitmap1fg[7];     /* mouse cursor */
    GR_BITMAP bitmap1bg[7];

    argv++;
    while (*argv && **argv == '-')
        switch (*(*argv + 1)) {
        case '5':
            termtype = VT52;
            argv++;
            break;

        case 'v':
            visualbell = 1;
            argv++;
            break;

        case 'l':
            largefont = 1;
            argv++;
            break;

        default:
            usage();
        }

    /*
     * now *argv either points to a program to start or is zero
     */
    if (*argv)
        startprogram = *argv++;

#if UNUSED
    char   *shell = NULL, *cptr;
    struct passwd *pw;
    char    thesh[128];
    pw = getpwuid(getuid());
    if (!shell)
        shell = getenv("SHELL=");
    if (!shell && pw)
        shell = pw->pw_shell;
    if (!shell)
        shell = "/bin/sh";

    if (!*argv) {
        /*
         * the '-' makes the shell think it is a login shell, we leave
         * argv[0] alone if it isn`t a shell (ie. the user specified the
         * program to run as an argument.
         */
        cptr = strrchr(shell, '/');
        sprintf(thesh, "-%s", cptr ? cptr + 1 : shell);
        *--argv = thesh;
    }
#endif

    if (GrOpen() < 0) {
        GrError("cannot open graphics\n");
        exit(1);
    }
    GrGetScreenInfo(&si);

    col = stdcol;
    row = stdrow;
    scrolltop = 0;
    scrollbottom = row;

#if SCREEN_MINDSET
    /* 320 pixels have room for 79 columns of the small font */
    if (!largefont && si.cols < 480)
        regFont = GrCreateFontEx(GR_FONT_SYSTEM_SMALL, 0, 0, NULL);
    if (!regFont)
#endif
    regFont = GrCreateFontEx(GR_FONT_SYSTEM_FIXED, 0, 0, NULL);
    /* regFont = GrCreateFontEx(GR_FONT_OEM_FIXED, 0, 0, NULL); */
    /* boldFont = GrCreateFontEx(GR_FONT_SYSTEM_FIXED, 0, 0, NULL); */
    GrGetFontInfo(regFont, &fi);
    /* fit on small screens, leaving room for border and title*/
    if (alloc_cells() < 0) {
        GrError("nxterm: out of memory\n");
        GrClose();
        exit(1);
    }
    if (col > maxcol)
        col = maxcol;
    if (row > maxrow)
        row = maxrow;
    scrollbottom = row;
    winw = col * fi.maxwidth;
    winh = row * fi.height;
    w1 = GrNewWindowEx(GR_WM_PROPS_APPWINDOW, TITLE, GR_ROOT_WINDOW_ID, -1, -1,
                       winw, winh, stdbackground);

    GrSelectEvents(w1, EVENTS);
    grip = GrNewInputWindow(w1, winw - GRIP, winh - GRIP, GRIP, GRIP);
    GrSelectEvents(grip, GRIP_EVENTS);
    GrMapWindow(grip);
    GrMapWindow(w1);

    gc1 = GrNewGC();
    GrSetGCFont(gc1, regFont);

#define _ ((unsigned)0)         /* off bits */
#define X ((unsigned)1)         /* on bits */
#define MASK7(a, b, c, d, e, f, g)                                             \
  (((((((((((((a * 2) + b) * 2) + c) * 2) + d) * 2) + e) * 2) + f) * 2) + g) << 9)
    bitmap1fg[0] = MASK7(_, _, X, _, X, _, _);
    bitmap1fg[1] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[2] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[3] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[4] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[5] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[6] = MASK7(_, _, X, _, X, _, _);

    bitmap1bg[0] = MASK7(_, X, X, X, X, X, _);
    bitmap1bg[1] = MASK7(_, _, X, X, X, _, _);
    bitmap1bg[2] = MASK7(_, _, X, X, X, _, _);
    bitmap1bg[3] = MASK7(_, _, X, X, X, _, _);
    bitmap1bg[4] = MASK7(_, _, X, X, X, _, _);
    bitmap1bg[5] = MASK7(_, _, X, X, X, _, _);
    bitmap1bg[6] = MASK7(_, X, X, X, X, X, _);

    c1 = GrNewCursor(7, 7, 3, 3, stdforeground, stdbackground, bitmap1fg, bitmap1bg);
    GrSetWindowCursor(w1, c1);

    bitmap1fg[0] = MASK7(X, X, X, _, _, _, _);
    bitmap1fg[1] = MASK7(X, X, _, _, _, _, _);
    bitmap1fg[2] = MASK7(X, _, X, _, _, _, _);
    bitmap1fg[3] = MASK7(_, _, _, X, _, _, _);
    bitmap1fg[4] = MASK7(_, _, _, _, X, _, X);
    bitmap1fg[5] = MASK7(_, _, _, _, _, X, X);
    bitmap1fg[6] = MASK7(_, _, _, _, X, X, X);

    bitmap1bg[0] = MASK7(X, X, X, X, _, _, _);
    bitmap1bg[1] = MASK7(X, X, X, X, _, _, _);
    bitmap1bg[2] = MASK7(X, X, X, X, _, _, _);
    bitmap1bg[3] = MASK7(X, X, X, X, X, X, X);
    bitmap1bg[4] = MASK7(_, _, _, X, X, X, X);
    bitmap1bg[5] = MASK7(_, _, _, X, X, X, X);
    bitmap1bg[6] = MASK7(_, _, _, X, X, X, X);

    c1 = GrNewCursor(7, 7, 3, 3, stdforeground, stdbackground, bitmap1fg, bitmap1bg);
    GrSetWindowCursor(grip, c1);
    set_foreground(stdforeground);
    set_background(stdbackground);
    init_cells();
    GrGetWindowInfo(w1, &wi);
    save_colors();

#if UNIX && !ELKS
    /* set TERM and TERMCAP for vt52 only - default is ANSI or "linux" */
    if (termtype == VT52) {
        putenv(termtype_string);/* TERM=ngterm for Linux */

        /*
         * this one should enable us to get rid of an /etc/termcap entry for
         * both curses and ncurses, hopefully...
         */
        if (termcap_string[0]) {/* TERMCAP= string */
            sprintf(termcap_string + strlen(termcap_string), "li#%d:co#%d:", row, col);
            putenv(termcap_string);
        }
    }
    /*
     * in case program absolutely needs terminfo entry, these 'should'
     * transmit the screen size of correctly (at least xterm sets these and
     * everything seems to work correctly...). Unlike putenv(), setenv()
     * allocates also the given string not just a pointer.
     */
    sprintf(sbuf, "%d", col);
    setenv("COLUMNS", sbuf, 1);
    sprintf(sbuf, "%d", row);
    setenv("LINES", sbuf, 1);
#endif

#if ELKS
    if (col != stdcol) {
        static char cols[14], lines[12];        /* no setenv on ELKS */

        sprintf(cols, "COLUMNS=%d", col);
        putenv(cols);
        sprintf(lines, "LINES=%d", row);
        putenv(lines);
    }
#endif

    /* create pty, SIGCHLD handler set afterwards in case of grantpt() called */
    termfd = term_init();       /* create pty */
    if (termfd < 0) {
        GrClose();
        exit(1);
    }
    send_size();
    mysignal(SIGTERM, sigquit);
    mysignal(SIGHUP, sigquit);
    mysignal(SIGQUIT, sigquit);
    mysignal(SIGPIPE, sigpipe);
    mysignal(SIGCHLD, sigchild);
    mysignal(SIGINT, SIG_IGN);
#ifdef SIGTTOU
    signal(SIGTTOU, SIG_IGN);   /* just in case we're started in the
                                 * background */
#endif

    init();
    term();
    return 0;
}

/*
 * pty create/open routines
 */
#if DOS_DJGPP
char   *nargv[2] = {"bash", NULL};

#else
char   *nargv[2] = {"/bin/sh", NULL};

#endif

#if ELKS
int 
term_init(void)
{
    int     tfd;
    pid_t   pid;
    int     n = 0;
    char    pty_name[12];

again:
    strcpy(pty_name, "/dev/ptyp");      /* master side (PTY) /dev/ptyp0 = 2,8 */
    strcat(pty_name, itoa(n));
    if ((tfd = open(pty_name, O_RDWR | O_NONBLOCK)) < 0) {
        if (errno == EBUSY && n++ < 3)
            goto again;
        GrError("Can't create %s\n", pty_name);
        return -1;
    }
    if ((pid = vfork()) == -1) {
        GrError("No processes\n");
        return -1;
    }
    if (!pid) {
        setsid();
        close(tfd);
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        pty_name[5] = 't';      /* slave side (TTY) /dev/ttyp0 = 4,8 */
        if ((tfd = open(pty_name, O_RDWR)) < 0) {
            GrError("Can't open %s\n", pty_name);
            return -1;
        }
        close(STDERR_FILENO);
        dup2(tfd, STDIN_FILENO);
        dup2(tfd, STDOUT_FILENO);
        dup2(tfd, STDERR_FILENO);
        execv(nargv[0], nargv);
        exit(1);
    }
    return tfd;
}

#elif defined(__FreeBSD__)

#include <libutil.h>
int 
term_init(void)
{
    int     master, slave;
    struct winsize winsz;

    winsz.ws_col = col;
    winsz.ws_row = row;
    if (openpty(&master, &slave, NULL, NULL, &winsz) < 0) {
        GrError("Can't create pty\n");
        return -1;
    }
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    if (!fork()) {
#if UNUSED
        for (i = _NSIG; --i >= 0;)      /* SIG_IGN are not reset on exec() */
            signal(i, SIG_DFL);
        for (i = getdtablesize(); --i >= 3;)
            close(i);
#endif
        setsid();
        close(master);
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        close(STDERR_FILENO);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > STDERR_FILENO)
            close(slave);
        execv(nargv[0], nargv);
        exit(1);
    }
    close(slave);
    return master;
}

#else                           /* Linux / UNIX98 */

/* new-style /dev/ptmx, /dev/pts/0 */
int 
term_init(void)
{
    int     tfd;
    pid_t   pid;
    char    ptyname[50];

    tfd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (tfd < 0) {
        GrError("Can't create pty /dev/ptmx\n");
        return -1;
    }
    strcpy(ptyname, ptsname(tfd));

    signal(SIGCHLD, SIG_DFL);   /* required before grantpt() */
    grantpt(tfd);
    unlockpt(tfd);

    if ((pid = fork()) == -1) {
        GrError("No processes\n");
        return -1;
    }
    if (!pid) {
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        close(tfd);

        setsid();
        if ((tfd = open(ptyname, O_RDWR)) < 0) {
            GrError("Can't open %s\n", ptyname);
            exit(1);
        }
        close(STDERR_FILENO);
        dup2(tfd, STDIN_FILENO);
        dup2(tfd, STDOUT_FILENO);
        dup2(tfd, STDERR_FILENO);
        execv(nargv[0], nargv);
        exit(1);
    }
    return tfd;
}

#endif
