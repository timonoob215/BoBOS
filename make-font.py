#!/usr/bin/env python3
# make-font.py - make BoBOS's screen font from YOUR Mint terminal's font.
# run.sh runs it (once; again when you change your terminal's font).
#
# On a real PC (the USB stick, or installed), Linux draws the letters itself
# with a "console font": a small picture of every character (.psf file).
# Your terminal uses a normal font (.ttf, made of curves). So we:
#   1. ask your Mint which font the terminal uses (and its colours), with
#      gsettings (the same settings Edit > Preferences changes)
#   2. find that font's file with fc-match
#   3. draw every character BoBOS needs with it (Python's PIL), in 3 sizes,
#      and keep each pixel that's at least about half dark: 1-bit pictures
#   4. write them as PSF2 files in rootfs/usr/share/consolefonts:
#        BoBOS-Terminal16.psf.gz, ...24..., ...32... (the letter's height in pixels)
#      plus BoBOS-Terminal.txt (the font's name), BoBOS-Terminal.colors
#      (your terminal's 16 colours and background), used by "font" in BoBOS,
#      and BoBOS-Terminal.size (a new terminal window's size, for screensize).
# Block and line characters (▀ ▄ █ ░ ─ │ ┌ ...) and BoB's shapes are drawn
# by us, pixel-exact, so BoB and boxes join up perfectly.
#
#   python3 make-font.py               your terminal's font
#   FONT="Ubuntu Mono" python3 make-font.py    another font
import gzip
import os
import re
import struct
import subprocess
import sys

OUT = sys.argv[1] if len(sys.argv) > 1 else "rootfs/usr/share/consolefonts"
# letter heights to make (pixels). The big ones are for "font terminal": 80 x 24
# letters filling a real screen, like a new Mint terminal window (1080 / 24 = 45)
HEIGHTS = [16, 24, 28, 30, 32, 36, 40, 45, 50, 56, 60, 64]   # (30: 1280 x 800, 32: 1366 x 768)
# Your terminal's look when it uses the theme's colours (from your screenshot:
# Mint's dark theme): the background, and Mint Terminal's normal 16 colours ("Tango")
THEME_BG = "#222226"
TANGO = ["#2e3436", "#cc0000", "#4e9a06", "#c4a000", "#3465a4", "#75507b", "#06989a", "#d3d7cf",
         "#555753", "#ef2929", "#8ae234", "#fce94f", "#729fcf", "#ad7fa8", "#34e2e2", "#eeeeec"]


def gget(schema, key, path=None):
    """read one setting with gsettings ("" if there's none)"""
    where = schema + (":" + path if path else "")
    try:
        r = subprocess.run(["gsettings", "get", where, key], capture_output=True, text=True, timeout=5)
        return r.stdout.strip() if r.returncode == 0 else ""
    except (OSError, subprocess.TimeoutExpired):
        return ""


def terminal_size():
    """the size a new terminal window opens at (columns, rows): Mint Terminal's
    setting (Edit > Preferences > the profile > "Initial terminal size")"""
    cols, rows = 80, 24
    uid = gget("org.gnome.Terminal.ProfilesList", "default").strip("'")
    if uid:
        path = "/org/gnome/terminal/legacy/profiles:/:%s/" % uid
        c = gget("org.gnome.Terminal.Legacy.Profile", "default-size-columns", path)
        r = gget("org.gnome.Terminal.Legacy.Profile", "default-size-rows", path)
        if c.isdigit() and r.isdigit():
            cols, rows = int(c), int(r)
    return cols, rows


