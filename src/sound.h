/* sound.h - BoB's sound effects, for any C program:
 *
 *     #include "sound.h"
 *     snd("eat");                 play a sound (it doesn't wait, the program goes on)
 *
 * The sounds are made right here, from "square waves": the same simple beeps
 * old game consoles made. A sound is a list of notes (frequency in Hz, length
 * in ms). We turn the notes into numbers (samples: how far the speaker is
 * pushed, 22050 times a second) and give them to a player program:
 * aplay (ALSA) or paplay (PulseAudio/PipeWire). Linux Mint has both.
 *
 * No player, no sound card (BoBOS in QEMU), or sound turned off: silent.
 * Turn it off/on:  bobsound off / bobsound on   (saved in ~/.local/share/bobos/sound)
 * or for one program run:  BOBOS_SOUND=0 games
 * How loud: bobvolume (4 sliders, saved in ~/.local/share/bobos/volume).
 */
#ifndef BOB_SOUND_H
#define BOB_SOUND_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <signal.h>

#define SND_RATE 22050                    /* samples per second */
#define SND_VOL 22                        /* loudness: how far from the middle (128); max 127 */
#define NOISE -1                          /* a "note" of noise (explosions) */

struct snd_note { int hz, ms; };          /* hz 0 = silence, NOISE = noise */

/* All of BoB's sounds. To add one: a name and its notes (end with {0, 0}). */
static const struct { const char *name; struct snd_note n[12]; } snd_list[] = {
    /* menus and keys */
    { "move",   { {1400, 12}, {0, 0} } },                                   /* cursor moves */
    { "select", { {660, 40}, {990, 70}, {0, 0} } },                         /* ENTER / start */
    { "back",   { {700, 40}, {440, 60}, {0, 0} } },                         /* ESC / back */
    { "pause",  { {880, 50}, {0, 30}, {660, 70}, {0, 0} } },
    { "type",   { {2200, 6}, {0, 0} } },                                    /* a key typed */
    /* BoB talks (one for each face) */
    { "happy",  { {784, 40}, {988, 40}, {1175, 70}, {0, 0} } },
    { "sad",    { {494, 90}, {440, 90}, {370, 160}, {0, 0} } },
    { "smug",   { {587, 60}, {0, 20}, {784, 60}, {0, 20}, {587, 90}, {0, 0} } },
    { "mad",    { {196, 70}, {0, 25}, {196, 70}, {0, 25}, {165, 140}, {0, 0} } },
    /* games */
    { "eat",    { {880, 30}, {1320, 45}, {0, 0} } },
    { "gold",   { {1047, 50}, {1319, 50}, {1568, 50}, {2093, 110}, {0, 0} } },
    { "bounce", { {520, 25}, {0, 0} } },
    { "hit",    { {330, 22}, {0, 0} } },                                    /* paddle hits the ball */
    { "brick",  { {990, 18}, {1480, 30}, {0, 0} } },
    { "hurt",   { {392, 80}, {311, 80}, {233, 150}, {0, 0} } },             /* a life lost */
    { "life",   { {1319, 50}, {1568, 50}, {1319, 50}, {2093, 120}, {0, 0} } }, /* a life won */
    { "level",  { {523, 70}, {659, 70}, {784, 70}, {1047, 170}, {0, 0} } },
    { "win",    { {523, 90}, {523, 90}, {523, 90}, {659, 120}, {0, 30}, {784, 120}, {0, 30},
                  {1047, 320}, {0, 0} } },
    { "lose",   { {392, 160}, {370, 160}, {349, 160}, {330, 380}, {0, 0} } },
    { "point",  { {1175, 40}, {1568, 90}, {0, 0} } },                       /* you scored */
    { "bobpoint", { {300, 50}, {225, 110}, {0, 0} } },                      /* BoB scored */
    { "drop",   { {180, 30}, {0, 0} } },                                    /* a block lands */
    { "line",   { {784, 40}, {988, 40}, {1319, 90}, {0, 0} } },             /* a full row */
    { "merge",  { {660, 25}, {880, 35}, {0, 0} } },                         /* 2048 tiles join */
    { "open",   { {1600, 10}, {0, 0} } },                                   /* a mines square */
    { "flag",   { {1200, 25}, {1800, 30}, {0, 0} } },
    { "boom",   { {NOISE, 260}, {90, 120}, {0, 0} } },
    { "piece",  { {440, 20}, {660, 25}, {0, 0} } },                         /* a chess move */
    { "take",   { {NOISE, 40}, {330, 60}, {0, 0} } },                       /* a piece is taken */
    { "check",  { {880, 70}, {0, 40}, {880, 70}, {0, 0} } },
    { "tick",   { {1000, 40}, {0, 0} } },                                   /* countdown 3 2 1 */
    { "go",     { {1500, 160}, {0, 0} } },
    /* the shell and the other programs */
    { "start",  { {523, 80}, {784, 80}, {1047, 80}, {1568, 200}, {0, 0} } }, /* BoB says hi */
    { "error",  { {247, 80}, {0, 30}, {175, 160}, {0, 0} } },               /* a command failed */
    { "huh",    { {440, 60}, {554, 110}, {0, 0} } },                        /* command not found */
    { "done",   { {1047, 60}, {1568, 120}, {0, 0} } },                      /* a long command ended */
    { "ding",   { {1760, 50}, {2349, 140}, {0, 0} } },                      /* BoB answered (ask) */
    { "save",   { {880, 40}, {1175, 40}, {1760, 80}, {0, 0} } },
    { "bye",    { {1047, 80}, {784, 80}, {523, 160}, {0, 0} } },
};
#define SND_COUNT ((int)(sizeof snd_list / sizeof snd_list[0]))

