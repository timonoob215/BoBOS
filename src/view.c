/* view: look at your drawings.

   Usage:  view          the gallery: pick a drawing with the arrows and see it big
                         (ENTER full screen, E edit in draw, D delete, Q quit)
           view cat      print /drawings/cat.txt
           view cat dog  print several, one after another
           view -l       just list the names

   To make a drawing, use `draw`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/wait.h>
#include "pixart.h"
#include "bobui.h"

#define MAXD 300
static char names[MAXD][64];
static int nnames = 0;

static int by_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

/* every NAME.txt in the drawings folder, sorted */
static void find_drawings(void) {
    nnames = 0;
    DIR *d = opendir(DRAW_DIR);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && nnames < MAXD) {
        int len = strlen(e->d_name);
        if (len > 4 && len < 60 && strcmp(e->d_name + len - 4, ".txt") == 0)
            snprintf(names[nnames++], sizeof names[0], "%.*s", len - 4, e->d_name);
    }
    closedir(d);
    qsort(names, nnames, sizeof names[0], by_name);
}

static int list_drawings(void) {
    find_drawings();
    if (nnames == 0) { printf("no drawings yet. Make one with: draw\n"); return 0; }
    printf("your drawings:\n");
    for (int i = 0; i < nnames; i++) printf("  %s\n", names[i]);
    printf("show one with: view NAME    edit one with: draw NAME\n");
    return 0;
}

/* the picture at (row, col): big pixels (2*s columns, s rows) or half blocks (s = 0) */
static void show_at(int row, int col, int s) {
    if (s) {
        for (int y = 0; y < N; y++)
            for (int sy = 0; sy < s; sy++) {
                ui_at(row + y * s + sy, col);
                for (int x = 0; x < N; x++)
                    for (int sx = 0; sx < s; sx++)
                        printf(pix[y][x] == '.' ? "\033[0m  " : "\033[0;%dm██", fg_of(pix[y][x]));
                printf("\033[0m");
            }
    } else {
        for (int r = 0; r < (N + 1) / 2; r++) {
            ui_at(row + r, col);
            for (int x = 0; x < N; x++) print_cell(pix[2 * r][x], 2 * r + 1 < N ? pix[2 * r + 1][x] : '.');
            printf("\033[0m");
        }
    }
}

/* the biggest pixel size that fits in w x h (0 = half blocks) */
static int fit(int w, int h) {
    int s = w / (2 * N);
    if (h / N < s) s = h / N;
    return s;
}

/* ENTER: the drawing as big as the screen allows, in the middle */
static void full_screen(const char *name) {
    int rows, cols;
    ui_size(&rows, &cols);
    printf("\033[0m\033[2J");
    ui_titlebar(cols, "view", name);
    int s = fit(cols - 4, rows - 4);
    int w = s ? N * 2 * s : N, h = s ? N * s : (N + 1) / 2;
    int row = 2 + (rows - 3 - h) / 2, col = 1 + (cols - w) / 2;
    show_at(row, col, s);
    ui_put(rows, 3, 90, "press any key or click to go back");
    int k;
    do k = ui_key(-1);                            /* (letting go of the mouse button isn't a key) */
    while (k == UK_MOUSE && !ui_click(k));
}

