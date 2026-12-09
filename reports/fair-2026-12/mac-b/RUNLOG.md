# macOS run log, set B (fair-eval 2026-12)

Runs of protocol §3a on set B (`tests/fair/fresh-2026-12-b.tsv`, 288 rows, SHA-256
35b66869bf5a57c8ad8711025e1d281bcb22a0ac74bfeabed4ee51784b8dc928) on the same Mac as set A: MacBookPro18,3, Apple M1 Pro,
16 GB, macOS 27.3 (26C60). Outputs were recorded and pushed only; nothing was compared with the reference sentences here.

So far only Project Key has been run on set B. The other input methods follow later.

## Procedure

The same as set A's batch (`../mac/RUNLOG.md`): the same driver (`imedrive` at 8c9144c, SHA-256
a7a59a9dee8a9df7aa1b181302792c9e7e7c5eb9d15b8a2f38776ec8720d6f58, 25 ms key delay), the same isolation and restore
(preferences exported and deleted, user data moved aside and SHA-256-checked on restore, release models-2026-12-08 installed
for each run), the same two warm-up rows, and the same memory sampling (`ps` RSS and `phys_footprint` every second;
`memory.tsv`, raw log in `memory-log.tsv.gz`). In addition, before each run the batch waited until the Mac had had no key
or mouse input for 120 s (`HIDIdleTime`); it never had to wait.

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

Every row came back, with the set's ids in order, and no guard stop. After each run Project Key's user data (12 files) was
restored and its SHA-256 verified, and its preferences domain was identical to the original.
