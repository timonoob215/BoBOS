#!/bin/python3
# browse-lite - BoB's own small clickable browser (in the terminal, no
# pictures, no JavaScript). "browse" uses it when ELinks isn't installed
# (see addbrowser.sh).
#
#   browse-lite                 start page
#   browse-lite wikipedia.org   open an address (or type words to search)
#
#   arrow keys   move the pointer        Enter   click what's under it
#   Tab          jump to the next link   PgUp/PgDn or space   scroll
#   g            type an address/search  b / f   back / forward
#   r            reload                  q       quit
#   The mouse works too: click links and buttons, scroll with the wheel.
#
# How it works: the terminal is put in "raw" mode, so every key arrives right
# away (arrow keys come as little codes like ESC [ A). We also ask the terminal
# to report mouse clicks ("mouse mode": ESC [ ? 1000 h). Then we draw the whole
# screen ourselves with ANSI codes, and remember where every link is on it.
import os
import re
import select
import sys
import termios
import tty

sys.path.insert(0, "/usr/lib/bobos")
from bobface import need_network
from bobhtml import Page, fetch, to_address

# colors (ANSI): bar = black on green, link = green underlined ...
RESET = "\033[0m"
STYLE = {
    "bar": "\033[30;42m", "button": "\033[1;30;42m", "addr": "\033[30;47m",
    "title": "\033[1m", "link": "\033[32;4m", "linkhot": "\033[1;30;42m",
    "h": "\033[1;36m", "pre": "\033[2m", "": "", "status": "\033[30;42m",
    "pointer": "\033[7m", "error": "\033[1;31m",
}

HOME_HTML = """<title>BoB's browser</title>
<h1>Hi! This is BoB's browser.</h1>
<p>Move the pointer with the arrow keys and press Enter to click a link
or a button. You can also click with the mouse and scroll with the wheel.</p>
<p>To search or go to a website: click the white address box at the top
(or press g), type, and press Enter.</p>
<h2>Try these</h2>
<ul>
<li><a href="https://lite.duckduckgo.com/lite/">DuckDuckGo Lite</a> (search)</li>
<li><a href="https://en.m.wikipedia.org/wiki/Special:Random">A random Wikipedia page</a></li>
<li><a href="https://text.npr.org/">NPR News (text version)</a></li>
<li><a href="https://lite.cnn.com/">CNN Lite</a></li>
</ul>
<p>Keys: Tab = next link, b = back, f = forward, r = reload, q = quit.</p>"""


# ---------------- the terminal ----------------
class Terminal:
    def __init__(self):
        self.fd = sys.stdin.fileno()
        self.old = termios.tcgetattr(self.fd)

    def __enter__(self):
        tty.setraw(self.fd)
        # other screen, hide the real cursor, report mouse clicks (SGR format)
        self.write("\033[?1049h\033[?25l\033[?1000h\033[?1006h")
        return self

    def __exit__(self, *a):
        self.write("\033[?1000l\033[?1006l\033[?25h\033[?1049l")
        termios.tcsetattr(self.fd, termios.TCSADRAIN, self.old)

    def write(self, s):
        os.write(sys.stdout.fileno(), s.encode("utf-8", "replace"))

    def read(self, timeout=None):
        r, _, _ = select.select([self.fd], [], [], timeout)
        return os.read(self.fd, 256).decode("utf-8", "replace") if r else ""

    def size(self):
        """Columns and rows. A serial console doesn't know its size, so we move
        the cursor far away and ask the terminal where it ended up."""
        try:
            c, r = os.get_terminal_size(self.fd)
            if c > 10 and r > 5:
                return c, r
        except OSError:
            pass
        self.write("\033[s\033[999;999H\033[6n\033[u")
        answer = ""
        for _ in range(10):
            answer += self.read(0.2)
            m = re.search(r"\033\[(\d+);(\d+)R", answer)
            if m:
                return int(m.group(2)), int(m.group(1))
        return 80, 24

    def keys(self, data):
        """Turn what the terminal sends into a list of keys / mouse events."""
        out, i = [], 0
        names = {"A": "up", "B": "down", "C": "right", "D": "left", "H": "home", "F": "end",
                 "Z": "backtab", "5~": "pgup", "6~": "pgdn", "1~": "home", "4~": "end", "3~": "delete"}
        while i < len(data):
            ch = data[i]
            if ch == "\033":
                m = re.match(r"\033\[<(\d+);(\d+);(\d+)([Mm])", data[i:])           # mouse
                if m:
                    out.append(("mouse", int(m.group(1)), int(m.group(2)) - 1,
                                int(m.group(3)) - 1, m.group(4) == "M"))
                    i += m.end()
                    continue
                m = re.match(r"\033[\[O]([0-9;]*[A-Za-z~])", data[i:])
                if m:
                    code = m.group(1).split(";")[-1] if ";" in m.group(1) else m.group(1)
                    out.append(names.get(code, "?"))
                    i += m.end()
                    continue
                out.append("esc")
            elif ch in "\r\n":
                out.append("enter")
            elif ch == "\t":
                out.append("tab")
            elif ch in "\x7f\x08":
                out.append("backspace")
            elif ch == "\x03":
                out.append("quit")
            else:
                out.append(ch)
            i += 1
        return out


