---
name: lumen-panel-t1-closeout-land-resume
description: "2026-12-08 notebook iritur: t1-closeout-land resume run (reconstruct the 2 stale c499a2e provenance side-cars, re-gate at pinned a44e4c2, land) returned NOT_READY — the fix round committed e796a32 (harness: classify-change.py merge-base resolution + dwf.ts) and b3f401d (panel paint_ledger_ NOTE) onto the pinned branch, breaking HEAD=a44e4c2 (classify 5→7 files +harness-scripts class; panel binaries rebuilt 20:43-20:44, >77 min after the 19:15-19:25 seat window); ctest 160/161 modulo known_red #112, counts 166/166, drag-smoke PASS (no panel coverage), app-smoke FAIL ×2 on T3 (attempt 2 clobbered attempt 1 — overwrite strike 3), review noise 6/6/0+3."
summary: "t1-closeout-land resume: fix round broke the pinned a44e4c2 candidate (e796a32+b3f401d, 7 files); ctest 160/161, counts 166/166, app-smoke T3 FAIL ×2; NOT_READY, noise 6/6/0+3."
modules: lx.shell.panel, tests, scripts
topics: gate, provenance, app-smoke, candidate-pin, t1, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur (card2 i915 + card1 nouveau, hasvk hardware Vulkan
present so BLOCKED-ON-HOST never applies, eDP-1 3200×1800@59.98 Hz, scale 1), worktree
`/home/dimmus/lumen-wt/t1-closeout-land`, branch `zcode/task/t1-closeout-land`, merge-base
`4defc5c`, pinned candidate **`a44e4c2`**, actual tip **`b3f401d`** after the fix round,
main `55e796a` (1 memory commit ahead of origin/main `4defc5c`). Extends
[[lumen-panel-t1-closeout-land]] (run 1: gate BLOCKED solely on two stale `c499a2e`
provenance docs) and [[lumen-panel-t1-closeout]]. Gate **NOT_READY** — branch + evidence
delivered to the owner, unmerged/unpushed, no smokes re-run on agent initiative.

- **The run's contract (resume handoff):** reconstruct the two untracked provenance
  side-cars (GAP 1: write `evidence/2026-12-08-t1-closeout-land/machine-context.txt` as
  a labeled FAITHFUL RECONSTRUCTION of the 19:15–19:26 window; GAP 2: amend
  `evidence/2026-12-08-t1-closeout/m2-decision-packet.md:94-118` to the true tip),
  re-gate READY at `a44e4c2` with packet-carried brokered seat artifacts, then merge →
  merged-tree ctest → SSH push. resumeMode (`lumen-development-studio.dwf.ts:505-510,
  644-650`): **zero tracked edits, HEAD stays `a44e4c2`** (`/evidence/` gitignored,
  `.gitignore:13-14`, owner decision `8086418`). Implement stage honored it: edited
  nothing; branch clean at `a44e4c2`, 10 commits over `4defc5c` touching exactly 5 files,
  `git ls-files evidence/` empty.
