#include <stdio.h>
#include "face.h"

/* bobf: show all of BoB's faces, one after another, each with its name. */
int main(void) {
    for (int i = 0; i < FACE_COUNT; i++) {
        char label[64];
        snprintf(label, sizeof label, "\033[1;32m%s\033[0m  (bob %s)", face_names[i], face_names[i]);
        const char *text[1] = { label };
        print_mood_with_text(i, text, 1, 7);   /* name beside the middle of the face */
        printf("\n");
    }
    return 0;
}
