/* music.h - BoB's little synth songs (background music for the games).
 *
 *     #include "music.h"          (it uses sound.h too)
 *     music_start("action");      start a song; it loops until...
 *     music_stop();               ...you stop it (or start another one)
 *
 * A song is written as text, one word per 8th note:
 *     "C5 - E5 G5"   C5 = the note C in octave 5, "-" = keep holding it,
 *                    "." = silence, C#5 = C sharp (the black key after C)
 * Each song has up to 4 parts played together:
 *     melody  a square wave (the classic "beep" sound)
 *     bass    a triangle wave (softer, lower)
 *     drums   o = kick drum, x = hi-hat, . = nothing
 *     pad     (ambient songs) soft long chord notes
 * Ambient songs (style 1) have a softer melody (a triangle wave that fades in)
 * and an echo, for a calm, spacey sound.
 *
 * How it plays: a helper process makes the samples for the whole song once
 * and gives them to aplay again and again. Every 0.2 s it checks that the
 * game is still running, so the music can never be left playing on its own.
 * Off/on: M in the games (saved in ~/.local/share/bobos/music), or bobsound off.
 */
#ifndef BOB_MUSIC_H
#define BOB_MUSIC_H
#include "sound.h"
#include <signal.h>

struct song {
    const char *name;
    int bpm;
    int style;                       /* 0 = chiptune, 1 = ambient */
    const char *melody, *bass, *drums, *pad;   /* drums and pad may be "" */
    const char *about;               /* for bobmusic's list */
};

