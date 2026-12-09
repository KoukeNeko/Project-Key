# Project Key RSS on macOS, 2026-12 (results)

On the evaluation Mac (MacBookPro18,3, M1 Pro, 16 GB, macOS 27.3), with the 2026-11-27 models
(data.txt 7e329eb5…, bigram.bin bff91ebb…, chars.bin dbdff0b7…, sentence.bin 6708f36f…). The dev inputs come from
`ctxinput.py`: `keys` (1,038 rows, keys only) and `ctx` (the same rows, each with the text before it). No blind-set file
was used.

## The changes, in order (each diff applies on the one before, from 6385c65)

| diff | what it does | where |
|---|---|---|
| `1-remap-and-pread.diff` | Apple: `FileReads::release` maps the file again over the range (`MAP_FIXED`), because `MADV_DONTNEED` leaves the pages resident; bigram and chars lookups use `pread` on Apple as on Linux. | FileReads.h, Bigram, CharModel, Composer, SentenceModel, ComposerTest |
| `2-file-reads-cache.diff` | FileReads keeps the last 1,024 reads of up to 4 KB per thread (4 MB), so repeated lookups skip the system call. | FileReads.h, ComposerTest |
| `3-sentence-weights-by-layer.diff` | Apple: the sentence model gives each layer's weights back after the layer runs (`FileReads::release`), as Linux already did with `madvise`. A run then holds one layer (3.5 MB) instead of all 26 MB. | SentenceModel.cpp |
| `4-malloc-pressure-relief.diff` | Apple: at the end of a composition, `malloc_zone_pressure_relief` returns freed pages, as `malloc_trim` does on glibc. | Composer.cpp |

Diffs 3 and 4 are independent of each other. build.sh passed ComposerTest, ControllerTest and IMKControllerTest for 2, for
2+3, for 2+4 and for 2+3+4, with 日 included. On Linux, diff 3 changes nothing (FileReads::release is the same `madvise`),
and diff 4 is Apple only.

## Adapter (corpus-evaluator `projectkey`, PK_DEFER=1, `/usr/bin/time -l`, RSS sampled every 0.5 s)

MB, seconds, and ms per key call. "Rows differing" compares the composed text with the row before it in the table (base for
1, the cache build for 3 and 4).

keys:

| build | max RSS | peak footprint | median RSS | lowest RSS | wall | user | sys | ms/key median | ms/key p99 | rows differing |
|---|---|---|---|---|---|---|---|---|---|---|
| base (6385c65) | 280.6 | 52.6 | 275.1 | 269.1 | 103.9 | 97.3 | 6.0 | 0.205 | 1.23 | — |
| 1 | 86.0 | 48.4 | 78.5 | 40.0 | 188.2 | 114.1 | 73.1 | 0.882 | 3.65 | 0 |
| 1, remap only (no pread) | 118.5 | 48.3 | 98.2 | 49.6 | 100.8 | 96.7 | 3.5 | 0.198 | 1.19 | 0 |
| 1+2 (cache) | 95.3 | 40.5 | 88.9 | 49.6 | 123.0 | 108.5 | 14.1 | 0.399 | 1.71 | 0 |
| 1+2+3 | 72.3 | 46.3 | 60.8 | 48.9 | 166.3 | 124.7 | 41.5 | 0.404 | 1.72 | 0 |
| 1+2+4 | 96.3 | 36.8 | 89.3 | 49.7 | 123.0 | 108.6 | 14.3 | 0.406 | 1.74 | 0 |
| 1+2+3+4 | 72.0 | 39.5 | 62.4 | 45.2 | 166.9 | 124.7 | 41.5 | 0.402 | 1.73 | 0 |

ctx:

| build | max RSS | peak footprint | median RSS | lowest RSS | wall | user | sys | ms/key median | ms/key p99 | rows differing |
|---|---|---|---|---|---|---|---|---|---|---|
| base (6385c65) | 279.2 | 48.8 | 278.6 | 272.3 | 139.1 | 132.8 | 6.2 | 0.209 | 1.24 | — |
| 1 | 87.7 | 48.7 | 79.5 | 51.4 | 224.7 | 150.8 | 73.3 | 0.884 | 3.63 | 0 |
| 1, remap only (no pread) | 119.7 | 48.7 | 96.6 | 51.8 | 137.2 | 132.9 | 3.7 | 0.206 | 1.23 | 0 |
| 1+2 (cache) | 90.3 | 52.5 | 82.3 | 58.2 | 160.9 | 145.7 | 14.9 | 0.415 | 1.78 | 0 |
| 1+2+3 † | 68.0 | 43.1 | 58.9 | 49.7 | 215.7 | 168.0 | 47.3 | 0.420 | 1.80 | 0 |
| 1+2+4 † | 94.0 | 49.0 | 81.9 | 58.5 | 164.6 | 148.6 | 15.7 | 0.425 | 1.83 | 0 |
| 1+2+3+4 | 74.7 | 41.5 | 62.8 | 52.3 | 206.2 | 161.9 | 44.1 | 0.407 | 1.74 | 0 |