static int snd_on_now = -1;               /* -1 = not read yet */
static long snd_last_ms = -100000;        /* when the last sound started */

static inline long snd_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
}

/* how long ago the last sound started (ms). E.g. BoB's "talk" sound waits
   if another sound just played. */
static inline long snd_ms_since(void) { return snd_now_ms() - snd_last_ms; }

static inline const char *snd_file(void) {
    static char path[600];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%s/.local/share/bobos/sound", home && *home ? home : "/root");
    return path;
}

/* ---------- volume: 4 sliders, 0..100 % (bobvolume changes them) ----------
   ~/.local/share/bobos/volume holds 4 lines like "all 100". Every sound is
   made quieter by ALL and by its own slider: effects by "fx", the games'
   music by "game", bobmusic's music by "bg". */
enum { VOL_ALL, VOL_GAME, VOL_BG, VOL_FX, VOL_COUNT };
static const char *const vol_key[VOL_COUNT] = { "all", "game", "bg", "fx" };
static int vol_now[VOL_COUNT] = { 100, 100, 100, 100 };
static long long vol_read_at = -1;             /* the file's time (in ns) when we last read it */

static inline const char *vol_file(void) {
    static char path[600];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%s/.local/share/bobos/volume", home && *home ? home : "/root");
    return path;
}

/* read the sliders again, but only if the file changed (cheap: one stat) */
static inline void vol_load(void) {
    struct stat st;
    if (stat(vol_file(), &st) != 0) return;            /* no file: all 100 % */
    long long t = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;   /* to the nanosecond */
    if (t == vol_read_at) return;
    vol_read_at = t;
    FILE *f = fopen(vol_file(), "r");
    if (!f) return;
    char k[16];
    int v;
    while (fscanf(f, "%15s %d", k, &v) == 2)
        for (int i = 0; i < VOL_COUNT; i++)
            if (!strcmp(k, vol_key[i])) vol_now[i] = v < 0 ? 0 : v > 100 ? 100 : v;
    fclose(f);
}

static inline void vol_save(void) {
    const char *home = getenv("HOME");
    char d[600];
    if (!home || !*home) home = "/root";
    snprintf(d, sizeof d, "%s/.local", home);             mkdir(d, 0755);   /* like mkdir -p */
    snprintf(d, sizeof d, "%s/.local/share", home);       mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/.local/share/bobos", home); mkdir(d, 0755);
    FILE *f = fopen(vol_file(), "w");
    if (!f) return;
    for (int i = 0; i < VOL_COUNT; i++) fprintf(f, "%s %d\n", vol_key[i], vol_now[i]);
    fclose(f);
    vol_read_at = -1;                                  /* read it again next time */
}

/* how loud this kind of sound is now, 0..100 (ALL x its own slider) */
static inline int vol_of(int kind) {
    vol_load();
    return vol_now[VOL_ALL] * vol_now[kind] / 100;
}

/* Is sound on? (on, unless the file says 0 or BOBOS_SOUND=0) */
static inline int snd_is_on(void) {
    const char *e = getenv("BOBOS_SOUND");
    if (e && *e == '0') return 0;
    FILE *f = fopen(snd_file(), "r");
    if (!f) return 1;
    int c = fgetc(f);
    fclose(f);
    return c != '0';
}

static inline void snd_set_on(int on) {
    snd_on_now = on ? 1 : 0;
    const char *home = getenv("HOME");
    char d[600];
    if (!home || !*home) home = "/root";
    snprintf(d, sizeof d, "%s/.local", home);             mkdir(d, 0755);   /* like mkdir -p */
    snprintf(d, sizeof d, "%s/.local/share", home);       mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/.local/share/bobos", home); mkdir(d, 0755);
    FILE *f = fopen(snd_file(), "w");
    if (f) { fprintf(f, "%d\n", on ? 1 : 0); fclose(f); }
}