# ---------------- turning a page into screen lines ----------------
def tokens(text):
    """Split a text block (links marked with \\x01 ... \\x02[n]) into (word, link) pairs."""
    out = []
    for part in re.split(r"(\x01.*?\x02\[\d+\])", text, flags=re.S):
        m = re.match(r"\x01(.*?)\x02\[(\d+)\]", part, flags=re.S)
        link, words = (int(m.group(2)) - 1, m.group(1)) if m else (None, part)
        for w in words.split():
            out.append((w.replace("\x01", "").replace("\x02", ""), link))
    return out


def layout(page, width):
    """Lines of (text, link number or None, style) pieces."""
    lines, prev = [], ""
    for style, text in page.blocks:
        if prev == "li" and style != "li" and lines and lines[-1]:
            lines.append([])                          # space after a list
        prev = style
        if style == "pre":
            for l in text.replace("\x01", "").replace("\x02", "").splitlines():
                lines.append([(l[:width], None, "pre")])
            lines.append([])
            continue
        if style == "hr":
            lines.append([("─" * min(width, 40), None, "pre")])
            continue
        if style == "h" and lines and lines[-1]:     # a blank line before headings
            lines.append([])
        cur, used = [], 0
        for word, link in tokens(text):
            word = word[:width]
            need = len(word) + (1 if cur else 0)
            if used + need > width:
                lines.append(cur)
                cur, used, need = [], 0, len(word)
            if cur and word[:1] in ".,;:!?)]":         # no space before punctuation
                need -= 1
            elif cur:                                 # the space between words
                prev_link = cur[-1][1]
                cur.append((" ", link if link is not None and link == prev_link else None, style))
            cur.append((word, link, style))
            used += need
        if cur:
            lines.append(cur)
        if style != "li":
            lines.append([])
    while lines and not lines[-1]:
        lines.pop()
    return lines


