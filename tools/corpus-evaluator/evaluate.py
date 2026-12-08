#!/usr/bin/env python3
"""Type every corpus sentence into each engine adapter and score the results.

Usage: evaluate.py [--engine NAME ...] [--out report.md] [--slip row|column] [--corpus corpus.tsv]

Each sentence is typed as one continuous Daqian key sequence with no candidate
selection, so the score is what the user gets without correcting anything.
"""
import argparse
import csv
import difflib
import json
import math
import os
import random
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CACHE = HERE / ".cache"
TRAINED = ROOT / "tools/bigram-trainer/.cache"  # from tools/bigram-trainer/train.sh
BIGRAM = TRAINED / "bigram.bin"
CORPUS = ROOT / "tests/corpus/corpus.tsv"

# Daqian layout, as in RIME's bopomofo.schema.yaml; tone 1 is the space bar.
ZHUYIN = "ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙㄧㄨㄩㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦˊˇˋ˙"
KEYS = "1qaz2wsxedcrfv5tgbyhnujm8ik,9ol.0p;/-6347"
TONES = "ˊˇˋ˙"
KEY_OF = dict(zip(ZHUYIN, KEYS))


def engines():
    return {
        "rime": [CACHE / "bin/rime", CACHE / "rime", "bopomofo_tw"],
        "chewing": [CACHE / "bin/chewing", "/opt/homebrew/opt/libchewing/share/libchewing", CACHE / "chewing-user.dat"],
        "mcbopomofo": [CACHE / "bin/mcbopomofo", CACHE / "mcbopomofo/Source/Data/data.txt"],
        # The dictionary the model was trained with, McBopomofo's plus the words it lacks.
        # PK_DATA tries another dictionary with the same models; PK_BIN another build (a path ending in projectkey).
        "projectkey": [Path(os.environ.get("PK_BIN") or CACHE / "bin/projectkey"),os.environ.get("PK_DATA") or (TRAINED / "data.txt" if (TRAINED / "data.txt").exists() else CACHE / "mcbopomofo/Source/Data/data.txt"), BIGRAM],
    }


def to_keys(zhuyin):
    keys = []
    for syllable in zhuyin.split():
        keys.extend(KEY_OF[symbol] for symbol in syllable)
        if syllable[-1] not in TONES:
            keys.append(" ")
    return "".join(keys)


# Physical rows; each row sits half a key right of the one above, so key c
# touches c and c+1 above and c-1 and c below.
ROWS = ["1234567890-", "qwertyuiop", "asdfghjkl;", "zxcvbnm,./"]


def neighbors(key, direction):
    for r, row in enumerate(ROWS):
        c = row.find(key)
        if c < 0:
            continue
        spots = [(r, c - 1), (r, c + 1)] if direction == "row" else [(r - 1, c), (r - 1, c + 1), (r + 1, c - 1), (r + 1, c)]
        return [ROWS[i][j] for i, j in spots if 0 <= i < len(ROWS) and 0 <= j < len(ROWS[i])]
    return []


def slip(keys, direction, rng):
    """One Zhuyin key replaced by a neighbor in `direction` that is also a Zhuyin key."""
    spots = [(i, n) for i, k in enumerate(keys) if k in KEYS and k not in "3467"
             for n in neighbors(k, direction) if n in KEYS and n not in "3467"]
    i, n = rng.choice(spots)
    return keys[:i] + n + keys[i + 1:]


def run_engine(command, rows, extra_env=None):
    if command[0].name == "chewing":
        command[2].unlink(missing_ok=True)  # start every run from an empty user dictionary
    is_projectkey = command[0].stem == "projectkey"
    lines = []
    for row in rows:
        key_seq = row.get("keys", to_keys(row["zhuyin"]))
        before = (row.get("text_before") or "").strip()
        if is_projectkey and before:
            lines.append(f"{before}\t{key_seq}")
        else:
            lines.append(key_seq)
    keys = "".join(line + "\n" for line in lines)
    env = os.environ.copy()
    if extra_env:
        env.update(extra_env)
    result = subprocess.run(
        [str(part) for part in command],
        input=keys.encode("utf-8"),
        capture_output=True,
        check=True,
        env=env,
    )
    sys.stderr.write(result.stderr.decode("utf-8", "replace"))  # the adapter's own measurements
    outputs = []
    for line in result.stdout.decode("utf-8").splitlines():
        parts = line.split("\t")
        latencies = parts[0]
        text = parts[1] if len(parts) > 1 else ""
        doubtful = parts[2] if len(parts) > 2 else ""
        outputs.append((text, [float(ms) for ms in latencies.split(",")], doubtful))
    if len(outputs) != len(rows):
        raise RuntimeError(f"{command[0].name}: {len(outputs)} outputs for {len(rows)} sentences\n{result.stderr}")
    return outputs


