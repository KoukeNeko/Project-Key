"""Polite fetcher: browser UA, >=1.1 s between requests per host, robots.txt respected, on-disk cache."""
import hashlib, os, time, urllib.parse, urllib.robotparser
import requests

UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
FRESH = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAW = os.path.join(FRESH, "raw")
_last, _robots, _sess = {}, {}, {}
# hosts whose WAF wants a cookie from the front page (and a Referer) before deeper pages
WARM = {"www.ey.gov.tw": ["https://www.ey.gov.tw/", "https://www.ey.gov.tw/Index"],
        "www.ndc.gov.tw": ["https://www.ndc.gov.tw/"]}
_warmed = set()


def _session(host):
    s = _sess.get(host)
    if not s:
        s = _sess[host] = requests.Session()
        s.headers.update({"User-Agent": UA, "Accept-Language": "zh-TW,zh;q=0.9,en;q=0.8",
                          "Accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"})
    return s


def _wait(host):
    dt = time.time() - _last.get(host, 0)
    if dt < 1.1:
        time.sleep(1.1 - dt)
    _last[host] = time.time()


def allowed(url):
    p = urllib.parse.urlsplit(url)
    rp = _robots.get(p.netloc)
    if rp is None:
        rp = urllib.robotparser.RobotFileParser()
        _wait(p.netloc)
        try:
            r = _session(p.netloc).get(f"{p.scheme}://{p.netloc}/robots.txt", timeout=30)
            rp.parse(r.text.splitlines() if r.status_code == 200 else [])
        except requests.RequestException:
            rp.parse([])
        _robots[p.netloc] = rp
    return rp.can_fetch(UA, url)


def get(url, cache=True, **kw):
    """Return decoded text, or raise. Cached by URL under fresh/raw/<host>/."""
    p = urllib.parse.urlsplit(url)
    path = os.path.join(RAW, p.netloc, hashlib.sha1(url.encode()).hexdigest()[:16] + ".html")
    if cache and os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            return f.read()
    if not allowed(url):
        raise PermissionError(f"robots.txt disallows {url}")
    s = _session(p.netloc)
    if p.netloc in WARM and p.netloc not in _warmed:
        _warmed.add(p.netloc)
        for w in WARM[p.netloc]:
            _wait(p.netloc)
            s.get(w, timeout=40)
        s.headers["Referer"] = WARM[p.netloc][-1]
    _wait(p.netloc)
    r = s.get(url, timeout=40, **kw)
    r.raise_for_status()
    if r.encoding is None or r.encoding.lower() == "iso-8859-1":
        r.encoding = r.apparent_encoding
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(r.text)
    return r.text
