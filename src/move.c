#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <termios.h>
#include <poll.h>

static struct termios saved;

static void restore(void) {
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);   /* give the terminal back */
    printf("\033[?25h\033[0m\n");               /* show the cursor again */
}

int main(void) {
    /* --- termios: raw keyboard --- */
    tcgetattr(STDIN_FILENO, &saved);
    atexit(restore);
    struct termios raw = saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);

    printf("\033[2J\033[?25l");                 /* clear screen, hide cursor */
    printf("\033[1;1HW A S D to steer, q to quit");

    const int W = 40, H = 15;
    int x = 10, y = 5, dx = 1, dy = 0;

    for (;;) {
        /* 1. input: wait up to 100 ms for a key (poll) */
        struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
        if (poll(&p, 1, 100) > 0) {
            char c;
            if (read(STDIN_FILENO, &c, 1) == 1) {
                if (c == 'q' || c == 3) break;          /* 3 = Ctrl+C */
                if (c == 'w') { dx = 0;  dy = -1; }
                if (c == 's') { dx = 0;  dy = 1;  }
                if (c == 'a') { dx = -1; dy = 0;  }
                if (c == 'd') { dx = 1;  dy = 0;  }
            }
        }

        /* 2. update: erase old spot, move, wrap around the edges */
        printf("\033[%d;%dH ", y + 2, x);
        x += dx;
        y += dy;
        if (x < 1)  x = W;
        if (x > W)  x = 1;
        if (y < 1)  y = H;
        if (y > H)  y = 1;

        /* 3. draw: put the cursor at (row, col) and print */
        printf("\033[%d;%dH\033[1;32m@\033[0m", y + 2, x);
        fflush(stdout);
    }
    return 0;
}
