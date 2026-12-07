"""Words the dictionary might add, for supplement.py listed: the Ministry of Education dictionaries' entries with
their readings (CC BY-ND 3.0 TW), Chinese Wikipedia's article titles in Taiwan's wording (zhwiki-latest-all-titles-in-ns0.gz)
and fetch_terms.py's terms (both CC BY-SA 4.0).
terms.tsv may also hold fetch_names.py's names (CC0) and reported-terms.tsv, the words people reported as missing.
Usage: listed_candidates.py <titles.gz> <terms.tsv> <moe.xlsx>... > word TAB reading TAB source
Needs opencc-python-reimplemented and openpyxl. listed_counts.py then counts them in the training text."""
import gzip, re, sys
import opencc, openpyxl
han = re.compile(r"^[一-鿿]{2,8}$")
seen = set()
for word in sorted({line.split("\t")[0] for line in open(sys.argv[2], encoding="utf-8")}):
    print(word, "", "term", sep="\t")
for path in sys.argv[3:]:
    rows = openpyxl.load_workbook(path, read_only=True).worksheets[0].iter_rows(values_only=True)
    header = list(next(rows))
    word_at, reading_at = header.index("字詞名"), header.index("注音一式")
    for row in rows:
        word, reading = str(row[word_at] or ""), str(row[reading_at] or "")
        syllables = reading.replace("　", " ").split()
        # The dictionary writes the neutral tone before the syllable; data.txt after it.
        syllables = [s[1:] + "˙" if s.startswith("˙") else s for s in syllables]
        if han.match(word) and len(syllables) == len(word) and (word, "-".join(syllables)) not in seen:
            seen.add((word, "-".join(syllables)))
            print(word, "-".join(syllables), "moe", sep="\t")
to_tw = opencc.OpenCC("s2twp")
titles = set()
for line in gzip.open(sys.argv[1], "rt", encoding="utf-8"):
    title = to_tw.convert(re.sub(r"_?\(.*\)$", "", line.strip()))
    if han.match(title):
        titles.add(title)
for title in sorted(titles - {w for w, _ in seen}):
    print(title, "", "wiki", sep="\t")
print(len(seen), "dictionary readings,", len(titles), "titles", file=sys.stderr)
