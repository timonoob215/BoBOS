/* edit: BoB's text editor. Works like nano, in BoB green.
   Colors for C, shell and Python. The language is guessed from what the
   file SAYS (its first #! line, or typical signs), not from its name:
   see lang.h.

   Usage:  edit              new file
           edit hello.c      open (or create) hello.c

   Keys (^ = Ctrl, M- = Alt), same as nano, plus a few extras:
     ^G help      ^X exit       ^O save as            ^S save
     ^W search    M-W next      ^\ replace            ^_ go to line
     ^K cut       M-6 copy      ^U paste              ^C where am I?
     M-U undo     M-E redo      ^R insert a file      ^T run the file
     M-A start selecting (or hold Shift + arrows)     M-3 comment lines
     Tab / Shift+Tab: indent / unindent (the selected lines)
     ^A / ^E start / end of line   ^Y / ^V page up / down
     Ctrl+left/right: word by word M-\ / M-/ top / bottom of the file
     M-N line numbers on/off
   Mouse: click to move the cursor, drag to select, wheel to scroll.

   How it works: the file lives in memory as an array of lines (struct line).
   Every key changes that array (UPDATE), then the whole screen is drawn again
   from it (DRAW). The same loop as the games!

   Letters like ñ or é take 2 bytes (UTF-8) but 1 column on the screen, so
   the cursor always jumps over whole letters (see next_char/prev_char). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <termios.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include "face.h"
#include "lang.h"
#include "sound.h"              /* BoB's sound effects: snd("save") */

#define TAB 4
#define CTRL_KEY(k) ((k) & 0x1f)      /* Ctrl+S = 's' & 0x1f = 19 */
#define ALT(k) (2000 + (k))           /* Alt+U arrives as ESC then 'u' */

enum keys { K_LEFT = 1000, K_RIGHT, K_UP, K_DOWN, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL,
            K_SLEFT, K_SRIGHT, K_SUP, K_SDOWN, K_SHOME, K_SEND,      /* with Shift: select */
            K_CLEFT, K_CRIGHT,                                        /* with Ctrl: by word */
            K_BTAB, K_MOUSE };

/* BoB theme colors */
#define BAR   "\033[1;30;42m"         /* black on green: title bar and key names */
#define MSG   "\033[30;102m"          /* black on light green: messages */
#define DIM   "\033[90m"
#define RESET "\033[0m"

/* ================= the text ================= */
/* There is always at least 1 line (maybe empty). cy is 0 .. nlines-1. */
struct line { char *s; int len; };

static struct line *lines = NULL;
static int nlines = 0;
static int cx = 0, cy = 0;          /* cursor: byte in the line, and line number */
static int want_col = 0;            /* the column up/down tries to stay in */
static int rowoff = 0, coloff = 0;  /* scrolling */
static int term_rows = 24, term_cols = 80;
static int text_rows = 20;          /* rows for text (title, status and 2 key rows take 4) */
static char filename[256] = "";
static int dirty = 0;
static int show_numbers = 1;
static char msg[512] = "";
static const char *find_word = NULL;   /* highlighted while searching */

/* the selection: from the "mark" (mx, my) to the cursor */
static int mark_on = 0, mark_sticky = 0, mx = 0, my = 0;

/* What the 2 bottom rows show: normal keys, or the keys for a question */
enum { BOTTOM_NORMAL, BOTTOM_PROMPT, BOTTOM_YESNO, BOTTOM_REPLACE };
static int bottom = BOTTOM_NORMAL;
static char prompt_text[600] = "";     /* question being asked (shown on the status row) */

/* ================= letters (UTF-8) ================= */
/* In UTF-8 a letter like ñ is 2 bytes: a start byte and a "continuation"
   byte (10xxxxxx). The cursor must never stop in the middle of a letter. */
static int is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

static int next_char(const struct line *l, int x) {
    if (x >= l->len) return l->len;
    x++;
    while (x < l->len && is_cont(l->s[x])) x++;
    return x;
}

static int prev_char(const struct line *l, int x) {
    if (x <= 0) return 0;
    x--;
    while (x > 0 && is_cont(l->s[x])) x--;
    return x;
}

/* screen column of byte x (tabs take up to TAB columns, a letter 1 column) */
static int screen_col(const struct line *l, int x) {
    int col = 0;
    for (int i = 0; i < x && i < l->len; i++) {
        if (l->s[i] == '\t') col += TAB - (col % TAB);
        else if (!is_cont(l->s[i])) col++;
    }
    return col;
}

/* the other way: which byte is at screen column col? */
static int col_to_x(const struct line *l, int col) {
    int c = 0, x = 0;
    while (x < l->len) {
        int w = l->s[x] == '\t' ? TAB - (c % TAB) : 1;
        if (c + w > col) break;
        c += w;
        x = next_char(l, x);
    }
    return x;
}

/* ================= syntax colors ================= */
struct syntax {
    const char *name;
    const char *words[64];     /* keywords; ending with | means "type" (other color) */
    const char *comment;       /* single-line comment start */
    const char *mc_start, *mc_end;   /* multi-line comment (C only) */
};

static const struct syntax syntaxes[] = {
    { "C",
      { "if", "else", "for", "while", "do", "switch", "case", "default", "break",
        "continue", "return", "goto", "sizeof", "typedef", "struct", "union", "enum",
        "static", "const", "extern", "volatile",
        "int|", "char|", "long|", "short|", "unsigned|", "signed|", "float|", "double|",
        "void|", "size_t|", "FILE|", "NULL|", "true|", "false|", "bool|", NULL },
      "//", "/*", "*/" },
    { "shell",
      { "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done",
        "case", "esac", "in", "function", "return", "exit", "local", "export",
        "echo|", "cd|", "read|", "set|", "shift|", "printf|", "source|", NULL },
      "#", NULL, NULL },
    { "python",
      { "if", "elif", "else", "for", "while", "def", "class", "return", "import",
        "from", "as", "in", "not", "and", "or", "is", "try", "except", "finally",
        "with", "pass", "break", "continue", "lambda", "yield", "global", "raise",
        "True|", "False|", "None|", "print|", "len|", "range|", "self|", "input|",
        "int|", "str|", "list|", "dict|", NULL },
      "#", NULL, NULL },
};
static const struct syntax *syn = NULL;

/* Choose the colors by looking at the text itself (lang.h). We copy the
   first lines (up to 16 KB) into one piece of text for lang_guess.
   Called when a file is opened or saved, and after every change, so a new
   file gets its colors as soon as you type "#!/bin/python3". */
static void pick_syntax(void) {
    static char buf[16384];
    int n = 0;
    for (int i = 0; i < nlines && i < 300 && n < (int)sizeof buf - 1; i++) {
        int l = lines[i].len;
        if (n + l + 1 >= (int)sizeof buf) l = sizeof buf - n - 2;
        memcpy(buf + n, lines[i].s, l);
        n += l;
        buf[n++] = '\n';
    }
    switch (lang_guess(buf, n, filename)) {
    case LANG_C:  syn = &syntaxes[0]; break;
    case LANG_SH: syn = &syntaxes[1]; break;
    case LANG_PY: syn = &syntaxes[2]; break;
    default:      syn = NULL;
    }
}

/* colors (ANSI numbers). Search matches, the selection and the matching
   bracket are extra "marks" on top (bits above 255). */
enum { C_NORMAL = 0, C_COMMENT = 90, C_STRING = 33, C_NUMBER = 35, C_KEYWORD = 92, C_TYPE = 36,
       C_FUNC = 94, C_PREPROC = 95, C_CONST = 96 };
#define M_FOUND  256
#define M_SELECT 512
#define M_BRACE  1024

static int is_sep(int c) { return isspace(c) || c == '\0' || strchr(",.()+-/*=~%<>[];:{}!&|^?\"'", c) != NULL; }
static int is_word(int c) { return isalnum(c) || c == '_' || (c & 0x80); }

/* Fill color[] for one line. *in_mc says if we are inside a multi-line comment
   (it carries from one line to the next). */
