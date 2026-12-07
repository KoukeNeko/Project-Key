"""How often each (reading, word) is written in Japanese text, as MeCab with IPAdic splits and reads it, for japanese.py.
Usage: japanese_counts.py [--words] [--exclude=<sentences>] <weight>:<text file or wikipedia .parquet> ... > counts.tsv
(reading TAB word TAB count)
Needs fugashi, ipadic and, for parquet, pyarrow."""
import bz2, collections, re, sys
import fugashi, ipadic

tagger = fugashi.GenericTagger(ipadic.MECAB_ARGS)
to_hiragana = str.maketrans({chr(c): chr(c - 0x60) for c in range(0x30A1, 0x30F7)})
sentence = re.compile(r"[^。！？\n]+[。！？]?")
counts = collections.Counter()

def lines(path):
    if path.endswith(".parquet"):
        import pyarrow.parquet as parquet
        for batch in parquet.ParquetFile(path).iter_batches(batch_size=256, columns=["text"]):
            yield from batch.column("text").to_pylist()
    else:
        with (bz2.open if path.endswith(".bz2") else open)(path, "rt", encoding="utf-8") as text:
            for line in text:
                yield line.rsplit("\t", 1)[-1]  # Tatoeba's rows end in the sentence

words = "--words" in sys.argv  # the text itself instead, a sentence a line, cut into words by spaces: train.cpp's input
sys.stdout.reconfigure(encoding="utf-8", newline="\n")
# --exclude=<file>: its lines (sentences kept to test with) are left out.
held = {line.rstrip("\n") for a in sys.argv[1:] if a.startswith("--exclude=") for line in open(a[10:], encoding="utf-8")}
for argument in [a for a in sys.argv[1:] if not a.startswith("--")]:
    weight, path = argument.split(":", 1)
    for text in lines(path):
        if text.strip() in held:
            continue
        for part in sentence.findall(text):
            if words:
                # A mark ends a run, as train.cpp's boundary: no word follows another across it.
                run = " ".join(t.surface if t.feature[0] != "記号" else "\n" for t in tagger(part))
                for line in run.split("\n"):
                    if line.strip():
                        print("\n".join([line.strip()] * int(weight)))
                continue
            for token in tagger(part):
                # IPAdic's features end in the reading and the pronunciation; an unknown word has neither.
                if len(token.feature) >= 9:
                    counts[token.feature[7].translate(to_hiragana), token.surface] += int(weight)
    print(path, len(counts), file=sys.stderr)
for (reading, word), count in counts.most_common():
    print(f"{reading}\t{word}\t{count}")
