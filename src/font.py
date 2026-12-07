#!/bin/python3
# font - change the screen font (on a real PC, or the USB stick).
#
#   font              list the fonts and pick one (you can try before keeping it)
#   font big          use a font by name (or by its number)
#   font default      back to the kernel's own font
#   font terminal     like a new Mint terminal window: your terminal's font,
#                     colours AND size (80 x 24 letters, big, filling the
#                     screen). The normal one. (screensize does this too)
#   font mine         your terminal's font and colours, size fits ~40 lines
#                     (run.sh makes these from your terminal with make-font.py)
#
# The choice is saved in /root/.config/bobos/font; BoBOS loads it at start.
#
# How it works: Linux's text screen (the "console") draws every letter from
# a font loaded into the kernel. Console fonts are .psf files: a small
# picture (bitmap) of each character plus a table saying which character is
# which picture. Our "setfont" command (src/setfont.c) sends it to the kernel.
#
# In QEMU started by run.sh you are NOT on that screen: BoBOS talks to your
# Mint terminal through a "serial port", so the font is your Mint terminal's.
import gzip
import os
import subprocess
import sys

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, show, ask_line

DIR = "/usr/share/consolefonts"
SAVED = "/root/.config/bobos/font"

# name: (file, letter size in pixels (width x height), description)
# "FullGreek" fonts have Latin letters (ñ, á...), Greek and the block
# characters BoB is drawn with (▀ ▄ █).
def terminal_font_name():
    """the name of your Mint terminal's font (make-font.py wrote it down)"""
    try:
        return open(os.path.join(DIR, "BoBOS-Terminal.txt")).readline().strip()
    except OSError:
        return ""


MINE = terminal_font_name()
FONTS = [
    ("terminal", "TERMINAL", "80x24", "like a new Mint terminal: " + (MINE or "?") + ", 80 x 24 letters"),
    ("mine", "BoBOS-Terminal", "auto", "your Mint terminal's font: " + (MINE or "?") + ", size fits the screen"),
    ("mine16", "BoBOS-Terminal16", "16", "your terminal's font, small"),
    ("mine24", "BoBOS-Terminal24", "24", "your terminal's font, big"),
    ("mine32", "BoBOS-Terminal32", "32", "your terminal's font, huge"),
    ("default", None, "8x16", "the kernel's own font"),
    ("terminus", "FullGreek-Terminus16", "8x16", "clean and sharp"),
    ("bold", "FullGreek-TerminusBold16", "8x16", "thick letters"),
    ("vga", "FullGreek-VGA16", "8x16", "old-school PC look"),
    ("fixed", "FullGreek-Fixed16", "8x16", "thin, typewriter style"),
    ("tiny", "FullGreek-VGA8", "8x8", "very small: lots of text fits"),
    ("small", "FullGreek-Terminus12x6", "6x12", "small"),
    ("big", "FullGreek-Terminus24x12", "12x24", "big, easy to read"),
    ("huge", "FullGreek-Terminus32x16", "16x32", "huge (for big screens)"),
]


if not MINE:
    FONTS = [f for f in FONTS if not f[0].startswith(("mine", "terminal"))]


def terminal_size():
    """how many letters a new Mint terminal window has (columns, rows):
    make-font.py read it from your Mint; normally 80 x 24"""
    try:
        c, r = open(os.path.join(DIR, "BoBOS-Terminal.size")).read().split()[:2]
        return int(c), int(r)
    except (OSError, ValueError):
        return 80, 24


def psf_size(path):
    """(width, height) of a .psf.gz font's letters"""
    import struct
    try:
        head = gzip.open(path).read(32)
        if head[:4] == b"\x72\xb5\x4a\x86":
            height, width = struct.unpack("<II", head[24:32])   # bytes 24-31 of the header
            return width, height
    except OSError:
        pass
    return None


def screen_tty():
    """BoBOS's real screen (/dev/tty1...) when we run inside tmux, else None.
    src/init starts the shell in tmux on a real screen and tells us which
    screen in BOBOS_SCREEN. Colour codes must go to the screen itself: tmux
    would swallow them."""
    if os.environ.get("TMUX") and os.environ.get("BOBOS_SCREEN"):
        return os.environ["BOBOS_SCREEN"]
    return None


def to_screen(text):
    """send codes (colours) to the real screen"""
    tty = screen_tty()
    if tty:
        try:
            with open(tty, "w") as f:
                f.write(text)
            return
        except OSError:
            pass
    sys.stdout.write(text)
    sys.stdout.flush()


def redraw():
    """inside tmux: let it paint the whole screen again (new font / colours)"""
    if screen_tty():
        subprocess.run(["tmux", "refresh-client"], stderr=subprocess.DEVNULL)


