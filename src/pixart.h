/* pixart.h: shared code for `draw` and `view`.
   A drawing is a text file: one line per row, one letter per pixel
   (. = transparent, then one letter per colour: see pal_chars below).
   Old drawings (with only . K G R Y B W C) still work: those letters
   kept their colours.
   Named drawings live in /drawings/NAME.txt */
#ifndef PIXART_H
#define PIXART_H
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define PIX_UNUSED __attribute__((unused))
#define MAX 32
#include <stdlib.h>
/* Where drawings are kept: /drawings in BoBOS. In BoBSH (built with -DBOBSH)
   that folder doesn't exist on Linux Mint, so they go in ~/drawings. */
#ifndef DRAW_DIR
#ifdef BOBSH
static const char *draw_dir(void) {
    static char dir[512];
    if (!dir[0]) snprintf(dir, sizeof dir, "%s/drawings", getenv("HOME") ? getenv("HOME") : ".");
    return dir;
}
#define DRAW_DIR draw_dir()
#else
#define DRAW_DIR "/drawings"
#endif
#endif

static char pix[MAX][MAX + 1];   /* the picture: pix[y][x] is a letter */
static int N = 32;               /* canvas is N x N */

/* The 17 colours: a letter for the file, a name, and the ANSI colour number.
   In draw, keys 1-9 and 0 pick the first 10, [ and ] go through all of them. */
static const char  pal_chars[] = ".KDWHRPYLGEBSCTMV";
PIX_UNUSED static const char *pal_names[] = {
    "see-through", "black", "grey", "white", "bright white", "red", "pink", "gold", "yellow",
    "green", "light green", "blue", "sky blue", "cyan", "turquoise", "purple", "violet" };
static const int   pal_fg[]    = { 90, 30, 90, 37, 97, 31, 91, 33, 93, 32, 92, 34, 94, 36, 96, 35, 95 };
#define NPAL 17

PIX_UNUSED static int fg_of(char c) {
    const char *p = strchr(pal_chars, c);
    return p ? pal_fg[p - pal_chars] : 90;
}

/* "cat"  ->  "/drawings/cat.txt".  A name with a '/' is used as a path. */
PIX_UNUSED static void path_for(const char *name, char *out, int outsize) {
    if (strchr(name, '/')) snprintf(out, outsize, "%s", name);
    else if (strstr(name, ".txt")) snprintf(out, outsize, "%s/%s", DRAW_DIR, name);
    else snprintf(out, outsize, "%s/%s.txt", DRAW_DIR, name);
}

PIX_UNUSED static void clear_canvas(void) {
    for (int y = 0; y < N; y++) {
        memset(pix[y], '.', N);
        pix[y][N] = '\0';
    }
}

/* Returns 1 if the file was loaded. The first line decides the size. */
PIX_UNUSED static int load(const char *file) {
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    char line[256];
    int y = 0;
    while (y < MAX && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (y == 0) {
            N = strlen(line);
            if (N < 1) N = 1;
            if (N > MAX) N = MAX;
            clear_canvas();
        }
        for (int x = 0; x < N && line[x]; x++)
            pix[y][x] = strchr(pal_chars, line[x]) ? line[x] : '.';
        y++;
    }
    fclose(f);
    return y > 0;
}

PIX_UNUSED static int save(const char *file) {
    mkdir(DRAW_DIR, 0755);              /* fine if it already exists */
    FILE *f = fopen(file, "w");
    if (!f) return 0;
    for (int y = 0; y < N; y++) fprintf(f, "%s\n", pix[y]);
    fclose(f);
    return 1;
}

/* One screen cell showing 2 pixels, one above the other, with the half
   blocks: ▀ = top pixel in the text colour, bottom pixel in the background
   colour. A see-through pixel shows the screen behind it. */
PIX_UNUSED static void print_cell(char top, char bot) {
    int t = top != '.', b = bot != '.';
    if (!t && !b) printf("\033[0m ");
    else if (!t) printf("\033[0;%dm\xe2\x96\x84", fg_of(bot));                /* ▄ */
    else if (!b) printf("\033[0;%dm\xe2\x96\x80", fg_of(top));                /* ▀ */
    else if (fg_of(top) == fg_of(bot)) printf("\033[0;%dm\xe2\x96\x88", fg_of(top));   /* █ */
    else if (fg_of(top) < 90) printf("\033[0;%d;%dm\xe2\x96\x84", fg_of(bot), fg_of(top) + 10);
    else printf("\033[0;%d;%dm\xe2\x96\x80", fg_of(top), fg_of(bot) + 10);
    /* (the last two: a plain colour makes the background where possible,
       because some screens can't show bright background colours) */
}

/* Print the picture where the cursor is, `indent` spaces from the left.
   Each screen row shows 2 pixel rows. */
PIX_UNUSED static void print_picture_at(int indent) {
    for (int r = 0; r < (N + 1) / 2; r++) {
        printf("%*s", indent, "");
        for (int x = 0; x < N; x++)
            print_cell(pix[2 * r][x], 2 * r + 1 < N ? pix[2 * r + 1][x] : '.');
        printf("\033[0m\033[K\n");
    }
}

PIX_UNUSED static void print_picture(int cx, int cy) {    /* (the old way: 2 spaces in) */
    (void)cx; (void)cy;
    print_picture_at(2);
}
#endif
