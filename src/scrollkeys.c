/* scrollkeys - make Shift+PgUp / Shift+PgDn (and Shift+Up / Shift+Down) reach
 * programs on BoBOS's own screen, so tmux can scroll back with them.
 *
 * Why: Linux's text screen used to keep old lines itself, and Shift+PgUp
 * scrolled back. Linux 5.9 (2020) removed that. But its keyboard map still
 * says "Shift+PgUp = Scroll_Backward", so the key now does... nothing, and
 * programs never see it. BoBOS runs its shell inside tmux, which keeps the old
 * lines instead (see src/lib/tmux.conf). tmux needs to see the keys.
 *
 * How: the keyboard map is a table in the kernel: (key, modifier) -> action.
 * An action can be "send this text" (a "function key string", like the
 * \033[11~ that F1 sends). We change four places in the table with ioctls:
 *   KDSKBSENT  set the text of a function key string (we use free slots 100-103)
 *   KDSKBENT   set what a key does with a modifier held (here: Shift)
 * The texts are the ones a Mint terminal (xterm) sends for these keys, so
 * tmux knows them: \033[5;2~ = Shift+PgUp ("5" = PgUp, ";2" = with Shift).
 *
 * Run once at start (src/init does). Needs root and a real screen.
 *   scrollkeys        change the keys      (scrollkeys -q: say nothing) */
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/keyboard.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* Linux's numbers for the keys (from <linux/input-event-codes.h>) */
#define KEY_UP       103
#define KEY_PAGEUP   104
#define KEY_DOWN     108
#define KEY_PAGEDOWN 109

static const struct { int key; const char *text; } keys[] = {
    { KEY_PAGEUP,   "\033[5;2~" },     /* Shift+PgUp:   scroll back a page */
    { KEY_PAGEDOWN, "\033[6;2~" },     /* Shift+PgDn:   forward a page */
    { KEY_UP,       "\033[1;2A" },     /* Shift+Up:     back one line */
    { KEY_DOWN,     "\033[1;2B" },     /* Shift+Down:   forward one line */
};

int main(int argc, char **argv) {
    int quiet = argc > 1 && strcmp(argv[1], "-q") == 0;
    /* any of the screen's consoles will do: the keyboard map is shared */
    int fd = open("/dev/tty0", O_RDWR);
    if (fd < 0) fd = open("/dev/console", O_RDWR);
    if (fd < 0) { if (!quiet) perror("scrollkeys: /dev/tty0"); return 1; }

    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        int slot = 100 + i;                          /* function strings 100-103 are unused */
        struct kbsentry s = { .kb_func = slot };
        strncpy((char *)s.kb_string, keys[i].text, sizeof s.kb_string - 1);
        struct kbentry e = {
            .kb_table = 1 << KG_SHIFT,               /* the "Shift held" table */
            .kb_index = keys[i].key,
            .kb_value = K(KT_FN, slot),              /* "send function string <slot>" */
        };
        if (ioctl(fd, KDSKBSENT, &s) < 0 || ioctl(fd, KDSKBENT, &e) < 0) {
            if (!quiet) perror("scrollkeys");        /* not a real screen (QEMU's serial window) */
            close(fd);
            return 1;
        }
    }
    close(fd);
    if (!quiet) printf("Shift+PgUp / Shift+PgDn now scroll back (Shift+Up / Shift+Down: one line).\n");
    return 0;
}