# ---------------- the browser ----------------
class Browser:
    def __init__(self, term, first):
        self.t = term
        self.w, self.h = term.size()
        self.back, self.fwd = [], []
        self.url, self.page, self.lines = "about:home", None, []
        self.top = 0                 # first page line on screen
        self.px, self.py = 2, 3      # the pointer (column, screen row)
        self.status = ""
        self.editing = None          # text in the address box while typing
        self.buttons = {}
        if first:
            self.open(to_address(first), remember=False)
        else:
            self.home(remember=False)

    # pages
    def show_page(self, url, page):
        self.url, self.page = url, page
        self.lines = layout(page, self.w - 2)
        self.top = 0
        self.py = 2
        self.px = min(self.px, self.w - 1)

    def home(self, remember=True):
        page = Page("about:home")
        page.feed(HOME_HTML)
        page.close()
        page.flush()
        page.title = "BoB's browser"
        if remember and self.page:
            self.back.append((self.url, self.page, self.top))
        self.show_page("about:home", page)

    def open(self, url, remember=True):
        self.status = "Loading " + url + " ..."
        self.draw()
        try:
            final, page = fetch(url)
        except RuntimeError as e:
            final, page = url, Page(url)
            page.blocks = [("h", "BoB couldn't open this page"), ("", str(e)),
                           ("", "Check the address, or the network (type net in BoBOS).")]
            page.title = "Couldn't open it"
        if remember and self.page:
            self.back.append((self.url, self.page, self.top))
            self.fwd.clear()
        self.show_page(final, page)
        self.status = ""

    def go_back(self):
        if self.back:
            self.fwd.append((self.url, self.page, self.top))
            url, page, top = self.back.pop()
            self.show_page(url, page)
            self.top = top

    def go_forward(self):
        if self.fwd:
            self.back.append((self.url, self.page, self.top))
            url, page, top = self.fwd.pop()
            self.show_page(url, page)
            self.top = top

    # what is where on the screen
    def body_rows(self):
        return self.h - 3            # row 0 = buttons, row 1 = title, last row = status

    def link_at(self, x, row):
        """The link under screen position (x, row), or None."""
        i = self.top + row - 2
        if row < 2 or row >= 2 + self.body_rows() or not 0 <= i < len(self.lines):
            return None
        col = 1
        for text, link, style in self.lines[i]:
            if col <= x < col + len(text):
                return link
            col += len(text)
        return None

    def link_positions(self):
        """Every link's first spot: [(page line, column, link)]"""
        out = []
        for i, line in enumerate(self.lines):
            col, last = 1, None
            for text, link, style in line:
                if link is not None and link != last:
                    out.append((i, col, link))
                last = link
                col += len(text)
        return out

    # drawing
    def draw(self):
        w, h = self.w, self.h
        out = ["\033[H"]
        # row 0: buttons and the address box
        bar = ""
        self.buttons = {}
        for name, label in (("back", " ◀ "), ("fwd", " ▶ "), ("reload", " ⟳ "), ("home", " ⌂ ")):
            self.buttons[name] = (len(bar), len(bar) + len(label))
            bar += label
        addr_w = max(10, w - len(bar) - 8)
        text = self.editing if self.editing is not None else ("" if self.url == "about:home" else self.url)
        shown = text[-(addr_w - 2):] if self.editing is not None else text[: addr_w - 2]
        self.buttons["addr"] = (len(bar) + 1, len(bar) + 1 + addr_w)
        row0 = [(c, "button") for c in bar] + [(" ", "bar")]
        row0 += [(c, "addr") for c in (" " + shown).ljust(addr_w)]
        row0 += [(c, "bar") for c in " BoB ".ljust(w - len(row0))]
        rows = [row0[:w]]
        # row 1: the page's title
        title = self.page.title if self.page else ""
        rows.append([(c, "title") for c in (" " + title)[:w].ljust(w)])
        # the page
        hot = self.link_at(self.px, self.py) if self.editing is None else None
        for r in range(self.body_rows()):
            i = self.top + r
            cells = [(" ", "")]
            if i < len(self.lines):
                for text, link, style in self.lines[i]:
                    st = ("linkhot" if link == hot else "link") if link is not None else style
                    cells += [(c, st) for c in text]
            cells = (cells + [(" ", "")] * w)[:w]
            rows.append(cells)
        # last row: where a link goes, or help
        if self.status:
            msg = self.status
        elif self.editing is not None:
            msg = " Type an address or words to search. Enter = go, Esc = cancel"
        elif hot is not None:
            msg = " -> " + self.page.links[hot]
        else:
            more = "more below, PgDn" if self.top + self.body_rows() < len(self.lines) else "end"
            msg = " arrows: move  Enter: click  Tab: next link  g: address  b: back  q: quit  (%s)" % more
        rows.append([(c, "status") for c in msg[:w].ljust(w)])
        # the pointer
        if self.editing is None and 0 <= self.py < len(rows) and 0 <= self.px < w:
            c, st = rows[self.py][self.px]
            rows[self.py][self.px] = (c, st + "+pointer")
        # turn cells into text with as few color codes as possible
        for y, cells in enumerate(rows):
            out.append("\033[%d;1H" % (y + 1))
            cur = None
            for c, st in cells:
                if st != cur:
                    codes = RESET + "".join(STYLE.get(s, "") for s in st.split("+"))
                    out.append(codes)
                    cur = st
                out.append(c)
            out.append(RESET)
        if self.editing is not None:              # show a real cursor in the address box
            x = self.buttons["addr"][0] + 2 + min(len(self.editing), self.buttons["addr"][1] - self.buttons["addr"][0] - 2)
            out.append("\033[1;%dH\033[?25h" % min(w, x))
        else:
            out.append("\033[?25l")
        self.t.write("".join(out))

    # actions
    def scroll(self, n):
        most = max(0, len(self.lines) - self.body_rows())
        self.top = max(0, min(most, self.top + n))

    def move(self, dx, dy):
        self.px = max(0, min(self.w - 1, self.px + dx))
        y = self.py + dy
        if y >= 2 + self.body_rows():                 # pointer went below: scroll down
            self.scroll(1)
            y = 1 + self.body_rows()
        elif y < 2 and dy < 0 and self.top > 0:      # above the page: scroll up
            self.scroll(-1)
            y = 2
        self.py = max(0, min(self.h - 2, y))

    def next_link(self, step):
        here = (self.top + self.py - 2, self.px)
        spots = self.link_positions()
        if not spots:
            return
        if step > 0:
            later = [s for s in spots if (s[0], s[1]) > here]
            line, col, _ = later[0] if later else spots[0]
        else:
            earlier = [s for s in spots if (s[0], s[1]) < here]
            line, col, _ = earlier[-1] if earlier else spots[-1]
        if not self.top <= line < self.top + self.body_rows():
            self.top = max(0, min(line - self.body_rows() // 3, max(0, len(self.lines) - self.body_rows())))
        self.py, self.px = line - self.top + 2, col

    def click(self, x, y):
        if y == 0:
            for name, (a, b) in self.buttons.items():
                if a <= x < b:
                    if name == "back":
                        self.go_back()
                    elif name == "fwd":
                        self.go_forward()
                    elif name == "reload":
                        self.home(False) if self.url == "about:home" else self.open(self.url, remember=False)
                    elif name == "home":
                        self.home()
                    elif name == "addr":
                        self.editing = ""
            return
        link = self.link_at(x, y)
        if link is not None:
            self.open(self.page.links[link])

    def edit_key(self, k):
        if k == "enter":
            text, self.editing = self.editing.strip(), None
            if text:
                self.open(to_address(text))
        elif k == "esc":
            self.editing = None
        elif k == "backspace":
            self.editing = self.editing[:-1]
        elif isinstance(k, str) and len(k) == 1 and k.isprintable():
            self.editing += k

    def run(self):
        while True:
            self.draw()
            data = self.t.read()
            if not data:
                continue
            while True:                               # escape codes can arrive in pieces
                more = self.t.read(0.02)
                if not more:
                    break
                data += more
            for k in self.t.keys(data):
                if k == "quit":
                    return
                if isinstance(k, tuple):              # mouse
                    _, btn, x, y, press = k
                    if btn == 64:
                        self.scroll(-3)
                    elif btn == 65:
                        self.scroll(3)
                    elif btn == 0 and press:
                        self.editing = None
                        self.px, self.py = x, y
                        self.click(x, y)
                    continue
                if self.editing is not None:
                    self.edit_key(k)
                    continue
                if k == "q":
                    return
                elif k == "up":
                    self.move(0, -1)
                elif k == "down":
                    self.move(0, 1)
                elif k == "left":
                    self.move(-1, 0)
                elif k == "right":
                    self.move(1, 0)
                elif k in ("pgdn", " "):
                    self.scroll(self.body_rows() - 2)
                elif k == "pgup":
                    self.scroll(-(self.body_rows() - 2))
                elif k == "home":
                    self.top = 0
                elif k == "end":
                    self.scroll(len(self.lines))
                elif k == "tab":
                    self.next_link(1)
                elif k == "backtab":
                    self.next_link(-1)
                elif k == "enter":
                    self.click(self.px, self.py)
                elif k in ("b", "backspace"):
                    self.go_back()
                elif k == "f":
                    self.go_forward()
                elif k == "r":
                    self.click(self.buttons["reload"][0], 0)
                elif k in ("g", "/"):
                    self.editing = ""


def main():
    if not sys.stdin.isatty():
        print("browse needs a terminal")
        return 1
    if not need_network():
        return 1
    first = " ".join(sys.argv[1:])
    with Terminal() as t:
        Browser(t, first).run()


if __name__ == "__main__":
    sys.exit(main())
