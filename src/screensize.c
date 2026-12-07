/* screensize - make the terminal window the size of a new Linux Mint terminal.
 *
 *   screensize            the size a new Mint Terminal window has (normally
 *   screensize default    80 x 24; BoBOS does this by itself at start in QEMU)
 *   screensize 100x30     any size: columns x rows
 *   screensize fit        use the size the window has now (in QEMU, BoBOS
 *                         can't see when you resize the window: this asks)
 *   screensize show       just say the size
 *   (--quiet: no message and no clearing, for BoBOS's start)
 *
 * How it works:
 *   1. "\033[8;ROWS;COLSt" is a message to the terminal (Mint Terminal, xterm,
 *      kitty... understand it): "make your window this many rows and columns".
 *   2. Programs (games, edit, usage...) ask the KERNEL how big the screen is
 *      (ioctl TIOCGWINSZ). In a normal terminal the terminal tells the kernel
 *      by itself; in QEMU (a "serial port") nobody does, so we tell it with
 *      TIOCSWINSZ.
 *   3. "fit" asks the terminal its size: "\033[18t" ("how many rows and
 *      columns?") answers "\033[8;ROWS;COLSt". Terminals that don't answer
 *      that: we move the cursor to the far bottom-right corner and ask where
 *      it is ("\033[6n" answers "\033[ROW;COLR").
 * On BoBOS's own screen (a real PC, no window) the size comes from the font,
 * so there we only explain that. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>

#define MINT_COLS 80
#define MINT_ROWS 24

/* the size a new Mint Terminal window opens at: run.sh writes it into
   BoBOS (make-font.py reads it from your Mint); on Mint itself (BoBSH) we ask
   gsettings; if neither works, Mint's normal 80 x 24 */
static void default_size(int *cols, int *rows) {
    FILE *f = fopen("/usr/share/consolefonts/BoBOS-Terminal.size", "r");
    if (f) {
        int ok = fscanf(f, "%d %d", cols, rows) == 2;
        fclose(f);
        if (ok && *cols > 0 && *rows > 0)
            return;
    }
    f = popen("p=$(gsettings get org.gnome.Terminal.ProfilesList default 2>/dev/null | tr -d \"'\") && "
              "s=org.gnome.Terminal.Legacy.Profile:/org/gnome/terminal/legacy/profiles:/:$p/ && "
              "echo $(gsettings get $s default-size-columns) $(gsettings get $s default-size-rows)", "r");
    if (f) {
        int c, r;
        if (fscanf(f, "%d %d", &c, &r) == 2 && c > 0 && r > 0) {
            *cols = c;
            *rows = r;
            pclose(f);
            return;
        }
        pclose(f);
    }
    *cols = MINT_COLS;
    *rows = MINT_ROWS;
}

/* the kernel's idea of the size */
static void get_size(int *cols, int *rows) {
    struct winsize w;
    *cols = *rows = 0;
    if (ioctl(0, TIOCGWINSZ, &w) == 0) {
        *cols = w.ws_col;
        *rows = w.ws_row;
    }
}

static void set_size(int cols, int rows) {
    struct winsize w;
    memset(&w, 0, sizeof w);
    ioctl(0, TIOCGWINSZ, &w);          /* keep the pixel sizes the terminal gave */
    w.ws_col = cols;
    w.ws_row = rows;
    ioctl(0, TIOCSWINSZ, &w);           /* programs see the new size (and get SIGWINCH) */
}

/* BoBOS's own screen (Linux's text screen: /dev/tty1...), not a window? */
static int on_linux_screen(void) {
    /* inside tmux (src/init starts the BoBOS shell in it on a real screen),
       init tells us the screen in BOBOS_SCREEN */
    if (getenv("TMUX") && getenv("BOBOS_SCREEN")) return 1;
    const char *t = ttyname(0);
    return t && strncmp(t, "/dev/tty", 8) == 0 && t[8] >= '0' && t[8] <= '9';
}

/* send a question to the terminal, read its answer (raw mode, up to 1 second) */
static int ask(const char *question, char *answer, int size, char last) {
    struct termios old, raw;
    if (tcgetattr(0, &old) != 0)
        return 0;
    raw = old;
    raw.c_lflag &= ~(ICANON | ECHO);     /* answer comes in at once, not shown */
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    fputs(question, stdout);
    fflush(stdout);
    int n = 0;
    while (n < size - 1) {
        fd_set fds;
        struct timeval tv = { 1, 0 };
        FD_ZERO(&fds);
        FD_SET(0, &fds);
        if (select(1, &fds, NULL, NULL, &tv) <= 0)
            break;                       /* no answer in time */
        if (read(0, answer + n, 1) != 1)
            break;
        if (answer[n++] == last)
            break;
    }
    answer[n] = 0;
    tcsetattr(0, TCSANOW, &old);
    return n;
}