# Spellings the Ministry of Education dictionary accepts either way. Word pairs
# rather than characters where the characters are not interchangeable everywhere
# (作業 is never 做業, 里 is never 裡).
VARIANTS = [
    ("臺", "台"), ("裏", "裡"), ("佔", "占"),
    ("計劃", "計畫"), ("公佈", "公布"), ("發佈", "發布"), ("宣佈", "宣布"), ("分佈", "分布"), ("佈置", "布置"),
    ("盡量", "儘量"), ("了解", "瞭解"), ("搜集", "蒐集"), ("寄托", "寄託"), ("禁欲", "禁慾"), ("刮風", "颳風"),
    ("橋梁", "橋樑"), ("干貝", "乾貝"), ("做為", "作為"), ("做法", "作法"), ("黏性", "粘性"), ("帳號", "賬號"),
]


def accept_variants(expected, actual):
    """`actual` with each accepted alternative spelling of `expected`'s text turned back into `expected`'s.

    >>> accept_variants("臺北的計劃", "台北的計畫")
    '臺北的計劃'
    >>> accept_variants("內湖里的", "內湖裡的")
    '內湖裡的'
    """
    # shortcut: pairs match without word boundaries, so 工做為 would pass for 工作為;
    # no engine produces that, upgrade to segmented matching if one does.
    if len(actual) != len(expected):
        return actual
    out = list(actual)
    for a, b in VARIANTS:
        for x, y in ((a, b), (b, a)):
            start = expected.find(x)
            while start >= 0:
                if actual[start:start + len(y)] == y:
                    out[start:start + len(x)] = x
                start = expected.find(x, start + 1)
    return "".join(out)


def error_spans(expected, actual):
    """Contiguous wrong stretches; each one costs the user roughly one correction."""
    return sum(tag != "equal" for tag, *_ in difflib.SequenceMatcher(None, expected, actual, autojunk=False).get_opcodes())


def char_errors(expected, actual):
    matcher = difflib.SequenceMatcher(None, expected, actual, autojunk=False)
    return sum(max(i2 - i1, j2 - j1) for tag, i1, i2, j1, j2 in matcher.get_opcodes() if tag != "equal")


def percentile(values, p):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * p))]


BOOTSTRAP_RESAMPLES = 2000
BOOTSTRAP_SEED = 20261201


def doubtful_stats(expected, actual, mask):
    """Return (wrong_chars, recalled_wrong_chars, doubtful_chars, total_chars) for equal-length strings."""
    if not mask or len(expected) != len(actual) or len(mask) != len(actual):
        return 0, 0, 0, 0
    wrong = 0
    recalled = 0
    flagged = 0
    for exp_ch, act_ch, flag in zip(expected, actual, mask):
        is_flagged = flag == "1"
        if is_flagged:
            flagged += 1
        if exp_ch != act_ch:
            wrong += 1
            if is_flagged:
                recalled += 1
    return wrong, recalled, flagged, len(actual)


def mcnemar_exact_p(wins, losses):
    """Exact two-sided McNemar binomial p-value for paired binary outcomes."""
    discordant = wins + losses
    if discordant == 0:
        return 1.0
    smaller = min(wins, losses)
    tail = sum(math.comb(discordant, idx) for idx in range(smaller + 1)) / (2 ** discordant)
    return min(1.0, 2.0 * tail)


def paired_bootstrap_ci(deltas, resamples=BOOTSTRAP_RESAMPLES, seed=BOOTSTRAP_SEED):
    """Return (mean, low_95, high_95) paired bootstrap confidence interval."""
    count = len(deltas)
    if count == 0:
        return 0.0, 0.0, 0.0
    rng = random.Random(seed)
    means = []
    for _ in range(resamples):
        sample_sum = sum(deltas[rng.randrange(count)] for _ in range(count))
        means.append(sample_sum / count)
    means.sort()
    low = means[int(0.025 * resamples)]
    high = means[min(resamples - 1, int(0.975 * resamples))]
    return sum(deltas) / count, low, high