/* All the songs (made for BoB, by BoB). 8 bars of 8 notes each. */
static const struct song songs[] = {
    /* ---- the games' songs ---- */
    { "menu", 120, 0,                                    /* happy, C major */
      "C5 - E5 G5 C6 - G5 E5  F5 - A5 C6 A5 - F5 -  E5 - G5 C6 E5 - D5 C5  D5 - - - G4 - - - "
      "C5 - E5 G5 C6 - G5 E5  F5 - A5 C6 D6 - C6 A5  G5 - E5 C5 D5 - G4 B4  C5 - - - . . . . ",
      "C3 . G3 . C3 . G3 .  F3 . C4 . F3 . C4 .  C3 . G3 . A2 . E3 .  G2 . D3 . G2 . B2 . "
      "C3 . G3 . C3 . G3 .  F3 . C4 . F3 . C4 .  G2 . D3 . G2 . B2 .  C3 . G3 . C3 . . . ",
      "o . x . o . x . ", "", "game music: the menu" },
    { "action", 150, 0,                                     /* fast, A minor: snake, catch, bricks, pong */
      "A4 . C5 . E5 . A5 .  G5 - E5 - C5 - D5 -  E5 . E5 . G5 . E5 .  D5 - C5 - B4 - G4 - "
      "A4 . C5 . E5 . A5 .  B5 - A5 - G5 - E5 -  F5 . E5 . D5 . B4 .  A4 - - - . . . . ",
      "A2 A3 A2 A3 A2 A3 A2 A3  C3 C4 C3 C4 G2 G3 G2 G3  F2 F3 F2 F3 F2 F3 F2 F3  G2 G3 G2 G3 E2 E3 E2 E3 "
      "A2 A3 A2 A3 A2 A3 A2 A3  G2 G3 G2 G3 E2 E3 E2 E3  D3 D4 D3 D4 E2 E3 E2 E3  A2 A3 A2 A3 A2 . . . ",
      "o . x . o o x . ", "", "game music: snake, catch, bricks, pong" },
    { "puzzle", 100, 0,                                     /* calm, F major: 2048, mines, blocks */
      "F5 - - A5 G5 - F5 -  E5 - C5 - D5 - - -  D5 - - F5 E5 - D5 -  C5 - - - . . . . "
      "F5 - - A5 C6 - A5 -  G5 - E5 - F5 - G5 -  A5 - G5 - E5 - C5 -  F5 - - - . . . . ",
      "F3 . C4 . A3 . C4 .  C3 . G3 . E3 . G3 .  A#2 . F3 . D3 . F3 .  C3 . G3 . E3 . G3 . "
      "F3 . C4 . A3 . C4 .  C3 . G3 . E3 . G3 .  F3 . C4 . C3 . G3 .  F3 . C4 . F3 . . . ",
      "o . . . x . . . ", "", "game music: 2048, mines, blocks" },
    { "think", 90, 0,                                       /* thinking, D minor: tic tac toe, guess, chess */
      "D5 - F5 - A5 - - -  G5 - F5 - E5 - - -  F5 - E5 - D5 - C#5 -  D5 - - - . . . . "
      "A4 - D5 - F5 - - -  G5 - A5 - A#5 - A5 -  G5 - F5 - E5 - C#5 -  D5 - - - . . . . ",
      "D3 . A3 . D3 . A3 .  C3 . G3 . C3 . G3 .  A#2 . F3 . A2 . E3 .  D3 . A3 . D3 . . . "
      "D3 . A3 . D3 . A3 .  G2 . D3 . G2 . D3 .  A2 . E3 . A2 . C#3 .  D3 . A3 . D3 . . . ",
      "o . . . . . x . ", "", "game music: tic tac toe, guess, chess" },

    /* ---- BoB's Quest (the adventure game) ---- */
    { "quest-town", 112, 0,                              /* cozy, G major: Brightvale village */
      "G4 - B4 D5 G5 - D5 B4  C5 - E5 G5 E5 - C5 -  D5 - F#5 A5 F#5 - D5 -  G5 - - - D5 - B4 -  "
      "E5 - D5 C5 B4 - A4 -  C5 - B4 A4 G4 - E4 -  F#4 - A4 - D5 - C5 -  B4 - - - G4 - - - ",
      "G2 . D3 . G2 . D3 .  C3 . G3 . C3 . G3 .  D3 . A3 . D3 . A3 .  G2 . D3 . G2 . B2 .  "
      "C3 . G3 . C3 . G3 .  A2 . E3 . A2 . E3 .  D3 . A3 . D3 . F#3 .  G2 . D3 . G2 . . . ",
      "o . x . o . x . ", "", "game music: BoB's Quest, the village" },
    { "quest-wild", 128, 0,                              /* adventurous, E minor: forest, cave, tower */
      "E5 . E5 G5 B5 - A5 G5  F#5 - D5 - E5 - . .  C5 . C5 E5 G5 - F#5 E5  D#5 - B4 - E5 - . .  "
      "E5 . G5 . B5 . E6 .  D6 - B5 - G5 - A5 -  B5 - A5 G5 F#5 - D#5 -  E5 - - - . . . . ",
      "E2 E3 E2 E3 E2 E3 E2 E3  D2 D3 D2 D3 D2 D3 D2 D3  C2 C3 C2 C3 C2 C3 C2 C3  B1 B2 B1 B2 B1 B2 B1 B2  "
      "E2 E3 E2 E3 E2 E3 E2 E3  G2 G3 G2 G3 D2 D3 D2 D3  C2 C3 C2 C3 B1 B2 B1 B2  E2 E3 E2 E3 E2 . . . ",
      "o . x . o x x . ", "", "game music: BoB's Quest, out exploring" },
    { "quest-battle", 160, 0,                            /* urgent, A minor: a fight! */
      "A4 A4 C5 A4 E5 A4 D5 C5  A4 A4 C5 A4 F5 E5 D5 C5  G4 G4 B4 G4 D5 G4 C5 B4  G4 G4 B4 G4 E5 D5 C5 B4  "
      "A4 A4 C5 A4 E5 A4 D5 C5  F5 - E5 - D5 - C5 -  B4 - C5 - D5 - E5 -  A5 - - - E5 - . . ",
      "A2 . A2 A3 A2 . A2 A3  A2 . A2 A3 A2 . A2 A3  G2 . G2 G3 G2 . G2 G3  G2 . G2 G3 G2 . G2 G3  "
      "A2 . A2 A3 A2 . A2 A3  F2 . F2 F3 F2 . F2 F3  E2 . E2 E3 E2 . E2 E3  A2 . A2 A3 E2 . . . ",
      "o x o x o x o x ", "", "game music: BoB's Quest, a fight" },
    { "quest-boss", 140, 0,                              /* dark, D minor: a boss fight */
      "D5 - D5 - F5 - D5 -  C#5 - - - A4 - - -  D5 - F5 - A5 - G5 F5  E5 - - - C#5 - - -  "
      "A#4 - D5 - F5 - A#5 -  A5 - G5 - F5 - E5 -  F5 - E5 - D5 - C#5 -  D5 - - - . . . . ",
      "D2 D3 D2 D3 D2 D3 D2 D3  A1 A2 A1 A2 A1 A2 A1 A2  D2 D3 D2 D3 D2 D3 D2 D3  A1 A2 A1 A2 C#2 C#3 C#2 C#3  "
      "A#1 A#2 A#1 A#2 A#1 A#2 A#1 A#2  F2 F3 F2 F3 F2 F3 F2 F3  G2 G3 G2 G3 A1 A2 A1 A2  D2 D3 D2 D3 D2 . . . ",
      "o . x o o . x x ", "", "game music: BoB's Quest, a boss fight" },

    /* ---- more songs for bobmusic (not used by the games) ---- */
    { "drift", 70, 1,                                    /* ambient, C major: floating */
      "E5 - - - - - - -  G5 - - - - - D5 -  C5 - - - - - - -  . . . . B4 - - -  "
      "E5 - - - - - G5 -  A5 - - - - - - -  G5 - - - E5 - D5 -  C5 - - - - - - - ",
      "C3 - - - - - - -  A2 - - - - - - -  F2 - - - - - - -  G2 - - - - - - -  "
      "C3 - - - - - - -  A2 - - - - - - -  F2 - - - - - - -  G2 - - - - - - - ",
      "",
      "E4 - - - G4 - - -  C4 - - - E4 - - -  A3 - - - C4 - - -  B3 - - - D4 - - -  "
      "E4 - - - G4 - - -  C4 - - - E4 - - -  A3 - - - C4 - - -  B3 - - - D4 - - - ",
      "ambient: slow and floating" },
    { "night", 60, 1,                                    /* ambient, A minor: calm, a bit sad */
      "A4 - - - C5 - - -  E5 - - - - - - -  D5 - - - C5 - - -  B4 - - - - - - -  "
      "A4 - - - E5 - - -  G5 - - - - - F5 -  E5 - - - D5 - - -  E5 - - - - - - - ",
      "A2 - - - - - - -  F2 - - - - - - -  D2 - - - - - - -  E2 - - - - - - -  "
      "A2 - - - - - - -  C3 - - - - - - -  D3 - - - - - - -  E2 - - - - - - - ",
      "",
      "C4 - - - E4 - - -  A3 - - - C4 - - -  F3 - - - A3 - - -  G#3 - - - B3 - - -  "
      "C4 - - - E4 - - -  E4 - - - G4 - - -  F3 - - - A3 - - -  G#3 - - - B3 - - - ",
      "ambient: calm, like late at night" },
    { "stars", 80, 1,                                    /* ambient, D major: sparkly notes going up and down */
      "D5 F#5 A5 D6 A5 F#5 . .  B4 D5 F#5 B5 F#5 D5 . .  G4 B4 D5 G5 D5 B4 . .  A4 C#5 E5 A5 E5 C#5 . .  "
      "D5 F#5 A5 D6 A5 F#5 . .  B4 D5 F#5 B5 F#5 D5 . .  G4 B4 D5 G5 D5 B4 . .  A4 C#5 E5 A5 - - - - ",
      "D3 - - - - - - -  B2 - - - - - - -  G2 - - - - - - -  A2 - - - - - - -  "
      "D3 - - - - - - -  B2 - - - - - - -  G2 - - - - - - -  A2 - - - - - - - ",
      "",
      "F#4 - - - - - - -  D4 - - - - - - -  B3 - - - - - - -  C#4 - - - - - - -  "
      "F#4 - - - - - - -  D4 - - - - - - -  B3 - - - - - - -  C#4 - - - - - - - ",
      "ambient: twinkling stars" },
    { "bounce", 132, 0,                                  /* chiptune, G major: happy and jumpy */
      "G5 . G5 . A5 . B5 .  D6 - B5 - G5 - . .  E5 . E5 . F#5 . G5 .  A5 - - - F#5 - D5 -  "
      "G5 . G5 . A5 . B5 .  C6 - B5 - A5 - G5 -  F#5 . A5 . D6 . F#5 .  G5 - - - . . . . ",
      "G2 . D3 . G2 . D3 .  G2 . D3 . G2 . D3 .  C3 . G3 . C3 . G3 .  D3 . A3 . D3 . A3 .  "
      "G2 . D3 . G2 . D3 .  C3 . G3 . C3 . G3 .  D3 . A3 . D3 . A3 .  G2 . D3 . G2 . . . ",
      "o . x . o . x x ", "", "chiptune: happy and bouncy" },
    { "adventure", 140, 0,                               /* chiptune, E minor: off on a quest */
      "E5 - B4 - E5 - G5 -  F#5 - E5 - D5 - B4 -  C5 - - - D5 - E5 -  B4 - - - - - . .  "
      "E5 - B4 - E5 - G5 -  A5 - G5 - F#5 - D5 -  E5 - G5 - F#5 - D#5 -  E5 - - - - - . . ",
      "E2 E3 E2 E3 E2 E3 E2 E3  D2 D3 D2 D3 D2 D3 D2 D3  C2 C3 C2 C3 A2 A3 A2 A3  B2 B3 B2 B3 B2 B3 B2 B3  "
      "E2 E3 E2 E3 E2 E3 E2 E3  D2 D3 D2 D3 D2 D3 D2 D3  C2 C3 C2 C3 B2 B3 B2 B3  E2 E3 E2 E3 E2 . . . ",
      "o . x . o . x . ", "", "chiptune: an adventure" },
    { "chill", 90, 0,                                    /* chiptune, A minor: relaxed */
      "E5 - - D5 C5 - A4 -  . . G4 A4 C5 - - -  D5 - - C5 A4 - G4 -  . . E4 G4 A4 - - -  "
      "E5 - - D5 C5 - A4 -  . . G4 A4 C5 - D5 -  E5 - D5 - C5 - A4 -  A4 - - - . . . . ",
      "A2 . . A2 . . E3 .  F2 . . F2 . . C3 .  D2 . . D2 . . A2 .  E2 . . E2 . . B2 .  "
      "A2 . . A2 . . E3 .  F2 . . F2 . . C3 .  D2 . . D2 . . E2 .  A2 . . . . . . . ",
      "o . x . . o x . ", "", "chiptune: relaxed" },
};
#define SONG_COUNT ((int)(sizeof songs / sizeof songs[0]))

