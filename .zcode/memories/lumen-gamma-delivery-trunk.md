---
name: lumen-gamma-delivery-trunk
description: "2026-12-22 notebook: delivery trunk e10833b (true merge 092c2ff × 086fb85) + TODO row 332037c in ../lumen-wt/gamma-delivery-trunk; byte-identical carry-over (0-line diff vs 086fb85); fresh A/B 1/167 ≡ 1/166 sole red test_protocol_conformance (4-red family green under active logind session); gate BLOCKED — zero ticketed smokes; packet cited phantom captures (3rd transcription strike); noise 4/4/0+2"
summary: "gamma-delivery-trunk 2026-12-22: e10833b=092c2ff×086fb85 byte-identical carry; A/B 1/167≡1/166 no new failure; BLOCKED, no ticketed smokes; packet phantom-capture 3rd strike; noise 4/4/0+2"
modules: lx.drm, tests, CMakeLists, scripts, .zcode
topics: gamma, delivery-trunk, gate, review-noise, evidence-provenance, suite-known-red, build-tree
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the **notebook** ([[lumen-notebook-hw]]; *my* readlink: card0 nouveau,
card1 i915). Task `gamma-delivery-trunk`: created the delivery trunk — merge of
[[lumen-gamma-integrate]]'s reviewed branch `086fb85` onto current main `092c2ff` in fresh
worktree `/home/dimmus/lumen-wt/gamma-delivery-trunk`, branch `zcode/task/gamma-delivery-trunk`:
merge commit **`e10833b`** + one follow-up TODO row **`332037c`** (worktree clean at close).
Gate **BLOCKED** — the required seat-surface smokes do not exist at all (no seat rows, no
`ticket=` line anywhere in the worktree evidence; INVALID per `.zcode/skills/lumen-seat`
SKILL.md:15-16); live CRTC gamma application, the commit_modeset GAMMA_LUT hold, the legacy
SETGAMMA re-apply and any on-screen proof wait on them. NOT BLOCKED-ON-HOST. Trunk NOT merged
to main, NOT pushed — it lands only with the whole delivery (wire layer + ADR-007 Part 7 docs
+ ticketed smokes). Card-named captures: `…/gamma-delivery-trunk/evidence/2026-12-22-gamma-control/`.