def summarize(rows, outputs):
    chars = sum(len(row["sentence"]) for row in rows)
    pairs = [
        (row["sentence"], accept_variants(row["sentence"], text), doubtful)
        for row, (text, _, doubtful) in zip(rows, outputs)
    ]
    total_char_errors = sum(char_errors(expected, text) for expected, text, _ in pairs)
    wrong_total = recalled_total = flagged_total = mask_chars = 0
    for expected, text, mask in pairs:
        wrong, recalled, flagged, total = doubtful_stats(expected, text, mask)
        wrong_total += wrong
        recalled_total += recalled
        flagged_total += flagged
        mask_chars += total
    latencies = [ms for _, keys, _ in outputs for ms in keys[1:]]
    summary = {
        "sentences": len(rows),
        "chars": chars,
        "exact": sum(expected == text for expected, text, _ in pairs),
        "char_errors": total_char_errors,
        "char_acc": 1 - total_char_errors / chars if chars else 1.0,
        "cer": total_char_errors / chars if chars else 0.0,
        "corrections": sum(error_spans(expected, text) for expected, text, _ in pairs),
        "p50_ms": statistics.median(latencies) if latencies else 0.0,
        "p95_ms": percentile(latencies, 0.95) if latencies else 0.0,
        "max_ms": max(latencies) if latencies else 0.0,
    }
    if mask_chars > 0:
        summary["doubtful_wrong"] = wrong_total
        summary["doubtful_recalled"] = recalled_total
        summary["doubtful_recall"] = recalled_total / wrong_total if wrong_total else 1.0
        summary["doubtful_rate"] = flagged_total / mask_chars
    return summary


def build_json_payload(corpus_path, rows, results):
    payload = {"corpus": str(corpus_path), "engines": {}}
    for name, outputs in results.items():
        records = []
        for row, (text, latencies, doubtful) in zip(rows, outputs):
            norm = accept_variants(row["sentence"], text)
            records.append({
                "domain": row.get("domain", ""),
                "sentence": row["sentence"],
                "actual": text,
                "exact": norm == row["sentence"],
                "chars": len(row["sentence"]),
                "char_errors": char_errors(row["sentence"], norm),
                "error_spans": error_spans(row["sentence"], norm),
                "doubtful": doubtful,
                "p50_ms": statistics.median(latencies[1:]) if len(latencies) > 1 else (latencies[0] if latencies else 0.0),
            })
        payload["engines"][name] = {
            "summary": summarize(rows, outputs),
            "records": records,
        }
    return payload


def compare_against_baseline(baseline_payload, current_payload):
    lines = ["", "## 統計比較（vs Baseline）", ""]
    for name, cur_data in current_payload["engines"].items():
        base_data = baseline_payload["engines"].get(name)
        if not base_data:
            continue
        base_recs = base_data["records"]
        cur_recs = cur_data["records"]
        if len(base_recs) != len(cur_recs):
            lines.append(f"- {name}：句數不同（baseline={len(base_recs)}, current={len(cur_recs)}），略過配對檢定。")
            continue
        wins = sum(not b["exact"] and c["exact"] for b, c in zip(base_recs, cur_recs))
        losses = sum(b["exact"] and not c["exact"] for b, c in zip(base_recs, cur_recs))
        p_val = mcnemar_exact_p(wins, losses)
        exact_deltas = [(1.0 if c["exact"] else 0.0) - (1.0 if b["exact"] else 0.0) for b, c in zip(base_recs, cur_recs)]
        cer_deltas = [
            (c["char_errors"] / c["chars"] if c["chars"] else 0.0)
            - (b["char_errors"] / b["chars"] if b["chars"] else 0.0)
            for b, c in zip(base_recs, cur_recs)
        ]
        ex_mean, ex_lo, ex_hi = paired_bootstrap_ci(exact_deltas)
        cer_mean, cer_lo, cer_hi = paired_bootstrap_ci(cer_deltas)
        bs = base_data["summary"]
        cs = cur_data["summary"]
        lines.append(f"### {name}")
        lines.append(
            f"- 整句正確：{bs['exact']}/{bs['sentences']} ({bs['exact']/bs['sentences']:.2%}) -> "
            f"{cs['exact']}/{cs['sentences']} ({cs['exact']/cs['sentences']:.2%}) | "
            f"淨改善 {wins - losses:+d} 句（+{wins} / -{losses}，McNemar p={p_val:.4g}，95% CI [{ex_lo:+.2%}, {ex_hi:+.2%}]）"
        )
        lines.append(
            f"- 字錯誤率 (CER)：{bs['cer']:.3%} -> {cs['cer']:.3%} "
            f"（{cs['cer'] - bs['cer']:+.3%}，句均 95% CI [{cer_lo:+.3%}, {cer_hi:+.3%}]）"
        )
        lines.append(
            f"- 需修正處：{bs['corrections']} -> {cs['corrections']}（{cs['corrections'] - bs['corrections']:+d}）"
        )
        lines.append(
            f"- 每鍵延遲：P50 {bs['p50_ms']:.2f}ms -> {cs['p50_ms']:.2f}ms | "
            f"P95 {bs['p95_ms']:.2f}ms -> {cs['p95_ms']:.2f}ms | Max {bs['max_ms']:.2f}ms -> {cs['max_ms']:.2f}ms"
        )
        if "doubtful_recall" in cs:
            base_rec = f"{bs['doubtful_recall']:.1%} (rate {bs['doubtful_rate']:.1%})" if "doubtful_recall" in bs else "N/A"
            lines.append(
                f"- 疑似錯字覆蓋率：{base_rec} -> {cs['doubtful_recall']:.1%} (rate {cs['doubtful_rate']:.1%})"
            )
    return "\n".join(lines) + "\n"