/* "fit": how big is the window really? 1 = found */
static int measure(int *cols, int *rows) {
    char a[64];
    const char *p;
    if (ask("\033[18t", a, sizeof a, 't') && (p = strstr(a, "\033[8;")) &&
        sscanf(p, "\033[8;%d;%dt", rows, cols) == 2 && *rows > 0 && *cols > 0)
        return 1;
    /* save the cursor, go to the corner, ask where it is, come back */
    if (ask("\0337\033[999;999H\033[6n\0338", a, sizeof a, 'R') && (p = strstr(a, "\033[")) &&
        sscanf(p, "\033[%d;%dR", rows, cols) == 2 && *rows > 0 && *cols > 0)
        return 1;
    return 0;
}

int main(int argc, char **argv) {
    int cols, rows, now_c, now_r, quiet = 0;
    /* --quiet can be anywhere: take it out */
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
            for (int j = i; j < argc - 1; j++) argv[j] = argv[j + 1];
            argc--;
            i--;
        }
    const char *arg = argc > 1 ? argv[1] : "";
    if (strcmp(arg, "default") == 0)
        arg = "";
    default_size(&cols, &rows);

    if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
        printf("screensize            like a new Linux Mint terminal (%dx%d)\n"
               "screensize default    the same\n"
               "screensize 100x30     columns x rows\n"
               "screensize fit        use the window's size now\n"
               "screensize show       just say the size\n", cols, rows);
        return 0;
    }
    get_size(&now_c, &now_r);
    if (strcmp(arg, "show") == 0) {
        printf("The screen is %d x %d (columns x rows).\n", now_c, now_r);
        return 0;
    }
    if (on_linux_screen()) {
        /* BoBOS's own screen (a real PC): no window, the size comes from the
           letters. "font terminal" picks letters so the screen is 80 x 24
           (big letters), like a new Mint terminal window. */
        if (!*arg) {
            int r = system(quiet ? "font terminal >/dev/null" : "font terminal");
            get_size(&now_c, &now_r);
            if (!quiet)
                printf("The screen is now %d x %d (columns x rows), like a new Linux Mint terminal.\n",
                       now_c, now_r);
            return r == 0 ? 0 : 1;
        }
        printf("This is BoBOS's own screen (no window): it is %d x %d.\n", now_c, now_r);
        printf("screensize  = like a Mint terminal (big letters). Other sizes: type  font\n");
        return 0;
    }
    if (!isatty(0)) {
        fprintf(stderr, "screensize: this needs a terminal\n");
        return 1;
    }

    if (strcmp(arg, "fit") == 0) {
        if (!measure(&cols, &rows)) {
            fprintf(stderr, "screensize: the terminal didn't say its size\n");
            return 1;
        }
        set_size(cols, rows);
        printf("The screen is now %d x %d (columns x rows).\n", cols, rows);
        return 0;
    }
    if (*arg) {                          /* 100x30 or "100 30" */
        if (sscanf(arg, "%dx%d", &cols, &rows) != 2 &&
            !(argc > 2 && sscanf(argv[1], "%d", &cols) == 1 && sscanf(argv[2], "%d", &rows) == 1)) {
            fprintf(stderr, "screensize: write the size like 100x30 (columns x rows)\n");
            return 1;
        }
        if (cols < 20 || rows < 5 || cols > 500 || rows > 200) {
            fprintf(stderr, "screensize: %dx%d is too small or too big\n", cols, rows);
            return 1;
        }
    }
    printf("\033[8;%d;%dt", rows, cols);  /* 1. ask the window to change size */
    fflush(stdout);
    usleep(200000);                       /* give it a moment */
    set_size(cols, rows);                 /* 2. tell the kernel, so programs know */
    if (quiet)
        return 0;
    printf("\033[H\033[2J");              /* start clean at the new size */
    printf("The screen is now %d x %d (columns x rows)%s.\n", cols, rows,
           *arg ? "" : ", like a new Linux Mint terminal");
    printf("(If the window didn't change: maximized windows can't. Or resize it by hand,\n"
           " then type  screensize fit)\n");
    return 0;
}