static void highlight(const struct line *l, int *color, int *in_mc) {
    for (int i = 0; i < l->len; i++) color[i] = C_NORMAL;
    if (!syn) return;
    const char *s = l->s;
    int i = 0, prev_sep = 1, quote = 0;
    int cl = strlen(syn->comment);
    int first = 0;                                   /* first letter that isn't a space */
    while (first < l->len && isspace((unsigned char)s[first])) first++;
    if (syn == &syntaxes[0] && first < l->len && s[first] == '#') {   /* C: #include, #define ... */
        int end = first + 1;
        while (end < l->len && isalpha((unsigned char)s[end])) end++;
        for (int k = first; k < end; k++) color[k] = C_PREPROC;
        i = end;
    }
    while (i < l->len) {
        if (*in_mc) {                                   /* inside a C comment */
            color[i] = C_COMMENT;
            if (strncmp(s + i, syn->mc_end, 2) == 0) { color[i + 1] = C_COMMENT; i += 2; *in_mc = 0; prev_sep = 1; }
            else i++;
            continue;
        }
        if (quote) {                                    /* inside a string */
            color[i] = C_STRING;
            if (s[i] == '\\' && i + 1 < l->len) { color[i + 1] = C_STRING; i += 2; continue; }
            if (s[i] == quote) quote = 0;
            i++; prev_sep = 1;
            continue;
        }
        if (syn->mc_start && strncmp(s + i, syn->mc_start, 2) == 0) { *in_mc = 1; continue; }
        if (strncmp(s + i, syn->comment, cl) == 0) {    /* comment: rest of the line */
            for (int k = i; k < l->len; k++) color[k] = C_COMMENT;
            break;
        }
        if (s[i] == '"' || s[i] == '\'') { quote = s[i]; color[i] = C_STRING; i++; continue; }
        if (isdigit((unsigned char)s[i]) && prev_sep) {
            while (i < l->len && (isalnum((unsigned char)s[i]) || s[i] == '.')) color[i++] = C_NUMBER;
            prev_sep = 0;
            continue;
        }
        if (prev_sep && is_word((unsigned char)s[i])) {  /* a whole word starts here */
            int end = i;
            while (end < l->len && is_word((unsigned char)s[end])) end++;
            int wl = end - i, c = C_NORMAL;
            for (int k = 0; syn->words[k]; k++) {       /* a keyword? */
                int kl = strlen(syn->words[k]), type = syn->words[k][kl - 1] == '|';
                if (type) kl--;
                if (kl == wl && strncmp(s + i, syn->words[k], wl) == 0) { c = type ? C_TYPE : C_KEYWORD; break; }
            }
            if (c == C_NORMAL) {
                int j = end;
                while (j < l->len && s[j] == ' ') j++;
                int upper = wl > 1;                     /* ALL_CAPS words are constants */
                for (int k = i; k < end; k++) if (islower((unsigned char)s[k])) upper = 0;
                if (j < l->len && s[j] == '(') c = C_FUNC;          /* name( = a function */
                else if (upper && !isdigit((unsigned char)s[i])) c = C_CONST;
            }
            for (int k = i; k < end; k++) color[k] = c;
            i = end;
            prev_sep = 0;
            continue;
        }
        prev_sep = is_sep((unsigned char)s[i]);
        i++;
    }
}

/* ================= terminal ================= */
static struct termios term_old;

/* write() everything to the screen (the if just tells gcc we thought about errors) */
static void out(const char *s, int len) {
    if (write(STDOUT_FILENO, s, len) < 0) { }
}

/* the mouse: 1002 = clicks and drags, 1006 = a clear way to send the numbers */
#define MOUSE_ON  "\033[?1002h\033[?1006h"
#define MOUSE_OFF "\033[?1002l\033[?1006l"

static void term_end(void) {
    const char *reset = MOUSE_OFF "\033[0m\033[2J\033[H\033[?25h";
    out(reset, strlen(reset));
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &term_old);
}

static void raw_mode(void) {
    struct termios raw = term_old;
    raw.c_iflag &= ~(IXON | ICRNL);                    /* Ctrl+S/Ctrl+Q reach us; Enter stays '\r' */
    raw.c_lflag &= ~(ECHO | ICANON | ISIG | IEXTEN);   /* Ctrl+C, Ctrl+V, Ctrl+O reach us too */
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    out(MOUSE_ON, strlen(MOUSE_ON));
}

static void term_size(void) {
    struct winsize ws;                                 /* serial consoles often report 0x0 */
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 6 && ws.ws_col > 30) {
        term_rows = ws.ws_row;
        term_cols = ws.ws_col;
    }
    text_rows = term_rows - 4;
}

static void term_start(void) {
    tcgetattr(STDIN_FILENO, &term_old);
    atexit(term_end);
    raw_mode();
    term_size();
}

/* read one more byte of an escape sequence, waiting at most 60 ms */
static int more_byte(char *c) {
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
    if (poll(&p, 1, 60) <= 0) return 0;
    return read(STDIN_FILENO, c, 1) == 1;
}

static int mouse_b, mouse_x, mouse_y, mouse_down;     /* the last mouse event */

/* Keys come as bytes. Special keys are "escape sequences":
     ESC [ A          arrow up          ESC [ 1 ; 2 A   Shift+up (2 = Shift, 5 = Ctrl)
     ESC [ 3 ~        Delete            ESC [ Z         Shift+Tab
     ESC u            Alt+U             ESC [ < 0;12;5 M   mouse click at column 12, row 5 */
static int read_key(void) {
    char c;
    while (read(STDIN_FILENO, &c, 1) != 1)
        if (errno != EAGAIN && errno != EINTR) exit(1);
    if (c != 27) return (unsigned char)c;

    char b;
    if (!more_byte(&b)) return 27;                     /* ESC alone */
    if (b != '[' && b != 'O') return ALT(tolower((unsigned char)b));
    char seq[32];
    int n = 0;
    while (n < 31 && more_byte(&seq[n])) {             /* read until the last letter */
        n++;
        if (seq[n - 1] >= 0x40 && seq[n - 1] <= 0x7e) break;
    }
    seq[n] = '\0';
    char fin = n ? seq[n - 1] : 0;
    if (seq[0] == '<') {                               /* the mouse */
        if (sscanf(seq + 1, "%d;%d;%d", &mouse_b, &mouse_x, &mouse_y) == 3) {
            mouse_down = fin == 'M';
            return K_MOUSE;
        }
        return 0;
    }
    int a = 0, mod = 0;
    sscanf(seq, "%d;%d", &a, &mod);
    int shift = mod == 2, ctrl = mod == 5;
    switch (fin) {
    case 'A': return shift ? K_SUP : K_UP;
    case 'B': return shift ? K_SDOWN : K_DOWN;
    case 'C': return shift ? K_SRIGHT : ctrl ? K_CRIGHT : K_RIGHT;
    case 'D': return shift ? K_SLEFT : ctrl ? K_CLEFT : K_LEFT;
    case 'H': return shift ? K_SHOME : K_HOME;
    case 'F': return shift ? K_SEND : K_END;
    case 'Z': return K_BTAB;
    case '~':
        if (a == 1 || a == 7) return K_HOME;
        if (a == 4 || a == 8) return K_END;
        if (a == 3) return K_DEL;
        if (a == 5) return K_PGUP;
        if (a == 6) return K_PGDN;
    }
    return 0;                                          /* a key we don't know: ignore it */
}

/* ================= undo and redo ================= */
/* Before a change we save a copy of all the lines. M-U puts the last copy back,
   M-E brings back what M-U took away. Simple, and fine for normal files.
   Typing letters in a row counts as one change. */
#define MAX_UNDO 60
struct snapshot { struct line *lines; int n, cx, cy; };
static struct snapshot undo_stack[MAX_UNDO], redo_stack[MAX_UNDO];
static int nundo = 0, nredo = 0;
static int last_change = 0;            /* 1 = typing letters, 0 = something else */

static void free_lines(struct line *ls, int n) {
    for (int i = 0; i < n; i++) free(ls[i].s);
    free(ls);
}

static struct snapshot take_snapshot(void) {
    struct snapshot u;
    u.n = nlines; u.cx = cx; u.cy = cy;
    u.lines = malloc(sizeof(struct line) * nlines);
    for (int i = 0; i < nlines; i++) {
        u.lines[i].len = lines[i].len;
        u.lines[i].s = strdup(lines[i].s);
    }
    return u;
}

