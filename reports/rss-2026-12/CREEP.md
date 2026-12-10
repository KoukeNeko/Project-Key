# What the creep is (macOS, installed e757b23e)

The low point of the installed Project Key's RSS climbs from about 80 MB to 140–155 MB over the first third of a run. This creep is on the drawing side, not in the engine. Almost all of it is CoreText/CoreGraphics caching for each new glyph the candidate strip draws:

- rasterized glyph masks in malloc;
- the font file pages behind them;
- for emoji, decoded PNG glyph images.

The engine's own heap does not grow on the same rows. AppKit/IMK objects, autorelease pools and per-client controllers do not grow either. I did not write diff 5, because no small fix exists (see the end).

## Method

- **Build and models:** installed build e757b23e (diffs 1–4), isolated with models 2026-11-27, after the usual warm-up.
- **Rows:** the first 300 rows of `ime/keys.rows.tsv`, typed by imedrive.
- **Snapshots:** `heap -s` and `vmmap --summary` after rows 0, 50, 150 and 300, all on the same pid (2571).
- **Engine-only control:** the corpus-evaluator adapter, built from the same tree (p6/ab). It ran with `MallocStackLogging=lite` on the first 300 lines of `in/keys.txt`, with `heap -s` after lines 50 and 300.
- **Isolation:** restored with the SHA check, and Project Key was left as the current input source.

Snapshots disturb the process. Right after a snapshot, `heap`/`vmmap` drop resident pages: RSS went 79 → 41 MB after r0 and 84 → 64 MB after r50. So the RSS and resident columns below understate the early points. The live-malloc counts are not affected, because they count live blocks, not pages.

| rows | RSS before snapshot | live malloc | malloc zone allocated / resident | mapped file resident | footprint |
|---|---|---|---|---|---|
| 0 | 79.5 MB | 66,650 blocks / 15.4 MB | 15.1 / 4.9 MB | 10.8 MB | 28.9 MB |
| 50 | 84.2 MB | 79,688 / 21.8 MB | 21.6 / 21.6 MB | 17.6 MB | 39.7 MB |
| 150 | 103.3 MB | 91,089 / 27.2 MB | 26.9 / 42.5 MB | 27.6 MB | 46.7 MB |
| 300 | 116.9 MB | 105,473 / 32.5 MB | 32.2 / 49.4 MB | 34.5 MB | 50.6 MB |

## What grows

**1. Untyped malloc blocks of 0.9–2 KB: about 14 MB of the 17 MB malloc growth.**
`heap` puts 15.4 of the 17.1 MB growth under "non-object", meaning C/C++ blocks with no ObjC, Swift or CF class. The size histogram shows where it is:

| block size | r0 | r50 | r150 | r300 | growth |
|---|---|---|---|---|---|
| 1792 B | 241 | 1,497 | 2,741 | 3,721 | +5.95 MB |
| 1280 B | 145 | 1,125 | 2,258 | 3,274 | +3.82 MB |
| 896 B | 118 | 668 | 1,503 | 2,614 | +2.13 MB |
| 2048 B | 207 | 666 | 902 | 1,007 | +1.56 MB |
| 3584 B | 80 | 248 | 263 | 282 | +0.69 MB |

The rate falls per row. For the 1792 B blocks it is 25, then 12, then 6.5 per row over the three intervals. That shape fits a cache keyed by something whose new values thin out as typing goes on, such as distinct characters. It does not fit a per-keystroke leak.

**2. A standalone test reproduces the mechanism.**
A scratch AppKit program draws N distinct Han characters with `-[NSString drawAtPoint:withAttributes:]` in PingFang TC into a 2x bitmap. Each new glyph leaves one untyped block that stays live:

- 1,500 glyphs at 18 pt: +1,325 blocks of 1792 B, +7.3 MB live malloc.
- At 20 pt (the strip's `CandidateFont`) the blocks are 2048 B. At 14 pt (`_proofFont`) they are 1024 B.
- The growth is linear with no visible cap: 3,000 glyphs give 10.7 MB live and 6,000 give 17.4 MB.

The IME's growth falls in 896/1280/1792 rather than exactly the test's 1024/2048. That fits the same mechanism under different raster settings (a layer-backed window on the real screen rather than an offscreen bitmap). I did not prove the exact mapping from font size to block size.

**3. Font file pages: mapped-file resident +24 MB (10.8 → 34.5 MB).**
These are file-backed pages of PingFang and Apple Color Emoji, touched as new glyphs are drawn. The phase 6 breakdown attributes 30–41 MB to font mappings while composing. The `--summary` snapshots here do not split this by file.

**4. Decoded emoji glyph images: about 1.1 MB.**
CGImage, CGDataProvider, PNGReadPlugin, IIOImageRead, IIOImagePlus, CGImageMetadata and IIOImageProviderInfo each go 3 → 89 → 174 → 332. That is one set per distinct emoji the strip has drawn, about 3.4 KB each.

**5. Everything else is small.**
The largest typed growth is NSMutableDictionary storage, +0.31 MB. The tiny blocks (16–64 B) grow about 0.6 MB together. That fits the engine's learning maps, which only the installed IME has (`PersonalModel`'s `unordered_map` nodes, and `UserChoices`).

No ObjC/AppKit class grows in a way that would point at:

- autorelease pools not drained in IMK callbacks;
- per-client controller objects;
- candidate views.

## The engine on the same rows

The adapter is the engine alone, with no IMK, no drawing and no learning. From line 50 to line 300 its live malloc goes **down**, from 27,593 blocks / 22.7 MB to 23,348 / 16.6 MB, and RSS goes from 55.9 to 63.9 MB. Its 1792 B blocks go 211 → 242, and its 1280 B and 896 B blocks stay at 3 and 3–5. The largest growth is +0.31 MB in `std::vector<float>::assign`.

## Prove or refute

**Confirmed: the creep is on the IMK/AppKit side, and specifically in the CoreText/CoreGraphics glyph caches.** It is not caused by:

- autorelease pools;
- per-client controllers;
- the candidate strip's own objects.

It grows with the number of distinct glyphs drawn, at each font size the strip uses, and flattens once few new characters appear. That matches the earlier finding that the low point climbs in the first third and then levels off. It is not a leak, but it has no visible cap below several thousand glyphs. A user who sees a few thousand distinct characters keeps roughly 10–20 MB of glyph masks, plus the font pages behind them.

## No diff 5

The glyph cache belongs to CoreGraphics, and no public API limits its size. The fixes that would avoid it all change how the strip renders, and I did not try any:

- drawing glyphs as paths;
- drawing at fewer font sizes;
- pre-rendering.

Doing so would need the owner's call on text quality and CPU. I also did not test whether CoreGraphics empties this cache under system memory pressure. That would need simulated system-wide pressure, which I did not apply on the owner's Mac. e757b23e stays installed.
