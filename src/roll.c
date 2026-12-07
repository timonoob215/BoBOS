/* roll: roll dice, with BoB.

   Usage:  roll          the dice table: pick a die and how many, SPACE rolls
           roll d20      roll a 20-sided die
           roll 20       same thing, the "d" is optional
           roll 3d6      roll 3 six-sided dice and add them up
           roll d7       any number of sides works (up to 1000000)

   The dice tumble for a moment before they stop (that's just for fun:
   the number is picked with rand() like before). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bobui.h"

#define MAXDICE 6

/* Turn text like "d20", "20" or "3d6" into how many dice and how many sides.
   Returns 0 if the text isn't valid. */
static int parse(const char *text, int *count, int *sides) {
    char *end;
    *count = 1;
    if (text[0] != 'd' && text[0] != 'D') {          /* maybe "3d6": a count first */
        long c = strtol(text, &end, 10);
        if (end != text && (*end == 'd' || *end == 'D')) {
            if (c < 1 || c > MAXDICE) return 0;
            *count = c;
            text = end;
        }
    }
    if (text[0] == 'd' || text[0] == 'D') text++;
    long n = strtol(text, &end, 10);
    if (end == text || *end != '\0' || n < 1 || n > 1000000) return 0;
    *sides = n;
    return 1;
}

/* ---------- drawing one die: 13 columns x 5 rows ---------- */
/* the dots of a 6-sided die: which of the 3x3 spots are on */
static const char *const PIPS[7] = { "", "....o....", "o.......o", "o...o...o", "o.o...o.o", "o.o.o.o.o", "o.oo.oo.o" };

/* digits 3 wide x 5 pixels, shown with half blocks (3 rows) */
static const char *const DIG[10][5] = {
    {"###","#.#","#.#","#.#","###"}, {".#.","##.",".#.",".#.","###"}, {"###","..#","###","#..","###"},
    {"###","..#",".##","..#","###"}, {"#.#","#.#","###","..#","..#"}, {"###","#..","###","..#","###"},
    {"###","#..","###","#.#","###"}, {"###","..#","..#",".#.",".#."}, {"###","#.#","###","#.#","###"},
    {"###","#.#","###","..#","###"} };

/* one row (0..4) of a die showing value v (out of `sides`), in colour */
static void die_row(int r, int v, int sides, int color) {
    printf("\033[%dm", color);
    if (r == 0) { printf("┌───────────┐"); return; }
    if (r == 4) { printf("└───────────┘"); return; }
    printf("│");
    if (sides == 6) {                                /* real dots */
        const char *p = PIPS[v] + (r - 1) * 3;
        printf(" ");
        for (int i = 0; i < 3; i++) printf(p[i] == 'o' ? "\033[1;97m ■ \033[0;%dm" : "   ", color);
        printf(" ");
    } else {                                         /* the number in big digits */
        char s[12];
        snprintf(s, sizeof s, "%d", v);
        int n = strlen(s), w = n > 3 ? 11 : n * 4 - 1;
        int pad = (11 - w) / 2;
        printf("%*s\033[1;97m", pad, "");
        if (n > 3) printf("%*s", 11 - pad, s);         /* too long for big digits */
        else
            for (int i = 0; i < n; i++) {
                const char *const *g = DIG[s[i] - '0'];
                for (int x = 0; x < 3; x++) {
                    int top = g[2 * (r - 1)][x] == '#', bot = 2 * (r - 1) + 1 < 5 && g[2 * (r - 1) + 1][x] == '#';
                    printf(top && bot ? "█" : top ? "▀" : bot ? "▄" : " ");
                }
                if (i < n - 1) printf(" ");
            }
        printf("\033[0;%dm%*s", color, n > 3 ? 0 : 11 - pad - w, "");
    }
    printf("│\033[0m");
}

/* the colour of a die: gold for the best roll, red for a 1 */
static int die_color(int v, int sides, int final) {
    if (!final) return 90;
    if (v == sides) return 93;
    if (v == 1) return 91;
    return 92;
}

/* draw `count` dice at screen row `row` (or where the cursor is, if row = 0) */
static void draw_dice(int row, int col, const int *v, int count, int sides, int final) {
    for (int r = 0; r < 5; r++) {
        if (row) ui_at(row + r, col); else printf("\r%*s", col - 1, "");
        for (int i = 0; i < count; i++) { die_row(r, v[i], sides, die_color(v[i], sides, final)); printf(" "); }
        printf("\033[K");
        if (!row) printf("\n");
    }
}

/* roll with a little tumbling animation; the result goes in v[] */
static void tumble(int row, int col, int *v, int count, int sides, int animate) {
    for (int i = 0; i < count; i++) v[i] = rand() % sides + 1;     /* the real result */
    if (!animate) return;
    int fake[MAXDICE];
    for (int f = 0; f < 12; f++) {                   /* faster at first, then slower */
        for (int i = 0; i < count; i++) fake[i] = rand() % sides + 1;
        if (!row && f) printf("\033[5A");            /* back up over the last frame */
        draw_dice(row, col, fake, count, sides, 0);
        fflush(stdout);
        snd("move");                                 /* tick tick tick: the dice tumble */
        usleep(30000 + f * f * 1500);
    }
    if (!row) printf("\033[5A");
    draw_dice(row, col, v, count, sides, 1);
    int total = 0, best = count * sides;             /* the result: a big roll gets a happy tune */
    for (int i = 0; i < count; i++) total += v[i];
    usleep(50000);
    snd(total == best ? "win" : total == count ? "sad" : total * 4 >= best * 3 ? "level" : "piece");
}

