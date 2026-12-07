/* games: BoB's game collection - play against BoB!

   Usage:  games          open the menu
           games snake    start a game directly
                          (snake catch guess pong bricks 2048 mines tictac blocks)

   Every game is the same loop:  INPUT -> UPDATE (change variables) -> DRAW (show them).

   The screen is 80x24. On a bigger screen everything moves to the middle
   (OX, OY). Every game has a "panel" on the right: BoB's face, what he
   says, the numbers (level, score...) and the keys. Best scores are saved
   in ~/.local/share/bobos/games-best.

   Only symbols that BoBOS's console fonts have are used: blocks (█ ▀ ▄ ▐ ▌
   ░ ▒ ▓ ■), box lines (═ ║ ╔ ┌ ─ │ ...), and ♥ ♦ ♠ ☼ ☻ ▲ ↑ ↓ · » . */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>          /* strncasecmp */
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include "sound.h"              /* BoB's sound effects: snd("eat") (before our printf below) */
#include "music.h"              /* BoB's synth songs while you play: music_start("action") */


/* ================= bigger on big screens ================= */
/* The games always draw on an 80 x 24 grid. But they don't write to the
   screen directly: printf() below is OUR function. It reads the text and
   colour codes and fills vscr[][], a copy of the screen in memory
   (a "virtual screen"). present() then shows it:
     - normal window: each cell as it is, in the middle of the window
     - big window (160 x 48 or more): each cell 2x wider and 2x taller.
       Blocks become big blocks and box lines stay joined. Text stays
       normal size (it just covers less space).
   It only redraws the rows that changed, so there's less flicker too.
   Z (in the menu and in every game) turns the big size off and on.
   The choice is kept in ~/.local/share/bobos/games-zoom (1 = on, 0 = off). */
#define VW 80
#define VH 24
struct vcell { char ch[5]; unsigned char fg, bg, attr; };   /* attr: 1 bold 2 underline 4 blink 8 reverse */
static struct vcell vscr[VH][VW], shown[VH][VW];
static int vt_on = 0, vr = 0, vc = 0, cfg_ = 39, cbg = 49, cattr = 0;
static int last_s = 0, last_ox = -1, last_oy = -1;
static int zoom_on = -1;                             /* big size allowed? -1 = not read from the file yet */

static const char *zoom_path(void) {
    static char path[600];
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/root";
    snprintf(path, sizeof path, "%s/.local/share/bobos/games-zoom", home);
    return path;
}

static void zoom_load(void) {
    if (zoom_on >= 0) return;
    zoom_on = 1;                                     /* on, unless the file says 0 */
    FILE *f = fopen(zoom_path(), "r");
    if (!f) return;
    if (fgetc(f) == '0') zoom_on = 0;
    fclose(f);
}

static void zoom_save(void) {
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/root";
    char d[600];
    snprintf(d, sizeof d, "%s/.local", home);             mkdir(d, 0755);   /* like mkdir -p */
    snprintf(d, sizeof d, "%s/.local/share", home);       mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/.local/share/bobos", home); mkdir(d, 0755);
    FILE *f = fopen(zoom_path(), "w");
    if (!f) return;
    fprintf(f, "%d\n", zoom_on);
    fclose(f);
}
static char *vbuf;                                   /* printf's text, waiting for present() */
static size_t vlen, vcap;

static void raw_write(const char *s, size_t n) {
    while (n > 0) { ssize_t w = write(STDOUT_FILENO, s, n); if (w <= 0) return; s += w; n -= w; }
}

static int vt_printf(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    if (!vt_on) { int r = vprintf(f, ap); va_end(ap); return r; }
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, f, ap);
    if (vlen + n + 1 > vcap) { vcap = (vlen + n + 1) * 2; vbuf = realloc(vbuf, vcap); }
    vsnprintf(vbuf + vlen, n + 1, f, ap2);
    vlen += n;
    va_end(ap2);
    va_end(ap);
    return n;
}

static void vt_clear_cells(int r, int c0, int c1) {  /* blank cells c0..c1-1 of row r (current background) */
    for (int c = c0; c < c1; c++) {
        strcpy(vscr[r][c].ch, " ");
        vscr[r][c].fg = 39; vscr[r][c].bg = cbg; vscr[r][c].attr = 0;
    }
}

/* read the text and the codes, and change vscr[][] like a terminal would */
static void vt_parse(const char *p, size_t n) {
    const char *end = p + n;
    while (p < end) {
        unsigned char c = *p;
        if (c == 27 && p + 1 < end && p[1] == '[') {          /* ESC [ numbers letter */
            p += 2;
            int a[16] = { 0 }, na = 0, priv = 0;
            if (p < end && *p == '?') { priv = 1; p++; }
            while (p < end && (isdigit((unsigned char)*p) || *p == ';')) {
                if (*p == ';') { if (na < 15) na++; }
                else a[na] = a[na] * 10 + (*p - '0');
                p++;
            }
            na++;
            char cmd = p < end ? *p++ : 0;
            if (priv) continue;                              /* ?25l and friends: ignore */
            if (cmd == 'H') { vr = (a[0] ? a[0] : 1) - 1; vc = (na > 1 && a[1] ? a[1] : 1) - 1; }
            else if (cmd == 'J') { for (int r = 0; r < VH; r++) vt_clear_cells(r, 0, VW); }
            else if (cmd == 'K') { if (vr >= 0 && vr < VH) vt_clear_cells(vr, vc < 0 ? 0 : vc, VW); }
            else if (cmd == 'm') {
                for (int i = 0; i < na; i++) {
                    int v = a[i];
                    if (v == 0) { cfg_ = 39; cbg = 49; cattr = 0; }
                    else if (v == 1) cattr |= 1;
                    else if (v == 22) cattr &= ~1;
                    else if (v == 4) cattr |= 2;
                    else if (v == 24) cattr &= ~2;
                    else if (v == 5) cattr |= 4;
                    else if (v == 25) cattr &= ~4;
                    else if (v == 7) cattr |= 8;
                    else if (v == 27) cattr &= ~8;
                    else if ((v >= 30 && v <= 37) || (v >= 90 && v <= 97) || v == 39) cfg_ = v;
                    else if ((v >= 40 && v <= 47) || (v >= 100 && v <= 107) || v == 49) cbg = v;
                }
            }
            continue;
        }
        if (c == '\n') { vr++; vc = 0; p++; continue; }
        if (c == '\r') { vc = 0; p++; continue; }
        if (c < 32) { p++; continue; }
        int len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;    /* one letter (UTF-8) */
        if (p + len > end) break;
        if (vr >= 0 && vr < VH && vc >= 0 && vc < VW) {
            struct vcell *x = &vscr[vr][vc];
            memcpy(x->ch, p, len);
            x->ch[len] = '\0';
            x->fg = cfg_; x->bg = cbg; x->attr = cattr;
        }
        vc++;
        p += len;
    }
}

/* what one cell becomes at double size: 2 rows of 2 characters */
static void big_glyph(const char *ch, const char **top, const char **bot, int *kind) {
    static const struct { const char *ch, *top, *bot; } box[] = {   /* lines meet at the top left */
        { "─", "──", "  " }, { "│", "│ ", "│ " }, { "┌", "┌─", "│ " }, { "┐", "┐ ", "│ " },
        { "└", "└─", "  " }, { "┘", "┘ ", "  " }, { "├", "├─", "│ " }, { "┤", "┤ ", "│ " },
        { "┬", "┬─", "│ " }, { "┴", "┴─", "  " }, { "┼", "┼─", "│ " },
        { "═", "══", "  " }, { "║", "║ ", "║ " }, { "╔", "╔═", "║ " }, { "╗", "╗ ", "║ " },
        { "╚", "╚═", "  " }, { "╝", "╝ ", "  " },
    };
    *kind = 0;
    for (size_t i = 0; i < sizeof box / sizeof box[0]; i++)
        if (strcmp(ch, box[i].ch) == 0) { *top = box[i].top; *bot = box[i].bot; return; }
    if (!strcmp(ch, "█") || !strcmp(ch, "░") || !strcmp(ch, "▒") || !strcmp(ch, "▓") || !strcmp(ch, "♠")) { *kind = 1; return; }  /* repeat it 2x2 (♠ = trees, bombs) */
    if (!strcmp(ch, "▀")) { *kind = 2; return; }      /* top half: colour on top, background below */
    if (!strcmp(ch, "▄")) { *kind = 3; return; }
    if (!strcmp(ch, "▌")) { *kind = 4; return; }
    if (!strcmp(ch, "▐")) { *kind = 5; return; }
    *kind = 6;                                        /* a letter: the letter, then a space */
}

static void sgr(char *o, int fg, int bg, int attr) {
    sprintf(o, "\033[0;%d;%d%s%s%s%sm", fg, bg, attr & 1 ? ";1" : "", attr & 2 ? ";4" : "",
            attr & 4 ? ";5" : "", attr & 8 ? ";7" : "");
}

/* show vscr[][] on the real screen (only what changed) */
static void present(void) {
    vt_parse(vbuf, vlen);
    vlen = 0;
    struct winsize ws;
    int rows = 24, cols = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col) { rows = ws.ws_row; cols = ws.ws_col; }
    zoom_load();
    int s = zoom_on && cols >= VW * 2 && rows >= VH * 2 ? 2 : 1;
    int ox = (cols - VW * s) / 2, oy = (rows - VH * s) / 2;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    int full = s != last_s || ox != last_ox || oy != last_oy;
    last_s = s; last_ox = ox; last_oy = oy;
    static char *o;
    static size_t ocap;
    size_t olen = 0;
#define OUT(str) do { size_t l_ = strlen(str); if (olen + l_ + 1 > ocap) { ocap = (olen + l_ + 1) * 2 + 4096; o = realloc(o, ocap); } memcpy(o + olen, str, l_); olen += l_; } while (0)
    if (full) OUT("\033[0m\033[2J");
    char tmp[96], code[64];
    for (int r = 0; r < VH; r++) {
        /* did anything in this row change? */
        int changed = full;
        for (int c = 0; c < VW; c++) {
            struct vcell *x = &vscr[r][c], *y = &shown[r][c];
            if (!x->ch[0]) strcpy(x->ch, " ");
            if (strcmp(x->ch, y->ch) || x->fg != y->fg || x->bg != y->bg || x->attr != y->attr) { changed = 1; *y = *x; }
        }
        if (!changed) continue;
        if (s == 1) {                                   /* normal size: the row as it is */
            sprintf(tmp, "\033[%d;%dH", oy + r + 1, ox + 1); OUT(tmp);
            for (int c = 0; c < VW; c++) {
                struct vcell *x = &vscr[r][c];
                sgr(code, x->fg, x->bg, x->attr); OUT(code); OUT(x->ch);
            }
            continue;
        }
        /* double size. Which cells are text? Letters, and single spaces between them.
           Text is NOT made bigger: a word is written normally where it starts,
           so it covers less space. (2 or more spaces in a row count as empty space.) */
        int text[VW], kinds[VW];
        const char *tops[VW], *bots[VW];
        for (int c = 0; c < VW; c++) big_glyph(vscr[r][c].ch, &tops[c], &bots[c], &kinds[c]);
        for (int c = 0; c < VW; c++) {
            int sp = !strcmp(vscr[r][c].ch, " ");
            if (kinds[c] != 6) text[c] = 0;
            else if (!sp) text[c] = 1;
            else text[c] = c > 0 && c < VW - 1 && kinds[c - 1] == 6 && kinds[c + 1] == 6 &&
                           strcmp(vscr[r][c - 1].ch, " ") && strcmp(vscr[r][c + 1].ch, " ");
        }
        for (int k = 0; k < 2; k++) {
            sprintf(tmp, "\033[%d;%dH", oy + r * 2 + k + 1, ox + 1); OUT(tmp);
            for (int c = 0; c < VW; ) {
                struct vcell *x = &vscr[r][c];
                if (text[c]) {                          /* a word (or a few): find where it ends */
                    int e = c;
                    while (e < VW && text[e]) e++;
                    for (int i = c; i < e; i++) {       /* top line: the letters, then the rest blank */
                        sgr(code, vscr[r][i].fg, vscr[r][i].bg, vscr[r][i].attr); OUT(code);
                        OUT(k ? " " : vscr[r][i].ch);
                    }
                    for (int i = c; i < e; i++) {       /* fill the other half, keeping each cell's background */
                        sgr(code, vscr[r][i].fg, vscr[r][i].bg, vscr[r][i].attr & 8); OUT(code); OUT(" ");
                    }
                    c = e;
                    continue;
                }
                int bgfg = x->bg == 49 ? 39 : x->bg - 10;  /* the background colour, used as a text colour */
                switch (kinds[c]) {
                case 0: sgr(code, x->fg, x->bg, x->attr); OUT(code); OUT(k ? bots[c] : tops[c]); break;
                case 1: sgr(code, x->fg, x->bg, x->attr); OUT(code); OUT(x->ch); OUT(x->ch); break;
                case 2: sgr(code, k ? bgfg : x->fg, x->bg, x->attr & ~8); OUT(code); OUT(k ? "  " : "██"); break;
                case 3: sgr(code, k ? x->fg : bgfg, x->bg, x->attr & ~8); OUT(code); OUT(k ? "██" : "  "); break;
                case 4: sgr(code, x->fg, x->bg, x->attr & ~8); OUT(code); OUT("█ "); break;
                case 5: sgr(code, x->fg, x->bg, x->attr & ~8); OUT(code); OUT(" █"); break;
                default:                                /* a lonely space: just empty */
                    sgr(code, x->fg, x->bg, x->attr & 8); OUT(code); OUT("  ");
                }
                c++;
            }
        }
    }
    OUT("\033[0m");
#undef OUT
    raw_write(o, olen);
}

static int vt_fflush(FILE *f) {
    if (f == stdout && vt_on) { present(); return 0; }
    return fflush(f);
}

/* from here on, printf and fflush in this file are the ones above */
#define printf(...) vt_printf(__VA_ARGS__)
#define fflush(f) vt_fflush(f)

/* ================= terminal helpers ================= */
static struct termios term_old;
static int term_raw = 0;
static int OX = 0, OY = 0;        /* where the 80x24 play area starts (0 = top left) */

static void term_end(void) {
    music_stop();                                   /* no music after the games */
    music_bg_hold(0);                               /* bobmusic's music can go on again */
    if (!term_raw) return;
    vt_on = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &term_old);
    raw_write("\033[?1000l\033[?1006l", 16);      /* mouse off again */
    raw_write("\033[0m\033[?25h\033[2J\033[H", 17);
    term_raw = 0;
}

static void term_start(void) {
    struct termios raw;
    tcgetattr(STDIN_FILENO, &term_old);
    raw = term_old;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);   /* keys arrive at once; Ctrl+C is key 3 */
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    term_raw = 1;
    raw_write("\033[2J\033[?25l", 10);            /* clear, hide the cursor */
    raw_write("\033[?1000h\033[?1006h", 16);      /* the mouse: clicks and the wheel (see wait_key) */
    vt_on = 1;                                      /* from now on: through the virtual screen */
    music_bg_hold(1);                               /* pause bobmusic's music: the games have their own */
    last_s = 0;
}

/* Milliseconds since some fixed moment. Used for a steady game speed. */
static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Arrow keys get their own numbers, so 2 players can use W/S and the arrows */
#define KUP    1001
#define KDOWN  1002
#define KRIGHT 1003
#define KLEFT  1004
#define KCLICK 1005        /* a mouse click: where is in click_row, click_col (1-24, 1-80) */
static int click_row, click_col;

/* Most games don't care: W or arrow up both mean "up" */
static int is_up(int k)    { return k == 'w' || k == KUP; }
static int is_down(int k)  { return k == 's' || k == KDOWN; }
static int is_left(int k)  { return k == 'a' || k == KLEFT; }
static int is_right(int k) { return k == 'd' || k == KRIGHT; }
static int is_enter(int k) { return k == '\r' || k == '\n' || k == ' '; }
static int is_quit(int k)  { return k == 'q' || k == 3; }        /* 3 = Ctrl+C */

/* Wait up to ms for a key. Returns the key (lower case), or 0 if none.
   Arrow keys (ESC [ A..D) come back as KUP KDOWN KRIGHT KLEFT. ESC alone = 27. */
static int keep_case = 0;          /* 1 while typing text (the chat): don't make keys lower case */
static int talk_on = 0;            /* 1 while BoB's words are still appearing (see talk_start) */
static void talk_tick(void);
static int wait_key(int ms) {
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
    fflush(stdout);
    if (ms < 0) ms = 0;
    /* Wait for a key. While BoB is talking we wake up every 25 ms to show
       his next letters, so the game never stops for it. */
    long end = now_ms() + ms;
    while (1) {
        long left = end - now_ms();
        if (left < 0) left = 0;
        int slice = talk_on && left > 25 ? 25 : (int)left;
        if (poll(&p, 1, slice) > 0) break;            /* a key is there */
        if (talk_on) { talk_tick(); fflush(stdout); }
        if (now_ms() >= end) return 0;                /* time's up, no key */
    }
    unsigned char c;
    if (read(STDIN_FILENO, &c, 1) != 1) return 'q';
    if ((c == 'm' || c == 'M') && !keep_case && vt_on && music_now) {   /* M: music off/on (while a song is on) */
        music_toggle();
        return 0;
    }
    if ((c == 'v' || c == 'V') && !keep_case && vt_on) {   /* V: sounds off/on (not while typing) */
        if (snd_on_now < 0) snd_on_now = snd_is_on();
        snd_set_on(!snd_on_now);
        snd("select");                              /* you only hear it when it's on now */
        return 0;                                   /* the game doesn't see the key */
    }
    if ((c == 'z' || c == 'Z') && !keep_case && vt_on) {   /* Z: big size off/on (not while typing) */
        zoom_load();
        zoom_on = !zoom_on;
        zoom_save();
        present();                                  /* redraw right away at the new size */
        return 0;                                   /* the game doesn't see the key */
    }
    if (c != 27) return keep_case ? c : tolower(c);
    unsigned char s[2];
    if (poll(&p, 1, 30) <= 0 || read(STDIN_FILENO, &s[0], 1) != 1) return 27;
    if (poll(&p, 1, 30) <= 0 || read(STDIN_FILENO, &s[1], 1) != 1) return 27;
    if (s[0] == '[' && s[1] == '<') {               /* the mouse: ESC [ < button ; col ; row M */
        char m[24];
        int n = 0;
        while (n < 23 && poll(&p, 1, 30) > 0 && read(STDIN_FILENO, &m[n], 1) == 1) {
            n++;
            if (m[n - 1] == 'M' || m[n - 1] == 'm') break;
        }
        m[n] = '\0';
        int b, x, y;
        if (keep_case || sscanf(m, "%d;%d;%d", &b, &x, &y) != 3 || m[n - 1] != 'M') return 0;
        if (b & 64) return (b & 1) ? KDOWN : KUP;     /* the wheel = the arrows */
        if (b != 0) return 0;                       /* (only the left button clicks) */
        /* the screen may show the games centred and double size (present()):
           turn the screen's column and row back into the game's 80x24 ones */
        int sc = last_s ? last_s : 1;
        click_col = (x - 1 - (last_ox > 0 ? last_ox : 0)) / sc + 1;
        click_row = (y - 1 - (last_oy > 0 ? last_oy : 0)) / sc + 1;
        return KCLICK;
    }
    if (s[0] == '[' || s[0] == 'O') {
        if (s[1] == 'A') return KUP;
        if (s[1] == 'B') return KDOWN;
        if (s[1] == 'C') return KRIGHT;
        if (s[1] == 'D') return KLEFT;
    }
    return 27;
}

/* Wait ms milliseconds, throwing away any keys pressed meanwhile */
static void pause_ms(int ms) {
    long end = now_ms() + ms;
    while (now_ms() < end) wait_key(end - now_ms());
}

/* Forget keys that were pressed but not read yet */
static void flush_keys(void) {
    while (wait_key(0)) { }
}

/* Is the window big enough (80x24)? (present() centres the games and makes
   them bigger on big screens, so the games themselves always use 1,1 - 80,24.) */
static int fit_screen(void) {
    struct winsize ws;
    OX = OY = 0;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 || ws.ws_col == 0) return 1;  /* unknown */
    return ws.ws_col >= 80 && ws.ws_row >= 24;
}

/* Ask for a bigger window until it fits. Returns 0 if the player gave up (Q). */
static int need_big_screen(void) {
    while (!fit_screen()) {
        struct winsize ws;
        ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws);
        char m[200];
        int n = snprintf(m, sizeof m, "\033[0m\033[2J\033[H\033[1;33mPlease make the window bigger.\033[0m\r\n"
                         "The games need 80 x 24, this window is %d x %d.\r\n(Q to go back)", ws.ws_col, ws.ws_row);
        raw_write(m, n);                            /* straight to the screen (not the 80x24 copy) */
        last_s = 0;                                 /* when it fits again: draw everything */
        int k = wait_key(500);
        if (is_quit(k) || k == 27) return 0;
    }
    return 1;
}

/* ================= drawing helpers ================= */
/* Move to (row, col) of the 80x24 play area. Rows and columns start at 1. */
static void at(int row, int col) {
    printf("\033[%d;%dH", row + OY, col + OX);
}

/* Print text at (row, col) in an ANSI colour (31 red, 92 bright green, ...). */
static void put(int row, int col, int color, const char *text) {
    at(row, col);
    printf("\033[%dm%s\033[0m", color, text);
}

/* Make a text like printf does. There are 4 buffers, so up to 4 can be in
   use at once, e.g.  put(1, 1, 92, fmt("level %d", n)); */
static const char *fmt(const char *f, ...) {
    static char buf[4][160];
    static int next = 0;
    char *b = buf[next];
    next = (next + 1) % 4;
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof buf[0], f, ap);
    va_end(ap);
    return b;
}

/* How many columns a text takes on screen (a letter like ♥ is 3 bytes but 1 column) */
static int text_cols(const char *s) {
    int n = 0;
    for (; *s; s++) {
        if (*s == '\033') {                      /* skip colour codes */
            while (*s && *s != 'm') s++;
            if (!*s) break;
            continue;
        }
        if ((*s & 0xC0) != 0x80) n++;
    }
    return n;
}

/* Print text in the middle of columns col .. col+w-1 */
static void center(int row, int col, int w, int color, const char *text) {
    int x = col + (w - text_cols(text)) / 2;
    put(row, x < col ? col : x, color, text);
}

/* Fill an area with spaces */
static void blank(int row, int col, int w, int h) {
    for (int i = 0; i < h; i++) {
        at(row + i, col);
        printf("\033[0m%*s", w, "");
    }
}

static void talk_quiet(void);
static void clear_screen(void) {
    talk_on = 0;                                   /* BoB's bubble isn't on the new screen */
    talk_quiet();
    printf("\033[0m\033[2J");
}

/* A box with double lines. The inside is rows row+1 .. row+h and
   columns col+1 .. col+w. The title (if any) sits in the top line. */
static void box(int row, int col, int w, int h, int color, const char *title) {
    at(row, col);
    printf("\033[%dm╔", color);
    for (int i = 0; i < w; i++) printf("═");
    printf("╗");
    for (int i = 0; i < h; i++) {
        at(row + 1 + i, col);     printf("║");
        at(row + 1 + i, col + w + 1); printf("║");
    }
    at(row + h + 1, col);
    printf("╚");
    for (int i = 0; i < w; i++) printf("═");
    printf("╝\033[0m");
    if (title) {
        at(row, col + 2);
        printf("\033[1;%dm %s \033[0m", color, title);
    }
}

/* The same with thin lines (used for BoB's speech bubbles) */
static void box_thin(int row, int col, int w, int h, int color) {
    at(row, col);
    printf("\033[%dm┌", color);
    for (int i = 0; i < w; i++) printf("─");
    printf("┐");
    for (int i = 0; i < h; i++) {
        at(row + 1 + i, col);     printf("│");
        at(row + 1 + i, col + w + 1); printf("│");
    }
    at(row + h + 1, col);
    printf("└");
    for (int i = 0; i < w; i++) printf("─");
    printf("┘\033[0m");
}

/* The top line of a game: its name, and the keys everyone needs */
static void title_bar(const char *name, int color) {
    blank(1, 1, 80, 1);
    at(1, 2);
    printf("\033[1;%dm%s\033[0;90m  ·  BoB's games\033[0m", color, name);
    put(1, 64, 90, "P pause  Q quit");
}

/* n hearts: ♥♥♥ */
static const char *hearts(int n) {
    static char buf[64];
    buf[0] = '\0';
    for (int i = 0; i < n && i < 9; i++) strcat(buf, "♥");
    if (n == 0) strcpy(buf, "-");
    return buf;
}

/* A progress bar like ████░░ (have of need, w blocks wide) */
static const char *bar(int have, int need, int w) {
    static char buf[128];
    buf[0] = '\0';
    int full = need > 0 ? have * w / need : 0;
    for (int i = 0; i < w; i++) strcat(buf, i < full ? "█" : "░");
    return buf;
}

/* A random line from a list:  PICK(list) */
#define PICK(list) (list[rand() % (int)(sizeof list / sizeof list[0])])

/* ================= big letters ================= */
/* Each letter is 3x5 "pixels". scale 1 = 3 columns x 3 rows (half blocks),
   scale 2 = 6 columns x 5 rows (full blocks). Used for banners and scores. */
struct glyph { char c; const char *row[5]; };
static const struct glyph FONT[] = {
    { ' ', { "...", "...", "...", "...", "..." } },
    { '0', { "###", "#.#", "#.#", "#.#", "###" } },
    { '1', { ".#.", "##.", ".#.", ".#.", "###" } },
    { '2', { "###", "..#", "###", "#..", "###" } },
    { '3', { "###", "..#", ".##", "..#", "###" } },
    { '4', { "#.#", "#.#", "###", "..#", "..#" } },
    { '5', { "###", "#..", "###", "..#", "###" } },
    { '6', { "###", "#..", "###", "#.#", "###" } },
    { '7', { "###", "..#", "..#", ".#.", ".#." } },
    { '8', { "###", "#.#", "###", "#.#", "###" } },
    { '9', { "###", "#.#", "###", "..#", "###" } },
    { 'A', { "###", "#.#", "###", "#.#", "#.#" } },
    { 'B', { "##.", "#.#", "##.", "#.#", "##." } },
    { 'C', { "###", "#..", "#..", "#..", "###" } },
    { 'D', { "##.", "#.#", "#.#", "#.#", "##." } },
    { 'E', { "###", "#..", "##.", "#..", "###" } },
    { 'F', { "###", "#..", "##.", "#..", "#.." } },
    { 'G', { "###", "#..", "#.#", "#.#", "###" } },
    { 'H', { "#.#", "#.#", "###", "#.#", "#.#" } },
    { 'I', { "###", ".#.", ".#.", ".#.", "###" } },
    { 'J', { "..#", "..#", "..#", "#.#", "###" } },
    { 'K', { "#.#", "#.#", "##.", "#.#", "#.#" } },
    { 'L', { "#..", "#..", "#..", "#..", "###" } },
    { 'M', { "#.#", "###", "###", "#.#", "#.#" } },
    { 'N', { "##.", "#.#", "#.#", "#.#", "#.#" } },
    { 'O', { ".#.", "#.#", "#.#", "#.#", ".#." } },
    { 'P', { "###", "#.#", "###", "#..", "#.." } },
    { 'Q', { "###", "#.#", "#.#", "###", "..#" } },
    { 'R', { "###", "#.#", "##.", "#.#", "#.#" } },
    { 'S', { "###", "#..", "###", "..#", "###" } },
    { 'T', { "###", ".#.", ".#.", ".#.", ".#." } },
    { 'U', { "#.#", "#.#", "#.#", "#.#", "###" } },
    { 'V', { "#.#", "#.#", "#.#", "#.#", ".#." } },
    { 'W', { "#.#", "#.#", "###", "###", "#.#" } },
    { 'X', { "#.#", "#.#", ".#.", "#.#", "#.#" } },
    { 'Y', { "#.#", "#.#", ".#.", ".#.", ".#." } },
    { 'Z', { "###", "..#", ".#.", "#..", "###" } },
    { '!', { ".#.", ".#.", ".#.", "...", ".#." } },
    { '?', { "###", "..#", ".##", "...", ".#." } },
    { ':', { "...", ".#.", "...", ".#.", "..." } },
    { '-', { "...", "...", "###", "...", "..." } },
};

static const char *const *glyph(char c) {
    c = toupper((unsigned char)c);
    for (size_t i = 0; i < sizeof FONT / sizeof FONT[0]; i++)
        if (FONT[i].c == c) return FONT[i].row;
    return FONT[0].row;                           /* unknown: a space */
}

/* How wide (in columns) a text is in big letters */
static int big_width(const char *s, int scale) {
    int n = strlen(s);
    return scale == 2 ? n * 8 - 2 : n * 4 - 1;
}

/* Write s in big letters. colors: one colour per pixel row (5 of them),
   so a banner can fade from one colour to another. */
static void big_text(int row, int col, const char *s, int scale, const int *colors) {
    int n = strlen(s);
    if (scale == 2) {
        for (int y = 0; y < 5; y++) {
            at(row + y, col);
            printf("\033[%dm", colors[y]);
            for (int i = 0; i < n; i++) {
                const char *const *g = glyph(s[i]);
                for (int x = 0; x < 3; x++) printf(g[y][x] == '#' ? "██" : "  ");
                if (i < n - 1) printf("  ");
            }
            printf("\033[0m");
        }
    } else {
        for (int y = 0; y < 3; y++) {             /* each row shows 2 pixel rows */
            at(row + y, col);
            printf("\033[%dm", colors[y * 2]);
            for (int i = 0; i < n; i++) {
                const char *const *g = glyph(s[i]);
                for (int x = 0; x < 3; x++) {
                    int top = g[2 * y][x] == '#';
                    int bot = 2 * y + 1 < 5 && g[2 * y + 1][x] == '#';
                    printf(top && bot ? "█" : top ? "▀" : bot ? "▄" : " ");
                }
                if (i < n - 1) printf(" ");
            }
            printf("\033[0m");
        }
    }
}

/* colour fades for big letters (top to bottom) */
static const int FIRE[5]  = { 93, 93, 33, 91, 31 };
static const int GRASS[5] = { 97, 92, 92, 32, 32 };
static const int GOLD[5]  = { 97, 93, 93, 33, 33 };
static const int SKY[5]   = { 97, 96, 96, 36, 34 };

/* "3, 2, 1, GO!" in big letters around column mid. The game redraws after. */
static void countdown(int row, int mid) {
    static const char *const word[4] = { "3", "2", "1", "GO!" };
    for (int i = 0; i < 4; i++) {
        int w = big_width(word[i], 2);
        big_text(row, mid - w / 2, word[i], 2, i < 3 ? GOLD : GRASS);
        snd(i < 3 ? "tick" : "go");
        pause_ms(i < 3 ? 450 : 350);
        blank(row, mid - w / 2, w, 5);
    }
    flush_keys();
}

