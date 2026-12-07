#!/bin/python3
# bobmouse - the mouse (and touchpad) for all of BoBOS. src/init starts it.
#
# BoBOS has no desktop, so nobody shows a mouse pointer or tells programs
# where you clicked. bobmouse does both, a bit like the old "gpm" program:
#
#  1. It reads every mouse and touchpad straight from Linux (/dev/input/eventN,
#     see Mouse below).
#  2. The pointer: it asks Linux's text screen to light up the letter under the
#     mouse (the "selection pointer" of TIOCLINUX). Linux draws it itself.
#  3. Clicks and the wheel: it types them into the screen as the codes a real
#     terminal sends for the mouse (ESC [ < button ; column ; row M). tmux,
#     which BoBOS's screen runs in (see src/lib/tmux.conf), reads them and:
#       - gives them to the program, if it uses the mouse (draw, bobvolume,
#         view, games...);
#       - the wheel in the shell: scrolls back what scrolled off the screen;
#       - the wheel in other full-screen programs: works like the ↑ ↓ keys;
#       - drag in the shell: selects text; right click: pastes it.
#
# bobweb draws its own arrow on its pictures, so while it runs it makes the
# file /run/bobos/mouse-paused and bobmouse waits.
import fcntl
import glob
import os
import select
import struct
import sys
import termios
import time

TTY = "/dev/tty0"                     # "the screen you're looking at now"
PAUSED = "/run/bobos/mouse-paused"
TIOCLINUX = 0x541C


class Mouse:
    """every mouse and touchpad (the same as in bobweb.py, see there).
    read() gives [(right, up, wheel, buttons), ...]; buttons: 1 left, 2 right, 4 middle."""
    EVENT = struct.Struct("llHHi")
    BUTTONS = {272: 1, 273: 2, 274: 4}
    FINGERS = {325: 1, 333: 2, 334: 3, 335: 4}    # touchpad: 1, 2, 3, 4 fingers on it

    def __init__(self, screen_w):
        self.screen_w = screen_w
        self.devs = {}
        self.buttons = 0
        self.scanned = 0.0
        self.scan()

    def scan(self):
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
                info = fcntl.ioctl(fd, 0x80184540, bytes(24))   # EVIOCGABS(across)
                lo, hi = struct.unpack("6i", info)[1:3]
                if hi > lo:
                    dev["range"] = hi - lo
            except OSError:
                pass
            self.devs[fd] = dev

    def fds(self):
        if time.time() - self.scanned > 2:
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


def screen_size():
    """(width, height) of the screen in pixels, and (columns, rows) of letters"""
    try:
        w, h = open("/sys/class/graphics/fb0/virtual_size").read().strip().split(",")
        w, h = int(w), int(h)
    except (OSError, ValueError):
        w = h = 0
    try:
        with open(TTY) as t:
            rows, cols = struct.unpack("hh", fcntl.ioctl(t, termios.TIOCGWINSZ, b"\0" * 4))
    except OSError:
        rows, cols = 25, 80
    if not w:                                   # (no picture screen: pretend 8 x 16 letters)
        w, h = cols * 8, rows * 16
    return w, h, max(cols, 1), max(rows, 1)


def show_pointer(col, row):
    """Linux lights up the letter at col, row (counted from 1) as the pointer"""
    try:
        fd = os.open(TTY, os.O_RDWR)
        # TIOCLINUX "set selection" (2): from col,row to col,row, mode 3 = pointer
        fcntl.ioctl(fd, TIOCLINUX, struct.pack("=bhhhhh", 2, col, row, col, row, 3))
        os.close(fd)
    except OSError:
        pass


def type_in(text):
    """put text into the screen's keyboard queue, as if it had been typed"""
    try:
        fd = os.open(TTY, os.O_RDWR)
        for ch in text.encode():
            fcntl.ioctl(fd, termios.TIOCSTI, bytes([ch]))
        os.close(fd)
    except OSError:
        pass


def tmux_running():
    """only tmux understands the mouse codes; without it they'd be typed in the shell"""
    return bool(glob.glob("/tmp/tmux-0/*"))


def main():
    if not os.path.exists(TTY):
        return 1
    w, h, cols, rows = screen_size()
    mouse = Mouse(w)
    x, y = w / 2, h / 2
    buttons = 0
    checked = 0.0
    tmux = False
    last_cell = None
    while True:
        ready = select.select(mouse.fds(), [], [], 2)[0]
        if time.time() - checked > 2:          # the screen size or font may change
            checked = time.time()
            w, h, cols, rows = screen_size()
            mouse.screen_w = w
            tmux = tmux_running()
        for fd in ready:
            packets = mouse.read(fd)
            if not packets or os.path.exists(PAUSED) or not tmux:
                buttons = mouse.buttons
                continue
            out = []
            for dx, dy, wheel, b in packets:
                x = min(max(x + dx * 1.5, 0), w - 1)
                y = min(max(y - dy * 1.5, 0), h - 1)
                col = int(x * cols / w) + 1
                row = int(y * rows / h) + 1
                # the codes: ESC [ < button ; col ; row  M (pressed) or m (let go)
                #   button: 0 left, 1 middle, 2 right; +32 = moving while held;
                #   64 = wheel up, 65 = wheel down
                for bit, num in ((1, 0), (4, 1), (2, 2)):
                    if (b ^ buttons) & bit:
                        out.append("\033[<%d;%d;%d%s" % (num, col, row, "M" if b & bit else "m"))
                if b & 1 and (col, row) != last_cell and not (b ^ buttons) & 1:
                    out.append("\033[<32;%d;%dM" % (col, row))     # dragging
                elif not b and (col, row) != last_cell:
                    # just moving (35): tmux only passes it to programs that ask
                    # for it (like bobweb, to show its pointer)
                    out.append("\033[<35;%d;%dM" % (col, row))
                if wheel:
                    for _ in range(abs(int(wheel))):
                        out.append("\033[<%d;%d;%dM" % (64 if wheel < 0 else 65, col, row))
                buttons = b
                if (col, row) != last_cell:
                    last_cell = (col, row)
                    show_pointer(col, row)
            if out:
                type_in("".join(out))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass
