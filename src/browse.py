#!/bin/python3
# browse - the web browser. It uses the best one that is installed:
#   1. bobweb: BoB's own real Chrome inside the terminal (pictures, modern
#      sites, the mouse). Needs Chromium: sudo apt install chromium
#   1b. carbonyl: another real Chrome in the terminal (browse --carb).
#       Used by itself only if bobweb can't run (no Chromium).
#   2. Firefox via browsh: full JavaScript (Gmail...)   -> addfirefox.sh
#   3. ELinks: small, no JavaScript                     -> addbrowser.sh
#   4. browse-lite: BoB's own tiny browser (always there)
# (2 and 3 get BoB's keyboard pointer on top, see below. bobweb and carbonyl
# have their own mouse support, so they run by themselves.)
#
#   browse                  start page
#   browse wikipedia.org    open an address
#   browse cats             search for "cats"
#   browse --carb ...       use carbonyl instead of bobweb
#   browse --text ...       skip bobweb and carbonyl (use Firefox/ELinks like before)
#   browse --light ...      use ELinks even if Firefox is installed
#   browse --lite ...       use browse-lite
#
# POINTER mode (the start):
#   arrows       move the pointer (shift + arrows: faster)
#   Enter        click            PgUp / PgDn   scroll
#   letters      start typing (switches to TYPING mode)
# TYPING mode: every key goes to the browser, so its own keys work too:
#   Firefox (browsh): Ctrl+L = address bar, Ctrl+T = new tab, Ctrl+W = close
#     tab, Backspace = back
#   ELinks: g = go to address, t = new tab, < > = switch tabs, c = close tab,
#     arrows = jump between links, Esc = ELinks's menu, q = quit ELinks
#   F2           switch between POINTER and TYPING
#   Ctrl+Q       quit
# The mouse works too.
#
# How it works: ELinks runs inside a "pseudo-terminal" (pty) that this
# program owns. Everything ELinks draws passes through us to the screen;
# everything you type passes through us to ELinks. In POINTER mode we turn
# arrow keys into a position, and Enter into a fake mouse click sent to ELinks
# in the same format your terminal uses for a real one. The pointer is the
# terminal's own cursor, so it never paints over the page.
import fcntl
import os
import pty
import re
import select
import signal
import struct
import sys
import termios
import tty

ELINKS = "/usr/bin/elinks"
BROWSH = "/usr/bin/browsh"
# BoBOS keeps Firefox in /opt/firefox (addfirefox.sh); Linux Mint in /usr/lib/firefox (BoBSH)
FIREFOX = next((f for f in ("/opt/firefox/firefox", "/usr/lib/firefox/firefox")
                if os.path.exists(f)), "/opt/firefox/firefox")
# ELinks's safety settings, given every time (so they also hold in BoBSH on
# Mint, where there is no BoBOS settings file): check certificates, prefer
# https, don't tell sites where you came from
ELINKS_SAFE = ["-eval", "set connection.ssl.cert_verify = 1",
               "-eval", 'set connection.ssl.trusted_ca_file = "/etc/ssl/certs/ca-certificates.crt"',
               "-eval", "set connection.ssl.https_by_default = 1",
               "-eval", "set protocol.http.referer.policy = 0"]
F2 = b"\x1bOQ"
CTRL_Q = b"\x11"
ARROWS = {b"A": (0, -1), b"B": (0, 1), b"C": (1, 0), b"D": (-1, 0)}
START = "https://lite.duckduckgo.com/lite/"
START_FULL = "https://duckduckgo.com/"         # carbonyl can show the full DuckDuckGo


def carbonyl_path():
    """carbonyl, if it's installed (on the PATH or in ~/.local/bin), else None"""
    import shutil
    found = shutil.which("carbonyl")
    if found:
        return found
    home = os.path.expanduser("~/.local/bin/carbonyl")
    return home if os.access(home, os.X_OK) else None


def size(fd):
    """Columns and rows. A serial console (QEMU in run.sh) doesn't know its
    size, so we move the cursor far away and ask where it ended up."""
    try:
        c, r = os.get_terminal_size(fd)
        if c > 10 and r > 5:
            return c, r
    except OSError:
        pass
    os.write(1, b"\0337\033[999;999H\033[6n\0338")
    answer = b""
    for _ in range(10):
        if select.select([fd], [], [], 0.2)[0]:
            answer += os.read(fd, 64)
            m = re.search(rb"\033\[(\d+);(\d+)R", answer)
            if m:
                return int(m.group(2)), int(m.group(1))
    return 80, 24