/* ================= BoB ================= */
/* A small BoB (16x16 pixels = 16 columns x 8 rows), drawn like the big
   one in face.h: G green, K black, . nothing. */
enum mood { HAPPY, SAD, SMUG, MAD };     /* SMUG = angry-happy, MAD = angry-sad */

static const char *const BOB_ART[4][16] = {
    [HAPPY] = {
        ".KKKKKKKKKKKKKK.", "KGGGGGGGGGGGGGGK", "KGKKGGGGGGGGGGGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
        "KGKGGGGGGGGGGKGK", "KGGKKKKKKKKKKGGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    [SAD] = {
        ".KKKKKKKKKKKKKK.", "KGGGGGGGGGGGGGGK", "KGKKGGGGGGGGGGGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
        "KGGKKKKKKKKKKGGK", "KGKGGGGGGGGGGKGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    [SMUG] = {
        ".KKKKKKKKKKKKKK.", "KGGGKGGGGGGKGGGK", "KGKKGKGGGGKGGGGK", "KGKKGGKGGKGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
        "KGKGGGGGGGGGGKGK", "KGGKKKKKKKKKKGGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
    [MAD] = {
        ".KKKKKKKKKKKKKK.", "KGGGKGGGGGGKGGGK", "KGKKGKGGGGKGGGGK", "KGKKGGKGGKGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
        "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
        "KGGKKKKKKKKKKGGK", "KGKGGGGGGGGGGKGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." },
};

/* Each screen row shows 2 pixel rows with the half block ▀:
   its top half has the text colour, its bottom half the background colour. */
static void draw_bob(int row, int col, enum mood m) {
    for (int r = 0; r < 8; r++) {
        at(row + r, col);
        for (int x = 0; x < 16; x++) {
            char top = BOB_ART[m][2 * r][x], bot = BOB_ART[m][2 * r + 1][x];
            int fg = top == 'G' ? 32 : 30, bg = bot == 'G' ? 42 : bot == 'K' ? 40 : 49;
            if (top == '.' && bot == '.') printf("\033[0m ");
            else if (top == '.') printf("\033[0;%dm▄", bot == 'G' ? 32 : 30);
            else printf("\033[%d;%dm▀", fg, bg);
        }
        printf("\033[0m");
    }
}

/* How many bytes of p fit in one line of w columns? It cuts at the last
   space that fits (or at a newline). Letters like ñ are 2 bytes, 1 column. */
static int wrap_line(const char *p, int w, int *cols_out) {
    int bytes = 0, cols = 0, last_space = -1, cols_at_space = 0;
    while (p[bytes] && p[bytes] != '\n') {
        if (((unsigned char)p[bytes] & 0xC0) != 0x80) {     /* the start of a letter */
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

/* A speech bubble: a thin box with the text wrapped inside (w wide, lines high) */
/* the text inside a bubble, but only its first `upto` bytes (the rest stays
   blank). The lines are worked out for the whole text, so words don't jump. */
static void bubble_text(int row, int col, int w, int lines, const char *text, int upto) {
    const char *p = text;
    for (int li = 0; li < lines; li++) {
        while (*p == ' ' || *p == '\n') p++;
        int cols, n = wrap_line(p, w, &cols);
        int off = p - text, show = upto - off;
        if (show > n) show = n;
        if (show < 0) show = 0;
        int shown_cols = 0;                          /* how wide the shown part is */
        for (int i = 0; i < show; i++) if (((unsigned char)p[i] & 0xC0) != 0x80) shown_cols++;
        at(row + 1 + li, col + 1);
        printf("\033[97m%.*s%*s\033[0m", show, p, w - shown_cols, "");
        p += n;
    }
}

static void bubble(int row, int col, int w, int lines, const char *text) {
    box_thin(row, col, w, lines, 37);
    bubble_text(row, col, w, lines, text, (int)strlen(text));
}

/* ---------- BoB talking: the letters appear one by one, with his voice ----------
   talk_start() begins; wait_key() calls talk_tick() while the game waits for
   keys, so the game goes on meanwhile. A new talk_start() or a new screen
   stops the old one. */
static struct {
    int row, col, w, lines;                      /* where the bubble is */
    char text[800];
    int len, shown;                              /* bytes in all, bytes shown */
    int step;                                    /* ms per letter */
    long next;                                   /* when the next letter comes */
    const char *voice;                           /* "happy", "sad", "smug" or "mad" */
    pid_t sound;                                 /* his voice (one sound for the sentence) */
} talk;

/* stop BoB's voice (a new sentence, a key, a new screen) */
static void talk_quiet(void) {
    snd_stop(talk.sound);
    talk.sound = 0;
}

static void talk_start(int row, int col, int w, int lines, const char *text, const char *voice) {
    talk.row = row; talk.col = col; talk.w = w; talk.lines = lines;
    snprintf(talk.text, sizeof talk.text, "%s", text);
    talk.len = strlen(talk.text);
    talk.shown = 0;
    talk.step = talk.len ? 1500 / talk.len : 25;   /* long texts go faster: about 1.5 s */
    if (talk.step > 28) talk.step = 28;
    if (talk.step < 8) talk.step = 8;
    talk.next = now_ms();
    talk.voice = voice;
    talk_on = 1;
    /* his voice: one sound for the whole sentence, as long as the letters take
       (that's one player, not one per letter: smoother next to the music) */
    talk_quiet();                                  /* cut off the last sentence */
    long ms = 0;
    for (int i = 0; i < talk.len; i++) {
        char c = talk.text[i];
        if (((unsigned char)c & 0xC0) == 0x80) continue;          /* (inside a letter) */
        ms += talk.step;
        if (c == '.' || c == '!' || c == '?') ms += talk.step * 4;
        else if (c == ',') ms += talk.step * 2;
    }
    if (voice) {                                   /* (no voice: the words appear quietly) */
        struct snd_note n[200];
        snd_talk_notes(voice, (int)ms, n);
        talk.sound = snd_start_stoppable(n);
    }
    bubble_text(row, col, w, lines, talk.text, 0);
}

static void talk_tick(void) {
    long now = now_ms();
    if (!talk_on || now < talk.next) return;
    while (talk.shown < talk.len && now >= talk.next) {
        char c = talk.text[talk.shown];
        do talk.shown++;                           /* one whole letter (UTF-8: 1-4 bytes) */
        while (talk.shown < talk.len && ((unsigned char)talk.text[talk.shown] & 0xC0) == 0x80);
        talk.next += talk.step;
        if (c == '.' || c == '!' || c == '?') talk.next += talk.step * 4;   /* a little stop */
        else if (c == ',') talk.next += talk.step * 2;
    }
    bubble_text(talk.row, talk.col, talk.w, talk.lines, talk.text, talk.shown);
    if (talk.shown >= talk.len) talk_on = 0;
}

/* show all of it now (a key was pressed) */
static void talk_finish(void) {
    if (!talk_on) return;
    talk_quiet();
    talk.shown = talk.len;
    bubble_text(talk.row, talk.col, talk.w, talk.lines, talk.text, talk.len);
    talk_on = 0;
}

/* ================= the panel (right side of every game) ================= */
#define PCOL 49              /* the panel starts at this column (31 wide) */

/* BoB's face at the top of the panel, and what he says under it */
static void panel_say(enum mood m, const char *text) {
    /* BoB talks: his words appear letter by letter, with his voice for this mood */
    static const char *const voice[4] = { "happy", "sad", "smug", "mad" };
    draw_bob(2, PCOL, m);
    box_thin(10, PCOL, 29, 3, 37);
    put(10, PCOL + 7, 37, "┴");                    /* the bubble's tail, up to BoB */
    talk_start(10, PCOL, 29, 3, text, voice[m]);
}

/* Up to 4 numbers next to BoB's face (i = 0..3): a grey label, a bold value */
static void panel_stat(int i, const char *label, int color, const char *value) {
    int row = 2 + i * 2, col = PCOL + 18;
    blank(row, col, 13, 2);
    put(row, col, 90, label);
    at(row + 1, col);
    printf("\033[1;%dm%s\033[0m", color, value);
}

/* The keys, at the bottom of the panel. lines ends with NULL. */
static void panel_help(const char *const *lines) {
    for (int i = 0; lines[i] && i < 7; i++) {
        blank(16 + i, PCOL, 31, 1);
        put(16 + i, PCOL, 90, lines[i]);
    }
}

/* ================= best scores ================= */
/* A small text file:  "snake 230", "mines-easy 42", ... one per line */
#define MAXBEST 40
static char best_key[MAXBEST][24];
static long best_val[MAXBEST];
static int nbest = -1;                             /* -1 = not loaded yet */

static const char *best_path(int make_dirs) {
    static char path[600];
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/root";
    if (make_dirs) {                               /* like mkdir -p */
        mkdir(fmt("%s/.local", home), 0755);
        mkdir(fmt("%s/.local/share", home), 0755);
        mkdir(fmt("%s/.local/share/bobos", home), 0755);
    }
    snprintf(path, sizeof path, "%s/.local/share/bobos/games-best", home);
    return path;
}

static void best_load(void) {
    if (nbest >= 0) return;
    nbest = 0;
    FILE *f = fopen(best_path(0), "r");
    if (!f) return;
    while (nbest < MAXBEST && fscanf(f, "%23s %ld", best_key[nbest], &best_val[nbest]) == 2)
        nbest++;
    fclose(f);
}

/* The best score for key, or 0 if there is none yet (then *found = 0) */
static long best_get(const char *key, int *found) {
    best_load();
    for (int i = 0; i < nbest; i++)
        if (strcmp(best_key[i], key) == 0) { if (found) *found = 1; return best_val[i]; }
    if (found) *found = 0;
    return 0;
}

static void best_set(const char *key, long v) {
    best_load();
    int i = 0;
    while (i < nbest && strcmp(best_key[i], key) != 0) i++;
    if (i == nbest) {
        if (nbest == MAXBEST) return;
        snprintf(best_key[i], sizeof best_key[i], "%s", key);
        nbest++;
    }
    best_val[i] = v;
    FILE *f = fopen(best_path(1), "w");
    if (!f) return;
    for (int j = 0; j < nbest; j++) fprintf(f, "%s %ld\n", best_key[j], best_val[j]);
    fclose(f);
}

/* 83 seconds -> "1:23" */
/* The player's name, set with "ask name Timo" (saved in ~/.local/share/bobos/name).
   "" if there is none. */
static const char *player_name(void) {
    static char name[64];
    const char *home = getenv("HOME");
    name[0] = '\0';
    char path[600];
    snprintf(path, sizeof path, "%s/.local/share/bobos/name", home && *home ? home : "/root");
    FILE *f = fopen(path, "r");
    if (!f) return name;
    if (!fgets(name, sizeof name, f)) name[0] = '\0';
    fclose(f);
    name[strcspn(name, "\r\n")] = '\0';
    return name;
}

/* The player in sentences for BoB's AI: "Timo (the player)", or "The player". */
static const char *who_player(void) {
    static char out[100];
    const char *name = player_name();
    if (*name) snprintf(out, sizeof out, "%s (the player)", name);
    else snprintf(out, sizeof out, "The player");
    return out;
}

/* The player's name on the screen (scoreboards): at most 8 letters,
   or `none` (like "YOU") if no name is set. */
static const char *you_label(const char *none) {
    static char out[64];
    const char *name = player_name();
    if (!*name) return none;
    snprintf(out, sizeof out, "%s", name);
    while (text_cols(out) > 8) {                  /* too long: drop the last letter */
        size_t l = strlen(out);
        do l--; while (l > 0 && ((unsigned char)out[l] & 0xC0) == 0x80);
        out[l] = '\0';
    }
    return out;
}

/* The score in plain words for BoB's AI, e.g. "The player has 1 point. You (BoB) have
   3 points. You (BoB) are winning by 2" (without a "." at the end). Small AIs mix up "1 - 3", so we say
   exactly who has what and who is ahead. one/many: "point"/"points".
   fewer = 1: fewer is better (tries). */
static const char *score_words(int player, int bob, const char *one, const char *many, int fewer) {
    static char out[300];
    int lead = fewer ? bob - player : player - bob;         /* > 0: the player is ahead */
    const char *ahead = lead == 0 ? "It's a tie right now"
                      : lead > 0 ? "The player is winning"
                      : "You (BoB) are winning";
    char by[40] = "";
    if (lead) snprintf(by, sizeof by, " by %d", lead > 0 ? lead : -lead);   /* (no "." at the end) */
    const char *name = player_name();
    if (lead > 0) ahead = *name ? fmt("%s is winning", name) : "The player is winning";
    snprintf(out, sizeof out, "%s has %d %s. You (BoB) have %d %s. %s%s",
             who_player(), player, player == 1 ? one : many, bob, bob == 1 ? one : many, ahead, by);
    return out;
}

static const char *mmss(long s) {
    return fmt("%ld:%02ld", s / 60, s % 60);
}

/* ================= chat with BoB (his AI) ================= */
/* BoB's brain is the same AI as the "ask" command (bobai.py, set up with
   "ask setup"). We write the chat to a small file, run a few lines of
   Python that send it to the AI, and read BoB's answer back.
   BoB knows which game you play (chat_game) and how it's going (chat_state). */
static const char *chat_game = "the games menu";
static char chat_state[700] = "";
#define CHAT_KEEP 40                               /* how many messages the chat box keeps (scroll with up/down)
                                                      (BoB remembers everything: bobai.py, memory) */
static int chat_forgot = 0;                        /* 1: his last answer was "I forgot it all" */
static char *chat_msg[CHAT_KEEP];
static int chat_from_bob[CHAT_KEEP], chat_n = 0;  /* 0 = you, 1 = BoB */
static int chat_skip[CHAT_KEEP];                  /* 1 = only shown, not sent to the AI (errors) */

static void set_chat_state(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    vsnprintf(chat_state, sizeof chat_state, f, ap);
    va_end(ap);
}

static void chat_remember(const char *text, int from_bob) {
    if (chat_n == CHAT_KEEP) {                     /* full: forget the oldest */
        free(chat_msg[0]);
        memmove(chat_msg, chat_msg + 1, sizeof chat_msg[0] * (CHAT_KEEP - 1));
        memmove(chat_from_bob, chat_from_bob + 1, sizeof chat_from_bob[0] * (CHAT_KEEP - 1));
        memmove(chat_skip, chat_skip + 1, sizeof chat_skip[0] * (CHAT_KEEP - 1));
        chat_n--;
    }
    chat_msg[chat_n] = strdup(text);
    chat_skip[chat_n] = 0;
    chat_from_bob[chat_n++] = from_bob;
}

/* write s as a JSON string ("..." with \" \\ \n escaped) */
static void json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if (*s == '\n') fputs("\\n", f);
        else if ((unsigned char)*s < 32) fputc(' ', f);
        else fputc(*s, f);
    }
    fputc('"', f);
}

/* Ask BoB's AI. The answer goes into out; returns 0 if something went wrong
   (then out says what). BoB starts his answer with his mood, e.g. [smug]. */
static int chat_ask(char *out, int size, enum mood *mood) {
    char path[64];
    snprintf(path, sizeof path, "/tmp/bobgames-chat-%d.json", (int)getpid());
    FILE *f = fopen(path, "w");
    if (!f) { snprintf(out, size, "I can't write my notes in /tmp!"); return 0; }
    /* the player's best scores, e.g. "snake 230, mines-easy 0:42 (time, lower is better)" */
    char bests[700] = "";
    best_load();
    for (int i = 0; i < nbest; i++) {
        int is_time = strncmp(best_key[i], "mines", 5) == 0;
        int lower = is_time || strncmp(best_key[i], "chess", 5) == 0 || strcmp(best_key[i], "guess") == 0;
        size_t l = strlen(bests);
        snprintf(bests + l, sizeof bests - l, "%s%s %s%s", i ? ", " : "", best_key[i],
                 is_time ? mmss(best_val[i]) : fmt("%ld", best_val[i]),
                 is_time ? " (time, lower is better)" : lower ? " (fewer is better)" : "");
    }
    char system[2600];
    snprintf(system, sizeof system,
             "You are BoB, the mascot of BoBOS: a friendly green pixel-art square with a big smile. "
             "You are inside BoB's games, chatting with the player. The game now: %s. What is happening: %s%s "
             "In games where you are the opponent you like friendly teasing, but you are always kind; "
             "in other games you cheer the player on. If they ask for help, give a short useful hint. "
             "Answer in 1 or 2 short sentences, plain text only (no Markdown, no emoji), in the same "
             "language the player writes in. Start every answer with your mood in brackets: "
             "[happy], [sad], [smug] or [mad], then the text. "
             "The player's best scores (records) in BoB's games: %s.",
             chat_game, chat_state[0] ? chat_state : "nothing yet",
             chat_state[0] && chat_state[strlen(chat_state) - 1] == '.' ? "" : ".",   /* no ".." */
             bests[0] ? bests : "none yet");
    fputs("{\"system\": ", f);
    json_str(f, system);
    /* Only your new message goes in the file: bobai.chat() adds BoB's memory
       (all your old chats, in ask and in the games) and saves the new ones. */
    const char *msg = chat_msg[chat_n - 1];
    fputs(", \"plain\": ", f);
    json_str(f, msg);                               /* what gets saved in his memory */
    fputs(", \"message\": ", f);
    if (chat_state[0]) {
        /* what's sent: the game info in front: small AIs (like llama3.2)
           look at the message much more than the rules */
        char *withinfo = malloc(strlen(chat_state) + strlen(msg) + 64);
        sprintf(withinfo, "[game right now: %s]\n%s", chat_state, msg);
        json_str(f, withinfo);
        free(withinfo);
    } else json_str(f, msg);
    fputs(", \"where\": ", f);
    json_str(f, chat_game);
    fputs("}\n", f);
    fclose(f);

    /* the Python part: load bobai from /usr/lib/bobos and ask. It goes in its
       own little file, so no quotes in it can confuse the shell. */
    const char *py =
        "import sys, json\n"
        "sys.path.insert(0, \"/usr/lib/bobos\")\n"
        "try:\n"
        "    import bobai\n"
        "except Exception:\n"
        "    print(\"ERROR: BoB AI is missing (bobai.py in /usr/lib/bobos)\"); sys.exit()\n"
        "d = json.load(open(sys.argv[1]))\n"
        "try:\n"
        /* + BoB's personality from bobai.py (CHARACTER), the same as in ask and askc */
        "    system = d[\"system\"] + getattr(bobai, \"CHARACTER\", \"\")\n"
        /* bobai.chat: with BoB's memory; FORGOT = you asked him to forget everything */
        "    answer, forgot = bobai.chat(d[\"plain\"], \"the games (\" + d[\"where\"] + \")\",\n"
        "                                sent=d[\"message\"], system=system, max_tokens=300)\n"
        "    print((\"FORGOT \" if forgot else \"\") + answer.replace(\"\\n\", \" \"))\n"
        "except Exception as e:\n"
        "    print(\"ERROR: \" + str(e))\n";
    char pypath[64], cmd[256];
    snprintf(pypath, sizeof pypath, "/tmp/bobgames-chat-%d.py", (int)getpid());
    FILE *pf = fopen(pypath, "w");
    if (pf) { fputs(py, pf); fclose(pf); }
    snprintf(cmd, sizeof cmd, "python3 %s %s 2>/dev/null </dev/null", pypath, path);
    FILE *p = popen(cmd, "r");
    out[0] = '\0';
    if (p) {
        if (!fgets(out, size, p)) out[0] = '\0';
        pclose(p);
    }
    remove(path);
    remove(pypath);
    out[strcspn(out, "\n")] = '\0';
    if (!out[0]) { snprintf(out, size, "Hmm, my brain is quiet. Is python3 installed?"); return 0; }
    if (strncmp(out, "ERROR: ", 7) == 0) {
        memmove(out, out + 7, strlen(out + 7) + 1);
        if (strstr(out, "turned off") || strstr(out, "set up") || strstr(out, "API key"))
            strncat(out, " Quit the game and type: ask setup", size - strlen(out) - 1);
        return 0;
    }
    chat_forgot = strncmp(out, "FORGOT ", 7) == 0;  /* he forgot everything (you asked him to) */
    if (chat_forgot) memmove(out, out + 7, strlen(out + 7) + 1);
    *mood = HAPPY;                                  /* read the [mood] at the start */
    static const char *const tag[4] = { "[happy]", "[sad]", "[smug]", "[mad]" };
    for (int i = 0; i < 4; i++)
        if (strncasecmp(out, tag[i], strlen(tag[i])) == 0) {
            *mood = (enum mood)i;
            memmove(out, out + strlen(tag[i]), strlen(out + strlen(tag[i])) + 1);
        }
    while (out[0] == ' ') memmove(out, out + 1, strlen(out));
    return 1;
}

/* draw the chat box over the left half of the screen.
   chat_reveal >= 0: BoB is still talking, show only that many bytes of his last answer */
static int chat_reveal = -1;
static int chat_scroll = 0;                        /* lines scrolled up (up/down arrows), 0 = the newest */
static void chat_draw(const char *typed) {
    box(3, 3, 42, 17, 92, "TALK TO BoB");
    blank(4, 4, 42, 17);
    /* wrap all the messages into lines, then show the last ones.
       Your lines start with your name (ask name Timo), or "you" if none is set. */
    char you[40];
    const char *name = player_name();
    snprintf(you, sizeof you, "%s: ", *name ? name : "you");
    while (text_cols(you) > 14) {                    /* very long name: shorten it */
        size_t l = strlen(you) - 2;                  /* drop the last letter before ": " */
        do l--; while (l > 0 && ((unsigned char)you[l] & 0xC0) == 0x80);
        strcpy(you + l, ": ");
    }
    static char line[1000][128];
    static int lcolor[1000];
    int n = 0;
    for (int i = 0; i < chat_n && n < 990; i++) {
        const char *p = chat_msg[i];
        int first = 1;
        const char *label = chat_from_bob[i] ? "BoB: " : you;
        int lw = text_cols(label);                   /* the label's width, for the lines after it */
        int limit = i == chat_n - 1 && chat_from_bob[i] && chat_reveal >= 0 ? chat_reveal : -1;
        const char *start = p;
        while (*p && n < 990) {
            int cols, b = wrap_line(p, 39 - lw, &cols);
            if (limit >= 0) {                        /* only what BoB has said so far */
                int off = p - start;
                if (off >= limit) break;
                if (off + b > limit) b = limit - off;
            }
            snprintf(line[n], sizeof line[0], "%-*s%.*s", first ? 0 : lw, first ? label : "", b, p);
            lcolor[n++] = chat_skip[i] && chat_from_bob[i] ? 91 : chat_from_bob[i] ? 92 : 96;
            p += b;
            while (*p == ' ') p++;
            first = 0;
        }
    }
    if (n == 0) {
        put(5, 6, 90, "Say something to BoB! For example:");
        put(7, 6, 37, "\"hi BoB!\"");
        put(8, 6, 37, "\"any tips for this game?\"");
        put(9, 6, 37, "\"you're going down!\"");
        put(11, 6, 90, "I remember our chats (here and in ask).");
        put(12, 6, 90, "/forget = I forget them all.");
    }
    /* 14 lines fit. chat_scroll says how far up you scrolled (up/down arrows). */
    int most = n > 14 ? n - 14 : 0;                 /* how far up you can scroll */
    if (chat_scroll > most) chat_scroll = most;
    if (chat_scroll < 0) chat_scroll = 0;
    int first = most - chat_scroll;
    for (int i = first; i < n && i < first + 14; i++) put(4 + i - first, 5, lcolor[i], line[i]);
    at(19, 4);
    printf("\033[90m");
    for (int i = 0; i < 42; i++) printf("─");
    printf("\033[0m");
    if (first > 0) put(3, 36, 93, " ↑ more ");                      /* more above */
    if (chat_scroll > 0) put(19, 36, 93, " ↓ more ");               /* more below */
    int tc = text_cols(typed);                     /* show the end of a long text */
    const char *t = typed;
    while (tc > 36) { t++; while (((unsigned char)*t & 0xC0) == 0x80) t++; tc--; }
    at(20, 5);
    printf("\033[1;97m> \033[0m%s\033[5;92m_\033[0m", t);
    put(21, 6, 92, " ENTER send · ↑↓ scroll · ESC back ");
}

/* empty the chat box (BoB forgot everything) */
static void chat_clear(void) {
    for (int i = 0; i < chat_n; i++) free(chat_msg[i]);
    chat_n = 0;
}

/* BoB's memory file (bobai.py writes it): "U/B <tab> where <tab> text" lines */
static const char *memory_file(void) {
    static char path[600];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%s/.local/share/bobos/bob-memory.txt", home && *home ? home : "/root");
    return path;
}

/* the first time you open the chat: show the last few things you said to
   each other (in ask or in the games), so you see that BoB remembers */
static void chat_load_memory(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    FILE *f = fopen(memory_file(), "r");
    if (!f) return;
    static char line[6][1200];                     /* the last 6 lines of the file */
    char buf[1200];
    int n = 0;
    while (fgets(buf, sizeof buf, f)) {
        if (strlen(buf) == sizeof buf - 1 && buf[sizeof buf - 2] != '\n') {   /* very long: skip the rest */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') { }
        }
        memmove(line[0], line[1], sizeof line[0] * 5);
        snprintf(line[5], sizeof line[5], "%s", buf);
        n++;
    }
    fclose(f);
    for (int i = n < 6 ? 6 - n : 0; i < 6; i++) {
        char *who = line[i], *tab1 = strchr(who, '\t'), *text = tab1 ? strchr(tab1 + 1, '\t') : NULL;
        if (!text) continue;
        text++;
        text[strcspn(text, "\r\n")] = '\0';
        for (char *p = text; *p; p++)                /* "\n" in the file = a new line: show a space */
            if (p[0] == '\\' && p[1] == 'n') { p[0] = ' '; memmove(p + 1, p + 2, strlen(p + 2) + 1); }
        chat_remember(text, who[0] == 'B');
    }
}

/* T: talk to BoB. The game redraws itself afterwards. */
static void bob_chat(void) {
    char typed[400] = "";
    int len = 0;
    flush_keys();
    chat_load_memory();
    while (1) {
        chat_draw(typed);
        keep_case = 1;                             /* "Hola BoB" stays "Hola BoB" */
        int k = wait_key(100000);
        keep_case = 0;
        if (k == 27 || k == 3) break;
        if (k == KUP) { chat_scroll += 2; continue; }          /* scroll up: older messages */
        if (k == KDOWN) { chat_scroll -= 2; continue; }        /* scroll down: newer */
        if ((k == '\r' || k == '\n') && len == 0) break;
        if (k == 127 || k == 8) {
            if (len > 0) { do len--; while (len > 0 && ((unsigned char)typed[len] & 0xC0) == 0x80); typed[len] = '\0'; }
            continue;
        }
        if (k >= 32 && k < 256 && k != 127 && k != '\r' && k != '\n' && len < (int)sizeof typed - 1) {
            typed[len++] = k;
            typed[len] = '\0';
            continue;
        }
        if (k != '\r' && k != '\n') continue;
        if (!strcmp(typed, "/forget")) {           /* BoB forgets everything you talked about */
            remove(memory_file());
            chat_clear();
            chat_remember("Okay... it's all gone! I forgot everything we talked about.", 1);
            panel_say(SAD, "Okay... it's all gone! I forgot everything we talked about.");
            typed[0] = '\0';
            len = 0;
            continue;
        }
        chat_remember(typed, 0);                   /* send it */
        chat_scroll = 0;                           /* back to the newest */
        typed[0] = '\0';
        len = 0;
        chat_draw("");
        put(20, 7, 92, "BoB is thinking...");
        panel_say(HAPPY, "Hmm, let me think...");
        fflush(stdout);
        char answer[700];
        enum mood m = HAPPY;
        if (chat_ask(answer, sizeof answer, &m)) {
            if (chat_forgot) chat_clear();         /* you asked him to forget: the box empties too */
            chat_remember(answer, 1);
            panel_say(m, answer);
            while (talk_on) {                      /* BoB talks; a key shows it all at once */
                chat_reveal = talk.shown;
                chat_draw("");
                if (wait_key(30)) talk_finish();
            }
            chat_reveal = -1;
        } else {                                   /* it didn't work: say why */
            panel_say(SAD, answer);
            chat_skip[chat_n - 1] = 1;             /* your message wasn't answered: don't send it again */
            chat_remember(answer, 1);
            chat_skip[chat_n - 1] = 1;
        }
        flush_keys();
    }
    blank(3, 3, 44, 19);
}

/* P (or ESC): a "paused" box. Returns 1 if the player wants to quit (Q).
   The game must redraw its field afterwards. */
static int paused(int row, int col) {
    music_stop();                                   /* quiet while paused */
    snd("pause");
    while (1) {
        box(row, col, 24, 3, 93, "PAUSED");
        put(row + 1, col + 2, 97, "P / SPACE   continue   ");
        put(row + 2, col + 2, 92, "T           talk to BoB");
        put(row + 3, col + 2, 90, "Q           quit       ");
        flush_keys();
        int k = wait_key(100000);
        if (k == 'p' || is_enter(k) || k == 27) { snd("pause"); music_resume(); return 0; }
        if (is_quit(k)) { snd("back"); return 1; }
        if (k == 't') bob_chat();
    }
}

/* ================= the game over screen ================= */
/* Every game fills one of these when it ends */
struct result {
    int quit;                 /* 1 = the player pressed Q: no game over screen */
    const char *title;        /* big words: "GAME OVER", "YOU WIN!" ... */
    int good;                 /* 1 = a happy ending (green), 0 = red */
    long score;               /* -1 = this ending has no score */
    const char *score_name;   /* "SCORE", "TIME", "TRIES" ... */
    const char *best_key;     /* where the best score is saved, e.g. "snake" */
    int lower_is_better;      /* e.g. time: fewer seconds is better */
    int time_format;          /* show the score as m:ss */
    char info[80];            /* one more line, e.g. "level 3   length 25" */
    enum mood mood;           /* BoB's face */
    char says[160];           /* what BoB says */
};

static const char *score_text(long v, int time_format) {
    return time_format ? mmss(v) : fmt("%ld", v);
}

/* Draws the game over screen. first = 1: with the title animation and the sound. */
static void draw_result(struct result *r, int record, int had, long best, int first) {
    fit_screen();
    clear_screen();
    /* the big title comes in one row at a time (the first time) */
    const int *colors = r->good ? GRASS : FIRE;
    if (first) snd(r->good ? "win" : "lose");    /* a happy tune, or a sad one */
    int scale = big_width(r->title, 2) <= 78 ? 2 : 1;
    int w = big_width(r->title, scale);
    int col = 1 + (80 - w) / 2;
    for (int y = 1; y <= 5; y++) {
        int fake[5];
        for (int i = 0; i < 5; i++) fake[i] = i < y ? colors[i] : 30;
        if (!first) break;
        big_text(2, col, r->title, scale, fake);
        pause_ms(60);
    }
    big_text(2, col, r->title, scale, colors);

    /* BoB and what he says */
    draw_bob(9, 12, r->mood);
    if (first) {                                 /* BoB says it letter by letter (see talk_start) */
        static const char *const voice[4] = { "happy", "sad", "smug", "mad" };
        box_thin(10, 32, 40, 3, 37);
        talk_start(10, 32, 40, 3, r->says, voice[r->mood]);
    } else bubble(10, 32, 40, 3, r->says);
    put(12, 29, 37, "───┤");

    /* the numbers */
    int bc = record ? 93 : r->good ? 92 : 91;
    box(18, 14, 52, 2, bc, record ? "♦ NEW RECORD! ♦" : "RESULT");
    if (r->score >= 0 && r->best_key) {
        const char *line = fmt("%s: %s      BEST: %s", r->score_name ? r->score_name : "SCORE",
                               score_text(r->score, r->time_format),
                               had ? score_text(best, r->time_format) : "-");
        center(19, 15, 52, record ? 93 : 97, line);
    }
    center(r->score >= 0 && r->best_key ? 20 : 19, 15, 52, 37, r->info);
    center(23, 1, 80, 90, "ENTER / R  play again     T  talk to BoB     Q  back");
}

/* Shows the result. Returns 1 if the player wants to play again. */
static int game_over(struct result *r) {
    music_stop();                                /* the win/lose tune instead */
    music_now = NULL;                            /* (and M is a normal key here) */
    int had = 0, record = 0;
    long best = 0;
    if (r->best_key && r->score >= 0) {
        best = best_get(r->best_key, &had);
        int better = r->lower_is_better ? r->score < best : r->score > best;
        if ((!had || better) && (r->score > 0 || r->lower_is_better)) {
            record = 1;
            best = r->score;
            had = 1;
            best_set(r->best_key, best);
        }
    }

    draw_result(r, record, had, best, 1);
    fflush(stdout);
    pause_ms(500);                               /* don't skip it by accident */
    flush_keys();
    while (1) {
        int k = wait_key(100000);
        if (k == 'r' || is_enter(k)) { snd("select"); return 1; }
        if (is_quit(k) || k == 'm' || k == 27) { snd("back"); return 0; }
        if (k == 't') {                              /* talk to BoB about the game you just played */
            set_chat_state("The game is over: %s.%s%s%s%s BoB said: \"%s\"",
                           r->title, r->info[0] ? " " : "", r->info, r->info[0] ? "." : "",
                           r->score >= 0 && r->best_key ? fmt(" Score: %s (best: %s%s).", score_text(r->score, r->time_format),
                                                              had ? score_text(best, r->time_format) : "-",
                                                              record ? ", a NEW RECORD" : "") : "",
                           r->says);
            clear_screen();
            panel_say(r->mood, r->says);             /* BoB on the right while you talk */
            bob_chat();
            draw_result(r, record, had, best, 0);    /* the game over screen again */
            flush_keys();
        }
    }
}

/* ================= "how do you want to play?" ================= */
/* For the games you play against BoB: Easy / Normal / Hard, or 2 players.
   Returns 0 easy, 1 normal, 2 hard, 3 two players, -1 = back. */
#define TWO_PLAYERS 3
static int choose_mode(const char *name, int color, const char *two_keys) {
    static const char *const label[4] = { "Easy", "Normal", "Hard", "2 players" };
    static const char *const about[4] = {
        "Easy: I'll go slow and make mistakes. Good for warming up!",
        "Normal: I'll really try. Can you beat me?",
        "Hard: my best moves. Good luck... you'll need it!",
        "2 players: you and a friend on one keyboard. I'll watch and comment!" };
    static const enum mood face[4] = { HAPPY, HAPPY, SMUG, HAPPY };
    static int sel = 1;                            /* remembered between games */
    clear_screen();
    title_bar(name, color);
    big_text(3, 1 + (46 - big_width(name, 2)) / 2, name, 2, SKY);
    center(9, 2, 45, 37, "How do you want to play?");
    panel_stat(0, "", 0, "");
    while (1) {
        for (int i = 0; i < 4; i++) {
            at(11 + i * 2, 10);
            if (i == sel) printf("\033[1;30;%dm  » %d  %-24s\033[0m", color + 10 - 60, i + 1,
                                 i < 3 ? fmt("vs BoB - %s", label[i]) : label[i]);
            else printf("\033[37m    %d  %-24s\033[0m", i + 1, i < 3 ? fmt("vs BoB - %s", label[i]) : label[i]);
        }
        blank(20, 2, 46, 1);
        if (sel == TWO_PLAYERS && two_keys) center(20, 2, 45, 90, two_keys);
        panel_say(face[sel], about[sel]);
        panel_stat(0, "MODE", 93, label[sel]);
        center(23, 1, 80, 90, "W/S or arrows  choose      ENTER  play      Q  back");
        int k = wait_key(100000);
        if (k == KCLICK && click_row >= 11 && click_row <= 17 && (click_row - 11) % 2 == 0 &&
            click_col >= 10 && click_col <= 40) {     /* a click on a way to play: pick it */
            sel = (click_row - 11) / 2;
            k = '\r';
        }
        if (is_quit(k) || k == 27) { snd("back"); return -1; }
        if (is_up(k) && sel > 0) { sel--; snd("move"); }
        if (is_down(k) && sel < 3) { sel++; snd("move"); }
        if (k >= '1' && k <= '4') { sel = k - '1'; snd("select"); return sel; }
        if (is_enter(k)) { snd("select"); return sel; }
    }
}

/* ================= SNAKE ================= */
/* The field is 20x18 cells; each cell is 2 columns wide so it looks square.
   Every level has a new wall map, more speed, and more food to eat. */
#define SN_W 20
#define SN_H 18
static char sn_wall[SN_H][SN_W];
static int sn_x[SN_W * SN_H], sn_y[SN_W * SN_H], sn_len;    /* body: index 0 = head */
static int sn_fx, sn_fy, sn_gx = -1, sn_gy = -1;            /* food, gold apple (-1 = none) */

static void sn_cell(int x, int y, const char *style, const char *two) {
    at(3 + y, 3 + x * 2);
    printf("%s%s\033[0m", style, two);
}

/* The body has two greens in a checker pattern, like scales */
static void sn_body(int x, int y) {
    sn_cell(x, y, (x + y) % 2 ? "\033[32m" : "\033[92m", "██");
}

static int sn_busy(int x, int y) {               /* a wall or the snake? */
    if (sn_wall[y][x]) return 1;
    for (int i = 0; i < sn_len; i++)
        if (sn_x[i] == x && sn_y[i] == y) return 1;
    return 0;
}

static void sn_free_spot(int *x, int *y) {       /* a random empty cell (not the food either) */
    int nx, ny;
    do { nx = rand() % SN_W; ny = rand() % SN_H; }
    while (sn_busy(nx, ny) || (nx == sn_fx && ny == sn_fy) || (nx == sn_gx && ny == sn_gy));
    *x = nx;
    *y = ny;
}

static void sn_line(int x1, int y1, int x2, int y2) {    /* a straight wall */
    for (int y = y1; y <= y2; y++)
        for (int x = x1; x <= x2; x++) sn_wall[y][x] = 1;
}

/* The wall maps. The snake starts in row 15 going right, so that row stays free. */
static void sn_make_level(int level) {
    memset(sn_wall, 0, sizeof sn_wall);
    switch ((level - 1) % 6) {
    case 1:                                          /* four corners */
        sn_line(2, 2, 6, 2);   sn_line(2, 2, 2, 5);
        sn_line(13, 2, 17, 2); sn_line(17, 2, 17, 5);
        sn_line(2, 12, 6, 12); sn_line(2, 9, 2, 12);
        sn_line(13, 12, 17, 12); sn_line(17, 9, 17, 12);
        break;
    case 2:                                          /* a big plus */
        sn_line(9, 3, 10, 12); sn_line(4, 7, 15, 8);
        break;
    case 3:                                          /* bars with gaps */
        sn_line(2, 5, 8, 5);  sn_line(11, 5, 17, 5);
        sn_line(2, 11, 8, 11); sn_line(11, 11, 17, 11);
        break;
    case 4:                                          /* a box with 4 doors */
        sn_line(5, 3, 8, 3);  sn_line(11, 3, 14, 3);
        sn_line(5, 12, 8, 12); sn_line(11, 12, 14, 12);
        sn_line(5, 3, 5, 6);  sn_line(5, 9, 5, 12);
        sn_line(14, 3, 14, 6); sn_line(14, 9, 14, 12);
        break;
    case 5:                                          /* zig-zag */
        sn_line(5, 0, 5, 9); sn_line(10, 4, 10, 12); sn_line(15, 0, 15, 9);
        break;
    }
    if (level > 6)                                   /* round 2: extra rocks */
        for (int i = 0; i < level; i++) {
            int x = rand() % SN_W, y = rand() % SN_H;
            if (y < 13 || y > 16) sn_wall[y][x] = 1;
        }
}

static void sn_draw_all(void) {
    for (int y = 0; y < SN_H; y++) {
        at(3 + y, 3);
        for (int x = 0; x < SN_W; x++) printf(sn_wall[y][x] ? "\033[90m▓▓" : "\033[0m  ");
        printf("\033[0m");
    }
    for (int i = sn_len - 1; i > 0; i--) sn_body(sn_x[i], sn_y[i]);
    sn_cell(sn_x[0], sn_y[0], "\033[1;93m", "██");
    sn_cell(sn_fx, sn_fy, "\033[91m", "▐▌");
    if (sn_gx >= 0) sn_cell(sn_gx, sn_gy, "\033[5;93m", "▐▌");
}

static void sn_panel(int level, int score, int lives, int eaten, int need) {
    set_chat_state("%s is on level %d with a score of %d and %d %s left. They ate %d of the %d food "
                   "needed for the next level.", who_player(), level, score, lives, lives == 1 ? "life" : "lives", eaten, need);
    panel_stat(0, "LEVEL", 93, fmt("%d", level));
    panel_stat(1, "SCORE", 97, fmt("%d", score));
    panel_stat(2, "LIVES", 91, hearts(lives));
    panel_stat(3, "FOOD", 92, fmt("%s %d/%d", bar(eaten, need, 5), eaten, need));
}

static void play_snake(struct result *r) {
    static const char *const help[] = {
        "WASD / arrows   turn", "P               pause, T talk", "Q               quit", "",
        "Eat \033[91m▐▌\033[90m to grow and level up.", "Gold \033[93m▐▌\033[90m = big bonus!", NULL };
    static const char *const yum[] = { "Yum!", "Tasty!", "Keep going!", "Nom nom nom.", "You're getting long!" };
    static const char *const ouch[] = { "Ouch! That looked painful.", "Oops! Careful with the walls!",
                                        "Bonk! Try again.", "Owie. Again!" };
    static const char *const next_lvl[] = { "Level done! Here come new walls...", "Great! Faster now!",
                                            "You're a snake master!" };
    int level = 1, lives = 3, score = 0;
    title_bar("SNAKE", 92);
    box(2, 2, SN_W * 2, SN_H, 32, NULL);
    panel_help(help);
    while (1) {                                      /* one level */
        sn_make_level(level);
        int need = 4 + level * 2, eaten = 0, level_done = 0, first = 1;
        while (!level_done) {                        /* one life */
            sn_len = 4;
            for (int i = 0; i < sn_len; i++) { sn_x[i] = 5 - i; sn_y[i] = 15; }
            int dx = 1, dy = 0, gold_left = 0, dead = 0;
            sn_gx = sn_gy = -1;
            sn_fx = sn_fy = -1;
            sn_free_spot(&sn_fx, &sn_fy);
            sn_draw_all();
            sn_panel(level, score, lives, eaten, need);
            if (first) {
                const char *t = fmt("LEVEL %d", level);
                big_text(9, 3 + SN_W - big_width(t, 1) / 2, t, 1, GOLD);
                panel_say(HAPPY, level == 1 ? "Eat the red food to grow. Don't hit the walls or yourself!"
                                            : fmt("Level %d! Eat %d to finish it.", level, need));
                pause_ms(1300);
                first = 0;
                sn_draw_all();
            }
            countdown(9, 3 + SN_W);
            sn_draw_all();

            int queue[3], nq = 0;                    /* turns pressed, not done yet */
            long next = now_ms();
            while (!dead && !level_done) {
                /* INPUT: read keys until it's time for the next step */
                int step_ms = 150 - level * 10;
                if (step_ms < 60) step_ms = 60;
                next += step_ms;
                int k;
                while ((k = wait_key(next - now_ms())) != 0) {
                    if (is_quit(k)) { r->quit = 1; return; }
                    if (k == 'p' || k == 27) {
                        if (paused(9, 11)) { r->quit = 1; return; }
                        box(2, 2, SN_W * 2, SN_H, 32, NULL);
                        sn_draw_all();
                        next = now_ms();
                    }
                    if ((is_up(k) || is_down(k) || is_left(k) || is_right(k)) && nq < 3) queue[nq++] = k;
                }
                /* take one turn from the queue (turning back or the same way does nothing) */
                while (nq > 0) {
                    int t = queue[0];
                    nq--;
                    memmove(queue, queue + 1, nq * sizeof queue[0]);
                    int ndx = is_left(t) ? -1 : is_right(t) ? 1 : 0;
                    int ndy = is_up(t) ? -1 : is_down(t) ? 1 : 0;
                    if ((ndx == -dx && ndy == -dy) || (ndx == dx && ndy == dy)) continue;
                    dx = ndx; dy = ndy;
                    break;
                }

                /* UPDATE */
                int hx = sn_x[0] + dx, hy = sn_y[0] + dy;
                if (hx < 0 || hy < 0 || hx >= SN_W || hy >= SN_H || sn_wall[hy][hx]) dead = 1;
                for (int i = 0; i < sn_len - 1 && !dead; i++)
                    if (sn_x[i] == hx && sn_y[i] == hy) dead = 1;
                if (dead) break;
                int ate = hx == sn_fx && hy == sn_fy, gold = hx == sn_gx && hy == sn_gy;
                int tailx = sn_x[sn_len - 1], taily = sn_y[sn_len - 1];
                for (int i = sn_len - 1; i > 0; i--) { sn_x[i] = sn_x[i - 1]; sn_y[i] = sn_y[i - 1]; }
                sn_x[0] = hx; sn_y[0] = hy;
                if (ate || gold) {                   /* grow: keep the old tail */
                    sn_x[sn_len] = tailx; sn_y[sn_len] = taily;
                    sn_len++;
                }

                /* DRAW */
                if (!ate && !gold) sn_cell(tailx, taily, "", "  ");
                sn_body(sn_x[1], sn_y[1]);
                sn_cell(hx, hy, "\033[1;93m", "██");
                if (ate) {
                    snd("eat");
                    score += 10 * level;
                    eaten++;
                    if (eaten >= need) level_done = 1;
                    else {
                        sn_free_spot(&sn_fx, &sn_fy);
                        sn_cell(sn_fx, sn_fy, "\033[91m", "▐▌");
                    }
                    if (eaten % 4 == 0 && sn_gx < 0 && !level_done) {     /* a gold apple! */
                        sn_free_spot(&sn_gx, &sn_gy);
                        gold_left = 50;
                        sn_cell(sn_gx, sn_gy, "\033[5;93m", "▐▌");
                        panel_say(HAPPY, "Look! A GOLD apple! Quick, before it's gone!");
                    } else if (rand() % 3 == 0) panel_say(HAPPY, PICK(yum));
                    sn_panel(level, score, lives, eaten, need);
                }
                if (gold) {
                    snd("gold");
                    score += 50 * level;
                    sn_gx = sn_gy = -1;
                    panel_say(HAPPY, fmt("GOLD! +%d points!", 50 * level));
                    sn_panel(level, score, lives, eaten, need);
                }
                if (sn_gx >= 0 && --gold_left <= 0) {             /* the gold apple vanishes */
                    sn_cell(sn_gx, sn_gy, "", "  ");
                    sn_gx = sn_gy = -1;
                }
            }
            if (dead) {
                sn_cell(sn_x[0], sn_y[0], "\033[91m", "██");      /* crash! */
                snd("hurt");
                lives--;
                sn_panel(level, score, lives, eaten, need);
                if (lives == 0) {
                    pause_ms(800);
                    r->title = "GAME OVER";
                    r->score = score;
                    r->best_key = "snake";
                    snprintf(r->info, sizeof r->info, "level %d     length %d", level, sn_len);
                    r->mood = SAD;
                    snprintf(r->says, sizeof r->says, "%s", score > 300 ? "Wow, what a run! I'm proud of you!"
                                                                          : "Aww. You'll get further next time!");
                    return;
                }
                panel_say(SAD, PICK(ouch));
                pause_ms(1200);
            }
        }
        score += 50 * level;                         /* level bonus */
        snd("level");
        panel_say(HAPPY, PICK(next_lvl));
        const char *t = "LEVEL CLEAR!";
        big_text(9, 3 + SN_W - big_width(t, 1) / 2, t, 1, GRASS);
        pause_ms(1300);
        level++;
    }
}

/* ================= CATCH ================= */
/* BoB walks along the top and drops things. Catch stars and gems in your
   basket, catch hearts for lives, and DON'T catch his bombs. A star you
   miss costs a life too. Every 10 stars: a new level, BoB gets faster. */
#define CA_W 30
#define CA_H 18
#define CA_MAX 12
struct item { int x, y, type; };                   /* type: 0 star, 1 gem, 2 heart, 3 bomb */
static const char *const CA_ICON[4] = { "☼", "♦", "♥", "♠" };
static const int CA_COLOR[4] = { 93, 96, 95, 91 };

static void ca_draw(const struct item *it, int n, int bobx, int px) {
    for (int y = 0; y < CA_H; y++) {
        at(3 + y, 3);
        for (int x = 0; x < CA_W; x++) {
            const char *s = " ";
            int c = 0;
            if (y == 0 && x == bobx) { s = "☻"; c = 92; }                  /* BoB */
            if (y == CA_H - 1 && x >= px && x < px + 5) {                  /* your basket */
                s = x == px ? "└" : x == px + 4 ? "┘" : "─";
                c = 97;
            }
            for (int i = 0; i < n; i++)
                if (it[i].x == x && it[i].y == y) { s = CA_ICON[it[i].type]; c = CA_COLOR[it[i].type]; }
            printf("\033[%dm%s", c, s);
        }
        printf("\033[0m");
    }
}

static void play_catch(struct result *r) {
    static const char *const help[] = {
        "A/D / arrows    move", "P pause  T talk  Q quit", "",
        "\033[93m☼\033[90m star +10    \033[96m♦\033[90m gem +50",
        "\033[95m♥\033[90m extra life",
        "\033[91m♠\033[90m BoB's bomb: don't!", NULL };
    static const char *const gotcha[] = { "Hehe! Gotcha!", "BOOM! That was my bomb!", "Ha ha! Watch out!",
                                          "Bombs are not stars, silly!" };
    static const char *const missed[] = { "Too slow! You missed one!", "Hehe, that star got away!",
                                          "Missed! Faster!" };
    int level = 1, lives = 3, score = 0, caught = 0, need = 10;
    int px = CA_W / 2 - 2, bobx = CA_W / 2, target = 5, tick = 0, flash = 0;
    struct item it[CA_MAX];
    int n = 0;
    title_bar("CATCH", 93);
    box(2, 2, CA_W, CA_H, 33, NULL);
    panel_help(help);

    int new_level = 1;
    long next = now_ms();
    while (1) {
        if (new_level) {                              /* banner + countdown */
            n = 0;
            ca_draw(it, n, bobx, px);
            const char *t = fmt("LEVEL %d", level);
            big_text(9, 3 + CA_W / 2 - big_width(t, 1) / 2, t, 1, GOLD);
            panel_stat(0, "LEVEL", 93, fmt("%d", level));
            panel_stat(1, "SCORE", 97, fmt("%d", score));
            panel_stat(2, "LIVES", 91, hearts(lives));
            panel_stat(3, "STARS", 93, fmt("%s %d/%d", bar(caught, need, 5), caught, need));
            panel_say(SMUG, level == 1 ? "I'll drop stars for you... and some bombs! Hehe."
                                       : fmt("Level %d! I'm throwing faster now!", level));
            pause_ms(1300);
            ca_draw(it, n, bobx, px);
            countdown(9, 3 + CA_W / 2);
            new_level = 0;
            next = now_ms();
        }
        /* INPUT */
        next += 40;
        int k;
        while ((k = wait_key(next - now_ms())) != 0) {
            if (is_quit(k)) { r->quit = 1; return; }
            if (k == 'p' || k == 27) {
                if (paused(9, 5)) { r->quit = 1; return; }
                box(2, 2, CA_W, CA_H, 33, NULL);
                next = now_ms();
            }
            if (is_left(k))  { px -= 2; if (px < 0) px = 0; }
            if (is_right(k)) { px += 2; if (px > CA_W - 5) px = CA_W - 5; }
        }

        /* UPDATE */
        tick++;
        int fall_every = 7 - level;  if (fall_every < 2) fall_every = 2;
        int spawn_every = 30 - level * 3; if (spawn_every < 9) spawn_every = 9;
        int bob_every = 4 - level / 2; if (bob_every < 1) bob_every = 1;
        int bomb_pct = 8 + level * 4; if (bomb_pct > 40) bomb_pct = 40;
        int changed = 0;

        if (tick % bob_every == 0) {                  /* BoB walks */
            if (bobx < target) bobx++;
            else if (bobx > target) bobx--;
            else target = rand() % 3 == 0 ? px + 2 : rand() % CA_W;    /* sometimes he aims at you! */
        }
        if (tick % spawn_every == 0 && n < CA_MAX) {  /* BoB drops something */
            int roll = rand() % 100, type = 0;
            if (roll < bomb_pct) type = 3;
            else if (roll < bomb_pct + 10) type = 1;
            else if (roll < bomb_pct + 14 && lives < 5) type = 2;
            it[n].x = bobx; it[n].y = 1; it[n].type = type;
            n++;
        }
        if (tick % fall_every == 0) {                 /* everything falls */
            for (int i = 0; i < n; i++) {
                it[i].y++;
                if (it[i].y < CA_H - 1) continue;
                int in = it[i].x >= px && it[i].x < px + 5;
                int t = it[i].type;
                if (in && t == 0) { snd("eat"); score += 10 * level; caught++; }
                if (in && t == 1) { snd("gold"); score += 50 * level; caught++; panel_say(SAD, "Hey, that was my shiny gem!"); }
                if (in && t == 2) { snd("life"); lives++; panel_say(HAPPY, "A heart! One more life for you."); }
                if (in && t == 3) { snd("boom"); lives--; flash = 8; panel_say(SMUG, PICK(gotcha)); }
                if (!in && t == 0) { snd("hurt"); lives--; flash = 8; panel_say(SMUG, PICK(missed)); }
                it[i] = it[--n];                      /* remove it */
                i--;
                changed = 1;
            }
        }
        if (changed || tick == 1) {
            set_chat_state("%s is on level %d with a score of %d and %d %s left. They caught %d of the %d stars "
                           "needed for the next level. You (BoB) are the one throwing the stars and bombs.",
                           who_player(), level, score, lives, lives == 1 ? "life" : "lives", caught, need);
            panel_stat(1, "SCORE", 97, fmt("%d", score));
            panel_stat(2, "LIVES", 91, hearts(lives));
            panel_stat(3, "STARS", 93, fmt("%s %d/%d", bar(caught, need, 5), caught, need));
        }
        if (lives <= 0) {
            ca_draw(it, n, bobx, px);
            pause_ms(700);
            r->title = "GAME OVER";
            r->score = score;
            r->best_key = "catch";
            snprintf(r->info, sizeof r->info, "level %d", level);
            r->mood = SMUG;
            snprintf(r->says, sizeof r->says, "%s", level >= 4 ? "Okay okay, you're good at this. But I won!"
                                                                : "Hehe! My bombs win again! Play again?");
            return;
        }
        if (caught >= need) {
            snd("level");
            level++;
            caught = 0;
            need = 10 + level * 2;
            score += 100 * level;
            panel_say(MAD, "Grr, you caught them all! Next level!");
            pause_ms(900);
            new_level = 1;
            continue;
        }

        /* DRAW */
        ca_draw(it, n, bobx, px);
        if (flash > 0) {                              /* the border blinks red when you get hurt */
            flash--;
            box(2, 2, CA_W, CA_H, flash % 4 >= 2 ? 91 : 33, NULL);
        }
    }
}

/* ================= BRICKS ================= */
/* BoB built 5 walls. Break every brick with the ball!
   Bricks: letters = 1 hit, S = strong (2 hits), # = steel (can't break).
   Sometimes a broken brick drops a W (wider paddle) or a ♥ (a life). */
#define BR_W 40                    /* 10 bricks of 4 columns */
#define BR_H 18
#define BR_ROWS 6
#define BR_COLS 10
#define BR_LEVELS 5
static const char *const BR_MAP[BR_LEVELS][BR_ROWS] = {
    { "aaaaaaaaaa", "bbbbbbbbbb", "cccccccccc", "dddddddddd", "..........", ".........." },
    { "....aa....", "...bbbb...", "..cccccc..", ".dddddddd.", "SSSSSSSSSS", ".........." },
    { "SaSaSaSaSa", "bbbbbbbbbb", "##..##..##", "cccccccccc", "dSdSdSdSdS", ".........." },
    { "a.b.c.d.e.", ".a.b.c.d.e", "SSSSSSSSSS", "#.#.##.#.#", "ffffffffff", ".........." },
    { "SSSSSSSSSS", "SaaaaaaaaS", "Sb######bS", "SccccccccS", "SddddddddS", "SSSSSSSSSS" },
};
static int br_hp[BR_ROWS][BR_COLS];               /* hits left (0 = gone, 9 = steel) */
static char br_kind[BR_ROWS][BR_COLS];

static int br_color(char k) {
    switch (k) {
    case 'a': return 91; case 'b': return 93; case 'c': return 92;
    case 'd': return 96; case 'e': return 94; default: return 95;
    }
}

static void br_draw(int r, int c) {               /* brick row r is at field row r+1 */
    at(4 + r, 3 + c * 4);
    int hp = br_hp[r][c];
    char k = br_kind[r][c];
    if (hp == 0) printf("    ");
    else if (k == '#') printf("\033[90m▐▓▓▌\033[0m");
    else if (k == 'S') printf(hp == 2 ? "\033[97m▐██▌\033[0m" : "\033[37m▐▒▒▌\033[0m");
    else printf("\033[%dm▐██▌\033[0m", br_color(k));
}

static void play_bricks(struct result *r) {
    static const char *const help[] = {
        "A/D / arrows    move", "SPACE           launch the ball", "P pause  T talk  Q quit", "",
        "\033[97m▐██▌\033[90m strong: 2 hits  \033[90m▐▓▓▌ steel",
        "\033[92mW\033[90m wide paddle   \033[91m♥\033[90m life", NULL };
    static const char *const lost_line[] = { "Missed! My wall stays up!", "Hehe, the ball got away!",
                                             "My bricks are safe... for now!" };
    static const char *const hit_line[] = { "Hey! Those bricks took me ages!", "Stop breaking my wall!",
                                            "Not my favourite brick!" };
    int level = 1, lives = 3, score = 0;
    title_bar("BRICKS", 95);
    box(2, 2, BR_W, BR_H, 35, NULL);
    panel_help(help);
    while (1) {                                       /* one level (one wall) */
        const char *const *map = BR_MAP[(level - 1) % BR_LEVELS];
        int left = 0;
        for (int y = 0; y < BR_ROWS; y++)
            for (int x = 0; x < BR_COLS; x++) {
                char k = map[y][x];
                br_kind[y][x] = k;
                br_hp[y][x] = k == '.' ? 0 : k == '#' ? 9 : k == 'S' ? 2 : 1;
                if (k != '.' && k != '#') left++;
            }
        blank(3, 3, BR_W, BR_H);
        for (int y = 0; y < BR_ROWS; y++)
            for (int x = 0; x < BR_COLS; x++) br_draw(y, x);
        const char *t = fmt("WALL %d", level);
        big_text(12, 3 + BR_W / 2 - big_width(t, 1) / 2, t, 1, GOLD);
        panel_say(SMUG, level == 1 ? "I built a wall! You'll never break it. Hehe."
                                   : fmt("Wall number %d. This one is even stronger!", level));
        int padw = 7, wide_left = 0, px = BR_W / 2 - 3;
        int cap_x = -1, cap_y = 0, cap_type = 0;      /* a falling capsule (-1 = none) */
        pause_ms(1300);
        blank(12, 3, BR_W, 3);

        while (left > 0) {                            /* one ball */
            int stuck = 1, bx = px + padw / 2, by = BR_H - 2, vx = rand() % 2 ? 1 : -1, vy = -1;
            int ball_every = 5 - level;  if (ball_every < 2) ball_every = 2;
            int lost = 0, tick = 0;
            panel_stat(0, "WALL", 93, fmt("%d", level));
            panel_stat(1, "SCORE", 97, fmt("%d", score));
            panel_stat(2, "LIVES", 91, hearts(lives));
            panel_stat(3, "BRICKS", 95, fmt("%d", left));
            long next = now_ms();
            while (!lost && left > 0) {
                /* INPUT */
                next += 25;
                int k;
                while ((k = wait_key(next - now_ms())) != 0) {
                    if (is_quit(k)) { r->quit = 1; return; }
                    if (k == 'p' || k == 27) {
                        if (paused(9, 9)) { r->quit = 1; return; }
                        box(2, 2, BR_W, BR_H, 35, NULL);
                        blank(3, 3, BR_W, BR_H);
                        for (int y = 0; y < BR_ROWS; y++)
                            for (int x = 0; x < BR_COLS; x++) br_draw(y, x);
                        next = now_ms();
                    }
                    if (is_left(k))  { px -= 2; if (px < 0) px = 0; }
                    if (is_right(k)) { px += 2; if (px > BR_W - padw) px = BR_W - padw; }
                    if ((k == ' ' || is_up(k)) && stuck) stuck = 0;
                }

                /* UPDATE */
                tick++;
                if (tick % 40 == 1)
                    set_chat_state("%s is on wall %d with a score of %d and %d %s left. %d bricks are still "
                                   "standing. You (BoB) built the walls.", who_player(), level, score, lives,
                                   lives == 1 ? "life" : "lives", left);
                int ox = bx, oy = by;
                if (stuck) { bx = px + padw / 2; by = BR_H - 2; }
                else if (tick % ball_every == 0) {
                    int nx = bx + vx;
                    if (nx < 0 || nx >= BR_W) { vx = -vx; nx = bx + vx; snd("bounce"); }   /* side walls */
                    int ny = by + vy;
                    if (ny < 0) { vy = -vy; ny = by + vy; snd("bounce"); }                 /* ceiling */
                    int br = ny - 1, bc = nx / 4;
                    if (br >= 0 && br < BR_ROWS && br_hp[br][bc]) {        /* hit a brick */
                        snd(br_hp[br][bc] == 9 ? "bounce" : "brick");        /* 9 = a brick that never breaks */
                        if (br_hp[br][bc] != 9) {
                            br_hp[br][bc]--;
                            if (br_hp[br][bc] == 0) {
                                left--;
                                score += br_kind[br][bc] == 'S' ? 25 : 10;
                                if (cap_x < 0 && rand() % 100 < 12) {     /* a capsule falls out */
                                    cap_x = bc * 4 + 1; cap_y = br + 1; cap_type = rand() % 2;
                                }
                                if (rand() % 6 == 0) panel_say(MAD, PICK(hit_line));
                            } else score += 5;
                            panel_stat(1, "SCORE", 97, fmt("%d", score));
                            panel_stat(3, "BRICKS", 95, fmt("%d", left));
                        }
                        br_draw(br, bc);
                        vy = -vy;
                    } else if (ny == BR_H - 1) {                            /* the paddle's row */
                        if (nx >= px && nx < px + padw) {
                            snd("hit");
                            vy = -1;
                            int off = nx - px;
                            if (off < padw / 3) vx = -1;                    /* the ends aim the ball */
                            else if (off >= padw - padw / 3) vx = 1;
                        } else lost = 1;
                    } else { bx = nx; by = ny; }
                }
                if (cap_x >= 0 && tick % 4 == 0) {                          /* the capsule falls */
                    put(3 + cap_y, 3 + cap_x, 0, " ");
                    cap_y++;
                    if (cap_y >= BR_H - 1) {
                        if (cap_x >= px && cap_x < px + padw) {
                            snd("life");
                            if (cap_type == 0) { padw = 11; wide_left = 600; panel_say(HAPPY, "Wide paddle! Hey, who gave you that?"); }
                            else { lives++; panel_say(HAPPY, "An extra life!"); }
                            if (px > BR_W - padw) px = BR_W - padw;
                            panel_stat(2, "LIVES", 91, hearts(lives));
                        }
                        cap_x = -1;
                    }
                }
                if (wide_left > 0 && --wide_left == 0) padw = 7;

                /* DRAW */
                if (ox != bx || oy != by) put(3 + oy, 3 + ox, 0, " ");
                if (!lost) put(3 + by, 3 + bx, 97, "■");
                if (cap_x >= 0) put(3 + cap_y, 3 + cap_x, cap_type ? 91 : 92, cap_type ? "♥" : "W");
                at(3 + BR_H - 1, 3);
                printf("%*s", BR_W, "");
                at(3 + BR_H - 1, 3 + px);
                printf("\033[%dm", padw > 7 ? 92 : 96);
                for (int i = 0; i < padw; i++) printf("▀");
                printf("\033[0m");
                if (stuck) put(3 + BR_H - 4, 3 + BR_W / 2 - 9, 90, "SPACE to launch!");
                else if (tick < 3 * ball_every + 2) put(3 + BR_H - 4, 3 + BR_W / 2 - 9, 0, "                ");
            }
            put(3 + BR_H - 4, 3 + BR_W / 2 - 9, 0, "                ");
            if (lost) {
                snd("hurt");
                put(3 + by, 3 + bx, 0, " ");
                lives--;
                panel_stat(2, "LIVES", 91, hearts(lives));
                if (lives == 0) {
                    r->title = "GAME OVER";
                    r->score = score;
                    r->best_key = "bricks";
                    snprintf(r->info, sizeof r->info, "you reached wall %d", level);
                    r->mood = SMUG;
                    snprintf(r->says, sizeof r->says, "My wall wins! Hehe. Want to try again?");
                    return;
                }
                panel_say(SMUG, PICK(lost_line));
                pause_ms(900);
            }
        }
        score += 100 * level;
        snd("level");
        panel_say(MAD, "NOOO! My beautiful wall! Fine... I'll build a better one.");
        big_text(12, 3 + BR_W / 2 - big_width("SMASHED!", 1) / 2, "SMASHED!", 1, GRASS);
        pause_ms(1600);
        level++;
    }
}

/* ================= 2048 ================= */
/* The board is 4 lines of 4. To slide in any direction we read each line
   "from the side we push toward", so one slide function works for all 4. */
static int *cell2048(int b[4][4], int dir, int line, int j) {
    switch (dir) {
    case 'a': return &b[line][j];            /* left:  read left to right */
    case 'd': return &b[line][3 - j];        /* right: read right to left */
    case 'w': return &b[j][line];            /* up:    read top to bottom */
    default:  return &b[3 - j][line];        /* down:  read bottom to top */
    }
}

/* Slide all lines; equal neighbours join once. Returns 1 if anything moved. */
static int slide2048(int b[4][4], int dir, int *score) {
    int moved = 0;
    for (int line = 0; line < 4; line++) {
        int in[4], n = 0, out[4] = { 0, 0, 0, 0 }, m = 0;
        for (int j = 0; j < 4; j++) {                 /* the numbers, without the gaps */
            int v = *cell2048(b, dir, line, j);
            if (v) in[n++] = v;
        }
        for (int i = 0; i < n; i++) {
            if (i + 1 < n && in[i] == in[i + 1]) {    /* 2 + 2 -> 4 */
                out[m++] = in[i] * 2;
                *score += in[i] * 2;
                i++;
            } else {
                out[m++] = in[i];
            }
        }
        for (int j = 0; j < 4; j++) {
            int *p = cell2048(b, dir, line, j);
            if (*p != out[j]) moved = 1;
            *p = out[j];
        }
    }
    return moved;
}

/* Put a new 2 (sometimes a 4) on a random empty square */
static void add_tile2048(int b[4][4]) {
    int empty[16], n = 0;
    for (int i = 0; i < 16; i++) if (b[i / 4][i % 4] == 0) empty[n++] = i;
    if (n == 0) return;
    int i = empty[rand() % n];
    b[i / 4][i % 4] = (rand() % 10 == 0) ? 4 : 2;
}

static int can_move2048(int b[4][4]) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            if (b[y][x] == 0) return 1;
            if (x < 3 && b[y][x] == b[y][x + 1]) return 1;
            if (y < 3 && b[y][x] == b[y + 1][x]) return 1;
        }
    return 0;
}

