"""Print body lines that look like leftovers (short, nav words, captions, contacts, dates outside window)."""
import json, os, re, sys
sys.stdout.reconfigure(encoding="utf-8")
fresh = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUS = re.compile(r"回上一頁|列印|分享|點閱|瀏覽人次|相關圖片|附件|聯絡|連絡|電話|圖\d|照片|更新日期|下載|http|www\.|Facebook|LINE")
for line in open(os.path.join(fresh, "news.jsonl"), encoding="utf-8"):
    r = json.loads(line)
    for p in r["body"].split("\n"):
        if len(p) < 12 or SUS.search(p):
            print(f"{r['agency'][:6]}\t{p[:110]}")
