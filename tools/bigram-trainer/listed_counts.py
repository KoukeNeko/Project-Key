"""How often the candidate words and the dictionary's own words stand in a corpus (stdin, one text per line), each text
cut left to right into its longest words: 公室 inside 辦公室 is not a use of 公室.
Usage: listed_counts.py <candidates.tsv> <data.txt> < text > word TAB count   (for supplement.py listed)"""
import collections, sys
words = {l.split("\t")[0] for l in open(sys.argv[1], encoding="utf-8")}
words |= {p[1] for p in (l.split() for l in open(sys.argv[2], encoding="utf-8")) if len(p) == 3 and len(p[1]) >= 2}
longest = max(map(len, words))
prefixes = {w[:n] for w in words for n in range(2, len(w))}
counts = collections.Counter()
for line in sys.stdin:
    start = 0
    while start < len(line) - 1:
        best = 0
        for end in range(start + 2, min(len(line), start + longest) + 1):
            piece = line[start:end]
            if piece in words:
                best = end
            elif piece not in prefixes:
                break
        if best:
            counts[line[start:best]] += 1
        start = best or start + 1
for word, count in counts.items():
    print(word, count, sep="\t")
