---
name: lumen-gate-evidence-self-capture
description: "2026-11-30 notebook task t2-gate-evidence-self-capture (4 commits b7901a6..29764b3 on base f167c66, 5 .zcode files, gate READY not merged at record time): the 12-strike LastTest.log clobber family gets its mechanical fix — every ctest invocation in lumen-development-studio.dwf.ts self-captures via ctest's own `--output-log <evDir>/ctest-<step>.log` (7 sites :556/:561/:620/:711/:835/:1012/:1232, evDir evidence/<date>-<card.id>/ made unique per same-day run by async existence-probing evDirOf, 29764b3), lumen-testing SKILL.md:51-58 states the rule (LastTest.log rewritten by EVERY ctest invocation; a bare LastTest.log citation is INVALID) and test-matrix.md:34's stale instruction fixed; lumen-testing fast-lane eval rerun 10/10 PASS at 5b5102b; noise 4/4/0 + 1 preexisting (lumen-gated-change.dwf.ts 6 uncaptured ctest sites → TODO); evidence detail in -closeout"
summary: "Every dwf.ts ctest site self-captures `--output-log <evDir>/ctest-<step>.log`; SKILL.md: LastTest.log never-readable, bare citation INVALID; eval rerun 10/10; b7901a6..29764b3 READY; noise 4/4/0+1"
modules: harness
topics: gate, ctest, evidence, lasttest-log, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran this
session, the rest are packet/gate records. Task `t2-gate-evidence-self-capture`, worktree
`/home/dimmus/lumen-wt/t2-gate-evidence-self-capture` clean at HEAD **29764b3** (mine), branch
`zcode/task/t2-gate-evidence-self-capture`, base f167c66 — 4 commits b7901a6 (studio
self-capture) → 5b5102b (skill rule) → 6fe6253 (eval rerun) → 29764b3 (evDir uniqueness). 5
changed files, all under .zcode/. Gate **READY**; NOT merged into main at record time (mine:
`git merge-base --is-ancestor 29764b3 main` false) — landing = merge + merged-tree re-gate +
push, and until a run loads the fixed definition, that re-gate must hand-write its capture
(`<main>/evidence/<date>-merge-regate/ctest-merge-regate.log`) exactly as this run's gate phase
hand-wrote its own (worktree evidence/2026-11-30-phase2a-regate/, mine: ls — ctest-count-gate.log
4,966 B + ctest-suite-0309-salvaged.log 486,604 B).