static void push(struct snapshot *stack, int *n, struct snapshot s) {
    if (*n == MAX_UNDO) {                              /* full: forget the oldest */
        free_lines(stack[0].lines, stack[0].n);
        memmove(stack, stack + 1, sizeof(struct snapshot) * (MAX_UNDO - 1));
        (*n)--;
    }
    stack[(*n)++] = s;
}

static void save_undo(int typing) {
    if (typing && last_change) return;          /* still the same typing burst */
    last_change = typing;
    push(undo_stack, &nundo, take_snapshot());
    while (nredo > 0) { nredo--; free_lines(redo_stack[nredo].lines, redo_stack[nredo].n); }  /* a new change: no more redo */
}

static void restore(struct snapshot s) {
    free_lines(lines, nlines);
    lines = s.lines; nlines = s.n; cx = s.cx; cy = s.cy;
    if (cy >= nlines) cy = nlines - 1;
    if (cx > lines[cy].len) cx = lines[cy].len;
    last_change = 0;
    mark_on = 0;
    dirty = 1;
}

static void undo(void) {
    if (nundo == 0) { snprintf(msg, sizeof msg, "Nothing to undo"); return; }
    push(redo_stack, &nredo, take_snapshot());
    restore(undo_stack[--nundo]);
    snprintf(msg, sizeof msg, "Undid a change   (M-E = redo)");
}

static void redo(void) {
    if (nredo == 0) { snprintf(msg, sizeof msg, "Nothing to redo"); return; }
    push(undo_stack, &nundo, take_snapshot());
    restore(redo_stack[--nredo]);
    snprintf(msg, sizeof msg, "Redid a change");
}

/* ================= editing the lines ================= */
static void insert_line(int at, const char *s, int len) {
    lines = realloc(lines, sizeof(struct line) * (nlines + 1));
    memmove(&lines[at + 1], &lines[at], sizeof(struct line) * (nlines - at));
    lines[at].s = malloc(len + 1);
    memcpy(lines[at].s, s, len);
    lines[at].s[len] = '\0';
    lines[at].len = len;
    nlines++;
}

static void delete_line(int at) {
    free(lines[at].s);
    memmove(&lines[at], &lines[at + 1], sizeof(struct line) * (nlines - at - 1));
    nlines--;
    if (nlines == 0) insert_line(0, "", 0);          /* always keep 1 line */
}

/* put n bytes into line y at byte x */
static void line_insert(int y, int x, const char *s, int n) {
    struct line *l = &lines[y];
    l->s = realloc(l->s, l->len + n + 1);
    memmove(l->s + x + n, l->s + x, l->len - x + 1);
    memcpy(l->s + x, s, n);
    l->len += n;
}

/* take n bytes out of line y at byte x */
static void line_remove(int y, int x, int n) {
    struct line *l = &lines[y];
    memmove(l->s + x, l->s + x + n, l->len - x - n + 1);
    l->len -= n;
}

/* ---- the selection ---- */
static int has_sel(void) { return mark_on && (my != cy || mx != cx); }

/* the selection in order: (y1,x1) comes before (y2,x2) */
static void sel_range(int *y1, int *x1, int *y2, int *x2) {
    if (my < cy || (my == cy && mx < cx)) { *y1 = my; *x1 = mx; *y2 = cy; *x2 = cx; }
    else { *y1 = cy; *x1 = cx; *y2 = my; *x2 = mx; }
}

/* the text between two places, with '\n' between lines (free it after) */
static char *get_text(int y1, int x1, int y2, int x2, int *outlen) {
    int cap = 1;
    for (int y = y1; y <= y2; y++) cap += lines[y].len + 1;
    char *t = malloc(cap);
    int n = 0;
    for (int y = y1; y <= y2; y++) {
        int a = y == y1 ? x1 : 0, b = y == y2 ? x2 : lines[y].len;
        memcpy(t + n, lines[y].s + a, b - a);
        n += b - a;
        if (y < y2) t[n++] = '\n';
    }
    t[n] = '\0';
    *outlen = n;
    return t;
}

/* remove the text between two places; the cursor goes there */
static void delete_range(int y1, int x1, int y2, int x2) {
    struct line *b = &lines[y2];
    int tail = b->len - x2;
    char *joined = malloc(x1 + tail + 1);
    memcpy(joined, lines[y1].s, x1);
    memcpy(joined + x1, b->s + x2, tail);
    joined[x1 + tail] = '\0';
    for (int y = y2; y > y1; y--) delete_line(y);
    free(lines[y1].s);
    lines[y1].s = joined;
    lines[y1].len = x1 + tail;
    cy = y1; cx = x1;
    dirty = 1;
}

static void delete_selection(void) {
    int y1, x1, y2, x2;
    sel_range(&y1, &x1, &y2, &x2);
    delete_range(y1, x1, y2, x2);
    mark_on = mark_sticky = 0;
}

/* put text (maybe with '\n's) at the cursor; the cursor ends up after it */
static void insert_text(const char *t, int len) {
    int i = 0;
    while (i < len) {
        int j = i;
        while (j < len && t[j] != '\n') j++;
        line_insert(cy, cx, t + i, j - i);            /* the part up to the next newline */
        cx += j - i;
        if (j < len) {                                /* a newline: split the line here */
            struct line *l = &lines[cy];
            insert_line(cy + 1, l->s + cx, l->len - cx);
            l = &lines[cy];                           /* (lines[] may have moved) */
            l->len = cx;
            l->s[cx] = '\0';
            cy++;
            cx = 0;
        }
        i = j + 1;
    }
    dirty = 1;
}

static void insert_char(int c) {
    save_undo(1);
    if (has_sel()) delete_selection();
    char ch = c;
    /* typing } on an empty line: take back one level of indentation */
    if (c == '}' && cx >= TAB) {
        int spaces = 1;
        for (int i = 0; i < cx; i++) if (lines[cy].s[i] != ' ') spaces = 0;
        if (spaces) { line_remove(cy, cx - TAB, TAB); cx -= TAB; }
    }
    line_insert(cy, cx, &ch, 1);
    cx++;
    dirty = 1;
}

/* does this file indent with tab characters? Then Tab puts a tab, else 4 spaces. */
static int uses_tabs(void) {
    for (int i = 0; i < nlines && i < 500; i++) if (lines[i].len && lines[i].s[0] == '\t') return 1;
    return 0;
}

/* Enter: split the line, keep the indentation. After { [ ( or a Python ":",
   the new line gets one more level. "{|}" becomes 3 lines with the cursor inside. */
static void insert_newline(void) {
    save_undo(0);
    if (has_sel()) delete_selection();
    struct line *l = &lines[cy];
    int indent = 0;
    while (indent < l->len && indent < cx && (l->s[indent] == ' ' || l->s[indent] == '\t')) indent++;
    int last = cx - 1;
    while (last >= 0 && l->s[last] == ' ') last--;
    char before = last >= 0 ? l->s[last] : 0, after = cx < l->len ? l->s[cx] : 0;
    int more = before == '{' || before == '[' || before == '(' ||
               (before == ':' && syn == &syntaxes[2]);
    char pad[256];
    int n = indent < 200 ? indent : 200;
    memcpy(pad, l->s, n);
    if (more) { memset(pad + n, ' ', TAB); }
    insert_text("\n", 1);
    line_insert(cy, 0, pad, n + (more ? TAB : 0));
    cx = n + (more ? TAB : 0);
    if (more && (after == '}' || after == ']' || after == ')')) {   /* {|} -> 3 lines */
        int keep = cx;
        insert_text("\n", 1);
        line_insert(cy, 0, pad, n);
        cy--;
        cx = keep;
    }
    dirty = 1;
}

static void backspace(void) {
    if (has_sel()) { save_undo(0); delete_selection(); return; }
    if (cx == 0 && cy == 0) return;
    save_undo(0);
    if (cx > 0) {
        int p = prev_char(&lines[cy], cx);
        line_remove(cy, p, cx - p);
        cx = p;
    } else {                                  /* join with the line above */
        int up = lines[cy - 1].len;
        delete_range(cy - 1, up, cy, 0);
    }
    dirty = 1;
}

