#include <stdio.h>
#include <stdlib.h>
#include <sys/utsname.h>
#include <sys/sysinfo.h>
#include "face.h"

#define CY "\033[1;36m"
#define NO "\033[0m"

int main(void) {
    struct utsname u;
    uname(&u);

    char l1[160], l2[160], l3[160];
    snprintf(l1, sizeof l1, "  Kernel:   %s %s", u.sysname, u.release);
    snprintf(l2, sizeof l2, "  Machine:  %s", u.machine);
    snprintf(l3, sizeof l3, "  Host:     %s", u.nodename);

    /* how long it's been on, and the memory (more in: sysinfo) */
    struct sysinfo si;
    sysinfo(&si);
    long up = si.uptime;
    unsigned long long unit = si.mem_unit ? si.mem_unit : 1;
    char l5[160], l6[160];
    if (up >= 3600) snprintf(l5, sizeof l5, "  Up for:   %ld h %ld min", up / 3600, up / 60 % 60);
    else snprintf(l5, sizeof l5, "  Up for:   %ld min", up / 60);
    snprintf(l6, sizeof l6, "  Memory:   %llu MB free of %llu MB",
             (unsigned long long)si.freeram * unit / 1048576, (unsigned long long)si.totalram * unit / 1048576);
    const char *cmds = "  \033[1;32mTry:\033[0m \033[32medit run games draw view roll sysinfo ask\033[0m";

#ifdef BOBSH
    /* BoBSH (BoB's shell on Linux Mint): built with -DBOBSH by bobsh/install.sh */
    char l4[160];
    const char *bash = getenv("BOBSH_BASH");        /* set by BoBSH's bobshrc */
    snprintf(l4, sizeof l4, "  Shell:    BoBSH = bash %s + BoB", bash ? bash : "");
    const char *text[] = {
        CY " ____          ____   ____   _   _ ",
        CY "| __ )   ___  | __ ) / ___| | | | |",
        CY "|  _ \\  / _ \\ |  _ \\ \\___ \\ | |_| |",
        CY "| |_) || (_) || |_) | ___) ||  _  |",
        CY "|____/  \\___/ |____/ |____/ |_| |_|",
        "",
        l1,
        l2,
        l3,
        l4,
        l5,
        l6,
        cmds,
    };
#else
    const char *text[] = {
        CY " ____          ____    ___   ____  ",
        CY "| __ )   ___  | __ )  / _ \\ / ___| ",
        CY "|  _ \\  / _ \\ |  _ \\ | | | |\\___ \\ ",
        CY "| |_) || (_) || |_) || |_| | ___) |",
        CY "|____/  \\___/ |____/  \\___/ |____/ ",
        "",
        l1,
        l2,
        l3,
        l5,
        l6,
        "  Userland: my own init and commands; shell: bash + BoB",
        cmds,
    };
#endif

    print_face_with_text(text, sizeof text / sizeof text[0], 3);
    return 0;
}