- **The fuckup — the fix round broke the pinned candidate:** the fixer committed
  `e796a32` 20:43:05 ("fix(harness): product diffs in gate asks, known-red scan and the
  classifier cite the merge-base form" — `git merge-base` resolution in
  `scripts/classify-change.py:97-100`, `dwf.ts:771/797/1064/1066`) and `b3f401d`
  20:43:39 ("docs(panel): NOTE the paint_ledger_ cap", `items.cpp:1428-1434`) **onto the
  pinned branch**:
  - Acceptance #1/#4 FAIL: HEAD moved off `a44e4c2`; classify (my run,
    `python3 -I scripts/classify-change.py --repo . --base 55e796a --head <sha>`):
    `a44e4c2` → `["logic","seat-surface"]`, 5 files; `b3f401d` →
    `["harness-scripts","logic","seat-surface"]`, 7 files.
  - Rebuilt `liblx.shell.panel.so.0.3.0` (20:43:21) + `lumen-panel` (20:44:02, my
    `stat`) >77 min after the 19:15–19:25 seat window — re-creating the
    tip-short-of-HEAD provenance blocker that GAP 1/GAP 2 existed to close, now one
    commit further away.
  - Out-of-scope `.zcode/`+`scripts/` harness change bundled onto a panel landing
    branch; the new merge-base behavior is unpinned (`grep -c merge.base
    tests/smoke_harness.sh` → 0) and `dwf.ts:1133`'s boot-path check keeps the
    endpoint-diff form, which hard-blocks READY branches whenever main advances on
    lumen-dm. ([[lumen-gate-classifier-panel-paths]] is the classifier's own record.)
- **Evidence at the rebuilt tip:**
  - **ctest PASS modulo known_red:** post-fix `evidence/2026-12-08-t1-closeout-land-2/
    ctest-fix-regate-r1.log` (20:45): "99% tests passed, 1 tests failed out of 161",
    sole red `#112 test_protocol_conformance` (owner-sign-off `known_red`; 7/242
    session-lock rows on active Session 12 eDP-1 vs 6/242 HEADLESS-1 in baseline). 
    `ctest -N` = **166 in both** `-land/ctest-count-baseline.log` and
    `-land-2/ctest-count-gate.log` (my tail). `scripts/diff-hygiene.sh 4defc5c` clean.
  - **Drag-smoke PASS, zero panel coverage:** `drag-smoke-logs/run.log` (ticket
    `20261208204908-1039234-6221`) `VERDICT: PASS` (11 PASS / 1 scoped PSI WARN /
    0 FAIL) — but it launches only `lumen-compositor` + `lumen-square`, so it adds no
    runtime coverage of the panel diff at all.
  - **App-smoke FAIL ×2, T3 only:** attempt 2 (`app-smoke-logs/run.log`, ticket
    `20261208205942-1069469-24963`) `VERDICT: FAIL` at :196 solely on T3 (:121: fifo
    presented 117/120 discarded 3) — missed vblank frame=9099 (flip seq=5089743) →
    frame=9100 `commit=deferred area=5760000 encode_us=11346`
    (`app-smoke-logs/compositor.log:26123-26130`, verified by reading that range).
    Causally isolated from the diff (surface=185 `lumen-panel` made zero commits during
    the burst; `lumen-compositor` does not link `liblx.shell.panel`; the identical
    binary passed T3 120/120 at `c499a2e`) — yet **not countable as a seat PASS**:
    attempt 1's logs were clobbered by attempt 2 and no clean rerun ran. Panel rows all
    green: E1–E6, Q5, N5, N6, N8; 174 PASS / 5 known WARNs; 391 `panel.strip` draw lines.
- **Artifact-overwrite family, strike 3** (strike 1: closeout final3 panel.log; strike
  2: the fix-round re-run — both in [[lumen-panel-t1-closeout]]): attempt 2 reused
  attempt 1's `--logs` path (only an orphan `ui-demo-KuMLEu` 20:59:34 remains of
  attempt 1). The standing rule proposal — seat scripts refuse or ticket-suffix an
  existing `--logs` dir — is now triple-warranted.
- **Packet-mechanics traps:** resumeMode skips `baselineCountOf` (`dwf.ts:556`) so the
  workflow emitted "suite count not computable" although both 166-count files exist on
  disk; `gate_runs.baseline` cited a non-existent
  `-land-2/ctest-baseline.log` (the real baseline capture lives in `-land/`); `required`
  carried the stale 9-file endpoint diff — packet integrity INVALID on three fields.
- **Review noise: raised 6 / confirmed 6 / refuted 0 / preexisting 3** — GAP 1 (missing
  machine-context side-car), GAP 2 (packet still stamped `c499a2e`), and
  pins-red-at-base.log provenance living only in the old t1-strip-damage-scoping
  worktree; one open TODO row each added on main.
- **Host:** Session 12 (dimmus, tty3) had to stay active for the whole suite — the 3
  paused-session protocol failures (`test_shell_bridge`, `test_window_protocols`,
  `test_pointer_protocols`, `.zcode/TODO.md:487` family) are environmental, proven in
  run 1 (`evidence/2026-12-08-t1-closeout-land/session-12-attribution.md`).

**Why:** a resume run whose contract pins the candidate (`HEAD=SHA`, zero tracked edits)
is invalidated by any fixer commit onto that branch — the round that tried to close a
documentation gap moved the candidate and re-opened the gap one commit later; and an ask
that cites `git diff base..HEAD` against an advanced main reads main's own memory commit
as branch content (endpoint vs merge-base diff — the reversal noise this run's harness
fix targets).

**How to apply:** in resumeMode the fix stage must not commit to the task branch — new
findings become TODO rows / deliverable notes for the owner; gate asks and packets cite
the merge-base form (`git diff 55e796a...HEAD` == `4defc5c...HEAD` here), never
`base..HEAD`; every smoke attempt gets its own ticket-suffixed `--logs` dir. To reland,
the owner first adjudicates the branch (candidate `a44e4c2` vs keeping
`e796a32`/`b3f401d`), then: write both provenance side-cars at the true tip, fresh
brokered smokes on freshly built binaries, re-gate → merge → merged-tree ctest → push.

Rule proposal: first recorded occurrence of the pinned-candidate-break class — make
resumeMode mechanically refuse it: every post-implement stage asserts
`git rev-parse HEAD == <pinned sha>` and `git status --porcelain` empty (before and
after its turn), and a fixer finding on a pinned branch is written to a deliverable
note, never a commit.

Related: [[lumen-panel-t1-closeout-land]], [[lumen-panel-t1-closeout]],
[[lumen-panel-strip-damage-scoping]], [[lumen-gate-classifier-panel-paths]],
[[lumen-psi-warn-attribution]].