/* Draw one 2048 tile: a 7x3 box with the number in the middle.
   The border and the number get the tile's colour. */
static void tile2048(int row, int col, int v, int color) {
    char num[24] = "  .  ";                       /* empty square: just a dot */
    if (v) {
        char d[12];
        int n = snprintf(d, sizeof d, "%d", v);
        int left = (5 - n) / 2;                   /* centre it in 5 spaces */
        if (left < 0) left = 0;
        snprintf(num, sizeof num, "%*s%s%*s", left, "", d, n < 5 ? 5 - n - left : 0, "");
    }
    printf("\033[%dm", color);
    at(row, col);     printf("┌─────┐");
    at(row + 1, col); printf("│\033[1m%s\033[22m│", num);
    at(row + 2, col); printf("└─────┘");
    printf("\033[0m");
}

static void play_2048(struct result *r) {
    static const int colors[] = { 90, 37, 97, 93, 33, 91, 31, 95, 35, 96, 36, 92 };  /* 0,2,4..2048 */
    static const char *const help[] = {
        "WASD / arrows   slide", "U               undo (3 a game)", "T               talk to BoB", "Q               quit",
        "Join equal numbers:", "2+2=4, 4+4=8 ... up to 2048!", NULL };
    int b[4][4] = { { 0 } }, undo_b[4][4], undo_score = 0, can_undo = 0, undos = 3;
    int score = 0, moves = 0, biggest = 2, won = 0, found = 0;
    long best = best_get("2048", &found);
    add_tile2048(b);
    add_tile2048(b);
    title_bar("2048", 93);
    box(2, 2, 32, 12, 33, NULL);
    panel_help(help);
    panel_say(HAPPY, "Slide the tiles. Same numbers join together! Can you make 2048?");
    while (1) {
        /* DRAW */
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
                int v = b[y][x], c = 0;
                while ((1 << c) < v && c < 11) c++;   /* 2 -> 1, 4 -> 2, ... 2048 -> 11 */
                tile2048(3 + y * 3, 3 + x * 8, v, v ? colors[c] : 90);
            }
        panel_stat(0, "SCORE", 97, fmt("%d", score));
        panel_stat(1, "BEST", 93, found || score > best ? fmt("%ld", score > best ? score : best) : "-");
        panel_stat(2, "MOVES", 37, fmt("%d", moves));
        panel_stat(3, "UNDO", 96, fmt("%d left", undos));
        set_chat_state("%s has a score of %d after %d moves. Their biggest tile is %d. They have %d undos left.",
                       who_player(), score, moves, biggest, undos);
        if (!can_move2048(b)) {
            pause_ms(900);
            r->title = won ? "YOU WIN!" : "NO MOVES";
            r->good = won;
            r->score = score;
            r->best_key = "2048";
            snprintf(r->info, sizeof r->info, "biggest tile %d     %d moves", biggest, moves);
            r->mood = won ? HAPPY : SAD;
            snprintf(r->says, sizeof r->says, "%s", won ? "You made 2048! You're a number wizard!"
                                                        : "The board is full! Good try!");
            return;
        }

        /* INPUT + UPDATE */
        int k = wait_key(100000);
        if (is_quit(k)) { r->quit = 1; return; }
        if (k == 't') { bob_chat(); box(2, 2, 32, 12, 33, NULL); continue; }
        if (k == 'u') {
            if (can_undo && undos > 0) {
                snd("back");
                memcpy(b, undo_b, sizeof b);
                score = undo_score;
                undos--;
                can_undo = 0;
                panel_say(HAPPY, "Undo! Let's pretend that never happened.");
            } else panel_say(SAD, undos ? "Nothing to undo right now." : "No undos left!");
            continue;
        }
        int dir = is_up(k) ? 'w' : is_down(k) ? 's' : is_left(k) ? 'a' : is_right(k) ? 'd' : 0;
        if (!dir) continue;
        memcpy(undo_b, b, sizeof b);
        undo_score = score;
        int before = score;
        if (!slide2048(b, dir, &score)) continue;
        snd(score > before ? "merge" : "move");      /* tiles joined, or only slid */
        add_tile2048(b);
        moves++;
        can_undo = 1;
        int big = 0;
        for (int i = 0; i < 16; i++) if (b[i / 4][i % 4] > big) big = b[i / 4][i % 4];
        if (big > biggest) {                          /* a new biggest tile: BoB cheers */
            biggest = big;
            if (big == 2048 && !won) {
                snd("win");
                won = 1;
                big_text(7, 3 + 16 - big_width("2048!", 2) / 2, "2048!", 2, GOLD);
                panel_say(HAPPY, "YOU DID IT! 2048!!! Keep going if you want!");
                pause_ms(2000);
            } else if (big >= 64) {
                snd("level");
                panel_say(HAPPY, fmt("A %d tile! %s", big,
                    big >= 1024 ? "Almost there!!" : big >= 256 ? "Amazing!" : "Nice one!"));
            }
        }
    }
}