def set_console_size(cols, rows):
    """make the screen exactly cols x rows letters (the rest stays empty)"""
    import fcntl, struct, termios
    names = ("/dev/tty", "/dev/tty0")
    if screen_tty():                       # in tmux: the screen, not tmux's pretend terminal
        names = (screen_tty(), "/dev/tty0")
    for name in names:
        try:
            fd = os.open(name, os.O_RDWR)
        except OSError:
            continue
        try:
            fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
            return True
        except OSError:
            pass
        finally:
            os.close(fd)
    return False


def load_terminal(clear=True):
    """"terminal": the biggest of our fonts that still fits 80 x 24 letters on
    this screen (1920 x 1080 -> 24 x 45 pixel letters), then the screen is set
    to exactly 80 x 24. If the screen refuses a size (older Linux: at most 32
    tall), the next smaller one."""
    cols, rows = terminal_size()
    size = screen_size()
    if not size:
        return False
    sizes = []
    for f in os.listdir(DIR):
        if f.startswith("BoBOS-Terminal") and f.endswith(".psf.gz"):
            wh = psf_size(os.path.join(DIR, f))
            if wh:
                sizes.append((wh[1], wh[0], f[:-7]))
    for height, width, name in sorted(sizes, reverse=True):
        if width * cols > size[0] or height * rows > size[1]:
            continue                        # too big for 80 x 24 here
        if load(("terminal", name, "", ""), clear=False, quiet=True):
            # big enough to fill most of the screen: exactly 80 x 24. (If the
            # big sizes were refused, 80 x 24 would be a small box in a corner:
            # then just use the whole screen.)
            if width * cols >= size[0] * 0.85 and height * rows >= size[1] * 0.85:
                set_console_size(cols, rows)
            else:
                set_console_size(size[0] // width, size[1] // height)
            if clear:
                sys.stdout.write("\033[H\033[2J")
                sys.stdout.flush()
            redraw()
            return True
    # nothing fits (a tiny screen): the normal one
    return load(("mine", "BoBOS-Terminal", "", ""), clear=clear)


def screen_size():
    """the screen's size in pixels, e.g. (1920, 1080), or None"""
    try:
        w, h = open("/sys/class/graphics/fb0/virtual_size").read().strip().split(",")
        return int(w), int(h)
    except (OSError, ValueError):
        return None


def auto_file():
    """"mine": the size that gives about 40 lines of text on this screen
    (like a terminal window: not tiny letters on a big screen)"""
    size = screen_size()
    want = size[1] // 40 if size else 16
    best = 16
    for h in (16, 24, 32):
        if h <= want:
            best = h
    return "BoBOS-Terminal%d" % best


BG_SLOT = 5      # the colour slot the background uses (normally purple, see below)


def set_colours(mine):
    """your terminal's colours on BoBOS's screen, or back to Linux's own.
    "\033]P" + slot + colour changes one of the screen's 16 colours; "\033]R"
    puts them all back.
    Your terminal has a background colour PLUS 16 colours (BoB's eyes are its
    "black"). Linux's text screen only has the 16, and its background must be
    one of the first 8. So we give the background slot 5 (purple: BoBOS only
    uses it for purple pixels in draw), and make it the normal background with
    "\033[8]" ("the colours in use now are the normal ones from now on")."""
    if not mine:
        to_screen("\033]R\033[0;37;40m\033[8]\033[0m")
        return
    try:
        cols = open(os.path.join(DIR, "BoBOS-Terminal.colors")).read().split()
    except OSError:
        return
    if len(cols) < 17:
        return
    bg, palette = cols[0], cols[1:17]
    codes = ""
    for i, c in enumerate(palette):
        codes += "\033]P%x%s" % (i, c.lstrip("#"))
    codes += "\033]P%x%s" % (BG_SLOT, bg.lstrip("#"))
    codes += "\033[0;37;4%dm\033[8]\033[0m" % BG_SLOT
    to_screen(codes)


def on_serial():
    try:
        return os.ttyname(0).startswith("/dev/ttyS")
    except OSError:
        return False


def find(name):
    if name.isdigit() and 1 <= int(name) <= len(FONTS):
        return FONTS[int(name) - 1]
    for f in FONTS:
        if f[0] == name:
            return f
    return None


def load(font, clear=True, quiet=False):
    """Send the font to the kernel. Returns True if it worked."""
    name, file, _, _ = font
    if file == "TERMINAL":                 # "terminal": your terminal's size
        return load_terminal(clear)
    if file == "BoBOS-Terminal":           # "mine": pick the size for this screen
        file = auto_file()
    if file is None:                    # the kernel's own font: in text mode we
        if not graphics():              # never changed it, so nothing to do
            return True
        file = "FullGreek-VGA16"        # closest to the kernel's own font
    path = os.path.join(DIR, file + ".psf.gz")
    try:
        data = gzip.open(path).read()   # setfont wants it unpacked
    except OSError:
        print(NO + " Font file missing: " + path + " (run.sh copies the fonts)")
        return False
    if not graphics() and not (data[:2] == b"\x36\x04" and not data[2] & 1):
        # Old text mode can show 512-character fonts only by giving up the
        # bright colours (BoB turns into a mess), and only 8-pixel-wide ones.
        print(NO + " This screen is in old text mode: only the default font works here.")
        print("   (Start BoBOS from the USB stick's normal menu entry for graphics mode.)")
        return False
    r = subprocess.run(["setfont"], input=data, stderr=subprocess.PIPE)
    if r.returncode != 0:
        if not quiet:
            print(NO + " " + r.stderr.decode(errors="replace").strip())
        return False
    if name != "terminal":                 # (other fonts: the whole screen again)
        s = screen_size()
        wh = psf_size(path)
        if s and wh:
            set_console_size(s[0] // wh[0], s[1] // wh[1])
    # The screen remembers letters by their number in the OLD font, so what is
    # already there could look scrambled: clear it (real Linux does the same).
    # (Not at start: the screen is still empty, and our own fonts keep the numbers.)
    # the colours first: clearing then paints the whole screen with them
    set_colours(name.startswith(("mine", "terminal")))
    if clear:
        sys.stdout.write("\033[H\033[2J")
        sys.stdout.flush()
    redraw()
    return True


def fb_state():
    """which graphics driver draws the screen now, and its size"""
    out = ""
    for f in ("name", "virtual_size"):
        try:
            out += open("/sys/class/graphics/fb0/" + f).read().strip() + " "
        except OSError:
            pass
    return out


def keep_after_switch(font):
    """At start, the PC's own graphics driver (Intel, QEMU's...) may take over
    the screen a little later, and the screen goes back to Linux's font. So
    for half a minute we watch for that, in the background, and load ours again."""
    if os.fork():
        return
    os.setsid()
    import time
    last = fb_state()
    for _ in range(60):
        time.sleep(0.5)
        now = fb_state()
        if now != last:
            last = now
            time.sleep(0.5)               # let it finish switching
            if graphics():
                load(font, clear=False)
    os._exit(0)


def graphics():
    """True if Linux draws the screen itself (a "framebuffer"), not the old
    VGA text mode. Only then can fonts have any size and keep all colours."""
    return os.path.exists("/sys/class/graphics/fb0")


def saved():
    try:
        return open(SAVED).read().strip()
    except OSError:
        return "terminal" if MINE else "default"    # nothing chosen: like your terminal


def save(name):
    os.makedirs(os.path.dirname(SAVED), exist_ok=True)
    with open(SAVED, "w") as f:
        f.write(name + "\n")


def serial_help():
    show([B + "font" + N,
          "You're using BoBOS in QEMU through your",
          "Mint terminal, so the letters are drawn by",
          "the Mint terminal, not by BoBOS.",
          "Change them there: " + B + "Ctrl +" + N + " / " + B + "Ctrl -" + N + " for size,",
          "or Edit > Preferences for the font.",
          D + "On the USB stick, font changes BoBOS's own screen." + N],
         "happy", size=8)


def main():
    args = sys.argv[1:]
    if args == ["--boot"]:              # src/init: load the saved font quietly
        f = find(saved())
        # (old text mode screens can't take these fonts: stay quiet there)
        if f and f[1] and not on_serial():
            if graphics():
                load(f, clear=False)
            keep_after_switch(f)
        return 0
    if on_serial():
        serial_help()
        return 0
    if args:
        f = find(args[0])
        if not f:
            print(NO + " No font called " + args[0] + ". Type " + B + "font" + N + " for the list.")
            return 1
        if load(f):
            save(f[0])
            print(OK + " Font is now " + B + f[0] + N + ".")
        return 0

    now = saved()
    print(B + "Fonts" + N + "  (size = width x height of one letter, in pixels)")
    for i, (name, _, size, desc) in enumerate(FONTS, 1):
        mark = G + "  <- now" + N if name == now else ""
        print("  " + G + str(i).rjust(2) + N + "  " + B + name.ljust(9) + N +
              D + size.ljust(6) + N + desc + mark)
    choice = ask_line("Font (number or name, Enter = keep)", "")
    if not choice:
        return 0
    f = find(choice)
    if not f:
        print(NO + " Not in the list.")
        return 1
    if not load(f):
        return 1
    show([B + "This is the " + f[0] + " font." + N,
          "ABC abc 123 ñ á é ¿? ¡!",
          "▀▄█ ░▒▓ ┌─┐ └─┘"], "happy", size=8)
    keep = ask_line("Keep it? (y/n)", "y").lower()
    if keep.startswith("y"):
        save(f[0])
        print(OK + " Saved: BoBOS will use it every time.")
    else:
        load(find(now) or FONTS[0])
        print("OK, back to " + now + ".")


if __name__ == "__main__":
    sys.exit(main())