/* "C#4" -> its frequency in Hz (x100, so no decimals are lost). The 12 notes of
   octave 4; each octave up doubles the frequency, each octave down halves it. */
static inline long music_hz100(const char *t) {
    static const long oct4[12] = { 26163, 27718, 29366, 31113, 32963, 34923,   /* C C# D D# E F */
                                   36999, 39200, 41530, 44000, 46616, 49388 }; /* F# G G# A A# B */
    static const char names[] = "C D EF G A B";      /* where each letter is in the 12 */
    const char *at = strchr(names, t[0]);
    if (!at || t[0] == ' ') return 0;
    int semi = at - names, i = 1;
    if (t[i] == '#') { semi++; i++; }
    int octave = t[i] - '0';
    long hz = oct4[semi % 12];
    for (; octave > 4; octave--) hz *= 2;
    for (; octave < 4; octave++) hz /= 2;
    return hz;
}

/* Turn a part (text) into one note per 8th: hz100[s] (0 = silence) and
   start[s] (1 = a new note begins here, 0 = held). Returns how many 8ths. */
static inline int music_part(const char *text, long *hz100, int *start, int max) {
    int n = 0;
    long last = 0;
    char tok[8];
    while (*text && n < max) {
        while (*text == ' ') text++;
        if (!*text) break;
        int len = 0;
        while (*text && *text != ' ' && len < 7) tok[len++] = *text++;
        tok[len] = '\0';
        if (!strcmp(tok, "-")) { hz100[n] = last; start[n] = 0; }
        else if (!strcmp(tok, ".")) { hz100[n] = last = 0; start[n] = 1; }
        else { hz100[n] = last = music_hz100(tok); start[n] = 1; }
        n++;
    }
    return n;
}