def terminal_settings():
    """(font name like "Monospace 10", background "#rrggbb", 16 colours)"""
    font, bg, palette = "", THEME_BG, TANGO
    # Mint's Terminal (gnome-terminal): its default profile
    uid = gget("org.gnome.Terminal.ProfilesList", "default").strip("'")
    if uid:
        path = "/org/gnome/terminal/legacy/profiles:/:%s/" % uid
        prof = "org.gnome.Terminal.Legacy.Profile"
        if gget(prof, "use-system-font", path) == "false":
            font = gget(prof, "font", path).strip("'")
        if gget(prof, "use-theme-colors", path) == "false":
            bg = gget(prof, "background-color", path).strip("'") or bg
        found = re.findall(r"#[0-9a-fA-F]{6}|rgb\(\d+,\d+,\d+\)", gget(prof, "palette", path))
        if len(found) >= 16:
            palette = found[:16]
    # xfce4-terminal keeps its font in a file
    rc = os.path.expanduser("~/.config/xfce4/terminal/terminalrc")
    if not font and os.path.exists(rc):
        m = re.search(r"^FontName=(.+)$", open(rc).read(), re.M)
        if m:
            font = m.group(1).strip()
    # "use the system font": the desktop's monospace font
    if not font:
        font = gget("org.gnome.desktop.interface", "monospace-font-name").strip("'")
    return font or "Monospace 10", bg, palette


def to_hex(c):
    m = re.match(r"rgb\((\d+),(\d+),(\d+)\)", c.replace(" ", ""))
    return "#%02x%02x%02x" % tuple(map(int, m.groups())) if m else c.lower()


def font_file(name):
    """"DejaVu Sans Mono 10" -> /usr/share/fonts/.../DejaVuSansMono.ttf (with fc-match)"""
    family = re.sub(r"\s+\d+(\.\d+)?$", "", name)          # drop the size at the end
    r = subprocess.run(["fc-match", "-f", "%{family[0]}\n%{file}", family + ":spacing=mono"],
                       capture_output=True, text=True)
    real, _, path = r.stdout.partition("\n")    # "Monospace" is a nickname: the real name
    return real or family, path.strip()


# ---------- the characters BoBOS needs (at most 512: the screen's limit) ----------
def wanted():
    chars = [chr(c) for c in range(0x20, 0x7f)]                  # ASCII
    chars += [chr(c) for c in range(0xa0, 0x100)]                # ñ á é ¿ ¡ ° ...
    chars += [chr(c) for c in range(0x2500, 0x25a0)]             # lines and blocks
    chars += list("←↑→↓↔↕♥♦♠♣☼▲▼►◄■□▪●○◆◇★☆♪✓✗⟳•…‘’“”–—€™")
    chars += [chr(c) for c in range(0x1fb00, 0x1fb3c)]           # 2x3 blocks (bobweb)
    chars.append("�")                                       # "unknown character"
    seen, out = set(), []
    for c in chars:
        if c not in seen:
            seen.add(c)
            out.append(c)
    return out[:512]


# The order of the characters in the font: the first 256 like a standard PC font
# ("CP437", the order Linux's own font uses). Linux fills empty places on the
# screen with picture number 32, and text already on the screen keeps its
# picture numbers when the font changes: in this order both stay right.
CP437_LOW = "\0☺☻♥♦♣♠•◘○◙♂♀♪♫☼►◄↕‼¶§▬↨↑↓→←∟↔▲▼"      # what 0-31 show in CP437


def layout():
    first = [CP437_LOW[i] if i < 32 else bytes([i]).decode("cp437") for i in range(256)]
    first[127] = "⌂"
    placed = set(first)
    rest = [c for c in wanted() if c not in placed]
    return (first + rest)[:512]