static void delete_char(void) {              /* the Delete key */
    if (has_sel()) { save_undo(0); delete_selection(); return; }
    if (cx < lines[cy].len) {
        save_undo(0);
        line_remove(cy, cx, next_char(&lines[cy], cx) - cx);
        dirty = 1;
    } else if (cy + 1 < nlines) {
        save_undo(0);
        delete_range(cy, cx, cy + 1, 0);
    }
}

/* ---- cut (^K), copy (M-6), paste (^U) ----
   With a selection they use the selection. Without one, the whole line
   (^K several times in a row cuts several lines, like nano). */
static char *clip = NULL;
static int cliplen = 0;

static void set_clip(char *t, int n, int append) {
    if (append && clip) {
        clip = realloc(clip, cliplen + n + 1);
        memcpy(clip + cliplen, t, n + 1);
        cliplen += n;
        free(t);
    } else {
        free(clip);
        clip = t;
        cliplen = n;
    }
}

static void copy_or_cut(int cut, int append) {
    int y1, x1, y2, x2, n;
    if (has_sel()) {
        sel_range(&y1, &x1, &y2, &x2);
        char *t = get_text(y1, x1, y2, x2, &n);           /* first get the text (and n)... */
        set_clip(t, n, 0);                                /* ...then keep it */
        if (cut) { save_undo(0); delete_range(y1, x1, y2, x2); }
        snprintf(msg, sizeof msg, "%s %d character%s", cut ? "Cut" : "Copied", n, n == 1 ? "" : "s");
        mark_on = mark_sticky = 0;
        return;
    }
    char *t = malloc(lines[cy].len + 2);              /* the whole line, with its newline */
    memcpy(t, lines[cy].s, lines[cy].len);
    t[lines[cy].len] = '\n';
    t[lines[cy].len + 1] = '\0';
    set_clip(t, lines[cy].len + 1, append);
    if (cut) {
        save_undo(0);
        delete_line(cy);
        if (cy >= nlines) cy = nlines - 1;
        cx = 0;
        dirty = 1;
    } else snprintf(msg, sizeof msg, "Copied the line");
}

static void paste(void) {
    if (!clip || !cliplen) { snprintf(msg, sizeof msg, "Nothing to paste: cut or copy something first"); return; }
    save_undo(0);
    if (has_sel()) delete_selection();
    if (clip[cliplen - 1] == '\n' && !mark_on) cx = 0;    /* whole lines go above this line */
    insert_text(clip, cliplen);
}

/* ---- Tab / Shift+Tab on the selected lines, and M-3 (comments) ---- */
static void sel_lines(int *y1, int *y2) {
    if (!has_sel()) { *y1 = *y2 = cy; return; }
    int x1, x2;
    sel_range(y1, &x1, y2, &x2);
    if (x2 == 0 && *y2 > *y1) (*y2)--;               /* a selection ending at a line start */
}

static void shift_marks(int y, int at, int by) {      /* keep cursor and mark in place */
    if (cy == y && cx >= at) { cx += by; if (cx < at) cx = at; }
    if (my == y && mx >= at) { mx += by; if (mx < at) mx = at; }
}

static void indent_lines(int dir) {
    int y1, y2;
    sel_lines(&y1, &y2);
    save_undo(0);
    for (int y = y1; y <= y2; y++) {
        if (dir > 0) {
            if (lines[y].len == 0) continue;
            if (uses_tabs()) line_insert(y, 0, "\t", 1), shift_marks(y, 0, 1);
            else line_insert(y, 0, "    ", TAB), shift_marks(y, 0, TAB);
        } else {
            int n = 0;
            if (lines[y].len && lines[y].s[0] == '\t') n = 1;
            else while (n < TAB && n < lines[y].len && lines[y].s[n] == ' ') n++;
            if (n) { line_remove(y, 0, n); shift_marks(y, 0, -n); }
        }
    }
    dirty = 1;
}

static void toggle_comment(void) {
    const char *c = syn ? syn->comment : "#";
    int cl = strlen(c), y1, y2, all = 1, minind = 1000;
    sel_lines(&y1, &y2);
    for (int y = y1; y <= y2; y++) {                  /* are all these lines comments already? */
        int i = 0;
        while (i < lines[y].len && isspace((unsigned char)lines[y].s[i])) i++;
        if (i == lines[y].len) continue;
        if (i < minind) minind = i;
        if (strncmp(lines[y].s + i, c, cl) != 0) all = 0;
    }
    if (minind == 1000) return;
    save_undo(0);
    for (int y = y1; y <= y2; y++) {
        int i = 0;
        while (i < lines[y].len && isspace((unsigned char)lines[y].s[i])) i++;
        if (i == lines[y].len) continue;
        if (all) {                                    /* take the comment away */
            int n = cl + (lines[y].s[i + cl] == ' ');
            line_remove(y, i, n);
            shift_marks(y, i, -n);
        } else {                                      /* add "// " (or "# ") */
            char add[8];
            snprintf(add, sizeof add, "%s ", c);
            line_insert(y, minind, add, cl + 1);
            shift_marks(y, minind, cl + 1);
        }
    }
    snprintf(msg, sizeof msg, all ? "Uncommented" : "Commented out");
    dirty = 1;
}

/* ================= files ================= */
static int read_into(const char *name, int at) {   /* insert a file's lines at line 'at' */
    FILE *f = fopen(name, "r");
    if (!f) return -1;
    char *buf = NULL;
    size_t cap = 0;
    ssize_t n;
    int count = 0;
    while ((n = getline(&buf, &cap, f)) != -1) {
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
        insert_line(at + count++, buf, n);
    }
    free(buf);
    fclose(f);
    return count;
}

static int write_file(const char *name) {
    FILE *f = fopen(name, "w");
    if (!f) { snprintf(msg, sizeof msg, "Error writing %s: %s", name, strerror(errno)); snd("error"); return 0; }
    int n = nlines;
    if (n == 1 && lines[0].len == 0) n = 0;            /* an empty file stays empty */
    for (int i = 0; i < n; i++) fprintf(f, "%s\n", lines[i].s);
    fclose(f);
    dirty = 0;
    snd("save");
    snprintf(msg, sizeof msg, "Saved %s: %d line%s", name, n, n == 1 ? "" : "s");
    return 1;
}

/* ================= drawing ================= */
/* Output buffer: build the whole screen, then write it in one go (no flicker) */
static char *ob = NULL;
static int oblen = 0, obcap = 0;
static void ob_add(const char *s, int len) {
    if (oblen + len > obcap) { obcap = (oblen + len) * 2; ob = realloc(ob, obcap); }
    memcpy(ob + oblen, s, len);
    oblen += len;
}
static void ob_str(const char *s) { ob_add(s, strlen(s)); }
static void ob_spaces(int n) { while (n-- > 0) ob_add(" ", 1); }

/* how many columns a text takes (colour codes take none, ñ takes 1) */
static int cols_of(const char *s) {
    int n = 0;
    for (; *s; s++) {
        if (*s == '\033') { while (*s && *s != 'm') s++; if (!*s) break; continue; }
        if (!is_cont(*s)) n++;
    }
    return n;
}

/* One row of shortcuts like nano: "^G Help    ^O Save ..." */
static void ob_keys(const char *const *keys, int n) {
    int w = term_cols / 6;                 /* nano puts 6 per row */
    int used = 0;
    for (int i = 0; i < n && used + w <= term_cols; i++) {
        const char *k = keys[2 * i], *label = keys[2 * i + 1];
        ob_str(BAR); ob_str(k); ob_str(RESET);
        ob_str(" ");
        int len = strlen(k) + 1;
        int ll = strlen(label);
        if (len + ll > w - 1) ll = w - len - 1;           /* keep a space before the next one */
        if (ll > 0) ob_add(label, ll);
        ob_spaces(w - len - (ll > 0 ? ll : 0));
        used += w;
    }
    ob_str("\033[K");
}

