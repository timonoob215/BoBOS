#!/bin/python3
# bobweb - BoB's own "real browser in the terminal" (like carbonyl).
#
#   bobweb                  start page (DuckDuckGo)
#   bobweb wikipedia.org    open an address
#   bobweb cute cats        search for "cute cats"
#
#   mouse           click links and buttons, wheel (or 2 fingers on a touchpad) = scroll
#   copy and paste  drag over words to select them: they're copied when you let go.
#                   Right click (or a 2-finger tap) or Ctrl+V: paste (in a search box...)
#   typing          goes into the page (search boxes, forms...)
#   Ctrl+L          type an address (or words to search) at the top
#   Alt+Left / Ctrl+B   back        Alt+Right / Ctrl+F   forward
#   Ctrl+R          reload          Ctrl+Q or Ctrl+C     quit
#   F2              keyboard pointer: arrows move it (Shift = faster),
#                   Enter = click, PgUp/PgDn = scroll, F2 or Esc = back to typing
#   F3              change the look: real pixels / 6 / 4 / 2 pixels per character
#                   (bobweb remembers your choice)
#
#   bobweb --private ...   like incognito: nothing is kept after you quit
#
# How it works (no extra libraries, only Python):
#   1. We start Chromium "headless": a real Chrome, but with no window.
#   2. We remote-control it with the "DevTools protocol" (the same thing
#      Chrome's developer tools use), through two pipes: we write commands
#      as JSON, Chromium answers and tells us what happens.
#   3. Chromium sends us pictures of the page ("screencast"). How we show them:
#      - REAL PIXELS, if your terminal can show pictures (kitty, WezTerm,
#        Konsole, Ghostty: "kitty graphics"; or foot, xterm, mlterm: "sixel",
#        which also needs  sudo apt install libsixel-bin). Full sharpness.
#      - otherwise with shapes: every character shows 6 pixels (2 across,
#        3 down) with shapes like 🬗 🬤 ▌. A character can only have 2 colours
#        (front and back), so we split its pixels into the 2 colours that fit
#        best and pick the matching shape. (4 pixels: ▘ ▚ ▟, 2 pixels: ▀ ▄)
#   4. Pictures made of shapes can't show readable text, so we also ask the page
#      (with a bit of JavaScript) where its words are, and print those as
#      real letters on top. That's the trick carbonyl uses too.
#   5. Your clicks and keys go back to Chromium as mouse and key events.
#
# Your cookies and logins are kept in ~/.local/share/bobos/bobweb
# (separate from your normal Chromium). With --private, a temporary folder is
# used instead and deleted when you quit.
#
# Privacy: bobweb talks to Chromium only through two pipes (no network port, so
# no other program can connect to it), and it turns off Chromium's background
# calls home (sync, update checks, crash reports, usage stats, pings, Google
# account checks, push-message sign-up). Tested: on an empty page it contacts
# nobody at all.
import base64
import fcntl
import glob
import json
import os
import re
import select
import shutil
import signal
import struct
import subprocess
import tempfile
import sys
import termios
import time
import tty
import zlib

CW, CH = 7, 14                 # one character = 7 x 14 pixels of the page (about one letter)
START = "https://duckduckgo.com/"
PROFILE = os.path.expanduser("~/.local/share/bobos/bobweb")
BROWSERS = ["chromium", "chromium-browser", "google-chrome", "google-chrome-stable", "brave-browser"]


# The shapes, by which pixels use the front colour. Pixels are counted left to
# right, top to bottom: pixel 1 = bit 1, pixel 2 = bit 2, pixel 3 = bit 4...
SHAPES2 = " ▀▄█"                                   # 1 across, 2 down
QUADS = " ▘▝▀▖▌▞▛▗▚▐▜▄▙▟█"                         # 2 across, 2 down


def sextant(mask):
    """2 across, 3 down: Unicode has 60 of these 64 shapes in a row starting at
    U+1FB00; the other 4 are old ones (space, ▌, ▐, █), so they're skipped there"""
    if mask in (0, 21, 42, 63):
        return {0: " ", 21: "▌", 42: "▐", 63: "█"}[mask]
    return chr(0x1FB00 + mask - 1 - (mask > 21) - (mask > 42))


SEXTANTS = "".join(sextant(m) for m in range(64))
# the looks (F3): name -> (pixels across, pixels down, shapes, what it's called)
LOOKS = {"screen": (0, 0, None, "real pixels on BoBOS's screen"),
         "pixels": (0, 0, None, "real pixels (full sharpness)"),
         "6": (2, 3, SEXTANTS, "6 pixels per character"),
         "4": (2, 2, QUADS, "4 pixels per character"),
         "2": (1, 2, SHAPES2, "2 pixels per character (fastest)")}
LOOK_FILE = os.path.expanduser("~/.local/share/bobos/bobweb-look")
MOUSE_PAUSED = "/run/bobos/mouse-paused"        # (see BoBWeb.pause_bobmouse)


SEEN = {}                                          # 4 pixels -> answer (pages repeat a lot)


def two_colours(p, shapes):
    """some pixels -> (shape, front colour, back colour), as close as 2 colours can be"""
    if all(c == p[0] for c in p):
        return " ", p[0], p[0]
    key = (shapes, tuple(p))
    if key in SEEN:
        return SEEN[key]
    if len(SEEN) > 100000:                         # don't let it grow forever
        SEEN.clear()
    # the 2 pixels that are most different start the 2 groups
    n = len(p)
    best, a, b = -1, 0, 1
    for i in range(n):
        for j in range(i + 1, n):
            d = sum((x - y) ** 2 for x, y in zip(p[i], p[j]))
            if d > best:
                best, a, b = d, i, j
    mask, front, back = 0, [], []
    for i in range(n):          # every pixel joins the group it's closer to
        da = sum((x - y) ** 2 for x, y in zip(p[i], p[a]))
        db = sum((x - y) ** 2 for x, y in zip(p[i], p[b]))
        if da <= db:
            mask |= 1 << i
            front.append(p[i])
        else:
            back.append(p[i])

    def avg(group):
        return tuple(sum(c[k] for c in group) // len(group) for k in range(3))
    SEEN[key] = shapes[mask], avg(front), avg(back)
    return SEEN[key]


# ---------- reading the PNG pictures Chromium sends (by hand: no libraries) ----------
def png_pixels(data):
    """PNG bytes -> (width, height, rows); rows[y] is a list of (r, g, b)."""
    pos, idat, w = 8, b"", 0                       # skip the 8-byte PNG signature
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", chunk[:10])
        elif kind == b"IDAT":
            idat += chunk
        pos += 12 + length
    bpp = 4 if ctype == 6 else 3                   # RGBA or RGB (8 bits each)
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]                  # each line starts with a "filter" number
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):                    # undo the filter (PNG spec, section 9)
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append([tuple(line[x * bpp:x * bpp + 3]) for x in range(w)])
        prev = line
    return w, h, rows