/* what BoB says about a roll */
static const char *comment(const int *v, int count, int sides, enum ui_mood *m) {
    int total = 0, maxes = 0, ones = 0;
    for (int i = 0; i < count; i++) { total += v[i]; maxes += v[i] == sides; ones += v[i] == 1; }
    *m = UI_HAPPY;
    if (sides == 20 && count == 1 && v[0] == 20) return "NATURAL 20!!! Critical hit!";
    if (sides == 20 && count == 1 && v[0] == 1) { *m = UI_SAD; return "A natural 1... ouch. Critical fail!"; }
    if (count > 1 && maxes == count) return "ALL of them the highest?! Are you a wizard?";
    if (sides == 6 && count == 2 && ones == 2) { *m = UI_SAD; return "Snake eyes! Two ones. Unlucky!"; }
    if (count > 1 && v[0] == v[1] && (count == 2 || v[1] == v[2])) return "Doubles! Nice.";
    if (total >= count * sides * 0.8) return "Great roll!";
    if (total <= count * sides * 0.25) { *m = UI_SAD; return "Hmm, not your luckiest roll."; }
    *m = UI_SMUG;
    return "Not bad! Roll again?";
}

/* ---------- the dice table (just "roll") ---------- */
static void table(void) {
    static const int dice[] = { 4, 6, 8, 10, 12, 20, 100 };
    int nd = sizeof dice / sizeof dice[0], d = 1, count = 1;
    int v[MAXDICE] = { 0 }, rolled = 0;
    char history[8][64];
    int nh = 0;
    const char *say = "Pick a die with left/right, how many with up/down, and press SPACE to roll!";
    enum ui_mood mood = UI_HAPPY;
    ui_start(0);
    while (1) {
        int rows, cols;
        ui_size(&rows, &cols);
        int sides = dice[d];
        printf("\033[0m\033[2J");
        ui_titlebar(cols, "roll", "the dice table");
        ui_at(3, 3);                                 /* which die */
        for (int i = 0; i < nd; i++) {
            if (i == d) printf("\033[1;30;102m d%d \033[0m ", dice[i]);
            else printf("\033[37m d%d \033[0m ", dice[i]);
        }
        ui_at(4, 3);
        printf("\033[90mhow many: \033[1;97m%d\033[0m  \033[90m(up/down)\033[0m", count);
        if (rolled) draw_dice(6, 3, v, count, sides, 1);
        else {
            int show[MAXDICE];
            for (int i = 0; i < count; i++) show[i] = sides;
            draw_dice(6, 3, show, count, sides, 0);
        }
        if (rolled && count > 1) {
            int total = 0;
            for (int i = 0; i < count; i++) total += v[i];
            ui_at(12, 3);
            printf("\033[1;97mtotal: %d\033[0m", total);
        }
        if (nh) {
            ui_put(14, 3, 90, "LAST ROLLS");
            for (int i = 0; i < nh; i++) ui_put(15 + i, 3, i == 0 ? 37 : 90, history[i]);
        }
        if (cols >= 80) {
            ui_bob(12, 46, mood);
            ui_bubble(20, 45, 32, 2, say);
        }
        ui_put(rows, 3, 90, "\033[32m← →\033[90m die   \033[32m↑ ↓\033[90m how many   \033[32mSPACE\033[90m roll   \033[32mQ\033[90m quit");

        int k = ui_key(-1);
        if (k == 'q' || k == 'Q' || k == 3 || k == 27) break;
        if (ui_left(k) && d > 0) { d--; rolled = 0; }
        if (ui_right(k) && d < nd - 1) { d++; rolled = 0; }
        if (ui_up(k) && count < MAXDICE) { count++; rolled = 0; }
        if (ui_down(k) && count > 1) { count--; rolled = 0; }
        if (k == ' ' || k == '\r' || k == '\n') {
            tumble(6, 3, v, count, dice[d], 1);
            rolled = 1;
            say = comment(v, count, dice[d], &mood);
            char h[64];
            int n = snprintf(h, sizeof h, "%dd%d:", count, dice[d]), total = 0;
            for (int i = 0; i < count && n < 50; i++) { n += snprintf(h + n, sizeof h - n, " %d", v[i]); total += v[i]; }
            if (count > 1) snprintf(h + n, sizeof h - n, "  = %d", total);
            memmove(history[1], history[0], sizeof history[0] * 7);
            snprintf(history[0], sizeof history[0], "%s", h);
            if (nh < 6) nh++;
        }
    }
}

int main(int argc, char *argv[]) {
    /* the time alone repeats if you run it twice in the same second, so mix in the process ID */
    srand(time(NULL) ^ getpid());
    if (argc < 2) {
        if (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) { table(); return 0; }
        fprintf(stderr, "roll: pick a die like d6, d20 or 3d6\n");
        return 1;
    }
    int count, sides;
    if (!parse(argv[1], &count, &sides)) {
        fprintf(stderr, "roll: pick a die like d6, d20 or 3d6 (up to %d dice)\n", MAXDICE);
        return 1;
    }
    int v[MAXDICE], total = 0, screen = isatty(STDOUT_FILENO);
    if (screen) printf("\033[?25l");
    tumble(0, 3, v, count, sides, screen);
    if (screen) printf("\033[?25h");
    for (int i = 0; i < count; i++) total += v[i];
    if (count == 1) printf("You rolled a %d (d%d)\n", v[0], sides);
    else {
        printf("You rolled");
        for (int i = 0; i < count; i++) printf(" %d", v[i]);
        printf(" = %d (%dd%d)\n", total, count, sides);
    }
    return 0;
}
