/* bobsound - play one of BoB's sound effects (they are made in sound.h).
 *
 *   bobsound eat          play the sound "eat"
 *   bobsound              list all the sounds
 *   bobsound all          play them all, one after the other
 *   bobsound off / on     turn BoB's sounds off or on (games, shell, ask...)
 *   bobsound talk happy 2000   BoB babbles for 2 seconds (happy, sad, smug or mad)
 *   bobsound --names      just the names (BoBSH's Tab completion uses it)
 *
 * The shell (BoBSH) and the Python commands use this to make their sounds. */
#include "sound.h"

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off"))) {
        snd_set_on(!strcmp(argv[1], "on"));
        printf("BoB's sounds are %s.\n", argv[1]);
        if (!strcmp(argv[1], "on")) snd("happy");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "talk")) {       /* bobsound talk happy 2000: BoB babbles 2 s */
        srand(time(NULL) ^ getpid());
        snd_talk(argv[2], argc > 3 ? atoi(argv[3]) : 1500);
        usleep(30000);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--names")) {   /* for Tab completion in BoBSH */
        for (int i = 0; i < SND_COUNT; i++) printf("%s\n", snd_list[i].name);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "all")) {
        for (int i = 0; i < SND_COUNT; i++) {
            printf("%s\n", snd_list[i].name);
            fflush(stdout);
            snd(snd_list[i].name);
            int ms = 150;                              /* wait until it has played */
            for (int k = 0; snd_list[i].n[k].ms; k++) ms += snd_list[i].n[k].ms;
            usleep(ms * 1000);
        }
        return 0;
    }
    if (argc < 2) {
        printf("BoB's sounds (%s):\n", snd_is_on() ? "on" : "off");
        for (int i = 0; i < SND_COUNT; i++) printf("%s%s", snd_list[i].name, i % 8 == 7 ? "\n" : "  ");
        printf("\n\nbobsound NAME    play one        bobsound all    play them all\n"
               "bobsound off     no sounds       bobsound on     sounds again\n");
        return 0;
    }
    for (int i = 0; i < SND_COUNT; i++)
        if (!strcmp(snd_list[i].name, argv[1])) { snd(argv[1]); usleep(30000); return 0; }
    fprintf(stderr, "bobsound: no sound called %s (type bobsound to see them)\n", argv[1]);
    return 1;
}