# ---------- the clipboard (copy and paste) ----------
# One clipboard for everything: in BoBOS that's tmux's (so the shell's right
# click pastes what you copied in bobweb, and the other way round). On a Linux
# desktop: its own clipboard (wl-copy or xclip). Else a file.
CLIP_FILE = os.path.expanduser("~/.local/share/bobos/clipboard")


def clip_set(text):
    tools = ([["tmux", "load-buffer", "-"]] if os.environ.get("TMUX") else []) + \
            ([["wl-copy"]] if os.environ.get("WAYLAND_DISPLAY") else []) + \
            ([["xclip", "-selection", "clipboard"]] if os.environ.get("DISPLAY") else [])
    for cmd in tools:
        if shutil.which(cmd[0]):
            try:
                subprocess.run(cmd, input=text.encode(), timeout=3, stderr=subprocess.DEVNULL)
                return
            except (OSError, subprocess.SubprocessError):
                pass
    os.makedirs(os.path.dirname(CLIP_FILE), exist_ok=True)
    with open(CLIP_FILE, "w") as f:
        f.write(text)


def clip_get():
    tools = ([["tmux", "save-buffer", "-"]] if os.environ.get("TMUX") else []) + \
            ([["wl-paste", "-n"]] if os.environ.get("WAYLAND_DISPLAY") else []) + \
            ([["xclip", "-selection", "clipboard", "-o"]] if os.environ.get("DISPLAY") else [])
    for cmd in tools:
        if shutil.which(cmd[0]):
            try:
                r = subprocess.run(cmd, capture_output=True, timeout=3)
                if r.returncode == 0:
                    return r.stdout.decode("utf-8", "replace")
            except (OSError, subprocess.SubprocessError):
                pass
    try:
        return open(CLIP_FILE).read()
    except OSError:
        return ""


# what's selected on the page (also inside a text box, where the page's own
# "selection" doesn't see it)
SELECTED_JS = """(function () {
  var e = document.activeElement;
  if (e && (e.tagName == 'INPUT' || e.tagName == 'TEXTAREA') && e.selectionStart != e.selectionEnd)
    return e.value.substring(e.selectionStart, e.selectionEnd);
  return String(window.getSelection());
})()"""


# ---------- BoBOS's real screen ----------
def png_raw(data):
    """PNG bytes -> (width, height, bytes per pixel, the unzipped lines) for fbdraw.
    Unzipping is fast in Python (zlib is written in C); fbdraw does the rest."""
    pos, idat = 8, []
    w = h = ctype = 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", chunk[:13])
            if depth != 8 or interlace:
                return None                        # (Chromium never sends these)
        elif kind == b"IDAT":
            idat.append(chunk)
        pos += 12 + length
    if ctype not in (2, 6):
        return None
    return w, h, 4 if ctype == 6 else 3, zlib.decompress(b"".join(idat))


class Screen:
    """BoBOS's screen with no desktop (/dev/fb0, the "framebuffer"): pages are
    painted on it pixel by pixel by fbdraw (src/fbdraw.c), like a real browser.
    Only on BoBOS's own screen, not in a terminal window on a desktop."""
    def __init__(self):
        self.proc = None
        self.last = None                           # the last picture, to paint again
        self.drawn_at = 0.0
        exe = shutil.which("fbdraw")
        on_screen = os.environ.get("TERM") == "linux" or os.environ.get("BOBOS_SCREEN")
        if not exe or not on_screen or not os.access("/dev/fb0", os.W_OK):
            return
        try:
            proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL)
            size = proc.stdout.readline().split()   # fbdraw first says the screen's size
            self.w, self.h = int(size[0]), int(size[1])
            self.proc = proc
        except Exception:
            pass

    def show(self, png=None, x=0, y=0):
        """paint a new picture at x, y (in pixels); with no picture: the last one again"""
        if png is not None:
            raw = png_raw(png)
            if raw:
                self.last = (raw, x, y)
        if not self.proc or not self.last:
            return
        (w, h, bpp, data), x, y = self.last
        try:
            self.proc.stdin.write(b"f %d %d %d %d %d\n" % (w, h, bpp, x, y) + data)
            self.proc.stdin.flush()
        except OSError:                            # fbdraw stopped
            self.proc = None
        self.drawn_at = time.time()

    def pointer(self, x, y):
        """move BoB's green arrow (the mouse pointer) so its tip is at x, y (-1: hide)"""
        if not self.proc:
            return
        try:
            self.proc.stdin.write(b"p %d %d\n" % (x, y))
            self.proc.stdin.flush()
        except OSError:
            self.proc = None

    def close(self):
        if self.proc:
            try:
                self.proc.stdin.close()
                self.proc.wait(2)
            except Exception:
                self.proc.kill()


