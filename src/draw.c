/* draw: BoB's pixel-art editor.

   Usage:  draw              new 32x32 drawing (Enter asks for a name)
           draw 16           new 16x16 drawing
           draw cat          open /drawings/cat.txt, or create it
           draw 8 cat        new 8x8 drawing called cat

   Keys:   WASD / arrows move       SPACE paint       X erase
           T pen (paint while moving)                 F fill an area
           L line (press at the start, then at the end)
           B box  (press at one corner, then the other)
           E pick the colour under the cursor         M mirror (left = right)
           1-9 0  a colour   [ ] the colour before / after
           U undo   Y redo   C clear   G grid   Z zoom in / out
           ENTER save   N save as a new name   Q quit
   Mouse:  left button paints, right button erases, the wheel changes colour.

   See your drawings with `view`.

   How it works: the picture is pix[y][x], one letter per pixel (pixart.h).
   Every key changes it (UPDATE), then the screen is drawn again (DRAW). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "pixart.h"
#include "bobui.h"

/* ---------- undo / redo: copies of the whole picture ---------- */
#define MAX_UNDO 60
static char undo_pix[MAX_UNDO][MAX][MAX + 1], redo_pix[MAX_UNDO][MAX][MAX + 1];
static int nundo = 0, nredo = 0;

static void save_undo(void) {
    if (nundo == MAX_UNDO) { memmove(undo_pix, undo_pix + 1, sizeof undo_pix[0] * (MAX_UNDO - 1)); nundo--; }
    memcpy(undo_pix[nundo++], pix, sizeof pix);
    nredo = 0;                                  /* a new change: no more redo */
}

static int undo(void) {
    if (!nundo) return 0;
    memcpy(redo_pix[nredo++], pix, sizeof pix);
    memcpy(pix, undo_pix[--nundo], sizeof pix);
    return 1;
}

static int redo(void) {
    if (!nredo) return 0;
    memcpy(undo_pix[nundo++], pix, sizeof pix);
    memcpy(pix, redo_pix[--nredo], sizeof pix);
    return 1;
}

/* ---------- painting ---------- */
static int mirror = 0;                          /* M: paint the other side too */

static void plot(int x, int y, char c) {
    if (x < 0 || y < 0 || x >= N || y >= N) return;
    pix[y][x] = c;
    if (mirror) pix[y][N - 1 - x] = c;
}

/* Flood fill: paint every connected pixel that has the same colour */
static void fill(int x, int y, char from, char to) {
    if (x < 0 || y < 0 || x >= N || y >= N) return;
    if (pix[y][x] != from || from == to) return;
    pix[y][x] = to;
    fill(x + 1, y, from, to);
    fill(x - 1, y, from, to);
    fill(x, y + 1, from, to);
    fill(x, y - 1, from, to);
}