/* ================= MINES ================= */
/* BoB hid mines in a field. Open every square that has no mine.
   A number tells how many mines touch that square. */
#define MI_MAXW 20
#define MI_MAXH 14
static int mi_w, mi_h, mi_n, mi_row0, mi_col0;
static int mi_mine[MI_MAXH][MI_MAXW], mi_open[MI_MAXH][MI_MAXW], mi_flag[MI_MAXH][MI_MAXW], mi_opened;

static int mi_in(int x, int y) { return x >= 0 && y >= 0 && x < mi_w && y < mi_h; }

static int mi_near(int x, int y) {              /* how many mines touch (x, y)? */
    int n = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (mi_in(x + dx, y + dy) && mi_mine[y + dy][x + dx]) n++;
    return n;
}

/* Open a square. A square with 0 mines around opens its neighbours too. */
static void mi_reveal(int x, int y) {
    if (!mi_in(x, y) || mi_open[y][x] || mi_flag[y][x]) return;
    mi_open[y][x] = 1;
    mi_opened++;
    if (!mi_mine[y][x] && mi_near(x, y) == 0)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) mi_reveal(x + dx, y + dy);
}

/* Mines go in after your first click, never next to it: no unlucky start */
static void mi_place(int sx, int sy) {
    int placed = 0;
    while (placed < mi_n) {
        int x = rand() % mi_w, y = rand() % mi_h;
        if (mi_mine[y][x] || (abs(x - sx) <= 1 && abs(y - sy) <= 1)) continue;
        mi_mine[y][x] = 1;
        placed++;
    }
}

/* One square. show_all = the game is over: show every mine. */
static void mi_cell(int x, int y, int cursor, int show_all, int boom_x, int boom_y) {
    static const int numcolor[9] = { 37, 94, 92, 91, 95, 31, 36, 90, 37 };
    const char *s = "■", *bg = "";
    int color = 90;
    if (mi_flag[y][x] && !mi_open[y][x]) { s = "▲"; color = 91; }
    if (mi_open[y][x] || (show_all && mi_mine[y][x])) {
        if (mi_mine[y][x]) {
            s = "☼"; color = 97;
            if (x == boom_x && y == boom_y) bg = "\033[41m";
        } else {
            int n = mi_near(x, y);
            s = n ? fmt("%d", n) : " ";
            color = numcolor[n];
        }
    }
    if (show_all && mi_flag[y][x] && !mi_mine[y][x]) { s = "X"; color = 33; }   /* a wrong flag */
    /* the cursor: inverted colours (7), but an empty square gets a grey background (100) */
    const char *cur = "";
    if (cursor) cur = strcmp(s, " ") == 0 ? "\033[100m" : "\033[7m";
    at(mi_row0 + y, mi_col0 + x * 2 + 1);
    printf("%s%s\033[1;%dm%s\033[0m", bg, cur, color, s);
}

static void mi_draw(int cx, int cy, int show_all, int bx, int by) {
    for (int y = 0; y < mi_h; y++)
        for (int x = 0; x < mi_w; x++) mi_cell(x, y, x == cx && y == cy, show_all, bx, by);
}

static void play_mines(struct result *r) {
    static const char *const names[3] = { "easy", "normal", "hard" };
    static const int W[3] = { 9, 16, 20 }, H[3] = { 9, 12, 14 }, N[3] = { 10, 30, 50 };
    static const char *const help[] = {
        "WASD / arrows   move", "SPACE / ENTER   open", "F               flag \033[91m▲\033[90m",
        "SPACE on a number: open around", "T talk to BoB   Q quit", NULL };
    static const char *const boom_line[] = { "BOOM! Hehehe, I hid that one well!", "KABOOM! Found one of my mines!",
                                             "BOOM! Told you they were sneaky!" };

    /* choose the size */
    static int d = 0;
    title_bar("MINES", 91);
    big_text(3, 1 + (46 - big_width("MINES", 2)) / 2, "MINES", 2, FIRE);
    panel_help(help);
    panel_say(SMUG, "I hid mines in a field. Find every safe square... if you can!");
    while (1) {
        for (int i = 0; i < 3; i++) {
            int found = 0;
            long b = best_get(fmt("mines-%s", names[i]), &found);
            const char *line = fmt("%d  %-7s %2dx%-2d %2d mines  %s", i + 1, names[i], W[i], H[i], N[i],
                                   found ? fmt("best %s", mmss(b)) : "");
            at(11 + i * 2, 6);
            if (i == d) printf("\033[1;30;101m » %-36s\033[0m", line);
            else printf("\033[37m   %-36s\033[0m", line);
        }
        center(23, 1, 80, 90, "W/S choose      ENTER play      Q back");
        int k = wait_key(100000);
        if (is_quit(k) || k == 27) { r->quit = 1; return; }
        if (is_up(k) && d > 0) d--;
        if (is_down(k) && d < 2) d++;
        if (k >= '1' && k <= '3') { d = k - '1'; break; }
        if (is_enter(k)) break;
    }

    mi_w = W[d]; mi_h = H[d]; mi_n = N[d];
    memset(mi_mine, 0, sizeof mi_mine);
    memset(mi_open, 0, sizeof mi_open);
    memset(mi_flag, 0, sizeof mi_flag);
    mi_opened = 0;
    int boxw = mi_w * 2 + 1;
    int bcol = 2 + (45 - (boxw + 2)) / 2;           /* centre the field on the left */
    mi_row0 = 3;
    mi_col0 = bcol + 1;
    clear_screen();
    title_bar("MINES", 91);
    box(2, bcol, boxw, mi_h, 90, NULL);
    panel_help(help);
    panel_say(SMUG, fmt("%d mines are hiding in here. Good luck! Hehe.", mi_n));

    int cx = mi_w / 2, cy = mi_h / 2, started = 0, flags = 0;
    long start = 0, secs = 0;
    while (1) {
        /* DRAW */
        mi_draw(cx, cy, 0, -1, -1);
        secs = started ? (now_ms() - start) / 1000 : 0;
        int found = 0;
        long b = best_get(fmt("mines-%s", names[d]), &found);
        panel_stat(0, "MINES", 91, fmt("%d", mi_n - flags));
        panel_stat(1, "TIME", 97, mmss(secs));
        panel_stat(2, "BEST", 93, found ? mmss(b) : "-");
        panel_stat(3, "SIZE", 37, names[d]);
        set_chat_state("%s plays the %s field (%dx%d, %d mines). They placed %d flags and opened %d%% of the "
                       "safe squares. Time: %s. You (BoB) hid the mines.", who_player(), names[d], mi_w, mi_h, mi_n, flags,
                       mi_opened * 100 / (mi_w * mi_h - mi_n), mmss(secs));

        /* INPUT + UPDATE (wake up 4 times a second for the clock) */
        int k = wait_key(250);
        if (k == 0) continue;
        if (is_quit(k)) { r->quit = 1; return; }
        if (k == 't') { bob_chat(); box(2, bcol, boxw, mi_h, 90, NULL); continue; }
        if (is_up(k) && cy > 0) cy--;
        if (is_down(k) && cy < mi_h - 1) cy++;
        if (is_left(k) && cx > 0) cx--;
        if (is_right(k) && cx < mi_w - 1) cx++;
        if (is_up(k) || is_down(k) || is_left(k) || is_right(k)) snd("move");
        if (k == 'f' && !mi_open[cy][cx]) {
            snd(mi_flag[cy][cx] ? "back" : "flag");
            mi_flag[cy][cx] = !mi_flag[cy][cx];
            flags += mi_flag[cy][cx] ? 1 : -1;
        }
        if (!is_enter(k) || mi_flag[cy][cx]) continue;
        if (!started) { mi_place(cx, cy); started = 1; start = now_ms(); }
        int bx = -1, by = -1;
        if (mi_open[cy][cx]) {                        /* on a number: open around it */
            int n = mi_near(cx, cy), f = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (mi_in(cx + dx, cy + dy) && mi_flag[cy + dy][cx + dx]) f++;
            if (n == 0 || f != n) continue;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int x = cx + dx, y = cy + dy;
                    if (!mi_in(x, y) || mi_flag[y][x] || mi_open[y][x]) continue;
                    mi_reveal(x, y);
                    if (mi_mine[y][x]) { bx = x; by = y; }
                }
        } else {
            mi_reveal(cx, cy);
            if (mi_mine[cy][cx]) { bx = cx; by = cy; }
        }
        if (bx >= 0) {                                /* BOOM: show the mines one by one */
            snd("boom");
            mi_draw(-1, -1, 0, bx, by);
            mi_cell(bx, by, 0, 1, bx, by);
            for (int y = 0; y < mi_h; y++)
                for (int x = 0; x < mi_w; x++)
                    if (mi_mine[y][x] || mi_flag[y][x]) { mi_cell(x, y, 0, 1, bx, by); fflush(stdout); pause_ms(25); }
            panel_say(SMUG, PICK(boom_line));
            pause_ms(1200);
            r->title = "BOOM!";
            r->score = -1;
            int safe = mi_w * mi_h - mi_n;
            snprintf(r->info, sizeof r->info, "%s field     %d%% cleared", names[d], mi_opened * 100 / safe);
            r->mood = SMUG;
            snprintf(r->says, sizeof r->says, "Hehehe! My mines got you. Want to try again?");
            return;
        }
        if (bx < 0) snd("open");
        if (mi_opened == mi_w * mi_h - mi_n) {       /* every safe square is open: you win */
            secs = (now_ms() - start) / 1000;
            for (int y = 0; y < mi_h; y++)
                for (int x = 0; x < mi_w; x++) if (mi_mine[y][x]) mi_flag[y][x] = 1;
            mi_draw(-1, -1, 0, -1, -1);
            panel_say(MAD, "WHAT?! You found all my mines?!");
            pause_ms(1500);
            static char key[24];
            snprintf(key, sizeof key, "mines-%s", names[d]);
            r->title = "CLEARED!";
            r->good = 1;
            r->score = secs;
            r->score_name = "TIME";
            r->best_key = key;
            r->lower_is_better = 1;
            r->time_format = 1;
            snprintf(r->info, sizeof r->info, "%s field: %dx%d with %d mines", names[d], mi_w, mi_h, mi_n);
            r->mood = MAD;
            snprintf(r->says, sizeof r->says, "Grr! How did you find them all? Next time I'll hide them better!");
            return;
        }
    }
}

/* ================= BLOCKS (falling blocks) ================= */
#define BL_W 10
#define BL_H 20

/* Each piece is a 4x4 picture stored in 16 bits: bit (row*4 + col) */
static const unsigned short BL_PIECE[7] = {
    0x00F0,   /* I  ####       */
    0x0660,   /* O  ##  ##     */
    0x0270,   /* T  ### .#.    */
    0x0360,   /* S  .## ##.    */
    0x0630,   /* Z  ##. .##    */
    0x0170,   /* L  ### #..    */
    0x0470,   /* J  ### ..#    */
};
static const int BL_COLOR[7] = { 96, 93, 95, 92, 91, 33, 94 };
static int bl_board[BL_H][BL_W];                 /* 0 = empty, else the colour of a landed block */

static int bl_has(unsigned short p, int x, int y) {
    return x >= 0 && x < 4 && y >= 0 && y < 4 && (p >> (y * 4 + x)) & 1;
}

/* Turn a piece a quarter turn: the new (row y, col x) is the old (row 3-x, col y) */
static unsigned short bl_rotate(unsigned short p) {
    unsigned short r = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (bl_has(p, y, 3 - x)) r |= 1 << (y * 4 + x);
    return r;
}

/* Can piece p sit with its corner at (px, py)? (above the top is allowed) */
static int bl_fits(unsigned short p, int px, int py) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            if (!bl_has(p, x, y)) continue;
            int bx = px + x, by = py + y;
            if (bx < 0 || bx >= BL_W || by >= BL_H) return 0;
            if (by >= 0 && bl_board[by][bx]) return 0;
        }
    return 1;
}

/* The board, the falling piece, and its "ghost" (where it will land) */
static void bl_draw(unsigned short p, int px, int py, int color, int ghost_y) {
    for (int y = 0; y < BL_H; y++) {
        at(3 + y, 3);
        for (int x = 0; x < BL_W; x++) {
            int c = bl_board[y][x];
            if (bl_has(p, x - px, y - py)) c = color;
            if (c) printf("\033[%dm██", c);
            else if (bl_has(p, x - px, y - ghost_y)) printf("\033[%dm░░", color);
            else printf("\033[90m ·");
        }
        printf("\033[0m");
    }
}

static void bl_next(int type) {                   /* the "NEXT" box */
    for (int y = 0; y < 4; y++) {
        at(4 + y, 28);
        for (int x = 0; x < 4; x++)
            printf(bl_has(BL_PIECE[type], x, y) ? "\033[%dm██" : "\033[0m  ", BL_COLOR[type]);
        printf("\033[0m");
    }
}

static void play_blocks(struct result *r) {
    static const int fall_ms[] = { 800, 700, 600, 500, 420, 350, 280, 220, 170, 130, 100, 80, 70, 60 };
    static const int points[5] = { 0, 40, 100, 300, 1200 };   /* more lines at once = many more points */
    static const char *const help[] = {
        "A/D / arrows    move", "W / up          turn", "S / down        down faster",
        "SPACE           drop", "P pause  T talk  Q quit", "", NULL };
    static const char *const lines_say[5] = { "", "One line! Nice.", "Two lines! Good!",
                                              "THREE lines! Wow!", "FOUR LINES!!! Incredible!" };
    memset(bl_board, 0, sizeof bl_board);
    int type = rand() % 7, next_type = rand() % 7;
    unsigned short p = BL_PIECE[type];
    int px = 3, py = -1, score = 0, lines = 0, level = 1, found = 0;
    long best = best_get("blocks", &found);
    title_bar("BLOCKS", 96);
    box(2, 2, BL_W * 2, BL_H, 36, NULL);
    box(3, 26, 10, 4, 90, "NEXT");
    panel_help(help);
    panel_say(HAPPY, "Fill whole rows to clear them. Clear 10 rows for the next level!");
    bl_next(next_type);
    countdown(9, 3 + BL_W);
    box(2, 2, BL_W * 2, BL_H, 36, NULL);        /* "GO!" is wider than the field: fix the border */

    long next_fall = now_ms() + fall_ms[0], landed = 0;
    int dirty = 1;
    while (1) {
        if (dirty) {
            int gy = py;
            while (bl_fits(p, px, gy + 1)) gy++;
            bl_draw(p, px, py, BL_COLOR[type], gy);
            panel_stat(0, "LEVEL", 93, fmt("%d", level));
            panel_stat(1, "SCORE", 97, fmt("%d", score));
            panel_stat(2, "LINES", 96, fmt("%d", lines));
            panel_stat(3, "BEST", 93, found || score > best ? fmt("%ld", score > best ? score : best) : "-");
            set_chat_state("%s is on level %d with a score of %d. They cleared %d lines.", who_player(), level, score, lines);
            dirty = 0;
        }
        /* INPUT */
        int wait = next_fall - now_ms();
        int k = wait_key(wait < 20 ? wait : 20);
        int lock = 0;
        if (k) dirty = 1;
        if (is_quit(k)) { r->quit = 1; return; }
        if (k == 'p' || k == 27) {
            if (paused(9, 3)) { r->quit = 1; return; }
            box(2, 2, BL_W * 2, BL_H, 36, NULL);
            box(3, 26, 10, 4, 90, "NEXT");
            bl_next(next_type);
            next_fall = now_ms() + fall_ms[level - 1 < 13 ? level - 1 : 13];
        }
        if (is_left(k) && bl_fits(p, px - 1, py)) { px--; snd("move"); }
        if (is_right(k) && bl_fits(p, px + 1, py)) { px++; snd("move"); }
        if (is_down(k) && bl_fits(p, px, py + 1)) { py++; score += 1; }
        if (is_up(k)) {                                /* turn; near a wall, nudge it over */
            unsigned short t = bl_rotate(p);
            static const int kick[5] = { 0, -1, 1, -2, 2 };
            for (int i = 0; i < 5; i++)
                if (bl_fits(t, px + kick[i], py)) { p = t; px += kick[i]; snd("type"); break; }
        }
        if (k == ' ') {                                /* drop all the way */
            while (bl_fits(p, px, py + 1)) { py++; score += 2; }
            lock = 1;
        }

        /* UPDATE: fall one row when it's time */
        long now = now_ms();
        if (now >= next_fall) {
            if (bl_fits(p, px, py + 1)) py++;
            next_fall = now + fall_ms[level - 1 < 13 ? level - 1 : 13];
            dirty = 1;
        }
        /* a piece that can't fall gets half a second to slide, then it locks */
        if (!bl_fits(p, px, py + 1)) {
            if (!landed) landed = now;
            if (now - landed > 450) lock = 1;
        } else landed = 0;
        if (!lock) continue;

        snd("drop");
        int over = 0;
        for (int y = 0; y < 4; y++)                   /* the piece becomes part of the board */
            for (int x = 0; x < 4; x++)
                if (bl_has(p, x, y)) {
                    if (py + y < 0) over = 1;
                    else bl_board[py + y][px + x] = BL_COLOR[type];
                }
        int full[BL_H], n = 0;
        for (int y = 0; y < BL_H; y++) {
            full[y] = 1;
            for (int x = 0; x < BL_W; x++) if (!bl_board[y][x]) full[y] = 0;
            n += full[y];
        }
        if (n) {                                      /* flash the full rows, then remove them */
            snd("line");
            for (int f = 0; f < 3; f++) {
                for (int y = 0; y < BL_H; y++)
                    if (full[y]) {
                        at(3 + y, 3);
                        printf("\033[%dm", f % 2 ? 90 : 97);
                        for (int x = 0; x < BL_W; x++) printf("██");
                        printf("\033[0m");
                    }
                fflush(stdout);
                pause_ms(90);
            }
            for (int y = 0; y < BL_H; y++)
                if (full[y]) {
                    for (int yy = y; yy > 0; yy--) memcpy(bl_board[yy], bl_board[yy - 1], sizeof bl_board[0]);
                    memset(bl_board[0], 0, sizeof bl_board[0]);
                }
            lines += n;
            score += points[n] * level;
            panel_say(HAPPY, lines_say[n]);
            if (lines / 10 + 1 > level) {
                level = lines / 10 + 1;
                snd("level");
                panel_say(HAPPY, fmt("LEVEL %d! Things are speeding up!", level));
            }
        }
        type = next_type;                             /* the next piece comes in */
        next_type = rand() % 7;
        p = BL_PIECE[type];
        px = 3; py = -1; landed = 0;
        bl_next(next_type);
        dirty = 1;
        if (over || !bl_fits(p, px, py)) {
            for (int y = BL_H - 1; y >= 0; y--) {     /* the board fills up grey */
                at(3 + y, 3);
                printf("\033[90m");
                for (int x = 0; x < BL_W; x++) printf("▒▒");
                printf("\033[0m");
                fflush(stdout);
                pause_ms(35);
            }
            r->title = "GAME OVER";
            r->score = score;
            r->best_key = "blocks";
            snprintf(r->info, sizeof r->info, "level %d     %d lines", level, lines);
            r->mood = SAD;
            snprintf(r->says, sizeof r->says, "%s", lines >= 20 ? "What a game! You stacked like a pro!"
                                                                : "The blocks reached the top! Try again?");
            return;
        }
    }
}

/* ================= PONG ================= */
/* vs BoB: win a match (first to 5) to reach the next level; there are 5
   levels and BoB gets faster on each one. The difficulty you pick makes
   him faster or slower from the start. 2 players: W/S and the arrows. */
#define PO_W 44
#define PO_H 18
#define PO_PAD 4

static void po_paddle(int x, int top, int color) {
    for (int y = 0; y < PO_H; y++)
        put(3 + y, 3 + x, color, y >= top && y < top + PO_PAD ? "█" : " ");
}

/* what is at (x, y) when there is no ball: the dotted middle line, or nothing */
static void po_erase(int x, int y) {
    put(3 + y, 3 + x, 90, x == PO_W / 2 && y % 2 == 0 ? "│" : " ");
}

