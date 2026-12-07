/* deldraw: delete saved drawings.

   Usage:  deldraw cat        delete /drawings/cat.txt (asks first)
           deldraw cat dog    delete several
           deldraw -y cat     delete without asking */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "pixart.h"

int main(int argc, char **argv) {
    int ask = 1;
    int status = 0;

    if (argc < 2) {
        printf("usage: deldraw NAME...   (see your drawings with: view)\n");
        return 1;
    }

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-y") == 0) { ask = 0; continue; }

        char path[700];
        path_for(argv[i], path, sizeof path);

        if (access(path, F_OK) != 0) {          /* does the file exist? */
            printf("deldraw: no drawing called '%s'\n", argv[i]);
            status = 1;
            continue;
        }

        if (ask) {                              /* show it first, so you know what goes */
            if (load(path)) {
                printf("\033[1;32m\xe2\x96\xa0 %s\033[0;90m  %dx%d\033[0m\n", argv[i], N, N);
                print_picture_at(2);
            }
            printf("\033[1;33mdelete '%s'? (y/n)\033[0m ", argv[i]);
            fflush(stdout);
            char answer[16];
            if (!fgets(answer, sizeof answer, stdin) || (answer[0] != 'y' && answer[0] != 'Y')) {
                printf("\033[32m\xe2\x96\xa0\033[0m kept '%s'\n", argv[i]);
                continue;
            }
        }

        if (unlink(path) == 0) {                /* unlink() = the system call that deletes a file */
            printf("\033[32m\xe2\x96\xa0\033[0m deleted '%s'\n", argv[i]);
        } else {
            perror("deldraw");
            status = 1;
        }
    }
    return status;
}