class Mouse:
    """The real mice and touchpads, read straight from Linux, for BoBOS's
    screen (there's no desktop to tell us where the mouse is).
    Each one has a file /dev/input/eventN. Linux writes small messages
    ("events") there, each one: time, type, code, value. The ones we use:
      type 2 (moved):    code 0 = right/left, 1 = down/up, 8 = the wheel
      type 3 (touchpad): code 0 = where the finger is across, 1 = down
      type 1 (button):   272 left, 273 right, 274 middle, 330 finger on the pad
      type 0: "that's all for now": the messages before it belong together
    A touchpad says WHERE the finger is, so we use how far it moved since the
    last message. A quick tap (finger down and up, hardly moving) = a click.
    Two fingers moving = scrolling (like the wheel); a two-finger tap = right click.
    (codes 325, 333, 334, 335 = 1, 2, 3, 4 fingers on the pad)"""
    EVENT = struct.Struct("llHHi")
    BUTTONS = {272: 1, 273: 2, 274: 4}
    FINGERS = {325: 1, 333: 2, 334: 3, 335: 4}    # touchpad: 1, 2, 3, 4 fingers on it

    def __init__(self, screen_w=1920):
        self.screen_w = screen_w
        self.devs = {}                             # fd -> what we know about that device
        self.buttons = 0
        self.scanned = 0.0
        self.scan()

    def scan(self):
        """open the input files we don't have yet (a mouse plugged in just now)"""
        self.scanned = time.time()
        known = {d["path"] for d in self.devs.values()}
        for path in sorted(glob.glob("/dev/input/event*")):
            if path in known:
                continue
            try:
                fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
            except OSError:
                continue
            dev = {"path": path, "range": None, "x": None, "y": None, "last": None,
                   "touch": False, "start": 0.0, "moved": 0, "dx": 0, "dy": 0, "wheel": 0,
                   "tools": {}, "fingers": 0, "most": 0, "scroll": 0.0}
            try:
                # ask its size, if it's a touchpad (EVIOCGABS: min and max of "across")
                info = fcntl.ioctl(fd, 0x80184540, bytes(24))
                lo, hi = struct.unpack("6i", info)[1:3]
                if hi > lo:
                    dev["range"] = hi - lo
            except OSError:
                pass
            self.devs[fd] = dev

    def fds(self):
        if time.time() - self.scanned > 2:         # look for new ones every 2 seconds
            self.scan()
        return list(self.devs)

    def read(self, fd):
        """[(right, up, wheel, buttons), ...] from this device since last time"""
        dev = self.devs.get(fd)
        try:
            data = os.read(fd, self.EVENT.size * 64)
        except BlockingIOError:
            return []
        except OSError:
            data = b""
        if not data:                               # unplugged
            os.close(fd)
            self.devs.pop(fd, None)
            return []
        out = []
        for i in range(0, len(data) - self.EVENT.size + 1, self.EVENT.size):
            _, _, kind, code, value = self.EVENT.unpack_from(data, i)
            if kind == 2:                          # a mouse moved
                if code == 0:
                    dev["dx"] += value
                elif code == 1:
                    dev["dy"] -= value             # (Linux: + = down; ours: + = up)
                elif code == 8:
                    dev["wheel"] -= value          # (Linux: + = up; ours: - = up)
            elif kind == 3 and dev["range"]:       # where the finger is on the touchpad
                if code == 0:
                    dev["x"] = value
                elif code == 1:
                    dev["y"] = value
            elif kind == 1:
                if code in self.BUTTONS:
                    bit = self.BUTTONS[code]
                    self.buttons = self.buttons | bit if value else self.buttons & ~bit
                    out.append((0, 0, 0, self.buttons))
                elif code in self.FINGERS and dev["range"]:   # how many fingers are on it
                    dev["tools"][code] = value
                    n = max([self.FINGERS[c] for c, on in dev["tools"].items() if on] or [0])
                    if n != dev["fingers"]:
                        dev["last"] = None         # (fewer or more fingers: start again from here)
                    dev["fingers"] = n
                    dev["most"] = max(dev["most"], n)
                elif code == 330 and dev["range"]:  # finger on / off the touchpad
                    if value:
                        dev.update(touch=True, start=time.time(), moved=0, last=None, most=dev["fingers"])
                    else:
                        dev["touch"] = False
                        dev["last"] = None
                        if time.time() - dev["start"] < 0.2 and dev["moved"] < 3 and not self.buttons:
                            # a quick tap: 1 finger = left click, 2 fingers = right click
                            b = 2 if dev["most"] >= 2 else 1
                            out += [(0, 0, 0, b), (0, 0, 0, 0)]
            elif kind == 0 and code == 0:          # all for now: one step
                if dev["range"] and dev["touch"] and dev["x"] is not None and dev["y"] is not None:
                    if dev["last"]:
                        # touchpad units -> about what a mouse would say
                        k = self.screen_w / dev["range"] * 0.8
                        mx = (dev["x"] - dev["last"][0]) * k
                        my = -(dev["y"] - dev["last"][1]) * k
                        if dev["fingers"] >= 2:
                            # 2 fingers: scroll, like the wheel (fingers down = down);
                            # one "wheel step" for every 25 or so
                            dev["moved"] += abs(mx) + abs(my)
                            dev["scroll"] += my
                            while abs(dev["scroll"]) >= 25:
                                step = 1 if dev["scroll"] < 0 else -1
                                dev["wheel"] += step
                                dev["scroll"] += 25 * step
                        else:
                            dev["dx"] += mx
                            dev["dy"] += my
                    dev["last"] = (dev["x"], dev["y"])
                if dev["dx"] or dev["dy"] or dev["wheel"]:
                    dev["moved"] += abs(dev["dx"]) + abs(dev["dy"])
                    out.append((dev["dx"], dev["dy"], dev["wheel"], self.buttons))
                    dev["dx"] = dev["dy"] = dev["wheel"] = 0
        return out


# ---------- what can this terminal do? ----------
def detect_terminal():
    """asks the terminal (it answers like we typed it): can it show pictures?
    Returns (kitty graphics?, sixel?, (cell width, cell height) in pixels or None)"""
    # 1. a tiny kitty-graphics test picture (terminals without it ignore this)
    # 2. "how big is one character, in pixels?"   3. "what are you?" (always answered)
    os.write(1, b"\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\\x1b[16t\x1b[c")
    got, end = b"", time.time() + 1.0
    while time.time() < end:
        if select.select([0], [], [], 0.1)[0]:
            got += os.read(0, 1024)
            if re.search(rb"\x1b\[\?[\d;]*c", got):       # the answer to 3 comes last
                break
    kitty = b"\x1b_Gi=31;OK" in got
    m = re.search(rb"\x1b\[\?([\d;]*)c", got)
    sixel = bool(m) and b"4" in m.group(1).split(b";")    # 4 in that list = sixel
    m = re.search(rb"\x1b\[6;(\d+);(\d+)t", got)
    cell = (int(m.group(2)), int(m.group(1))) if m else None
    return kitty, sixel, cell


# ---------- talking to Chromium ----------
class Chrome:
    def __init__(self, exe, private=False):
        # private: a new empty folder, deleted at the end (like incognito)
        self.temp = tempfile.mkdtemp(prefix="bobweb-") if private else None
        profile = self.temp or PROFILE
        os.makedirs(profile, exist_ok=True)
        # two pipes: we write commands -> Chromium reads them on its fd 3;
        # Chromium writes answers on its fd 4 -> we read them.
        r_cmd, self.w_cmd = os.pipe()
        self.r_ev, w_ev = os.pipe()
        r_cmd = fcntl.fcntl(r_cmd, fcntl.F_DUPFD_CLOEXEC, 10)   # (keep fds 3 and 4 free)
        w_ev = fcntl.fcntl(w_ev, fcntl.F_DUPFD_CLOEXEC, 10)

        # Chromium's own error messages go to a file, so we can show them
        # if it doesn't start (see main)
        self.log_path = os.path.join(tempfile.gettempdir(), "bobweb-chromium.log")
        log = open(self.log_path, "wb")

        def child_fds():
            os.dup2(r_cmd, 3)
            os.dup2(w_ev, 4)
        self.proc = subprocess.Popen(
            [exe, "--headless=new", "--remote-debugging-pipe", "--user-data-dir=" + profile,
             "--no-first-run", "--no-default-browser-check", "--hide-scrollbars",
             # fewer calls home: no background downloads, updates, crash reports, stats, pings
             "--disable-background-networking", "--disable-component-update", "--disable-sync",
             "--disable-breakpad", "--disable-domain-reliability", "--metrics-recording-only",
             "--no-pings",
             # don't tell pages "a program is controlling me" (navigator.webdriver): Google's
             # login refuses browsers that say that ("This browser may not be secure")
             "--disable-blink-features=AutomationControlled",
             # Chromium still checks "are you signed into Google?" and signs up for Google's
             # push messages when it starts: send those to a dead address on this computer.
             # (visiting Google's sites yourself still works normally)
             "--gaia-url=http://127.0.0.1:9", "--gcm-checkin-url=http://127.0.0.1:9",
             "--gcm-mcs-endpoint=http://127.0.0.1:9", "--gcm-registration-url=http://127.0.0.1:9",
             "about:blank"]
            # As root (BoBOS runs everything as root), Chromium refuses to start
            # unless its "sandbox" (a wall around each web page) is turned off
            + (["--no-sandbox"] if os.geteuid() == 0 else []),
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=log,
            close_fds=False, preexec_fn=child_fds)
        log.close()                                # (Chromium has its own copy)
        os.close(r_cmd)
        os.close(w_ev)
        self.buf = b""
        self.next_id = 1
        self.waiting = {}                          # id -> function to call with the answer
        self.session = None                        # our tab

    def send(self, method, params=None, then=None, tab=True):
        msg = {"id": self.next_id, "method": method, "params": params or {}}
        if tab and self.session:
            msg["sessionId"] = self.session
        if then:
            self.waiting[self.next_id] = then
        self.next_id += 1
        os.write(self.w_cmd, json.dumps(msg).encode() + b"\0")   # messages end with a 0 byte

    def read(self):
        """everything Chromium said since last time (a list of messages)"""
        data = os.read(self.r_ev, 1 << 20)
        if not data:
            raise EOFError
        self.buf += data
        *done, self.buf = self.buf.split(b"\0")
        return [json.loads(m) for m in done if m]

    def wait_for(self, msg_id_holder, timeout=15):
        """(only at the start) read until an answer arrives"""
        end = time.time() + timeout
        while time.time() < end and not msg_id_holder:
            if select.select([self.r_ev], [], [], 0.5)[0]:
                for m in self.read():
                    self.handle_answer(m)

    def handle_answer(self, m):
        if "id" in m and m["id"] in self.waiting:
            self.waiting.pop(m["id"])(m.get("result", {}))

    def close(self):
        try:
            self.proc.terminate()
            self.proc.wait(3)
        except Exception:
            self.proc.kill()
        if self.temp:                               # --private: forget everything
            shutil.rmtree(self.temp, ignore_errors=True)