/* A straight line (Bresenham's way: step along, and keep track of the error) */
static void line(int x0, int y0, int x1, int y1, char c) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    while (1) {
        plot(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void rect(int x0, int y0, int x1, int y1, char c) {
    line(x0, y0, x1, y0, c); line(x0, y1, x1, y1, c);
    line(x0, y0, x0, y1, c); line(x1, y0, x1, y1, c);
}

/* ---------- the screen ---------- */
/* Two ways to show the canvas:
   - big pixels: each pixel is a block 2*S columns wide and S rows high.
     Used for small drawings, and for "zoom" (S = 1, scrolling).
   - whole: half blocks, 2 pixels per screen cell (fits 32x32 in 32x16). */
#define AREA_W 44                               /* room for the canvas: 44 x 19 */
#define AREA_H 19
#define PCOL 49                                 /* the panel starts here */
static int zoom = 0, grid = 1;
static int S;                                   /* size of a big pixel (0 = whole picture mode) */
static int vx = 0, vy = 0, vw, vh;              /* the part of the picture we see (big pixels) */

static void layout(int cx, int cy) {
    int s = AREA_W / (2 * N);
    if (AREA_H / N < s) s = AREA_H / N;
    if (s >= 1) { S = s; vx = vy = 0; vw = vh = N; return; }   /* it fits with big pixels */
    if (!zoom) { S = 0; vx = vy = 0; vw = N; vh = N; return; }   /* the whole picture */
    S = 1;                                      /* zoom: a window that follows the cursor */
    vw = AREA_W / 2;
    vh = AREA_H;
    if (cx < vx) vx = cx;
    if (cx >= vx + vw) vx = cx - vw + 1;
    if (cy < vy) vy = cy;
    if (cy >= vy + vh) vy = cy - vh + 1;
}

static int canvas_w(void) { return S ? vw * 2 * S : N; }
static int canvas_h(void) { return S ? vh * S : (N + 1) / 2; }

/* the colour a pixel shows as (see-through pixels: a faint checkerboard if the grid is on) */
static int show_fg(int x, int y) {
    char c = pix[y][x];
    if (c != '.') return fg_of(c);
    return grid && (x + y) % 2 ? 90 : 30;
}

static void draw_canvas(int cx, int cy, int lx, int ly) {
    int row0 = 3, col0 = 3;
    if (S) {
        for (int y = vy; y < vy + vh; y++)
            for (int sy = 0; sy < S; sy++) {
                ui_at(row0 + (y - vy) * S + sy, col0);
                for (int x = vx; x < vx + vw; x++) {
                    char c = pix[y][x];
                    int cursor = x == cx && y == cy, start = x == lx && y == ly;
                    for (int sx = 0; sx < S; sx++) {
                        int mid = sy == (S - 1) / 2 && sx == (S - 1) / 2;
                        if ((cursor || start) && mid) {        /* [] on the cursor, <> on a line start */
                            int bg = c == '.' ? 40 : fg_of(c) + 10;
                            int light = strchr("WHLYETS", c) != NULL;
                            printf("\033[0;1;%d;%dm%s", light ? 30 : 97, bg, cursor ? "[]" : "<>");
                        } else if (c == '.') printf("\033[0;%dm%s", show_fg(x, y), grid ? "░░" : "  ");
                        else printf("\033[0;%dm██", fg_of(c));
                    }
                }
                printf("\033[0m");
            }
    } else {                                    /* whole picture: 2 pixels per cell */
        for (int r = 0; r < (N + 1) / 2; r++) {
            ui_at(row0 + r, col0);
            for (int x = 0; x < N; x++) {
                int y1 = 2 * r, y2 = 2 * r + 1;
                int top = show_fg(x, y1);
                int bot = y2 < N ? show_fg(x, y2) : 0;
                const char *blink = "";
                if (x == cx && (y1 == cy || y2 == cy)) blink = "\033[5m";   /* the cursor blinks */
                if (x == cx && y1 == cy) top = 95;
                if (x == cx && y2 == cy) bot = 95;
                if (x == lx && (y1 == ly || y2 == ly)) { if (y1 == ly) top = 97; else bot = 97; }
                if (y2 < N) printf("\033[0m%s\033[%d;%dm▀", blink, top, bot + 10);
                else printf("\033[0m%s\033[%dm▀", blink, top);
            }
            printf("\033[0m");
        }
    }
}

static const char *const TOOL_NAME[] = { "brush", "line", "box" };

static void draw_screen(int cx, int cy, int brush, int pen, int tool, int lx, int ly,
                        const char *name, int dirty, const char *msg) {
    int rows, cols;
    ui_size(&rows, &cols);
    layout(cx, cy);
    printf("\033[0m\033[2J");
    char right[160];
    snprintf(right, sizeof right, "%s%s  %dx%d", dirty ? "\xe2\x80\xa2 modified   " : "",
             name[0] ? name : "new drawing", N, N);
    ui_titlebar(cols, "draw", right);

    int cw = canvas_w(), ch = canvas_h();
    ui_box(2, 2, cw, ch, 32, S && zoom && vw < N ? "zoom" : NULL);
    draw_canvas(cx, cy, tool ? lx : -1, tool ? ly : -1);

    /* ---- the panel ---- */
    ui_put(2, PCOL, 1, "COLOURS");
    for (int i = 0; i < NPAL; i++) {           /* 2 rows of swatches with their keys */
        int row = i < 9 ? 3 : 6, col = PCOL + (i < 9 ? i : i - 9) * 3;
        ui_at(row, col);
        if (i == 0) printf("\033[90m░░\033[0m");
        else if (pal_chars[i] == 'K') printf("\033[90m[]\033[0m");     /* black on black: show an outline */
        else printf("\033[%dm██\033[0m", pal_fg[i]);
        const char *key = i < 9 ? (const char[2]){ (char)('1' + i), 0 } : i == 9 ? "0" : "";
        ui_at(row + 1, col);
        if (i == brush) printf("\033[1;97m▀▀\033[0m");
        else printf("\033[90m%-2s\033[0m", key);
    }
    ui_put(8, PCOL, 90, "BRUSH");
    ui_at(9, PCOL);
    if (brush == 0) printf("\033[90m░░░░\033[0m %s", pal_names[0]);
    else printf("\033[%dm████\033[0m %s", pal_fg[brush], pal_names[brush]);
    ui_put(10, PCOL, 90, "TOOL");
    ui_at(11, PCOL);
    printf("\033[1;93m%s\033[0m%s%s", TOOL_NAME[tool], pen ? "  \033[1;92mpen ON\033[0m" : "",
           mirror ? "  \033[1;95mmirror\033[0m" : "");
    ui_put(12, PCOL, 90, "WHERE");
    ui_at(13, PCOL);
    printf("\033[37mx %-2d  y %-2d\033[0m", cx, cy);

    static const char *const keys[] = {
        "\033[32mSPACE\033[0m paint  \033[32mX\033[0m erase  \033[32mT\033[0m pen",
        "\033[32mF\033[0m fill  \033[32mL\033[0m line  \033[32mB\033[0m box  \033[32mE\033[0m pick",
        "\033[32mM\033[0m mirror  \033[32mG\033[0m grid  \033[32mZ\033[0m zoom",
        "\033[32m1-0 [ ]\033[0m colour   \033[32mU Y\033[0m undo redo",
        "\033[32mC\033[0m clear  \033[32mENTER\033[0m save  \033[32mN\033[0m save as",
        "\033[32mQ\033[0m quit    \033[90mmouse: paint / erase\033[0m",
    };
    for (int i = 0; i < 6; i++) ui_put(15 + i, PCOL, 0, keys[i]);
    if (msg && msg[0]) { ui_at(23, 3); printf("%s\033[K", msg); }
    fflush(stdout);
}

/* Type a name on the bottom line. Enter = OK (returns 1), Esc = cancel (returns 0).
   Only letters, digits, - and _ are allowed, so the name is always a safe filename. */
static int ask_name(char *name, int size) {
    int len = 0;
    name[0] = '\0';
    while (1) {
        ui_at(23, 3);
        printf("\033[1;30;42m save as: \033[0m %s\033[5;92m_\033[0m\033[K", name);
        int k = ui_key(-1);
        if (k == '\r' || k == '\n') return len > 0;
        if (k == 27 || k == 3) return 0;
        if ((k == 127 || k == 8) && len > 0) name[--len] = '\0';
        else if (k < 128 && (isalnum(k) || k == '-' || k == '_') && len < size - 1) {
            name[len++] = k;
            name[len] = '\0';
        }
    }
}

int main(int argc, char **argv) {
    char name[64] = "";      /* drawing name, e.g. "cat" ("" = not named yet) */
    char path[700];
    int size = 32;

    for (int i = 1; i < argc; i++) {
        if (isdigit((unsigned char)argv[i][0])) size = atoi(argv[i]);
        else snprintf(name, sizeof name, "%s", argv[i]);
    }
    if (size < 1 || size > MAX) {
        printf("draw: size must be 1..%d\n", MAX);
        return 1;
    }
    N = size;
    clear_canvas();
    char msgbuf[1600];
    const char *msg = "\033[32mBoB says: have fun drawing!\033[0m";
    if (name[0]) {
        path_for(name, path, sizeof path);
        if (load(path)) msg = "\033[32mopened\033[0m";
    }

    int cx = 0, cy = 0;       /* cursor position */
    int brush = 9;            /* start with green */
    int pen = 0;              /* pen ON = paint while moving */
    int tool = 0;             /* 0 brush, 1 line, 2 box (waiting for the second point) */
    int lx = -1, ly = -1;     /* where the line or box starts */
    int dirty = 0;            /* unsaved changes? */
    int quit_asked = 0;

    ui_start(1);
    while (1) {
        draw_screen(cx, cy, brush, pen, tool, lx, ly, name, dirty, msg);   /* DRAW */
        int k = ui_key(-1);                                                   /* INPUT */
        if (k < 128) k = tolower(k);
        msg = "";

        /* UPDATE */
        if (k == 'q' || k == 3) {
            if (!dirty || quit_asked) break;
            quit_asked = 1;
            msg = "\033[1;33mnot saved yet! Q again to quit anyway, ENTER to save\033[0m";
            continue;
        }
        quit_asked = 0;
        char c = pal_chars[brush];

        if (k == UK_MOUSE) {                    /* the mouse */
            if (ui_mouse_b & 64) {              /* wheel: next / previous colour */
                brush = (brush + ((ui_mouse_b & 1) ? 1 : NPAL - 1)) % NPAL;
                continue;
            }
            if (!S) {                           /* half blocks can't tell 2 pixels apart: zoom in */
                zoom = 1;
                cx = ui_mouse_x - 3; cy = (ui_mouse_y - 3) * 2;
                if (cx < 0) cx = 0;
                if (cx >= N) cx = N - 1;
                if (cy < 0) cy = 0;
                if (cy >= N) cy = N - 1;
                msg = "\033[32mzoomed in, so the mouse can paint exactly. Z = see it all again\033[0m";
                continue;
            }
            int mx = vx + (ui_mouse_x - 3) / (2 * S), my = vy + (ui_mouse_y - 3) / S;
            if (ui_mouse_x < 3 || ui_mouse_y < 3 || mx < vx || my < vy || mx >= vx + vw || my >= vy + vh) continue;
            cx = mx; cy = my;
            int button = ui_mouse_b & 3;
            if (!ui_mouse_down) continue;       /* letting go does nothing */
            if (!(ui_mouse_b & 32)) save_undo();  /* a new click (not a drag): one undo step */
            if (button == 0) plot(cx, cy, c);
            if (button == 2) plot(cx, cy, '.');
            dirty = 1;
            continue;
        }

        int moved = 0;
        if (ui_up(k) && cy > 0)         { cy--; moved = 1; }
        if (ui_down(k) && cy < N - 1)   { cy++; moved = 1; }
        if (ui_left(k) && cx > 0)       { cx--; moved = 1; }
        if (ui_right(k) && cx < N - 1)  { cx++; moved = 1; }
        if (k >= '1' && k <= '9' && k - '1' < NPAL) brush = k - '1';
        if (k == '0') brush = 9;
        if (k == '[') brush = (brush + NPAL - 1) % NPAL;
        if (k == ']') brush = (brush + 1) % NPAL;
        if (k == 't') { pen = !pen; msg = pen ? "pen ON: moving paints" : "pen off"; }
        if (k == 'm') { mirror = !mirror; msg = mirror ? "mirror ON: what you paint on one side appears on the other" : "mirror off"; }
        if (k == 'g') grid = !grid;
        if (k == 'z') { zoom = !zoom; msg = zoom ? "zoom ON (the view follows the cursor)" : "zoom off"; }
        if (k == 'e') { brush = strchr(pal_chars, pix[cy][cx]) - pal_chars; msg = "picked that colour"; }

        if (k == ' ' || (pen && moved)) { save_undo(); plot(cx, cy, c); dirty = 1; }
        if (k == 'x') { save_undo(); plot(cx, cy, '.'); dirty = 1; }
        if (k == 'f') { save_undo(); fill(cx, cy, pix[cy][cx], c); dirty = 1; }
        if (k == 'c') { save_undo(); clear_canvas(); dirty = 1; msg = "cleared   (U brings it back)"; snd("boom"); }
        if (k == 'u') { msg = undo() ? (dirty = 1, "undone") : "nothing to undo"; snd("back"); }
        if (k == 'y') { msg = redo() ? (dirty = 1, "redone") : "nothing to redo"; snd("select"); }
        if (k == 'l' || k == 'b') {             /* line / box: first press = start, second = draw */
            int want = k == 'l' ? 1 : 2;
            if (tool != want) {
                tool = want; lx = cx; ly = cy;
                msg = want == 1 ? "line: move to the end and press L again (ESC = cancel)"
                                : "box: move to the other corner and press B again (ESC = cancel)";
            } else {
                save_undo();
                if (tool == 1) line(lx, ly, cx, cy, c); else rect(lx, ly, cx, cy, c);
                tool = 0;
                dirty = 1;
            }
        }
        if (k == 27) tool = 0;

        /* ENTER = save (asks for a name the first time), N = save under a new name.
           (Not S: S already means "move down"!) */
        int want_save = (k == '\r' || k == '\n');
        if (k == 'n' || (want_save && name[0] == '\0')) {
            char newname[64];
            if (!ask_name(newname, sizeof newname)) { msg = "not saved"; continue; }
            snprintf(name, sizeof name, "%s", newname);
            want_save = 1;
        }
        if (want_save && name[0]) {
            path_for(name, path, sizeof path);
            if (save(path)) {
                snd("save");
                dirty = 0;
                snprintf(msgbuf, sizeof msgbuf, "\033[32msaved to %s   (see it with: view %s)\033[0m", path, name);
            } else {
                snprintf(msgbuf, sizeof msgbuf, "\033[31mcould not save %s\033[0m", path);
                snd("error");
            }
            msg = msgbuf;
        }
    }
    return 0;   /* ui_end() restores the terminal */
}