† Run while the breakdown was typing on the same Mac, so the times are high. The memory figures hold.

Diff 3 costs about 27 s of system time over the 64,530 keys. That is the weights read back from the file cache on every
run, about 0.4 ms a key on average. It is spent in the rerank after a key, not in the key call itself (the ms/key figures
do not move).

## Installed (imedrive, 25 ms key delay, isolated with the 2026-11-27 models, RSS and footprint every 0.5 s)

All 1,038 rows of each input. ms per row is imedrive's time from the first key to the committed text.

| installed build | executable SHA-256 | input | peak RSS | median RSS | lowest RSS after 10 s | peak footprint | ms/row median | ms/row p99 | rows differing |
|---|---|---|---|---|---|---|---|---|---|
| before: 2026-12-08 build (pre-6385c65) | d04164e43cd4eb2e37756ef7758e4bf3bab4aced877da91fcd40e9c529877423 | keys | 416.3 | 383.2 | 311.3 | 99.3 | 2857 | 3715 | — |
| | | ctx | 430.9 | 410.2 | 322.7 | 77.4 | 2930 | 3847 | — |
| 6385c65 + 1 + 2 | c494269a0c7ff4653531d6f08a3b41d0ad680dd0e34d8ea2072bb05a8ef3b2ef | keys | 199.6 | 177.1 | 86.2 | 69.2 | 2876 | 3721 | 0 |
| | | ctx | 193.7 | 161.8 | 92.6 | 72.5 | 2888 | 3762 | 27 ‡ |
| 6385c65 + 1 + 2 + 3 + 4 (installed now) | e757b23e2f735c1d283916c23f474281d04c6d453a59780d97e8dc52c61dce46 | keys | 179.6 | 156.5 | 85.1 | 71.1 | 2882 | 3742 | 0 |
| | | ctx | 170.9 | 145.7 | 90.8 | 71.7 | 2911 | 3817 | 0 |

‡ Against the 2026-12-08 build, which predates 6385c65. 6385c65 changes how the text before the caret is kept, and that
accounts for these rows: the adapters at 6385c65 give 0 rows different on ctx with diffs 1 and 2. The installed 1+2+3+4
build matches the installed 1+2 build on all 2,076 rows.

All three builds are version 0.15.0 (24) and signed with the same Developer ID (team 33832Z66QU). They bundle the same
resources (the 2026-11-09 models and 日's files), so only the executables differ. Settings app executables:
2e7aa5c4… (2026-12-08), abdc544a… (1+2), 019530d5… (1+2+3+4); their source is unchanged by these diffs.

Peak RSS by decile of the keys run (MB): 1+2 158, 187, 193, 189, 187, 193, 194, 192, 200, 185; 1+2+3+4 124, 153, 163,
167, 168, 165, 173, 170, 179, 180. The lowest RSS between compositions climbs the same way in both builds, from about
80 MB to 140–155 MB over the first third of the rows. Diff 4 did not change that, so what accumulates is live memory, not
freed pages (see BREAKDOWN.md).

## What is left above 100 MB, installed

From BREAKDOWN.md, while composing:

- **About 30–45 MB of shared system libraries** that AppKit maps into every input method. McBopomofo has 44–47 MB.
- **About 18 MB of the system's mapped files at idle**, growing to **30–41 MB while composing**. The growth is the
  Apple Color Emoji (18–29 MB) and PingFang (6–9 MB) font pages the candidate strip draws. These are clean pages the
  system can reclaim, but they count in RSS and stay once drawn.
- **Malloc: 46–59 MB.**
  - Live: the engine's tables, the 4 MB read cache, the sentence model's scratch and state, and the decoded emoji glyph
    images.
  - About 8 MB of it is fragmentation.
  - McBopomofo uses 7–8 MB.
- **During a sentence-model run, one layer of weights (3.5 MB).** Before diff 3 this was all 26 MB.

The AppKit floor alone (McBopomofo: 66–71 MB) leaves about 30 MB for everything above. Reaching about 100 MB peak would
take one or more of the following:

- not drawing emoji in the candidate strip, or drawing fewer;
- a much smaller malloc footprint for the engine's in-memory tables;
- a separate engine process, so the IME process holds only AppKit.

Each of these changes behaviour or architecture, so none was attempted here.

## Files

- `BREAKDOWN.md`: where the installed build's memory goes, by region, with McBopomofo for comparison.
- `1-remap-and-pread.diff` … `4-malloc-pressure-relief.diff`: the changes, to apply in order on 6385c65 with `git apply`.
