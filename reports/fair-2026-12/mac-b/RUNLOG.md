# macOS run log, set B (fair-eval 2026-12)

Runs of protocol §3a on set B (`tests/fair/fresh-2026-12-b.tsv`, 288 rows, SHA-256
35b66869bf5a57c8ad8711025e1d281bcb22a0ac74bfeabed4ee51784b8dc928) on the same Mac as set A: MacBookPro18,3, Apple M1 Pro,
16 GB, macOS 27.3 (26C60). Outputs were recorded and pushed only; nothing was compared with the reference sentences here.

Project Key ran first (2026-12-09 20:09–20:30). The seven other input methods ran on 2026-12-10 from 01:25 to 04:23.
ZingIME (trial ended) and 超注音 (dropped by the owner) were not run.

## Procedure

The same as set A's batch (`../mac/RUNLOG.md`): the same driver (`imedrive` at 8c9144c, SHA-256
a7a59a9dee8a9df7aa1b181302792c9e7e7c5eb9d15b8a2f38776ec8720d6f58, 25 ms key delay), the same isolation and restore
(preferences exported and deleted, user data moved aside and SHA-256-checked on restore, release models-2026-12-08 installed
for each run), the same two warm-up rows, and the same memory sampling (`ps` RSS and `phys_footprint` every second;
`memory.tsv`, raw log in `memory-log.tsv.gz`). In addition, before each run the batch waited until the Mac had had no key
or mouse input for 120 s (`HIDIdleTime`); it waited once (see the end).

Project Key was the installed build that ran set A: 0.15.0 (24), executable SHA-256
d04164e43cd4eb2e37756ef7758e4bf3bab4aced877da91fcd40e9c529877423, every bundled resource file unchanged from
`../mac/systems.json` (checked before writing `systems.json` here).

**Typed condition: not run.** `fresh-2026-12-b-typed.tsv` is byte-identical to `fresh-2026-12-b.tsv` (the same SHA-256 in
`tests/fair/MANIFEST`), so a typed run would repeat the primary run.

**超注音 (chewing): not run**, on set A or set B. Its keys came out as plain ASCII without the Accessibility permission, and
the owner chose not to grant it (see `../mac/RUNLOG.md`).

## Runs

| condition | system | started | finished | rows | commit |
|---|---|---|---|---|---|
| primary | projectkey | 2026-12-09T20:09:15+08:00 | 2026-12-09T20:19:26+08:00 | 288 | 7f7c33f |
| context | projectkey | 2026-12-09T20:19:50+08:00 | 2026-12-09T20:30:14+08:00 | 288 | 8ee76cb |
| primary | bopomola | 2026-12-10T01:25:23+08:00 | 2026-12-10T01:35:31+08:00 | 288 | fd1c048 |
| primary | lingxi | 2026-12-10T01:35:54+08:00 | 2026-12-10T01:46:40+08:00 | 288 | b47ddec |
| primary | vchewing | 2026-12-10T01:47:03+08:00 | 2026-12-10T01:57:06+08:00 | 288 | 5166ffb |
| primary | mcbopomofo | 2026-12-10T01:57:28+08:00 | 2026-12-10T02:07:33+08:00 | 288 | eedb68d |
| primary | plainbopomofo | 2026-12-10T02:07:55+08:00 | 2026-12-10T02:18:05+08:00 | 288 | 9710031 |
| primary | bpmhalf | 2026-12-10T02:18:31+08:00 | 2026-12-10T02:42:36+08:00 | 288 | 5305f19 |
| primary | apple | 2026-12-10T02:42:58+08:00 | 2026-12-10T02:53:06+08:00 | 288 | dfa10b1 |
| context | bopomola | 2026-12-10T02:53:40+08:00 | 2026-12-10T03:03:48+08:00 | 288 | c417e8b |
| context | lingxi | 2026-12-10T03:04:09+08:00 | 2026-12-10T03:14:58+08:00 | 288 | d648deb |
| context | vchewing | 2026-12-10T03:15:20+08:00 | 2026-12-10T03:25:24+08:00 | 288 | f6ffc34 |
| context | mcbopomofo | 2026-12-10T03:27:46+08:00 | 2026-12-10T03:37:50+08:00 | 288 | faaa14e |
| context | plainbopomofo | 2026-12-10T03:38:12+08:00 | 2026-12-10T03:48:24+08:00 | 288 | 8c53026 |
| context | bpmhalf | 2026-12-10T03:48:51+08:00 | 2026-12-10T04:12:44+08:00 | 288 | 6a6de00 |
| context | apple | 2026-12-10T04:13:21+08:00 | 2026-12-10T04:23:30+08:00 | 288 | 8f9634c |

Every row of every run came back, with the set's ids in order, and no row is without a Han character. No run hit the
per-row guard, and no input method's version changed during a run.

## After the batch (2026-12-10 04:24)

- **What ran:** Project Key, BopoMola, 靈犀注音 (lingxi), vChewing-CHT, McBopomofo, McBopomofo Plain Bopomofo, ㄅ半注音
  (bpmhalf) and Apple Zhuyin, in the primary and context conditions: 16 runs of 288 rows. Each took about 10 minutes;
  bpmhalf took about 24.
- **Not run:** the typed condition (identical to primary), ZingIME (its trial has ended, as for set A) and 超注音 (dropped by
  the owner).
- **Project Key's build:** its two set B runs used the build installed for set A (executable d04164e4…). Afterwards, outside
  this evaluation, a memory-reduction build of Project Key was installed (executable
  c494269a0c7ff4653531d6f08a3b41d0ad680dd0e34d8ea2072bb05a8ef3b2ef). It was the installed Project Key while the seven
  others ran, and none of them uses it.
- **Bundles:** the seven input methods' executables and resources are identical to the fingerprint taken for set A
  (`systems.json` repeats those entries), and identical before and after this batch. 靈犀注音's external engine digest
  (b045d005938b5a07) is the same as in every set A run.
- **Isolation and restores:** as for set A. After every run, user data was moved back and its SHA-256 verified (Project Key
  12 files, 靈犀注音 4 files, Apple Zhuyin's phrase lexicon). McBopomofo's, vChewing's, Apple's and Project Key's preferences
  were identical to the originals, and ㄅ半注音's domain was absent, as before. BopoMola's and vChewing's containers are
  protected by macOS and were not isolated, as for set A. Nothing is left in `~/pk-fair/aside`.
- **Odd:**
  - At 03:25:34, after vChewing's context run, the idle check saw key or mouse input 22 s earlier. The batch waited about
    2 minutes for 120 s of no input, then started McBopomofo's context run.
  - 靈犀注音 started its updater (`0c-update`) every 30–60 s during both of its runs, as it did for set A. Each lived under a
    second (`memory.tsv` lists them).
- **Memory:** `memory.tsv` (peak RSS and footprint per process per run) and `memory-log.tsv.gz` (every second).
- **Current input source:** Project Key Bopomofo, as before.
