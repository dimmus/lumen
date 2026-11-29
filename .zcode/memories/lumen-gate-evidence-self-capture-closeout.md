---
name: lumen-gate-evidence-self-capture-closeout
description: "Evidence detail for t2-gate-evidence-self-capture (2026-11-30, notebook): salvaged green -LE bench suite artifact (150/150, LastTest.log numbers by registration index), computed 155=155 counts, seat smokes corroborative-only (no broker line at base), the 10th-12th LastTest.log clobber strikes, review findings disposition"
summary: "Detail for lumen-gate-evidence-self-capture: salvaged green suite 150/150, 155=155 counts, smokes corroborative-only, strikes 10-12, findings disposition"
modules: harness
topics: gate, ctest, evidence, lasttest-log
metadata:
  node_type: memory
  type: project
---

Close-out detail for [[lumen-gate-evidence-self-capture]] (the studio ctest self-capture +
LastTest.log-never-readable rule task, gate READY at 29764b3, landing owed). Facts marked
"mine" ran in the memory-writer session; the rest are packet/gate records.

**Evidence** (gate READY)
- Classifier docs-only reproduced twice (--base f167c66): required flags all false, render_path
  false, 5 files, host notebook. Caveat: docs-only is path-based (`^\.zcode/`,
  scripts/classify-change.py:64) — the .dwf.ts is executable harness code, so docs-only means
  "no compositor/seat/render surface", not "no code changed"; no test or eval covers the studio
  harness itself.
- Counts computed: `ctest -N` → **155** = baseline 155 (implementer + gatekeeper), no tests
  dropped; the gate's own `-N -O …/ctest-count-gate.log` produced a populated capture (Total
  Tests: 155) while rewriting LastTest.log — the ask's mechanism demonstrated live on this host
  (ctest 4.5.1).
- Green suite artifact: the run's own baseline (~02:4x) and post-fix re-gate (~03:36+) suites
  left no artifact, but the fixer salvaged the uncaptured 03:09–03:11 full-suite LastTest.log
  verbatim into worktree evidence/2026-11-30-phase2a-regate/ctest-suite-0309-salvaged.log
  (486,604 B = 1,010-byte provenance header + 485,594 B body; header honestly marks argv
  reconstructed, exit unrecorded): 150× 'Test Passed.', 0 ***Failed; missing registration
  indices exactly the 5 bench-labeled tests (probe: `ctest -R '^test_seatless_virtual_start$'`
  logs '155/155 Testing:' — LastTest.log numbers by registration index, M = total registered) →
  a complete `-LE bench` run was green, tolerated known-red test_protocol_conformance itself
  passing. The header's "full 155-test suite" wording overstates: 150 of 155 executed.
- Seat smokes (drag + app, --join-seat-session): artifacts show PASS (compositor exit=0, card2
  i915, drag errors+warnings=0) but `grep -rn seat-lock` over drag-smoke-logs/ + app-smoke-logs/
  finds nothing — INVALID as quoted brokered evidence per .zcode/skills/lumen-seat/SKILL.md:28-32,
  corroborative only; non-load-bearing (the classifier requires no seat evidence). Root cause:
  the scripts' ticket echo landed on main 9a619b1, postdating base f167c66 — base's smokes
  structurally cannot carry the line ([[lumen-smoke-provenance-vt-agnostic]]).
- tsc unavailable on this host (only npx/node, no node_modules/.bin/tsc) — the reviewer's
  zero-parse-breakers evidence (TS2304×117, TS1309×66, TS1108×3, all ambient) stands
  unreplicated; first live parse/execute of the edited dwf.ts = next run start or an
  AmendWorkflow reload.

**Fuckups and fixes**
1. **The clobber family's 10th–12th strikes landed inside the task that fixed it** (numbering
   per [[lumen-smoke-provenance-vt-agnostic]]'s 9th): an uncaptured full 155-test suite ran in
   the worktree 03:37–03:38 (post-29764b3, no -O, zero failures — unquotable per the new rule),
   the packet analyst's bare `ctest -N` at 03:53 rewrote LastTest.log to a 121-byte stub, and
   the gate's own `-N` probe at 04:02 clobbered it again (mtime 03:57:42→04:02:26) — that one
   carried -O, so its capture survived: the rule demonstrated by the very runs that violated it.
   Fix: capture at run time, never read back.
2. **Same-day evidence-dir reuse** (review finding 1, confirmed, fixed 29764b3): evDirOf
   returned the same `evidence/<TODAY>-<card.id>` on a same-day resume and the fixed step names
   meant a re-invoked step overwrote its earlier capture — against the evidence contract ("never
   reuse an existing evidence directory"; "never merge stdout from different binaries or
   overwrite an earlier failure"). Bounded: distinct steps never collided; next-day runs got
   fresh dated dirs.

Related: [[lumen-gate-evidence-self-capture]] (the rule + the fix), [[lumen-notebook-hw]].
