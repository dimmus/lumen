---
name: lumen-gamma-integrate
description: "2026-12-22 notebook: parked t1 (lx.drm gamma-LUT commit path, a49e52e..5fef3d5) merged onto main 26c14df as 086fb85 in ../lumen-wt/gamma-integrate — 0-line diff vs t1 tip; ctest 4/167 ≡ 4/166 at base (no new failure; conformance now SEGFAULTs at base too); gate BLOCKED on ticketed smokes (delivery trunk); packet 'green' wording contradicted its own captures; noise 3/3/0+3"
summary: "gamma-integrate 2026-12-22: t1 merged onto main 26c14df as 086fb85, byte-identical (0-line diff); A/B 4/167≡4/166 no new failure; gate BLOCKED on ticketed smokes; noise 3/3/0+3"
modules: lx.drm, tests, CMakeLists, scripts
topics: gamma, integration, gate, review-noise, suite-known-red, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the **notebook** ([[lumen-notebook-hw]]). Task `gamma-integrate`:
the parked [[lumen-drm-gamma-commit-path]] branch (`zcode/task/t1-drm-gamma-commit-path`,
a49e52e..5fef3d5, 6 commits) integrated onto current main `26c14df` in fresh worktree
`/home/dimmus/lumen-wt/gamma-integrate`, branch `zcode/task/gamma-integrate`, as merge
commit **`086fb85`** (the branch's only commit). Gate **BLOCKED — by design**: the card
mandates t1 + wire layer + seat evidence land as one delivery, and this branch alone is
seat-surface with the smokes still owed. NOT BLOCKED-ON-HOST (render_path=false). Branch
NOT merged to main, NOT pushed; worktree clean at close. Captures:
`…/gamma-integrate/evidence/2026-12-22-gamma-integrate/` (5 ctest logs).

**Built** — integration only, zero semantic edits (facts marked *mine* I ran this session;
the rest are the gate/review/analysis stages' runs on the same tree):
- *Mine:* `git rev-list --parents -1 HEAD` → `086fb85` with parents `26c14df` (main) +
  `5fef3d5` (t1 tip) — a true merge; all 6 t1 commits preserved with identical hashes
  (t1 branched off `5730ed7`, `a49e52e^ = 5730ed7` — gate-verified ancestry).
- *Mine:* `git diff 5fef3d5 HEAD -- modules/lx.drm tests/test_drm_gamma.cpp` = **0 lines**
  — the reviewed t1 tip is exactly what landed.
- The only file overlapping main-since-base was CMakeLists.txt (comm of the two diffs);
  resolved mechanically: t1's test_drm_gamma block sits after test_kms_device, before
  test_crtc_alloc (`CMakeLists.txt:1924-1929` — *my* sed), with main's
  test_window_protocols (:1704) and test_pointer_protocols (:1819) intact (both ran in the
  gate suite).
- tests-enabled build exit 0; tree `ctest -N` = **172** (167 with `-LE bench`) vs base 171
  (166) — count logs `ctest-count-{baseline,gate}.log` end "Total Tests: 171"/"172"
  (*my* grep); the +1 is test_drm_gamma (#139), passing standalone and in-suite
  (ctest-round1.log:1068, 0.01 s — *my* grep).
- `scripts/diff-hygiene.sh` exit 0 against BOTH `26c14df` (4 files) and `5730ed7`
  (51 files); `python3 -I scripts/classify-change.py . --base 26c14df --head HEAD` →
  classes [build, logic, seat-surface], required {ctest: true, smokes: true},
  render_path=false, host notebook, 4 files — gate-reproduced, matches the card's t1
  record; protocols/upstream present (reviewer).

**Decisions**
1. **Merge, not cherry-pick** — preserves t1's commit hashes verbatim so the reviewed
   content maps byte-identically; the 0-line diff is the check, not trust.
2. **A/B at a fresh base, not t1's tolerance record** — the acceptance cited t1-era
   "ctest 164/165, sole failure test_protocol_conformance"; today's suite differs (below),
   so "no NEW failure anywhere" was proven, not assumed: full-suite runs at HEAD (4/167)
   and at a fresh main@26c14df build (`/home/dimmus/lumen/build/test-ab`, binaries
   postdate the commit, 07:41 > 04:26) fail the **identical 4 tests in identical modes**
   (4/166).
3. **Landing withheld** per the card's own note — the delivery trunk merges only together
   with the wire layer + ticketed seat evidence.

**Host findings / suite facts (2026-12-22)**
- Deterministic red family, A/B-identical at base AND head: `test_shell_bridge` (Failed),
  `test_protocol_conformance` (**SEGFAULT** — mode changed from the t1-era "Failed on
  session-lock rows"), `test_window_protocols`, `test_pointer_protocols` — the documented
  session-unsafe non-virtual protocol family (`.zcode/TODO.md:649`; logind-activation
  attribution [[lumen-panel-t1-closeout-land]]:80-88: `sudo loginctl activate` greens
  them with zero code edits). No fresh activation counter-run was captured in this task's
  evidence dir.
- **Parallel-load flake:** test_panel_buildui_hover_repro failed once (full-suite run 1,
  #127), passed standalone in both trees, at base under load, and in full-suite run 2 —
  plain parallel ctest load suffices, no concurrent tooling needed (TODO row 9 family).
  Never claim a fixed failure count from a single full-suite run.
- Seat held at gate time by the user's interactive session (compositor pid 509228;
  gate's `scripts/seat-lock.sh status` preflight FAIL) — no ticketed smoke could be
  produced from the gate. Recipe unchanged ([[lumen-drm-gamma-commit-path]]): both smokes
  through `scripts/seat-lock.sh` with `LUMEN_BUILD_DIR=build/test` in the worktree
  (worktrees have no `build/release`), captured logs + `ticket=` lines.
- test_drm_gamma stays masterless unit-level (48a0e16's design); no live-display gamma
  proof exists anywhere — T3's ticketed seat probe remains the designated vehicle.

**Fuckup — the gate packet contradicted its own captures** (transcription class):
- gate_runs claimed "baseline green" and "green after 1 fix round(s)"; all three cited
  ctest logs actually read "4 tests failed out of 166/167" with the identical failure set
  (ctest-baseline.log, ctest-baseline-rerun.log, ctest-round1.log — *my* grep). The
  honest claim, which the A/B establishes: "no new failures vs base", not green.
- The "1 fix round" is unverifiable — no round-0 capture; the three fix commits
  (2f2f055, a65eb03, 456d3d5) are t1's own (2026-12-21, inside a49e52e..5fef3d5). Same
  phantom-fix-round wording the TODO closeout-docs row flagged on 2026-12-18.
- Both required smokes recorded as exit-2 with NO log anywhere in the worktree and NO
  ticket line — INVALID seat evidence per `.zcode/skills/lumen-seat` (SKILL.md:15-16) —
  and the packet's trailing `seat_failed=false` / `required_seat_missing=false` contradict
  its own analysis. First strike of the exit-2-without-provenance class:
  [[lumen-drm-gamma-commit-path-closeout]] (whose rule proposal is still unbuilt).

Rule proposal: second strike of gate-packet rows contradicting or unsupported by their own
captures (exit-2-as-FAIL, gamma-commit-path-closeout; phantom fix round, TODO
closeout-docs row) — a gate-packet validator must mechanically refuse: (a) any
gate_runs.seat row whose cited log path does not exist or lacks
`seat-lock: acquired … ticket=`; (b) any green/count claim whose cited capture's ctest
summary line ("N tests failed out of M") contradicts it; (c) `required_seat_missing=false`
while the analysis names a missing required evidence class. All three are greps, not
judgement.

Review noise **3/3/0 + 3 preexisting** (raised/confirmed/refuted — the tally line the
review stage tracks; all 3 raised findings classified pre-existing, none blocking: the
integration diff drew no code-level findings; the 3 pre-existing rows are open in
`.zcode/TODO.md`).

Related: [[lumen-drm-gamma-commit-path]] + [[lumen-drm-gamma-commit-path-closeout]] (the
integrated work, first strike, unblock recipe), [[lumen-panel-t1-closeout-land]] (logind
activation attribution), [[lumen-notebook-hw]] (host).