static void po_field(void) {
    blank(3, 3, PO_W, PO_H);
    for (int y = 0; y < PO_H; y++) po_erase(PO_W / 2, y);
}

/* the big score under BoB */
static void po_score(int left, int right, const char *lname, const char *rname) {
    blank(16, PCOL, 31, 6);
    const char *s = fmt("%d-%d", left, right);
    big_text(16, PCOL + (31 - big_width(s, 2)) / 2, s, 2, SKY);
    put(21, PCOL + 4, 96, lname);
    put(21, PCOL + 27 - (int)strlen(rname), 91, rname);
}

/* Where will the ball be when it reaches BoB's side? (follow its bounces) */
static int po_predict(int bx, int by, int vx, int vy) {
    while (bx < PO_W - 2 && vx > 0) {
        int ny = by + vy;
        if (ny < 0 || ny >= PO_H) { vy = -vy; ny = by + vy; }
        by = ny;
        bx += vx;
    }
    return by;
}

static void play_pong(struct result *r) {
    static const char *const bob_scores[] = { "Ha! Too slow!", "My point! Hehe.", "Did you even see it?",
                                              "Easy peasy!" };
    static const char *const you_score[] = { "Hey! Lucky shot...", "Grr. I wasn't ready!", "Okay, that was good.",
                                             "No fair!" };
    int mode = choose_mode("PONG", 94, "Left player: W/S      Right player: arrows up/down");
    if (mode < 0) { r->quit = 1; return; }
    int two = mode == TWO_PLAYERS;
    const char *rname = two ? "P2" : "BoB", *lname = two ? "P1" : you_label("YOU");

    clear_screen();
    title_bar("PONG", 94);
    box(2, 2, PO_W, PO_H, 34, NULL);
    put(22, 3, 90, two ? "P1: W/S  P2: arrows  P pause  T talk  Q quit" : "W/S or arrows  move   P pause  T talk  Q quit");
    int level = 1, total = 0;
    int levels = two ? 1 : 5;
    while (level <= levels) {
        int me = 0, bob = 0, serve = 1;
        int my = PO_H / 2 - 2, bo = my;
        int skill = level - 1 + mode * 2;               /* 0 .. 8: how good BoB is */
        if (two) skill = 0;
        po_field();
        if (!two) {
            const char *t = fmt("LEVEL %d", level);
            big_text(8, 3 + PO_W / 2 - big_width(t, 1) / 2, t, 1, GOLD);
            panel_say(SMUG, level == 1 ? "Ping-pong! First to 5 wins. I'm warming up..."
                                       : fmt("Level %d. I'm getting faster! Ready?", level));
            panel_stat(0, "LEVEL", 93, fmt("%d of 5", level));
            panel_stat(1, "BoB", 91, fmt("%s", bar(skill + 1, 9, 6)));
            panel_stat(2, "MODE", 37, mode == 0 ? "easy" : mode == 1 ? "normal" : "hard");
        } else {
            panel_say(HAPPY, "Two players! First to 5 wins. I'll be the referee!");
            panel_stat(0, "MATCH", 93, "first to 5");
        }
        po_score(me, bob, lname, rname);
        pause_ms(1300);
        po_field();
        countdown(9, 3 + PO_W / 2);

        while (me < 5 && bob < 5) {                  /* one point */
            if (two) set_chat_state("2 players (P1 left, P2 right), you are the referee. Score P1 %d - %d P2, first to 5.", me, bob);
            else set_chat_state("You (BoB) play against %s, level %d of 5 (%s mode), first to 5 points wins. "
                                "Their paddle is on the left, yours on the right. %s",
                                who_player(), level, mode == 0 ? "easy" : mode == 1 ? "normal" : "hard", score_words(me, bob, "point", "points", 0));
            int bx = PO_W / 2, by = PO_H / 2 + rand() % 5 - 2, vx = serve, vy = rand() % 2 ? 1 : -1;
            int ball_every = level >= 3 || mode == 2 ? 3 : 4, hits = 0, tick = 0, point = 0;
            int bob_every = 7 - skill; if (bob_every < 1) bob_every = 1;
            int err = 0;
            po_field();
            po_paddle(0, my, 96);
            po_paddle(PO_W - 1, bo, 91);
            put(3 + by, 3 + bx, 97, "■");
            pause_ms(600);
            long next = now_ms();
            while (!point) {
                /* INPUT */
                next += 20;
                int k;
                while ((k = wait_key(next - now_ms())) != 0) {
                    if (is_quit(k)) { r->quit = 1; return; }
                    if (k == 'p' || k == 27) {
                        if (paused(8, 12)) { r->quit = 1; return; }
                        box(2, 2, PO_W, PO_H, 34, NULL);
                        po_field();
                        next = now_ms();
                    }
                    int step = two ? 2 : 1;
                    if (two) {                        /* P1 W/S, P2 arrows */
                        if (k == 'w') my -= step;
                        if (k == 's') my += step;
                        if (k == KUP) bo -= step;
                        if (k == KDOWN) bo += step;
                    } else {
                        if (is_up(k)) my--;
                        if (is_down(k)) my++;
                    }
                    if (my < 0) my = 0;
                    if (my > PO_H - PO_PAD) my = PO_H - PO_PAD;
                    if (bo < 0) bo = 0;
                    if (bo > PO_H - PO_PAD) bo = PO_H - PO_PAD;
                }

                /* UPDATE */
                tick++;
                if (!two && tick % bob_every == 0) {  /* BoB moves to where the ball will be */
                    int want = (vx > 0 ? po_predict(bx, by, vx, vy) + err : PO_H / 2) - PO_PAD / 2;
                    if (want < bo && bo > 0) bo--;
                    if (want > bo && bo < PO_H - PO_PAD) bo++;
                }
                int ox = bx, oy = by;
                if (tick % ball_every == 0) {
                    int ny = by + vy;
                    if (ny < 0 || ny >= PO_H) { vy = -vy; ny = by + vy; snd("bounce"); }    /* top/bottom wall */
                    int nx = bx + vx;
                    if (nx == 0 || nx == PO_W - 1) {                          /* at a paddle */
                        int top = nx == 0 ? my : bo;
                        if (ny >= top && ny < top + PO_PAD) {                 /* hit: bounce back */
                            snd("hit");
                            vx = -vx;
                            nx = bx + vx;
                            int off = ny - top;               /* where it hit the paddle aims it */
                            if (off == 0) vy = -1;
                            else if (off == PO_PAD - 1) vy = 1;
                            else if (rand() % 3 == 0) vy = 0;
                            else if (vy == 0) vy = rand() % 2 ? 1 : -1;
                            hits++;
                            if (hits % 4 == 0 && ball_every > 2) ball_every--;   /* rallies speed up */
                            if (vx > 0) {             /* BoB guesses a bit wrong; less on hard */
                                int e = 8 - skill; if (e < 1) e = 1;
                                err = rand() % (e + 1) - e / 2;
                            }
                        } else point = nx == 0 ? 2 : 1;                     /* missed */
                    }
                    if (!point) { bx = nx; by = ny; }
                }

                /* DRAW */
                if (ox != bx || oy != by) po_erase(ox, oy);
                if (!point) put(3 + by, 3 + bx, 97, "■");
                po_paddle(0, my, 96);
                po_paddle(PO_W - 1, bo, 91);
            }
            po_erase(bx, by);
            if (point == 1) {
                snd("point");
                me++;
                serve = 1;
                panel_say(two ? HAPPY : MAD, two ? "Point for P1!" : PICK(you_score));
            } else {
                snd(two ? "point" : "bobpoint");
                bob++;
                serve = -1;
                panel_say(two ? HAPPY : SMUG, two ? "Point for P2!" : PICK(bob_scores));
            }
            po_score(me, bob, lname, rname);
            pause_ms(800);
        }
        total += me;
        if (two) {
            r->title = me == 5 ? "P1 WINS!" : "P2 WINS!";
            r->good = 1;
            r->score = -1;
            snprintf(r->info, sizeof r->info, "P1 %d  -  %d P2", me, bob);
            r->mood = HAPPY;
            snprintf(r->says, sizeof r->says, "What a match! Well played, both of you!");
            return;
        }
        if (bob == 5) {
            r->title = "BOB WINS";
            r->score = (level - 1) * 10 + total;
            r->best_key = "pong";
            snprintf(r->info, sizeof r->info, "you reached level %d of 5   (%s)", level,
                     mode == 0 ? "easy" : mode == 1 ? "normal" : "hard");
            r->mood = SMUG;
            snprintf(r->says, sizeof r->says, "%s", level >= 3 ? "Phew, that was close! But I'm still the champ!"
                                                                : "Hehe! I win! Want a rematch?");
            return;
        }
        if (level < 5) {
            panel_say(MAD, "Grr! You won this one. Next level I'll be FASTER!");
            pause_ms(1600);
        }
        level++;
    }
    r->title = "CHAMPION!";
    r->good = 1;
    r->score = 50 + total;
    r->best_key = "pong";
    snprintf(r->info, sizeof r->info, "you beat all 5 levels   (%s)", mode == 0 ? "easy" : mode == 1 ? "normal" : "hard");
    r->mood = SAD;
    snprintf(r->says, sizeof r->says, "You beat me at my fastest... You are the PONG CHAMPION!");
}

/* ================= TIC TAC TOE ================= */
/* vs BoB: first to 3 wins on a level, then BoB gets smarter
   (easy -> normal -> hard). You choose where to start. */
static char tt[9];                                /* ' ', 'X' or 'O' */
#define TT_R0 6                                   /* top left corner of the board */
#define TT_C0 13

/* 'X' or 'O' if someone has 3 in a row (line gets the 3 squares),
   'D' if the board is full (a draw), else 0 */
static int tt_winner(int *line) {
    static const int L[8][3] = { {0,1,2}, {3,4,5}, {6,7,8}, {0,3,6},
                                 {1,4,7}, {2,5,8}, {0,4,8}, {2,4,6} };
    for (int i = 0; i < 8; i++) {
        char a = tt[L[i][0]];
        if (a != ' ' && a == tt[L[i][1]] && a == tt[L[i][2]]) {
            if (line) memcpy(line, L[i], sizeof L[i]);
            return a;
        }
    }
    for (int i = 0; i < 9; i++) if (tt[i] == ' ') return 0;
    return 'D';
}

/* Draw square i. Big X and O made of blocks. */
static void tt_cell(int i, int cursor, int color_override) {
    static const char *const X[3] = { "▀▄ ▄▀", "  █  ", "▄▀ ▀▄" };
    static const char *const O[3] = { "▄▀▀▀▄", "█   █", "▀▄▄▄▀" };
    int row = TT_R0 + (i / 3) * 4, col = TT_C0 + (i % 3) * 8;
    int color = tt[i] == 'X' ? 96 : tt[i] == 'O' ? 91 : 37;
    if (color_override) color = color_override;
    const char *cur = !cursor ? "" : tt[i] == ' ' ? "\033[100m" : "\033[7m";   /* the cursor */
    for (int y = 0; y < 3; y++) {
        at(row + y, col);
        printf("%s\033[1;%dm %s \033[0m", cur, color,
               tt[i] == 'X' ? X[y] : tt[i] == 'O' ? O[y] : "     ");
    }
}

static void tt_board(int cur) {
    for (int i = 0; i < 9; i++) tt_cell(i, i == cur, 0);
    for (int y = 0; y < 11; y++) {                /* the lines between the squares */
        if (y == 3 || y == 7) put(TT_R0 + y, TT_C0, 90, "───────┼───────┼───────");
        else { put(TT_R0 + y, TT_C0 + 7, 90, "│"); put(TT_R0 + y, TT_C0 + 15, 90, "│"); }
    }
}

/* minimax: try every move to the end. +10 = O (BoB) wins, -10 = X wins */
static int tt_minimax(char who, int depth) {
    int w = tt_winner(NULL);
    if (w == 'O') return 10 - depth;
    if (w == 'X') return depth - 10;
    if (w == 'D') return 0;
    int best = who == 'O' ? -100 : 100;
    for (int i = 0; i < 9; i++) {
        if (tt[i] != ' ') continue;
        tt[i] = who;
        int s = tt_minimax(who == 'O' ? 'X' : 'O', depth + 1);
        tt[i] = ' ';
        if (who == 'O' ? s > best : s < best) best = s;
    }
    return best;
}

static int tt_random(void) {
    int i;
    do i = rand() % 9; while (tt[i] != ' ');
    return i;
}

static int tt_find_win(char who) {               /* a square where who wins at once, or -1 */
    for (int i = 0; i < 9; i++) {
        if (tt[i] != ' ') continue;
        tt[i] = who;
        int w = tt_winner(NULL);
        tt[i] = ' ';
        if (w == who) return i;
    }
    return -1;
}

/* BoB's move. level 0 easy, 1 normal, 2 hard */
static int tt_bob_move(int level) {
    int i;
    if (level == 0) {                             /* easy: half the time just random */
        if (rand() % 2 == 0) return tt_random();
        i = tt_find_win('O');
        return i >= 0 ? i : tt_random();
    }
    if (level == 1) {                             /* normal: win, block, middle, random */
        if ((i = tt_find_win('O')) >= 0) return i;
        if ((i = tt_find_win('X')) >= 0) return i;
        if (tt[4] == ' ') return 4;
        return tt_random();
    }
    int os = 0;                                   /* hard: the best move (minimax)... */
    for (int j = 0; j < 9; j++) os += tt[j] == 'O';
    if (os == 0 && rand() % 100 < 30) return tt_random();   /* ...but his first move is sometimes a guess */
    int best = -1000, n = 0, picks[9];
    for (int j = 0; j < 9; j++) {
        if (tt[j] != ' ') continue;
        tt[j] = 'O';
        int s = tt_minimax('X', 1);
        tt[j] = ' ';
        if (s > best) { best = s; n = 0; }
        if (s == best) picks[n++] = j;
    }
    return picks[rand() % n];
}

static void play_tictac(struct result *r) {
    static const char *const LV[3] = { "EASY", "NORMAL", "HARD" };
    static const char *const thinking[] = { "Hmm, let me think...", "Where should I go...", "Aha, I know!",
                                            "Let me see..." };
    int mode = choose_mode("TIC TAC TOE", 91, "Both players use the same keys, taking turns.");
    if (mode < 0) { r->quit = 1; return; }
    int two = mode == TWO_PLAYERS;
    int level = two ? 0 : mode, you = 0, bob = 0, draws = 0, wins = 0, o_starts = 0;
    const char *xname = two ? "P1" : you_label("YOU"), *oname = two ? "P2" : "BoB";
    clear_screen();
    title_bar("TIC TAC TOE", 91);
    box(TT_R0 - 1, TT_C0 - 2, 25, 11, 90, NULL);
    static const char *const help[] = { "WASD / arrows   move", "SPACE / ENTER   place", "1-9             a square",
                                        "T               talk to BoB", "Q               quit", NULL };
    panel_help(help);
    int new_level = 1;
    while (1) {                                   /* one round */
        memset(tt, ' ', sizeof tt);
        int cur = 4, w = 0, line[3];
        tt_board(cur);
        panel_stat(0, two ? "MATCH" : "LEVEL", 93, two ? "first to 3" : LV[level]);
        panel_stat(1, fmt("%s (X)", xname), 96, fmt("%d", you));
        panel_stat(2, fmt("%s (O)", oname), 91, fmt("%d", bob));
        panel_stat(3, "DRAWS", 37, fmt("%d", draws));
        if (new_level && !two) {
            const char *t = LV[level];
            big_text(19, TT_C0 + 11 - big_width(t, 1) / 2, t, 1, GOLD);
            panel_say(level == 2 ? SMUG : HAPPY,
                      level == 0 ? "Beat me 3 times and I'll get smarter!"
                      : level == 1 ? "Okay, now I'm paying attention. First to 3!"
                                   : "HARD mode. I see every move now... hehe.");
            pause_ms(1400);
            blank(19, 3, 44, 3);
            new_level = 0;
        } else if (two) panel_say(HAPPY, "P1 is X, P2 is O. First to 3 wins!");
        char turn = o_starts ? 'O' : 'X';
        while (!w) {
            blank(19, 3, 44, 1);
            if (turn == 'O' && !two) {            /* BoB's turn */
                center(19, 3, 44, 91, "BoB is thinking...");
                panel_say(HAPPY, PICK(thinking));
                tt_board(-1);
                fflush(stdout);
                pause_ms(500 + rand() % 500);
                tt[tt_bob_move(level)] = 'O';
            } else {                              /* a human's turn */
                center(19, 3, 44, turn == 'X' ? 96 : 91, two ? fmt("%s's turn (%c)", turn == 'X' ? "P1" : "P2", turn)
                                                              : "Your turn!");
                while (1) {
                    tt_board(cur);
                    char bs[40];
                    for (int i = 0; i < 9; i++) { bs[i * 2] = tt[i] == ' ' ? '.' : tt[i]; bs[i * 2 + 1] = i % 3 == 2 ? '/' : ' '; }
                    bs[18] = '\0';
                    if (two) set_chat_state("SCORE: P1 %d, P2 %d, draws %d (first to 3 wins). 2 players: P1 is X, P2 is O, "
                                            "you are the referee. Board (rows split by /): %s", you, bob, draws, bs);
                    else set_chat_state("Rounds won on this level (first to 3 wins): %s. Draws: %d. Rounds won by "
                                        "the player in total: %d. You (BoB) are O, %s is X, your level is %s. "
                                        "Board (rows split by /): %s", score_words(you, bob, "round", "rounds", 0), draws, wins,
                                        who_player(), LV[level], bs);
                    int k = wait_key(100000);
                    if (is_quit(k)) { r->quit = 1; return; }
                    if (k == 't') {                   /* talk to BoB, then draw everything again */
                        bob_chat();
                        box(TT_R0 - 1, TT_C0 - 2, 25, 11, 90, NULL);
                        center(19, 3, 44, turn == 'X' ? 96 : 91, two ? fmt("%s's turn (%c)", turn == 'X' ? "P1" : "P2", turn)
                                                                      : "Your turn!");
                        continue;
                    }
                    if (is_up(k) && cur > 2) cur -= 3;
                    if (is_down(k) && cur < 6) cur += 3;
                    if (is_left(k) && cur % 3 > 0) cur--;
                    if (is_right(k) && cur % 3 < 2) cur++;
                    if (is_up(k) || is_down(k) || is_left(k) || is_right(k)) snd("move");
                    if (k >= '1' && k <= '9') { cur = k - '1'; k = ' '; }
                    if (is_enter(k) && tt[cur] == ' ') { tt[cur] = turn; break; }
                }
            }
            snd(turn == 'X' ? "piece" : "drop");     /* an X or an O lands */
            tt_board(turn == 'O' && !two ? -1 : cur);
            w = tt_winner(line);
            turn = turn == 'X' ? 'O' : 'X';
        }
        blank(19, 3, 44, 1);
        if (w != 'D')                             /* the winning line blinks */
            for (int f = 0; f < 6; f++) {
                for (int i = 0; i < 3; i++) tt_cell(line[i], 0, f % 2 ? 0 : 93);
                fflush(stdout);
                pause_ms(150);
            }
        if (w == 'X') { you++; wins++; snd("point"); }
        else if (w == 'O') { bob++; snd(two ? "point" : "bobpoint"); }
        else { draws++; snd("bounce"); }
        panel_stat(1, fmt("%s (X)", xname), 96, fmt("%d", you));
        panel_stat(2, fmt("%s (O)", oname), 91, fmt("%d", bob));
        panel_stat(3, "DRAWS", 37, fmt("%d", draws));
        if (two) panel_say(HAPPY, w == 'D' ? "A draw! Nobody wins this one." : fmt("%s wins the round!", w == 'X' ? "P1" : "P2"));
        else panel_say(w == 'X' ? MAD : w == 'O' ? SMUG : HAPPY,
                       w == 'X' ? "Grr! You got me!" : w == 'O' ? "Hehe! Three in a row!" : "A draw! Nobody wins.");
        if (you == 3 || bob == 3) {
            pause_ms(1200);
            if (two) {
                r->title = you == 3 ? "P1 WINS!" : "P2 WINS!";
                r->good = 1;
                r->score = -1;
                snprintf(r->info, sizeof r->info, "P1 %d  -  %d P2     draws %d", you, bob, draws);
                r->mood = HAPPY;
                snprintf(r->says, sizeof r->says, "Good game, both of you!");
                return;
            }
            if (bob == 3) {
                r->title = "BOB WINS";
                r->score = wins;
                r->best_key = "tictac";
                snprintf(r->info, sizeof r->info, "BoB won on %s     your wins: %d", LV[level], wins);
                r->mood = SMUG;
                snprintf(r->says, sizeof r->says, "Hehe! Tic tac toe is MY game. Rematch?");
                return;
            }
            if (level == 2) {
                r->title = "CHAMPION!";
                r->good = 1;
                r->score = wins;
                r->best_key = "tictac";
                snprintf(r->info, sizeof r->info, "you beat BoB on HARD!     wins: %d", wins);
                r->mood = SAD;
                snprintf(r->says, sizeof r->says, "You beat me on HARD?! Nobody does that! You're the champion.");
                return;
            }
            level++;
            you = bob = draws = 0;
            new_level = 1;
        } else {
            center(19, 3, 44, 90, "press a key for the next round");
            flush_keys();
            int k;
            while ((k = wait_key(100000)) == 0) { }
            if (is_quit(k)) { r->quit = 1; return; }
        }
        o_starts = !o_starts;                     /* take turns starting */
    }
}

/* ================= GUESS ================= */
/* 3 rounds. In each round you find BoB's secret number, then BoB finds
   yours (you answer "higher", "lower" or "correct"). Fewest tries in all
   wins. Difficulty: how cleverly BoB guesses. 2 players: you take turns
   hiding a number (typed secretly) and guessing. */
#define GU_LOG 7
static char gu_log[GU_LOG][48];
static int gu_logc[GU_LOG], gu_nlog;

static void gu_draw_log(void) {
    blank(13, 3, 44, GU_LOG);
    for (int i = 0; i < gu_nlog; i++) put(13 + i, 5, gu_logc[i], gu_log[i]);
}

static void gu_add(int color, const char *text) {
    if (gu_nlog == GU_LOG) {                      /* full: scroll up */
        memmove(gu_log, gu_log + 1, sizeof gu_log[0] * (GU_LOG - 1));
        memmove(gu_logc, gu_logc + 1, sizeof gu_logc[0] * (GU_LOG - 1));
        gu_nlog--;
    }
    snprintf(gu_log[gu_nlog], sizeof gu_log[0], "%s", text);
    gu_logc[gu_nlog++] = color;
    gu_draw_log();
}

static char gu_top[100];                         /* the title line, kept to draw it again */
static int gu_topc = 37;

static void gu_screen(const char *top, int color) {
    snprintf(gu_top, sizeof gu_top, "%s", top);  /* a copy: fmt() texts get reused */
    gu_topc = color;
    blank(3, 3, 44, 19);
    center(3, 3, 44, color, top);
    gu_nlog = 0;
}

/* after talking to BoB or a pause: draw the title and the list of tries again */
static void gu_redraw(void) {
    blank(3, 3, 44, 19);
    center(3, 3, 44, gu_topc, gu_top);
    gu_draw_log();
}

/* What BoB's AI knows about Guess, updated after every try:
   tries before this part (a = player/P1, b = BoB/P2) + tries in this part. */
static int gu_rnd, gu_mx, gu_2p, gu_a_done, gu_b_done, gu_now, gu_now_b;

static void gu_tell_bob(void) {
    int a = gu_a_done + (gu_now_b ? 0 : gu_now), b = gu_b_done + (gu_now_b ? gu_now : 0);
    if (gu_2p) set_chat_state("2 players take turns hiding and finding a number (1-%d), you are the referee. "
                              "Round %d of 3, %s is finding the number now. Tries so far: P1 %d, P2 %d "
                              "(fewer tries wins).", gu_mx, gu_rnd, gu_now_b ? "P2" : "P1", a, b);
    else set_chat_state("Round %d of 3 (numbers 1-%d). %s Whoever needs fewer tries in total wins. "
                        "Tries so far: %s", gu_rnd, gu_mx,
                        gu_now_b ? "Now you (BoB) are finding the player's secret number."
                                 : "Now the player is finding your (BoB's) secret number.",
                        score_words(a, b, "try", "tries", 1));
}

/* T talks to BoB, P pauses. Returns 1 if the player quit from the pause box. */
static int gu_talk_or_pause(int k) {
    if (k == 't') bob_chat();
    else if (paused(8, 12)) return 1;
    gu_redraw();
    return 0;
}

/* Type a number 1..max (shown in big digits, or as *** if secret).
   Returns 0 if the player quit. */
static int gu_read(int max, int secret, const char *prompt_in, int *out) {
    char prompt[100];                             /* a copy: the chat uses fmt() too */
    snprintf(prompt, sizeof prompt, "%s", prompt_in);
    char buf[4] = "";
    int len = 0;
    while (1) {
        blank(5, 3, 44, 7);
        center(5, 3, 44, 37, prompt);
        char shown[4];
        for (int i = 0; i < len; i++) shown[i] = secret ? '-' : buf[i];
        shown[len] = '\0';
        const char *s = len ? shown : "?";
        big_text(7, 3 + 22 - big_width(s, 2) / 2, s, 2, secret ? SKY : GOLD);
        int k = wait_key(100000);
        if (is_quit(k) || k == 27) return 0;
        if (k == 't' || k == 'p') { if (gu_talk_or_pause(k)) return 0; continue; }
        if ((k == 127 || k == 8) && len > 0) buf[--len] = '\0';
        if (isdigit(k) && k < 256 && len < 3) { buf[len++] = k; buf[len] = '\0'; }
        if ((k == '\r' || k == '\n') && len > 0) {
            int v = atoi(buf);
            if (v >= 1 && v <= max) { *out = v; return 1; }
            panel_say(SMUG, fmt("Between 1 and %d, please!", max));
            len = 0; buf[0] = '\0';
        }
    }
}

/* A human guesses a secret number. Returns the tries, 0 = quit. */
static int gu_human_guesses(int secret, int max, const char *who, int vs_bob) {
    static const char *const higher[] = { "Higher!", "Nope. Go higher!", "Too small!", "Higher, higher!" };
    static const char *const lower[] = { "Lower!", "Nope. Go lower!", "Too big!", "Lower, lower!" };
    int tries = 0;
    while (1) {
        int g;
        if (!gu_read(max, 0, fmt("%s, type a guess and press ENTER (1-%d)", who, max), &g)) return 0;
        tries++;
        gu_now = tries;                           /* tell BoB the new number of tries */
        gu_tell_bob();
        if (g < secret) {
            snd("huh");
            gu_add(93, fmt("#%-2d  %3d   ↑ higher", tries, g));
            panel_say(vs_bob ? SMUG : HAPPY, PICK(higher));
        } else if (g > secret) {
            snd("back");
            gu_add(93, fmt("#%-2d  %3d   ↓ lower", tries, g));
            panel_say(vs_bob ? SMUG : HAPPY, PICK(lower));
        } else {
            snd("level");
            gu_add(92, fmt("#%-2d  %3d   YES! found in %d tries", tries, g, tries));
            return tries;
        }
    }
}

