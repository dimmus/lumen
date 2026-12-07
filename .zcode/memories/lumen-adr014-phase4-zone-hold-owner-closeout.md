---
name: lumen-adr014-phase4-zone-hold-owner-closeout
description: "Closeout detail for the 2026-12-07 phase4-zone-hold-owner owner flip (981ef1d..be8eb3f): the five fuckups and their fixes (weak 9b shell-exit row, mid-file return, ADR §5.4 drift, base-side bench JSONs deleted with /tmp/lumen-bench-base, gatekeeper's ctest -N overwrote LastTest.log), the evidence chronology (ctest round timestamps, broker tickets, ui-bench run files, classifier trim), host findings (ui-bench ticket provenance caveat, review line drift)"
summary: "phase4-zone-hold-owner closeout: 5 fuckups (weak 9b row→7e72ce4, mid-file return→0abd557, ADR drift→be8eb3f, bench base JSONs lost with scratch, LastTest.log overwrite); tickets+bench detail"
modules: lx.compositor, harness
topics: adr014, phase-4, zone-hold, closeout, review-noise, evidence
metadata:
  node_type: memory
  type: project
---

Closeout detail for [[lumen-adr014-phase4-zone-hold-owner]] (2026-12-07, notebook): the
fuckup chronology and fine-grained evidence the main record summarizes. Worktree
`/home/dimmus/lumen-wt/phase4-zone-hold-owner`, HEAD `be8eb3f`, base `a1727b6`, branch
`zcode/task/phase4-zone-hold-owner`.

**Fuckups and fixes:**
- **9b's shell-exit row did not exercise its name** (review, medium): the shell connection
  was disconnected (test :1341) before the hold armed (:1345), so "the shell's exit under
  the hold changes nothing" only re-asserted hold persistence across another settle — a
  regression where a shell exit dropped the armed hold would still pass. Fixed `7e72ce4`:
  renamed to "the armed hold persists across another round trip with the shell gone
  (nothing moves)" with criterion `mw.height == with_owner && mw.configures ==
  configures_before` (also freezes configures — strictly more), and the §9b header plus
  an inline comment state the one-PID ordering constraint honestly.
- **9b's mid-file `return 1`** (:1375 pre-fix) skipped §10, §11 and the summary if a
  restarted shell's bind ever failed — unlike every other case in the file, which degrades
  to check()+continue. Unreachable in practice (the layer global is always advertised) and
  nonzero exit either way; fixed `0abd557` by wrapping the restart-dependent rows in
  `if (shell2.layers)` with fall-through to the disconnects/summary, the 'restarted shell
  bound' check left outside the guard (fixed tree :1381) so a failed bind is still
  recorded; disconnect() early-returns on a null display (:416-417).
- **ADR §5.4's draft sentence misdescribed the shipped machinery** (review, medium): "the
  shell's PID at its bind, as today" vs the bind entry now gone. Fixed `be8eb3f`: a
  16-line phase-4 as-built paragraph (ADR-014 :660-675, after the E5-rewrite sentence)
  records the owner-set tail by name — bind entry/on_shell_bound/set_zone_hold_pid/
  hold_pid_ and the shell_bridge bound handler gone, the logout's clear_zone_hold_owners(),
  owners exactly the hold_exclusive_zones enterers, the pid-0-rebind trap, coverage =
  case 9b in-process + E5's seat row — following the ADR's own as-built convention
  (:333-336 "750 ms" precedent; draft sentence stays).
- **Base-side bench artifacts deleted with the scratch worktree** (disclosed deviation d):
  the three interleaved base-side result JSONs from /tmp/lumen-bench-base no longer exist,
  so the base-vs-candidate comparison numbers are recorded nowhere auditable. Substance
  still covered on disk: candidate-vs-standing-baseline on the same host/driver (baseline
  git field '7c3e3a1-dirty', an ancestor of the base), and compositor code is identical
  981ef1d..be8eb3f (fix span = test + ADR only); the removed code is off the steady-frame
  path.
- **The gatekeeper's own `ctest -N` overwrote LastTest.log** (121-byte empty-run record),
  invalidating the reviewer's LastTest.log:5268 citation of the new row PASSing after the
  fact — the standing every-ctest-overwrites rule; the load-bearing evidence is the kept
  evidence-dir logs (ctest-round1/fix-regate-r1), which is why they are captured with -O.

**Evidence chronology** (all paths under the worktree): ctest logs
`evidence/2026-12-06-phase4-zone-hold-owner/` — ctest-baseline.log 03:30 (pre-change,
green), ctest-round1.log 04:28, ctest-fix-regate-r1.log 04:47 (after the last commit
04:45:23), count logs ctest-count-{baseline,gate}.log both 'Total Tests: 165' (identical
md5 — gate); 160 executed under the standard -LE bench gate (the 5 LABELS-bench tests).
Seat: `drag-smoke-logs/run.log:1` ticket-20261207045034-1164761-25059, rows a–j PASS,
'VERDICT: PASS' at :29; `app-smoke-logs/run.log:1` ticket-20261207045054-1165539-14304,
'VERDICT: PASS (warnings: B6 GTK …, G11 …, PSI scoped)' at :196, E5 row at :60. Bench:
`tests/bench/results/iritur-08fd3c-vulkan/{20261207-981ef1d,-2,-3}.json` (04:04–04:11) +
`iritur-08fd3c-none/20261207-be8eb3f.json` (05:01), each with a .seat.log ticket line;
ticket timestamps 04:50:34 → 04:50:54 → 05:00:49 — serialized, no overlap.

**Host findings:** ui-bench keeps no post-release broker journal and tees no run.log — its
ticket lines are script-asserted from LUMEN_SEAT_TICKET (per each .seat.log's own note) and
cannot be cross-checked after the fact, unlike the smokes' broker lines; provenance weaker
but format-consistent and timestamp-coherent. Review line numbers drift across the fix
span (the weak row :1364 → :1368) — cite the tree, not the review text.

Related: [[lumen-adr014-phase4-zone-hold-owner]] (the main record),
[[lumen-adr014-phase4-redesign-regate]] (base), [[lumen-zlm-panel-adr014-phase1]],
[[lumen-adr014-m6-pixel-parity]] (evidence-prose rule), [[lumen-notebook-hw]].
