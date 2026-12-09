# macOS run log (fair-eval 2026-12)

Runs of protocol §3a on the user's Mac: MacBookPro18,3, Apple M1 Pro, 16 GB, macOS
27.3 (26C60). Outputs were recorded and pushed only; nothing was compared with
the reference sentences here.

## Before the batch

- About 22:00 the user logged out and back in. That made four input methods available (McBopomofo, McBopomofo Plain Bopomofo,
  vChewing-CHT, ㄅ半注音), which had not appeared in System Settings' add list. The user then added every input source by hand.
- TIS enable and disable calls (`TISEnableInputSource`, `TISDisableInputSource`) return success but are silently ignored on
  macOS 27.3, and `com.apple.inputsources` is write-protected. The scripts never change the enabled list. It is whatever the
  user set.
- 22:04: `imedrive --list` showed nine of the ten sources. McBopomofo Plain Bopomofo was installed but not enabled; the user
  added it at about 22:07. After that, all ten were selected one by one, and each became the current input source.
- 22:04–22:10: the user was asked to stop using the Mac. The user left at about 22:08 and the smoke checks began at 22:10.
- Driver: `tools/fair-eval/mac/imedrive.swift` at 8c9144c, built with `swiftc -O`
  (SHA-256 a7a59a9dee8a9df7aa1b181302792c9e7e7c5eb9d15b8a2f38776ec8720d6f58), with the default 25 ms key delay.

## Isolation

Per input method, around every run (and every smoke check), by `iso.sh` (not part of the repo):

1. Select ABC, then quit the input method's processes. Deselecting first matters: macOS relaunches a selected input method that
   is killed, which during the smoke checks let 超注音 and 0c come back up mid-isolation (see below).
2. `defaults export` its preferences domain, then `defaults delete` it (ZingIME keeps its trial, onboarding and updater keys;
   the Chinese engine keeps its `migrationComplete*` keys). Then set only learning off, update checks off where they could
   pop up, and nothing else. Every key and its original value are listed in `systems.json`.
3. Record the SHA-256 of its user data, then move the data to `~/pk-fair/aside/<code>/`.
4. Project Key only: create `~/Library/Application Support/ProjectKey/models/2026-12-08/` holding the release models-2026-12-08
   files (SHA-256 checked against the published values) and `models-version.txt` = 2026-12-08. The bundled models are
   2026-11-09.

After the run: quit it the same way, delete whatever is at the data paths (made by the run), move the originals back and
check their SHA-256, and `defaults import` the original domain, checking it equals the export. A trap in the batch script
restores every input method on any exit.

Before each run the driver types two warm-up rows: smoke rows s002 and s003, which are in neither test set. Their output is
discarded. In the first smoke check, BopoMola's first row committed only after the driver had moved on, so its text landed in
row 2. The warm-up keeps a cold start from spilling into the first test row. With it, BopoMola's re-check was clean.

Protected containers, recorded as not isolated and never accessed: BopoMola's container; vChewing's container (its user phrases
and override model; its preferences live in ~/Library/Preferences and were reset); Apple TCIM's container and
`group.com.apple.inputmethod.chineseim`.

## Smoke checks (22:10–22:16)