/* Which player is there? 1 = aplay, 2 = paplay, 0 = none (then we stay silent
   and don't even start a helper process). Looked up once, in $PATH. */
static inline int snd_player(void) {
    static int found = -1;
    if (found >= 0) return found;
    found = 0;
    const char *path = getenv("PATH");
    char dirs[2048], file[2100];
    for (int want = 1; want <= 2 && !found; want++) {
        snprintf(dirs, sizeof dirs, "%s", path && *path ? path : "/usr/bin:/bin");  /* strtok cuts it up */
        for (char *d = strtok(dirs, ":"); d && !found; d = strtok(NULL, ":")) {
            snprintf(file, sizeof file, "%s/%s", d, want == 1 ? "aplay" : "paplay");
            if (access(file, X_OK) == 0) found = want;
        }
    }
    return found;
}

/* Play notes right away, without waiting. How: a helper process gets the
   samples and feeds them to aplay (or paplay), while we carry on. */
static inline void snd_start(const struct snd_note *n) {
    if (snd_on_now < 0) snd_on_now = snd_is_on();
    if (!snd_on_now || !snd_player()) return;
    int vol = vol_of(VOL_FX);                      /* the SOUND EFFECTS slider (and ALL) */
    if (vol == 0) return;
    snd_last_ms = snd_now_ms();

    /* 1. the samples: for each note, the speaker goes up and down hz times a second */
    size_t total = 0;
    for (int i = 0; n[i].ms; i++) total += (size_t)n[i].ms * SND_RATE / 1000;
    if (total == 0) return;
    unsigned char *buf = malloc(total + SND_RATE / 20);
    if (!buf) return;
    size_t pos = 0;
    unsigned noise = 12345;
    for (int i = 0; n[i].ms; i++) {
        size_t len = (size_t)n[i].ms * SND_RATE / 1000;
        for (size_t k = 0; k < len; k++) {
            int v = 0;
            if (n[i].hz == NOISE) {                    /* random up/down = a crackle */
                noise = noise * 1103515245u + 12345u;
                v = (noise >> 16) & 1 ? SND_VOL : -SND_VOL;
            } else if (n[i].hz > 0) {                  /* square wave: half up, half down */
                v = (k * n[i].hz * 2 / SND_RATE) % 2 ? SND_VOL : -SND_VOL;
            }
            v = v * vol / 100;                         /* the volume sliders */
            size_t fade = SND_RATE / 400;              /* a tiny fade in/out: no clicks */
            if (k < fade) v = v * (int)k / (int)fade;
            if (len - k < fade) v = v * (int)(len - k) / (int)fade;
            buf[pos++] = (unsigned char)(128 + v);
        }
    }
    for (int k = 0; k < SND_RATE / 20; k++) buf[pos++] = 128;   /* a bit of silence at the end */

    /* 2. a helper process plays it. Fork twice, so the helper isn't our child
       (no "zombie" processes left behind) and we never wait for it. */
    fflush(stdout);
    pid_t a = fork();
    if (a < 0) { free(buf); return; }
    if (a == 0) {
        if (fork() != 0) _exit(0);                   /* the middle process ends right away */
        int nul = open("/dev/null", O_RDWR);         /* the player must not print anything */
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        int p[2];
        if (pipe(p) != 0) _exit(0);
        pid_t player = fork();
        if (player == 0) {                           /* the player reads the samples from the pipe */
            dup2(p[0], 0);
            close(p[0]); close(p[1]);
            if (snd_player() == 1)
                execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "U8", "-r", "22050", "-c", "1", (char *)NULL);
            execlp("paplay", "paplay", "--raw", "--format=u8", "--rate=22050", "--channels=1", (char *)NULL);
            _exit(0);                                /* no player: silent */
        }
        close(p[0]);
        for (size_t done = 0; done < pos; ) {        /* give it the samples */
            ssize_t w = write(p[1], buf + done, pos - done);
            if (w <= 0) break;
            done += w;
        }
        close(p[1]);
        waitpid(player, NULL, 0);
        _exit(0);
    }
    free(buf);
    waitpid(a, NULL, 0);                             /* only the middle one: it ends at once */
}

/* Play notes, but not more than 1 sound every 40 ms (so a fast game
   doesn't start hundreds of players) */
static inline void snd_play(const struct snd_note *n) {
    if (snd_now_ms() - snd_last_ms < 40) return;
    snd_start(n);
}

/* ---------- BoB talking ----------
   While BoB's words appear, he "babbles": short beeps with a slightly
   different pitch each time, like a voice. Each mood sounds different:
   happy = high and bouncy, sad = low and slow, smug = up-down, mad = a low growl. */
