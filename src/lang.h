/* lang.h: guess a script's language from what's INSIDE it, not its name.
   Used by edit (for colors) and run (to know how to run it).

   1. The first line can say it directly, like Linux does: a "shebang"
        #!/bin/python3   #!/usr/bin/env python3   #!/bin/sh   #!/bin/bash
   2. If not, we look for typical signs of each language and give points:
        C:      #include, #define, int main(, lines ending in ; or {
        Python: def name(...):, import x, lines ending in :, print(, self.
        shell:  fi, done, esac, then, $(, ${, echo, [ ... ]
      The language with the most points wins.
   3. Only if nothing is found (like a new, empty file): the file ending.

   lang_guess(text, len, filename) returns LANG_C, LANG_SH, LANG_PY or LANG_NONE. */
#ifndef LANG_H
#define LANG_H

#include <string.h>

enum { LANG_NONE, LANG_C, LANG_SH, LANG_PY };

#ifdef __GNUC__
#define LANG_UNUSED __attribute__((unused))
#else
#define LANG_UNUSED
#endif

/* does the line (len characters) start with word (after spaces)? */
static int lang_starts(const char *s, int len, const char *word) {
    while (len > 0 && (*s == ' ' || *s == '\t')) { s++; len--; }
    int wl = strlen(word);
    return len >= wl && strncmp(s, word, wl) == 0;
}

/* does word appear anywhere in the line? */
static int lang_has(const char *s, int len, const char *word) {
    int wl = strlen(word);
    for (int i = 0; i + wl <= len; i++)
        if (strncmp(s + i, word, wl) == 0) return 1;
    return 0;
}

/* last character of the line that isn't a space */
static char lang_last(const char *s, int len) {
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r')) len--;
    return len > 0 ? s[len - 1] : 0;
}

LANG_UNUSED static int lang_guess(const char *text, int len, const char *filename) {
    /* 1. the shebang line */
    if (len > 2 && text[0] == '#' && text[1] == '!') {
        int l = 0;
        while (l < len && text[l] != '\n') l++;
        if (lang_has(text, l, "python")) return LANG_PY;
        if (lang_has(text, l, "sh")) return LANG_SH;    /* sh, bash, dash, zsh, bobsh */
        if (lang_has(text, l, "tcc")) return LANG_C;    /* #!/usr/bin/tcc -run */
    }

    /* 2. points for typical signs, line by line */
    int c = 0, sh = 0, py = 0;
    for (int i = 0; i < len;) {
        int l = 0;
        while (i + l < len && text[i + l] != '\n') l++;
        const char *s = text + i;
        char last = lang_last(s, l);

        if (lang_starts(s, l, "#include") || lang_starts(s, l, "#define")) c += 3;
        if (lang_has(s, l, "int main(") || lang_has(s, l, "printf(")) c += 2;
        if (last == ';' || last == '{') c += 1;

        if (lang_starts(s, l, "def ") && last == ':') py += 3;
        if (lang_starts(s, l, "import ") || (lang_starts(s, l, "from ") && lang_has(s, l, " import "))) py += 3;
        if (last == ':' && (lang_starts(s, l, "if ") || lang_starts(s, l, "for ") ||
                            lang_starts(s, l, "while ") || lang_starts(s, l, "else") ||
                            lang_starts(s, l, "class "))) py += 2;
        if (lang_has(s, l, "print(") || lang_has(s, l, "self.")) py += 1;

        if (lang_starts(s, l, "fi") || lang_starts(s, l, "done") || lang_starts(s, l, "esac")) sh += 3;
        if (lang_has(s, l, "; then") || lang_has(s, l, "; do") || lang_starts(s, l, "then")) sh += 3;
        if (lang_has(s, l, "$(") || lang_has(s, l, "${")) sh += 2;
        if (lang_starts(s, l, "echo ") || lang_starts(s, l, "export ") ||
            lang_starts(s, l, "[ ") || lang_has(s, l, " && ")) sh += 1;

        i += l + 1;
    }
    if (c > 0 && c >= py && c >= sh) return LANG_C;
    if (py > 0 && py >= sh) return LANG_PY;
    if (sh > 0) return LANG_SH;

    /* 3. the file ending */
    const char *dot = filename ? strrchr(filename, '.') : NULL;
    if (dot) {
        if (!strcmp(dot, ".c") || !strcmp(dot, ".h")) return LANG_C;
        if (!strcmp(dot, ".py")) return LANG_PY;
        if (!strcmp(dot, ".sh")) return LANG_SH;
    }
    return LANG_NONE;
}

#endif