class Pointer:
    """Runs a program in a pty and adds the keyboard pointer."""

    def __init__(self, argv, own_quit=False):
        # own_quit: the program quits by itself with Ctrl+Q (browsh does, and
        # then also stops Firefox properly), so we pass Ctrl+Q on to it
        # raw mode first: keys (and the terminal's answer about its size)
        # arrive one by one, without being shown on the screen
        self.old = termios.tcgetattr(0)
        tty.setraw(0)
        self.cols, self.rows = size(0)
        self.x, self.y = self.cols // 2, self.rows // 2     # pointer, 1-based
        self.typing = False
        self.own_quit = own_quit
        self.sgr = False          # does the program want the new mouse format?
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.environ.setdefault("HOME", "/root")
            os.environ["TERM"] = "xterm-256color"
            os.execv(argv[0], argv)
        # one row smaller than the screen: the bottom row is our help line
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ,
                    struct.pack("HHHH", self.rows - 1, self.cols, 0, 0))

    def send(self, data):
        os.write(self.fd, data)

    def mouse(self, button, release=False):
        """A fake mouse event at the pointer. Two formats exist:
        SGR (new):  ESC [ < button ; x ; y M   (m = release)
        X10 (old):  ESC [ M  then 3 bytes: 32+button, 32+x, 32+y
                    (release = button 3). ELinks uses this one."""
        if self.sgr:
            end = b"m" if release else b"M"
            self.send(b"\x1b[<%d;%d;%d" % (button, self.x, self.y) + end)
        else:
            b = 3 if release else button
            self.send(b"\x1b[M" + bytes([32 + b, 32 + min(self.x, 222), 32 + min(self.y, 222)]))

    def click(self):
        self.mouse(0)
        self.mouse(0, release=True)

    def wheel(self, down):
        for _ in range(3):
            self.mouse(65 if down else 64)

    def status(self):
        """Our help line at the bottom, then the cursor back on the pointer."""
        if self.typing:
            text = " TYPING: keys go to the browser   F2 = pointer   Ctrl+Q = quit"
        else:
            text = " POINTER: arrows move  Enter click  PgUp/PgDn scroll  F2 = typing  Ctrl+Q quit"
        line = text[:self.cols].ljust(self.cols)
        out = b"\0337\x1b[%d;1H\x1b[0;30;42m%s\x1b[0m\0338" % (self.rows, line.encode())
        if not self.typing:      # show the pointer: a blinking block cursor
            out += b"\x1b[%d;%dH\x1b[1 q\x1b[?25h" % (self.y, self.x)
        os.write(1, out)

    def key(self, data):
        """Handle what you typed. Returns False to quit."""
        if CTRL_Q in data:
            if self.own_quit:
                self.send(CTRL_Q)       # it quits; run() ends when it does
                return True
            return False
        if data == F2:
            self.typing = not self.typing
            self.status()
            return True
        if self.typing or data.startswith((b"\x1b[<", b"\x1b[M")):   # typing / real mouse
            self.send(data)
            return True
        m = re.fullmatch(rb"\x1b\[(?:1;(\d))?([ABCD])", data)
        if m:                                           # arrows (shift = 1;2)
            step = 5 if m.group(1) else 1
            dx, dy = ARROWS[m.group(2)]
            self.x = min(max(1, self.x + dx * step * 2), self.cols)
            self.y = min(max(1, self.y + dy * step), self.rows - 1)
        elif data in (b"\r", b"\n"):
            self.click()
        elif data == b"\x1b[5~":
            self.wheel(down=False)
        elif data == b"\x1b[6~":
            self.wheel(down=True)
        elif data[:1].isalnum() or data[:1] in (b" ", b"/", b".", b":", b"<", b">"):
            self.typing = True                          # start typing
            self.send(data)
        else:
            self.send(data)                             # other keys: to the program
        self.status()
        return True

    def run(self):
        try:
            self.status()
            while True:
                # ask the program if it ended (after its own quit)
                try:
                    if os.waitpid(self.pid, os.WNOHANG)[0]:
                        self.pid = 0
                        break
                except ChildProcessError:
                    break
                r, _, _ = select.select([0, self.fd], [], [], 1)
                if self.fd in r:
                    try:
                        out = os.read(self.fd, 65536)
                    except OSError:                     # the program ended
                        break
                    if not out:
                        break
                    if b"\x1b[?1006h" in out:
                        self.sgr = True
                    os.write(1, out)
                    self.status()
                if 0 in r:
                    if not self.key(os.read(0, 1024)):
                        break
        finally:
            if self.pid:
                try:
                    os.kill(self.pid, signal.SIGTERM)
                    os.waitpid(self.pid, 0)
                except OSError:
                    pass
            termios.tcsetattr(0, termios.TCSADRAIN, self.old)
            os.write(1, b"\x1b[0m\x1b[?1000l\x1b[?1006l\x1b[?9l\x1b[?47l"
                        b"\x1b[0 q\x1b[?25h\x1b[2J\x1b[H")