static void play_guess(struct result *r) {
    static const int maxes[3] = { 50, 100, 200 };
    int mode = choose_mode("GUESS", 96, "P1 hides a number, P2 finds it, then swap.");
    if (mode < 0) { r->quit = 1; return; }
    int two = mode == TWO_PLAYERS;
    const char *aname = two ? "P1" : you_label("YOU"), *bname = two ? "P2" : "BoB";
    int a_total = 0, b_total = 0;
    clear_screen();
    title_bar("GUESS", 96);
    box(2, 2, 44, 19, 36, NULL);
    static const char *const help[] = { "0-9, ENTER      guess", "BACKSPACE       fix a digit", "",
                                        "When BoB guesses:", "W / H / up      higher", "S / L / down    lower",
                                        "ENTER / C       correct!", };
    static const char *const help2[] = { "0-9, ENTER      type a number", "BACKSPACE       fix a digit",
                                         "P pause  T talk  Q quit", NULL };
    if (two) panel_help(help2);
    else {
        for (int i = 0; i < 7; i++) put(16 + i, PCOL, 90, help[i]);
        put(23, PCOL, 90, "P pause  T talk to BoB");
    }

    for (int round = 0; round < 3; round++) {
        int max = maxes[round];
        panel_stat(0, "ROUND", 93, fmt("%d of 3", round + 1));
        panel_stat(1, "NUMBERS", 37, fmt("1 - %d", max));
        panel_stat(2, fmt("%s tries", aname), 96, fmt("%d", a_total));
        panel_stat(3, fmt("%s tries", bname), 91, fmt("%d", b_total));
        gu_rnd = round + 1; gu_mx = max; gu_2p = two;          /* for BoB's AI */
        gu_a_done = a_total; gu_b_done = b_total; gu_now = 0; gu_now_b = 0;
        gu_tell_bob();

        /* --- part 1: A finds B's number --- */
        int secret;
        if (two) {
            gu_screen(fmt("ROUND %d:  P2 hides a number, P1 finds it", round + 1), 96);
            panel_say(HAPPY, "P2, type your secret number. P1, no peeking!");
            if (!gu_read(max, 1, fmt("P2: type a secret number (1-%d)", max), &secret)) { r->quit = 1; return; }
        } else {
            gu_screen(fmt("ROUND %d:  find BoB's number (1-%d)", round + 1, max), 96);
            secret = rand() % max + 1;
            panel_say(SMUG, "I'm thinking of a number... you'll never find it!");
        }
        int t = gu_human_guesses(secret, max, aname, !two);
        if (!t) { r->quit = 1; return; }
        a_total += t;
        panel_stat(2, fmt("%s tries", aname), 96, fmt("%d", a_total));
        panel_say(two ? HAPPY : (t <= 5 ? MAD : SAD), two ? fmt("P1 found it in %d tries!", t)
                  : t <= 5 ? "WHAT? So fast?! Did you peek?" : fmt("Okay, you found it in %d tries.", t));
        center(21, 3, 44, 90, "press a key");
        flush_keys();
        while (wait_key(100000) == 0) { }

        /* --- part 2: B finds A's number --- */
        gu_a_done = a_total; gu_now = 0; gu_now_b = 1;
        gu_tell_bob();
        if (two) {
            gu_screen(fmt("ROUND %d:  P1 hides a number, P2 finds it", round + 1), 91);
            panel_say(HAPPY, "Now P1 hides one. P2, look away!");
            if (!gu_read(max, 1, fmt("P1: type a secret number (1-%d)", max), &secret)) { r->quit = 1; return; }
            t = gu_human_guesses(secret, max, "P2", 0);
            if (!t) { r->quit = 1; return; }
        } else {
            gu_screen(*player_name() ? fmt("ROUND %d:  BoB finds %s's number", round + 1, you_label(""))
                                     : fmt("ROUND %d:  BoB finds YOUR number", round + 1), 91);
            center(6, 3, 44, 97, fmt("Think of a number from 1 to %d.", max));
            center(8, 3, 44, 37, "Don't tell me! Press ENTER when you have it.");
            panel_say(HAPPY, "Your turn to hide one. I'll find it fast!");
            int k;
            while (!is_enter(k = wait_key(100000))) if (is_quit(k)) { r->quit = 1; return; }
            int lo = 1, hi = max, cheat = 0;
            t = 0;
            while (1) {
                if (lo > hi) { cheat = 1; break; }
                /* easy: guesses anywhere in the range; normal: near the middle; hard: exactly the middle */
                int pct = mode == 0 ? 15 + rand() % 71 : mode == 1 ? 35 + rand() % 31 : 50;
                int g = lo + (hi - lo) * pct / 100;
                t++;
                gu_now = t;                           /* tell BoB's AI too */
                gu_tell_bob();
                panel_say(HAPPY, t == 1 ? "Let me think..." : PICK(((const char *const[]){ "Hmm...", "I've got it!", "This time for sure!" })));
                blank(5, 3, 44, 7);
                center(5, 3, 44, 37, "BoB asks: is it...");
                char s[16];                            /* its own copy: the chat uses fmt() too */
                snprintf(s, sizeof s, "%d?", g);
                pause_ms(500);
                big_text(7, 3 + 22 - big_width(s, 2) / 2, s, 2, FIRE);
                snd("huh");                           /* BoB asks */
                center(21, 3, 44, 90, "↑ higher     ↓ lower     ENTER correct!");
                int ans = 0;
                while (!ans) {
                    k = wait_key(100000);
                    if (is_quit(k)) { r->quit = 1; return; }
                    if (k == 't' || k == 'p') {           /* talk or pause, then show the question again */
                        if (gu_talk_or_pause(k)) { r->quit = 1; return; }
                        center(5, 3, 44, 37, "BoB asks: is it...");
                        big_text(7, 3 + 22 - big_width(s, 2) / 2, s, 2, FIRE);
                        center(21, 3, 44, 90, "↑ higher     ↓ lower     ENTER correct!");
                    }
                    if (is_up(k) || k == 'h') ans = 'h';
                    if (is_down(k) || k == 'l') ans = 'l';
                    if (k == '\r' || k == '\n' || k == 'c') ans = 'c';
                }
                blank(21, 3, 44, 1);
                if (ans == 'h') { lo = g + 1; gu_add(93, fmt("#%-2d  %3d   you said: higher", t, g)); }
                if (ans == 'l') { hi = g - 1; gu_add(93, fmt("#%-2d  %3d   you said: lower", t, g)); }
                if (ans == 'c') { snd("level"); gu_add(92, fmt("#%-2d  %3d   CORRECT! BoB found it", t, g)); break; }
            }
            if (cheat) {
                gu_add(91, "No number fits your answers!");
                panel_say(MAD, "HEY! No number fits what you said. You cheated! This round is mine.");
                t = 1;
            } else panel_say(t <= 5 ? SMUG : SAD, t <= 5 ? fmt("Found it in %d tries! Hehe.", t)
                                                       : fmt("Phew, %d tries. You picked a sneaky one!", t));
        }
        b_total += t;
        panel_stat(3, fmt("%s tries", bname), 91, fmt("%d", b_total));
        center(21, 3, 44, 90, "press a key");
        flush_keys();
        while (wait_key(100000) == 0) { }
    }

    snprintf(r->info, sizeof r->info, "%s %d tries   -   %s %d tries", aname, a_total, bname, b_total);
    r->score = -1;
    if (two) {
        r->title = a_total < b_total ? "P1 WINS!" : a_total > b_total ? "P2 WINS!" : "DRAW";
        r->good = 1;
        r->mood = HAPPY;
        snprintf(r->says, sizeof r->says, "Fewest tries wins. Good guessing, both of you!");
        return;
    }
    if (a_total < b_total) {
        r->title = "YOU WIN!";
        r->good = 1;
        r->score = a_total;
        r->score_name = "TRIES";
        r->best_key = "guess";
        r->lower_is_better = 1;
        r->mood = MAD;
        snprintf(r->says, sizeof r->says, "You needed fewer tries than me?! Are you a mind reader?");
    } else {
        r->title = a_total == b_total ? "DRAW" : "BOB WINS";
        r->good = a_total == b_total;
        r->mood = a_total == b_total ? HAPPY : SMUG;
        snprintf(r->says, sizeof r->says, "%s", a_total == b_total ? "A tie! We're both great guessers."
                                                                    : "Hehe! I found your numbers faster!");
    }
}

/* ================= CHESS ================= */
/* The board is 64 squares: 0 = a8 (top left) ... 63 = h1 (bottom right).
   Pieces are numbers: 1 pawn, 2 knight, 3 bishop, 4 rook, 5 queen, 6 king.
   White pieces are positive, black pieces negative, 0 = empty.
   BoB thinks by trying moves a few turns ahead ("search") and scoring the
   positions he could reach ("evaluate"): more pieces + better squares = better. */
enum { PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING };
struct pos {
    signed char b[64];
    int side;               /* 1 = white to move, -1 = black */
    int castle;             /* 1 white short, 2 white long, 4 black short, 8 black long */
    int ep;                 /* en passant square (a pawn just jumped over it), or -1 */
};
struct move { signed char from, to, promo; };

static const int CH_VALUE[7] = { 0, 100, 320, 330, 500, 900, 0 };
static const char CH_LETTER[7] = { ' ', 'P', 'N', 'B', 'R', 'Q', 'K' };

static void ch_start(struct pos *p) {
    static const signed char back[8] = { ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK };
    memset(p->b, 0, sizeof p->b);
    for (int c = 0; c < 8; c++) {
        p->b[c] = -back[c];  p->b[8 + c] = -PAWN;        /* black at the top */
        p->b[56 + c] = back[c]; p->b[48 + c] = PAWN;     /* white at the bottom */
    }
    p->side = 1;
    p->castle = 15;
    p->ep = -1;
}

static int ch_on(int r, int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }
static int sgn(int v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }

static const int KN_DR[8] = { -2, -2, -1, -1, 1, 1, 2, 2 }, KN_DC[8] = { -1, 1, -2, 2, -2, 2, -1, 1 };
static const int KI_DR[8] = { -1, -1, -1, 0, 0, 1, 1, 1 }, KI_DC[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };

/* Is square sq attacked by side `by` (1 white, -1 black)? */
static int ch_attacked(const struct pos *p, int sq, int by) {
    int r = sq / 8, c = sq % 8;
    int pr = r + by;                            /* a white pawn attacks upward, so it sits below */
    for (int dc = -1; dc <= 1; dc += 2)
        if (ch_on(pr, c + dc) && p->b[pr * 8 + c + dc] == by * PAWN) return 1;
    for (int i = 0; i < 8; i++) {
        int rr = r + KN_DR[i], cc = c + KN_DC[i];
        if (ch_on(rr, cc) && p->b[rr * 8 + cc] == by * KNIGHT) return 1;
        rr = r + KI_DR[i]; cc = c + KI_DC[i];
        if (ch_on(rr, cc) && p->b[rr * 8 + cc] == by * KING) return 1;
    }
    for (int i = 0; i < 8; i++) {               /* lines: rooks/queens straight, bishops/queens diagonal */
        int dr = KI_DR[i], dc = KI_DC[i], diag = dr && dc;
        for (int rr = r + dr, cc = c + dc; ch_on(rr, cc); rr += dr, cc += dc) {
            int v = p->b[rr * 8 + cc];
            if (!v) continue;
            if (sgn(v) == by && (abs(v) == QUEEN || abs(v) == (diag ? BISHOP : ROOK))) return 1;
            break;
        }
    }
    return 0;
}

static int ch_in_check(const struct pos *p, int side) {
    for (int i = 0; i < 64; i++)
        if (p->b[i] == side * KING) return ch_attacked(p, i, -side);
    return 1;
}

/* All moves for the side to move ("pseudo-legal": they might leave the
   king in check; that is tested later). captures_only: for the quick
   "what if they take back?" look at the end of a search. */
static int ch_gen(const struct pos *p, struct move *m, int captures_only) {
    int n = 0, s = p->side;
#define ADD(f, t, pr) do { m[n].from = (f); m[n].to = (t); m[n].promo = (pr); n++; } while (0)
    for (int sq = 0; sq < 64; sq++) {
        int v = p->b[sq];
        if (sgn(v) != s) continue;
        int r = sq / 8, c = sq % 8, kind = abs(v);
        if (kind == PAWN) {
            int dr = -s, last = s == 1 ? 0 : 7, home = s == 1 ? 6 : 1;
            int rr = r + dr;
            if (ch_on(rr, c) && !p->b[rr * 8 + c] && (!captures_only || rr == last)) {
                if (rr == last) { ADD(sq, rr * 8 + c, QUEEN); ADD(sq, rr * 8 + c, KNIGHT); }
                else {
                    ADD(sq, rr * 8 + c, 0);
                    if (r == home && !p->b[(rr + dr) * 8 + c] && !captures_only) ADD(sq, (rr + dr) * 8 + c, 0);
                }
            }
            for (int dc = -1; dc <= 1; dc += 2) {
                if (!ch_on(rr, c + dc)) continue;
                int t = rr * 8 + c + dc;
                if (sgn(p->b[t]) == -s || t == p->ep) {
                    if (rr == last) { ADD(sq, t, QUEEN); ADD(sq, t, KNIGHT); }
                    else ADD(sq, t, 0);
                }
            }
        } else if (kind == KNIGHT || kind == KING) {
            const int *DR = kind == KNIGHT ? KN_DR : KI_DR, *DC = kind == KNIGHT ? KN_DC : KI_DC;
            for (int i = 0; i < 8; i++) {
                int rr = r + DR[i], cc = c + DC[i];
                if (!ch_on(rr, cc) || sgn(p->b[rr * 8 + cc]) == s) continue;
                if (captures_only && !p->b[rr * 8 + cc]) continue;
                ADD(sq, rr * 8 + cc, 0);
            }
        } else {                                /* bishop, rook, queen slide */
            for (int i = 0; i < 8; i++) {
                int dr = KI_DR[i], dc = KI_DC[i], diag = dr && dc;
                if (kind == BISHOP && !diag) continue;
                if (kind == ROOK && diag) continue;
                for (int rr = r + dr, cc = c + dc; ch_on(rr, cc); rr += dr, cc += dc) {
                    int t = p->b[rr * 8 + cc];
                    if (sgn(t) == s) break;
                    if (t || !captures_only) ADD(sq, rr * 8 + cc, 0);
                    if (t) break;
                }
            }
        }
    }
    if (!captures_only) {                       /* castling: king and rook haven't moved, path free and safe */
        if (s == 1) {
            if ((p->castle & 1) && !p->b[61] && !p->b[62] && p->b[63] == ROOK &&
                !ch_attacked(p, 60, -1) && !ch_attacked(p, 61, -1) && !ch_attacked(p, 62, -1)) ADD(60, 62, 0);
            if ((p->castle & 2) && !p->b[59] && !p->b[58] && !p->b[57] && p->b[56] == ROOK &&
                !ch_attacked(p, 60, -1) && !ch_attacked(p, 59, -1) && !ch_attacked(p, 58, -1)) ADD(60, 58, 0);
        } else {
            if ((p->castle & 4) && !p->b[5] && !p->b[6] && p->b[7] == -ROOK &&
                !ch_attacked(p, 4, 1) && !ch_attacked(p, 5, 1) && !ch_attacked(p, 6, 1)) ADD(4, 6, 0);
            if ((p->castle & 8) && !p->b[3] && !p->b[2] && !p->b[1] && p->b[0] == -ROOK &&
                !ch_attacked(p, 4, 1) && !ch_attacked(p, 3, 1) && !ch_attacked(p, 2, 1)) ADD(4, 2, 0);
        }
    }
#undef ADD
    return n;
}

/* Play move m on p */
static void ch_make(struct pos *p, struct move m) {
    int v = p->b[m.from], s = p->side;
    if (abs(v) == PAWN && m.to == p->ep) p->b[m.to + 8 * s] = 0;    /* en passant: take the pawn beside */
    p->b[m.to] = v;
    p->b[m.from] = 0;
    if (abs(v) == PAWN && (m.to / 8 == 0 || m.to / 8 == 7)) p->b[m.to] = s * (m.promo ? m.promo : QUEEN);
    if (abs(v) == KING && abs(m.to - m.from) == 2) {                 /* castling: the rook jumps over */
        if (m.to > m.from) { p->b[m.from + 1] = p->b[m.from + 3]; p->b[m.from + 3] = 0; }
        else { p->b[m.from - 1] = p->b[m.from - 4]; p->b[m.from - 4] = 0; }
    }
    static const struct { int sq, lose; } rights[6] = { {60, 3}, {63, 1}, {56, 2}, {4, 12}, {7, 4}, {0, 8} };
    for (int i = 0; i < 6; i++)                 /* a king or rook moved (or got taken): no more castling */
        if (m.from == rights[i].sq || m.to == rights[i].sq) p->castle &= ~rights[i].lose;
    p->ep = abs(v) == PAWN && abs(m.to - m.from) == 16 ? (m.from + m.to) / 2 : -1;
    p->side = -s;
}

/* Only the moves that don't leave your own king in check */
static int ch_legal(const struct pos *p, struct move *out) {
    struct move m[256];
    int n = ch_gen(p, m, 0), k = 0;
    for (int i = 0; i < n; i++) {
        struct pos c = *p;
        ch_make(&c, m[i]);
        if (!ch_in_check(&c, p->side)) out[k++] = m[i];
    }
    return k;
}

/* How good is this position for white? Pieces count most; knights and
   bishops like the middle; pawns like to move forward; kings like to stay home. */
static int ch_eval(const struct pos *p) {
    int score = 0;
    for (int sq = 0; sq < 64; sq++) {
        int v = p->b[sq];
        if (!v) continue;
        int kind = abs(v), s = sgn(v), r = sq / 8, c = sq % 8;
        int middle = 14 - abs(2 * r - 7) - abs(2 * c - 7);          /* 0 at a corner, 12 in the middle */
        int pts = CH_VALUE[kind];
        if (kind == KNIGHT) pts += middle * 3;
        if (kind == BISHOP) pts += middle * 2;
        if (kind == QUEEN) pts += middle;
        if (kind == PAWN) pts += (s == 1 ? 6 - r : r - 1) * 6 + (c >= 2 && c <= 5 ? 4 : 0);
        if (kind == KING) pts += (r == (s == 1 ? 7 : 0)) ? 15 : -middle * 2;
        score += s * pts;
    }
    return score;
}

static long ch_nodes;

/* Captures first (take the big piece with the small one), so the search is faster */
static void ch_order(const struct pos *p, struct move *m, int n) {
    int key[256];
    for (int i = 0; i < n; i++)
        key[i] = p->b[m[i].to] ? CH_VALUE[abs(p->b[m[i].to])] * 10 - CH_VALUE[abs(p->b[m[i].from])] / 10 : 0;
    for (int i = 1; i < n; i++)                  /* insertion sort, biggest first */
        for (int j = i; j > 0 && key[j] > key[j - 1]; j--) {
            int tk = key[j]; key[j] = key[j - 1]; key[j - 1] = tk;
            struct move tm = m[j]; m[j] = m[j - 1]; m[j - 1] = tm;
        }
}

/* At the end of a search: keep looking at captures only, so BoB doesn't
   stop thinking right in the middle of a trade */
static int ch_quiet(const struct pos *p, int alpha, int beta, int depth) {
    ch_nodes++;
    int stand = ch_eval(p) * p->side;
    if (stand >= beta || depth >= 6) return stand;
    if (stand > alpha) alpha = stand;
    struct move m[256];
    int n = ch_gen(p, m, 1);
    ch_order(p, m, n);
    for (int i = 0; i < n; i++) {
        struct pos c = *p;
        ch_make(&c, m[i]);
        if (ch_in_check(&c, p->side)) continue;
        int s = -ch_quiet(&c, -beta, -alpha, depth + 1);
        if (s >= beta) return s;
        if (s > alpha) alpha = s;
    }
    return alpha;
}

/* The search ("negamax with alpha-beta"): my best score = minus the
   opponent's best score after my move. alpha/beta let it skip moves
   that can't be better than one already found. */
static int ch_search(const struct pos *p, int depth, int alpha, int beta, int ply) {
    if (depth == 0) return ch_quiet(p, alpha, beta, 0);
    ch_nodes++;
    struct move m[256];
    int n = ch_gen(p, m, 0), legal = 0;
    ch_order(p, m, n);
    for (int i = 0; i < n; i++) {
        struct pos c = *p;
        ch_make(&c, m[i]);
        if (ch_in_check(&c, p->side)) continue;
        legal++;
        int s = -ch_search(&c, depth - 1, -beta, -alpha, ply + 1);
        if (s >= beta) return s;
        if (s > alpha) alpha = s;
    }
    if (!legal) return ch_in_check(p, p->side) ? -100000 + ply : 0;    /* checkmate or stalemate */
    return alpha;
}

/* BoB picks a move. level 0 easy, 1 normal, 2 hard. */
static struct move ch_bob(const struct pos *p, int level, int *score_out) {
    static const int depth[3] = { 1, 3, 4 }, noise[3] = { 100, 15, 6 };
    struct move m[256];
    int n = ch_legal(p, m);
    ch_order(p, m, n);
    int best = -1000000, bi = 0;
    ch_nodes = 0;
    for (int i = 0; i < n; i++) {
        struct pos c = *p;
        ch_make(&c, m[i]);
        int s = -ch_search(&c, depth[level] - 1, -1000000, 1000000, 1);
        if (noise[level]) s += rand() % (2 * noise[level] + 1) - noise[level];   /* easier = more mistakes */
        if (s > best) { best = s; bi = i; }
    }
    if (score_out) *score_out = best;
    return m[bi];
}

/* Not enough pieces left for anyone to win (just kings, or a king with one knight/bishop) */
static int ch_too_few(const struct pos *p) {
    int minor = 0;
    for (int i = 0; i < 64; i++) {
        int k = abs(p->b[i]);
        if (k == PAWN || k == ROOK || k == QUEEN) return 0;
        if (k == KNIGHT || k == BISHOP) minor++;
    }
    return minor <= 1;
}

static const char *ch_sq_name(int sq) {
    return fmt("%c%c", 'a' + sq % 8, '8' - sq / 8);
}

/* ----- drawing the board: each square is 5 columns x 2 rows ----- */
#define CH_ROW 3
#define CH_COL 5

static void ch_square(const struct pos *p, int sq, int cursor, int selected, int target, int last) {
    int r = sq / 8, c = sq % 8, v = p->b[sq];
    int bg = (r + c) % 2 == 0 ? 43 : 42;          /* light and dark squares */
    if (last) bg = 44;                            /* the last move: blue */
    if (target) bg = v ? 41 : bg;                 /* a piece you can take: red */
    if (selected) bg = 45;                        /* the piece you picked: purple */
    if (cursor) bg = 46;                          /* your cursor: cyan */
    int fg = v > 0 ? 97 : 30;                     /* white pieces, black pieces */
    at(CH_ROW + r * 2, CH_COL + c * 5);
    if (v) printf("\033[1;%d;%dm  %c  ", fg, bg, CH_LETTER[abs(v)]);
    else printf("\033[%dm  %s  ", bg, target ? "\033[1;30m•\033[22m" : " ");
    at(CH_ROW + r * 2 + 1, CH_COL + c * 5);
    if (v) printf("\033[%d;%dm%s", fg, bg, abs(v) == PAWN ? "  ▀  " : " ▀▀▀ ");
    else printf("\033[%dm     ", bg);
    printf("\033[0m");
}

static void ch_draw(const struct pos *p, int cursor, int sel, const struct move *legal, int nlegal,
                    int last_from, int last_to) {
    for (int sq = 0; sq < 64; sq++) {
        int target = 0;
        if (sel >= 0)
            for (int i = 0; i < nlegal; i++) if (legal[i].from == sel && legal[i].to == sq) target = 1;
        ch_square(p, sq, sq == cursor, sq == sel, target, sq == last_from || sq == last_to);
    }
}

/* Count the pieces each side has lost, e.g. "P P N" */
static const char *ch_lost(const struct pos *p, int side) {
    static const int start[7] = { 0, 8, 2, 2, 2, 1, 1 };
    static char buf[2][40];
    char *b = buf[side == 1];
    b[0] = '\0';
    for (int k = QUEEN; k >= PAWN; k--) {
        int have = 0;
        for (int i = 0; i < 64; i++) if (p->b[i] == side * k) have++;
        for (int j = have; j < start[k]; j++) {
            size_t l = strlen(b);
            if (l < sizeof buf[0] - 3) { b[l] = CH_LETTER[k]; b[l + 1] = ' '; b[l + 2] = '\0'; }
        }
    }
    return b[0] ? b : "-";
}

/* the frame around the board, with a-h and 1-8 */
static void ch_frame(void) {
    box(CH_ROW - 1, CH_COL - 1, 40, 16, 90, NULL);
    for (int i = 0; i < 8; i++) {
        put(CH_ROW + i * 2, CH_COL - 3, 90, fmt("%d", 8 - i));
        put(CH_ROW + 16 + 1, CH_COL + i * 5 + 2, 90, fmt("%c", 'a' + i));
    }
}

/* the board as text for BoB's AI: 8 rows from rank 8 down, like "rnbqkbnr" (capitals = white) */
static void ch_tell_bob(const struct pos *p, int two, int mode, int moves) {
    char b[100];
    int n = 0;
    for (int sq = 0; sq < 64; sq++) {
        int v = p->b[sq];
        b[n++] = v ? (v > 0 ? CH_LETTER[v] : tolower(CH_LETTER[-v])) : '.';
        if (sq % 8 == 7 && sq < 63) b[n++] = '/';
    }
    b[n] = '\0';
    int pts[2] = { 0, 0 };                        /* piece points: white, black */
    static const int worth[7] = { 0, 1, 3, 3, 5, 9, 0 };
    for (int sq = 0; sq < 64; sq++) if (p->b[sq]) pts[p->b[sq] < 0] += worth[abs(p->b[sq])];
    char score[400];
    if (two) snprintf(score, sizeof score, " Piece points (pawn 1, knight/bishop 3, rook 5, queen 9): white %d, black %d.", pts[0], pts[1]);
    else snprintf(score, sizeof score, " Pieces still on the board, in points (pawn 1, knight/bishop 3, rook 5, queen 9): %s",
                  score_words(pts[0], pts[1], "point", "points", 0));   /* the player is white */
    if (two) {
        set_chat_state("2 players: P1 is white, P2 is black, you are the commentator. Move %d, %s to move. "
                            "Board from rank 8 to rank 1 (capitals = white, . = empty): %s", moves / 2 + 1,
                            p->side == 1 ? "white" : "black", b);
    } else {
        set_chat_state("You (BoB) play black against %s, who plays white, on %s. Move %d, %s to move. "
                        "Board from rank 8 to rank 1 (capitals = white, . = empty): %s",
                        who_player(), mode == 0 ? "easy" : mode == 1 ? "normal" : "hard", moves / 2 + 1,
                        p->side == 1 ? "white (the player)" : "black (you, BoB)", b);
    }
    if (strlen(chat_state) + strlen(score) < sizeof chat_state) strcat(chat_state, score);
}

static void play_chess(struct result *r) {
    static const char *const LV[3] = { "easy", "normal", "hard" };
    static const char *const bob_takes[] = { "Yoink! That piece is mine now.", "Thank you for the present! Hehe.",
                                             "Gotcha! Did you miss that one?" };
    static const char *const you_take[] = { "Hey! I needed that!", "Noooo, not that one!", "Grr. Okay, good move.",
                                            "Ouch! I didn't see that coming." };
    static const char *const bob_quiet[] = { "Hmm, your move.", "Let's see what you do now...", "Your turn!",
                                             "I have a plan... a secret plan.", "Interesting..." };
    int mode = choose_mode("CHESS", 93, "P1 is white, P2 is black. Take turns on one keyboard.");
    if (mode < 0) { r->quit = 1; return; }
    int two = mode == TWO_PLAYERS;
    struct pos p;
    ch_start(&p);
    clear_screen();
    title_bar("CHESS", 93);
    ch_frame();
    static const char *const help[] = { "WASD / arrows   move cursor", "SPACE / ENTER   pick, place",
                                        "ESC put it back  T talk", "Q               give up",
                                        "K king   Q queen  R rook", "B bishop N knight P pawn", NULL };
    panel_help(help);
    panel_say(two ? HAPPY : SMUG, two ? "Chess! P1 is white and starts. I'll watch!"
                                     : mode == 2 ? "Chess on HARD? I'll think 4 moves ahead. Good luck!"
                                                 : "Let's play chess! You are white, you start.");
    int cursor = 52, sel = -1, last_from = -1, last_to = -1, moves = 0;
    struct move legal[256];
    while (1) {
        int nlegal = ch_legal(&p, legal);
        int check = ch_in_check(&p, p.side);
        ch_tell_bob(&p, two, mode, moves);
        ch_draw(&p, (two || p.side == 1) ? cursor : -1, sel, legal, nlegal, last_from, last_to);
        const char *who = p.side == 1 ? (two ? "P1 (white)" : you_label("you")) : (two ? "P2 (black)" : "BoB");
        panel_stat(0, "TURN", p.side == 1 ? 97 : 90, p.side == 1 ? "white" : "black");
        panel_stat(1, "MOVE", 37, fmt("%d", moves / 2 + 1));
        panel_stat(2, two ? "MODE" : "BoB", 93, two ? "2 players" : LV[mode]);
        panel_stat(3, "LAST MOVE", 94, last_from >= 0 ? fmt("%s-%s", ch_sq_name(last_from), ch_sq_name(last_to)) : "-");
        blank(21, 2, 46, 3);
        put(21, 3, 90, fmt("white lost: %s", ch_lost(&p, 1)));
        put(22, 3, 90, fmt("black lost: %s", ch_lost(&p, -1)));

        /* is the game over? */
        int draw = ch_too_few(&p) || moves >= 400;
        if (nlegal == 0 || draw) {
            pause_ms(1200);
            r->score = -1;
            snprintf(r->info, sizeof r->info, "%d moves%s", moves / 2 + 1, two ? "" : fmt("   (BoB on %s)", LV[mode]));
            if (nlegal == 0 && check) {           /* checkmate */
                int white_won = p.side == -1;
                if (two) {
                    r->title = white_won ? "P1 WINS!" : "P2 WINS!";
                    r->good = 1;
                    r->mood = HAPPY;
                    snprintf(r->says, sizeof r->says, "Checkmate! What a game!");
                } else if (white_won) {
                    static char key[24];
                    snprintf(key, sizeof key, "chess-%s", LV[mode]);
                    r->title = "CHECKMATE!";
                    r->good = 1;
                    r->score = moves / 2 + 1;
                    r->score_name = "MOVES";
                    r->best_key = key;
                    r->lower_is_better = 1;
                    r->mood = MAD;
                    snprintf(r->says, sizeof r->says, "CHECKMATE?! You beat me at chess! I need to practise...");
                } else {
                    r->title = "BOB WINS";
                    r->mood = SMUG;
                    snprintf(r->says, sizeof r->says, "Checkmate! Hehe. Chess is my favourite game!");
                }
            } else {                              /* stalemate or not enough pieces */
                r->title = "DRAW";
                r->good = 1;
                r->mood = HAPPY;
                snprintf(r->says, sizeof r->says, "%s", nlegal == 0 ? "Stalemate! No moves, but no check. A draw!"
                                                                    : "Nobody can win now. It's a draw!");
            }
            return;
        }
        const char *turn_text = two ? fmt("%s to move", who) : p.side == 1 ?
                                (*player_name() ? fmt("Your move, %s!", you_label("")) : "Your move!") : "BoB's move";
        center(23, 2, 45, check ? 91 : 97, check ? fmt("CHECK! %s must save the king", two ? who : p.side == 1 ? you_label("you") : "BoB")
                                               : turn_text);

        struct move mv;
        if (!two && p.side == -1) {               /* BoB's move */
            blank(23, 2, 46, 1);
            center(23, 2, 45, 91, "BoB is thinking...");
            fflush(stdout);
            long t0 = now_ms();
            int score;
            mv = ch_bob(&p, mode, &score);
            long spent = now_ms() - t0;
            if (spent < 600) pause_ms(600 - spent);   /* pretend to think a bit */
            int took = p.b[mv.to] != 0;
            struct pos c = p;
            ch_make(&c, mv);
            int gives_check = ch_in_check(&c, 1);
            if (gives_check) panel_say(SMUG, "Check! Hehe. Watch your king!");
            else if (took) panel_say(SMUG, PICK(bob_takes));
            else if (score > 300) panel_say(SMUG, "I'm winning! Hehe.");
            else if (score < -300) panel_say(SAD, "Uh oh... this is not going well for me.");
            else panel_say(HAPPY, PICK(bob_quiet));
        } else {                                  /* a human's move: pick a piece, then a square */
            int done = 0, talked = 0;
            while (!done) {
                ch_draw(&p, cursor, sel, legal, nlegal, last_from, last_to);
                int k = wait_key(100000);
                if (is_quit(k)) {
                    r->title = two ? (p.side == 1 ? "P2 WINS!" : "P1 WINS!") : "BOB WINS";
                    r->good = two;
                    r->score = -1;
                    snprintf(r->info, sizeof r->info, "%s gave up after %d move%s", who, moves / 2 + 1, moves / 2 ? "s" : "");
                    r->mood = two ? HAPPY : SMUG;
                    snprintf(r->says, sizeof r->says, "%s", two ? "Someone gave up! Better luck next game."
                                                                : "You gave up? Hehe, I win! Rematch?");
                    return;
                }
                if (k == 't') { bob_chat(); ch_frame(); talked = 1; break; }
                if (is_up(k) && cursor >= 8) cursor -= 8;
                if (is_down(k) && cursor < 56) cursor += 8;
                if (is_left(k) && cursor % 8 > 0) cursor--;
                if (is_right(k) && cursor % 8 < 7) cursor++;
                if (is_up(k) || is_down(k) || is_left(k) || is_right(k)) snd("move");
                if (k == 27 || k == 127 || k == 8) { if (sel >= 0) snd("back"); sel = -1; }
                if (!is_enter(k)) continue;
                if (sel >= 0) {                   /* a piece is picked: is this a square it can go to? */
                    int idx = -1;
                    for (int i = 0; i < nlegal && idx < 0; i++)
                        if (legal[i].from == sel && legal[i].to == cursor) idx = i;
                    if (idx >= 0) {
                        mv = legal[idx];
                        if (abs(p.b[sel]) == PAWN && (cursor / 8 == 0 || cursor / 8 == 7)) {   /* promotion */
                            blank(23, 2, 46, 1);
                            center(23, 2, 45, 93, "Pawn grows up! Q queen R rook B bishop N knight");
                            int pk;
                            do pk = wait_key(100000);
                            while (pk != 'q' && pk != 'r' && pk != 'b' && pk != 'n' && !is_enter(pk));
                            mv.promo = pk == 'r' ? ROOK : pk == 'b' ? BISHOP : pk == 'n' ? KNIGHT : QUEEN;
                        }
                        done = 1;
                        break;
                    }
                }
                if (sgn(p.b[cursor]) == p.side) {     /* pick (or switch to) one of your pieces */
                    int has = 0;
                    for (int i = 0; i < nlegal; i++) if (legal[i].from == cursor) has = 1;
                    sel = has ? cursor : -1;
                    if (has) snd("select");
                    if (!has) panel_say(HAPPY, "That piece can't move right now.");
                } else sel = -1;
            }
            if (talked) continue;                 /* no move yet: draw everything again */
            int took = p.b[mv.to] != 0 || (abs(p.b[mv.from]) == PAWN && mv.to == p.ep);
            struct pos c = p;
            ch_make(&c, mv);
            if (two) {
                if (ch_in_check(&c, c.side)) panel_say(HAPPY, "Check! Ooh, exciting!");
                else if (took) panel_say(HAPPY, fmt("%s takes a piece! Nice.", p.side == 1 ? "P1" : "P2"));
                else if (rand() % 3 == 0) panel_say(HAPPY, "Hmm, interesting move...");
            } else if (took) panel_say(MAD, PICK(you_take));
            else if (ch_in_check(&c, -1)) panel_say(SAD, "Check?! Hey, careful with my king!");
        }
        {                                         /* the move's sound: check, a piece taken, or a move */
            int tk = p.b[mv.to] != 0 || (abs(p.b[mv.from]) == PAWN && mv.to == p.ep);
            struct pos c2 = p;
            ch_make(&c2, mv);
            snd(ch_in_check(&c2, c2.side) ? "check" : tk ? "take" : "piece");
        }
        last_from = mv.from;
        last_to = mv.to;
        ch_make(&p, mv);
        sel = -1;
        moves++;
    }
}


