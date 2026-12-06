"""Checks a dictionary (data.txt) before it ships, for the faults that reached McBopomofo's users:

- rows out of order: ParselessPhraseDB binary-searches the readings by their bytes, so a row out of
  place is never found;
- a word's syllable with no character of its own (McBopomofo #601): typing it beeps and clears
  the composition;
- common characters fallen off the first page (McBopomofo #910, 一ˋ's 議 on page 12);
- common words that lose to their own characters (McBopomofo #889, a score formula broken in a
  Python 3 port), so the sentence is typed character by character.

Usage: check-dictionary.py <data.txt>...   (exits 1 on the first file with a fault)
"""
import sys

# reading: characters that must be among its first FIRST_PAGE words.
FIRST_PAGE = 9
COMMON = {
    "ㄧˋ": "意議義易藝億益",
    "ㄕˋ": "是事市式世士識",
    "ㄉㄜ˙": "的",
    "ㄨㄛˇ": "我",
    "ㄋㄧˇ": "你",
    "ㄊㄚ": "他她它",
    "ㄓㄜˋ": "這",
    "ㄧㄡˇ": "有",
    "ㄅㄨˋ": "不部步",
    "ㄗㄞˋ": "在再",
    "ㄖㄣˊ": "人",
    "ㄌㄜ˙": "了",
    "ㄇㄣ˙": "們",
    "ㄉㄚˋ": "大",
    "ㄓㄨㄥ": "中",
    "ㄍㄨㄛˊ": "國",
    "ㄕㄤˋ": "上",
    "ㄒㄧㄚˋ": "下",
    "ㄏㄠˇ": "好",
    "ㄧ": "一",
    "ㄐㄧ": "機基",
    "ㄕˊ": "時十實",
    "ㄒㄧㄥ": "星興",
}
# Words whose score must beat the best characters of their syllables.
WORDS = ["面試", "電腦", "時間", "公司", "問題", "學校", "政府", "台灣", "工作", "時候", "知道", "我們", "程式", "資料", "朋友"]


def check(path):
    faults, rows, readings = [], {}, []
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            fields = line.split()
            if line.startswith("#") or len(fields) < 3:
                continue
            reading, word, score = fields[0], fields[1], float(fields[2])
            if readings and reading.encode() < readings[-1].encode():
                faults.append(f"line {number}: {reading} sorts before {readings[-1]}")
            readings.append(reading)
            rows.setdefault(reading, []).append((score, word))
    for words in rows.values():
        words.sort(reverse=True)
    best = {reading: words[0][0] for reading, words in rows.items() if "-" not in reading}

    lone = {s for reading in rows if reading[0] != "_" for s in reading.split("-") if s not in best}
    for syllable in sorted(lone):
        example = next(w for r, ws in rows.items() if syllable in r.split("-") for _, w in ws)
        faults.append(f"{syllable} (in {example}) has no character of its own: typing it beeps")

    for reading, characters in COMMON.items():
        page = [w for _, w in rows.get(reading, [])[:FIRST_PAGE]]
        for c in characters:
            if c not in page:
                faults.append(f"{reading}: {c} is not on the first page ({''.join(page)})")

    for word in WORDS:
        found = [(r, s) for r, ws in rows.items() for s, w in ws if w == word]
        if not found:
            faults.append(f"{word} is missing")
            continue
        reading, score = max(found, key=lambda x: x[1])
        characters = sum(best.get(s, -99) for s in reading.split("-"))
        if score <= characters:
            faults.append(f"{word} {score:.2f} loses to its characters {characters:.2f}")
    return faults


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    failed = False
    for path in sys.argv[1:]:
        faults = check(path)
        print(f"{path}: {'ok' if not faults else f'{len(faults)} faults'}")
        for fault in faults[:50]:
            print("  " + fault)
        failed |= bool(faults)
    sys.exit(1 if failed else 0)
