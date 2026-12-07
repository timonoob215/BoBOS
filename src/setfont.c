/* setfont - load a console font (.psf, unpacked) into the Linux kernel.
 *
 *   setfont < font.psf          (the "font" command uses this for you)
 *
 * The Linux text screen draws each character from a font kept inside the
 * kernel. A .psf file holds that font in two parts:
 *   1. the glyphs: a small black-and-white picture for each character,
 *      one bit per pixel, row by row
 *   2. a table: which Unicode character(s) each glyph shows
 *      (glyph 65 is "A", glyph 223 is both "ß" and ...)
 * We send part 1 with the KDFONTOP ioctl, and part 2 with PIO_UNIMAP.
 * (An ioctl is a special request to a device: here the console.)
 *
 * There are two .psf versions:
 *   PSF1: 4-byte header, 8 pixels wide, 256 or 512 glyphs,
 *         table = 16-bit numbers, 0xFFFF ends each glyph's list
 *   PSF2: 32-byte header, any width, any count,
 *         table = UTF-8 text, 0xFF ends each glyph's list
 * In both, a "sequence" marker (0xFFFE / 0xFE) starts combined characters
 * (like "e" + accent): we skip those.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAX_INPUT (4 * 1024 * 1024)
#define MAX_PAIRS 65536

static struct unipair pairs[MAX_PAIRS];
static int npairs;

static void add_pair(unsigned unicode, unsigned glyph) {
    if (npairs < MAX_PAIRS && unicode <= 0xFFFF) {   /* the kernel table is 16-bit */
        pairs[npairs].unicode = unicode;
        pairs[npairs].fontpos = glyph;
        npairs++;
    }
}

/* Decode one UTF-8 character at p (stop before end). Returns its length. */
static int utf8(const unsigned char *p, const unsigned char *end, unsigned *cp) {
    int n = p[0] < 0x80 ? 1 : p[0] < 0xE0 ? 2 : p[0] < 0xF0 ? 3 : 4;
    if (p + n > end) return 0;
    *cp = n == 1 ? p[0] : p[0] & (0x7F >> n);
    for (int i = 1; i < n; i++) *cp = (*cp << 6) | (p[i] & 0x3F);
    return n;
}

int main(void) {
    unsigned char *buf = malloc(MAX_INPUT);
    size_t len = 0;
    ssize_t r;
    while (len < MAX_INPUT && (r = read(0, buf + len, MAX_INPUT - len)) > 0)
        len += r;
    if (len < 4) { fprintf(stderr, "setfont: give me a .psf file on stdin\n"); return 1; }

    unsigned width, height, count, glyph_bytes, has_table;
    unsigned char *glyphs, *table, *end = buf + len;

    if (buf[0] == 0x36 && buf[1] == 0x04) {                 /* PSF1 */
        width = 8;
        height = buf[3];
        count = (buf[2] & 1) ? 512 : 256;
        has_table = buf[2] & 6;
        glyph_bytes = height;
        glyphs = buf + 4;
    } else if (len >= 32 && buf[0] == 0x72 && buf[1] == 0xB5 &&
               buf[2] == 0x4A && buf[3] == 0x86) {           /* PSF2 */
        uint32_t h[8];
        memcpy(h, buf, 32);          /* magic, version, header size, flags, */
        has_table = h[3] & 1;        /* count, bytes per glyph, height, width */
        count = h[4];
        glyph_bytes = h[5];
        height = h[6];
        width = h[7];
        glyphs = buf + h[2];
    } else {
        fprintf(stderr, "setfont: not a .psf font\n");
        return 1;
    }
    table = glyphs + (size_t)count * glyph_bytes;
    if (table > end || height > 128 || width > 64 || count > 512) {
        fprintf(stderr, "setfont: font too big or broken (%ux%u, %u glyphs)\n", width, height, count);
        return 1;
    }

    /* Up to 32 rows: the kernel wants every glyph 32 rows tall, so copy each
       one and pad with empty rows. Taller (big letters, see "font terminal"):
       the newer way, KD_FONT_OP_SET_TALL, takes them exactly as tall as they
       are. A row is (width+7)/8 bytes (8 pixels per byte). */
    unsigned pitch = (width + 7) / 8;
    unsigned rows = height > 32 ? height : 32;
    unsigned char *kfont = calloc(count, rows * pitch);
    for (unsigned g = 0; g < count; g++)
        memcpy(kfont + g * rows * pitch, glyphs + g * glyph_bytes, height * pitch);

    /* our terminal; at start (src/init, no terminal yet) the screen shown now.
       Inside tmux (BoBOS's shell on a real screen) our terminal is tmux's
       pretend one, not the screen: then also the screen shown now. */
    int fd = open("/dev/tty", O_RDWR);
    char kb;
    if (fd >= 0 && ioctl(fd, KDGKBTYPE, &kb) < 0) {   /* not a real screen */
        close(fd);
        fd = -1;
    }
    if (fd < 0)
        fd = open("/dev/tty0", O_RDWR);
    if (fd < 0) { perror("setfont: /dev/tty"); return 1; }

    struct console_font_op op = {
        .op = height > 32 ? KD_FONT_OP_SET_TALL : KD_FONT_OP_SET, .flags = 0,
        .width = width, .height = height, .charcount = count, .data = kfont,
    };
    if (ioctl(fd, KDFONTOP, &op) < 0) {
        if (errno == EINVAL)
            fprintf(stderr, "setfont: this screen can't use a %ux%u font "
                            "(old text mode only does 8 wide; Linux before 6.2 only up to 32 tall)\n",
                    width, height);
        else
            perror("setfont: KDFONTOP");
        return 1;
    }

    /* The Unicode table */
    if (has_table) {
        unsigned char *p = table;
        for (unsigned g = 0; g < count && p < end; g++) {
            int in_sequence = 0;
            if (buf[0] == 0x36) {                     /* PSF1: 16-bit numbers */
                for (; p + 1 < end; p += 2) {
                    unsigned v = p[0] | p[1] << 8;
                    if (v == 0xFFFF) { p += 2; break; }
                    if (v == 0xFFFE) in_sequence = 1;
                    else if (!in_sequence) add_pair(v, g);
                }
            } else {                                  /* PSF2: UTF-8 */
                while (p < end) {
                    if (*p == 0xFF) { p++; break; }
                    if (*p == 0xFE) { in_sequence = 1; p++; continue; }
                    unsigned cp;
                    int n = utf8(p, end, &cp);
                    if (!n) { p = end; break; }
                    if (!in_sequence) add_pair(cp, g);
                    p += n;
                }
            }
        }
        struct unimapinit clear = {0, 0, 0};
        struct unimapdesc map = { .entry_ct = npairs, .entries = pairs };
        if (ioctl(fd, PIO_UNIMAPCLR, &clear) < 0 || ioctl(fd, PIO_UNIMAP, &map) < 0)
            perror("setfont: Unicode table");
    }
    close(fd);
    return 0;
}
