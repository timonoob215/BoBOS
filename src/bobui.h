/* bobui.h: the BoB look for full-screen commands (draw, view, roll ...).
   Raw keys (with arrows and the mouse), drawing helpers (frames, speech
   bubbles), and a small BoB face. games.c has its own copy of these ideas.

   Only symbols that BoBOS's console fonts have are used: blocks (█ ▀ ▄ ▐ ▌
   ░ ▒ ▓ ■), box lines and a few like ♥ ♦ · » ↑ ↓. */
#ifndef BOBUI_H
#define BOBUI_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <termios.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include "sound.h"              /* BoB's sound effects: snd("select") */

#define UI_UNUSED __attribute__((unused))

/* ---------- keys ---------- */
enum { UK_UP = 1001, UK_DOWN, UK_RIGHT, UK_LEFT, UK_HOME, UK_END, UK_PGUP, UK_PGDN, UK_DEL, UK_MOUSE };
static int ui_mouse_b, ui_mouse_x, ui_mouse_y, ui_mouse_down;   /* the last mouse event */

static struct termios ui_old;
static int ui_raw = 0;

UI_UNUSED static void ui_end(void) {
    if (!ui_raw) return;
    printf("\033[?1002l\033[?1006l\033[0m\033[?25h\033[2J\033[H");
    fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSANOW, &ui_old);
    ui_raw = 0;
}

/* Keys arrive one at a time (no Enter needed), nothing is echoed, and the
   mouse is on if you ask for it (clicks and drags, "SGR" numbers). */
UI_UNUSED static void ui_start(int mouse) {
    struct termios raw;
    tcgetattr(STDIN_FILENO, &ui_old);
    raw = ui_old;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);   /* Ctrl+C arrives as key 3 */
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    ui_raw = 1;
    atexit(ui_end);
    printf("\033[2J\033[?25l%s", mouse ? "\033[?1002h\033[?1006h" : "");
}

UI_UNUSED static void ui_size(int *rows, int *cols) {
    struct winsize ws;
    *rows = 24; *cols = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        *rows = ws.ws_row; *cols = ws.ws_col;
    }
}

static int ui_more(unsigned char *c, int ms) {       /* one more byte, waiting up to ms */
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
    if (poll(&p, 1, ms) <= 0) return 0;
    return read(STDIN_FILENO, c, 1) == 1;
}

/* Wait up to ms for a key (-1 = forever). Returns 0 if none came.
   Letters come back as they are (A stays A): use tolower() if you like. */
UI_UNUSED static int ui_key(int ms) {
    unsigned char c;
    fflush(stdout);
    if (ms >= 0) { if (!ui_more(&c, ms)) return 0; }
    else if (read(STDIN_FILENO, &c, 1) != 1) return 'q';
    if (c != 27) return c;
    unsigned char b;
    if (!ui_more(&b, 40)) return 27;                 /* ESC alone */
    if (b != '[' && b != 'O') return 27;
    char seq[32];
    int n = 0;
    while (n < 31 && ui_more((unsigned char *)&seq[n], 40)) {
        n++;
        if (seq[n - 1] >= 0x40 && seq[n - 1] <= 0x7e) break;
    }
    seq[n] = '\0';
    char fin = n ? seq[n - 1] : 0;
    if (seq[0] == '<') {                             /* the mouse: ESC [ < button ; x ; y M */
        if (sscanf(seq + 1, "%d;%d;%d", &ui_mouse_b, &ui_mouse_x, &ui_mouse_y) == 3) {
            ui_mouse_down = fin == 'M';
            return UK_MOUSE;
        }
        return 0;
    }
    int a = atoi(seq);
    switch (fin) {
    case 'A': return UK_UP;
    case 'B': return UK_DOWN;
    case 'C': return UK_RIGHT;
    case 'D': return UK_LEFT;
    case 'H': return UK_HOME;
    case 'F': return UK_END;
    case '~':
        if (a == 1 || a == 7) return UK_HOME;
        if (a == 4 || a == 8) return UK_END;
        if (a == 3) return UK_DEL;
        if (a == 5) return UK_PGUP;
        if (a == 6) return UK_PGDN;
    }
    return 0;
}

/* After UK_MOUSE: was it the wheel? -1 = rolled up, 1 = down, 0 = not the wheel */
UI_UNUSED static int ui_wheel(int k) {
    if (k != UK_MOUSE || !(ui_mouse_b & 64)) return 0;
    return (ui_mouse_b & 1) ? 1 : -1;
}

/* After UK_MOUSE: a left click (pressed now; not the wheel, not dragging)? */
UI_UNUSED static int ui_click(int k) {
    return k == UK_MOUSE && ui_mouse_down && (ui_mouse_b & (64 | 32 | 3)) == 0;
}

/* W/A/S/D or the arrows */
UI_UNUSED static int ui_up(int k)    { return k == 'w' || k == 'W' || k == UK_UP; }
UI_UNUSED static int ui_down(int k)  { return k == 's' || k == 'S' || k == UK_DOWN; }
UI_UNUSED static int ui_left(int k)  { return k == 'a' || k == 'A' || k == UK_LEFT; }
UI_UNUSED static int ui_right(int k) { return k == 'd' || k == 'D' || k == UK_RIGHT; }

/* ---------- drawing ---------- */
UI_UNUSED static void ui_at(int row, int col) { printf("\033[%d;%dH", row, col); }

UI_UNUSED static void ui_put(int row, int col, int color, const char *text) {
    printf("\033[%d;%dH\033[%dm%s\033[0m", row, col, color, text);
}