**Built** — integration + baselines only, zero product edits (*mine* = I ran this ask; the
rest are the run's stages on the same tree):
- *Mine:* `git rev-list --parents -1 e10833b` → `e10833b 092c2ff 086fb85` — a true merge;
  *mine:* `git diff 086fb85 HEAD -- modules/lx.drm tests/test_drm_gamma.cpp` = **0 lines**
  (the same byte-identical check that gate-verified 086fb85); full delta vs 086fb85 is only
  5 `.zcode/` files (TODO.md, INDEX.md, MEMORY.md, lumen-gamma-integrate.md,
  lumen-video-egl-probe.md) — main-since-base was 092c2ff alone, which touches only `.zcode/`.
- `332037c`: `.zcode/TODO.md` +24 only — records the carried gamma API's deferred doc rows
  (ADR-007 Part 7 + protocols/README + manifest) on the wire-layer unit. Reviewer verified
  every claim: modules/lx.drm/atomic.cppm:162 `gamma_ramp` field; lx.drm.cppm:1629
  `gamma_size()`, :1705-1736 the gamma commit block; ADR-007 and protocols/README hold zero
  gamma mentions; protocols/manifest.toml:352-357 already registers
  `wlr-gamma-control-unstable-v1` (pre-registration, exactly as the row states).
- Fresh-base A/B, one worktree build dir (base rebuilt, then head; count logs
  ctest-count-{baseline,gate}.log end "Total Tests: 171"/"172" = 166/167 with `-LE bench`;
  delta = +1 test_drm_gamma #139): base 08:54/08:56 → **1 failed / 166**, head 09:03/09:05 →
  **1 failed / 167**, **identical failure set** {test_protocol_conformance #114} across all
  five captured full-suite runs (incl. the fixer's 09:22 ctest-fix-regate-r1.log). *Mine:*
  grep of all five "tests passed" tails plus per-file `Test #139` attribution — base logs
  carry #139=test_crtc_alloc, head logs #139=test_drm_gamma, so each log self-identifies its
  tree; nothing rests on filenames.
- test_drm_gamma: standalone `Test #139 Passed 0.27 sec` (ctest-standalone log); in-suite
  `134/167 Test #139 Passed 0.01 sec` (ctest-head.log:1014). The gate stage ran
  `./build/test/test_drm_gamma` directly: exit 0, "gamma host rounds: ok", card1 (i915)
  answers 1024 via atomic GAMMA_LUT — the masterless EACCES/EPERM blob/SETGAMMA lifecycle
  rounds really execute on this host, no soft-skip.

**Decisions**
1. **True merge, not cherry-pick** — preserves 086fb85's identity verbatim so the 0-line diff
   proves the trunk carries exactly the reviewed content; the merge was mechanical (the only
   main-side change since the branch base, 092c2ff, touches `.zcode/` exclusively).
2. **A/B with own fresh runs, not inherited red-set text** — the acceptance's "four
   deterministic reds" parenthetical (t1-era) was stale: with the user's active logind session
   holding the seat, the session-unsafe protocol family (test_protocol_bind, test_shell_bridge,
   test_window_protocols, test_pointer_protocols) greens — `sudo loginctl activate` flips them
   with zero code edits ([[lumen-panel-t1-closeout-land]] attribution) — and the sole red is
   test_protocol_conformance, now "Failed" instead of the SEGFAIL-era SEGFAULT (mode is
   session-state-dependent too). The A/B requirement held on measured data: identity of the
   failure set base→head, not identity to a stale list.
3. **Landing withheld + obligation recorded, not written** — unpushed trunk per the delivery
   plan; the deferred docs became TODO row 332037c riding the trunk. ADR-007 Part 7 would
   document a wire layer this tree does not contain — writing the rows here would document
   vapor; they ride the wire-layer unit.

**Fuckup — 3rd strike of the transcription class** (gate packet vs its own captures; 1st
[[lumen-drm-gamma-commit-path-closeout]] exit-2-as-FAIL, 2nd [[lumen-gamma-integrate]] phantom
green/fix-round):
- gate_runs cited ctest-baseline.log + ctest-count-baseline.log under
  `evidence/2026-12-22-gamma-delivery-trunk/` — both live in the sibling `…-gamma-control/`
  dir; the cited `ctest-round1.log` exists nowhere in the worktree.
- "baseline green", "green after 1 fix round(s)", "2 confirmed findings fixed, re-gated
  green": all contradicted by artifacts — every capture reads "1 tests failed out of 166/167";
  `git log 092c2ff..HEAD` holds only e10833b + 332037c (no fix commits, no round-0 capture).
  The honest claim everywhere: **no new failure vs base, 1/166 ≡ 1/167**.
- `changed_files_count=4` in the packet vs the diff's and classify-change.py's 5
  (.zcode/TODO.md); classes/required evidence unaffected.
- Review's confirmed finding 1: the author deleted the superseded prior-attempt dir so the
  card-named dir would be the single evidence location — and the fixer's own re-gate run
  recreated it at 09:22 with a fresh log. Evidence back in two places. Remaining action:
  keep only `…-gamma-control/` (untracked, one command).

**Host findings**
- `/home/dimmus/lumen/build/test` (main checkout) is **unbuildable**: build.ninja truncated
  (`ninja -n` → "premature end of file; recovering") and `cmake --build …/build/test`
  (-j2/-j4) aborts at ninja 1.13.2 `build.cc:435 Plan::RefreshDyndepDependents Assertion
  'edge && !edge->outputs_ready()' failed` — "no work to do" currentness proofs are impossible
  there (the review proved base-leg binaries indirectly instead). Worktree builds unaffected.
  Repair = move aside + re-run the §10 recipe (open TODO row).
- Suite-state dependence: the "four deterministic reds" of 2026-12-21 and today's single red
  are the same family under different logind-session states — never carry a fixed red-set
  across sessions in acceptance text.
- In-suite stdout of test_drm_gamma is uncaptured (0.01 s vs 0.27 s standalone leaves an
  in-suite soft-skip unobservable); the standalone run proves the rounds pass when executed.
- Seat held by the user's interactive session at gate time (same as gamma-integrate) — no
  ticketed smoke producible then; recipe unchanged: `scripts/seat-lock.sh` with
  `LUMEN_BUILD_DIR=build/test` in the worktree + the designated lumen-probe gamma client,
  capturing logs and `ticket=` lines.

Review noise **4/4/0 + 2 preexisting** (raised/confirmed/refuted — the tally line the review
stage tracks; both confirmed findings handled: deferred docs as TODO row 332037c on the trunk,
stray evidence dir flagged for consolidation; the 2 preexisting rows are open in
`.zcode/TODO.md`).

Rule proposal: 3rd strike of gate-packet rows contradicting or unsupported by their own
captures — the validator proposed in [[lumen-gamma-integrate]] is still unbuilt. Keep its
checks (a)-(c) and add: (d) every capture path a packet cites must exist at exactly that path
(this packet cited two files under a dir they are not in, and one file that exists nowhere);
(e) `changed_files_count` must equal the classifier/diff count. All greps, not judgement.

Related: [[lumen-gamma-integrate]] (the integrated branch + 2nd strike),
[[lumen-drm-gamma-commit-path]] and its closeout (the reviewed work, 1st strike, unblock
recipe), [[lumen-panel-t1-closeout-land]] (logind activation attribution),
[[lumen-notebook-hw]] (host).