Three smoke rows each. The check was only whether keys arrive and Return commits Han text of the right length (counts only):

    ===== projectkey 22:10:01
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2397 ms
    s002: syllables 11, han 11, other chars 0, 2004 ms
    s003: syllables 11, han 11, other chars 0, 2101 ms
    ===== bopomola 22:10:33
    imedrive exit 0
    s001: syllables 13, han 0, other chars 0, 2151 ms
    s002: syllables 11, han 24, other chars 0, 2659 ms
    s003: syllables 11, han 11, other chars 0, 2075 ms
    ===== lingxi 22:11:00
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2386 ms
    s002: syllables 11, han 11, other chars 0, 2025 ms
    s003: syllables 11, han 11, other chars 0, 2161 ms
    ===== zingime 22:11:28
    imedrive exit 0
    s001: syllables 13, han 0, other chars 41, 2167 ms
    s002: syllables 11, han 0, other chars 31, 1946 ms
    s003: syllables 11, han 0, other chars 38, 2024 ms
    ===== vchewing 22:11:55
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2455 ms
    s002: syllables 11, han 11, other chars 0, 1979 ms
    s003: syllables 11, han 11, other chars 0, 2059 ms
    ===== mcbopomofo 22:12:22
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2222 ms
    s002: syllables 11, han 11, other chars 0, 1988 ms
    s003: syllables 11, han 11, other chars 0, 2065 ms
    ===== plainbopomofo 22:12:49
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2209 ms
    s002: syllables 11, han 10, other chars 1, 2010 ms
    s003: syllables 11, han 10, other chars 0, 2106 ms
    ===== chewing 22:13:16
    imedrive exit 3
    guard: before s003 the window is not key, app not active, source tw.superime.inputmethod.ChaozhuyinMacOS.zhuyin
    s001: syllables 13, han 0, other chars 41, 2160 ms
    s002: syllables 11, han 0, other chars 35, 1956 ms
    ===== bpmhalf 22:13:42
    imedrive exit 0
    s001: syllables 13, han 11, other chars 0, 4995 ms
    s002: syllables 11, han 10, other chars 1, 4440 ms
    s003: syllables 11, han 10, other chars 0, 4908 ms
    ===== apple 22:14:17
    imedrive exit 0
    s001: syllables 13, han 13, other chars 0, 2291 ms
    s002: syllables 11, han 11, other chars 0, 2002 ms
    s003: syllables 11, han 11, other chars 0, 2058 ms
    ===== done 22:14:57

- **zingime: skipped.** Its free trial (started 2026-09-10) has ended. The bundle says "Chinese input is paused until you
  activate a license", and every key came out as plain ASCII.
- **chewing (超注音): not run, on set A or set B.** At the smoke checks it was not activated. Its help says it must be activated
  by signing in with Google, which starts a 28-day trial, and that it needs Accessibility permission granted by hand. Every key
  came out as plain ASCII, with and without the warm-up, and a guard stop followed when its Java process took activation. The
  files the smoke checks made in `~/Library/Application Support/Chaozhuyin` (`pid`, `preferences.dat`, `serialno`,
  `user_words_phrases.db`; none existed before) were deleted. On 2026-12-09 the owner signed in; a smoke check at 19:17 still gave
  plain ASCII on all three rows, because the Accessibility permission was not granted. The owner chose not to grant it, so
  超注音 is not run.
- **bopomola:** the first row was empty and its text arrived in row 2 (cold start), which led to the warm-up. The re-check at
  22:15 with the warm-up gave 13/11/11 Han for 13/11/11 syllables.
- **vchewing:** its basic layout is the Apple Zhuyin keyboard (`com.apple.keylayout.ZhuyinBopomofo`). The smoke rows came out
  exactly as written, so the driver's key codes give the right readings.
- **plainbopomofo, bpmhalf:** one or two characters short on some rows. That is their per-character default handling, which
  the protocol takes as is.
- **0c:** after its smoke restore (22:11:26) the relaunched 0c rewrote `input-method-stats.json` (per-launch counters: pid, start
  time, zero activations) and `notification-permission.json` (a check time). Both are rewritten on every 0c launch and hold no
  text. `user.json` and `update/agent-notice.json` still match their recorded SHA-256.

## Runs

