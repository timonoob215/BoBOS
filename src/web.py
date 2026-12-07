#!/bin/python3
# web - BoB's text browser: web pages as plain text, no pictures.
#
#   web                    start page (type words to search)
#   web wikipedia.org      open an address
#   web how do volcanos work   search for words
#
# While reading a page:
#   Enter = next part of the page    p = previous part
#   a number = open that link [3]    b = back
#   g = go to an address             s or words = search
#   r = reload                       q = quit
#
# How it works: it downloads the page's HTML, keeps only the text, headings
# and links (lib/bobhtml.py), and wraps it to fit the screen.
# Want to click around instead? Try "browse".
import sys
import urllib.parse

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, C, D, G, N, NO, R, Y, cols, rows, show, need_network, thinking, line_editing
from bobhtml import SEARCH, fetch, to_address

def layout(page, width):
    """Wrap the blocks into screen lines, with colors for headings and links."""
    import textwrap
    out = []
    for style, text in page.blocks:
        if style == "pre":
            for l in text.splitlines():
                out.append(D + l[:width] + N)
            out.append("")
            continue
        if style == "hr":
            out.append(D + "─" * min(width, 40) + N)
            continue
        plain = text.replace("\x01", "").replace("\x02", "")
        for l in textwrap.wrap(plain, width) or [""]:
            out.append(l)
        # color: links green (between \x01..\x02), numbers yellow, headings bold cyan
        n = len(textwrap.wrap(plain, width) or [""])
        colored = colorize(text, width)
        out[-n:] = colored if len(colored) == n else out[-n:]
        if style == "h":
            out[-n:] = [C + B + l + N for l in out[-n:]]
            out.insert(len(out) - n, "")
        if style != "li":                       # list items stay together
            out.append("")
    while out and out[-1] == "":
        out.pop()
    return out


def colorize(text, width):
    """Same wrapping as textwrap, but with links in green."""
    import textwrap
    plain = text.replace("\x01", "").replace("\x02", "")
    lines = textwrap.wrap(plain, width) or [""]
    # mark which characters of the plain text are inside a link
    inside, marks = False, []
    for ch in text:
        if ch == "\x01":
            inside = True
        elif ch == "\x02":
            inside = False
        else:
            marks.append(inside)
    out, pos = [], 0
    for line in lines:
        start = plain.find(line, pos)
        if start < 0:
            return lines
        s = ""
        for k, ch in enumerate(line):
            link = marks[start + k] if start + k < len(marks) else False
            s += (G + ch + N) if link else ch
        s = s.replace(N + G, "")
        out.append(highlight_numbers(s))
        pos = start + len(line)
    return out


def highlight_numbers(s):
    import re
    return re.sub(r"\[(\d+)\]", Y + r"[\1]" + N, s)


def home():
    show([B + "BoB's text browser" + N,
          "Type words to search, or an address",
          "like wikipedia.org.",
          D + "Links get numbers: type 3 to open [3]." + N,
          D + "b = back   q = quit" + N], "happy", size=8)


def main():
    if not need_network():
        return 1
    line_editing("web")     # arrow keys, and up = what you typed before
    history = []            # (url, page, top line)
    url = to_address(" ".join(sys.argv[1:])) if sys.argv[1:] else None
    page, lines, top = None, [], 0
    if not url:
        home()
    while True:
        if url:
            print(D + "loading " + url + " ..." + N)
            try:
                final, new = thinking("loading " + url[:50], fetch, url)
                if page:
                    history.append((page_url, page, top))
                page, page_url, top = new, final, 0
                lines = layout(page, max(30, cols() - 1))
            except RuntimeError as e:
                show([R + "BoB couldn't open it:" + N, str(e)], "sad", size=8)
            url = None
        if page:
            height = max(5, rows() - 4)
            print("\033[2J\033[H", end="")          # clear the screen
            print(B + G + "BoB " + N + B + page.title[: cols() - 6] + N)
            print(D + page_url[: cols() - 1] + N)
            for l in lines[top: top + height]:
                print(l)
            more = top + height < len(lines)
            left = "%d%%" % min(100, (top + height) * 100 // max(1, len(lines)))
            hint = ("Enter=more  p=up  " if more else "") + "number=link  b=back  g=address  s=search  q=quit"
            print(D + "-- " + left + " -- " + hint + N)
        try:
            cmd = input(B + "web> " + N).strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if cmd == "" and page:
            if top + max(5, rows() - 4) < len(lines):
                top += max(5, rows() - 4)
        elif cmd == "p" and page:
            top = max(0, top - max(5, rows() - 4))
        elif cmd in ("q", "quit", "exit"):
            break
        elif cmd == "b":
            if history:
                page_url, page, top = history.pop()
                lines = layout(page, max(30, cols() - 1))
            else:
                print("Nothing to go back to.")
        elif cmd == "r" and page:
            url, page = page_url, None
        elif cmd.isdigit() and page:
            n = int(cmd)
            if 1 <= n <= len(page.links):
                url = page.links[n - 1]
            else:
                print("No link [%d] on this page." % n)
        elif cmd == "g":
            addr = input("address: ").strip()
            if addr:
                url = to_address(addr if "." in addr else addr + ".com")
        elif cmd == "s":
            words = input("search: ").strip()
            if words:
                url = SEARCH + urllib.parse.quote_plus(words)
        elif cmd:
            url = to_address(cmd)


if __name__ == "__main__":
    sys.exit(main())