# the JavaScript that finds the words on the screen (and what's typed in boxes)
WORDS_JS = r"""(() => {
  const out = [], W = innerWidth, H = innerHeight, r = document.createRange();
  const walk = document.createTreeWalker(document.body || document.documentElement, NodeFilter.SHOW_TEXT);
  let n, count = 0;
  while ((n = walk.nextNode()) && count < 5000) {
    const t = n.textContent, el = n.parentElement;
    if (!el || !t.trim()) continue;
    const st = getComputedStyle(el);
    if (st.visibility === 'hidden' || +st.opacity === 0) continue;
    const link = el.closest('a') ? 1 : 0, bold = (+st.fontWeight >= 600) ? 1 : 0;
    const re = /\S+/g; let m;
    while ((m = re.exec(t)) && count < 5000) {
      r.setStart(n, m.index); r.setEnd(n, m.index + m[0].length);
      const b = r.getBoundingClientRect();
      if (!b.width || b.bottom < 0 || b.top > H || b.right < 0 || b.left > W) continue;
      out.push([b.left, b.top, b.height, m[0], st.color, bold, link]); count++;
    }
  }
  for (const el of document.querySelectorAll('input:not([type=hidden]):not([type=checkbox]):not([type=radio]), textarea')) {
    const b = el.getBoundingClientRect();
    if (!b.width || b.bottom < 0 || b.top > H) continue;
    const st = getComputedStyle(el), v = el.type === 'password' ? '*'.repeat(el.value.length) : el.value;
    const pad = parseFloat(st.paddingLeft) || 2;
    out.push([b.left + pad, b.top + (b.height - parseFloat(st.fontSize || 16)) / 2, parseFloat(st.fontSize || 16),
              v || el.placeholder || '', v ? st.color : 'rgb(128,128,128)', 0, 0]);
  }
  return JSON.stringify([document.title, location.href, out]);
})()"""


def parse_color(css):
    m = re.match(r"rgba?\((\d+),\s*(\d+),\s*(\d+)", css or "")
    return (int(m.group(1)), int(m.group(2)), int(m.group(3))) if m else (255, 255, 255)


def to_url(text):
    """what you typed -> an address (or a search)"""
    text = text.strip()
    if not text:
        return START
    if " " not in text and ("." in text or text.startswith("localhost")) or "://" in text:
        return text if "://" in text else "https://" + text
    return START + "?q=" + "+".join(text.split())