| condition | code | started | finished | rows | commit | |
|---|---|---|---|---|---|---|
| primary | projectkey | 2026-12-08T22:17:43+08:00 | 2026-12-08T23:01:59+08:00 | 1341 | 6791ffd | |
| primary | bopomola | 2026-12-08T23:02:23+08:00 | 2026-12-08T23:45:52+08:00 | 1341 | 3eccd7f | |
| primary | lingxi | 2026-12-08T23:46:16+08:00 | 2026-12-09T00:32:05+08:00 | 1341 | a017213 | |
| primary | zingime | skipped | | | | |
| primary | vchewing | 2026-12-09T00:32:28+08:00 | 2026-12-09T01:15:48+08:00 | 1341 | b740d66 | |
| primary | mcbopomofo | 2026-12-09T01:16:10+08:00 | 2026-12-09T01:59:41+08:00 | 1341 | 54f0e80 | |
| primary | plainbopomofo | 2026-12-09T02:00:02+08:00 | 2026-12-09T02:43:33+08:00 | 1341 | c5c02cc | |
| primary | chewing | skipped | | | | |
| primary | bpmhalf | 2026-12-09T02:43:59+08:00 | 2026-12-09T04:15:55+08:00 | 1341 | 4f3c198 | |
| primary | apple | 2026-12-09T04:16:30+08:00 | 2026-12-09T05:00:13+08:00 | 1341 | 7b23d4b | |
| typed | projectkey | 2026-12-09T05:00:49+08:00 | 2026-12-09T05:44:42+08:00 | 1341 | 4904c89 | |
| typed | bopomola | 2026-12-09T05:45:04+08:00 | 2026-12-09T06:28:33+08:00 | 1341 | 986261b | |
| typed | lingxi | 2026-12-09T06:28:55+08:00 | 2026-12-09T07:14:31+08:00 | 1341 | ab5423c | |
| typed | zingime | skipped | | | | |
| typed | vchewing | 2026-12-09T07:14:53+08:00 | 2026-12-09T07:58:13+08:00 | 1341 | 750a3d4 | |
| typed | mcbopomofo | 2026-12-09T07:58:34+08:00 | 2026-12-09T08:42:06+08:00 | 1341 | 08dc635 | |
| typed | plainbopomofo | 2026-12-09T08:42:27+08:00 | 2026-12-09T09:26:06+08:00 | 1341 | 5a0f231 | |
| typed | chewing | skipped | | | | |
| typed | bpmhalf | 2026-12-09T09:26:33+08:00 | 2026-12-09T10:59:11+08:00 | 1341 | f4726a0 | |
| typed | apple | 2026-12-09T10:59:45+08:00 | 2026-12-09T11:43:27+08:00 | 1341 | bc83182 | |
| context | projectkey | 2026-12-09T11:44:02+08:00 | 2026-12-09T12:28:08+08:00 | 1341 | fe2d576 | |
| context | bopomola | 2026-12-09T12:28:30+08:00 | 2026-12-09T13:11:58+08:00 | 1341 | 14edf76 | |
| context | lingxi | 2026-12-09T13:12:20+08:00 | 2026-12-09T13:57:58+08:00 | 1341 | b27526b | |
| context | zingime | skipped | | | | |
| context | vchewing | 2026-12-09T13:58:20+08:00 | 2026-12-09T14:41:37+08:00 | 1341 | 166babc | |
| context | mcbopomofo | 2026-12-09T14:42:00+08:00 | 2026-12-09T15:25:27+08:00 | 1341 | 5854d05 | |
| context | plainbopomofo | 2026-12-09T15:25:48+08:00 | 2026-12-09T16:09:27+08:00 | 1341 | f20bebb | |
| context | chewing | skipped | | | | |
| context | bpmhalf | 2026-12-09T16:09:56+08:00 | 2026-12-09T17:42:22+08:00 | 1341 | 1c9efba | |
| context | apple | 2026-12-09T17:42:56+08:00 | 2026-12-09T18:26:40+08:00 | 1341 | f8c15e2 | |

Batch started 2026-12-08 22:17:29, ended 2026-12-09 18:27:04.

Guard failures, restarts, version changes and failures:

    (none)

