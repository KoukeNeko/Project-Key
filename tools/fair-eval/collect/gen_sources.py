"""Write <out>/news-sources.md from scrape.SITES, licence.json and the jsonl files (same --out=DIR as scrape.py)."""
import collections, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scrape

FRESH = scrape.OUT
lic = json.load(open(os.path.join(scrape.HERE, "licence.json"), encoding="utf-8"))
# these two pages word the grant without the KEY phrase; quoted by hand from the fetched page text
lic["農業部"][1][:] = ["為利各界廣為利用網站資料，農業部網站(https://www.moa.gov.tw/)上刊載之所有資料與素材，其得受著作權保護之範圍，以無償、非專屬，得再授權之方式提供公眾使用，使用者得不限時間及地域，重製、改作、編輯、公開傳輸或為其他方式之利用，開發各種產品或服務（簡稱加值衍生物），此一授權行為不會嗣後撤回，使用者亦無須取得本機關之書面或其他方式授權。"]
lic["農業部林業及自然保育署"][1][:] = ["為利各界廣為利用網站資料，林業保育署全球資訊網上刊載之所有資料與素材，其得受著作權保護之範圍，以無償、非專屬，得再授權之方式提供公眾使用，使用者得不限時間及地域，重製、改作、編輯、公開傳輸或為其他方式之利用，開發各種產品或服務（簡稱加值衍生物），此一授權行為不會嗣後撤回，使用者亦無須取得本機關之書面或其他方式授權；"]


def count(name):
    rel, sen = collections.Counter(), collections.Counter()
    for line in open(os.path.join(FRESH, name), encoding="utf-8"):
        r = json.loads(line)
        rel[r["agency"]] += 1
        sen[r["agency"]] += sum(1 for s in re.split(r"[。！？]", r["body"]) if re.search(r"[一-鿿]", s))
    return rel, sen


rel, sen = count("news.jsonl")
xrel, xsen = count("news-excluded.jsonl")
out = [f"# Sources for news.jsonl (press releases first published {' / '.join(sorted(scrape.WANT))})", "",
       f"Kept: {sum(rel.values())} releases, about {sum(sen.values())} sentences (split on 。！？) in news.jsonl. "
       f"Set aside: {sum(xrel.values())} releases in news-excluded.jsonl (licence not clear).", "",
       "Licence wording: **OGDL** = the declaration names 政府資料開放授權條款-第1版; **declaration** = standard 政府網站資料開放宣告 grant "
       "(free, non-exclusive, sublicensable, irrevocable, attribution) without naming the licence; **CC BY 4.0** = the declaration releases "
       "site content under CC BY 4.0 instead of OGDL (flagged; drop these agencies if only OGDL is acceptable).", ""]
for key, cfg in scrape.SITES.items():
    a = cfg["agency"]
    n, s = rel.get(a, 0) or xrel.get(a, 0), sen.get(a, 0) or xsen.get(a, 0)
    url, quotes = lic[a]
    q = quotes[0] if quotes and not quotes[0].startswith("CTX") else ""
    kind = "CC BY 4.0" if "CC BY" in q else "OGDL" if "政府資料開放授權條款" in q else "declaration" if q else "unverified"
    status = f"EXCLUDED: {scrape.EXCLUDE[a]}" if a in scrape.EXCLUDE else f"{kind}"
    out += [f"## {a}", "",
            f"- Releases kept: {n if a not in scrape.EXCLUDE else 0} (≈{s if a not in scrape.EXCLUDE else 0} sentences)"
            + (f"; {n} set aside in news-excluded.jsonl" if a in scrape.EXCLUDE else ""),
            "- List pages: " + ", ".join(cfg["lists"]),
            f"- Licence statement: {url} — {status}",
            f"- Quote: 「{q}」" if q else "- Quote: (none readable)", ""]
out += ["## Sites not used", "",
        "- 國防部 (mnd.gov.tw), 消防署 (nfa.gov.tw), 人事行政總處 (dgpa.gov.tw): robots.txt disallows `/`.",
        "- 大陸委員會 (mac.gov.tw), 監察院 (cy.gov.tw), 國家通訊傳播委員會 (ncc.gov.tw), 健保署 (nhi.gov.tw): HTTP 403 to plain requests.",
        "- 故宮 (npm.gov.tw): bot-challenge page. 運動部 (sports.gov.tw): article body rendered client-side.",
        "- 觀光署, 中央氣象署, 公路局, 文化資產局, 國土管理署, 能源署, 農村發展及水土保持署, 退輔會: front page is a JavaScript shell.",
        "- 疾管署, 食藥署, 五區國稅局, 法務部, 原民會, 國際貿易署: news lists load client-side (no rows in the HTML).",
        "- 警政署: the one 12-07 item shows only 更新日期, no publication date, so it was left out.",
        "- No 12-07/08 releases on their lists: 國科會, 公平會, 勞動力發展署, 漁業署, 防檢署, 智慧局, 運安會, 核安會, 檔案管理局, 立法院 (no news list found).",
        "- Sub-agency sites whose 12-07/08 releases were already on the parent ministry's list (kept once, under the parent): "
        "國教署, 青年署, 職安署, 水利署, 產業發展署, 民航局, 航港局, 證期局, 社家署, 疾管署/國健署/健保署/食藥署 (via 衛福部), 關務署/國稅局 (via 財政部).", "",
        "## Dates", "",
        "- `published` is the date string as the article page shows it: ROC (`115-12-08`, `115年12月08日`, `115/12/07`) or western "
        "(`2026-12-08`, `2026/12/08`), with time where shown (經濟部, 內政部, 國發會).",
        "- Label used on the page: 發布日期/發布時間/日期 on most sites; 衛福部 shows only 建檔日期; 教育部 上版日期; "
        "總統府, 金管會, 林業保育署, 環境部, 海委會, 中央銀行 show an unlabelled date.",
        "- Three 客委會 items dated 12-07 on the 行政院 部會新聞 index show 115-12-04/05 on their own pages: excluded.",
        "- A release's page date can be later than the event it reports (e.g. 外交部 書脊上的家國 exhibit opened 12-04, page dated 2026-12-07).",
        "- 12-08 was still in progress when this ran (about 20:30 Taipei). `tools/scrape.py --fresh` re-reads every list for late 12-08 items.", ""]
open(os.path.join(FRESH, "news-sources.md"), "w", encoding="utf-8", newline="\n").write("\n".join(out) + "\n")
print("ok")
