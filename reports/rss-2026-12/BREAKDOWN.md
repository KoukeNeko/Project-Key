# Where the installed Project Key's memory goes (macOS)

Measured 2026-12-10 on the evaluation Mac (MacBookPro18,3, M1 Pro, 16 GB, macOS 27.3). The subject is the installed
Project Key build with the FileReads read cache (6385c65 + `rss.diff` + the cache `FileReads.h`, executable
c494269a0c7ff4653531d6f08a3b41d0ad680dd0e34d8ea2072bb05a8ef3b2ef). It ran on the 2026-11-27 models, isolated as
in the fair-eval batch (no user data, preferences reset). imedrive typed the first 400 dev rows of `keys` and then of
`ctx` (`ctxinput.py` output). McBopomofo 3.1.1 typed the first 120 rows of each, as the floor of an AppKit input method.

## Method

- **When:** snapshots were taken after launch (two warm-up rows typed, so the models are loaded), 20 s later at idle,
  during composition near the run's highest RSS so far, and 5 s after the last row.
- **What each snapshot records:** `vmmap --summary`, `vmmap -interleaved` (every region) and `footprint`, plus `ps` RSS.
  One `heap` was taken while composing. RSS and `phys_footprint` were sampled every 0.5 s throughout.
- **How RSS is split:**
  - Most parts come from `vmmap`'s resident figure per region: malloc regions, each mapped file by name, window graphics
    and stacks.
  - Shared system libraries (dyld shared cache `__TEXT`, `__OBJC_RO`, `__LINKEDIT` …) are the remainder. `vmmap`
    reports their system-wide residency, not this process's.
  - `ps` is read a few seconds before `vmmap`. A composition can end and give its model pages back in between, so in a
    few rows the remainder also holds pages released meanwhile (keys composing2/3, ctx composing1).

## Breakdown (MB)

| snapshot | ps RSS | malloc | sentence.bin | bigram+chars+data.txt | other app files | system mapped files (Apple Color Emoji / PingFang) | window graphics | stacks | shared libraries and the rest | footprint |
|---|---|---|---|---|---|---|---|---|---|---|
| projectkey-keys-1-launched | 87 | 24 | 0 | 0 | 0 | 18 (1 / 3) | 0.5 | 0.2 | 45 | 31 MB |
| projectkey-keys-2-idle | 77 | 22 | 0 | 0 | 0 | 18 (1 / 3) | 0.4 | 0.2 | 37 | 29 MB |
| projectkey-keys-3-composing1 | 146 | 46 | 26 | 0 | 0 | 37 (19 / 9) | 1.2 | 0.3 | 34 | 50 MB |
| projectkey-keys-3-composing2 | 147 | 47 | 0 | 0 | 0 | 33 (19 / 7) | 0.5 | 0.3 | 67 | 52 MB |
| projectkey-keys-3-composing3 | 151 | 53 | 0 | 0 | 0 | 32 (19 / 6) | 0.5 | 0.3 | 66 | 55 MB |
| projectkey-keys-4-after | 129 | 54 | 0 | 0 | 0 | 32 (20 / 6) | 0.5 | 0.3 | 42 | 58 MB |
| projectkey-ctx-1-launched | 90 | 31 | 0 | 0 | 0 | 18 (1 / 3) | 0.5 | 0.2 | 41 | 28 MB |
| projectkey-ctx-2-idle | 85 | 23 | 0 | 0 | 0 | 18 (1 / 3) | 0.4 | 0.2 | 43 | 28 MB |
| projectkey-ctx-3-composing1 | 150 | 56 | 0 | 0 | 0 | 35 (22 / 7) | 0.7 | 0.4 | 58 | 51 MB |
| projectkey-ctx-3-composing2 | 154 | 59 | 26 | 1 | 0 | 39 (26 / 7) | 0.8 | 0.3 | 28 | 58 MB |
| projectkey-ctx-3-composing-manual | 143 | 54 | 26 | 1 | 0 | 30 (18 / 7) | 0.4 | 0.3 | 31 | 51 MB |
| projectkey-ctx-4-after | 120 | 49 | 0 | 0 | 0 | 41 (29 / 8) | 0.5 | 0.2 | 29 | 51 MB |
| mcbopomofo-keys-2-idle | 66 | 8 | 0 | 2 | 0 | 11 (0 / 0) | 0.1 | 0.1 | 45 | 12 MB |
| mcbopomofo-keys-3-composing1 | 71 | 8 | 0 | 7 | 0 | 11 (0 / 0) | 0.1 | 0.2 | 44 | 13 MB |
| mcbopomofo-keys-4-after | 70 | 8 | 0 | 7 | 0 | 11 (0 / 0) | 0.1 | 0.1 | 44 | 13 MB |
| mcbopomofo-ctx-3-composing1 | 70 | 7 | 0 | 7 | 0 | 11 (0 / 0) | 0.1 | 0.2 | 44 | 13 MB |