/* Make the samples for one round of a song. Returns them (malloc'd), size in *len. */
static inline unsigned char *music_build(const struct song *sg, size_t *len) {
    enum { MAXS = 256 };
    long mel[MAXS], bas[MAXS], pad[MAXS];
    int mst[MAXS], bst[MAXS], pst[MAXS];
    int steps = music_part(sg->melody, mel, mst, MAXS);
    int bsteps = music_part(sg->bass, bas, bst, MAXS);
    int psteps = music_part(sg->pad, pad, pst, MAXS);
    int dlen = strlen(sg->drums);
    int ambient = sg->style == 1;
    size_t per = (size_t)SND_RATE * 60 / sg->bpm / 2;   /* samples in one 8th note */
    *len = per * steps;
    unsigned char *buf = malloc(*len);
    if (!buf) return NULL;
    unsigned long mph = 0, bph = 0, pph = 0;             /* where in its wave each voice is */
    size_t mage = 0, bage = 0, page = 0;                 /* samples since the note began */
    unsigned noise = 777;
    for (int s = 0; s < steps; s++) {
        int b = s % bsteps, pd = psteps ? s % psteps : 0;
        if (mst[s]) mage = 0;
        if (bst[b]) bage = 0;
        if (psteps && pst[pd]) page = 0;
        char drum = dlen ? sg->drums[(s * 2) % dlen] : '.';   /* the drum pattern repeats: "o . x ." */
        int next_held = s + 1 < steps && !mst[s + 1];
        for (size_t k = 0; k < per; k++, mage++, bage++, page++) {
            int v = 0;
            if (ambient && mel[s]) {                     /* ambient melody: triangle, fades in, then slowly out */
                mph += (unsigned long)(mel[s] * 65536 / 100 / SND_RATE);
                int ph = mph & 0xFFFF, tri = ph < 32768 ? ph : 65535 - ph;
                long in = SND_RATE / 5;                  /* 0.2 s to fade in */
                int amp = mage < (size_t)in ? (int)(10 * mage / in) : 10 - (int)((mage - in) * 4 / (SND_RATE * 2 + 1));
                if (amp < 5) amp = 5;
                if (!next_held && k > per * 8 / 10) amp = amp * (int)(per - k) / (int)(per / 5 + 1);   /* fade out */
                v += (tri - 16384) * amp / 16384;
            } else if (mel[s]) {                         /* melody: square wave, fading a bit */
                mph += (unsigned long)(mel[s] * 65536 / 100 / SND_RATE);
                int amp = 8 - (int)(mage * 4 / (SND_RATE / 2 + 1));   /* 8 -> 4 in half a second */
                if (amp < 4) amp = 4;
                if (!next_held && k > per * 9 / 10) amp = 0;          /* a tiny gap between notes */
                v += (mph & 0x8000) ? amp : -amp;
            }
            if (bas[b]) {                                /* bass: triangle wave */
                bph += (unsigned long)(bas[b] * 65536 / 100 / SND_RATE);
                int ph = bph & 0xFFFF;
                int tri = ph < 32768 ? ph : 65535 - ph;  /* 0 .. 32767 .. 0 */
                v += (tri - 16384) * 9 / 16384;
            }
            if (psteps && pad[pd]) {                     /* pad: a soft triangle that fades in slowly */
                pph += (unsigned long)(pad[pd] * 65536 / 100 / SND_RATE);
                int ph = pph & 0xFFFF, tri = ph < 32768 ? ph : 65535 - ph;
                long in = SND_RATE / 2;                  /* half a second to fade in */
                int amp = page < (size_t)in ? (int)(6 * page / in) : 6;
                v += (tri - 16384) * amp / 16384;
            }
            if (drum == 'o' && k < (size_t)SND_RATE / 12) {    /* kick: a low thump going down */
                int f = 120 - (int)(k * 70 / (SND_RATE / 12));
                int ph = (int)((k * f * 2 / SND_RATE) % 2);
                v += (ph ? 9 : -9) * (int)(SND_RATE / 12 - k) / (SND_RATE / 12);
            }
            if (drum == 'x' && k < (size_t)SND_RATE / 40) {    /* hi-hat: a short hiss */
                noise = noise * 1103515245u + 12345u;
                v += (noise >> 16) & 1 ? 4 : -4;
            }
            v = v * 3 / 4;                               /* a bit quieter than the sound effects */
            if (v > 127) v = 127;
            if (v < -128) v = -128;
            buf[s * per + k] = (unsigned char)(128 + v);
        }
    }
    if (ambient) {                                       /* echo: the sound again, softer, 0.3 s later */
        size_t d = SND_RATE * 3 / 10;
        unsigned char *dry = malloc(*len);
        if (dry) {
            memcpy(dry, buf, *len);
            for (size_t i = 0; i < *len; i++) {
                int v = buf[i] - 128 + (dry[(i + *len - d) % *len] - 128) * 2 / 5;   /* (wraps around: the loop stays smooth) */
                buf[i] = (unsigned char)(128 + (v > 127 ? 127 : v < -128 ? -128 : v));
            }
            free(dry);
        }
    }
    return buf;
}