# ---------- shapes we draw ourselves, pixel-exact ----------
def block_pixels(ch, w, h):
    """block characters as a function (x, y) -> on, or None if it isn't one"""
    c = ord(ch)
    if 0x2580 <= c <= 0x259f:
        half_w, half_h = w // 2, h // 2
        if c == 0x2580: return lambda x, y: y < half_h                     # ▀
        if 0x2581 <= c <= 0x2588:                                           # ▁..█ (eighths from the bottom)
            n = c - 0x2580
            return lambda x, y: y >= h - (h * n + 4) // 8
        if 0x2589 <= c <= 0x258f:                                           # ▉..▏ (eighths from the left)
            n = 0x2590 - c
            return lambda x, y: x < (w * n + 4) // 8
        if c == 0x2590: return lambda x, y: x >= half_w                    # ▐
        if c in (0x2591, 0x2592, 0x2593):                                   # ░ ▒ ▓ (dots)
            level = c - 0x2590
            pat = {1: lambda x, y: (x % 4 == 0 and y % 2 == 0) or (x % 4 == 2 and y % 2 == 1),
                   2: lambda x, y: (x + y) % 2 == 0,
                   3: lambda x, y: not ((x % 4 == 0 and y % 2 == 0) or (x % 4 == 2 and y % 2 == 1))}
            return pat[level]
        if c == 0x2594: return lambda x, y: y < (h + 4) // 8                 # ▔
        if c == 0x2595: return lambda x, y: x >= w - (w + 4) // 8           # ▕
        quads = {0x2596: 4, 0x2597: 8, 0x2598: 1, 0x2599: 1 | 4 | 8, 0x259a: 1 | 8,
                 0x259b: 1 | 2 | 4, 0x259c: 1 | 2 | 8, 0x259d: 2, 0x259e: 2 | 4, 0x259f: 2 | 4 | 8}
        if c in quads:                                                      # ▖ ▗ ▘ ▙ ... (quarters)
            m = quads[c]
            return lambda x, y: bool(m & (1 << ((x >= half_w) + 2 * (y >= half_h))))
    if 0x1fb00 <= c <= 0x1fb3b:                                             # 🬀.. (sixths)
        mask = c - 0x1fb00 + 1                                              # 1..60, but Unicode
        if mask >= 21:                                                      # skipped 21 (= ▌)
            mask += 1
        if mask >= 42:                                                      # and 42 (= ▐)
            mask += 1
        return lambda x, y: bool(mask & (1 << ((x >= w // 2) + 2 * min(y * 3 // h, 2))))
    return None


# box lines: char -> (up, down, left, right), 1 = thin, 2 = thick, 3 = double
LINES = {}
def _add(chars, arms):
    for ch, a in zip(chars, arms):
        LINES[ch] = a
_add("─│┌┐└┘├┤┬┴┼", [(0,0,1,1),(1,1,0,0),(0,1,0,1),(0,1,1,0),(1,0,0,1),(1,0,1,0),
                     (1,1,0,1),(1,1,1,0),(0,1,1,1),(1,0,1,1),(1,1,1,1)])
_add("━┃┏┓┗┛┣┫┳┻╋", [(0,0,2,2),(2,2,0,0),(0,2,0,2),(0,2,2,0),(2,0,0,2),(2,0,2,0),
                     (2,2,0,2),(2,2,2,0),(0,2,2,2),(2,0,2,2),(2,2,2,2)])
_add("═║╔╗╚╝╠╣╦╩╬", [(0,0,3,3),(3,3,0,0),(0,3,0,3),(0,3,3,0),(3,0,0,3),(3,0,3,0),
                     (3,3,0,3),(3,3,3,0),(0,3,3,3),(3,0,3,3),(3,3,3,3)])
_add("╭╮╯╰", [(0,1,0,1),(0,1,1,0),(1,0,1,0),(1,0,0,1)])               # round corners: as corners


def line_pixels(ch, w, h):
    if ch not in LINES:
        return None
    up, down, left, right = LINES[ch]
    t = max(1, w // 8)                          # a thin line's thickness
    cx, cy = (w - t) // 2, (h - t) // 2         # the middle
    on = set()

    def bar(x0, x1, y0, y1):
        for y in range(max(0, y0), min(h, y1)):
            for x in range(max(0, x0), min(w, x1)):
                on.add((x, y))

    for kind, (x0, x1, y0, y1, vertical) in (
            (up, (cx, cx + t, 0, cy + t, True)), (down, (cx, cx + t, cy, h, True)),
            (left, (0, cx + t, cy, cy + t, False)), (right, (cx, w, cy, cy + t, False))):
        if kind == 1:
            bar(x0, x1, y0, y1)
        elif kind == 2:                         # thick: 2 more pixels around
            if vertical:
                bar(x0 - t, x1 + t, y0, y1)
            else:
                bar(x0, x1, y0 - t, y1 + t)
        elif kind == 3:                         # double: two thin lines
            g = t * 2
            if vertical:
                bar(x0 - g, x1 - g, y0, y1); bar(x0 + g, x1 + g, y0, y1)
            else:
                bar(x0, x1, y0 - g, y1 - g); bar(x0, x1, y0 + g, y1 + g)
    return lambda x, y: (x, y) in on


# ---------- drawing with the real font ----------
def make(ttf, height):
    from PIL import Image, ImageDraw, ImageFont
    # the biggest font size whose lines fit in "height" pixels
    size = height
    while size > 4:
        f = ImageFont.truetype(ttf, size)
        asc, desc = f.getmetrics()
        if asc + desc <= height:
            break
        size -= 1
    asc, desc = f.getmetrics()
    # The letter's width: like your terminal does it, from the font's own
    # proportions (its width compared to its line height), measured big so
    # rounding doesn't squeeze it. Too narrow and BoB looks stretched.
    big = ImageFont.truetype(ttf, 1000)
    ratio = big.getlength("M") / sum(big.getmetrics())
    width = max(4, min(64, round(height * ratio)))
    left = (width - round(f.getlength("M"))) // 2  # centre the letter in its box
    top = (height - asc - desc) // 2            # centre the lines in the cell
    glyphs, chars = [], layout()
    for ch in chars:
        draw_fn = block_pixels(ch, width, height) or line_pixels(ch, width, height)
        rows = []
        if draw_fn:
            for y in range(height):
                rows.append([1 if draw_fn(x, y) else 0 for x in range(width)])
        else:
            img = Image.new("L", (width, height), 0)
            ImageDraw.Draw(img).text((left, top), ch, font=f, fill=255)
            px = img.load()
            for y in range(height):
                rows.append([1 if px[x, y] >= 100 else 0 for x in range(width)])
        glyphs.append(rows)
    return width, chars, glyphs


def write_psf2(path, width, height, chars, glyphs):
    """PSF2: a 32-byte header, every picture (rows of bits), then which
    character(s) each picture is for (UTF-8, each list ends with 0xFF)"""
    row_bytes = (width + 7) // 8
    data = bytearray()
    for rows in glyphs:
        for row in rows:
            bits = 0
            for x, on in enumerate(row):
                if on:
                    bits |= 1 << (row_bytes * 8 - 1 - x)
            data += bits.to_bytes(row_bytes, "big")
    table = bytearray()
    for ch in chars:
        table += (b"" if ch == "\0" else ch.encode("utf-8")) + b"\xff"
    # Linux only takes fonts with exactly 256 or 512 characters: fill up with
    # empty ones (they're for no character, so they're never used)
    count = len(glyphs)
    while count < 512:
        data += bytes(row_bytes * height)
        table += b"\xff"
        count += 1
    head = struct.pack("<IIIIIIII", 0x864ab572, 0, 32, 1, count,
                       row_bytes * height, height, width)
    with gzip.open(path, "wb") as f:
        f.write(head + bytes(data) + bytes(table))


def main():
    name, bg, palette = terminal_settings()
    if os.environ.get("FONT"):
        name = os.environ["FONT"]
    family, ttf = font_file(name)
    if not ttf or not os.path.exists(ttf):
        print("make-font: can't find the font file for '%s'" % name)
        return 1
    try:
        import PIL  # noqa: F401
    except ImportError:
        print("make-font: needs Python's PIL:  sudo apt install python3-pil")
        return 1
    os.makedirs(OUT, exist_ok=True)
    for h in HEIGHTS:
        width, chars, glyphs = make(ttf, h)
        write_psf2(os.path.join(OUT, "BoBOS-Terminal%d.psf.gz" % h), width, h, chars, glyphs)
        print("  %s: %dx%d, %d characters" % ("BoBOS-Terminal%d" % h, width, h, len(chars)))
    with open(os.path.join(OUT, "BoBOS-Terminal.txt"), "w") as f:
        f.write("%s\n%s\n" % (family, ttf))      # the name, and the file it came from
    # the colours: background, then the 16 colours (black, red ... bright white)
    with open(os.path.join(OUT, "BoBOS-Terminal.colors"), "w") as f:
        f.write(" ".join([to_hex(bg)] + [to_hex(c) for c in palette]) + "\n")
    # and the size a new terminal window has (screensize default uses it)
    cols, rows = terminal_size()
    with open(os.path.join(OUT, "BoBOS-Terminal.size"), "w") as f:
        f.write("%d %d\n" % (cols, rows))
    print("Screen font: %s (your terminal's), background %s, terminal size %dx%d"
          % (family, to_hex(bg), cols, rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