/* run `draw NAME`, then come back to the gallery */
static void edit(const char *name) {
    ui_end();
    pid_t pid = fork();
    if (pid == 0) {
        execlp("draw", "draw", name, (char *)NULL);
        perror("draw");
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
    ui_start(1);
}

static void gallery(void) {
    static const char *const nice[] = { "Ooh, I like this one!", "Wow, nice colours!", "You're an artist!",
                                        "Can I put this on my fridge?", "Beautiful pixels!", "Pixel perfect!" };
    int sel = 0, top = 0;
    const char *say = "Here are your drawings! Pick one with the arrows.";
    enum ui_mood mood = UI_HAPPY;
    ui_start(1);                                  /* with the mouse */
    while (1) {
        find_drawings();
        int rows, cols;
        ui_size(&rows, &cols);
        printf("\033[0m\033[2J");
        ui_titlebar(cols, "view", nnames ? "your drawings" : "no drawings yet");
        if (nnames == 0) {
            ui_bob(5, 6, UI_SAD);
            ui_bubble(6, 25, 40, 2, "No drawings yet! Make one with:  draw     (then save it with ENTER)");
            ui_put(rows, 3, 90, "press any key");
            ui_key(-1);
            return;
        }
        if (sel >= nnames) sel = nnames - 1;
        int listh = rows - 5;                     /* how many names fit */
        if (sel < top) top = sel;
        if (sel >= top + listh) top = sel - listh + 1;

        /* the list */
        char count[32];
        snprintf(count, sizeof count, "%d drawing%s", nnames, nnames == 1 ? "" : "s");
        ui_box(2, 2, 24, listh, 32, count);
        for (int i = top; i < nnames && i < top + listh; i++) {
            ui_at(3 + i - top, 3);
            if (i == sel) printf("\033[1;30;102m » %-20.20s \033[0m", names[i]);
            else printf("\033[37m   %-20.20s \033[0m", names[i]);
        }

        /* the preview of the picked one */
        char path[700];
        path_for(names[sel], path, sizeof path);
        N = 32;
        clear_canvas();
        load(path);
        int pw = cols - 29 - 22, ph = rows - 6;   /* room left of BoB */
        int s = fit(pw, ph);
        int w = s ? N * 2 * s : N, h = s ? N * s : (N + 1) / 2;
        ui_box(2, 29, w < 20 ? 20 : w, h, 92, names[sel]);
        show_at(3, 30, s);
        char size[32];
        snprintf(size, sizeof size, "%dx%d pixels", N, N);
        ui_put(4 + h, 31, 90, size);

        /* BoB and what he says */
        int bc = 29 + (w < 20 ? 20 : w) + 3;
        if (bc + 15 <= cols) {
            ui_bob(3, bc, mood);
            ui_bubble(11, bc - 1, cols - bc - 1 < 30 ? cols - bc - 1 : 30, 4, say);
        }
        ui_put(rows, 3, 90, "\033[32m↑↓\033[90m or click: pick   \033[32mENTER\033[90m or click again: big   \033[32mE\033[90m edit   \033[32mD\033[90m delete   \033[32mQ\033[90m quit");

        int k = ui_key(-1);
        if (k < 128) k = tolower(k);
        if (k == 'q' || k == 3 || k == 27) return;
        int n_nice = sizeof nice / sizeof nice[0];
        if (ui_up(k) && sel > 0) { sel--; say = nice[rand() % n_nice]; mood = UI_HAPPY; }
        if (ui_down(k) && sel < nnames - 1) { sel++; say = nice[rand() % n_nice]; mood = UI_HAPPY; }
        if (ui_wheel(k) < 0 && sel > 0) sel--;    /* the mouse wheel */
        if (ui_wheel(k) > 0 && sel < nnames - 1) sel++;
        if (ui_click(k) && ui_mouse_x >= 3 && ui_mouse_x <= 26) {   /* a click on a name */
            int i = top + ui_mouse_y - 3;
            if (i >= top && i < nnames && i < top + listh) {
                if (i == sel) k = '\r';              /* clicked the picked one: show it big */
                else { sel = i; say = nice[rand() % n_nice]; mood = UI_HAPPY; }
            }
        }
        if (k == UK_HOME) sel = 0;
        if (k == UK_END) sel = nnames - 1;
        if (k == '\r' || k == '\n' || k == ' ') full_screen(names[sel]);
        if (k == 'e') edit(names[sel]);
        if (k == 'd') {
            ui_at(rows, 3);
            printf("\033[1;33mdelete '%s'? press Y to delete, anything else to keep it\033[0m\033[K", names[sel]);
            int a = ui_key(-1);
            if (a == 'y' || a == 'Y') {
                if (remove(path) == 0) { say = "Bye bye, drawing! (It's deleted.)"; mood = UI_SAD; }
                else { say = "Hmm, I couldn't delete it."; mood = UI_MAD; }
            }
        }
    }
}

int main(int argc, char **argv) {
    srand(getpid());
    if (argc < 2) {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return list_drawings();
        gallery();
        return 0;
    }
    if (strcmp(argv[1], "-l") == 0) return list_drawings();

    int status = 0;
    for (int i = 1; i < argc; i++) {
        char path[700];
        path_for(argv[i], path, sizeof path);
        if (!load(path)) {
            printf("view: no drawing called '%s'\n", argv[i]);
            status = 1;
            continue;
        }
        printf("\033[1;32m\xe2\x96\xa0 %s\033[0;90m  %dx%d\033[0m\n", argv[i], N, N);
        print_picture_at(2);
        printf("\n");
    }
    return status;
}