**Built**
- dwf.ts (b7901a6 + 29764b3, +93/−22): every ctest invocation passes ctest's own `--output-log
  <evDir>/ctest-<step>.log`; 7 sites at HEAD (mine: grep `'"ctest"'` → :556, :561, :620, :711,
  :835, :1012, :1232), step names ctest-baseline/-baseline-rerun/-count-baseline/-round<r>/
  -fix-regate-r<r>/-count-gate.log plus ctest-merge-regate.log for the cardless merged-tree
  re-gate (own `<main>/evidence/<date>-merge-regate/`). evDir = `<wt>/evidence/<date>-<card.id>/`
  (repo-root `evidence/`, .gitignore:14 `/evidence/`, mine); gate/evidence reasons cite the
  captures, never LastTest.log.
- evDirOf uniqueness (29764b3, review finding 1): async existence-probing — first unused of
  base / base-2 / base-3 via `world.run("test", ["-e", dir])` (dwf.ts:280-287), both call sites
  awaited (:544-545, :1221-1222, grep = the only callers); node-26 probe against real
  /usr/bin/test: fresh→base, one existing→base-2, base+base-2→base-3, missing parent→base.
- lumen-testing skill (5b5102b): SKILL.md:51-58 states **LastTest.log is never-readable
  evidence** — rewritten by EVERY ctest invocation, any later run clobbers it in place; quoted
  ctest evidence always comes from the captured `ctest-<step>.log`; a bare LastTest.log citation
  is INVALID (:57, mine); the stale instruction at references/test-matrix.md:34 now points at
  the capture (mine: both read).
- Eval rerun (6fe6253, the harness rule "a skill edit owes an eval rerun"): lumen-testing
  prompt-1 fast lane at 5b5102b through the lead-dispatch model (no nested Agent dispatch inside
  a subagent), isolated evaluator → **10/10 PASS**, 5 criteria × 2/2, threshold 7.0,
  sandbox-verified citations, 0 prompt contamination; the subject applied the new rule unprompted
  (called citing a bare LastTest.log invalid). Row in .zcode/evals/RESULTS.md + evaluator file
  results/lumen-testing-1-2026-11-30.md (worktree). Disclosed gap: the lead-dispatch relay
  cannot expose the subject's per-command tool trail — tester-side, not a subject issue.

**Decisions**
- ctest writes the evidence file itself via `--output-log` instead of the workflow copying the
  world.run capture tail — hook-forced deviation, strictly better: complete both-stream output,
  not a 32 KB tail. The fix stops *treating LastTest.log as evidence*; it does not stop ctest
  writing it (CMake behavior). Mechanism proven on this host's ctest 4.5.1 (/tmp/ctestfail micro
  project): `--output-log` receives BOTH streams in full incl. the stderr FAILED block, stdout
  keeps `Total Tests` for the parsers, composes with `--output-on-failure`.
- Hand-follow the rule this run instead of AmendWorkflow mid-run (TODO:53-59: amending
  re-executes world.run steps live and drops run args) — criterion 4's in-run duty discharged by
  hand into the worktree's evidence/2026-11-30-phase2a-regate/. smokeFailRows rewritten
  `.exec`→`.match` (Mimosa scanner-forced); reviewer's node probe: functional no-op, accepted.

Evidence, gate-runs and fuckup detail: [[lumen-gate-evidence-self-capture-closeout]] (classifier
docs-only caveat, computed counts, the salvaged green suite, seat-smoke validity, the 10th–12th
clobber strikes, review findings).

**Review noise 4/4/0 + 1 preexisting** (raised/confirmed/refuted + preexisting; kept for the
cross-run false-positive ledger). Confirmed: evDir same-day reuse (fixed 29764b3);
smokeFailRows .exec/.match no-op (accepted); the criterion-4 in-run duty pending at review time
with an uncaptured suite in flight (discharged by the salvage + hand captures). Preexisting:
lumen-gated-change.dwf.ts's 6 uncaptured ctest sites (:199, :212, :319, :409, :431, :432) —
made load-bearing by the SKILL.md rule, TODO row added 2026-11-30.

**Why:** every ctest invocation, even `-N`, rewrites Testing/Temporary/LastTest.log in place —
evidence must be captured by the run itself at run time (`--output-log` into the task's evidence
dir), never read back later; and a skill edit owes an eval rerun (here 10/10 held).

**How to apply:** never quote LastTest.log as ctest evidence — quote the captured
ctest-<step>.log; every new ctest site in ANY .zcode/ workflow passes `-O
<evDir>/ctest-<step>.log` (gated-change's 6 sites still don't — TODO); same-day re-runs land in
base-2 dirs (awaited evDirOf); when editing a .zcode/ skill, rerun its eval lane and record it
in .zcode/evals/RESULTS.md; until a run loads the fixed dwf.ts, hand-write captures into
evidence/<date>-<name>/ exactly as this run's gate did.

Rule proposal: the LastTest.log clobber family (12 documented strikes across
[[lumen-unit-pair-green-closeout]], [[lumen-gate-classifier-panel-paths]],
[[lumen-zlm-panel-adr014-phase1]], [[lumen-adr014-phase2a-shell-shared]],
[[lumen-panel-config-keys]], [[lumen-smoke-provenance-vt-agnostic]], this record) now has its
mechanical check in code — grep `'"ctest"'` over .zcode/workflows/*.ts: every site must carry
an `--output-log` capture into an evidence dir. Extend it to lumen-gated-change.dwf.ts in the
change that next touches it.

Related: [[lumen-gate-evidence-self-capture-closeout]] (detail),
[[lumen-smoke-provenance-vt-agnostic]] (9th strike + the broker-echo fix this task's smokes
predate), [[lumen-harness-evals-green]] (the eval-rerun rule),
[[lumen-unit-pair-green-closeout]] (the clobber's origin), [[lumen-notebook-hw]].

Update 2026-12-03 ([[lumen-harness-hygiene]]): the last 6 uncaptured sites — all of
lumen-gated-change.dwf.ts — capture `-O` now (552cc38, merged into main 5409fae); all 14
`"ctest"` sites across .zcode/workflows/*.ts self-capture. The proposal's grep is green and
the TODO row it cited is closed.