/* Where is the bracket that matches the one at (y, x)? Returns 0 if none. */
static int find_match(int y, int x, int *my_out, int *mx_out) {
    static const char *open = "([{", *close = ")]}";
    char c = lines[y].s[x];
    const char *o = strchr(open, c), *cl = strchr(close, c);
    if (!c || (!o && !cl)) return 0;
    char want = o ? close[o - open] : open[cl - close];
    int dir = o ? 1 : -1, depth = 0;
    for (int n = 0; n < 3000 && y >= 0 && y < nlines; n++) {
        for (; x >= 0 && x < lines[y].len; x += dir) {
            if (lines[y].s[x] == c) depth++;
            else if (lines[y].s[x] == want && --depth == 0) { *my_out = y; *mx_out = x; return 1; }
        }
        y += dir;
        if (y >= 0 && y < nlines) x = dir > 0 ? 0 : lines[y].len - 1;
    }
    return 0;
}

/* a small BoB (the same art as in games.c), for the welcome screen */
static const char *const MINI_BOB[16] = {
    ".KKKKKKKKKKKKKK.", "KGGGGGGGGGGGGGGK", "KGKKGGGGGGGGGGGK", "KGKKGGGGGGGGKKGK",
    "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK",
    "KGKKGGGGGGGGKKGK", "KGKKGGGGGGGGKKGK", "KGGGGGGGGGGGKKGK", "KGGGGGGGGGGGGGGK",
    "KGKGGGGGGGGGGKGK", "KGGKKKKKKKKKKGGK", "KGGGGGGGGGGGGGGK", ".KKKKKKKKKKKKKK." };

static void ob_mini_bob_row(int r) {           /* one of BoB's 8 rows (2 pixel rows each) */
    char tmp[32];
    for (int x = 0; x < 16; x++) {
        char top = MINI_BOB[2 * r][x], bot = MINI_BOB[2 * r + 1][x];
        if (top == '.' && bot == '.') { ob_str("\033[0m "); continue; }
        if (top == '.') { snprintf(tmp, sizeof tmp, "\033[0;%dm\xe2\x96\x84", bot == 'G' ? 32 : 30); ob_str(tmp); continue; }
        snprintf(tmp, sizeof tmp, "\033[%d;%dm\xe2\x96\x80", top == 'G' ? 32 : 30, bot == 'G' ? 42 : bot == 'K' ? 40 : 49);
        ob_str(tmp);
    }
    ob_str(RESET);
}

/* The welcome screen in an empty new file: BoB and a few tips */
static int welcome_row(int r) {
    static const char *const tips[8] = {
        "\033[1;32mBoB edit\033[0m",
        "",
        "Start typing! Your text goes here.",
        "",
        "\033[32m^O\033[0m save    \033[32m^X\033[0m exit    \033[32m^G\033[0m all the keys",
        "\033[32m^T\033[0m run your program (C, Python, bash)",
        "\033[90mMouse: click, drag to select, wheel to scroll\033[0m",
        "",
    };
    int top = (text_rows - 8) / 2;
    if (r < top || r >= top + 8 || term_cols < 60) return 0;
    int left = (term_cols - 16 - 3 - 46) / 2;
    if (left < 1) left = 1;
    ob_spaces(left);
    ob_mini_bob_row(r - top);
    ob_str("   ");
    ob_str(tips[r - top]);
    return 1;
}

static void draw_screen(void) {
    term_size();
    int digits = 1;
    for (int n = nlines; n >= 10; n /= 10) digits++;
    int gutter = show_numbers ? (digits < 3 ? 3 : digits) + 2 : 0;
    int bar = nlines > text_rows;                     /* a scrollbar on the right? */
    int textw = term_cols - gutter - bar;
    int rx = screen_col(&lines[cy], cx);
    int empty = nlines == 1 && lines[0].len == 0 && !filename[0] && !dirty;

    /* scroll so the cursor is visible */
    if (cy < rowoff) rowoff = cy;
    if (cy >= rowoff + text_rows) rowoff = cy - text_rows + 1;
    if (rx < coloff) coloff = rx;
    if (rx >= coloff + textw) coloff = rx - textw + 1;

    oblen = 0;
    ob_str("\033[?25l\033[H");

    /* ---- title bar: BoB green ---- */
    char left[64], title[300], right[96];
    snprintf(left, sizeof left, "  \xe2\x96\xa0 BoB edit");          /* ■ */
    snprintf(title, sizeof title, "%s", filename[0] ? filename : "new file");
    snprintf(right, sizeof right, "%s%s  ", dirty ? "\xe2\x80\xa2 modified   " : "", syn ? syn->name : "text");
    int ll = cols_of(left), tl = cols_of(title), rl = cols_of(right);
    int mid = (term_cols - tl) / 2;
    if (mid < ll + 1) mid = ll + 1;
    ob_str(BAR); ob_str(left);
    ob_spaces(mid - ll);
    if (mid + tl + rl > term_cols) tl = term_cols - mid - rl;
    if (tl > 0) ob_add(title, tl);
    ob_spaces(term_cols - mid - (tl > 0 ? tl : 0) - rl);
    ob_str(right);
    ob_str(RESET "\r\n");

    /* ---- the text ---- */
    int by = -1, bx = -1, oy = -1, ox = -1;            /* matching brackets */
    if (find_match(cy, cx, &by, &bx)) { oy = cy; ox = cx; }
    else if (cx > 0 && find_match(cy, cx - 1, &by, &bx)) { oy = cy; ox = cx - 1; }
    int sy1 = -1, sx1 = 0, sy2 = -1, sx2 = 0;
    if (has_sel()) sel_range(&sy1, &sx1, &sy2, &sx2);

    int in_mc = 0;                         /* comment state at the first visible line */
    int *color = malloc(sizeof(int));
    for (int i = 0; i < rowoff && i < nlines; i++) {
        color = realloc(color, sizeof(int) * (lines[i].len + 1));
        highlight(&lines[i], color, &in_mc);
    }
    int thumb = bar ? text_rows * text_rows / nlines : 0, tpos = 0;
    if (bar) {
        if (thumb < 1) thumb = 1;
        tpos = (nlines - text_rows) ? rowoff * (text_rows - thumb) / (nlines - text_rows) : 0;
    }
    char tmp[160];
    for (int r = 0; r < text_rows; r++) {
        int i = rowoff + r, used = 0;
        if (empty && welcome_row(r)) { ob_str("\033[K\r\n"); continue; }
        if (i < nlines) {
            if (show_numbers) {               /* the line number; yours is green */
                int w = gutter - 2 < 12 ? gutter - 2 : 12;
                if (i == cy) snprintf(tmp, sizeof tmp, BAR "%*d " RESET " ", w, i + 1);
                else snprintf(tmp, sizeof tmp, DIM "%*d  " RESET, w, i + 1);
                ob_str(tmp);
            }
            struct line *l = &lines[i];
            color = realloc(color, sizeof(int) * (l->len + 1));
            highlight(l, color, &in_mc);
            if (find_word && find_word[0]) {        /* mark search matches */
                int fl = strlen(find_word);
                for (char *p = strstr(l->s, find_word); p; p = strstr(p + fl, find_word))
                    for (int k = 0; k < fl; k++) color[p - l->s + k] |= M_FOUND;
            }
            if (i >= sy1 && i <= sy2 && sy1 >= 0)  /* mark the selection */
                for (int k = 0; k < l->len; k++)
                    if ((i > sy1 || k >= sx1) && (i < sy2 || k < sx2)) color[k] |= M_SELECT;
            if (i == oy) color[ox] |= M_BRACE;
            if (i == by) color[bx] |= M_BRACE;
            int col = 0, cur = -1;
            for (int j = 0; j < l->len; ) {
                int nj = next_char(l, j);
                int w = l->s[j] == '\t' ? TAB - (col % TAB) : 1;
                if (color[j] != cur) {
                    cur = color[j];
                    int fg = cur & 255;
                    if (cur & M_SELECT) snprintf(tmp, sizeof tmp, "\033[0;30;42m");
                    else if (cur & M_FOUND) snprintf(tmp, sizeof tmp, "\033[0;30;43m");
                    else if (cur & M_BRACE) snprintf(tmp, sizeof tmp, "\033[0;1;%d;7m", fg ? fg : 97);
                    else snprintf(tmp, sizeof tmp, "\033[0;%dm", fg);
                    ob_str(tmp);
                }
                for (int k = 0; k < w; k++, col++) {
                    if (col < coloff || col >= coloff + textw) continue;
                    if (l->s[j] == '\t') ob_add(" ", 1);
                    else if ((unsigned char)l->s[j] < 32) ob_add("?", 1);
                    else ob_add(l->s + j, nj - j);     /* the whole letter */
                    used++;
                }
                j = nj;
            }
            if (i >= sy1 && i < sy2 && sy1 >= 0 && used < textw) { ob_str("\033[0;42m "); used++; }  /* the selected newline */
            ob_str(RESET);
        } else if (show_numbers) {
            ob_spaces(gutter - 2);
            ob_str(DIM "~" RESET " ");
            used = -1;
        }
        if (bar) {                                    /* the scrollbar */
            ob_str("\033[K");
            snprintf(tmp, sizeof tmp, "\033[%dG", term_cols);
            ob_str(tmp);
            ob_str(r >= tpos && r < tpos + thumb ? "\033[32m\xe2\x96\x90" RESET : DIM "\xe2\x94\x82" RESET);  /* ▐ │ */
            ob_str("\r\n");
        } else ob_str("\033[K\r\n");
    }
    free(color);

    /* ---- status row: a question, or a message + where you are ---- */
    int prompt_cursor = -1;
    if (bottom != BOTTOM_NORMAL) {
        ob_str(BAR);
        int pl = strlen(prompt_text);
        if (pl > term_cols) pl = term_cols;
        ob_add(prompt_text, pl);
        ob_spaces(term_cols - cols_of(prompt_text));
        ob_str(RESET);
        prompt_cursor = cols_of(prompt_text) + 1;
    } else {
        char where[160];
        int sel_n = 0;
        if (has_sel()) { int a, c; sel_lines(&a, &c); sel_n = c - a + 1; }
        snprintf(where, sizeof where, "%s%sLn %d/%d  Col %d ",
                 sel_n ? (sel_n == 1 ? "selecting  " : "") : "", mark_sticky && !sel_n ? "mark set  " : "",
                 cy + 1, nlines, rx + 1);
        char selinfo[40] = "";
        if (sel_n > 1) snprintf(selinfo, sizeof selinfo, "%d lines selected  ", sel_n);
        int wl = cols_of(where) + cols_of(selinfo);
        int room = term_cols - wl - 1;
        if (msg[0] && room > 6) {
            char m[600];
            snprintf(m, sizeof m, " %s ", msg);
            int ml = strlen(m);
            if (ml > room) ml = room;
            ob_str(MSG); ob_add(m, ml); ob_str(RESET);
            ob_spaces(room - ml);
        } else ob_spaces(room);
        ob_str(" " DIM); ob_str(selinfo); ob_str(where); ob_str(RESET);
    }
    ob_str("\033[K\r\n");

    /* ---- 2 rows of shortcuts ---- */
    static const char *const normal1[] = { "^G", "Help", "^O", "Save", "^W", "Find",
                                           "^K", "Cut", "M-6", "Copy", "^T", "Run" };
    static const char *const normal2[] = { "^X", "Exit", "M-U", "Undo", "^\\", "Replace",
                                           "^U", "Paste", "M-E", "Redo", "M-3", "Comment" };
    static const char *const prompt1[] = { "Enter", "OK", "^C", "Cancel" };
    static const char *const yesno1[]  = { " Y", "Yes", " N", "No", "^C", "Cancel" };
    static const char *const repl1[]   = { " Y", "Yes", " N", "No", " A", "All", "^C", "Cancel" };
    if (bottom == BOTTOM_NORMAL)      { ob_keys(normal1, 6); ob_str("\r\n"); ob_keys(normal2, 6); }
    else if (bottom == BOTTOM_PROMPT) { ob_keys(prompt1, 2); ob_str("\r\n\033[K"); }
    else if (bottom == BOTTOM_YESNO)  { ob_keys(yesno1, 3);  ob_str("\r\n\033[K"); }
    else                              { ob_keys(repl1, 4);   ob_str("\r\n\033[K"); }

    /* ---- put the real cursor where we are ---- */
    if (prompt_cursor >= 0)
        snprintf(tmp, sizeof tmp, "\033[%d;%dH\033[?25h", term_rows - 2, prompt_cursor);
    else if (empty)
        snprintf(tmp, sizeof tmp, "\033[2;%dH\033[?25h", gutter + 1);
    else
        snprintf(tmp, sizeof tmp, "\033[%d;%dH\033[?25h", cy - rowoff + 2, rx - coloff + gutter + 1);
    ob_str(tmp);
    out(ob, oblen);
}

