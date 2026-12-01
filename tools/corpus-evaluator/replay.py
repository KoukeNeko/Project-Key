#!/usr/bin/env python3
"""User-correction replay simulator (KYSS + doubtful-word recall).

Measures real typing friction on a corpus:
  - KYSS (Keystrokes Saved / Corrections per 100 chars): contiguous wrong spans per 100 Han chars.
  - Doubtful Recall: fraction of wrong characters inside segments flagged as `doubtful`.
  - Doubtful Precision / Rate: fraction of total characters flagged as `doubtful`.
  - Tab-Jump Efficiency: fraction of wrong spans where at least one char is flagged `doubtful`,
    meaning a single Tab press lands directly on the error without manual arrowing.
"""
import argparse
import csv
import difflib
import json
from pathlib import Path

from evaluate import CORPUS, accept_variants, engines, run_engine


def wrong_spans(expected, actual):
    """Return list of (start, end) ranges in `actual` that differ from `expected`."""
    matcher = difflib.SequenceMatcher(None, expected, actual, autojunk=False)
    return [(j1, j2) for tag, _, _, j1, j2 in matcher.get_opcodes() if tag != "equal"]


def analyze_replay(rows, outputs):
    total_chars = 0
    total_wrong_chars = 0
    total_recalled_chars = 0
    total_flagged_chars = 0
    total_spans = 0
    tab_reachable_spans = 0

    for row, (text, _, mask) in zip(rows, outputs):
        expected = row["sentence"]
        actual = accept_variants(expected, text)
        total_chars += len(expected)
        spans = wrong_spans(expected, actual)
        total_spans += len(spans)
        if mask and len(mask) == len(actual):
            total_flagged_chars += mask.count("1")
            for start, end in spans:
                span_flags = mask[start:max(end, start + 1)]
                if "1" in span_flags:
                    tab_reachable_spans += 1
            if len(expected) == len(actual):
                for exp_ch, act_ch, flag in zip(expected, actual, mask):
                    if exp_ch != act_ch:
                        total_wrong_chars += 1
                        if flag == "1":
                            total_recalled_chars += 1

    return {
        "sentences": len(rows),
        "chars": total_chars,
        "correction_spans": total_spans,
        "kyss_per_100": (total_spans * 100.0 / total_chars) if total_chars else 0.0,
        "wrong_chars": total_wrong_chars,
        "recalled_wrong_chars": total_recalled_chars,
        "doubtful_recall": (total_recalled_chars / total_wrong_chars) if total_wrong_chars else 1.0,
        "doubtful_rate": (total_flagged_chars / total_chars) if total_chars else 0.0,
        "tab_reachable_spans": tab_reachable_spans,
        "tab_reach_rate": (tab_reachable_spans / total_spans) if total_spans else 1.0,
    }


def analyze_from_json(json_path, engine="projectkey"):
    payload = json.loads(Path(json_path).read_text(encoding="utf-8"))
    records = payload["engines"][engine]["records"]
    rows = [{"sentence": rec["sentence"]} for rec in records]
    outputs = [(rec["actual"], [], rec.get("doubtful", "")) for rec in records]
    return analyze_replay(rows, outputs)


def main():
    parser = argparse.ArgumentParser(description="Project Key correction-replay (KYSS + doubtful recall) harness")
    parser.add_argument("--corpus", type=Path, default=CORPUS)
    parser.add_argument("--from-json", type=Path, help="analyze an existing evaluate.py JSON instead of rerunning engine")
    parser.add_argument("--engine", default="projectkey")
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--no-sentence", action="store_true")
    parser.add_argument("--save-json", type=Path)
    args = parser.parse_args()

    if args.from_json:
        metrics = analyze_from_json(args.from_json, args.engine)
        label = args.from_json.name
    else:
        with args.corpus.open(encoding="utf-8") as handle:
            rows = list(csv.DictReader(handle, delimiter="\t"))
        if args.limit > 0:
            rows = rows[:args.limit]
        extra_env = {"PK_DOUBTFUL": "1"}
        if args.no_sentence:
            extra_env["PK_NO_SENTENCE"] = "1"
        outputs = run_engine(engines()["projectkey"], rows, extra_env=extra_env)
        metrics = analyze_replay(rows, outputs)
        label = args.corpus.name

    if args.save_json:
        args.save_json.parent.mkdir(parents=True, exist_ok=True)
        args.save_json.write_text(json.dumps(metrics, ensure_ascii=False, indent=2), encoding="utf-8")

    print(
        f"Replay ({label}, {metrics['sentences']} sentences, {metrics['chars']} chars):\n"
        f"  Corrections / 100 chars (KYSS): {metrics['kyss_per_100']:.2f} ({metrics['correction_spans']} spans)\n"
        f"  Doubtful Char Recall:           {metrics['recalled_wrong_chars']}/{metrics['wrong_chars']} "
        f"({metrics['doubtful_recall']:.1%})\n"
        f"  Tab-Jump Reachable Errors:      {metrics['tab_reachable_spans']}/{metrics['correction_spans']} "
        f"({metrics['tab_reach_rate']:.1%})\n"
        f"  Doubtful Flag Rate:             {metrics['doubtful_rate']:.1%}"
    )


if __name__ == "__main__":
    main()
