"""bobhtml.py - reading web pages, shared by the browsers "web" and "browse".

fetch(address) downloads a page; Page turns its HTML into text blocks and a
list of links (Python's html.parser does the hard part of reading HTML).
"""
import html
import urllib.error
import urllib.parse
from html.parser import HTMLParser

from bobface import urlopen

SEARCH = "https://lite.duckduckgo.com/lite/?q="
SKIP = {"script", "style", "noscript", "svg", "template", "head", "iframe", "canvas"}
BLOCK = {"p", "div", "section", "article", "header", "footer", "main", "nav", "aside",
         "table", "tr", "form", "ul", "ol", "dl", "blockquote", "figure", "br", "hr",
         "h1", "h2", "h3", "h4", "h5", "h6", "li", "dt", "dd", "pre", "center", "details", "summary"}


class Page(HTMLParser):
    """Turns HTML into a list of text blocks, and collects the links."""

    def __init__(self, base):
        super().__init__(convert_charrefs=True)
        self.base = base
        self.blocks = []          # (style, text)
        self.cur = ""
        self.style = ""
        self.links = []           # addresses; link [1] is links[0]
        self.skip = 0
        self.pre = 0
        self.title = ""
        self.in_title = False
        self.href = None

    def flush(self):
        text = self.cur.strip("\n") if self.style == "pre" else " ".join(self.cur.split())
        if text.strip():
            self.blocks.append((self.style, text))
        self.cur = ""
        self.style = ""

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if tag in SKIP:
            self.skip += 1
            return
        if tag == "title":
            self.in_title = True
        if self.skip:
            return
        if tag in BLOCK:
            self.flush()
        if tag in ("h1", "h2", "h3"):
            self.style = "h"
        elif tag == "li":
            self.style = "li"
            self.cur += "• "
        elif tag == "pre":
            self.pre += 1
            self.style = "pre"
        elif tag == "hr":
            self.blocks.append(("hr", "-" * 20))
        elif tag == "img" and a.get("alt"):
            self.cur += " [picture: %s] " % a["alt"].strip()
        elif tag == "a" and a.get("href") and not a["href"].startswith(("javascript:", "#", "mailto:")):
            self.href = real_url(urllib.parse.urljoin(self.base, a["href"]))
            self.cur += "\x01"                   # link text starts here
        elif tag in ("td", "th"):
            self.cur += "  "

    def handle_endtag(self, tag):
        if tag in SKIP:
            self.skip = max(0, self.skip - 1)
            return
        if tag == "title":
            self.in_title = False
        if self.skip:
            return
        if tag == "a" and self.href:
            self.links.append(self.href)
            self.cur += "\x02[%d]" % len(self.links)   # link text ends, then its number
            self.href = None
        if tag in BLOCK:
            self.flush()
        if tag == "pre":
            self.pre = max(0, self.pre - 1)

    def handle_data(self, data):
        if self.in_title:
            self.title += data
            return
        if not self.skip:
            self.cur += data


def real_url(url):
    """DuckDuckGo's results go through a redirect address; open the real page directly."""
    p = urllib.parse.urlparse(url)
    if "duckduckgo.com" in p.netloc and p.path.startswith("/l/"):
        q = urllib.parse.parse_qs(p.query)
        if "uddg" in q:
            return q["uddg"][0]
    return url


def to_address(text):
    text = text.strip()
    if text.startswith(("http://", "https://")):
        return text
    if " " not in text and "." in text:
        return "https://" + text
    return SEARCH + urllib.parse.quote_plus(text)


def fetch(url):
    """Download a page: (final address, Page) or raise an error with a friendly message."""
    try:
        with urlopen(url, timeout=25) as r:
            final = r.geturl()
            ctype = r.headers.get_content_type()
            charset = r.headers.get_content_charset() or "utf-8"
            data = r.read(3_000_000)
    except urllib.error.HTTPError as e:
        raise RuntimeError("the website said %d (%s)" % (e.code, e.reason))
    except urllib.error.URLError as e:
        raise RuntimeError("can't reach it: %s" % e.reason)
    except (TimeoutError, OSError) as e:
        raise RuntimeError("no answer: %s" % e)
    text = data.decode(charset, "replace")
    page = Page(final)
    if ctype == "text/plain":
        page.blocks = [("pre", text)]
        page.title = final
    elif "html" in ctype or "xml" in ctype:
        page.feed(text)
        page.close()
        page.flush()
    else:
        raise RuntimeError("this is a %s file, BoB can only show text pages" % ctype)
    page.title = " ".join(html.unescape(page.title).split()) or final
    return final, page


