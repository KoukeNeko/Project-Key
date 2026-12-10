"""Pull (url, title, list_date) rows from news list pages: each link paired with the one date in its nearest dated ancestor."""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from urllib.parse import urljoin
from bs4 import BeautifulSoup
import web

DATE = re.compile(r"(20\d\d|1[01]\d)\s*(?:[-/.年]|\s)\s*(\d{1,2})\s*[-/.月]\s*(\d{1,2})")


def norm(m):
    y, mo, d = (int(g) for g in m.groups())
    if y < 1911:
        y += 1911
    return f"{y:04d}-{mo:02d}-{d:02d}"


def rows(url, html=None, href_re=None):
    html = html or web.get(url)
    soup = BeautifulSoup(html, "html.parser")
    out, seen = [], set()
    for a in soup.find_all("a", href=True):
        href = a["href"].strip()
        if href.startswith(("#", "javascript")) or (href_re and not re.search(href_re, urljoin(url, href))):
            continue
        title = a.get("title") or a.get_text(" ", strip=True)
        # a date run into the title's prose ("法院115年11月27日舉辦…") is not the list date: climb past it
        in_title = {norm(m) for m in DATE.finditer(title) if m.start() and re.match(r"[一-鿿]", title[m.start() - 1])}
        el, dates, first = a, [], None
        for _ in range(5):
            dates = [norm(m) for m in DATE.finditer(el.get_text(" "))]
            first = first or dates
            if [x for x in dates if x not in in_title] or el.parent is None:
                break
            el = el.parent
        outside = [x for x in dates if x not in in_title]
        dates = outside or first
        # a block with many dates is a whole list, not one row
        if not dates or len(set(dates)) > 2:
            continue
        full = urljoin(url, href)
        if full in seen:
            continue
        seen.add(full)
        out.append((full, re.sub(r"\s+", " ", title).strip(), dates[0]))
    return out


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    for r in rows(sys.argv[1], href_re=sys.argv[2] if len(sys.argv) > 2 else None):
        print(r[2], r[0], r[1][:60])