/* columns a text takes on screen (colour codes take none, ñ takes 1) */
UI_UNUSED static int ui_cols(const char *s) {
    int n = 0;
    for (; *s; s++) {
        if (*s == '\033') { while (*s && *s != 'm') s++; if (!*s) break; continue; }
        if (((unsigned char)*s & 0xC0) != 0x80) n++;
    }
    return n;
}

UI_UNUSED static void ui_blank(int row, int col, int w, int h) {
    for (int i = 0; i < h; i++) printf("\033[%d;%dH\033[0m%*s", row + i, col, w, "");
}

/* A box with double lines. The inside is rows row+1..row+h, columns col+1..col+w. */
UI_UNUSED static void ui_box(int row, int col, int w, int h, int color, const char *title) {
    printf("\033[%d;%dH\033[%dm╔", row, col, color);
    for (int i = 0; i < w; i++) printf("═");
    printf("╗");
    for (int i = 0; i < h; i++) printf("\033[%d;%dH║\033[%d;%dH║", row + 1 + i, col, row + 1 + i, col + w + 1);
    printf("\033[%d;%dH╚", row + h + 1, col);
    for (int i = 0; i < w; i++) printf("═");
    printf("╝\033[0m");
    if (title) printf("\033[%d;%dH\033[1;%dm %s \033[0m", row, col + 2, color, title);
}

/* The green title bar at the top: "■ BoB draw" on the left, text on the right */
UI_UNUSED static void ui_titlebar(int cols, const char *name, const char *right) {
    char left[128];
    snprintf(left, sizeof left, "  \xe2\x96\xa0 BoB %s", name);
    int pad = cols - ui_cols(left) - ui_cols(right) - 2;
    printf("\033[1;1H\033[1;30;42m%s%*s%s  \033[0m", left, pad > 0 ? pad : 0, "", right);
}

/* How many bytes of p fit in one line of w columns (cut at the last space) */
UI_UNUSED static int ui_wrap(const char *p, int w, int *cols_out) {
    int bytes = 0, cols = 0, last_space = -1, cols_at_space = 0;
    while (p[bytes] && p[bytes] != '\n') {
        if (((unsigned char)p[bytes] & 0xC0) != 0x80) {
            if (cols == w) break;
            if (p[bytes] == ' ') { last_space = bytes; cols_at_space = cols; }
            cols++;
        }
        bytes++;
    }
    if (p[bytes] && p[bytes] != '\n' && last_space > 0) { bytes = last_space; cols = cols_at_space; }
    if (cols_out) *cols_out = cols;
    return bytes;
}

/* A speech bubble (thin box, text wrapped inside, w wide and lines high) */
UI_UNUSED static void ui_bubble(int row, int col, int w, int lines, const char *text) {
    printf("\033[%d;%dH\033[37m┌", row, col);
    for (int i = 0; i < w; i++) printf("─");
    printf("┐");
    const char *p = text;
    for (int li = 0; li < lines; li++) {
        while (*p == ' ' || *p == '\n') p++;
        int c, n = ui_wrap(p, w, &c);
        printf("\033[%d;%dH\033[37m│\033[97m%.*s%*s\033[37m│", row + 1 + li, col, n, p, w - c, "");
        p += n;
    }
    printf("\033[%d;%dH└", row + lines + 1, col);
    for (int i = 0; i < w; i++) printf("─");
    printf("┘\033[0m");
}

/* ---------- a small BoB (16x16 pixels = 16 columns x 8 rows) ---------- */
enum ui_mood { UI_HAPPY, UI_SAD, UI_SMUG, UI_MAD };
static const char *const UI_BOB[4][16] = {
    { ".KKKKKKKKKKKKKK.", "KGGGGGGGGGGGGGGK", "KGKKGGGGGGGGGGGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
      "KGKGGGGGGGGGGKGK", "KGGKKKKKKKKKKGGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    { ".KKKKKKKKKKKKKK.", "KGGGGGGGGGGGGGGK", "KGKKGGGGGGGGGGGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
      "KGGKKKKKKKKKKGGK", "KGKGGGGGGGGGGKGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    { ".KKKKKKKKKKKKKK.", "KGGGKGGGGGGKGGGK", "KGKKGKGGGGKGGGGK", "KGKKGGKGGKGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
      "KGKGGGGGGGGGGKGK", "KGGKKKKKKKKKKGGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    { ".KKKKKKKKKKKKKK.", "KGGGKGGGGGGKGGGK", "KGKKGKGGGGKGGGGK", "KGKKGGKGGKGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
      "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
      "KGGKKKKKKKKKKGGK", "KGKGGGGGGGGGGKGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
};

/* Print row r (0..7) of the small BoB where the cursor is */
UI_UNUSED static void ui_bob_row(enum ui_mood m, int r) {
    for (int x = 0; x < 16; x++) {
        char top = UI_BOB[m][2 * r][x], bot = UI_BOB[m][2 * r + 1][x];
        if (top == '.' && bot == '.') printf("\033[0m ");
        else if (top == '.') printf("\033[0;%dm\xe2\x96\x84", bot == 'G' ? 32 : 30);
        else printf("\033[%d;%dm\xe2\x96\x80", top == 'G' ? 32 : 30, bot == 'G' ? 42 : bot == 'K' ? 40 : 49);
    }
    printf("\033[0m");
}

UI_UNUSED static void ui_bob(int row, int col, enum ui_mood m) {
    for (int r = 0; r < 8; r++) { ui_at(row + r, col); ui_bob_row(m, r); }
}
#endif
