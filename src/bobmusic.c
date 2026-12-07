/* bobmusic - BoB's music in the background, anywhere (not only in the games).
 *
 *   bobmusic             music on / off   (on = the last song, or "drift")
 *   bobmusic NAME        play that song   (it loops until you stop it)
 *   bobmusic next        the next song
 *   bobmusic stop        stop the music
 *   bobmusic list        all the songs
 *   bobmusic keep        keep playing after this shell is gone (m-exit uses it)
 *
 * The songs are in music.h (ambient ones and chiptunes). The music keeps
 * playing in the background while you do other things, until you type
 * "bobmusic stop" or leave the shell (exit, or close the terminal).
 * To leave and keep the music: m-exit in BoBSH (it runs "bobmusic keep").
 * The games make it quiet while you play (they have their own songs) and
 * let it go on afterwards.
 */
#include "music.h"

/* stop the background music; returns 1 if there was some */
static int stop_bg(void) {
    pid_t pid = music_bg_pid(NULL, 0);
    if (!pid) return 0;
    kill(-pid, SIGTERM);                       /* the player and its aplay */
    kill(-pid, SIGCONT);                       /* (if a game had paused it, so it can end) */
    return 1;
}

/* remember the song (and the player's PID, 0 = not playing) */
static void save_state(pid_t pid, const char *name) {
    snd_set_on(snd_is_on());                   /* (makes ~/.local/share/bobos if needed) */
    FILE *f = fopen(music_bg_file(), "w");
    if (f) { fprintf(f, "%d %s\n", (int)pid, name); fclose(f); }
}

static int play(const char *name) {
    const struct song *sg = music_find(name);
    if (!sg) {
        fprintf(stderr, "bobmusic: no song called %s (type: bobmusic list)\n", name);
        return 1;
    }
    if (!snd_is_on()) { printf("BoB's sounds are off. Turn them on with: bobsound on\n"); return 1; }
    if (!snd_player()) { printf("No sound player found (aplay or paplay), so BoB can't play music here.\n"); return 1; }
    stop_bg();
    pid_t shell = getsid(0);                   /* this terminal's shell: when you leave it, stop */
    unlink(music_bg_path("bobmusic-keep"));
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        setsid();                              /* its own session (so the terminal doesn't
                                                  count it as "a process is running") */
        music_loop(sg, 0, VOL_BG, shell > 1 ? shell : 0);   /* until bobmusic stop, or you leave */
    }
    save_state(pid, name);
    printf("\033[1;32m♦\033[0m %s  \033[90m(%s)   bobmusic stop = quiet, m-exit = leave and keep it playing\033[0m\n", name, sg->about);
    return 0;
}

int main(int argc, char **argv) {
    char last[64];
    pid_t now = music_bg_pid(last, sizeof last);
    if (argc < 2) {                            /* on/off */
        if (now) { stop_bg(); save_state(0, last); printf("Music off.\n"); return 0; }
        return play(last[0] && music_find(last) ? last : "drift");
    }
    const char *a = argv[1];
    if (!strcmp(a, "stop") || !strcmp(a, "off")) {
        if (stop_bg()) save_state(0, last);
        printf("Music off.\n");
        return 0;
    }
    if (!strcmp(a, "keep")) {                  /* m-exit: don't stop when this shell is gone */
        if (!now) return 0;
        FILE *f = fopen(music_bg_path("bobmusic-keep"), "w");
        if (f) { fprintf(f, "%d\n", (int)now); fclose(f); }
        printf("The music keeps playing after you leave (bobmusic stop = quiet).\n");
        return 0;
    }
    if (!strcmp(a, "on")) return play(last[0] && music_find(last) ? last : "drift");
    if (!strcmp(a, "next")) {                  /* the song after the last one (the games' songs too) */
        int i = 0;
        for (int k = 0; k < SONG_COUNT; k++) if (!strcmp(songs[k].name, last)) i = (k + 1) % SONG_COUNT;
        return play(songs[i].name);
    }
    if (!strcmp(a, "list") || !strcmp(a, "-h") || !strcmp(a, "--help")) {
        printf("BoB's songs (\033[1mbobmusic NAME\033[0m plays one):\n");
        for (int k = 0; k < SONG_COUNT; k++) {
            int playing = now && !strcmp(songs[k].name, last);
            printf("  %s %-10s\033[0m \033[90m%s\033[0m\n", playing ? "\033[1;32m♦" : " ", songs[k].name, songs[k].about);
        }
        printf("\nbobmusic = on/off   bobmusic next   bobmusic stop\n");
        return 0;
    }
    if (!strcmp(a, "--names")) {               /* for Tab completion in BoBSH */
        for (int k = 0; k < SONG_COUNT; k++) printf("%s\n", songs[k].name);
        return 0;
    }
    return play(a);
}