/* ================= BoB's QUEST (an adventure game, an "RPG") ================= */
/* You are a stickman (the white Y: a little person with its arms up), and
   BoB (the green square) is your buddy: he follows you and helps in fights.

   The story: Grumble the Dark Wizard stole the 3 Light Crystals of
   Brightvale village. Get them back: one in Whisper Forest (King Slime has
   it), one in Echo Cave (the Bat King), and the last one at the top of the
   Wizard's Tower (its door only opens when you have the other two).

   How it's made:
     - 4 maps of 22 x 18 squares, written as text (see the legend below).
       Each square is drawn 2 columns wide, so a map fills the 44 x 18 field.
     - Monsters walk around on the map. Bump into one (or it into you) and a
       fight starts: you pick Attack / Spin / Potion / Run, then BoB does
       something by himself, then the monster attacks.
     - XP makes you level up (stronger). Gold buys things in Mira's shop.
     - Your adventure is saved in ~/.local/share/bobos/quest-save
       (when you rest at BoB's house, change maps, or quit with Q). */

#define RW 22                 /* a map is RW x RH squares */
#define RH 18
#define RMAPS 4
#define R_TOP 3               /* the map's top-left corner on the screen */
#define R_LEFT 3

/* The maps. What the letters mean:
     , or .   grass / floor (walk on it)      _   a path       =  a bridge
     T        a tree          #  rock or wall      ~  water (lava in the tower)
     R W      a house: roof, wall
     D        the door of BoB's house: rest (full health) and save
     d        the Elder's door        S  Mira's shop door    M  Mira
     E        the Elder               K  a kid               P  a signpost
     C        a treasure chest        X  the sealed door (needs 2 crystals)
     B        where a boss waits
   Open edges are the ways to the other maps (see REXIT). */
static const char *const RMAP_NAME[RMAPS] = { "Brightvale village", "Whisper Forest", "Echo Cave", "the Wizard's Tower" };
static const char *const RMAP0[RMAPS][RH] = {
    {   /* village */
        "TTTTTTTTT__TTTTTTTTTTT",
        "T,,,,,,,,__,,,,,,,,,,T",
        "T,RRRR,,,__,,,,RRRR,,T",
        "T,WDWW,,,__,,,,WdWW,,T",
        "T,,,,,,,,__,,,,,,,,,,T",
        "T,,,,,,,,________,,,,T",
        "T,,~~~,,,__,,,,,,_,,,T",
        "T,~~~~~,,__,,E,,,_,,,T",
        "T,,~~~,,,__,,,,,,_____",
        "T,,,,,,,,__,,,,,,_____",
        "T,,,,,K,,__,P,,,,,,,,T",
        "T,RRRR,,,__,,,,,,,,,,T",
        "T,WSWWM,,__,,,,,,TT,,T",
        "T,,,,,,,,__,,,,,TTTT,T",
        "T,,,,,,,,__,,,,,,TT,,T",
        "T,,,,,,,,__,,,,,,,,,,T",
        "T,,,,,,,,,,,,,,,,,,,,T",
        "TTTTTTTTTTTTTTTTTTTTTT",
    },
    {   /* forest */
        "TTTTTTTTTTTTTTTTTTTTTT",
        "T,,,,TTT,,,,,,TTT,,C,T",
        "T,TT,,T,,,TT,,,T,,,,,T",
        "T,TT,,,,,TTTT,,,,TT,,T",
        "T,,,,TT,,,TT,,TT,TT,,T",
        "TTT,,TT,,,,,,,TT,,,,,T",
        "T,,,,,,,TTT,,,,,,TTT,T",
        "T,TTT,,,TTT,,TTT,,,,,T",
        ",,,,,,,,,,,,,,TTT,,B,T",
        ",,,,,,TT,,,,,,,,,,,,,T",
        "T,TT,,TT,,TTT,,TT,,,,T",
        "T,TT,,,,,,TTT,,TT,TT,T",
        "T,,,,TTT,,,,,,,,,TT,,T",
        "T,TT,TTT,,TT,,TT,,,,,T",
        "T,TT,,,,,,TT,,TT,TT,,T",
        "T,,,,,TT,,,,,,,,,TT,CT",
        "T,,TT,TT,,,TT,,,,,,,,T",
        "TTTTTTTTTTTTTTTTTTTTTT",
    },
    {   /* cave */
        "##########..##########",
        "##########XX##########",
        "#........#..#........#",
        "#.##.###.#..#.###.##.#",
        "#.#....#........#..#.#",
        "#.#.##.#.######.#.##.#",
        "#...#....#.B..#......#",
        "###.#.####....####.###",
        "#...#......##.....#.C#",
        "#.####.###.##.###.#..#",
        "#......#.........#...#",
        "#.##.#.#.#######.###.#",
        "#.C#.#...#.....#.....#",
        "#.##.#####.###.#####.#",
        "#....#.....#.......#.#",
        "#.####.#####.#####.#.#",
        "#.........#..........#",
        "#########..###########",
    },
    {   /* tower */
        "######################",
        "#~~~~~~~#....#~~~~~~~#",
        "#~~~~~~~#..B.#~~~~~~~#",
        "#~~~~~~~#....#~~~~~~~#",
        "#~~~~~~~##..##~~~~~~~#",
        "#..........==........#",
        "#.##.##.##....##.##..#",
        "#.#C..#..#....#.....##",
        "#.#.###..##..##.###..#",
        "#.......~~~..~~~.....#",
        "#.####..~~~..~~~.###.#",
        "#.#..#..............##",
        "#.#..####.=..=.####..#",
        "#.........#..#.......#",
        "####.#.####..####.####",
        "#......#......#......#",
        "#.......#....#.......#",
        "##########..##########",
    },
};

/* the map as it is right now (chests opened, the sealed door opened...) */
static char rmap[RH][RW + 1];

/* Ways from one map to another: step on square (x, y) of `map` and you
   arrive in map `to` at (tx, ty) */
static const struct { int map, x, y, to, tx, ty; } REXIT[] = {
    { 0,  9,  0, 2,  9, 16 }, { 0, 10,  0, 2,  9, 16 },   /* village, north  -> cave */
    { 0, 21,  8, 1,  1,  8 }, { 0, 21,  9, 1,  1,  9 },   /* village, east   -> forest */
    { 1,  0,  8, 0, 20,  8 }, { 1,  0,  9, 0, 20,  9 },   /* forest, west    -> village */
    { 2,  9, 17, 0,  9,  1 }, { 2, 10, 17, 0, 10,  1 },   /* cave, south     -> village */
    { 2, 10,  0, 3, 10, 16 }, { 2, 11,  0, 3, 11, 16 },   /* cave, north (behind the door) -> tower */
    { 3, 10, 17, 2, 10,  2 }, { 3, 11, 17, 2, 11,  2 },   /* tower, south    -> cave */
};

/* ---------- the monsters ---------- */
struct foe {
    const char *name;
    int hp, atk, def, xp, gold;
    int color;                    /* its colour (92 green, 33 yellow, 35 purple...) */
    const char *mark;             /* how it looks on the map (2 columns) */
    const char *art[5];           /* how it looks in a fight */
    int boss;                     /* 1, 2, 3 = it guards that crystal; 0 = not a boss */
};
static const struct foe FOES[] = {
    { "Slime", 12, 4, 0, 5, 3, 92, "o ",
      { "", "    ___", "   (o o)", "  (_____)", "" }, 0 },
    { "Goblin", 18, 6, 1, 9, 6, 33, "g ",
      { "   ,   ,", "   (o_o)", "   /|=|\\", "    / \\", "" }, 0 },
    { "Bat", 16, 7, 1, 10, 5, 35, "v ",
      { "", " /\\_/\\_/\\", "  \\(oo)/", "    \"\"", "" }, 0 },
    { "Skeleton", 26, 9, 3, 16, 10, 37, "k ",
      { "    .-.", "   (x_x)", "   -|=|-", "    | |", "   _/ \\_" }, 0 },
    { "Ghost", 34, 13, 4, 22, 14, 96, "G ",
      { "   .---.", "  ( o o )", "  |  O  |", "  |     |", "   \\/\\/\\/" }, 0 },
    { "King Slime", 80, 8, 2, 40, 30, 92, "OO",
      { "     _/\\/\\_", "    /  **  \\", "   ( O    O )", "  (  \\____/  )", " (____________)" }, 1 },
    { "Bat King", 120, 12, 3, 70, 50, 95, "VV",
      { " /\\   /\\_/\\   /\\", "/  \\_( O  O )_/  \\", "      \\ ww /", "       \"  \"", "" }, 2 },
    { "Grumble, the Dark Wizard", 220, 18, 5, 0, 0, 95, "W ",
      { "      /\\", "     /**\\", "    (o  o)", "    /|\\/|\\", "   /_|__|_\\" }, 3 },
};
#define FOE_WIZARD 7

/* Where the monsters start on each map (they come back when you return) */
static const struct { int map, type, x, y; } RSPAWN[] = {
    { 1, 0,  6,  3 }, { 1, 0, 12,  9 }, { 1, 1,  4, 13 }, { 1, 0, 16,  5 }, { 1, 1,  9, 15 }, { 1, 5, 19,  8 },
    { 2, 2,  4,  4 }, { 2, 2, 14, 10 }, { 2, 3,  7, 14 }, { 2, 2, 18,  4 }, { 2, 3, 12, 16 }, { 2, 6, 11,  6 },
    { 3, 4,  4, 15 }, { 3, 4, 17, 15 }, { 3, 3,  4, 11 }, { 3, 4, 18,  7 }, { 3, 3, 11,  9 }, { 3, FOE_WIZARD, 11, 2 },
};

/* The treasure chests: what's inside */
static const struct { int map, x, y; const char *what; int potions, ethers, gold, weapon; } RCHEST[] = {
    { 1, 19,  1, "2 potions", 2, 0, 0, 0 },
    { 1, 20, 15, "30 gold", 0, 0, 30, 0 },
    { 2, 20,  8, "2 ethers (they fill up your SP)", 0, 2, 0, 0 },
    { 2,  2, 12, "60 gold", 0, 0, 60, 0 },
    { 3,  3,  7, "the LIGHT STICK! (a much stronger weapon)", 0, 0, 0, 2 },
};
#define NCHEST (int)(sizeof RCHEST / sizeof RCHEST[0])

static const char *const WEAPON[3] = { "Stick", "Sword", "Light Stick" };
static const int WEAPON_ATK[3] = { 0, 4, 9 };
static const char *const ARMOR[3] = { "Clothes", "Leather armor", "Knight armor" };
static const int ARMOR_DEF[3] = { 0, 2, 5 };

/* ---------- you (and BoB) ---------- */
static struct {
    int map, x, y;            /* where you are */
    int bx, by;               /* where BoB is: he follows one step behind */
    int lvl, xp, hp, mhp, sp, msp, atk, def;
    int gold, potions, ethers, weapon, armor;
    int bosses;               /* bits: 1 King Slime, 2 Bat King, 4 the Wizard (beaten) */
    int chests;               /* bits: which chests are open (see RCHEST) */
    int door_open;            /* the sealed door in the cave */
    int talked;               /* talked to the Elder */
    int bbp;                  /* BoB's energy (he needs 2 to heal you) */
    long secs;                /* how long you've played, in seconds */
} Q;

#define RMOBS 10
static struct { int type, x, y, alive; } mob[RMOBS];   /* the monsters on this map */
static int nmob, rsafe;       /* rsafe: steps left where monsters leave you alone (after running) */
static long rstart;           /* when this play started (for the time) */

static int r_need(void) { return 12 * Q.lvl; }                    /* XP for the next level */
static int r_atk(void) { return Q.atk + WEAPON_ATK[Q.weapon]; }
static int r_def(void) { return Q.def + ARMOR_DEF[Q.armor]; }
static int r_bmax(void) { return 16 + 6 * Q.lvl; }                /* BoB's HP in a fight */
static int r_bbpmax(void) { return 3 + Q.lvl / 2; }               /* BoB's energy */
static int r_crystals(void) { return (Q.bosses & 1) + (Q.bosses >> 1 & 1) + (Q.bosses >> 2 & 1); }

static int r_walkable(int x, int y) {
    return x >= 0 && y >= 0 && x < RW && y < RH && strchr(" ,._=B", rmap[y][x]) != NULL;
}

static int r_mob_at(int x, int y) {
    for (int i = 0; i < nmob; i++) if (mob[i].alive && mob[i].x == x && mob[i].y == y) return i;
    return -1;
}

/* Set up a map: its squares as they are now, and its monsters */
static void r_load_map(int m) {
    Q.map = m;
    for (int y = 0; y < RH; y++) snprintf(rmap[y], sizeof rmap[y], "%s", RMAP0[m][y]);
    for (int i = 0; i < NCHEST; i++)
        if (RCHEST[i].map == m && (Q.chests >> i & 1)) rmap[RCHEST[i].y][RCHEST[i].x] = 'c';   /* open */
    if (m == 2 && Q.door_open) rmap[1][10] = rmap[1][11] = '.';
    nmob = 0;
    for (size_t i = 0; i < sizeof RSPAWN / sizeof RSPAWN[0] && nmob < RMOBS; i++) {
        if (RSPAWN[i].map != m) continue;
        int boss = FOES[RSPAWN[i].type].boss;
        if (boss && (Q.bosses >> (boss - 1) & 1)) continue;          /* beaten already */
        mob[nmob].type = RSPAWN[i].type;
        mob[nmob].x = RSPAWN[i].x;
        mob[nmob].y = RSPAWN[i].y;
        mob[nmob].alive = 1;
        nmob++;
    }
}

/* ---------- saving ---------- */
static const char *r_save_path(void) {
    best_path(1);                                   /* (makes ~/.local/share/bobos) */
    const char *home = getenv("HOME");
    return fmt("%s/.local/share/bobos/quest-save", home && *home ? home : "/root");
}

static void r_save(void) {
    Q.secs += (now_ms() - rstart) / 1000;          /* add the time since the last save */
    rstart = now_ms();
    FILE *f = fopen(r_save_path(), "w");
    if (!f) return;
    fprintf(f, "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %ld\n",
            Q.map, Q.x, Q.y, Q.lvl, Q.xp, Q.hp, Q.mhp, Q.sp, Q.msp, Q.atk, Q.def, Q.gold, Q.potions,
            Q.ethers, Q.weapon, Q.armor, Q.bosses, Q.chests, Q.door_open, Q.talked, Q.bbp, Q.secs);
    fclose(f);
}

static int r_load_save(void) {
    FILE *f = fopen(r_save_path(), "r");
    if (!f) return 0;
    int n = fscanf(f, "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %ld",
                   &Q.map, &Q.x, &Q.y, &Q.lvl, &Q.xp, &Q.hp, &Q.mhp, &Q.sp, &Q.msp, &Q.atk, &Q.def,
                   &Q.gold, &Q.potions, &Q.ethers, &Q.weapon, &Q.armor, &Q.bosses, &Q.chests,
                   &Q.door_open, &Q.talked, &Q.bbp, &Q.secs);
    fclose(f);
    if (n != 22 || Q.map < 0 || Q.map >= RMAPS || Q.weapon < 0 || Q.weapon > 2 || Q.armor < 0 || Q.armor > 2)
        return 0;                                   /* a broken save: start over */
    if (Q.bosses & 4) return 0;                     /* (that adventure was finished) */
    return 1;
}

static void r_new(void) {
    memset(&Q, 0, sizeof Q);
    Q.map = 0; Q.x = 4; Q.y = 4;
    Q.lvl = 1; Q.mhp = Q.hp = 30; Q.msp = Q.sp = 6; Q.atk = 6; Q.def = 1;
    Q.gold = 20; Q.potions = 2;
    Q.bbp = r_bbpmax();
}

/* ---------- drawing ---------- */
/* one square of the map, 2 columns wide, with its colour */
static const char *r_tile(int x, int y) {
    char c = rmap[y][x];
    int m = Q.map;
    switch (c) {
    case ',': case '.': case ' ': case 'B':
        if (m == 2) return (x * 7 + y * 3) % 9 == 0 ? "\033[90m. " : "  ";       /* cave floor */
        if (m == 3) return (x + y) % 2 ? "\033[90m· " : "  ";                    /* tower floor */
        return (x * 7 + y * 3) % 6 == 0 ? "\033[32m, " : "  ";                  /* grass */
    case '_': return "\033[33m░░";
    case '=': return "\033[33m══";
    case 'T': return (x + y) % 3 ? "\033[32m♠♠" : "\033[1;32m♠♠";
    case '#': return m == 2 ? "\033[90m▓▓" : m == 3 ? "\033[37m▓▓" : "\033[90m██";
    case '~': return m == 3 ? "\033[31m░░" : "\033[34m░░";                     /* lava / water */
    case 'R': return "\033[91m██";
    case 'W': return "\033[37m██";
    case 'D': case 'd': case 'S': return "\033[33m▐▌";
    case 'M': return "\033[1;93mY ";
    case 'E': return "\033[1;95mY ";
    case 'K': return "\033[1;96my ";
    case 'P': return "\033[33m╤ ";
    case 'C': return "\033[1;93m■■";
    case 'c': return "\033[90m▄▄";
    case 'X': return "\033[1;95m▓▓";
    }
    return "  ";
}

static const char *r_quest_hint(void) {
    if (!Q.talked) return "Talk to the Elder in the village (next to the pond).";
    if (!(Q.bosses & 1)) return "Get the crystal from King Slime in Whisper Forest (east of the village).";
    if (!(Q.bosses & 2)) return "Get the crystal from the Bat King in Echo Cave (north of the village).";
    if (!Q.door_open) return "Open the sealed door at the top of Echo Cave (it needs 2 crystals).";
    return "Climb the Wizard's Tower (past the sealed door) and beat Grumble.";
}

static void r_panel(void) {
    panel_stat(0, "LEVEL", 93, fmt("%d", Q.lvl));
    panel_stat(1, "HP", Q.hp * 3 < Q.mhp ? 91 : 92, fmt("%d/%d", Q.hp, Q.mhp));
    panel_stat(2, "GOLD", 93, fmt("%d", Q.gold));
    char cr[32] = "";
    for (int i = 0; i < 3; i++) strcat(cr, i < r_crystals() ? "♦" : "·");
    panel_stat(3, "CRYSTALS", 96, cr);
}

static void r_draw(void) {
    for (int y = 0; y < RH; y++) {
        at(R_TOP + y, R_LEFT);
        for (int x = 0; x < RW; x++) {
            int mi = r_mob_at(x, y);
            if (x == Q.x && y == Q.y) printf("\033[1;97mY \033[0m");            /* you */
            else if (x == Q.bx && y == Q.by) printf("\033[92m▐▌\033[0m");       /* BoB */
            else if (mi >= 0) printf("\033[1;%dm%s\033[0m", FOES[mob[mi].type].color, FOES[mob[mi].type].mark);
            else printf("%s\033[0m", r_tile(x, y));
        }
    }
    blank(R_TOP + RH, R_LEFT, 44, 1);
    put(R_TOP + RH, R_LEFT + 1, 90, fmt("» %s", RMAP_NAME[Q.map]));
    r_panel();
    set_chat_state("%s is playing BoB's Quest, an adventure game: they are a stickman and you (BoB) "
                   "are their buddy who follows them and helps in the fights. They are in %s. Level %d, "
                   "HP %d/%d, %d gold, %d potions, weapon: %s. Light Crystals found: %d of 3. What to do next: %s",
                   who_player(), RMAP_NAME[Q.map], Q.lvl, Q.hp, Q.mhp, Q.gold, Q.potions,
                   WEAPON[Q.weapon], r_crystals(), r_quest_hint());
}

/* The whole screen: the title, the frame, the keys, the map */
static void r_screen(void) {
    clear_screen();
    title_bar("BoB's QUEST", 93);
    box(2, 2, 44, 19, 33, NULL);
    draw_bob(2, PCOL, HAPPY);
    box_thin(10, PCOL, 29, 3, 37);
    put(10, PCOL + 7, 37, "┴");
    static const char *const help[] = { "WASD / arrows   walk", "walk into things: use them",
                                        "I               items", "T               talk to BoB",
                                        "P pause   Q save and quit", NULL };
    panel_help(help);
    r_draw();
}

/* ---------- talking ---------- */
/* Someone says something: a box over the bottom of the map, the words
   appear letter by letter (with a voice), then press a key. */
static void r_say(const char *who, int color, const char *voice, const char *text) {
    box(14, 3, 42, 5, color, who);
    blank(15, 4, 42, 5);
    talk_start(14, 4, 40, 4, text, voice);
    put(19, 36, 90, "ENTER »");
    while (talk_on) if (wait_key(30)) talk_finish();
    flush_keys();
    while (wait_key(100000) == 0) { }
    talk_quiet();
    snd("move");
    box(2, 2, 44, 19, 33, NULL);                    /* the map again */
    r_draw();
}

/* BoB says something in his bubble (it doesn't wait) */
static void r_bob(enum mood m, const char *text) {
    panel_say(m, text);
}

/* ---------- the shop ---------- */
static void r_shop(void) {
    r_say("Mira", 93, "smug", "Welcome to Mira's shop! Potions, armor, a fine sword... Have a look!");
    int sel = 0;
    while (1) {
        const char *name[6];
        int price[6], n = 0, what[6];
        name[n] = "Potion  (+25 HP)"; price[n] = 10; what[n++] = 0;
        name[n] = "Ether   (+6 SP)";  price[n] = 15; what[n++] = 1;
        if (Q.weapon < 1) { name[n] = "Sword   (attack +4)"; price[n] = 50; what[n++] = 2; }
        if (Q.armor < 1) { name[n] = "Leather armor (defense +2)"; price[n] = 40; what[n++] = 3; }
        if (Q.armor < 2) { name[n] = "Knight armor  (defense +5)"; price[n] = 120; what[n++] = 4; }
        if (sel >= n) sel = n - 1;
        box(5, 6, 36, n + 4, 93, "MIRA'S SHOP");
        blank(6, 7, 36, n + 4);
        for (int i = 0; i < n; i++)
            put(7 + i, 8, i == sel ? 97 : 37, fmt("%s %-27s %3d g", i == sel ? "»" : " ", name[i], price[i]));
        put(8 + n, 8, 93, fmt("You have %d gold, %d potions", Q.gold, Q.potions));
        put(9 + n, 8, 90, "ENTER buy   ESC/Q leave");
        r_panel();
        int k = wait_key(100000);
        if (is_quit(k) || k == 27) break;
        if (is_up(k) && sel > 0) { sel--; snd("move"); }
        if (is_down(k) && sel < n - 1) { sel++; snd("move"); }
        if (!is_enter(k) && k != ' ') continue;
        if (Q.gold < price[sel]) { snd("error"); r_bob(SAD, "Not enough gold... Monsters drop gold, let's go get some!"); continue; }
        Q.gold -= price[sel];
        snd("gold");
        switch (what[sel]) {
        case 0: Q.potions++; r_bob(HAPPY, "A potion! Drink it in a fight when your HP is low."); break;
        case 1: Q.ethers++; r_bob(HAPPY, "An ether: it fills up your SP for Spin attacks."); break;
        case 2: Q.weapon = 1; r_bob(SMUG, "A real sword! Monsters, beware! Hehe."); break;
        case 3: Q.armor = 1; r_bob(HAPPY, "Leather armor! Monsters hit you less now."); break;
        case 4: Q.armor = 2; r_bob(SMUG, "Knight armor! You look so cool. Hehe."); break;
        }
    }
    snd("back");
    box(2, 2, 44, 19, 33, NULL);
    r_draw();
}

/* ---------- items (I) ---------- */
static void r_items(void) {
    while (1) {
        box(4, 5, 38, 12, 96, "YOU AND BoB");
        blank(5, 6, 38, 12);
        put(5, 7, 97, fmt("%s, level %d", *player_name() ? player_name() : "You", Q.lvl));
        put(6, 7, 37, fmt("HP %d/%d    SP %d/%d", Q.hp, Q.mhp, Q.sp, Q.msp));
        put(7, 7, 37, fmt("XP %d   (%d more for level %d)", Q.xp, r_need() - Q.xp, Q.lvl + 1));
        put(8, 7, 37, fmt("Attack %d   Defense %d", r_atk(), r_def()));
        put(9, 7, 37, fmt("Weapon: %s   Armor: %s", WEAPON[Q.weapon], ARMOR[Q.armor]));
        put(10, 7, 93, fmt("Gold %d   Potions %d   Ethers %d", Q.gold, Q.potions, Q.ethers));
        put(11, 7, 92, fmt("BoB: HP %d in fights, energy %d/%d%s", r_bmax(), Q.bbp, r_bbpmax(),
                            Q.lvl >= 4 ? ", knows BIG ZAP" : ""));
        put(12, 7, 96, fmt("Crystals: %d of 3", r_crystals()));
        put(13, 7, 90, fmt("Played: %s", mmss(Q.secs + (now_ms() - rstart) / 1000)));
        put(15, 7, 90, "1 drink a potion   2 an ether   ESC back");
        int k = wait_key(100000);
        if (k == '1') {
            if (!Q.potions) { snd("error"); r_bob(SAD, "No potions left! Mira sells them."); continue; }
            if (Q.hp == Q.mhp) { r_bob(HAPPY, "Your HP is full already!"); continue; }
            Q.potions--; Q.hp = Q.hp + 25 > Q.mhp ? Q.mhp : Q.hp + 25;
            snd("life");
            r_bob(HAPPY, "Glug glug! Feeling better?");
            continue;
        }
        if (k == '2') {
            if (!Q.ethers) { snd("error"); r_bob(SAD, "No ethers left! Mira sells them."); continue; }
            Q.ethers--; Q.sp = Q.sp + 6 > Q.msp ? Q.msp : Q.sp + 6;
            snd("life");
            r_bob(HAPPY, "Your SP is back up! Spin time!");
            continue;
        }
        if (k) break;
    }
    snd("back");
    box(2, 2, 44, 19, 33, NULL);
    r_draw();
}

/* ---------- fights ---------- */
/* the stickman (you) and mini-BoB, in a fight */
static void r_draw_you(int row, int col, int pose, int color) {
    static const char *const P[4][4] = {
        { "  O  ", " /|\\ ", "  |  ", " / \\ " },      /* standing */
        { "  O  ", "  |\\_", "  |  ", " / \\ " },      /* hitting with the stick */
        { " \\O/ ", "  |  ", "  |  ", " / \\ " },      /* spin! (and: cheering) */
        { "     ", "     ", "     ", "o_/\\_" },      /* fainted */
    };
    for (int i = 0; i < 4; i++) put(row + i, col, color, P[pose][i]);
}

static void r_draw_minibob(int row, int col, int dizzy) {
    put(row, col, 32, "▄▄▄▄▄");
    at(row + 1, col); printf(dizzy ? "\033[30;42m x x \033[0m" : "\033[30;42m ▀ ▀ \033[0m");
    at(row + 2, col); printf("\033[30;42m▀▄▄▄▀\033[0m");
    put(row + 3, col, 32, "▀▀▀▀▀");
}

static void r_hp_line(int row, const char *who, int color, int hp, int max, const char *extra) {
    blank(row, 4, 42, 1);
    at(row, 5);
    printf("\033[1;%dm%-4s\033[0m \033[%dm%s\033[0m %3d/%-3d %s", color, who,
           hp * 3 < max ? 91 : 92, bar(hp > 0 ? hp : 0, max, 12), hp > 0 ? hp : 0, max, extra);
}

static char rlog[4][48];
static void r_log(const char *text) {
    memmove(rlog[0], rlog[1], sizeof rlog[0] * 3);
    snprintf(rlog[3], sizeof rlog[3], "%s", text);
}

static void r_battle_draw(int type, int ehp, int bhp, int bmax, int sel, int you_pose, int foe_color) {
    const struct foe *f = &FOES[type];
    blank(3, 3, 44, 19);
    center(3, 22, 25, f->color, f->name);
    at(4, 26);
    printf("\033[%dm%s\033[0m \033[37m%d\033[0m", ehp * 3 < f->hp ? 91 : 93, bar(ehp > 0 ? ehp : 0, f->hp, 12), ehp > 0 ? ehp : 0);
    for (int i = 0; i < 5; i++) put(5 + i, 24, foe_color ? foe_color : f->color, f->art[i]);
    r_draw_you(9, 7, you_pose, Q.hp > 0 ? 97 : 90);
    r_draw_minibob(9, 14, bhp <= 0);
    put(13, 4, 90, "──────────────────────────────────────────");
    r_hp_line(14, *player_name() ? you_label("YOU") : "YOU", 97, Q.hp, Q.mhp, fmt("SP %d/%d", Q.sp, Q.msp));
    r_hp_line(15, "BoB", 92, bhp, bmax, bhp > 0 ? fmt("energy %d", Q.bbp) : "dizzy!");
    put(16, 4, 90, "──────────────────────────────────────────");
    const char *opt[4] = { "Attack", "Spin (3 SP)", fmt("Potion (%d)", Q.potions), "Run" };
    for (int i = 0; i < 4; i++) {
        int dim = (i == 1 && Q.sp < 3) || (i == 2 && !Q.potions) || (i == 3 && f->boss);
        put(17 + i, 5, i == sel ? 97 : dim ? 90 : 37, fmt("%s%d %s", i == sel ? "»" : " ", i + 1, opt[i]));
    }
    for (int i = 0; i < 4; i++) put(17 + i, 22, i == 3 ? 97 : 37, rlog[i]);
    r_panel();
}