/* Ask a question on the status row, nano style. buf may hold a default answer.
   Enter = OK (returns 1), ^C or Esc = cancel (returns 0). */
static int prompt(const char *question, char *buf, int size) {
    int len = strlen(buf);
    bottom = BOTTOM_PROMPT;
    while (1) {
        snprintf(prompt_text, sizeof prompt_text, "%s%s", question, buf);
        draw_screen();
        int k = read_key();
        if (k == 27 || k == CTRL_KEY('c')) { bottom = BOTTOM_NORMAL; snprintf(msg, sizeof msg, "Cancelled"); return 0; }
        if (k == '\r') { bottom = BOTTOM_NORMAL; return 1; }
        if ((k == 127 || k == CTRL_KEY('h')) && len > 0) {
            do len--; while (len > 0 && is_cont(buf[len]));      /* a whole letter */
            buf[len] = '\0';
        }
        else if (k >= 32 && k < 256 && k != 127 && len < size - 1) { buf[len++] = k; buf[len] = '\0'; }
    }
}

/* Ask a Y/N question. Returns 'y', 'n', 'a' (only if allow_all) or 0 for cancel. */
static int ask_yes_no(const char *question, int allow_all) {
    bottom = allow_all ? BOTTOM_REPLACE : BOTTOM_YESNO;
    snprintf(prompt_text, sizeof prompt_text, "%s", question);
    while (1) {
        draw_screen();
        int k = read_key();
        if (k < 128) k = tolower(k);
        if (k == 'y' || k == 'n' || (allow_all && k == 'a')) { bottom = BOTTOM_NORMAL; return k; }
        if (k == 27 || k == CTRL_KEY('c')) { bottom = BOTTOM_NORMAL; snprintf(msg, sizeof msg, "Cancelled"); return 0; }
    }
}

/* ^O: ask for the file name (the current one is the default) and save */
static int write_out(void) {
    char name[256];
    snprintf(name, sizeof name, "%s", filename);
    if (!prompt("File Name to Write: ", name, sizeof name) || !name[0]) return 0;
    if (write_file(name)) {
        snprintf(filename, sizeof filename, "%s", name);
        pick_syntax();
        return 1;
    }
    return 0;
}

/* ^G: help screen: all the keys in groups, and BoB */
static void help(void) {
    static const char *const col1[] = {
        "\033[1;32mFILE\033[0m",
        "\033[32m^S\033[0m      save",
        "\033[32m^O\033[0m      save as...",
        "\033[32m^R\033[0m      insert another file",
        "\033[32m^T\033[0m      run it (C, Python, bash)",
        "\033[32m^X\033[0m      exit",
        "",
        "\033[1;32mEDIT\033[0m",
        "\033[32m^K\033[0m      cut (line or selection)",
        "\033[32mM-6\033[0m     copy",
        "\033[32m^U\033[0m      paste",
        "\033[32mM-U M-E\033[0m undo, redo",
        "\033[32mTab\033[0m     indent (Shift+Tab: back)",
        "\033[32mM-3\033[0m     comment lines on/off",
        NULL };
    static const char *const col2[] = {
        "\033[1;32mSELECT\033[0m",
        "\033[32mShift+arrows\033[0m  select text",
        "\033[32mM-A\033[0m     start/stop selecting",
        "\033[32mmouse\033[0m   click, drag, wheel",
        "",
        "\033[1;32mFIND\033[0m",
        "\033[32m^W\033[0m      find      \033[32mM-W\033[0m next",
        "\033[32m^\\\033[0m      replace",
        "",
        "\033[1;32mMOVE\033[0m",
        "\033[32m^A ^E\033[0m   start, end of line",
        "\033[32m^Y ^V\033[0m   page up, page down",
        "\033[32mCtrl+arrows\033[0m   word by word",
        "\033[32mM-\\ M-/\033[0m top, end of file",
        "\033[32m^_\033[0m      go to line   \033[32m^C\033[0m where?",
        "\033[32mM-N\033[0m     line numbers on/off",
        NULL };
    oblen = 0;
    ob_str("\033[?25l\033[0m\033[2J\033[H");
    ob_str(BAR);
    const char *t = "  \xe2\x96\xa0 BoB edit - help";
    ob_str(t);
    ob_spaces(term_cols - cols_of(t));
    ob_str(RESET "\r\n\r\n");
    int wide = term_cols >= 100;                       /* room for BoB on the left? */
    int c2 = wide ? 61 : 42;
    for (int r = 0; r < 16 && r < term_rows - 4; r++) {
        ob_str("  ");
        int used = 2;
        if (wide) {
            if (r < 8) ob_mini_bob_row(r); else ob_spaces(16);
            ob_str("   ");
            used = 21;
        }
        if (r < 14 && col1[r]) { ob_str(col1[r]); used += cols_of(col1[r]); }
        if (col2[r] && term_cols >= 70) {
            ob_spaces(c2 - used > 1 ? c2 - used : 1);
            ob_str(col2[r]);
        }
        ob_str("\r\n");
    }
    ob_str("\r\n  " DIM "^ = Ctrl    M- = Alt (or Esc, then the key)" RESET "\r\n");
    ob_str("  " DIM "press any key to go back to your file" RESET);
    out(ob, oblen);
    read_key();
}