# ---------- the browser ----------
class BoBWeb:
    def __init__(self, chrome, term=(False, False, None), screen=None):
        self.c = chrome
        self.kitty, self.sixel, self.cell_px = term
        self.img2sixel = shutil.which("img2sixel") if self.sixel and not self.kitty else None
        self.screen = screen if screen and screen.proc else None
        # the looks this terminal can do, best first
        self.looks = ((["screen"] if self.screen else []) +
                      (["pixels"] if self.kitty or self.img2sixel else []) + ["6", "4", "2"])
        default = self.looks[0]
        self.look_file = LOOK_FILE
        if os.environ.get("TERM") == "linux" or os.environ.get("BOBOS_SCREEN"):
            # a real screen without a desktop (BoBOS on a PC, also inside its
            # tmux, see src/lib/tmux.conf): best is painting real pixels on it
            # (Screen above); else its font only has the simple shapes
            # (▀ ▄ █), and few colours. It remembers its own look (F3).
            default = "screen" if self.screen else "2"
            self.look_file = LOOK_FILE + "-screen"
        try:
            saved = open(self.look_file).read().strip()
        except OSError:
            saved = ""
        self.look = saved if saved in self.looks else default
        self.png = None                            # (real-pixel look) the last picture, as it came
        self.new_png = False
        self.cw, self.ch = CW, CH
        self.cols = self.rows = 0
        self.pix = None                            # the last picture: (w, h, rows)
        self.cells = None                          # that picture as characters (made once per picture)
        self.words = []                            # where the words are
        self.title, self.url = "", ""
        self.address = None                        # None, or what you're typing in the address bar
        self.shown = []                            # the lines on the screen (only redraw changes)
        self.words_busy = False
        self.words_due = 0.0                       # when to look for the words again
        self.status = ""
        self.loading = False
        self.ptr = None                            # F2: [col, row] of the keyboard pointer
        # the real mouse (BoBOS's screen): where its pointer is, in screen pixels
        self.mouse_xy = [self.screen.w // 2, self.screen.h // 2] if self.screen else [0, 0]
        self.buttons = 0
        self.ptr_drawn = None                      # where fbdraw's arrow is now
        self.own_mouse = False                     # (main: we read the mouse ourselves)
        self.term_mouse = None                     # [col, row] of the mouse, from the terminal's codes

    # -- size --
    def pause_bobmouse(self):
        """BoBOS's bobmouse (src/bobmouse.py) waits while we draw our own arrow"""
        if not self.screen:
            return
        try:
            if self.look == "screen" and self.own_mouse:
                os.makedirs("/run/bobos", exist_ok=True)
                open(MOUSE_PAUSED, "w").close()
            elif os.path.exists(MOUSE_PAUSED):
                os.remove(MOUSE_PAUSED)
        except OSError:
            pass

    def resize(self):
        self.pause_bobmouse()
        size = struct.unpack("hhhh", fcntl.ioctl(1, termios.TIOCGWINSZ, b"\0" * 8))
        self.rows, self.cols = max(size[0], 5), max(size[1], 20)
        self.page_rows = self.rows - 2             # the top line = address, the bottom = keys
        if self.look == "screen":
            # the page gets the real size of the screen, in pixels: each
            # character of the text screen is (screen width / columns) wide
            self.cw, self.ch = self.screen.w // self.cols, self.screen.h // max(size[0], 1)
            pic_w, pic_h = w, h = self.cols * self.cw, self.page_rows * self.ch
        elif self.look == "pixels":
            # the page gets the real size of the screen, in pixels
            if size[2] and size[3]:
                self.cw, self.ch = size[2] // self.cols, size[3] // size[0]
            elif self.cell_px:
                self.cw, self.ch = self.cell_px
            else:
                self.cw, self.ch = 8, 16
            w, h = self.cols * self.cw, self.page_rows * self.ch
            if self.img2sixel:
                h -= h % 6                          # sixel pictures come in strips of 6 pixels
            pic_w, pic_h = w, h
        else:
            gw, gh = LOOKS[self.look][:2]
            self.cw, self.ch = CW, CH
            w, h = self.cols * CW, self.page_rows * CH
            pic_w, pic_h = self.cols * gw, self.page_rows * gh
        self.c.send("Emulation.setDeviceMetricsOverride",
                    {"width": w, "height": h, "deviceScaleFactor": 1, "mobile": False})
        self.c.send("Page.stopScreencast")
        self.c.send("Page.startScreencast", {"format": "png", "maxWidth": pic_w,
                                             "maxHeight": pic_h, "everyNthFrame": 1})
        self.clear_pictures()
        os.write(1, b"\x1b[0m\x1b[2J")
        self.new_png = True
        self.shown = []
        self.cells = None
        self.words_due = 0

    # -- what Chromium tells us --
    def on_message(self, m):
        self.c.handle_answer(m)
        method = m.get("method")
        p = m.get("params", {})
        if method == "Page.screencastFrame":
            self.c.send("Page.screencastFrameAck", {"sessionId": p["sessionId"]})
            try:
                if self.look in ("pixels", "screen"):   # shown as it is
                    self.png, self.new_png = base64.b64decode(p["data"]), True
                else:
                    self.pix = png_pixels(base64.b64decode(p["data"]))
                    self.cells = None               # work out the characters again
            except Exception:
                pass
            self.words_due = min(self.words_due or time.time() + 0.25, time.time() + 0.25)
        elif method == "Page.frameNavigated" and not p.get("frame", {}).get("parentId"):
            self.url = p["frame"].get("url", "")
            self.words = []
        elif method == "Page.frameStartedLoading":
            self.loading = True
        elif method in ("Page.loadEventFired", "Page.frameStoppedLoading"):
            self.loading = False
            self.words_due = time.time()
        elif method == "Page.javascriptDialogOpening":         # alert() etc: just say OK
            self.status = "The page says: " + p.get("message", "")[:60]
            self.c.send("Page.handleJavaScriptDialog", {"accept": True})
        elif method == "Page.windowOpen":                       # a link that wants a new window
            self.go(p.get("url", ""))

    def ask_words(self):
        if self.words_busy:
            return
        self.words_busy = True
        self.words_due = 0

        def got(result):
            self.words_busy = False
            try:
                self.title, self.url, self.words = json.loads(result["result"]["value"])
            except Exception:
                pass
        self.c.send("Runtime.evaluate", {"expression": WORDS_JS, "returnByValue": True}, got)

    # -- drawing --
    def picture_cells(self):
        """the picture as characters: cells[row][col] = (its pixels, shape, front, back)"""
        gw, gh, shapes = LOOKS[self.look][:3]
        cells = []
        for r in range(self.page_rows):
            line = []
            for cidx in range(self.cols):
                some = [(255, 255, 255)] * (gw * gh)
                if self.pix:                        # the pixels of this character
                    w, h, px = self.pix
                    xs = [min((cidx * gw + i) * w // (self.cols * gw), w - 1) for i in range(gw)]
                    ys = [min((r * gh + j) * h // (self.page_rows * gh), h - 1) for j in range(gh)]
                    some = [px[y][x] for y in ys for x in xs]
                line.append((some,) + two_colours(some, shapes))
            cells.append(line)
        return cells

    def clear_pictures(self):
        if self.kitty:                              # take away kitty pictures
            os.write(1, b"\x1b_Ga=d,q=2\x1b\\")

    def draw_pixels(self):
        """the real-pixel look: the terminal shows Chromium's picture itself"""
        buf = []
        if self.look == "screen":
            if self.new_png and self.png:
                self.new_png = False
                self.screen.show(self.png, 0, self.ch)      # from the 2nd line down
            elif time.time() - self.screen.drawn_at > 0.5:
                # paint it again now and then: the text screen sometimes draws
                # over it (when it clears or redraws itself)
                self.screen.show()
            if self.ptr:                            # F2: the keyboard moves the arrow too
                at = ((self.ptr[0] - 1) * self.cw + self.cw // 2, (self.ptr[1] - 1) * self.ch + self.ch // 2)
                if at != self.ptr_drawn:
                    self.ptr_drawn = at
                    self.mouse_xy = list(at)
                    self.screen.pointer(*at)
        elif self.new_png and self.png:
            self.new_png = False
            if self.kitty:
                # kitty graphics: the PNG as it is, in pieces of 4096 letters. Same id (i=1)
                # = it replaces the last picture. z=-1: under the text (so the cursor shows)
                data = base64.standard_b64encode(self.png).decode()
                pieces = [data[i:i + 4096] for i in range(0, len(data), 4096)]
                buf.append("\033[2;1H")
                for n, piece in enumerate(pieces):
                    more = 1 if n < len(pieces) - 1 else 0
                    head = "a=T,f=100,i=1,q=2,C=1,z=-1," if n == 0 else ""
                    buf.append("\033_G%sm=%d;%s\033\\" % (head, more, piece))
            else:
                # sixel: img2sixel turns the PNG into sixel for us (it's fast, written in C)
                try:
                    six = subprocess.run([self.img2sixel], input=self.png, capture_output=True,
                                         timeout=3).stdout.decode("latin-1")
                    buf.append("\033[2;1H" + six)
                except Exception:
                    pass
            self.shown = []                         # draw the 2 lines again (just in case)
        top, bottom = self.top_line(), self.bottom_line()
        if not self.shown or self.shown[0] != top:
            buf.append("\033[1;1H" + top)
        if not self.shown or self.shown[-1] != bottom:
            buf.append("\033[%d;1H%s" % (self.rows, bottom))
        if self.address is not None:
            buf.append("\033[1;%dH\033[?25h" % min(13 + len(self.address), self.cols))
        elif self.ptr and self.look != "screen":    # the pointer = the terminal's own cursor
            buf.append("\033[%d;%dH\033[?25h" % (self.ptr[1], self.ptr[0]))
        else:
            buf.append("\033[?25l")
        self.shown = [top, bottom]
        os.write(1, "".join(buf).encode())

    def draw(self):
        if self.look in ("pixels", "screen"):
            return self.draw_pixels()
        if self.cells is None:
            self.cells = self.picture_cells()
        lines = [self.top_line()]
        grid = {}                                   # (row, col) -> (letter, colour, bold, link)
        line_end = {}                               # row -> (first free column, x of the last word)
        # left to right, so a word that would touch the one before it moves over by one space
        for x, y, h, word, color, bold, link in sorted(self.words, key=lambda w: (int((w[1] + w[2] / 2) // CH), w[0])):
            row = int((y + h / 2) // CH)
            col = int(round(x / CW))
            if not 0 <= row < self.page_rows:
                continue
            if row in line_end and x > line_end[row][1]:    # it comes after the last word
                col = max(col, line_end[row][0])
            line_end[row] = (col + len(word) + 1, x)
            for i, ch in enumerate(word):
                if 0 <= col + i < self.cols:
                    grid[(row, col + i)] = (ch, parse_color(color), bold, link)
        for r in range(self.page_rows):
            out, last = [], None
            for cidx in range(self.cols):
                some, shape, front, back = self.cells[r][cidx]
                cell = grid.get((r, cidx))
                if cell:                            # a letter on the page's colour
                    ch, fg, bold, link = cell
                    bg = tuple(sum(p[k] for p in some) // len(some) for k in range(3))
                    style = "\033[0;%s%s38;2;%d;%d;%d;48;2;%d;%d;%dm" % ("1;" if bold else "", "4;" if link else "",
                                                                        *fg, *bg)
                    text = ch
                else:                               # a picture piece: shape + 2 colours
                    text, fg, bg = shape, front, back
                    style = "\033[0;38;2;%d;%d;%d;48;2;%d;%d;%dm" % (*fg, *bg)
                if (self.ptr and self.ptr == [cidx + 1, r + 2]) or \
                   (not self.ptr and self.term_mouse == [cidx + 1, r + 2]):   # the pointer: BoB green
                    style, text = "\033[0;1;30;102m", "+" if text in LOOKS[self.look][2] else text
                if style != last:
                    out.append(style)
                    last = style
                out.append(text)
            lines.append("".join(out) + "\033[0m")
        lines.append(self.bottom_line())
        # only send the lines that changed
        buf = []
        for i, line in enumerate(lines):
            if i >= len(self.shown) or self.shown[i] != line:
                buf.append("\033[%d;1H%s" % (i + 1, line))
        if self.ptr and self.address is None:
            buf.append("\033[%d;%dH\033[?25l" % (self.ptr[1], self.ptr[0]))
        elif self.address is not None:              # the cursor in the address bar
            buf.append("\033[1;%dH\033[?25h" % min(13 + len(self.address), self.cols))
        else:
            buf.append("\033[?25l")
        self.shown = lines
        os.write(1, "".join(buf).encode())

    def top_line(self):
        badge = "\033[1;30;102m ■ BoB web \033[0m "
        if self.address is not None:
            text = "\033[1;97;44m" + (self.address + " " * self.cols)[:self.cols - 12]
        else:
            what = self.url if not self.title else "%s  \033[90m%s" % (self.title, self.url)
            text = ("\033[93m⟳ \033[0m" if self.loading else "") + "\033[97m" + what
        return ("\033[0;40m\033[2K" + badge + text)[:2000] + "\033[0m"

    def bottom_line(self):
        # a note (self.status) goes away by itself after 4 seconds
        if self.status != getattr(self, "status_was", ""):
            self.status_was, self.status_at = self.status, time.time()
        if self.status and time.time() - self.status_at > 4:
            self.status = self.status_was = ""
        if self.status:
            keys = "\033[93m " + self.status
        elif self.ptr:
            keys = ("\033[1;30;102m POINTER \033[0;40;90m arrows move (Shift = faster)   Enter click   "
                    "PgUp/PgDn scroll   F2 or Esc: back to typing")
        else:
            keys = ("\033[90m Ctrl+L address   Alt+← back   Alt+→ forward   "
                    "F2 pointer   F3 look   Ctrl+V paste   Ctrl+Q quit")
        return "\033[0;40m\033[2K" + keys + "\033[0m"

    # -- doing things --
    def go(self, url):
        self.status = ""
        self.title, self.words = "", []
        self.c.send("Page.navigate", {"url": url})

    def history(self, step):
        def got(res):
            i = res.get("currentIndex", 0) + step
            entries = res.get("entries", [])
            if 0 <= i < len(entries):
                self.c.send("Page.navigateToHistoryEntry", {"entryId": entries[i]["id"]})
        self.c.send("Page.getNavigationHistory", {}, got)

    def mouse(self, kind, col, row, button="left", wheel=0):
        x, y = (col - 1) * self.cw + self.cw // 2, (row - 2) * self.ch + self.ch // 2
        p = {"type": kind, "x": x, "y": y}
        if kind == "mouseWheel":
            p.update(deltaX=0, deltaY=wheel)
        elif kind != "mouseMoved":
            p.update(button=button, clickCount=1)
        self.c.send("Input.dispatchMouseEvent", p)
        self.words_due = time.time() + 0.3

    def mouse_at_cell(self, col, row):
        """the mouse (told by the terminal's codes) is over this letter: show the
        pointer there (on BoBOS's screen: the green arrow; else see draw())"""
        self.term_mouse = [col, row]
        if self.look == "screen" and self.screen:
            at = ((col - 1) * self.cw + self.cw // 2, (row - 1) * self.ch + self.ch // 2)
            if at != self.ptr_drawn:
                self.ptr_drawn = at
                self.screen.pointer(*at)

    def copy_selection(self):
        """after letting go of the mouse: copy what's selected (if anything)"""
        def got(result):
            text = result.get("result", {}).get("value") or ""
            if text.strip():
                clip_set(text)
                short = " ".join(text.split())
                self.status = "Copied: " + (short[:40] + "..." if len(short) > 40 else short) + \
                              "   (right click or Ctrl+V: paste)"
        self.c.send("Runtime.evaluate", {"expression": SELECTED_JS, "returnByValue": True}, got)

    def paste(self):
        """type the clipboard into the page (where the text cursor is)"""
        text = clip_get()
        if text:
            self.c.send("Input.insertText", {"text": text})
            self.status = "Pasted"
            self.words_due = time.time() + 0.3

    def mouse_moved(self, packets):
        """the real mouse moved / clicked / scrolled (BoBOS's screen)"""
        if self.look != "screen":
            return
        x, y = self.mouse_xy
        for dx, dy, wheel, buttons in packets:
            x = min(max(x + dx * 1.5, 0), self.screen.w - 1)
            y = min(max(y - dy * 1.5, 0), self.screen.h - 1)   # (up = less y)
            px, py = int(x), int(y) - self.ch               # where on the page
            on_page = 0 <= py < self.page_rows * self.ch
            if on_page and (dx or dy):
                self.c.send("Input.dispatchMouseEvent", {"type": "mouseMoved", "x": px, "y": py,
                                                         "button": "left" if buttons & 1 else "none",
                                                         "buttons": buttons & 1})   # (dragging)
            if wheel and on_page:
                self.c.send("Input.dispatchMouseEvent", {"type": "mouseWheel", "x": px, "y": py,
                                                         "deltaX": 0, "deltaY": wheel * 120})
            for bit, name in ((1, "left"), (2, "right"), (4, "middle")):
                if (buttons ^ self.buttons) & bit:          # this button changed
                    down = bool(buttons & bit)
                    if bit == 2:                            # right click: paste
                        if down:
                            self.paste()
                        continue
                    if on_page and bit == 1 and not down:   # let go: copy what's selected
                        self.c.send("Input.dispatchMouseEvent", {"type": "mouseReleased", "x": px, "y": py,
                                                                 "button": name, "clickCount": 1})
                        self.copy_selection()
                        continue
                    if on_page:
                        self.c.send("Input.dispatchMouseEvent", {
                            "type": "mousePressed" if down else "mouseReleased",
                            "x": px, "y": py, "button": name, "clickCount": 1})
                    elif down and bit == 1 and py < 0:      # clicked the top line:
                        self.address = ""                   # type an address
            self.buttons = buttons
        self.mouse_xy = [x, y]
        self.ptr = None                            # (the keyboard pointer gives way)
        self.ptr_drawn = (int(x), int(y))
        self.screen.pointer(int(x), int(y))
        self.words_due = time.time() + 0.3

    KEYS = {"\r": ("Enter", 13, "\r"), "\x7f": ("Backspace", 8, ""), "\x08": ("Backspace", 8, ""),
            "\t": ("Tab", 9, ""), "\x1b[A": ("ArrowUp", 38, ""), "\x1b[B": ("ArrowDown", 40, ""),
            "\x1b[C": ("ArrowRight", 39, ""), "\x1b[D": ("ArrowLeft", 37, ""),
            "\x1b[5~": ("PageUp", 33, ""), "\x1b[6~": ("PageDown", 34, ""), "\x1b[H": ("Home", 36, ""),
            "\x1b[F": ("End", 35, ""), "\x1b[3~": ("Delete", 46, ""), "\x1b": ("Escape", 27, "")}

    def key(self, k):
        """a key for the page"""
        if k in self.KEYS:
            name, code, text = self.KEYS[k]
            p = {"type": "keyDown", "key": name, "code": name, "windowsVirtualKeyCode": code}
            if text:
                p["text"] = text
            self.c.send("Input.dispatchKeyEvent", p)
            self.c.send("Input.dispatchKeyEvent", {"type": "keyUp", "key": name, "code": name,
                                                   "windowsVirtualKeyCode": code})
        else:
            self.c.send("Input.dispatchKeyEvent", {"type": "keyDown", "text": k, "key": k, "unmodifiedText": k})
            self.c.send("Input.dispatchKeyEvent", {"type": "keyUp", "key": k})
        self.words_due = time.time() + 0.15

    def pointer_key(self, k):
        """F2 mode: keys that move or click the pointer. True = the key was used."""
        moves = {"A": (0, -1), "B": (0, 1), "C": (1, 0), "D": (-1, 0)}
        m = re.match(r"\x1b\[(1;(\d))?([ABCD])$", k)
        if m:
            fast = m.group(2) in ("2", "5")         # Shift (or Ctrl) + arrow = 5 steps
            dx, dy = moves[m.group(3)]
            step = 5 if fast else 1
            self.ptr[0] = min(max(self.ptr[0] + dx * step * 2, 1), self.cols)   # (letters are tall,
            self.ptr[1] = min(max(self.ptr[1] + dy * step, 2), self.rows - 1)   #  so 2 across = 1 down)
            self.mouse("mouseMoved", *self.ptr)     # the page sees the mouse move (menus open...)
            return True
        if k == "\r":                               # Enter = click
            self.mouse("mouseMoved", *self.ptr)
            self.mouse("mousePressed", *self.ptr)
            self.mouse("mouseReleased", *self.ptr)
            return True
        if k in ("\x1b[5~", "\x1b[6~"):              # PgUp / PgDn = scroll
            self.mouse("mouseWheel", *self.ptr, wheel=-self.page_rows * self.ch // 2 if k == "\x1b[5~"
                       else self.page_rows * self.ch // 2)
            return True
        if k == "\x1b":                             # Esc = back to typing
            self.ptr = None
            return True
        return False

    def typed(self, data):
        """what came from the keyboard (and mouse). Returns False to quit."""
        text = data.decode("utf-8", "replace")
        i = 0
        while i < len(text):
            m = re.match(r"\x1b\[<(\d+);(\d+);(\d+)([Mm])", text[i:])
            if m:                                   # the mouse
                b, col, row, press = int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4) == "M"
                i += m.end()
                self.mouse_at_cell(col, row)        # show the pointer there
                if row == 1 and press and b == 0:   # a click on the address bar
                    self.address = ""
                    continue
                if b == 2 and press:                # right click: paste
                    self.paste()
                    continue
                if not 2 <= row <= self.rows - 1:
                    continue
                if b in (64, 65):                   # the wheel
                    self.mouse("mouseWheel", col, row, wheel=-120 if b == 64 else 120)
                elif b in (32, 35):                 # moving (32: with the left button held = selecting)
                    x, y = (col - 1) * self.cw + self.cw // 2, (row - 2) * self.ch + self.ch // 2
                    self.c.send("Input.dispatchMouseEvent", {"type": "mouseMoved", "x": x, "y": y,
                                                             "button": "left" if b == 32 else "none",
                                                             "buttons": 1 if b == 32 else 0})
                elif b == 0 and press:
                    self.mouse("mouseMoved", col, row)
                    self.mouse("mousePressed", col, row, "left")
                elif b == 0:
                    self.mouse("mouseReleased", col, row, "left")
                    self.copy_selection()           # let go: copy what's selected
                continue
            m = re.match(r"\x1b\[\d*(;\d+)?[A-Za-z~]|\x1bO[A-Z]|\x1b.?", text[i:])
            k = m.group(0) if text[i] == "\x1b" else text[i]
            i += len(k)
            if k in ("\x11", "\x03"):               # Ctrl+Q, Ctrl+C: quit
                return False
            if k in ("\x1bOQ", "\x1b[12~"):          # F2: keyboard pointer on/off
                self.ptr = None if self.ptr else [self.cols // 2, self.rows // 2]
                continue
            if k in ("\x1bOR", "\x1b[13~"):          # F3: the next look
                self.look = self.looks[(self.looks.index(self.look) + 1) % len(self.looks)]
                self.status = "Look: " + LOOKS[self.look][3]
                try:                                # remember it for next time
                    with open(self.look_file, "w") as f:
                        f.write(self.look + "\n")
                except OSError:
                    pass
                self.resize()
                continue
            if self.ptr and self.address is None and self.pointer_key(k):
                continue
            if self.address is not None:            # typing an address
                if k == "\r":
                    url, self.address = to_url(self.address), None
                    self.go(url)
                elif k == "\x1b":
                    self.address = None
                elif k in ("\x7f", "\x08"):
                    self.address = self.address[:-1]
                elif k == "\x16":                   # Ctrl+V: paste (the first line)
                    self.address += (clip_get().strip().splitlines() or [""])[0]
                elif k.isprintable() and len(k) == 1:
                    self.address += k
                continue
            if k == "\x0c":                         # Ctrl+L
                self.address = ""
            elif k == "\x16":                       # Ctrl+V: paste
                self.paste()
            elif k == "\x12":                       # Ctrl+R
                self.c.send("Page.reload")
            elif k in ("\x1b[1;3D", "\x02"):        # Alt+Left, Ctrl+B
                self.history(-1)
            elif k in ("\x1b[1;3C", "\x06"):        # Alt+Right, Ctrl+F
                self.history(1)
            elif k in self.KEYS or (len(k) == 1 and (k.isprintable() or k == " ")):
                self.status = ""
                self.key(k)
        return True


def find_browser():
    for name in BROWSERS:
        exe = shutil.which(name)
        if exe:
            return exe
    return None


def main():
    args = sys.argv[1:]
    if args[:1] in (["-h"], ["--help"]):
        print(__doc__ or open(__file__).read().split("\nimport")[0])
        return 0
    exe = find_browser()
    if not exe:
        print("bobweb needs Chromium (or Google Chrome) to show pages.\n"
              "Install it with:  sudo apt install chromium")
        return 1
    if not sys.stdout.isatty():
        print("bobweb needs a terminal.")
        return 1
    private = "--private" in args
    args = [a for a in args if a != "--private"]
    url = to_url(" ".join(args)) if args else START
    chrome = Chrome(exe, private)
    screen = Screen()                              # (BoBOS's real screen, if we're on it)
    mouse = Mouse(screen.w) if screen.proc else None   # (and its mice and touchpads)
    old = termios.tcgetattr(0)
    try:
        tty.setraw(0)
        os.write(1, b"\x1b[?1049h\x1b[?25l\x1b[?1003h\x1b[?1006h\x1b[2J")   # own screen, mouse on (1003: also just moving)
        term = detect_terminal()
        # open a tab and take control of it
        done = []
        chrome.send("Target.createTarget", {"url": "about:blank"}, lambda r: done.append(r["targetId"]), tab=False)
        chrome.wait_for(done)
        if not done:
            raise RuntimeError("Chromium didn't start")
        att = []
        chrome.send("Target.attachToTarget", {"targetId": done[0], "flatten": True},
                    lambda r: att.append(r["sessionId"]), tab=False)
        chrome.wait_for(att)
        chrome.session = att[0]
        web = BoBWeb(chrome, term, screen)
        web.own_mouse = bool(mouse and mouse.devs)  # (else bobmouse's codes move the pointer)
        # Headless Chromium tells websites "HeadlessChrome", and gives them an empty list of
        # "brands" (normal Chrome says e.g. Chromium 131). Some sites (like Google's login)
        # then refuse it. So it introduces itself like a normal Chromium.
        ver = []
        chrome.send("Browser.getVersion", {}, lambda r: ver.append(r), tab=False)
        chrome.wait_for(ver, 5)
        if ver:
            ua = ver[0].get("userAgent", "").replace("HeadlessChrome", "Chrome")
            full = ver[0].get("product", "/0").split("/")[-1]              # like 131.0.6778.85
            major = full.split(".")[0]
            names = ["Chromium"] + (["Google Chrome"] if "chrome" in os.path.basename(exe) else [])
            brands = [{"brand": "Not_A Brand", "version": "24"}] + [{"brand": n, "version": major} for n in names]
            full_list = [{"brand": "Not_A Brand", "version": "24.0.0.0"}] + [{"brand": n, "version": full} for n in names]
            chrome.send("Emulation.setUserAgentOverride", {
                "userAgent": ua, "platform": "Linux x86_64",
                "userAgentMetadata": {"brands": brands, "fullVersionList": full_list, "fullVersion": full,
                                      "platform": "Linux", "platformVersion": "", "architecture": "x86",
                                      "bitness": "64", "model": "", "mobile": False, "wow64": False}})
        chrome.send("Page.enable")
        web.resize()
        web.go(url)
        if private:
            web.status = "Private: nothing is kept after you quit"
        elif term[1] and not term[0] and not web.img2sixel:
            web.status = "Your terminal can show real pixels!  sudo apt install libsixel-bin  then F3"
        resized = []
        signal.signal(signal.SIGWINCH, lambda *a: resized.append(1))
        last_draw = 0.0
        while True:
            try:
                ready = select.select([0, chrome.r_ev] + (mouse.fds() if mouse else []),
                                      [], [], 0.05)[0]
            except InterruptedError:
                ready = []
            if resized:
                resized.clear()
                web.resize()
            if chrome.r_ev in ready:
                for m in chrome.read():
                    web.on_message(m)
            for fd in ready:
                if mouse and fd in mouse.devs:
                    web.mouse_moved(mouse.read(fd))
            if 0 in ready:
                if not web.typed(os.read(0, 4096)):
                    break
            if web.words_due and time.time() >= web.words_due:
                web.ask_words()
            if time.time() - last_draw > 0.05:      # at most 20 pictures a second
                web.draw()
                last_draw = time.time()
    except EOFError:
        pass
    except RuntimeError as e:
        failed = str(e)
    finally:
        termios.tcsetattr(0, termios.TCSADRAIN, old)
        if "web" in locals():
            web.clear_pictures()
        # (\x1b[2J: clear, so the text screen also paints over fbdraw's pixels)
        os.write(1, b"\x1b[?1003l\x1b[?1000l\x1b[?1006l\x1b[0m\x1b[2J\x1b[?25h\x1b[?1049l")
        screen.close()
        if screen.proc and os.path.exists(MOUSE_PAUSED):
            try:
                os.remove(MOUSE_PAUSED)              # bobmouse can go on
            except OSError:
                pass
        chrome.close()
    if "failed" in locals():
        # tell what went wrong, with Chromium's last words
        print("bobweb: " + failed + ". Chromium said:")
        try:
            lines = open(chrome.log_path, errors="replace").read().splitlines()
        except OSError:
            lines = []
        print("\n".join("  " + l for l in lines[-12:]) or "  (nothing)")
        print("(all of it is in " + chrome.log_path + ")")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
