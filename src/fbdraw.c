// fbdraw - paints pictures straight onto BoBOS's screen (/dev/fb0), for bobweb.
//
// BoBOS has no desktop: the screen is a "framebuffer", a big block of memory
// where every pixel of the screen is a few bytes. Write a colour there and it
// shows up on the screen at once. bobweb uses this to show web pages with real
// pixels, like a normal browser, instead of coloured letter blocks.
//
// How bobweb talks to it (through a pipe):
//   fbdraw starts and prints the screen size:   "1920 1080\n"
//   then bobweb sends commands, one per line:
//   "f w h bpp x y\n" + the picture's pixels: a picture. Its pixels are still
//      "filtered" the way PNG files keep them (bobweb already unzipped them with
//      Python's zlib, which is fast). fbdraw undoes the PNG filters (section 9
//      of the PNG spec; slow in Python, fast in C) and paints the picture with
//      its top left corner at x, y.
//   "p x y\n": the mouse pointer (BoB's green arrow) now has its tip at x, y
//      (x = -1: hide it). Before drawing it, fbdraw keeps a copy of the pixels
//      under it, and puts them back when the pointer moves away.
//
//   fbdraw -q    only checks that the screen can be drawn on (exit code 0 = yes)
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static struct fb_var_screeninfo v;     // size, colours, ...
static struct fb_fix_screeninfo fix;   // bytes per screen line, memory size
static unsigned char *screen;          // the screen's pixels (mapped into our memory)
static int bytes_pp;                   // bytes per screen pixel (2, 3 or 4)
static int fb;                         // /dev/fb0, kept open

// one colour -> the screen's own pixel format (where red, green and blue go)
static unsigned int pixel(int r, int g, int b)
{
    return ((unsigned int)(r >> (8 - v.red.length)) << v.red.offset) |
           ((unsigned int)(g >> (8 - v.green.length)) << v.green.offset) |
           ((unsigned int)(b >> (8 - v.blue.length)) << v.blue.offset);
}

// ---------- the mouse pointer ----------
// X = black edge, o = BoB green inside, space = see-through
static const char *ARROW[] = {
    "X",
    "XX",
    "XoX",
    "XooX",
    "XoooX",
    "XooooX",
    "XoooooX",
    "XooooooX",
    "XoooooooX",
    "XooooooooX",
    "XoooooXXXXX",
    "XooXooX",
    "XoX XooX",
    "XX  XooX",
    "X    XooX",
    "     XooX",
    "      XX",
};
#define PW 11                           // the arrow's size, in pixels
#define PH ((int)(sizeof ARROW / sizeof ARROW[0]))
static int ptr_x = -1, ptr_y = -1;      // where the arrow's tip is (-1 = hidden)
static int shown_x, shown_y, shown;     // where it is drawn right now
static unsigned char under[PW * PH * 4];   // the pixels it covers

static unsigned char *at(int x, int y)  // the memory of screen pixel x, y
{
    return screen + (size_t)(y + v.yoffset) * fix.line_length + (size_t)(x + v.xoffset) * bytes_pp;
}

static int on_screen(int x, int y)
{
    return x >= 0 && y >= 0 && x < (int)v.xres && y < (int)v.yres;
}

static void pointer_hide(void)          // put back what was under the arrow
{
    if (!shown)
        return;
    for (int j = 0; j < PH; j++)
        for (int i = 0; i < PW; i++)
            if (on_screen(shown_x + i, shown_y + j))
                memcpy(at(shown_x + i, shown_y + j), under + (j * PW + i) * 4, bytes_pp);
    shown = 0;
}

static void pointer_show(void)          // keep what's under it, then draw the arrow
{
    if (ptr_x < 0)
        return;
    shown_x = ptr_x;
    shown_y = ptr_y;
    unsigned int edge = pixel(0, 0, 0), inside = pixel(0x33, 0xdd, 0x55);
    for (int j = 0; j < PH; j++)
        for (int i = 0; i < PW; i++) {
            if (!on_screen(shown_x + i, shown_y + j))
                continue;
            unsigned char *p = at(shown_x + i, shown_y + j);
            memcpy(under + (j * PW + i) * 4, p, bytes_pp);
            char c = i < (int)strlen(ARROW[j]) ? ARROW[j][i] : ' ';
            if (c == 'X')
                memcpy(p, &edge, bytes_pp);
            else if (c == 'o')
                memcpy(p, &inside, bytes_pp);
        }
    shown = 1;
}