static pid_t music_pid = 0;           /* the helper playing the song, 0 = none */
static const char *music_now = NULL;  /* the song we want (even while it's off/paused) */
static int music_on_now = -1;         /* M: music on/off, -1 = not read yet */

static inline const char *music_file(void) {
    static char path[600];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%s/.local/share/bobos/music", home && *home ? home : "/root");
    return path;
}

static inline int music_is_on(void) {
    if (music_on_now < 0) {
        music_on_now = 1;
        FILE *f = fopen(music_file(), "r");
        if (f) { if (fgetc(f) == '0') music_on_now = 0; fclose(f); }
    }
    return music_on_now;
}

/* stop the song (the helper and its aplay are one "process group": kill them both) */
static inline void music_stop(void) {
    if (music_pid > 0) {
        kill(-music_pid, SIGTERM);
        waitpid(music_pid, NULL, 0);
        music_pid = 0;
    }
}

/* ---------- bobmusic: music in the background, outside the games ----------
   bobmusic keeps "PID NAME" in ~/.local/share/bobos/bobmusic.
   While you play a game, the games "hold" it: they write their PID into
   bobmusic-hold, and the player closes its aplay until the hold is gone
   (a game that crashed doesn't count: its PID isn't running any more).
   bobmusic-keep: the player's PID when m-exit said "keep playing after I leave". */