/* ^W: search forward from the cursor, wrapping around the end */
static char last_search[128] = "";

static int find_next(const char *word, int from_y, int from_x) {
    for (int n = 0; n <= nlines; n++) {
        int i = (from_y + n) % nlines;
        int start = (n == 0) ? from_x : 0;
        if (start > lines[i].len) continue;
        char *p = strstr(lines[i].s + start, word);
        if (p) { cy = i; cx = p - lines[i].s; return 1; }
    }
    return 0;
}

static void search_again(void) {
    if (!last_search[0]) { snprintf(msg, sizeof msg, "No search yet: use ^W first"); return; }
    find_word = last_search;
    int oy = cy, ox = cx;
    if (!find_next(last_search, cy, cx + 1)) snprintf(msg, sizeof msg, "\"%s\" not found", last_search);
    else if (cy < oy || (cy == oy && cx <= ox)) snprintf(msg, sizeof msg, "Search wrapped to the top");
}

static void where_is(void) {
    char word[128] = "";
    char q[200];
    if (last_search[0]) snprintf(q, sizeof q, "Search [%s]: ", last_search);
    else snprintf(q, sizeof q, "Search: ");
    if (!prompt(q, word, sizeof word)) return;
    if (word[0]) snprintf(last_search, sizeof last_search, "%s", word);
    search_again();
}

/* ^\: replace, asking for each match like nano */
static void replace(void) {
    char from[128] = "", to[128] = "";
    if (!prompt("Search (to replace): ", from, sizeof from) || !from[0]) return;
    if (!prompt("Replace with: ", to, sizeof to)) return;

    save_undo(0);
    int fl = strlen(from), tl = strlen(to), count = 0, all = 0;
    int start_y = cy, y = cy, x = cx;
    find_word = from;
    for (int passes = 0; passes <= nlines; passes++, y = (y + 1) % nlines, x = 0) {
        while (1) {
            char *p = strstr(lines[y].s + x, from);
            if (!p) break;
            cy = y; cx = p - lines[y].s;
            int ans = all ? 'y' : ask_yes_no("Replace this one?", 1);
            if (ans == 0) goto done;
            if (ans == 'a') { all = 1; ans = 'y'; }
            if (ans == 'y') {
                line_remove(y, cx, fl);
                line_insert(y, cx, to, tl);
                count++;
                x = cx + tl;
                dirty = 1;
            } else {
                x = cx + fl;
            }
        }
        if (passes > 0 && y == start_y) break;
    }
done:
    find_word = NULL;
    snprintf(msg, sizeof msg, "Replaced %d time%s", count, count == 1 ? "" : "s");
}

/* ^C: show where the cursor is */
static void location(void) {
    int total_chars = 0, before = 0, words = 0;
    for (int i = 0; i < nlines; i++) {
        if (i < cy) before += lines[i].len + 1;
        total_chars += lines[i].len + 1;
        for (int j = 0; j < lines[i].len; j++)
            if (!isspace((unsigned char)lines[i].s[j]) && (j == 0 || isspace((unsigned char)lines[i].s[j - 1]))) words++;
    }
    before += cx;
    snprintf(msg, sizeof msg, "line %d of %d (%d%%), column %d, %d words, %d characters",
             cy + 1, nlines, 100 * (cy + 1) / nlines, screen_col(&lines[cy], cx) + 1, words, total_chars);
}

/* ^_: go to a line number */
static void go_to_line(void) {
    char num[16] = "";
    if (!prompt("Go to line number: ", num, sizeof num)) return;
    int n = atoi(num);
    if (n < 1) n = 1;
    if (n > nlines) n = nlines;
    cy = n - 1;
    cx = 0;
    rowoff = cy > text_rows / 2 ? cy - text_rows / 2 : 0;   /* put it in the middle */
}

/* ^R: insert another file at the cursor */
static void read_file(void) {
    char name[256] = "";
    if (!prompt("File to insert: ", name, sizeof name) || !name[0]) return;
    save_undo(0);
    int n = read_into(name, cy);
    if (n < 0) { snprintf(msg, sizeof msg, "Can't open %s: %s", name, strerror(errno)); return; }
    dirty = 1;
    snprintf(msg, sizeof msg, "Inserted %d line%s", n, n == 1 ? "" : "s");
}

/* ^T: save, then run the file with the `run` command (python / bash / C).
   While it runs, the terminal goes back to normal mode so the program can
   use it, and Ctrl+C stops only the program, not the editor. */
static void run_file(void) {
    if (dirty || !filename[0]) {
        if (filename[0]) write_file(filename);
        else if (!write_out()) return;
    }
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &term_old);         /* normal terminal */
    const char *clr = MOUSE_OFF "\033[0m\033[2J\033[H\033[?25h";
    out(clr, strlen(clr));
    printf(BAR "  \xe2\x96\xa0 running %s  " RESET "\n\n", filename);
    fflush(stdout);

    signal(SIGINT, SIG_IGN);                               /* editor ignores Ctrl+C */
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGINT, SIG_DFL);                           /* ...the program doesn't */
        setenv("RUN_PLAIN", "1", 1);                       /* edit shows its own header */
        execlp("run", "run", filename, (char *)NULL);
        perror("run");
        _exit(127);
    }
    int status = 0;
    if (pid > 0) waitpid(pid, &status, 0);
    signal(SIGINT, SIG_DFL);

    snd(WIFEXITED(status) && WEXITSTATUS(status) == 0 ? "done" : "error");   /* worked, or not */
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        printf("\n\033[32m\xe2\x96\xa0 finished OK\033[0m   press Enter to go back to BoB edit");
    else if (WIFEXITED(status))
        printf("\n\033[33m\xe2\x96\xa0 finished with exit code %d\033[0m   press Enter to go back to BoB edit", WEXITSTATUS(status));
    else
        printf("\n\033[33m\xe2\x96\xa0 stopped\033[0m   press Enter to go back to BoB edit");
    fflush(stdout);
    int c;
    while ((c = getchar()) != '\n' && c != EOF) { }
    raw_mode();
}

