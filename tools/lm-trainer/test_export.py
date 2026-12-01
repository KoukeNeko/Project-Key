#!/usr/bin/env python3
"""Self-test for tools/lm-trainer/export.py (PKSM0001 -> PKSM0002 INT8 quantization & layout)."""
import struct
import tempfile
from pathlib import Path

import numpy as np

from export import MAGIC_V1, MAGIC_V2, convert_v1_to_v2, quantize_per_row_int8


def make_synthetic_v1(path, vocab=8, layers=1, heads=2, embd=4, context=8):
    rng = np.random.default_rng(42)
    codepoints = [0, 0, 0, 0, 0, ord("測"), ord("試"), ord("好")][:vocab]
    shapes = [
        (vocab, embd),
        (context * embd,),
        (embd,), (embd,), (embd, 3 * embd), (3 * embd,), (embd, embd), (embd,),
        (embd,), (embd,), (embd, 4 * embd), (4 * embd,), (4 * embd, embd), (embd,),
        (embd,), (embd,),
    ]
    with Path(path).open("wb") as out:
        out.write(MAGIC_V1)
        out.write(struct.pack("<5I", vocab, layers, heads, embd, context))
        out.write(np.asarray(codepoints, dtype="<u4").tobytes())
        for shape in shapes:
            arr = rng.normal(0.0, 0.25, size=shape).astype("<f2")
            out.write(arr.tobytes())


def main():
    rng = np.random.default_rng(7)
    mat = rng.normal(0.0, 0.5, size=(16, 32)).astype(np.float32)
    scales, q = quantize_per_row_int8(mat)
    reconstructed = q.astype(np.float32) * scales[:, None]
    max_err = float(np.max(np.abs(mat - reconstructed)))
    assert max_err < 0.02, f"quantization error too large: {max_err}"

    with tempfile.TemporaryDirectory() as tmp:
        v1 = Path(tmp) / "v1.bin"
        v2 = Path(tmp) / "v2.bin"
        make_synthetic_v1(v1)
        convert_v1_to_v2(v1, v2, flags=3)
        blob = v2.read_bytes()
        assert blob[:8] == MAGIC_V2
        vocab, layers, heads, embd, context, flags = struct.unpack_from("<6I", blob, 8)
        assert (vocab, layers, heads, embd, context, flags) == (8, 1, 2, 4, 8, 3)
    print(f"test_export passed (max INT8 abs error = {max_err:.5f})")


if __name__ == "__main__":
    main()
