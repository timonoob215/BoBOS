/* run: run a program file with the right language.

   Usage:  run hello.py      -> python3 hello.py
           run hello.sh      -> bash hello.sh
           run hello.c       -> tcc -run hello.c   (compile + run in one step)
           run hello.c a b   -> extra words are passed to your program

   The language comes from what's INSIDE the file (its #! line, or typical
   signs of C, Python or shell: see lang.h), so "run myscript" works too.

   On a screen, run shows a green bar before your program, and after it how
   long it took and if it worked. (In a pipe, or with RUN_PLAIN=1 set, it
   just runs the program: that's what edit's ^T uses.)
   C needs tcc (from addlangs.sh); if there is no tcc, gcc is used instead. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include "lang.h"

/* is this program somewhere in the PATH? */
static int in_path(const char *prog) {
    const char *path = getenv("PATH");
    if (!path) path = "/bin:/usr/bin";
    char dir[512];
    while (*path) {
        int n = strcspn(path, ":");
        snprintf(dir, sizeof dir, "%.*s/%s", n, path, prog);
        if (access(dir, X_OK) == 0) return 1;
        path += n + (path[n] == ':');
    }
    return 0;
}

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: run FILE   (Python, bash or C: the language is read from the file)\n");
        return 1;
    }
    const char *file = argv[1];
    if (access(file, R_OK) != 0) {
        printf("run: can't find '%s'\n", file);
        return 1;
    }

    /* read the start of the file (16 KB is plenty to recognise it) */
    static char text[16384];
    FILE *f = fopen(file, "r");
    int len = f ? fread(text, 1, sizeof text, f) : 0;
    if (f) fclose(f);

    /* Build the new argv: [language, (options), file, extra args..., NULL] */
    char *args[70];
    int n = 0;
    const char *lang = "";
    char exe[64] = "";                     /* gcc: where the compiled program goes */
    switch (lang_guess(text, len, file)) {
    case LANG_PY:
        args[n++] = "python3";
        lang = "Python";
        break;
    case LANG_SH:
        args[n++] = "bash";
        lang = "bash";
        break;
    case LANG_C:
        lang = "C";
        if (in_path("tcc")) {
            args[n++] = "tcc";
            args[n++] = "-lm";       /* math library, so sqrt() etc. work */
            args[n++] = "-xc";       /* "this is C", even without a .c name */
            args[n++] = "-run";      /* compile in memory and run right away */
        } else {                     /* no tcc (Linux Mint): compile with gcc first */
            snprintf(exe, sizeof exe, "/tmp/run-%d", (int)getpid());
            pid_t c = fork();
            if (c == 0) {
                execlp("gcc", "gcc", "-O2", "-Wall", "-xc", file, "-o", exe, "-lm", (char *)NULL);
                perror("gcc");
                _exit(127);
            }
            int st = 0;
            waitpid(c, &st, 0);
            if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
                printf("\033[31m\xe2\x96\xa0 %s has errors (see above): not run\033[0m\n", file);
                return 1;
            }
            args[n++] = exe;
            for (int i = 2; i < argc && n < 68; i++) args[n++] = argv[i];
            args[n] = NULL;
            goto start;
        }
        break;
    default:
        printf("run: can't tell which language '%s' is.\n", file);
        printf("     Add a first line like  #!/bin/python3  or  #!/bin/sh\n");
        return 1;
    }
    for (int i = 1; i < argc && n < 68; i++) args[n++] = argv[i];
    args[n] = NULL;

start:;
    int fancy = isatty(STDOUT_FILENO) && !getenv("RUN_PLAIN");
    if (!fancy && !exe[0]) {
        /* execvp replaces THIS program with the language: run's job is done */
        execvp(args[0], args);
        perror(args[0]);
        printf("(is it installed? run ~/linuxos/addlangs.sh on your Linux Mint)\n");
        return 127;
    }

    if (fancy) {
        printf("\033[1;30;42m \xe2\x96\xa0 running %s (%s) \033[0m\n", file, lang);
        fflush(stdout);
    }
    long t0 = now_ms();
    signal(SIGINT, SIG_IGN);                /* Ctrl+C stops your program, not run */
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGINT, SIG_DFL);
        execvp(args[0], args);
        perror(args[0]);
        fprintf(stderr, "(is it installed? run ~/linuxos/addlangs.sh on your Linux Mint)\n");
        _exit(127);
    }
    int status = 0;
    if (pid > 0) waitpid(pid, &status, 0);
    if (exe[0]) unlink(exe);
    double secs = (now_ms() - t0) / 1000.0;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    if (fancy) {
        if (WIFSIGNALED(status))
            printf("\n\033[33m\xe2\x96\xa0 stopped (%s) after %.2f s\033[0m\n",
                   WTERMSIG(status) == SIGINT ? "Ctrl+C" : strsignal(WTERMSIG(status)), secs);
        else if (code == 0) printf("\n\033[32m\xe2\x96\xa0 finished OK in %.2f s\033[0m\n", secs);
        else printf("\n\033[31m\xe2\x96\xa0 finished with exit code %d after %.2f s\033[0m\n", code, secs);
    }
    return code;
}