static inline int snd_voice(const char *mood, int *len) {    /* one syllable: its pitch (Hz) */
    int r = rand() % 100;
    *len = 45;
    if (!mood || !strcmp(mood, "happy")) return 750 + r * 4;               /* 750-1150 Hz */
    if (!strcmp(mood, "sad")) { *len = 70; return 300 + r; }               /* low, slow */
    if (!strcmp(mood, "smug")) return r % 2 ? 520 + r : 820 + r;           /* up, down */
    *len = 55;
    return 150 + r;                                                         /* mad */
}

/* one syllable (the games call this while the letters appear) */
static inline void snd_blip(const char *mood) {
    struct snd_note n[2] = { { 0, 0 }, { 0, 0 } };
    n[0].hz = snd_voice(mood, &n[0].ms);
    snd_start(n);
}

/* the notes of a whole sentence of babble, ms long (n must hold 200) */
static inline void snd_talk_notes(const char *mood, int ms, struct snd_note *n) {
    int k = 0, total = 0;
    while (total < ms && k < 196) {
        int len, hz = snd_voice(mood, &len);
        n[k].hz = hz;  n[k].ms = len;       k++;     /* a syllable */
        n[k].hz = 0;   n[k].ms = len * 2 / 3; k++;   /* a tiny pause */
        total += len + len * 2 / 3;
        if (rand() % 6 == 0) { n[k].hz = 0; n[k].ms = 90; k++; total += 90; }   /* between "words" */
    }
    n[k].hz = 0; n[k].ms = 0;
}

/* a whole sentence of babble, ms long (ask and askc use this, via bobsound talk) */
static inline void snd_talk(const char *mood, int ms) {
    struct snd_note n[200];
    snd_talk_notes(mood, ms, n);
    snd_start(n);
}

/* Like snd_start, but the sound can be stopped: returns the helper's PID
   (0 = no sound). snd_stop(pid) ends it early, or cleans up after it ended.
   The games use this for BoB's voice, so a new sentence cuts the old one off. */
static inline pid_t snd_start_stoppable(const struct snd_note *n) {
    if (snd_on_now < 0) snd_on_now = snd_is_on();
    if (!snd_on_now || !snd_player()) return 0;
    int vol = vol_of(VOL_FX);
    if (vol == 0) return 0;
    size_t total = 0;
    for (int i = 0; n[i].ms; i++) total += (size_t)n[i].ms * SND_RATE / 1000;
    if (total == 0) return 0;
    fflush(stdout);
    pid_t pid = fork();
    if (pid != 0) {                                  /* us (or fork failed: -1) */
        if (pid > 0) setpgid(pid, pid);
        return pid > 0 ? pid : 0;
    }
    setpgid(0, 0);                                   /* the helper and its aplay: one group */
    unsigned char *buf = malloc(total);
    if (!buf) _exit(0);
    size_t pos = 0;
    for (int i = 0; n[i].ms; i++) {                  /* the same square waves as snd_start */
        size_t len = (size_t)n[i].ms * SND_RATE / 1000;
        for (size_t k = 0; k < len; k++) {
            int v = n[i].hz > 0 ? ((k * n[i].hz * 2 / SND_RATE) % 2 ? SND_VOL : -SND_VOL) : 0;
            v = v * vol / 100;
            size_t fade = SND_RATE / 400;
            if (k < fade) v = v * (int)k / (int)fade;
            if (len - k < fade) v = v * (int)(len - k) / (int)fade;
            buf[pos++] = (unsigned char)(128 + v);
        }
    }
    int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
    int p[2];
    if (pipe(p) != 0) _exit(0);
    if (fork() == 0) {
        dup2(p[0], 0);
        close(p[0]); close(p[1]);
        if (snd_player() == 1)
            execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "U8", "-r", "22050", "-c", "1", (char *)NULL);
        execlp("paplay", "paplay", "--raw", "--format=u8", "--rate=22050", "--channels=1", (char *)NULL);
        _exit(0);
    }
    close(p[0]);
    for (size_t done = 0; done < pos; ) {
        ssize_t w = write(p[1], buf + done, pos - done);
        if (w <= 0) break;
        done += w;
    }
    close(p[1]);
    wait(NULL);
    _exit(0);
}

static inline void snd_stop(pid_t pid) {
    if (pid <= 0) return;
    kill(-pid, SIGTERM);                             /* the helper and its aplay */
    waitpid(pid, NULL, 0);
}

/* Play a sound by name, e.g. snd("eat"). Unknown names: nothing. */
static inline void snd(const char *name) {
    for (int i = 0; i < SND_COUNT; i++)
        if (strcmp(snd_list[i].name, name) == 0) { snd_play(snd_list[i].n); return; }
}
#endif
