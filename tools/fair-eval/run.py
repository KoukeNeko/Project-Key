"""Types every row of a frozen test set into one input method and saves what it commits.

Usage:
  python -I run.py projectkey <testset.tsv> <out.tsv> --bin projectkey.exe --models <dir with data.txt, bigram.bin, chars.bin, sentence.bin>
  python -I run.py shanjie    <testset.tsv> <out.tsv> --bin sj-commit.exe
  python -I run.py zeroc      <testset.tsv> <out.tsv> --bin zc-eval.exe --release <0c release folder> --python <python with numpy, onnxruntime>
                                                       --worker <0c checkout>/platforms/neural/runtime/sequence_runtime.py

Every system gets the same keys: the row's reading on the standard (Daqian) layout, the space bar for the first tone, no
text before the caret, nothing chosen by hand. The test set must match the SHA-256 in its MANIFEST, so a run cannot use a
set that changed after it was frozen. Output: <out.tsv> (id, output, ms = time in key calls) and <out.tsv>.json (what ran).
"""
import argparse
import csv
import datetime
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "corpus-evaluator"))
from evaluate import to_keys  # noqa: E402  (the key mapping every corpus run in this repo uses)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def check_frozen(testset):
    manifest = testset.with_name("MANIFEST")
    want = dict(line.split("  ", 1)[::-1] for line in manifest.read_text(encoding="utf-8").split("\n") if "  " in line)
    got = sha256(testset)
    if want.get(testset.name) != got:
        sys.exit(f"{testset.name}: SHA-256 {got} is not the one in {manifest}")
    return got


def run(command, stdin_text, env=None):
    result = subprocess.run([str(c) for c in command], input=stdin_text.encode("utf-8"), capture_output=True, env=env)
    sys.stderr.write(result.stderr.decode("utf-8", "replace"))
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} exited {result.returncode}")
    outputs = []
    for line in result.stdout.decode("utf-8").splitlines():
        ms, _, text = line.partition("\t")
        outputs.append((text.split("\t")[0], sum(float(x) for x in ms.split(",") if x)))
    return outputs


def main():
    p = argparse.ArgumentParser()
    p.add_argument("system", choices=["projectkey", "shanjie", "zeroc", "mac"])
    p.add_argument("--source", help="mac: the input source id (imedrive --list)")
    p.add_argument("--key-delay", type=int, default=25, help="mac: milliseconds after each key")
    p.add_argument("testset", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--bin", type=Path, required=True, help="the driver; for mac, the imedrive binary")
    p.add_argument("--models", type=Path)
    p.add_argument("--release", type=Path)
    p.add_argument("--python", type=Path)
    p.add_argument("--worker", type=Path)
    p.add_argument("--context", action="store_true", help="give each row its text_before as the text before the caret")
    a = p.parse_args()

    testset_sha = check_frozen(a.testset)
    with a.testset.open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    meta = {"system": a.system, "testset": a.testset.name, "testset_sha256": testset_sha, "context": a.context,
            "binary": a.bin.name, "binary_sha256": sha256(a.bin), "started": datetime.datetime.now().astimezone().isoformat(timespec="seconds")}
    before = [r["text_before"] if a.context else "" for r in rows]
    # "<text before the caret>\t<keys>" for the Project Key and 0c drivers, plain keys without context.
    stdin = "".join((f"{b}\t" if b else "") + to_keys(r["zhuyin"]) + "\n" for b, r in zip(before, rows))

    if a.system == "projectkey":
        files = {name: a.models / name for name in ("data.txt", "bigram.bin", "chars.bin", "sentence.bin")}
        meta["models"] = {name: sha256(path) for name, path in files.items()}
        env = {k: v for k, v in os.environ.items() if not k.startswith("PK_")}
        env["PK_DEFER"] = "1"  # rerank after each key, as the front ends do (Composer::refine)
        outputs = run([a.bin, files["data.txt"], files["bigram.bin"]], stdin, env)
    elif a.system == "shanjie":
        with tempfile.TemporaryDirectory() as tmp:
            rows_file = Path(tmp) / "rows.txt"
            # context|sentence|reading; the sentence is only used by 善解's own judge, which sj-commit does not print.
            rows_file.write_text("".join(f"{b}|{r['sentence']}|{r['zhuyin']}\n" for b, r in zip(before, rows)), encoding="utf-8")
            outputs = run([a.bin, rows_file], "")
    elif a.system == "mac":  # an installed macOS input method, typed into a text view by mac/imedrive
        meta["source"] = a.source
        got = Path(str(a.out) + ".partial.tsv")  # imedrive resumes from the rows a stopped run left here
        got.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory() as tmp:
            keys = Path(tmp) / "keys.tsv"
            keys.write_text("".join(f"{r['id']}\t{b}\t{to_keys(r['zhuyin'])}\n" for b, r in zip(before, rows)), encoding="utf-8")
            command = [a.bin, "--source", a.source, "--rows", keys, "--out", got, "--key-delay", str(a.key_delay)]
            result = subprocess.run([str(c) for c in command + (["--context"] if a.context else [])])
            if result.returncode:
                sys.exit(f"imedrive exited {result.returncode}")
        typed = {x["id"]: x for x in csv.DictReader(got.open(encoding="utf-8", newline=""), delimiter="\t", quoting=csv.QUOTE_NONE)}
        outputs = [(typed[r["id"]]["output"], float(typed[r["id"]]["ms"])) for r in rows]
    else:
        settings = Path(tempfile.mkdtemp())  # an empty folder: 0c's fresh-install settings
        meta["models"] = {"select/model.onnx": sha256(a.release / "models/select/model.onnx")}
        outputs = run([a.bin, "-data", a.release / "assets/data", "-settings-dir", settings, "-package", a.release / "models/select",
                       "-python", a.python, "-worker", a.worker], stdin)

    if len(outputs) != len(rows):
        sys.exit(f"{len(outputs)} outputs for {len(rows)} rows")
    a.out.parent.mkdir(parents=True, exist_ok=True)
    with a.out.open("w", encoding="utf-8", newline="\n") as f:
        f.write("id\toutput\tms\n")
        for r, (text, ms) in zip(rows, outputs):
            assert "\t" not in text and "\n" not in text
            f.write(f"{r['id']}\t{text}\t{ms:.3f}\n")
    meta["finished"] = datetime.datetime.now().astimezone().isoformat(timespec="seconds")
    meta["rows"] = len(rows)
    Path(str(a.out) + ".json").write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if a.system == "mac":
        got.unlink()
    print(f"{a.system}: {len(rows)} rows -> {a.out}")


if __name__ == "__main__":
    main()
