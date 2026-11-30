---
name: lumen-adr014-phase2a-regate-land
description: "2026-11-30 notebook t4-phase2a-regate-land: ADR-014 phase 2a pure move re-gated on a merged base (928c723) and landed — ctest 150/150 on the re-gate AND merged trees (self-captured logs), six ticketed seat runs all PASS each carrying seat-lock acquired (t1's re-echo), E6 green on the split tree (rc=1, shared DSO staged 374,600 B), N8 settled via t3, five merges 58b3f9d/f32aa4e/adcdc44/3aa5c33/89fb5fe + TODO tick 721a5e0 pushed; post-review fixes bff0f08+abe7e54 NOT in main at record time (closing landing owed); noise 3/3/0+1"
summary: "Phase 2a re-gated on merged base and landed (5 merges + push); ctest 150/150 ×2 trees, 6 seat runs PASS, E6 green on split tree; fixes bff0f08+abe7e54 branch-only — landing owed; noise 3/3/0+1"
modules: lx.shell, lx.shell.shared, scripts, docs
topics: adr014, regate, landing, pure-move, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran in
this memory-writer session, the rest are packet/gate records. Task `t4-phase2a-regate-land` —
the re-gate and landing of ADR-014 phase 2a ([[lumen-adr014-phase2a-shell-shared]]); worktree
`/home/dimmus/lumen-wt/t4-phase2a-regate-land` clean at HEAD **abe7e54** (mine), branch
`zcode/task/t4-phase2a-regate-land`. Gate **READY** (the gatekeeper re-derived the classifier
field-for-field at `--base a850172` and read every artifact; suite/smokes were judged from the
run's own captures, not re-run — stated). Closes TODO:201's phase-2a row (ticked on main
721a5e0, mine in the log).

**Built** (packet; merge hashes mine in the logs):
- Main merged into the surviving phase2a branch FIRST (928c723): the re-gated tree carries
  t1's smoke fixes, t3's DSO staging and the landed [panel] keys; the pure-move diff survives
  the merge unchanged — 29 files, 1 A + 18 M + 2 R098 + 8 R099, 104+/56− (gate-verified via
  `git diff -M adcdc44 3aa5c33` minus the ADR note).
- Branch merged into t4 (1a93a68 t3, ee21cd7 t2, ac5a9bf phase2a = the re-gate tree, 6c7872a
  the ADR-note merge — all mine in the worktree log); scripts/ui-bench.sh auto-merged carrying
  both t1's ticket re-echo and 39bf33c's `--e2e --dry-run` broker exemption (covered by ctest
  #81 ui_bench_e2e_dry_run inside the 150).
- **Landing** (Positive-work-lands): five non-ff merges into main — t1 58b3f9d, t2 f32aa4e,
  t3 adcdc44, phase2a 3aa5c33, t4 89fb5fe (all mine in main's log) — merged-tree re-gate green
  in `/home/dimmus/lumen/build/merge-gate` (LastTest.log present, mine), push over SSH with
  all five branches (push state = gate record, their `ls-remote`; not mine). TODO tick
  721a5e0 post-merge on main (second push).
- ADR-014's as-built section gained the 2a note (da61df9, committed on the phase2a branch).

**Evidence** (worktree `evidence/2026-11-30-phase2a-regate/` — gitignored, contents listed
mine: NOTES.md, ctest-regate.log, ctest-merge-gate.log, classify-regate.txt,
diff-hygiene-main.log, baseline-{drag,app}, task-{drag,app}, preserved-stray-root-Testing-dir/;
the 09:09 post-fix seat pair lives at the worktree root `drag-smoke-logs/` + `app-smoke-logs/`):
- ctest 150/150 (155 registered, `-LE bench`) TWICE, self-captured per t2's rule:
  ctest-regate.log 85.89 s (worktree build/test) and ctest-merge-gate.log 85.45 s
  (build/merge-gate, written 08:29 — after merge 89fb5fe 08:26, before tick 721a5e0 08:33):
  the merged tree WAS re-gated. test_protocol_conformance (#103) passed outright in both —
  the carried known_red knob was never exercised; layer_graph (#2, covering the diff's
  check-layer-graph.py change) sits inside the 150.
- Seat A/B, six brokered runs, all VERDICT: PASS: baseline/task × drag/app quartet (tickets
  07:58:43/07:59:34/08:00:18/08:10:18; baseline = detached worktree at 1a93a68, the pre-move
  tree) + post-fix tip pair (drag 09:09:32, app 09:09:52). Every run.log line 1 carries a
  distinct `seat-lock: acquired owner=… ticket=…` — t1's re-echo closed the 6th-strike
  broker-line trap. App WARN lists byte-identical on both sides = exactly the four GTK
  environmental rows (TODO:305-313). **E6 green on the split tree** — rc=1, shell_alive=1 on
  baseline-app, task-app AND the tip run (the row the 2026-11-29 gate failed change-caused),
  with liblx.shell.shared.so.0.3 (374,600 B) staged in task-app proving the split DSOs were
  actually loaded.
- N8 settled by deferral to t3's 12 interleaved rounds, exactly as the acceptance specifies
  ([[lumen-t3-shell-shared-dso-hygiene-n8]]; t3's evidence not re-verified in this ask —
  stated as such). No bench ran (classifier derived bench_ab=false).

**Decisions:**
- TODO tick as a post-merge commit on main (721a5e0) instead of riding a task-branch merge —
  the acceptance allows either, and committing after the push let the row name the real merge
  hashes truthfully; cost: a second push of main.
- The stray untracked `/home/dimmus/lumen/Testing/` (root-level LastTest.log — the clobber
  family's artifact) was MOVED into evidence as `preserved-stray-root-Testing-dir/`
  (preserved, not deleted) to satisfy the clean-main merge precondition.
- known_red `[test_protocol_conformance]` carried explicitly on the READY (owner sign-off
  knob, unexercised); app_smoke_tolerated_failset empty (default).

**Fuckups and fixes:**
1. **E6 comment overclaim** (review confirmed, low, fixed bff0f08): app-smoke.sh:1476 claimed
   split-less trees "run exactly as before"; the monolith staging is NOT gated on the split
   marker (split-less trees stage the fat monolith beside the copy — baseline-app's staged
   1,293,136 B monolith proves it). Fix is comment-only: the two `[[ -e ]] && cp -L` guards
   untouched, `bash -n` clean (reviewer's runs).
2. **desktop_entry.cppm pure-move exception** (review confirmed, low, fixed abe7e54): the
   "pure move" was module-line-only for nine files, but desktop_entry.cppm also carries two
   comment re-qualifications (base-vs-head blob diff = 3 hunks: module decl line 13 + comments
   21/126 — correct: bare `:partition` refs would name non-existent partitions of the new
   module). Recorded in ADR-014's as-built note so a future "module line only"
   move-verification is not surprised.
3. **The fixes are NOT in main** (residual at record time; mine: `git merge-base
   --is-ancestor` fails for both bff0f08 and abe7e54 vs main 721a5e0): main ships the
   pre-fix overclaiming comment, lacks the ADR exception note and the branch's RESOLVED TODO
   rows; the branch's RESOLVED overclaim row also kept an unchecked `- [ ]` (branch
   TODO.md:244). The gate authorized the closing landing — see the TODO row added below.
4. **No ctest artifact postdates the fixes** (logs 07:49/08:29 vs fixes 09:03/09:04): safe
   only because both fixes are docs/bash-comment-only; the 09:09 post-fix seat pair did
   exercise the fixed script live; the reviewer's own post-fix 150/150 run was uncaptured
   (status summary, not evidence).
5. The failing captured diff-hygiene-main.log (clang-format disagreement on 19 changed C++
   files + the script's own `local fmtlog` error, scripts/diff-hygiene.sh:92) adjudicated
   pre-existing: tray.cppm/app_catalog.cppm fail at the base commit too; the format debt is
   the tracked tree-wide decision (main TODO:293) and the `local` bug is tracked (main
   TODO:176, found 2026-11-24) — no duplicate row. The "(baseline 155)" count equality is
   structural only (no tests/ diff; the baseline worktree was deleted — no artifact).

**Host:** notebook; real-seat provenance in all six runs — 3200×1800 @59 Hz, hardware cursor
planes, `Lumen Inject Mouse` uinput, foreign-input INVALID guard; LUMEN_SMOKE_SCALE=1 on the
A/B quartet.

**Review noise 3/3/0 + 1 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger, packet record): itemized above are the two confirmed text
faults (bff0f08/abe7e54) and the preexisting diff-hygiene `local` bug; the review's verdict
additionally names two low findings (the unchecked `- [ ]`, the undelivered fixes —
themselves the closing-landing residual). Refuted: none.

**Why:** the gate discipline held end to end — merged-base re-gate, self-captured evidence,
merged-tree re-gate before push, post-fix seat re-run — but "landed" must mean main carries
the corrected text: a READY whose post-review fixes stay branch-only leaves the fault the
review caught live on main.

**How to apply:** finish the closing landing (TODO row below): merge `abe7e54` into main
(TODO.md hunks disjoint from 721a5e0 — auto-merges), flip the RESOLVED row's checkbox,
re-gate the merged tree with a fresh self-captured ctest log (`--output-log`, never
LastTest.log), push. Cite the evidence dirs only through this record and the branch — they
are gitignored. When verifying a "pure move", diff blobs, not file lists (finding 2 came
from a blob-level diff a file list calls clean).

Related: [[lumen-adr014-phase2a-shell-shared]] (the move this re-gates and lands),
[[lumen-t3-shell-shared-dso-hygiene-n8]] (the E6 staging + N8 rounds this consumes),
[[lumen-smoke-provenance-vt-agnostic]] (t1: the acquired-line re-echo every seat artifact
now carries), [[lumen-gate-evidence-self-capture]] (t2: the ctest --output-log rule both
logs follow), [[lumen-notebook-hw]], [[lumen-app-smoke-known-noise]] (the four GTK WARN
rows; E6 and N8 now adjudicated, not noise).
