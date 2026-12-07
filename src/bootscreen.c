#include <stdio.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "face.h"
#include "sound.h"              /* BoB says hi with a little tune */

#define CY "\033[1;36m"
#define GR "\033[1;32m"
#define YE "\033[1;33m"
#define NO "\033[0m"

int main(void) {
    struct utsname u;
    uname(&u);

    char kernel_line[160];
    snprintf(kernel_line, sizeof kernel_line,
             "[ " GR "OK" NO " ] Kernel " YE "%s" NO, u.release);

    char host[64] = "bobos", host_line[160];
    gethostname(host, sizeof host);
    host[sizeof host - 1] = 0;
    snprintf(host_line, sizeof host_line,
             "[ " GR "OK" NO " ] Hostname set to %s", host);

#if defined(BOBSH) && !defined(BOBOSX)
    /* BoBSH (BoB's shell for Linux Mint, see ~/BoBOS/bobsh): same screen,
       other name. Built with: gcc -DBOBSH bootscreen.c */
    const char *text[] = {
        CY " ____          ____   ____   _   _ ",
        CY "| __ )   ___  | __ ) / ___| | | | |",
        CY "|  _ \\  / _ \\ |  _ \\ \\___ \\ | |_| |",
        CY "| |_) || (_) || |_) | ___) ||  _  |",
        CY "|____/  \\___/ |____/ |____/ |_| |_|",
        "",
        "[ " GR "OK" NO " ] Shell: bash + BoB",
        host_line,
        kernel_line,
        "[ " GR "OK" NO " ] Starting BoBSH...",
        "",
        "Welcome to BoBSH.",
        "Type 'bob', 'about' or 'sysinfo'.",
        "BoB's: " GR "edit" NO " " GR "run" NO " " GR "games" NO " " GR "draw" NO " " GR "view" NO " " GR "roll" NO,
        "       " GR "ask" NO "/" GR "askc" NO " AI, " GR "web" NO "/" GR "browse" NO " browsers,",
        "       and everything bash can do.",
    };
#elif defined(BOBOSX)
    /* BoBOS X (the desktop BoBOS, ~/BoBOSX): its terminal runs BoBSH, but it
       says BoBOS X. Built with: gcc -DBOBSH -DBOBOSX bootscreen.c */
    const char *text[] = {
        CY " ____          ____    ___   ____   __  __",
        CY "| __ )   ___  | __ )  / _ \\ / ___|  \\ \\/ /",
        CY "|  _ \\  / _ \\ |  _ \\ | | | |\\___ \\   \\  / ",
        CY "| |_) || (_) || |_) || |_| | ___) |  /  \\ ",
        CY "|____/  \\___/ |____/  \\___/ |____/  /_/\\_\\",
        "",
        "[ " GR "OK" NO " ] Shell: bash + BoB",
        host_line,
        kernel_line,
        "[ " GR "OK" NO " ] Starting the BoBOS X shell...",
        "",
        "Welcome to BoBOS X.",
        "Type 'bobhelp', 'about' or 'sysinfo'.",
        "BoB's: " GR "edit" NO " " GR "run" NO " " GR "games" NO " " GR "draw" NO " " GR "view" NO " " GR "roll" NO,
        "       " GR "ask" NO "/" GR "askc" NO " AI, " GR "bobweb" NO "/" GR "browse" NO " browsers,",
        "       and everything bash can do.",
    };
#else
    /* Which shell comes next? init starts BoBOS's copy of BoBSH (bash + BoB)
       if bash is there (addlangs.sh), or else myshell. */
    int bash = access("/bin/bash", X_OK) == 0 && access("/usr/lib/bobos/bobosrc", R_OK) == 0;
    const char *text[] = {
        CY " ____          ____    ___   ____  ",
        CY "| __ )   ___  | __ )  / _ \\ / ___| ",
        CY "|  _ \\  / _ \\ |  _ \\ | | | |\\___ \\ ",
        CY "| |_) || (_) || |_) || |_| | ___) |",
        CY "|____/  \\___/ |____/  \\___/ |____/ ",
        "",
        "[ " GR "OK" NO " ] Mounted /proc, /sys, /dev",
        host_line,
        kernel_line,
        bash ? "[ " GR "OK" NO " ] Starting the BoBOS shell..."
             : "[ " GR "OK" NO " ] Starting myshell...",
        "",
        "Welcome to BoBOS.",
        bash ? "Type 'bobhelp', 'about' or 'sysinfo'." : "Type 'help', 'about' or 'sysinfo'.",
        "New: " GR "net" NO " network, " GR "bt" NO " Bluetooth,",
        "     " GR "ask" NO "/" GR "askc" NO " BoB AI, " GR "web" NO "/" GR "browse" NO " browsers,",
        "     " GR "apt" NO " programs, " GR "account" NO " your name.",
    };
#endif

    print_face_with_text(text, sizeof text / sizeof text[0], 0);   /* 16 lines: start at the top */
    fflush(stdout);
    snd("start");
    return 0;
}
