#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <termios.h>

#define MAX_LINE 1024
#define MAX_ARGS 64


/* ===================================================================
   Line editing: arrows, history and Tab completion, like a Linux shell.

   Normally the terminal (the kernel's "tty") collects a whole line for
   us and only sends it when you press Enter. To react to Tab and the
   arrow keys, we switch the terminal to raw mode while you type, get
   every key one at a time, and draw the line ourselves.
   =================================================================== */

static const char *builtins[] = { "cd", "exit", "help", NULL };

#define MAX_HISTORY 100
static char *history[MAX_HISTORY];
static int nhistory = 0;

static void add_history(const char *line) {
    if (line[0] == '\0') return;
    if (nhistory > 0 && strcmp(history[nhistory - 1], line) == 0) return;  /* no repeats */
    if (nhistory == MAX_HISTORY) {
        free(history[0]);
        memmove(history, history + 1, sizeof(char *) * (MAX_HISTORY - 1));
        nhistory--;
    }
    history[nhistory++] = strdup(line);
}

enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL };

static int read_key(void) {
    unsigned char c;
    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    if (c != 27) return c;

    /* ESC [ A = up arrow, ESC [ 3 ~ = Delete, ... wait at most 0.1 s for the rest */
    struct termios t;
    tcgetattr(STDIN_FILENO, &t);
    t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 1;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
    unsigned char s[3];
    int key = 27;
    if (read(STDIN_FILENO, &s[0], 1) == 1 && read(STDIN_FILENO, &s[1], 1) == 1 &&
        (s[0] == '[' || s[0] == 'O')) {
        if (s[1] == 'A') key = K_UP;
        if (s[1] == 'B') key = K_DOWN;
        if (s[1] == 'C') key = K_RIGHT;
        if (s[1] == 'D') key = K_LEFT;
        if (s[1] == 'H') key = K_HOME;
        if (s[1] == 'F') key = K_END;
        if (s[1] >= '0' && s[1] <= '9' && read(STDIN_FILENO, &s[2], 1) == 1 && s[2] == '~') {
            if (s[1] == '1' || s[1] == '7') key = K_HOME;
            if (s[1] == '4' || s[1] == '8') key = K_END;
            if (s[1] == '3') key = K_DEL;
        }
    }
    t.c_cc[VMIN] = 1; t.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
    return key;
}

/* ---- Tab completion ---- */
#define MAX_MATCHES 2048
static char *matches[MAX_MATCHES];
static int nmatches = 0;

static void add_match(const char *name) {
    for (int i = 0; i < nmatches; i++)
        if (strcmp(matches[i], name) == 0) return;           /* already have it */
    if (nmatches < MAX_MATCHES) matches[nmatches++] = strdup(name);
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Commands: builtins + every program in the PATH folders */
static void find_commands(const char *prefix) {
    int pl = strlen(prefix);
    for (int i = 0; builtins[i]; i++)
        if (strncmp(builtins[i], prefix, pl) == 0) add_match(builtins[i]);

    const char *env = getenv("PATH");
    char path[512];
    snprintf(path, sizeof path, "%s", env ? env : "/bin:/usr/bin:/sbin:/usr/sbin");
    for (char *dir = strtok(path, ":"); dir; dir = strtok(NULL, ":")) {
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.' || strncmp(e->d_name, prefix, pl) != 0) continue;
            char full[1024];
            snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
            if (access(full, X_OK) == 0 && !is_dir(full)) add_match(e->d_name);
        }
        closedir(d);
    }
}

/* Files: everything in a folder that starts with the prefix. Folders get a '/'.
   word is what you typed, e.g. "src/my" -> look in "src/" for names starting "my". */
static void find_files(const char *word, int dirs_only) {
    char dir[512];
    const char *prefix;
    const char *slash = strrchr(word, '/');
    if (slash) {
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - word + 1), word);   /* keep the '/' */
        prefix = slash + 1;
    } else {
        snprintf(dir, sizeof dir, "./");
        prefix = word;
    }
    int pl = strlen(prefix);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (e->d_name[0] == '.' && prefix[0] != '.') continue;   /* hidden files only if asked */
        if (strncmp(e->d_name, prefix, pl) != 0) continue;
        char full[1024], name[600];
        snprintf(full, sizeof full, "%s%s", dir, e->d_name);
        int isdir = is_dir(full);
        if (dirs_only && !isdir) continue;
        snprintf(name, sizeof name, "%s%s", e->d_name, isdir ? "/" : "");
        add_match(name);
    }
    closedir(d);
}

/* Show the matches in columns, like bash does on the second Tab */
static void list_matches(void) {
    int width = 80, longest = 0;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) width = ws.ws_col;
    for (int i = 0; i < nmatches; i++) {
        int l = strlen(matches[i]);
        if (l > longest) longest = l;
    }
    int colw = longest + 2;
    int cols = width / colw;
    if (cols < 1) cols = 1;
    int rows = (nmatches + cols - 1) / cols;
    printf("\r\n");
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int i = c * rows + r;                 /* fill column by column, like ls */
            if (i < nmatches) printf("%-*s", colw, matches[i]);
        }
        printf("\r\n");
    }
}

