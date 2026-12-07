#include <stdio.h>
#include <string.h>
#include "face.h"

/* bob          -> happy BoB
   bob sad      -> pick a mood by name (happy, sad, angry-happy, angry-sad) */
int main(int argc, char **argv) {
    enum face_mood mood = FACE_HAPPY;

    if (argc > 1) {
        int found = 0;
        for (int i = 0; i < FACE_COUNT; i++) {
            if (strcmp(argv[1], face_names[i]) == 0) {
                mood = i;
                found = 1;
            }
        }
        if (!found) {
            printf("usage: bob [");
            for (int i = 0; i < FACE_COUNT; i++)
                printf("%s%s", face_names[i], i + 1 < FACE_COUNT ? "|" : "]\n");
            return 1;
        }
    }

    print_mood_with_text(mood, NULL, 0, 0);
    return 0;
}