/* ================= moving around ================= */
static void move(int k) {
    struct line *l = &lines[cy];
    switch (k) {
    case K_LEFT:
        if (cx > 0) cx = prev_char(l, cx);
        else if (cy > 0) { cy--; cx = lines[cy].len; }
        break;
    case K_RIGHT:
        if (cx < l->len) cx = next_char(l, cx);
        else if (cy + 1 < nlines) { cy++; cx = 0; }
        break;
    case K_CLEFT:                                       /* to the start of the word before */
        if (cx == 0) { move(K_LEFT); break; }
        while (cx > 0 && !is_word((unsigned char)l->s[cx - 1])) cx--;
        while (cx > 0 && is_word((unsigned char)l->s[cx - 1])) cx--;
        break;
    case K_CRIGHT:                                      /* to the end of the next word */
        if (cx == l->len) { move(K_RIGHT); break; }
        while (cx < l->len && !is_word((unsigned char)l->s[cx])) cx++;
        while (cx < l->len && is_word((unsigned char)l->s[cx])) cx++;
        break;
    case K_UP:   if (cy > 0) { cy--; cx = col_to_x(&lines[cy], want_col); } else cx = 0; return;
    case K_DOWN: if (cy + 1 < nlines) { cy++; cx = col_to_x(&lines[cy], want_col); } else cx = l->len; return;
    case K_PGUP: cy -= text_rows; if (cy < 0) cy = 0; cx = col_to_x(&lines[cy], want_col); return;
    case K_PGDN: cy += text_rows; if (cy >= nlines) cy = nlines - 1; cx = col_to_x(&lines[cy], want_col); return;
    case K_HOME: {                                      /* first press: after the indent; again: column 0 */
        int ind = 0;
        while (ind < l->len && isspace((unsigned char)l->s[ind])) ind++;
        cx = cx == ind ? 0 : ind;
        break;
    }
    case K_END: cx = l->len; break;
    }
    want_col = screen_col(&lines[cy], cx);              /* left/right change the column we keep */
}

/* the mouse: wheel scrolls, a click puts the cursor there, dragging selects */
static void mouse(void) {
    if (mouse_b & 64) {                                 /* the wheel (64 = up, 65 = down) */
        int d = (mouse_b & 1) ? 3 : -3;
        rowoff += d;
        if (rowoff > nlines - text_rows) rowoff = nlines - text_rows;
        if (rowoff < 0) rowoff = 0;
        if (cy < rowoff) cy = rowoff;
        if (cy >= rowoff + text_rows) cy = rowoff + text_rows - 1;
        if (cy >= nlines) cy = nlines - 1;
        cx = col_to_x(&lines[cy], want_col);
        return;
    }
    int row = mouse_y - 2;                              /* row 1 is the title bar */
    if (row < 0 || row >= text_rows) return;
    int digits = 1;
    for (int n = nlines; n >= 10; n /= 10) digits++;
    int gutter = show_numbers ? (digits < 3 ? 3 : digits) + 2 : 0;
    int y = rowoff + row;
    if (y >= nlines) y = nlines - 1;
    int x = col_to_x(&lines[y], mouse_x - 1 - gutter + coloff < 0 ? 0 : mouse_x - 1 - gutter + coloff);
    int button = mouse_b & 3, drag = mouse_b & 32;
    if (button == 0 && mouse_down && !drag) {           /* left click: move here, start a selection */
        cy = y; cx = x;
        mark_on = 1; mark_sticky = 0; my = y; mx = x;
    } else if (button == 0 && drag && mark_on) {        /* dragging: the selection grows */
        cy = y; cx = x;
    } else if (!mouse_down && !has_sel()) mark_on = 0;  /* let go without dragging: no selection */
    want_col = screen_col(&lines[cy], cx);
}

/* ================= main loop ================= */
int main(int argc, char **argv) {
    if (argc > 1) {
        snprintf(filename, sizeof filename, "%s", argv[1]);
        int n = read_into(filename, 0);
        if (n < 0) snprintf(msg, sizeof msg, "New file - BoB says: have fun!");
        else snprintf(msg, sizeof msg, "Opened %d line%s", n, n == 1 ? "" : "s");
    }
    if (nlines == 0) insert_line(0, "", 0);
    pick_syntax();
    term_start();

    int prev_key = 0;
    while (1) {
        draw_screen();                       /* DRAW */
        int k = read_key();                  /* INPUT */
        if (k == 0) continue;
        if (k != K_MOUSE) msg[0] = '\0';
        if (k != CTRL_KEY('w') && k != ALT('w')) find_word = NULL;
        if (k < 32 || k >= 127) last_change = 0;    /* anything but a letter ends a typing burst */

        /* UPDATE */
        if (k == CTRL_KEY('x')) {            /* exit, like nano: ask to save first */
            if (!dirty) break;
            int a = ask_yes_no("Save the changes?  (\"No\" throws them away)", 0);
            if (a == 'n') break;
            if (a == 'y' && write_out()) break;
            prev_key = k;
            continue;
        }

        /* Shift+arrows: start (or grow) a selection, then move */
        int base = 0;
        switch (k) {
        case K_SLEFT: base = K_LEFT; break;
        case K_SRIGHT: base = K_RIGHT; break;
        case K_SUP: base = K_UP; break;
        case K_SDOWN: base = K_DOWN; break;
        case K_SHOME: base = K_HOME; break;
        case K_SEND: base = K_END; break;
        }
        if (base) {
            if (!mark_on) { mark_on = 1; my = cy; mx = cx; }
            move(base);
            prev_key = k;
            continue;
        }

        switch (k) {
        case CTRL_KEY('o'): write_out(); break;
        case CTRL_KEY('s'): if (filename[0]) write_file(filename); else write_out(); break;
        case CTRL_KEY('g'): help(); break;
        case CTRL_KEY('t'): run_file(); break;
        case CTRL_KEY('w'): where_is(); break;
        case ALT('w'):      search_again(); break;
        case CTRL_KEY('\\'): replace(); break;
        case CTRL_KEY('k'): copy_or_cut(1, prev_key == CTRL_KEY('k') && !has_sel()); break;
        case ALT('6'):      copy_or_cut(0, 0); break;
        case CTRL_KEY('u'): paste(); break;
        case CTRL_KEY('c'): location(); break;
        case CTRL_KEY('_'): go_to_line(); break;
        case CTRL_KEY('r'): read_file(); break;
        case ALT('u'):      undo(); break;
        case ALT('e'):      redo(); break;
        case ALT('n'):      show_numbers = !show_numbers; break;
        case ALT('3'):      toggle_comment(); break;
        case ALT('a'):                                   /* nano's "mark": start/stop selecting */
            if (mark_on) { mark_on = mark_sticky = 0; snprintf(msg, sizeof msg, "Selection off"); }
            else { mark_on = mark_sticky = 1; my = cy; mx = cx; snprintf(msg, sizeof msg, "Mark set: move to select"); }
            break;
        case ALT('\\'):     cy = 0; cx = 0; break;
        case ALT('/'):      cy = nlines - 1; cx = lines[cy].len; break;
        case K_MOUSE:       mouse(); break;
        case '\r':          insert_newline(); break;
        case 127: case CTRL_KEY('h'): backspace(); break;
        case K_DEL: case CTRL_KEY('d'): delete_char(); break;
        case '\t':
            if (has_sel()) indent_lines(1);
            else if (uses_tabs()) insert_char('\t');
            else { int n = TAB - screen_col(&lines[cy], cx) % TAB; while (n--) insert_char(' '); }
            break;
        case K_BTAB:        indent_lines(-1); break;
        case K_LEFT: case CTRL_KEY('b'):  move(K_LEFT); break;
        case K_RIGHT: case CTRL_KEY('f'): move(K_RIGHT); break;
        case K_UP: case CTRL_KEY('p'):    move(K_UP); break;
        case K_DOWN: case CTRL_KEY('n'):  move(K_DOWN); break;
        case K_CLEFT:                     move(K_CLEFT); break;
        case K_CRIGHT:                    move(K_CRIGHT); break;
        case K_HOME: case CTRL_KEY('a'):  move(K_HOME); break;
        case K_END: case CTRL_KEY('e'):   move(K_END); break;
        case K_PGUP: case CTRL_KEY('y'):  move(K_PGUP); break;
        case K_PGDN: case CTRL_KEY('v'):  move(K_PGDN); break;
        default:
            if (k >= 32 && k < 256 && k != 127) insert_char(k);   /* letters (bytes of ñ too) */
        }
        /* a plain move ends a Shift selection (but not one started with M-A or the mouse) */
        if (k >= K_LEFT && k <= K_PGDN && k != K_DEL && !mark_sticky) mark_on = 0;
        if (k == K_CLEFT || k == K_CRIGHT) { if (!mark_sticky) mark_on = 0; }
        if ((k >= 32 && k < 256 && k != 127) || k == '\r') want_col = screen_col(&lines[cy], cx);
        prev_key = k;
        if (dirty) pick_syntax();            /* the text changed: maybe the language too */
        if (cy >= nlines) cy = nlines - 1;
        if (cx > lines[cy].len) cx = lines[cy].len;
    }
    return 0;
}