/* Called when you press Tab. Changes buf/len/pos. Returns 1 if it listed
   matches (so the prompt must be printed again). */
static int complete(char *buf, int *len, int *pos, int size, int second_tab) {
    /* find the word the cursor is in */
    int start = *pos;
    while (start > 0 && buf[start - 1] != ' ') start--;
    char word[512];
    snprintf(word, sizeof word, "%.*s", *pos - start, buf + start);

    /* first word -> a command; after that -> a file (only folders after "cd") */
    int first_word = 1;
    for (int i = 0; i < start; i++) if (buf[i] != ' ') first_word = 0;

    for (int i = 0; i < nmatches; i++) free(matches[i]);
    nmatches = 0;
    if (first_word && !strchr(word, '/')) find_commands(word);
    else find_files(word, strncmp(buf, "cd ", 3) == 0);

    if (nmatches == 0) { printf("\a"); return 0; }   /* beep: nothing fits */
    qsort(matches, nmatches, sizeof(char *), cmp_str);

    /* what part of the name did you already type? */
    const char *slash = first_word && !strchr(word, '/') ? NULL : strrchr(word, '/');
    int typed = strlen(slash ? slash + 1 : word);

    /* longest start that ALL matches share */
    int common = strlen(matches[0]);
    for (int i = 1; i < nmatches; i++) {
        int j = 0;
        while (j < common && matches[i][j] == matches[0][j]) j++;
        common = j;
    }

    char add[600];
    snprintf(add, sizeof add, "%.*s", common - typed, matches[0] + typed);
    if (nmatches == 1) {
        int l = strlen(add);                           /* one match: finish it */
        if (l == 0 || add[l - 1] != '/') strcat(add, " ");
    }

    int al = strlen(add);
    if (al > 0 && *len + al < size - 1) {              /* insert at the cursor */
        memmove(buf + *pos + al, buf + *pos, *len - *pos + 1);
        memcpy(buf + *pos, add, al);
        *len += al;
        *pos += al;
        return 0;
    }
    if (nmatches > 1) {
        if (second_tab) { list_matches(); return 1; }
        printf("\a");                                  /* first Tab: beep, second Tab: list */
    }
    return 0;
}

/* Read one line with editing. Returns 0 at Ctrl+D on an empty line. */
static int read_line(const char *prompt, char *buf, int size) {
    struct termios old, raw;
    if (tcgetattr(STDIN_FILENO, &old) != 0) {          /* not a terminal: plain fgets */
        printf("%s", prompt);
        fflush(stdout);
        return fgets(buf, size, stdin) != NULL;
    }
    raw = old;
    raw.c_iflag &= ~(ICRNL | IXON);
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);

    int len = 0, pos = 0, hist = nhistory, last_tab = 0, result = 1;
    char saved[MAX_LINE] = "";                         /* the new line while browsing history */
    buf[0] = '\0';
    printf("%s", prompt);

    while (1) {
        /* redraw: go to start, prompt + text, clear the rest, move cursor back */
        printf("\r%s%s\033[K", prompt, buf);
        if (len > pos) printf("\033[%dD", len - pos);
        fflush(stdout);

        int k = read_key();
        int tab = (k == '\t');

        if (k == -1) { result = 0; break; }
        if (k == '\r' || k == '\n') break;
        if (k == 4 && len == 0) { result = 0; break; }         /* Ctrl+D */
        if (k == 3) {                                         /* Ctrl+C: drop the line */
            printf("^C\r\n%s", prompt);
            len = pos = 0; buf[0] = '\0'; hist = nhistory;
        } else if (tab) {
            if (complete(buf, &len, &pos, size, last_tab)) printf("%s", prompt);
        } else if ((k == 127 || k == 8) && pos > 0) {         /* Backspace */
            memmove(buf + pos - 1, buf + pos, len - pos + 1);
            pos--; len--;
        } else if ((k == K_DEL || k == 4) && pos < len) {     /* Delete / Ctrl+D */
            memmove(buf + pos, buf + pos + 1, len - pos);
            len--;
        } else if (k == K_LEFT  && pos > 0)   pos--;
        else if (k == K_RIGHT && pos < len)   pos++;
        else if (k == K_HOME || k == 1)       pos = 0;          /* Ctrl+A */
        else if (k == K_END  || k == 5)       pos = len;        /* Ctrl+E */
        else if (k == 21) {                                   /* Ctrl+U: delete to start */
            memmove(buf, buf + pos, len - pos + 1);
            len -= pos; pos = 0;
        } else if (k == 12) {                                 /* Ctrl+L: clear screen */
            printf("\033[2J\033[H");
        } else if (k == K_UP && hist > 0) {                   /* older command */
            if (hist == nhistory) snprintf(saved, sizeof saved, "%s", buf);
            hist--;
            snprintf(buf, size, "%s", history[hist]);
            len = pos = strlen(buf);
        } else if (k == K_DOWN && hist < nhistory) {          /* newer command */
            hist++;
            snprintf(buf, size, "%s", hist == nhistory ? saved : history[hist]);
            len = pos = strlen(buf);
        } else if (k >= 32 && k < 127 && len < size - 1) {    /* normal letter */
            memmove(buf + pos + 1, buf + pos, len - pos + 1);
            buf[pos++] = k;
            len++;
        }
        last_tab = tab;
    }
    printf("\r\n");
    fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSANOW, &old);            /* normal terminal for the program */
    if (result) add_history(buf);
    return result;
}