/* show a moment of the fight: a message, a sound, a short wait */
static void r_beat(int type, int ehp, int bhp, int bmax, const char *msg, const char *sound,
                   int you_pose, int foe_color, int ms) {
    r_log(msg);
    if (sound) snd(sound);
    r_battle_draw(type, ehp, bhp, bmax, -1, you_pose, foe_color);
    fflush(stdout);
    pause_ms(ms);
}

/* A fight. Returns 1 = you won, 0 = you fainted, 2 = you ran away. */
static int r_battle(int type) {
    const struct foe *f = &FOES[type];
    int ehp = f->hp, bmax = r_bmax(), bhp = bmax, turn = 0, wizard_healed = 0, sel = 0, bob_down_said = 0;
    static const char *const bob_zap[] = { "Take that! ZAP!", "Bzzzt! Hehe.", "ZAP! Did that tickle?", "My famous zap!" };
    static const char *const bob_heal[] = { "Hang on, I'll heal you!", "Here, take some of my energy!", "Don't faint on me now!" };
    music_start(f->boss ? "quest-boss" : "quest-battle");
    memset(rlog, 0, sizeof rlog);
    snd("go");
    for (int i = 0; i < 3; i++) {                  /* a quick flash: a fight starts! */
        blank(3, 3, 44, 19);
        center(11, 3, 44, i % 2 ? 97 : f->color, f->boss ? "!!! A BOSS !!!" : "! A MONSTER !");
        fflush(stdout);
        pause_ms(120);
    }
    r_log(fmt("%s appears!", f->name));
    if (f->boss == 3) r_bob(MAD, "It's Grumble himself! This is it, everything we've got!");
    else if (f->boss) r_bob(SMUG, fmt("The %s! It has a crystal. We can do this!", f->name));
    else r_bob(HAPPY, fmt("A %s! Let's go!", f->name));
    set_chat_state("%s is fighting a %s in BoB's Quest (an adventure game). You (BoB) are fighting next to "
                   "them. Their HP %d/%d, SP %d, %d potions. The %s has %d of %d HP.", who_player(),
                   f->name, Q.hp, Q.mhp, Q.sp, Q.potions, f->name, ehp, f->hp);

    while (1) {
        /* ---- your turn: pick what to do ---- */
        int act = -1;
        while (act < 0) {
            r_battle_draw(type, ehp, bhp, bmax, sel, 0, 0);
            int k = wait_key(100000);
            if (is_up(k) && sel > 0) { sel--; snd("move"); }
            if (is_down(k) && sel < 3) { sel++; snd("move"); }
            if (k >= '1' && k <= '4') { sel = k - '1'; k = '\r'; }
            if (k == 't') { bob_chat(); r_screen(); continue; }
            if (k == 'p') { paused(9, 11); continue; }
            if (!is_enter(k) && k != ' ') continue;
            if (sel == 1 && Q.sp < 3) { snd("error"); r_log("Not enough SP!"); continue; }
            if (sel == 2 && !Q.potions) { snd("error"); r_log("No potions left!"); continue; }
            if (sel == 3 && f->boss) { snd("error"); r_log("You can't run from a boss!"); continue; }
            act = sel;
        }
        snd("select");

        if (act == 0 || act == 1) {                 /* attack / spin */
            int dmg = act == 0 ? r_atk() + rand() % 3 - f->def : 2 * r_atk() + rand() % 4 - f->def;
            if (act == 1) Q.sp -= 3;
            if (dmg < 1) dmg = 1;
            if (type == 4 && rand() % 4 == 0) {     /* ghosts are hard to hit */
                r_beat(type, ehp, bhp, bmax, "You swing... it floats away!", "back", act == 0 ? 1 : 2, 0, 700);
            } else {
                int crit = act == 0 && rand() % 10 == 0;
                if (crit) dmg *= 2;
                ehp -= dmg;
                r_beat(type, ehp, bhp, bmax, fmt("%s%s: %d damage!", crit ? "CRITICAL! " : "",
                       act == 0 ? "You hit it" : "SPIN ATTACK", dmg), act == 0 ? "hit" : "brick", act == 0 ? 1 : 2, 91, 450);
                r_battle_draw(type, ehp, bhp, bmax, -1, 0, 0);
                pause_ms(200);
            }
        } else if (act == 2) {                      /* potion */
            Q.potions--;
            int h = Q.hp + 25 > Q.mhp ? Q.mhp - Q.hp : 25;
            Q.hp += h;
            r_beat(type, ehp, bhp, bmax, fmt("Glug glug! +%d HP", h), "life", 2, 0, 600);
        } else {                                    /* run */
            if (rand() % 10 < 6) {
                r_beat(type, ehp, bhp, bmax, "You got away!", "back", 0, 0, 700);
                r_bob(SAD, "Phew! Let's get stronger first.");
                return 2;
            }
            r_beat(type, ehp, bhp, bmax, "You couldn't get away!", "error", 0, 0, 600);
        }

        /* ---- BoB's turn (he decides by himself) ---- */
        if (ehp > 0 && bhp > 0) {
            if (Q.hp * 100 / Q.mhp < 40 && Q.bbp >= 2) {
                int h = 12 + 3 * Q.lvl;
                if (Q.hp + h > Q.mhp) h = Q.mhp - Q.hp;
                Q.hp += h;
                Q.bbp -= 2;
                r_bob(HAPPY, PICK(bob_heal));
                r_beat(type, ehp, bhp, bmax, fmt("BoB heals you: +%d HP", h), "life", 0, 0, 800);
            } else {
                int big = Q.lvl >= 4;
                int dmg = 2 + 2 * Q.lvl + rand() % 3 + (big ? 4 : 0) - f->def / 2;
                if (dmg < 1) dmg = 1;
                ehp -= dmg;
                if (rand() % 3 == 0) r_bob(SMUG, PICK(bob_zap));
                r_beat(type, ehp, bhp, bmax, fmt("BoB's %s: %d damage!", big ? "BIG ZAP" : "zap", dmg), "check", 0, 96, 500);
            }
        }

        if (ehp <= 0) break;                        /* you won! (below) */

        /* ---- the monster's turn ---- */
        turn++;
        int hits = 1, both = 0, extra = 0;
        const char *move = "attacks";
        if (f->boss == 1 && turn % 3 == 0) { extra = 6; move = "does a BODY SLAM"; }
        if (f->boss == 2 && rand() % 10 < 3) { hits = 2; move = "attacks twice"; }
        if (f->boss == 3) {
            if (ehp * 2 < f->hp && !wizard_healed) {
                wizard_healed = 1;
                ehp += 40;
                r_bob(MAD, "He drank a dark potion! Keep going, he's tired!");
                r_beat(type, ehp, bhp, bmax, "Grumble drinks a potion: +40 HP", "smug", 0, 0, 900);
                continue;
            }
            if (turn % 3 == 0) { both = 1; move = "casts DARK FIRE"; }
        }
        for (int h = 0; h < hits; h++) {
            int at_bob = !both && bhp > 0 && rand() % 10 < 3;
            int dmg = f->atk + extra + rand() % 3 - (at_bob ? 1 : r_def());
            if (dmg < 1) dmg = 1;
            if (both) {                              /* hits you AND BoB */
                Q.hp -= dmg;
                if (bhp > 0) bhp -= dmg;
                r_beat(type, ehp, bhp, bmax, fmt("%s %s: %d to you both!", f->name, move, dmg), "boom", 0, 0, 900);
            } else if (at_bob) {
                bhp -= dmg;
                r_beat(type, ehp, bhp, bmax, fmt("It %s BoB: %d damage!", move, dmg), "hurt", 0, 0, 700);
            } else {
                Q.hp -= dmg;
                r_beat(type, ehp, bhp, bmax, fmt("It %s you: %d damage!", move, dmg), "hurt", 0, 0, 200);
                r_draw_you(9, 7, 0, 91);             /* you flash red */
                fflush(stdout);
                pause_ms(450);
            }
            if (Q.hp <= 0) break;
        }
        if (bhp <= 0 && !bob_down_said) {
            bob_down_said = 1;
            r_bob(SAD, "Ow ow ow... I'm dizzy... You'll have to do this one alone for now!");
        }
        if (Q.hp <= 0) {                             /* you fainted */
            Q.hp = 0;
            r_beat(type, ehp, bhp, bmax, "You fainted...", "lose", 3, 0, 1500);
            return 0;
        }
        if (Q.hp * 100 / Q.mhp < 30 && rand() % 2) r_bob(SAD, Q.potions ? "Careful! Your HP is low. Drink a potion!" : "Careful! Your HP is low!");
    }

    /* ---- you won ---- */
    r_beat(type, 0, bhp, bmax, fmt("The %s is beaten!", f->name), "win", 2, 90, 900);
    Q.xp += f->xp;
    Q.gold += f->gold;
    Q.bbp = Q.bbp + 1 > r_bbpmax() ? r_bbpmax() : Q.bbp + 1;   /* BoB gets a bit of energy back */
    if (f->xp) r_beat(type, 0, bhp, bmax, fmt("+%d XP, +%d gold", f->xp, f->gold), "gold", 2, 90, 700);
    if (!f->boss && rand() % 5 == 0) {
        Q.potions++;
        r_beat(type, 0, bhp, bmax, "It dropped a potion!", "life", 2, 90, 700);
    }
    while (Q.xp >= r_need()) {                       /* level up! (maybe more than once) */
        Q.xp -= r_need();
        Q.lvl++;
        Q.mhp += 7; Q.msp += 2; Q.atk += 2; Q.def += 1;
        Q.hp = Q.mhp; Q.sp = Q.msp; Q.bbp = r_bbpmax();
        r_beat(type, 0, bhp, bmax, fmt("LEVEL UP! You're level %d!", Q.lvl), "level", 2, 90, 1100);
        if (Q.lvl == 4) {
            r_bob(SMUG, "I learned BIG ZAP! Hehe, now I'm dangerous!");
            r_beat(type, 0, bhp, bmax, "BoB learned BIG ZAP!", "gold", 2, 90, 1100);
        } else r_bob(HAPPY, fmt("Level %d! You're getting so strong!", Q.lvl));
    }
    if (!f->boss) r_bob(HAPPY, f->xp >= 16 ? "Phew, that was a tough one. Nice!" : "We won! Hehe.");
    return 1;
}

/* ---------- the story ---------- */
static void r_music(void) { music_start(Q.map == 0 ? "quest-town" : "quest-wild"); }

/* go to another map */
static void r_go(int map, int x, int y) {
    r_load_map(map);
    Q.x = x; Q.y = y;
    Q.bx = x; Q.by = y;                            /* BoB: next to you */
    for (int d = 0; d < 4; d++) {
        int bx = x + (d == 0) - (d == 1), by = y + (d == 2) - (d == 3);
        if (r_walkable(bx, by) && r_mob_at(bx, by) < 0) { Q.bx = bx; Q.by = by; break; }
    }
    r_save();
    r_music();
    r_screen();
    static const char *const hello[RMAPS] = {
        "Home sweet Brightvale!", "Whisper Forest. Slimes and goblins live here... careful!",
        "Echo Cave. It's dark in here! Bats everywhere.", "The Wizard's Tower. I can feel the dark magic... brrr." };
    r_bob(map == 3 ? SAD : HAPPY, hello[map]);
}

/* you fainted: BoB brings you home */
static void r_faint(void) {
    r_screen();
    const char *name = *player_name() ? player_name() : "Hey";
    r_say("BoB", 92, "sad", fmt("%s! Hang on, I'll carry you home!", name));
    Q.gold /= 2;
    Q.hp = Q.mhp; Q.sp = Q.msp; Q.bbp = r_bbpmax();
    r_go(0, 4, 4);
    r_say("BoB", 92, "happy", "You're awake! You slept in my bed. You lost half your gold, though... Let's try again, stronger this time!");
}

/* a boss is beaten: its crystal! Returns 1 if that was the end of the game. */
static int r_boss_won(int boss) {
    Q.bosses |= 1 << (boss - 1);
    r_music();
    r_screen();
    static const char *const crystal[3] = { "the Forest Crystal", "the Cave Crystal", "the Tower Crystal" };
    snd("gold");
    r_say("", 96, "happy", fmt("You got %s! (%d of 3)", crystal[boss - 1], r_crystals()));
    if (boss == 1) r_say("BoB", 92, "happy", "One crystal! Two to go. The Elder said the next one is in Echo Cave, north of the village.");
    if (boss == 2) r_say("BoB", 92, "smug", "Two crystals! Now the sealed door at the top of the cave will open for us. Hehe!");
    r_save();
    return boss == 3;
}

/* walking into something that isn't floor */
static void r_bump(int x, int y) {
    char c = rmap[y][x];
    switch (c) {
    case 'D':                                         /* BoB's house: rest and save */
        Q.hp = Q.mhp; Q.sp = Q.msp; Q.bbp = r_bbpmax();
        r_save();
        snd("save");
        r_say("BoB", 92, "happy", "Home! Let's rest a bit... HP and SP are full again, and I saved our adventure.");
        break;
    case 'd':
        r_say("", 37, NULL, "The Elder's house. It's locked: the Elder is outside, next to the pond.");
        break;
    case 'S': case 'M':
        r_shop();
        break;
    case 'P':
        r_say("Signpost", 33, NULL, "EAST: Whisper Forest.   NORTH: Echo Cave.   Mira's shop: the house down the path, on the left.");
        break;
    case 'K': {
        static const char *const kid[] = {
            "Spin attacks hit twice as hard! But they need SP.",
            "My mom says the Bat King can attack two times in a row!",
            "If you're tired, rest at BoB's house. It's free!",
            "Ghosts are hard to hit. Just keep swinging!",
            "The Dark Wizard drinks a potion when he's hurt. Don't give up!",
            "Did you know? BoB gets stronger when you do!" };
        r_say("Kid", 96, "happy", PICK(kid));
        break;
    }
    case 'E':
        if (!Q.talked) {
            Q.talked = 1;
            r_say("Elder", 95, "sad", "Ah, the stickman and BoB! Thank goodness. Last night Grumble, the Dark Wizard, stole our 3 Light Crystals.");
            r_say("Elder", 95, "sad", "Without them Brightvale stays dark forever. One is in Whisper Forest, to the east. King Slime is sitting on it!");
            r_say("Elder", 95, "sad", "The second is in Echo Cave, to the north. And the last one is with Grumble, at the top of his tower.");
            r_say("BoB", 92, "smug", "Leave it to us! Right? ...Right?! Hehe. Let's buy a potion at Mira's first.");
            r_save();
        } else if (r_crystals() == 0) {
            r_say("Elder", 95, "sad", "Whisper Forest is to the east. King Slime has the first crystal. Be careful!");
        } else if (r_crystals() == 1) {
            r_say("Elder", 95, "happy", "You found one! Wonderful! The next one is in Echo Cave, to the north.");
        } else {
            r_say("Elder", 95, "happy", "Two crystals! The sealed door in the cave will open now. Grumble is waiting at the top of his tower.");
        }
        break;
    case 'C':
        for (int i = 0; i < NCHEST; i++) {
            if (RCHEST[i].map != Q.map || RCHEST[i].x != x || RCHEST[i].y != y) continue;
            Q.chests |= 1 << i;
            Q.potions += RCHEST[i].potions;
            Q.ethers += RCHEST[i].ethers;
            Q.gold += RCHEST[i].gold;
            if (RCHEST[i].weapon > Q.weapon) Q.weapon = RCHEST[i].weapon;
            rmap[y][x] = 'c';
            snd("gold");
            r_say("", 93, NULL, fmt("A treasure chest! Inside: %s", RCHEST[i].what));
            if (RCHEST[i].weapon) r_say("BoB", 92, "smug", "The LIGHT STICK! It glows! Grumble's going to be so scared. Hehe.");
        }
        break;
    case 'X':
        if (r_crystals() >= 2) {
            Q.door_open = 1;
            rmap[1][10] = rmap[1][11] = '.';
            snd("level");
            r_say("", 95, NULL, "The 2 crystals glow... and the sealed door slowly opens!");
            r_say("BoB", 92, "sad", "The Wizard's Tower is up there. Rest first if you need to. ...Ready?");
            r_save();
        } else {
            snd("error");
            r_say("", 95, NULL, "A sealed door with two round holes in it. It looks like something must go in them...");
            r_bob(HAPPY, "Two holes... two crystals? Let's find them first!");
        }
        break;
    case 'T': case '#': case '~': case 'R': case 'W':
        break;                                      /* just a wall */
    }
}

/* the monsters take a step (after you did) */
static void r_mobs_move(void) {
    for (int i = 0; i < nmob; i++) {
        if (!mob[i].alive || FOES[mob[i].type].boss || rand() % 10 >= 4) continue;
        int dx = Q.x - mob[i].x, dy = Q.y - mob[i].y, sx = 0, sy = 0;
        if (!rsafe && abs(dx) + abs(dy) <= 6) {      /* close: it comes for you */
            if (abs(dx) > abs(dy)) sx = dx > 0 ? 1 : -1; else sy = dy > 0 ? 1 : -1;
        } else {                                     /* far: it wanders around */
            int d = rand() % 4;
            sx = (d == 0) - (d == 1); sy = (d == 2) - (d == 3);
        }
        int nx = mob[i].x + sx, ny = mob[i].y + sy;
        if (rsafe && nx == Q.x && ny == Q.y) continue;
        if (!r_walkable(nx, ny) || r_mob_at(nx, ny) >= 0 || (nx == Q.bx && ny == Q.by)) continue;
        mob[i].x = nx; mob[i].y = ny;
    }
}

/* a fight with monster i on the map. Returns 1 if the game is won. */
static int r_fight(int i) {
    int res = r_battle(mob[i].type);
    int boss = FOES[mob[i].type].boss;
    if (res == 1) {
        mob[i].alive = 0;
        if (boss) return r_boss_won(boss);
        r_music();
        r_screen();
        return 0;
    }
    if (res == 0) { r_faint(); return 0; }
    rsafe = 3;                                       /* ran away: a few steps of peace */
    r_music();
    r_screen();
    return 0;
}

/* walk one square. Returns 1 if the game is won. */
static int r_step(int dx, int dy) {
    int nx = Q.x + dx, ny = Q.y + dy;
    if (nx < 0 || ny < 0 || nx >= RW || ny >= RH) return 0;
    int mi = r_mob_at(nx, ny);
    if (mi >= 0) return r_fight(mi);
    if (!r_walkable(nx, ny)) { r_bump(nx, ny); return 0; }
    Q.bx = Q.x; Q.by = Q.y;                        /* BoB steps where you were */
    Q.x = nx; Q.y = ny;
    if (rsafe) rsafe--;
    for (size_t e = 0; e < sizeof REXIT / sizeof REXIT[0]; e++)
        if (REXIT[e].map == Q.map && REXIT[e].x == nx && REXIT[e].y == ny) {
            r_go(REXIT[e].to, REXIT[e].tx, REXIT[e].ty);
            return 0;
        }
    r_mobs_move();
    mi = r_mob_at(Q.x, Q.y);                        /* a monster walked into you */
    if (mi >= 0) return r_fight(mi);
    r_draw();
    return 0;
}

/* the end! */
static void r_ending(struct result *r) {
    r_save();                                       /* (adds the last bit of time) */
    r_load_map(0);
    Q.x = 13; Q.y = 8; Q.bx = 12; Q.by = 8;
    music_start("quest-town");
    r_screen();
    r_say("Grumble", 95, "mad", "NOOO! My beautiful darkness! ...Fine. FINE. I'll go be grumpy somewhere else.");
    r_say("", 96, "happy", "With all 3 Light Crystals, you and BoB walk back home. Brightvale shines again!");
    r_say("Elder", 95, "happy", "You did it! The light is back! Brightvale will never forget the stickman and BoB!");
    r_say("BoB", 92, "happy", "We make a great team. Same time tomorrow? Hehe!");
    r->title = "THE END";
    r->good = 1;
    r->score = Q.secs;
    r->score_name = "TIME";
    r->best_key = "quest";
    r->lower_is_better = 1;
    r->time_format = 1;
    snprintf(r->info, sizeof r->info, "level %d     %d gold", Q.lvl, Q.gold);
    r->mood = HAPPY;
    snprintf(r->says, sizeof r->says, "You saved Brightvale! Best adventure ever. Want to go again?");
    remove(r_save_path());                          /* the next adventure starts fresh */
}

/* the title screen: continue, or a new adventure. Returns 0 if you went back. */
static int r_title(void) {
    int have = r_load_save();
    int sel = 0;
    while (1) {
        clear_screen();
        title_bar("BoB's QUEST", 93);
        box(2, 2, 44, 19, 33, NULL);
        big_text(4, 3 + (44 - big_width("QUEST", 2)) / 2, "QUEST", 2, GOLD);
        center(10, 3, 44, 37, "An adventure for a stickman and BoB");
        r_draw_you(12, 19, 2, 97);                   /* the two heroes */
        r_draw_minibob(12, 26, 0);
        const char *opt[2] = { have ? fmt("Continue: level %d, %s", Q.lvl, RMAP_NAME[Q.map]) : "", "New adventure" };
        int first = have ? 0 : 1;
        if (sel < first) sel = first;
        for (int i = first; i < 2; i++) put(17 + i, 5, i == sel ? 97 : 37, fmt("%s %s", i == sel ? "»" : " ", opt[i]));
        put(20, 5, 90, "ENTER start   Q back");
        panel_say(HAPPY, have ? "Welcome back, hero! Shall we continue?" : "An adventure! Just you and me. Ready?");
        static const char *const help[] = { "W/S or arrows   choose", "ENTER           start", "Q               back", NULL };
        panel_help(help);
        int k = wait_key(100000);
        if (is_quit(k) || k == 27) return 0;
        if (is_up(k) && sel > first) { sel--; snd("move"); }
        if (is_down(k) && sel < 1) { sel++; snd("move"); }
        if (!is_enter(k) && k != ' ') continue;
        snd("select");
        if (sel == 1) r_new();
        return sel == 1 ? 2 : 1;                     /* 2 = a new game */
    }
}

static void play_quest(struct result *r) {
    int how = r_title();
    if (!how) { r->quit = 1; return; }
    rstart = now_ms();
    rsafe = 0;
    r_load_map(Q.map);
    Q.bx = Q.x; Q.by = Q.y;
    if (r_walkable(Q.x - 1, Q.y)) Q.bx = Q.x - 1; else if (r_walkable(Q.x, Q.y + 1)) Q.by = Q.y + 1;
    r_music();
    r_screen();
    if (how == 2) {                                 /* a new adventure: the story begins */
        r_say("BoB", 92, "sad", "Wake up! WAKE UP! Something terrible happened... the Light Crystals are gone! The whole village went dark!");
        r_say("BoB", 92, "happy", "The Elder will know what to do. He's next to the pond, in the middle of the village. Let's go!");
        r_bob(HAPPY, "Walk with the arrows. Walk into people to talk to them!");
    } else r_bob(HAPPY, fmt("Welcome back! %s", r_quest_hint()));

    while (1) {
        int k = wait_key(100000);
        int won = 0;
        if (is_quit(k)) {                           /* Q: save and quit */
            r_save();
            r_bob(HAPPY, "Saved! See you soon, hero.");
            pause_ms(600);
            r->quit = 1;
            return;
        }
        if (is_up(k)) won = r_step(0, -1);
        else if (is_down(k)) won = r_step(0, 1);
        else if (is_left(k)) won = r_step(-1, 0);
        else if (is_right(k)) won = r_step(1, 0);
        else if (k == 'i') r_items();
        else if (k == 't') { bob_chat(); r_screen(); }
        else if (k == 'p' || k == 27) {
            if (paused(9, 11)) { r_save(); r->quit = 1; return; }
            r_screen();
        }
        if (won) { r_ending(r); return; }
    }
}
/* ================= MENU ================= */
struct game {
    const char *name;         /* for "games NAME" */
    const char *title;        /* shown in the menu */
    const char *about;        /* what BoB says about it */
    void (*play)(struct result *);
    const char *best_key;     /* best score shown in the menu (NULL = none) */
    int best_time;            /* 1 = the best is a time (m:ss) */
    int vs_bob;               /* 1 = you play against BoB (difficulty + 2 players) */
};

static const struct game games[] = {
    { "snake",  "SNAKE",       "Eat, grow, and don't crash! New walls on every level.",       play_snake,  "snake",        0, 0 },
    { "catch",  "CATCH",       "I drop stars from the sky. Catch them, dodge my bombs!",      play_catch,  "catch",        0, 0 },
    { "bricks", "BRICKS",      "I built 5 walls of bricks. Smash them all, I dare you!",      play_bricks, "bricks",       0, 0 },
    { "2048",   "2048",        "Slide the tiles and join equal numbers. Make 2048!",          play_2048,   "2048",         0, 0 },
    { "mines",  "MINES",       "I hid mines in a field. Open every safe square!",             play_mines,  "mines-normal", 1, 0 },
    { "blocks", "BLOCKS",      "Falling blocks! Fill whole rows to clear them.",              play_blocks, "blocks",       0, 0 },
    { "pong",   "PONG",        "Ping-pong against me (or a friend). I get faster!",           play_pong,   "pong",         0, 1 },
    { "tictac", "TIC TAC TOE", "Beat me 3 times and I get smarter. Or play a friend!",        play_tictac, "tictac",       0, 1 },
    { "guess",  "GUESS",       "Find my secret number, then I find yours. Fewest tries wins!", play_guess, "guess",        0, 1 },
    { "chess",  "CHESS",       "Chess against me, easy to hard. Or play a friend!",           play_chess,  NULL,           0, 1 },
    { "quest",  "BoB's QUEST", "An adventure! You're a stickman, I'm your buddy. Let's save Brightvale!", play_quest, "quest", 1, 0 },
};
#define NGAMES (int)(sizeof games / sizeof games[0])

/* Play game i again and again until the player is done */
static void run_game(int i) {
    while (1) {
        if (!need_big_screen()) return;
        struct result r;
        memset(&r, 0, sizeof r);
        r.score = -1;
        clear_screen();
        flush_keys();
        chat_game = games[i].title;               /* BoB's AI knows which game this is */
        const char *n = games[i].name;             /* its song */
        music_start(!strcmp(n, "snake") || !strcmp(n, "catch") || !strcmp(n, "bricks") || !strcmp(n, "pong") ? "action"
                    : !strcmp(n, "2048") || !strcmp(n, "mines") || !strcmp(n, "blocks") ? "puzzle" : "think");
        chat_state[0] = '\0';
        games[i].play(&r);
        if (r.quit) return;
        if (!game_over(&r)) return;
    }
}

static void menu(void) {
    int sel = 0;
    while (1) {
        if (!need_big_screen()) return;
        music_start("menu");                     /* (keeps playing if it already is) */
        clear_screen();
        big_text(2, 3, "GAMES", 2, GRASS);
        put(7, 3, 90, "BoB's games  ·  pick one and press ENTER (or click it)");
        for (int i = 0; i < NGAMES; i++) {
            int found = 0;
            long b = games[i].best_key ? best_get(games[i].best_key, &found) : 0;
            const char *best = found ? fmt("best %s", games[i].best_time ? mmss(b) : fmt("%ld", b)) : "";
            const char *tag = games[i].vs_bob ? "vs BoB" : "";
            at(9 + i, 3);
            char key = i < 10 ? '0' + (i + 1) % 10 : 'R';   /* the quick key: 1-9, 0, then R */
            if (i == sel)
                printf("\033[1;30;102m » %c  %-12s %-7s %-14s\033[0m", key, games[i].title, tag, best);
            else
                printf("\033[0;37m   %c  \033[1m%-12s\033[0;91m %-7s\033[0;90m %-14s\033[0m", key,
                       games[i].title, tag, best);
        }
        panel_say(HAPPY, games[sel].about);
        panel_stat(0, "GAME", 92, fmt("%d of %d", sel + 1, NGAMES));
        panel_stat(1, games[sel].vs_bob ? "PLAY" : "", 91, games[sel].vs_bob ? "vs BoB / 2P" : "");
        static const char *const help[] = { "W/S or arrows   choose", "ENTER           play",
                                            "1-9, 0, R       quick pick", "T               talk to BoB",
                                            "Z V M     big size, sound, music", "O               volume", "Q               quit", NULL };
        panel_help(help);
        center(23, 1, 80, 90, "Best scores are kept in ~/.local/share/bobos/games-best");

        int k = wait_key(100000);
        if (k == KCLICK && click_row >= 9 && click_row < 9 + NGAMES && click_col <= 48) {
            if (click_row - 9 == sel) k = '\r';         /* a click on the picked game: play it */
            else { sel = click_row - 9; snd("move"); }
        }
        if (is_quit(k) || k == 27) { snd("bye"); return; }
        if (is_up(k)) { sel = (sel + NGAMES - 1) % NGAMES; snd("move"); }
        if (is_down(k)) { sel = (sel + 1) % NGAMES; snd("move"); }
        if (k >= '0' && k <= '9') {
            int i = k == '0' ? 9 : k - '1';
            if (i < NGAMES) { sel = i; k = '\r'; }
        }
        if (k == 'r' && NGAMES > 10) { sel = 10; k = '\r'; }   /* R: the 11th game (BoB's Quest) */
        if (is_enter(k)) { snd("select"); run_game(sel); }
        if (k == 'o') {                          /* O: the volume sliders (the bobvolume command) */
            snd("select");
            term_end();
            if (system("bobvolume") != 0) { }    /* (not there: nothing happens) */
            term_start();
            continue;
        }
        if (k == 't') {
            chat_game = "the games menu";
            set_chat_state("%s is choosing a game in the menu; %s is selected (%s)", who_player(), games[sel].title, games[sel].about);
            bob_chat();
        }
    }
}

int main(int argc, char **argv) {
    srand(time(NULL));
    if (argc > 1) {                              /* games snake  -> start it directly */
        for (int i = 0; i < NGAMES; i++)
            if (strcmp(argv[1], games[i].name) == 0) {
                term_start();
                run_game(i);
                term_end();
                return 0;
            }
        printf("games: unknown game '%s'. The games are:", argv[1]);
        for (int i = 0; i < NGAMES; i++) printf(" %s", games[i].name);
        printf("\n");
        return 1;
    }
    term_start();
    snd("start");                                /* hello! */
    menu();
    term_end();
    return 0;
}