static inline const char *music_bg_path(const char *file) {
    static char path[3][600];
    static int k = 0;
    k = (k + 1) % 3;
    const char *home = getenv("HOME");
    snprintf(path[k], sizeof path[k], "%s/.local/share/bobos/%s", home && *home ? home : "/root", file);
    return path[k];
}
static inline const char *music_bg_file(void) { return music_bg_path("bobmusic"); }

/* is this process still running? (a finished one that nobody has cleaned up
   yet, a "zombie", counts as gone) */
static inline int music_alive(pid_t pid) {
    if (pid <= 0 || kill(pid, 0) != 0) return 0;
    char path[64], st[512] = "";
    snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 1;
    size_t r = fread(st, 1, sizeof st - 1, f);
    st[r] = '\0';
    fclose(f);
    const char *close_paren = strrchr(st, ')');      /* "PID (name) STATE ..." */
    return !(close_paren && close_paren[1] == ' ' && close_paren[2] == 'Z');
}

/* a number from a file, 0 if there's none */
static inline int music_read_pid(const char *file) {
    int pid = 0;
    FILE *f = fopen(file, "r");
    if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
    return pid;
}

/* the running bobmusic player, or 0. name (if given) gets the song's name. */
static inline pid_t music_bg_pid(char *name, size_t size) {
    int pid = 0;
    char n[64] = "";
    FILE *f = fopen(music_bg_file(), "r");
    if (f) { if (fscanf(f, "%d %63s", &pid, n) < 1) pid = 0; fclose(f); }
    if (name) snprintf(name, size, "%s", n);
    if (pid <= 0 || kill(pid, 0) != 0) return 0;  /* not running any more */
    char path[64], cmd[256] = "";                 /* is it really bobmusic? (PIDs get reused) */
    snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
    f = fopen(path, "r");
    if (f) { size_t r = fread(cmd, 1, sizeof cmd - 1, f); cmd[r] = '\0'; fclose(f); }
    return strstr(cmd, "bobmusic") ? pid : 0;
}

/* is a game holding the background music right now? */
static inline int music_bg_held(void) {
    int pid = music_read_pid(music_bg_path("bobmusic-hold"));
    return pid > 0 && kill(pid, 0) == 0;
}

/* hold = 1: a game starts, the background music goes quiet; 0: it can play again */
static inline void music_bg_hold(int hold) {
    const char *file = music_bg_path("bobmusic-hold");
    if (hold) {
        snd_set_on(snd_is_on());                  /* (makes ~/.local/share/bobos if needed) */
        FILE *f = fopen(file, "w");
        if (f) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
    } else if (music_read_pid(file) == getpid()) {
        unlink(file);                             /* only our own hold */
    }
}

/* Play a song again and again, forever (in a helper process: it never returns).
   watch = a process to keep an eye on: when it's gone, stop (0 = don't watch).
   kind = which volume slider it follows: VOL_GAME (games) or VOL_BG (bobmusic).
   life = another process: when it's gone, stop too (bobmusic: the terminal's
   shell, so leaving it stops the music, unless m-exit said "keep"). 0 = none.
   The background music (VOL_BG) also goes quiet while a game holds it. */