def report(rows, results, slip=None, max_errors=80):
    typed = {"row": "每句有一個注音鍵打成同一列的相鄰鍵", "column": "每句有一個注音鍵打成上一列或下一列的相鄰鍵"}.get(slip, "連續輸入整句注音")
    lines = ["# 選字評測結果", "", f"語料：{len(rows)} 句，{sum(len(r['sentence']) for r in rows)} 字。{typed}、不手動選字。", ""]
    lines += ["| 引擎 | 整句正確 | 字正確率 | 需修正處 | 每鍵 P50 | 每鍵 P95 | 每鍵最大 |", "|---|---|---|---|---|---|---|"]
    for name, outputs in results.items():
        s = summarize(rows, outputs)
        lines.append(
            f"| {name} | {s['exact']}/{s['sentences']} ({s['exact'] / s['sentences']:.1%}) | {s['char_acc']:.2%} | {s['corrections']} "
            f"| {s['p50_ms']:.2f}ms | {s['p95_ms']:.2f}ms | {s['max_ms']:.2f}ms |"
        )
        if "doubtful_recall" in s:
            lines.append(
                f"\n> `{name}` 疑似錯字召回率：{s['doubtful_recalled']}/{s['doubtful_wrong']} "
                f"({s['doubtful_recall']:.1%})，標記比例 {s['doubtful_rate']:.1%}"
            )
    domains = sorted({row["domain"] for row in rows}, key=[row["domain"] for row in rows].index)
    lines += ["", "## 各領域整句正確率", "", "| 領域 | " + " | ".join(results) + " |", "|---|" + "---|" * len(results)]
    for domain in domains:
        picked = [i for i, row in enumerate(rows) if row["domain"] == domain]
        cells = []
        for outputs in results.values():
            s = summarize([rows[i] for i in picked], [outputs[i] for i in picked])
            cells.append(f"{s['exact']}/{s['sentences']}")
        lines.append(f"| {domain} | " + " | ".join(cells) + " |")
    lines += ["", "## 錯誤句", ""]
    shown = 0
    for i, row in enumerate(rows):
        wrong = {name: outputs[i][0] for name, outputs in results.items() if accept_variants(row["sentence"], outputs[i][0]) != row["sentence"]}
        if wrong:
            if shown < max_errors:
                lines.append(f"- {row['sentence']}（{row['domain']}）")
                lines += [f"  - {name}：{text}" for name, text in wrong.items()]
            shown += 1
    if shown > max_errors:
        lines.append(f"- …其餘 {shown - max_errors} 句省略")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", action="append", choices=sorted(engines()))
    parser.add_argument("--out", type=Path)
    parser.add_argument("--slip", choices=["row", "column"], help="mistype one key per sentence as a neighbor in the same row, or the row above or below")
    parser.add_argument("--corpus", type=Path, default=CORPUS)
    parser.add_argument("--limit", type=int, default=0, help="evaluate only the first N sentences")
    parser.add_argument("--no-sentence", action="store_true", help="disable sentence.bin in projectkey adapter")
    parser.add_argument("--doubtful", action="store_true", help="record per-character doubtful mask")
    parser.add_argument("--save-json", type=Path, help="save structured results JSON")
    parser.add_argument("--compare", type=Path, help="compare against baseline results JSON")
    args = parser.parse_args()
    with args.corpus.open(encoding="utf-8") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    if args.limit > 0:
        rows = rows[:args.limit]
    if args.slip:
        rng = random.Random(0)
        for row in rows:
            row["keys"] = slip(to_keys(row["zhuyin"]), args.slip, rng)
    unchecked = [row["sentence"] for row in rows if row.get("status") == "review"]
    if unchecked:
        print(f"warning: {len(unchecked)} sentences still need zhuyin review", file=sys.stderr)
    extra_env = {}
    if args.no_sentence:
        extra_env["PK_NO_SENTENCE"] = "1"
    if args.doubtful:
        extra_env["PK_DOUBTFUL"] = "1"
    results = {name: run_engine(engines()[name], rows, extra_env=extra_env) for name in args.engine or engines()}
    payload = build_json_payload(args.corpus, rows, results)
    text = report(rows, results, args.slip)
    if args.compare:
        baseline = json.loads(args.compare.read_text(encoding="utf-8"))
        text += compare_against_baseline(baseline, payload)
    if args.save_json:
        args.save_json.parent.mkdir(parents=True, exist_ok=True)
        args.save_json.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    if args.out:
        args.out.write_text(text, encoding="utf-8")
    sys.stdout.write(text)


if __name__ == "__main__":
    main()