def lite_path():
    """Where browse-lite is: next to this program (BoBSH puts them together in
    /usr/local/lib/bobsh/bin or /usr/lib/bobsh/bin), else on the PATH,
    else /bin (BoBOS)."""
    here = os.path.join(os.path.dirname(os.path.realpath(sys.argv[0])), "browse-lite")
    if os.access(here, os.X_OK):
        return here
    import shutil
    return shutil.which("browse-lite") or "/bin/browse-lite"


def bobweb_path():
    """bobweb (next to us, or on the PATH), but only if a Chromium is there for it"""
    import shutil
    if not any(shutil.which(b) for b in ("chromium", "chromium-browser", "google-chrome",
                                         "google-chrome-stable", "brave-browser")):
        return None
    here = os.path.join(os.path.dirname(os.path.realpath(sys.argv[0])), "bobweb")
    if os.access(here, os.X_OK):
        return here
    return shutil.which("bobweb")


def main():
    args = sys.argv[1:]
    light = args[:1] == ["--light"]
    text = "--text" in args
    carb = "--carb" in args
    args = [a for a in args if a not in ("--light", "--text", "--bob", "--carb")]
    simple = light or text or args[:1] == ["--lite"]   # asked for a simpler browser
    bobweb = bobweb_path()
    carbonyl = carbonyl_path()
    if carb and not carbonyl:
        print("carbonyl isn't installed, so I'll use bobweb.")
    # bobweb first (unless you asked for carbonyl and it's there)
    if bobweb and not simple and not (carb and carbonyl):
        os.execv(bobweb, ["bobweb"] + args)
    if carbonyl and not (light or text or args[:1] == ["--lite"]):
        # a real Chrome in the terminal: give it the address (or a search) and step aside
        if args and len(args) == 1 and "." in args[0] and " " not in args[0]:
            url = args[0] if "://" in args[0] else "https://" + args[0]
        elif args:
            url = START_FULL + "?q=" + "+".join(args)
        else:
            url = START_FULL
        # Chrome won't start as root (BoBOS is root) unless its sandbox is off
        extra = ["--no-sandbox"] if os.geteuid() == 0 else []
        os.execv(carbonyl, ["carbonyl"] + extra + [url])
    have_firefox = os.path.exists(BROWSH) and os.path.exists(FIREFOX)
    if args[:1] == ["--lite"] or not (have_firefox or os.path.exists(ELINKS)):
        os.execv(lite_path(), ["browse-lite"] + [a for a in args if a != "--lite"])
    if args and len(args) == 1 and "." in args[0] and " " not in args[0]:
        url = args[0] if "://" in args[0] else "https://" + args[0]
    elif args:                                          # words: search them
        url = START + "?q=" + "+".join(args)
    else:
        url = START
    if have_firefox and not (light and os.path.exists(ELINKS)):
        # /dev/shm is shared memory that Firefox's parts talk through
        os.makedirs("/dev/shm", exist_ok=True)
        Pointer([BROWSH, "--firefox.path", FIREFOX, "--startup-url", url],
                own_quit=True).run()
        # in case Firefox was left behind
        os.system("pkill -f /opt/firefox/ >/dev/null 2>&1")
    else:
        Pointer([ELINKS] + ELINKS_SAFE + [url]).run()


if __name__ == "__main__":
    sys.exit(main())
