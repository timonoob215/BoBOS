/* bobvolume - how loud BoB is: 4 sliders.
 *
 *   ALL SOUND          everything at once
 *   GAME MUSIC         the songs in the games
 *   BACKGROUND MUSIC   bobmusic's songs (ambient and the others)
 *   SOUND EFFECTS      beeps, jingles and BoB's voice
 *
 *   up/down   pick a slider        left/right   quieter / louder (10 %)
 *   0-9       0 % .. 90 %, and + = 100 %      the mouse: click on a slider
 *   ENTER/Q   done
 *
 * The sliders are saved in ~/.local/share/bobos/volume. Music that's playing
 * (bobmusic, a game) follows them right away: it reads them every 0.2 s.
 * While you're on a music slider you hear a bit of that music. */
#include "bobui.h"
#include "music.h"

static const char *const label[VOL_COUNT] = { "ALL SOUND", "GAME MUSIC", "BACKGROUND MUSIC", "SOUND EFFECTS" };
static const char *const about[VOL_COUNT] = {
    "This one turns everything up or down at once.",
    "The songs in the games. Listen: a bit of the games menu song!",
    "bobmusic's songs: the ambient ones and the others.",
    "Beeps, jingles, and my voice when I talk!" };

#define BAR 20                                   /* a slider is 20 blocks: 5 % each */
#define ROW0 5                                   /* the first slider's row */

/* ---------- a bit of music while you're on a music slider ---------- */
static pid_t preview = 0;
static int preview_kind = -1;

static void preview_stop(void) {
    if (preview > 0) { kill(-preview, SIGTERM); waitpid(preview, NULL, 0); }
    preview = 0;
    if (preview_kind == VOL_GAME) music_bg_hold(0);   /* bobmusic can go on again */
    preview_kind = -1;
}

static void preview_for(int sel) {
    int kind = sel == VOL_GAME ? VOL_GAME : sel == VOL_BG ? VOL_BG : -1;
    if (kind == preview_kind) return;
    preview_stop();
    if (kind < 0) return;
    if (kind == VOL_BG && music_bg_pid(NULL, 0)) {    /* bobmusic is already playing: hear that */
        preview_kind = kind;
        return;
    }
    if (kind == VOL_GAME) music_bg_hold(1);           /* pause bobmusic while the game song plays */
    if (!snd_is_on() || !snd_player()) { preview_kind = kind; return; }
    pid_t me = getpid();
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) music_loop(music_find(kind == VOL_GAME ? "menu" : "drift"), me, kind, 0);
    if (pid > 0) { setpgid(pid, pid); preview = pid; }
    preview_kind = kind;
}

/* ---------- drawing ---------- */
static void draw(int sel, int cols) {
    printf("\033[0m\033[2J");
    ui_titlebar(cols, "volume", "how loud BoB is");
    ui_put(3, 3, 90, "↑↓ pick   left/right quieter, louder   0-9, + set it   click   Q done");
    for (int i = 0; i < VOL_COUNT; i++) {
        int row = ROW0 + i * 3, v = vol_now[i];
        ui_at(row, 3);
        printf("%s\033[%sm%-17s\033[0m ", i == sel ? "\033[1;92m»\033[0m " : "  ",
               i == sel ? "1;97" : "37", label[i]);
        int full = v * BAR / 100;
        printf("\033[%dm", i == sel ? 92 : 32);       /* the slider: ██ = on, ░░ = off */
        for (int b = 0; b < BAR; b++) printf("%s", b < full ? "█" : "░");
        printf("\033[0m \033[1;%dm%3d %%\033[0m", v ? 97 : 91, v);
        if (i != VOL_ALL && vol_now[VOL_ALL] < 100)    /* what you really hear */
            printf("  \033[90m(you hear %d %%)\033[0m", vol_of(i));
        if (i == VOL_ALL) ui_put(row + 1, 7, 90, "────────────────────────────────────────");
    }
    int m = sel == VOL_ALL && vol_now[VOL_ALL] == 0 ? UI_SAD : vol_now[sel] >= 90 ? UI_SMUG : UI_HAPPY;
    ui_bob(16, 4, m);                                 /* rows 16-23 */
    ui_bubble(17, 23, 44, 2, vol_now[sel] == 0 ? "Shhh... this one is silent now." : about[sel]);
    if (!snd_player()) ui_put(4, 3, 33, "(no sound player here: the sliders are saved, but you won't hear them)");
}

static void set(int sel, int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v == vol_now[sel]) return;
    vol_now[sel] = v;
    vol_save();
    if (sel == VOL_ALL || sel == VOL_FX) snd("move");   /* hear how loud the effects are now */
}

int main(void) {
    vol_load();
    ui_start(1);                                       /* with the mouse */
    int sel = 0;
    while (1) {
        int rows, cols;
        ui_size(&rows, &cols);
        preview_for(sel);
        draw(sel, cols);
        int k = ui_key(-1);
        if (k == 'q' || k == 'Q' || k == 27 || k == '\r' || k == '\n' || k == 3) break;
        if (ui_up(k) && sel > 0) sel--;
        if (ui_down(k) && sel < VOL_COUNT - 1) sel++;
        if (ui_left(k)) set(sel, (vol_now[sel] + 9) / 10 * 10 - 10);    /* down to the next 10 */
        if (ui_right(k)) set(sel, vol_now[sel] / 10 * 10 + 10);         /* up to the next 10 */
        if (k >= '0' && k <= '9') set(sel, (k - '0') * 10);
        if (k == '+' || k == '=') set(sel, 100);
        if (ui_wheel(k)) {                              /* the wheel: louder / quieter */
            for (int i = 0; i < VOL_COUNT; i++)         /* (the slider under the mouse) */
                if (ui_mouse_y == ROW0 + i * 3) sel = i;
            set(sel, vol_now[sel] - ui_wheel(k) * 5);
        }
        if (ui_click(k)) {                              /* a click on a slider: set it there */
            for (int i = 0; i < VOL_COUNT; i++) {
                int row = ROW0 + i * 3, col0 = 3 + 2 + 18;  /* where the blocks start */
                if (ui_mouse_y != row) continue;
                sel = i;
                if (ui_mouse_x >= col0 && ui_mouse_x < col0 + BAR)
                    set(i, (ui_mouse_x - col0 + 1) * 100 / BAR);
                else if (ui_mouse_x >= col0 + BAR && ui_mouse_x < col0 + BAR + 6)
                    set(i, 100);
            }
        }
    }
    preview_stop();
    ui_end();
    printf("Volume: all %d %%, game music %d %%, background music %d %%, effects %d %%\n",
           vol_now[VOL_ALL], vol_now[VOL_GAME], vol_now[VOL_BG], vol_now[VOL_FX]);
    return 0;
}