No update or nag window appeared during the runs (the guard stops a run when the driver's window loses focus). Project Key's
bundle version and executable SHA-256 were recorded before and after every run. They did not change, so no run had to be redone.

## Restores

    22:10:30 restore projectkey: data SHA-256 verified (12 files)
    22:10:30 restore projectkey: prefs org.projectkey.inputmethod.ProjectKey identical to the original
    22:10:30 restored projectkey
    22:10:58 restored bopomola
    22:11:26 restore lingxi: data SHA-256 verified (4 files)
    22:11:26 restored lingxi
    22:11:53 restore zingime: prefs tw.zingime.inputmethod.ZingIME identical to the original
    22:11:53 restored zingime
    22:12:20 restore vchewing: prefs org.atelierInmu.inputmethod.vChewing identical to the original
    22:12:20 restored vchewing
    22:12:47 restore mcbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    22:12:47 restored mcbopomofo
    22:13:14 restore plainbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    22:13:14 restored plainbopomofo
    22:13:40 restore chewing: prefs tw.superime.inputmethod.ChaozhuyinMacOS absent, as before
    22:13:40 restored chewing
    22:14:15 restore bpmhalf: prefs com.waynesan.inputmethod.BopomofoHalf absent, as before
    22:14:15 restored bpmhalf
    22:14:55 restore apple: data SHA-256 verified (1 files)
    22:14:55 restore apple: prefs com.apple.inputmethod.CoreChineseEngineFramework identical to the original
    22:14:55 restored apple
    22:15:42 restore chewing: data SHA-256 verified (2 files)
    22:15:42 restore chewing: prefs tw.superime.inputmethod.ChaozhuyinMacOS absent, as before
    22:15:42 restored chewing
    22:16:17 restored bopomola
    23:02:04 restore projectkey: data SHA-256 verified (12 files)
    23:02:04 restore projectkey: prefs org.projectkey.inputmethod.ProjectKey identical to the original
    23:02:04 restored projectkey
    23:45:56 restored bopomola
    00:32:09 restore lingxi: data SHA-256 verified (4 files)
    00:32:09 restored lingxi
    01:15:52 restore vchewing: prefs org.atelierInmu.inputmethod.vChewing identical to the original
    01:15:52 restored vchewing
    01:59:45 restore mcbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    01:59:45 restored mcbopomofo
    02:43:37 restore plainbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    02:43:37 restored plainbopomofo
    04:16:00 restore bpmhalf: prefs com.waynesan.inputmethod.BopomofoHalf absent, as before
    04:16:00 restored bpmhalf
    05:00:30 restore apple: data SHA-256 verified (1 files)
    05:00:30 restore apple: prefs com.apple.inputmethod.CoreChineseEngineFramework identical to the original
    05:00:30 restored apple
    05:44:47 restore projectkey: data SHA-256 verified (12 files)
    05:44:47 restore projectkey: prefs org.projectkey.inputmethod.ProjectKey identical to the original
    05:44:47 restored projectkey
    06:28:38 restored bopomola
    07:14:35 restore lingxi: data SHA-256 verified (4 files)
    07:14:35 restored lingxi
    07:58:17 restore vchewing: prefs org.atelierInmu.inputmethod.vChewing identical to the original
    07:58:18 restored vchewing
    08:42:10 restore mcbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    08:42:10 restored mcbopomofo
    09:26:11 restore plainbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    09:26:11 restored plainbopomofo
    10:59:15 restore bpmhalf: prefs com.waynesan.inputmethod.BopomofoHalf absent, as before
    10:59:15 restored bpmhalf
    11:43:44 restore apple: data SHA-256 verified (1 files)
    11:43:44 restore apple: prefs com.apple.inputmethod.CoreChineseEngineFramework identical to the original
    11:43:44 restored apple
    12:28:13 restore projectkey: data SHA-256 verified (12 files)
    12:28:13 restore projectkey: prefs org.projectkey.inputmethod.ProjectKey identical to the original
    12:28:13 restored projectkey
    13:12:02 restored bopomola
    13:58:02 restore lingxi: data SHA-256 verified (4 files)
    13:58:02 restored lingxi
    14:41:41 restore vchewing: prefs org.atelierInmu.inputmethod.vChewing identical to the original
    14:41:41 restored vchewing
    15:25:31 restore mcbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    15:25:31 restored mcbopomofo
    16:09:31 restore plainbopomofo: prefs org.openvanilla.inputmethod.McBopomofo identical to the original
    16:09:31 restored plainbopomofo
    17:42:26 restore bpmhalf: prefs com.waynesan.inputmethod.BopomofoHalf absent, as before
    17:42:26 restored bpmhalf
    18:26:56 restore apple: data SHA-256 verified (1 files)
    18:26:56 restore apple: prefs com.apple.inputmethod.CoreChineseEngineFramework identical to the original
    18:26:56 restored apple

SHA-256 of the user data moved aside and verified after restore (latest isolation of each input method):

- **projectkey**
  - `26085c9d3a8ce5e5681374b417839b82530a294104638895ee98d766bd66c4e4` ~/Library/Application Support/ProjectKey/phrases.txt
  - `f485495366074a0e865c0678fed154f98c1e57c8320f54e04bcb0f7a6f500a4b` ~/Library/Application Support/ProjectKey/.DS_Store
  - `dbdff0b7159d72833f86e455edcb48655129f58a9b29e8108cf90b43d8a375ac` ~/Library/Application Support/ProjectKey/models/2026-11-27/chars.bin
  - `2ebd04fe296ae9f8f604cb3418e754cd887bcbb49bc568f7e198df0de1e769cc` ~/Library/Application Support/ProjectKey/models/2026-11-27/models-version.txt
  - `6708f36fb538c788d49495b9a042abe6d54ebf2a7d4cb44be6103afd0034fa7f` ~/Library/Application Support/ProjectKey/models/2026-11-27/sentence.bin
  - `b14c366c41cc9f62dc20ec1a0885f278cf9681076d98027012a910fca5e89639` ~/Library/Application Support/ProjectKey/models/2026-11-27/LICENSE-LGPL-2.1.txt
  - `bff91ebb8910cf6265a28c27b266bbf8b09f2e0f72423b17a8969cfd91df5b95` ~/Library/Application Support/ProjectKey/models/2026-11-27/bigram.bin
  - `c9c6c09e9c64118fd8a8eccd3012f9b4d57bfff709974d33a6f0e3fbd90b394d` ~/Library/Application Support/ProjectKey/models/2026-11-27/MODELS-NOTICE.txt
  - `7e329eb5a496969dfd7df34910e88f40d2fae7baacdc89f687658f855a6c3a5a` ~/Library/Application Support/ProjectKey/models/2026-11-27/data.txt
  - `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` ~/Library/Application Support/ProjectKey/exclude-phrases.txt
  - `8d0681dbb5e8b16a7a39528c4a1e3f5694cabb1dea20f9d382de46d24cb0b1f4` ~/Library/Application Support/ProjectKey/personal.txt
  - `35c64ed246e638f8b2c5c6e1f9d9afcdf4ca5b57bc8ad50d289baa5000692ec7` ~/Library/Application Support/ProjectKey/choices.txt
- **lingxi**
  - `88560b9fe5be4d4bf8ea67d0335a045e98e7e82afee2f9ec9777032f6dd81627` ~/Library/Application Support/0c/user.json
  - `74493dfe1c7b1a977d35b51cfcbe2792de233ccf51130735efc4dc187f0489da` ~/Library/Application Support/0c/input-method-stats.json
  - `172df4565ea8dc6c9e798283f16f9ee9937f49881a1603d28d185ee9fe12b176` ~/Library/Application Support/0c/notification-permission.json
  - `618de7d9f46f3f697d827a1b6d84974760d5deda62e4e592adaa3c646602a94c` ~/Library/Application Support/0c/update/agent-notice.json
- **chewing**
  - `78e6442b4c9ca7062c5724e383973d8aad6787cca57efd695791a1ca00c3ed55` ~/Library/Application Support/Chaozhuyin/user_words_phrases.db
  - `aaf5271aa81b703d7a1f9931effddedc2954d1a39fac1823459e59989922d5f7` ~/Library/Application Support/Chaozhuyin/pid
- **apple**
  - `466d5bb4368160b3ecafcbdba4cb9c5769b330a72045557a53153ec0bd211408` ~/Library/Dictionaries/DynamicPhraseLexicon_zh_Hant_zhuyin.db

## Memory

Sampled from 2026-12-09 01:48 (added during the primary mcbopomofo run, which is covered only from then on). The primary
projectkey, bopomola, lingxi and vchewing runs have no figures; their memory comes from their typed and context runs.

- Every second, `ps -axo pid=,rss=,lstart=,comm=` finds the processes of each input method by executable path, so a process
  that restarts is picked up under its new pid. The log records RSS and phys_footprint, the "Memory" figure Activity Monitor shows,
  read with `proc_pid_rusage(RUSAGE_INFO_V2)`. It agreed with `footprint -p` (13.98 MB vs 13 MB for McBopomofo).
- Processes: projectkey `ProjectKey`; bopomola `shanjie` (善解輸入法.app); lingxi `0c`, `0c-server` and its `python3` engine;
  zingime `ZingIME`, `ZingIME-reranker`; vchewing `vChewing`; mcbopomofo and plainbopomofo share `McBopomofo`; chewing
  `ChaozhuyinMacOS` and its `java`; bpmhalf `BopomofoHalf`; apple `TCIM_Extension` (TCIM.app/Contents/PlugIns).
- `memory.tsv` gives, per run and per process of the input method under test, the peak RSS and peak phys_footprint between the
  run's `started` and `finished` times, the sample count, and the process start time. A process started after that run's
  isolation is a fresh one. The raw log is `memory-log.tsv.gz`, committed at the end of each pass and of the batch.

## Input sources

Before the batch (22:08, after the user had added them):

| source | name | state |
|---|---|---|
| `com.apple.inputmethod.TCIM.Zhuyin` | Zhuyin – Traditional | enabled |
| `com.apple.inputmethod.ChineseHandwriting` | Trackpad Handwriting | enabled |
| `com.apple.inputmethod.TCIM.Shuangpin` | Shuangpin – Traditional | enabled |
| `org.projectkey.inputmethod.ProjectKey.ProjectKey.Bopomofo` | Project Key Bopomofo | enabled |
| `com.biggo.inputmethod.0c.Bopomofo` | 靈犀注音 | enabled |
| `tw.zingime.inputmethod.ZingIME.ZingIME.Bopomofo` | ZingIME | enabled |
| `com.nyanako.inputmethod.shanjie.shanjie.zhuyin` | BopoMola | enabled |
| `tw.zingime.inputmethod.ZingIME.ZingIME.PlainBopomofo` | ZingIME (Plain) | enabled |
| `tw.superime.inputmethod.ChaozhuyinMacOS.zhuyin` | 超注音 | enabled |
| `org.openvanilla.inputmethod.McBopomofo.McBopomofo.Bopomofo` | Bopomofo | enabled |
| `org.atelierInmu.inputmethod.vChewing.IMECHT` | vChewing-CHT | enabled |
| `com.waynesan.inputmethod.BopomofoHalf.BopomofoHalf.Bopomofo` | ㄅ半注音 | enabled |
| `org.openvanilla.inputmethod.McBopomofo.McBopomofo.PlainBopomofo` | Plain Bopomofo | enabled |
| `com.apple.inputmethod.TCIM.WBH` | Stroke – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Cangjie` | Cangjie – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.ZhuyinEten` | Zhuyin Eten – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Jianyi` | Sucheng – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Pinyin` | Pinyin – Traditional | not enabled |
| `org.atelierInmu.inputmethod.vChewing.IMECHS` | vChewing-CHS | not enabled |

After the batch:

| source | name | state |
|---|---|---|
| `com.apple.inputmethod.TCIM.Zhuyin` | Zhuyin – Traditional | enabled |
| `com.apple.inputmethod.ChineseHandwriting` | Trackpad Handwriting | enabled |
| `com.apple.inputmethod.TCIM.Shuangpin` | Shuangpin – Traditional | enabled |
| `org.projectkey.inputmethod.ProjectKey.ProjectKey.Bopomofo` | Project Key Bopomofo | enabled |
| `com.biggo.inputmethod.0c.Bopomofo` | 靈犀注音 | enabled |
| `tw.zingime.inputmethod.ZingIME.ZingIME.Bopomofo` | ZingIME | enabled |
| `com.nyanako.inputmethod.shanjie.shanjie.zhuyin` | BopoMola | enabled |
| `tw.zingime.inputmethod.ZingIME.ZingIME.PlainBopomofo` | ZingIME (Plain) | enabled |
| `tw.superime.inputmethod.ChaozhuyinMacOS.zhuyin` | 超注音 | enabled |
| `org.openvanilla.inputmethod.McBopomofo.McBopomofo.Bopomofo` | Bopomofo | enabled |
| `org.atelierInmu.inputmethod.vChewing.IMECHT` | vChewing-CHT | enabled |
| `com.waynesan.inputmethod.BopomofoHalf.BopomofoHalf.Bopomofo` | ㄅ半注音 | enabled |
| `org.openvanilla.inputmethod.McBopomofo.McBopomofo.PlainBopomofo` | Plain Bopomofo | enabled |
| `com.apple.inputmethod.TCIM.WBH` | Stroke – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Cangjie` | Cangjie – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.ZhuyinEten` | Zhuyin Eten – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Jianyi` | Sucheng – Traditional | not enabled |
| `com.apple.inputmethod.TCIM.Pinyin` | Pinyin – Traditional | not enabled |
| `org.atelierInmu.inputmethod.vChewing.IMECHS` | vChewing-CHS | not enabled |

Enabled before 21:30 (21:03), among these: Apple Zhuyin, Project Key, 靈犀注音. The other third-party ones were added for this
test; ZingIME (Plain) was added by mistake. Trackpad Handwriting and Shuangpin – Traditional also became enabled after 21:03
(Shuangpin between 22:04 and 22:08).

## After the batch (2026-12-09 18:30)

- Nothing is left in `~/pk-fair/aside` from the runs, and no restore reported a SHA-256 or prefs mismatch.
- User data, compared with the SHA-256 recorded when it was moved aside:
  - **projectkey:** all 12 files match.
  - **apple:** the phrase lexicon matches.
  - **lingxi:** `user.json` and `update/agent-notice.json` match. `input-method-stats.json` and `notification-permission.json`
    were rewritten at 13:58, when 0c relaunched after its last restore. They are per-launch counters and a check time, rewritten
    on every launch, and hold no text.
  - **mcbopomofo, plainbopomofo, zingime, bpmhalf:** had no user data, and none exists now.
  - **chewing:** the files its smoke check created were deleted.
- Preferences compared with the exports taken before the first smoke check:
  - **Project Key, McBopomofo, ZingIME, Apple's Chinese engine:** identical.
  - **vChewing:** differs only in `_SecurityAgent_SessionBootedAt` and `_SecurityAgent_SessionHeartbeatAt`, which vChewing
    writes itself while it runs.
- Bundles (`hash_bundles.py`): every executable and resource tree is identical to the fingerprint taken before the batch.
- Current input source: Project Key Bopomofo, as before the batch.
