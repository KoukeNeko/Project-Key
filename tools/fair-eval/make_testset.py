"""Builds the blind test set's rows (text only; annotate.py adds the readings) from the collected text.

Usage: python -I make_testset.py --news news.jsonl --chat chat.txt --corpora <dir> --moe <revised.xlsx> <concised.xlsx> --out rows.tsv

Every rule is fixed here, before any input method has seen a row:
  1. Units are clauses: text between punctuation marks. A clause that holds anything but CJK Unified Ideographs
     (U+4E00-U+9FFF), such as digits or Latin letters, is dropped whole rather than cut.
  2. A unit has 4 to 40 characters, and every character is a headword of the Ministry of Education dictionaries.
  3. Repeated units are kept once.
  4. Units of 10 characters or more that occur anywhere in Project Key's training text (--corpora, every .txt except
     the Japanese ones) are dropped. A news release with any such unit in Project Key's held-out files (reg_*, text it
     may have been checked against) is dropped whole. The other systems' training text is not available; their
     protection is that the text was published or written after their models were built.
  5. News: at most 12 units per release, then a simple random sample of NEWS_N. Chat: every unit left.
  The seed is SEED. text_before is the text before the unit in the same paragraph or message (at most 64 characters),
  for the run with context.
"""
import argparse
import json
import random
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves the script's folder off sys.path
sys.dont_write_bytecode = True
import moe  # noqa: E402

SEED = 20261208
NEWS_N = 900
PER_RELEASE = 12
MIN_LEN, MAX_LEN, SEEN_LEN, CONTEXT = 4, 40, 10, 64
HAN = re.compile(r"^[一-鿿]+$")
BREAK = re.compile(r"[，。！？；：、「」『』（）()《》〈〉【】…—─‧·・,.!?;:'\"“”‘’/\s]+")


def units(paragraph):
    """(text_before, clause) for each clause of a paragraph, punctuation kept in text_before."""
    pos = 0
    for piece in BREAK.split(paragraph):
        start = paragraph.find(piece, pos) if piece else pos
        pos = start + len(piece)
        if piece:
            yield paragraph[:start][-CONTEXT:], piece


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--news", type=Path, required=True)
    p.add_argument("--chat", type=Path)
    p.add_argument("--exclude", type=Path, nargs="*", default=[], help="earlier test sets: their sentences are not reused")
    p.add_argument("--prefix", default="", help="put before every id, to keep ids unique across sets")
    p.add_argument("--corpora", type=Path, required=True)
    p.add_argument("--moe", type=Path, nargs=2, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    table = moe.load(*a.moe)
    stats = {}

    candidates = []  # (register, source, text_before, unit)
    for line in a.news.read_text(encoding="utf-8").splitlines():
        release = json.loads(line)
        for paragraph in release["body"].split("\n"):
            for before, unit in units(paragraph.strip()):
                candidates.append(("news", release["url"], before, unit))
    for n, message in enumerate(a.chat.read_text(encoding="utf-8").splitlines() if a.chat else [], 1):
        for before, unit in units(message.strip()):
            candidates.append(("chat", f"{a.chat.name}:{n}", before, unit))
    stats["clauses"] = {r: sum(c[0] == r for c in candidates) for r in ("news", "chat")}

    kept, seen = [], set()
    for path in a.exclude:  # sentences of earlier sets count as already seen
        seen |= {line.split("\t")[4] for line in path.read_text(encoding="utf-8").splitlines()[1:]}
    drop = {"not only Han": 0, "length": 0, "not in MOE": 0, "repeated": 0, "in Project Key's training text": 0}
    for c in candidates:
        unit = c[3]
        if not HAN.match(unit):
            drop["not only Han"] += 1
        elif not MIN_LEN <= len(unit) <= MAX_LEN:
            drop["length"] += 1
        elif any(ch not in table for ch in unit):
            drop["not in MOE"] += 1
        elif unit in seen:
            drop["repeated"] += 1
        else:
            seen.add(unit)
            kept.append(c)

    import ahocorasick  # pyahocorasick

    long_units = {c[3] for c in kept if len(c[3]) >= SEEN_LEN}
    automaton = ahocorasick.Automaton()
    for u in long_units:
        automaton.add_word(u, u)
    automaton.make_automaton()
    found, found_dev = set(), set()
    files = sorted(f for f in a.corpora.rglob("*.txt") if not f.name.startswith("ja-"))
    for f in files:
        # reg_*: Project Key's own held-out text, collected the same days; a release found there may have been looked at.
        into = found_dev if f.name.startswith("reg_") else found
        with f.open(encoding="utf-8", errors="replace") as text:
            for line in text:
                for _, u in automaton.iter(line):
                    into.add(u)
        print(f"scanned {f.name}: {len(found)} + {len(found_dev)} units found so far", file=sys.stderr, flush=True)
    seen_releases = {c[1] for c in kept if c[0] == "news" and c[3] in found_dev}
    drop["release in Project Key's held-out text"] = sum(c[1] in seen_releases for c in kept)
    kept = [c for c in kept if c[1] not in seen_releases]
    drop["in Project Key's training text"] = sum(c[3] in found for c in kept)
    kept = [c for c in kept if c[3] not in found]
    stats["dropped"] = drop
    stats["releases dropped"] = sorted(seen_releases)
    stats["files scanned"] = [f.name for f in files]

    rng = random.Random(SEED)
    news, by_release = [], {}
    for c in kept:
        if c[0] == "news":
            by_release.setdefault(c[1], []).append(c)
    for url in sorted(by_release):
        group = by_release[url]
        news.extend(rng.sample(group, min(PER_RELEASE, len(group))))
    news = rng.sample(news, min(NEWS_N, len(news)))
    order = {id(c): i for i, c in enumerate(kept)}
    news.sort(key=lambda c: order[id(c)])
    chat = [c for c in kept if c[0] == "chat"]
    stats["eligible"] = {"news": sum(len(g) for g in by_release.values()), "chat": len(chat)}
    stats["rows"] = {"news": len(news), "chat": len(chat)}

    with a.out.open("w", encoding="utf-8", newline="\n") as f:
        f.write("id\tregister\tsource\ttext_before\tsentence\n")
        for prefix, group in (("n", news), ("c", chat)):
            for i, (register, source, before, unit) in enumerate(group, 1):
                assert "\t" not in before + source and "|" not in before
                f.write(f"{a.prefix}{prefix}{i:04d}\t{register}\t{source}\t{before}\t{unit}\n")
    a.out.with_suffix(".stats.json").write_text(json.dumps(stats, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(stats, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
