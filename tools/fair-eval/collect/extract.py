"""Body text from an article element: block elements and <br> become paragraph breaks."""
import re
from bs4 import NavigableString, Tag, Comment

BLOCK = {"p", "div", "br", "li", "ul", "ol", "h1", "h2", "h3", "h4", "h5", "h6", "tr", "table",
         "section", "article", "blockquote", "figure", "figcaption", "dd", "dt", "dl", "header", "footer", "pre"}
DROP = {"script", "style", "noscript", "img", "figure", "figcaption", "iframe", "video", "audio", "button", "form", "nav", "svg", "input", "select"}


def paragraphs(el, drop_sel=()):
    for sel in drop_sel:
        for d in el.select(sel):
            d.decompose()
    buf = []

    def walk(node):
        for c in node.children:
            if isinstance(c, Comment):
                continue
            if isinstance(c, NavigableString):
                buf.append(str(c))
            elif isinstance(c, Tag):
                if c.name in DROP:
                    continue
                if c.name in BLOCK:
                    buf.append("\n")
                    walk(c)
                    buf.append("\n")
                else:
                    walk(c)

    walk(el)
    out = []
    for line in "".join(buf).split("\n"):
        line = re.sub(r"[ \t\r\f\v\xa0​]+", " ", line).strip()
        if line:
            out.append(line)
    return out


def outline(el, depth=0, maxdepth=3):
    for c in el.children:
        if isinstance(c, Tag):
            t = re.sub(r"\s+", " ", c.get_text(" ", strip=True))
            print("  " * depth + f"<{c.name} id={c.get('id')} class={c.get('class')}> {t[:70]!r}")
            if depth < maxdepth and len(t) > 0 and c.name not in ("p", "a", "span"):
                outline(c, depth + 1, maxdepth)