static inline void music_loop(const struct song *sg, pid_t watch, int kind, pid_t life) {
    setpgid(0, 0);                                /* its own group, with its aplay */
    int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
    signal(SIGPIPE, SIG_IGN);                     /* a player that dies: write() just fails */
    size_t len;
    unsigned char *buf = music_build(sg, &len);
    size_t chunk = SND_RATE / 5;                  /* 0.2 s at a time */
    unsigned char *out = malloc(chunk);
    if (!buf || !out) _exit(0);
    while (1) {
        /* start a player (aplay reads the samples from a pipe) */
        int p[2];
        if (pipe(p) != 0) _exit(0);
        pid_t player = fork();
        if (player == 0) {
            dup2(p[0], 0);
            close(p[0]); close(p[1]);
            if (snd_player() == 1)
                execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "U8", "-r", "22050", "-c", "1", (char *)NULL);
            execlp("paplay", "paplay", "--raw", "--format=u8", "--rate=22050", "--channels=1", (char *)NULL);
            _exit(0);
        }
        close(p[0]);
        int broken = 0;
        while (!broken) {                         /* the song, again and again */
            for (size_t at = 0; at < len && !broken; at += chunk) {
                if (life && !music_alive(life) && music_read_pid(music_bg_path("bobmusic-keep")) == getpid())
                    life = 0;                     /* m-exit: keep playing after the shell is gone */
                if ((watch && getppid() != watch) || (life && !music_alive(life))) {
                    kill(0, SIGTERM);             /* the game / the terminal is gone: stop */
                    _exit(0);
                }
                if (kind == VOL_BG && music_bg_held()) { broken = 2; break; }   /* a game is on */
                size_t n = len - at < chunk ? len - at : chunk;
                int vol = vol_of(kind);           /* the sliders, read again every 0.2 s */
                for (size_t i = 0; i < n; i++)    /* make it as loud as the sliders say */
                    out[i] = (unsigned char)(128 + (buf[at + i] - 128) * vol / 100);
                if (write(p[1], out, n) <= 0) broken = 1;
            }
        }
        close(p[1]);
        if (broken == 2) {                        /* a game holds us: close the player completely */
            kill(player, SIGTERM);                /* (a paused player can make other sounds stutter) */
            waitpid(player, NULL, 0);
            while (music_bg_held()) {             /* wait until the games are done */
                if (life && !music_alive(life) && music_read_pid(music_bg_path("bobmusic-keep")) != getpid()) {
                    kill(0, SIGTERM);
                    _exit(0);
                }
                usleep(200000);
            }
            continue;                             /* then a new player, from where we were */
        }
        /* the player stopped (the sound card was busy, the sound server
           restarted...): wait a moment and start a new one, so the music
           doesn't just stay off */
        waitpid(player, NULL, 0);
        sleep(1);
    }
}

static inline const struct song *music_find(const char *name) {
    for (int i = 0; i < SONG_COUNT; i++) if (!strcmp(songs[i].name, name)) return &songs[i];
    return NULL;
}

/* start a song by name (it loops). Same song already playing: nothing changes. */
static inline void music_start(const char *name) {
    if (music_pid > 0 && music_now && !strcmp(music_now, name)) return;
    music_stop();
    music_now = name;
    if (snd_on_now < 0) snd_on_now = snd_is_on();
    if (!snd_on_now || !music_is_on() || !snd_player()) return;
    const struct song *sg = music_find(name);
    if (!sg) return;
    pid_t game = getpid();
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid > 0) { setpgid(pid, pid); music_pid = pid; return; }

    music_loop(sg, game, VOL_GAME, 0);            /* the helper process plays it */
}

/* start the song we wanted again (after a pause) */
static inline void music_resume(void) {
    const char *name = music_now;
    if (!name) return;
    music_now = NULL;
    music_start(name);
}

/* M: music off/on (saved for next time) */
static inline void music_toggle(void) {
    music_on_now = !music_is_on();
    const char *home = getenv("HOME");
    char d[600];
    if (!home || !*home) home = "/root";
    snprintf(d, sizeof d, "%s/.local", home);             mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/.local/share", home);       mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/.local/share/bobos", home); mkdir(d, 0755);
    FILE *f = fopen(music_file(), "w");
    if (f) { fprintf(f, "%d\n", music_on_now); fclose(f); }
    const char *name = music_now;
    if (!music_on_now) music_stop();
    else if (name) { music_now = NULL; music_start(name); }
}
#endif
