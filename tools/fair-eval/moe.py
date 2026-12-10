"""The Ministry of Education dictionaries' headwords and readings, the reading authority of the blind test set.

《重編國語辭典修訂本》 and 《國語辭典簡編本》 (CC BY-ND 3.0 TW), the .xlsx files the Ministry publishes. Readings are
written the way the test set writes them: syllables separated by spaces, the first tone unmarked, the neutral-tone dot
after the syllable (ㄒㄧ˙). load() returns {headword: [(reading, kind), ...]}, kind being 正 (the entry's own reading) or
the variant type the dictionary gives (又音, 語音, 讀音, 或讀, 變). The parsed table is cached beside the first file.
"""
import json
import re
from pathlib import Path

ZHUYIN = set("ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙㄧㄨㄩㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦˊˇˋ˙")
KINDS = {"1": "變", "2": "又音", "3": "語音", "4": "讀音", "5": "或讀"}


def syllables(text):
    """'ㄉㄨㄥ　˙ㄒㄧ' -> 'ㄉㄨㄥ ㄒㄧ˙'; None for anything that is not a plain reading (notes, (變) marks, blanks)."""
    if not text:
        return None
    text = re.sub(r"[（(][^）)]*[）)]", "", str(text))
    out = []
    for raw in re.split(r"[\s　]+", text.strip()):
        if not raw:
            continue
        if any(c not in ZHUYIN for c in raw):
            return None
        neutral = raw.startswith("˙")
        core = raw.lstrip("˙")
        if not core or "˙" in core:
            return None
        out.append(core + ("˙" if neutral else ""))
    return " ".join(out) or None


def load(*xlsx):
    # both dictionaries: cached beside the first; one alone: its own cache
    cache = Path(xlsx[0]).with_suffix(".readings.json" if len(xlsx) > 1 else ".only.readings.json")
    if cache.exists():
        return {k: [tuple(x) for x in v] for k, v in json.loads(cache.read_text(encoding="utf-8")).items()}
    import openpyxl  # only needed once, to build the cache

    table = {}
    for path in xlsx:
        ws = openpyxl.load_workbook(path, read_only=True).worksheets[0]
        rows = ws.iter_rows(values_only=True)
        head = [str(h or "") for h in next(rows)]
        col = {name: i for i, name in enumerate(head)}
        word_i, main_i, num_i = col["字詞名"], col["注音一式"], col["字詞號"]
        kind_i = next(i for i, h in enumerate(head) if h.startswith("變體類型"))
        var_i = col["變體注音"]
        by_number, unread = {}, []
        for row in rows:
            word = str(row[word_i] or "").strip()
            if not word or not all("一" <= c <= "鿿" or "㐀" <= c <= "䶿" for c in word):
                continue
            number = str(row[num_i] or "").strip('="')
            entries = table.setdefault(word, [])
            main = syllables(row[main_i])
            if main and len(main.split()) == len(word) and (main, "正") not in entries:
                entries.append((main, "正"))
            elif not main and "-" in number:
                unread.append((word, number.split("-")[0]))  # a variant form (曬 is 晒's 08854-1): it reads as its entry
            if main:
                by_number.setdefault(number, []).append(main)
            kind = KINDS.get(str(row[kind_i] or "").strip())
            var = syllables(row[var_i])
            if kind and var and len(var.split()) == len(word) and (var, kind) not in entries:
                entries.append((var, kind))
        for word, base in unread:
            for main in by_number.get(base, []):
                if len(main.split()) == len(word) and (main, "正") not in table[word]:
                    table[word].append((main, "正"))
    table = {k: v for k, v in table.items() if v}
    cache.write_text(json.dumps(table, ensure_ascii=False), encoding="utf-8")
    return table


if __name__ == "__main__":
    import sys

    sys.stdout.reconfigure(encoding="utf-8")
    t = load(*sys.argv[1:3])
    print(len(t), "headwords")
    for w in ["的", "了", "東西", "垃圾", "和", "一", "不", "行", "銀行", "企業", "應該", "曬", "裡", "台"]:
        print(w, t.get(w))