/* Returns 1 if the command was a builtin, 0 otherwise */
static int run_builtin(char **argv) {
    if (strcmp(argv[0], "exit") == 0) {
        exit(0);
    }
    if (strcmp(argv[0], "cd") == 0) {
        const char *dir = argv[1] ? argv[1] : "/";
        if (chdir(dir) != 0) perror("cd");
        return 1;
    }
    if (strcmp(argv[0], "help") == 0) {
        printf("myshell builtins: cd, help, exit\n");
        printf("Redirection: cmd > file, cmd >> file, cmd < file\n");
        printf("Anything else is run as a program.\n");
        printf("Keys: Tab completes commands and files (twice = list them),\n");
        printf("      Up/Down = earlier commands, Ctrl+A/E = start/end, Ctrl+U = clear, Ctrl+L = clear screen\n");
        return 1;
    }
    return 0;
}

int main(void) {
    char line[MAX_LINE];
    char *argv[MAX_ARGS];

    /* Ctrl+C should not kill the shell itself */
    signal(SIGINT, SIG_IGN);

    for (;;) {
        /* The prompt is  user@computer:folder$  (like on Linux Mint).
           The user name is in /run/bobos/user (init and "account" write it),
           the computer name comes from the kernel (gethostname). */
        char cwd[256], prompt[400], user[64] = "root", host[64] = "bobos";
        if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "?");
        FILE *uf = fopen("/run/bobos/user", "r");
        if (uf) {
            if (fgets(user, sizeof user, uf)) user[strcspn(user, "\n")] = 0;
            fclose(uf);
        }
        gethostname(host, sizeof host);
        host[sizeof host - 1] = 0;
        snprintf(prompt, sizeof prompt, "%s@%s:%s$ ", user, host, cwd);

        if (!read_line(prompt, line, sizeof line))
            break;                      /* Ctrl+D */

        /* Split the line into words */
        int argc = 0;
        char *tok = strtok(line, " \t\r\n");
        while (tok && argc < MAX_ARGS - 1) {
            argv[argc++] = tok;
            tok = strtok(NULL, " \t\r\n");
        }
        argv[argc] = NULL;
        if (argc == 0) continue;

        /* Pull redirections (> >> <) out of the word list */
        char *outfile = NULL, *infile = NULL;
        int append = 0, syntax_error = 0, n = 0;
        for (int i = 0; i < argc; i++) {
            int is_out = strcmp(argv[i], ">") == 0 || strcmp(argv[i], ">>") == 0;
            int is_in  = strcmp(argv[i], "<") == 0;
            if (is_out || is_in) {
                if (argv[i + 1] == NULL) {
                    fprintf(stderr, "myshell: expected a filename after '%s'\n", argv[i]);
                    syntax_error = 1;
                    break;
                }
                if (is_out) {
                    append = (argv[i][1] == '>');
                    outfile = argv[++i];
                } else {
                    infile = argv[++i];
                }
            } else {
                argv[n++] = argv[i];
            }
        }
        argv[n] = NULL;
        if (syntax_error || n == 0) continue;

        if (run_builtin(argv)) continue;

        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            continue;
        }
        if (pid == 0) {
            signal(SIGINT, SIG_DFL);

            /* Point stdin/stdout at files BEFORE exec; the program never knows */
            if (infile) {
                int fd = open(infile, O_RDONLY);
                if (fd < 0) { perror(infile); _exit(1); }
                dup2(fd, STDIN_FILENO);
                close(fd);
            }
            if (outfile) {
                int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
                int fd = open(outfile, flags, 0644);
                if (fd < 0) { perror(outfile); _exit(1); }
                dup2(fd, STDOUT_FILENO);
                close(fd);
            }

            execvp(argv[0], argv);
            fprintf(stderr, "myshell: %s: %s\n", argv[0], strerror(errno));
            _exit(127);
        }
        int status;
        waitpid(pid, &status, 0);
    }
    return 0;
}