// PNG's "Paeth" guess: whichever of left, up, up-left is closest to left+up-upleft
static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc)
        return a;
    return pb <= pc ? b : c;
}

static int open_screen(void)
{
    fb = open("/dev/fb0", O_RDWR);
    if (fb < 0)
        return 0;
    if (ioctl(fb, FBIOGET_VSCREENINFO, &v) || ioctl(fb, FBIOGET_FSCREENINFO, &fix))
        return 0;
    bytes_pp = v.bits_per_pixel / 8;
    if (bytes_pp < 2 || bytes_pp > 4)       // (very old 8-colour modes: not supported)
        return 0;
    screen = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    return screen != MAP_FAILED;
}

int main(int argc, char **argv)
{
    if (!open_screen()) {
        fprintf(stderr, "fbdraw: can't draw on /dev/fb0\n");
        return 1;
    }
    if (argc > 1 && strcmp(argv[1], "-q") == 0)
        return 0;
    printf("%u %u\n", v.xres, v.yres);
    fflush(stdout);

    unsigned char *raw = NULL, *prev = NULL, *line = NULL, *out = NULL;
    size_t raw_size = 0;
    int w, h, bpp, x0, y0;
    char cmd[2];
    while (scanf("%1s", cmd) == 1) {
        if (cmd[0] == 'p') {                // the pointer moved
            if (scanf("%d %d", &ptr_x, &ptr_y) != 2)
                return 1;
            ioctl(fb, FBIOGET_VSCREENINFO, &v);
            pointer_hide();
            pointer_show();
            continue;
        }
        if (cmd[0] != 'f' || scanf("%d %d %d %d %d", &w, &h, &bpp, &x0, &y0) != 5)
            return 1;
        getchar();                          // the "\n" after the numbers
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || (bpp != 3 && bpp != 4))
            return 1;
        size_t stride = (size_t)w * bpp;
        size_t need = (stride + 1) * h;     // each line: 1 filter byte + its pixels
        if (need > raw_size) {
            raw = realloc(raw, need);
            prev = realloc(prev, stride);
            line = realloc(line, stride);
            out = realloc(out, (size_t)w * 4);
            if (!raw || !prev || !line || !out)
                return 1;
            raw_size = need;
        }
        if (fread(raw, 1, need, stdin) != need)
            return 0;                       // bobweb closed the pipe: done
        // the text screen can move where it starts in the memory (when it
        // scrolls), so ask again where the visible part is now
        ioctl(fb, FBIOGET_VSCREENINFO, &v);
        pointer_hide();                     // (the picture goes under the arrow)
        memset(prev, 0, stride);
        for (int y = 0; y < h; y++) {
            unsigned char *in = raw + y * (stride + 1);
            int f = in[0];
            in++;
            for (size_t i = 0; i < stride; i++) {          // undo the filter
                int a = i >= (size_t)bpp ? line[i - bpp] : 0;    // left
                int b = prev[i];                                  // up
                int c = i >= (size_t)bpp ? prev[i - bpp] : 0;    // up-left
                int guess = f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : f == 4 ? paeth(a, b, c) : 0;
                line[i] = (unsigned char)(in[i] + guess);
            }
            memcpy(prev, line, stride);
            // paint this line, only the part that's on the screen
            int sy = y0 + y;
            if (sy < 0 || sy >= (int)v.yres)
                continue;
            int first = x0 < 0 ? -x0 : 0;
            int last = w;
            if (x0 + last > (int)v.xres)
                last = (int)v.xres - x0;
            if (first >= last)
                continue;
            unsigned char *o = out;
            for (int x = first; x < last; x++) {
                unsigned char *p = line + x * bpp;
                unsigned int px = pixel(p[0], p[1], p[2]);
                memcpy(o, &px, bytes_pp);   // (little-endian: the low bytes first)
                o += bytes_pp;
            }
            size_t off = (size_t)(sy + v.yoffset) * fix.line_length +
                         (size_t)(x0 + first + v.xoffset) * bytes_pp;
            if (off + (o - out) <= fix.smem_len)
                memcpy(screen + off, out, o - out);
        }
        pointer_show();
    }
    return 0;
}