The 0.5 s timelines of the same runs:

| run | peak RSS | median RSS | lowest RSS after 10 s | peak footprint |
|---|---|---|---|---|
| Project Key, 400 keys rows | 167 | 141 | 90 | 70 |
| Project Key, 400 ctx rows | 163 | 129 | 78 | 64 |
| McBopomofo, 120 keys rows | 71 | 70 | 69 | 13 |
| McBopomofo, 120 ctx rows | 70 | 70 | 66 | 13 |

Over all 1,038 rows (phase 4, same build) the peaks were 194–200 MB. Project Key's lowest RSS between compositions also
rose during a run, from about 85 MB to about 140 MB. Most of that is malloc and font pages that stay once they are used.

## By part, while composing

- **Shared system libraries: about 30–45 MB.** AppKit and its frameworks, resident in the process. McBopomofo has the same
  44–47 MB. Not ours.
- **Malloc: 22 MB at idle, 46–59 MB while composing and after.** McBopomofo uses 7–8 MB.
  - `heap` while composing found 36 MB live in 95,000 blocks, 31.7 MB of them C/C++ (the engine's tables and buffers),
    plus about 8 MB of fragmentation.
  - The largest single blocks: the FileReads read cache (4 MB, one thread) and the sentence model's scratch buffers
    (a few MB, kept until the composition ends).
  - The rest is many small blocks: the lexicon's and models' indexes, the candidate lists, and the decoded emoji
    glyph images (151 `PNGReadPlugin`/`CGImage` objects) that CoreText keeps after the candidate strip draws them.
  - After a composition, the zones keep the freed pages; 9.7–16 MB of malloc was reclaimable in the after snapshots.
- **sentence.bin: 26 MB, all of it, while a composition is open.** It drops to 0 at the composition's end (FileReads
  release). On Linux the weights are given back layer by layer during each run. On Apple the code's `madvise(MADV_DONTNEED)`
  leaves them resident.
- **bigram.bin, chars.bin, data.txt: 0–1 MB.** Lookups read through `pread` and the FileReads cache, and the composition's
  end gives back what the mapping read.
- **System mapped files: 18 MB at idle, 30–41 MB while composing.**
  - Most of the growth is font files: Apple Color Emoji 18–29 MB and PingFang 6–9 MB.
  - The candidate strip shows while typing (as the user sees it) and draws emoji candidates from the emoji table. The
    font pages for every glyph drawn stay mapped.
  - These are clean, file-backed pages that the system can reclaim, but they count in RSS.
- **Window graphics (CoreAnimation, IOSurface …): under 1.5 MB. Stacks: under 0.5 MB.**
- **Footprint (dirty memory, what jetsam on iOS would count): 28–31 MB at idle, 50–58 MB while composing.** McBopomofo
  uses 12–13 MB. The difference is almost all malloc.

## What is ours

- The sentence model's weights during composition (26 MB).
- The engine's malloc growth during composition (about 25–35 MB over idle, including the freed pages the zones keep).
- Indirectly, the emoji and PingFang font pages (up to about 37 MB) and decoded emoji images that the candidate strip's
  drawing brings in.

The shared libraries and the system's own mapped files at idle (about 55–60 MB together) are the AppKit floor any input
method pays; McBopomofo sits at 66–71 MB in total.
