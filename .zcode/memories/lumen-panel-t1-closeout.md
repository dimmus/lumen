---
name: lumen-panel-t1-closeout
description: "2026-12-08 notebook iritur: t1-closeout found the tip's app-smoke E2 regression (base PASS 1/1, f858022 FAIL 1/1, tip 660381e FAIL 2/2), fixed it on the branch (be240ae, content-repaint draw-line latch) with seat proof 2/2 PASS; 0f8fc4d's 'PASS ×3' corrected to one clean pass; LUMEN_SMOKE_SCALE trap; second artifact-overwrite strike; run close: gate NOT_READY held (M2 letter + session-lock sign-off pending), review noise 6/6/0+1, the be240ae latch ships unpinned (strike 2)."
summary: "t1 E2 fixed (be240ae latch, seat 2/2 PASS vs tip 2/2 FAIL); 0f8fc4d 'PASS ×3' = one pass; LUMEN_SMOKE_SCALE=1 or half coords; overwrite strike 2; close: NOT_READY, noise 6/6/0+1, latch unpinned."
modules: lx.shell.panel, scripts
topics: app-smoke, frame-callback, injection, evidence-attribution, t1, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur, worktree /home/dimmus/lumen-wt/t1-closeout
(t1 closeout + its fix round). Extends [[lumen-panel-strip-damage-scoping]] (at its
120-line cap) — read that one first for the scoping A/B and the falsified M2 letter.

- **The t1 tip regressed app-smoke E2 deterministically** (found in the closeout's
  HEAD-stamped seat re-stamp; base `b56293a` PASS 1/1 "panel focused idx now=0",
  `f858022` FAIL 1/1, tip `660381e` FAIL 2/2, same session/method/scale-1, all
  brokered): the click's activation state batch dirties the strip while the surface's
  frame callback is pending — `after_dispatch` consumes `dirty_` at the `frame_due`
  gate (items.cpp ~1605) without running a frame, and every later pass exits at the
  `!dirty_ && !arranged_` early return, so the answering frame's `draw entries=…` line
  never prints; the pixels paint via the surface's own loop, but the smoke's judge
  (scripts/app-smoke.sh:5147, `int(draws[-1].group(3)) == idx`) greps that line. The
  arrangement path latched ("sticks until the frame that answers it is logged"); the
  content path latched nothing. `ee7a6bf` (removing 0f8fc4d's unlogged-frame term)
  exposed the hole; the mode itself predates it — pre-fix scoped trees failed E2 too
  (the parent record's draw-line trap).
- **Attribution correction owed to the owner**: the regression doc's first A/B row
  claimed 0f8fc4d "PASS ×3 (final/final2/final3)"; the artifacts say final is an E2
  FAIL (VERDICT: FAIL), final2 passes E2 but fails E4 (VERDICT: FAIL), and both
  predate the commit (mtimes 01:15:33 / 01:30:45 vs 0f8fc4d 01:46:02) — only final3
  (01:45:08, 54 s before the commit) is evidence at 0f8fc4d. One clean pass, not
  three; the isolation claim now reads "the emission hole ee7a6bf exposed, not first
  created".
- **The fix** (commit `be240ae`, branch `zcode/task/t1-closeout`): the content path
  gets the arrangement path's latch — a repaint armed while `frame_due()` held sets
  `line_owed_` + `line_owed_frames_ = surface_stats::frames` (std::uint64_t, matching
  the counter — ee7a6bf's unsigned-latch finding does not return); every later pass
  pays it: a frame past the armed count commits → the line logs retroactively
  (whoever ran it), or the surface is due now → the pass falls through to the frame
  branch (the tick source dispatches before the frame sources, so the answering flip
  is caught in after_dispatch). Engine hover damage never arms the latch; the tick
  source is unchanged — ee7a6bf's per-wake-cost finding stays honored, idle passes
  still exit early.
- **Fix evidence**: ctest -R panel 14/14 (after a FULL rebuild — see the ccache
  trap below); `scripts/diff-hygiene.sh HEAD` clean; seat `--only E` scale 1
  brokered ×2 **PASS / PASS** (tickets ticket-20261208094159-643124-16996 and the
  r2 log's own line; app-smoke-fix-e2{,-r2}.log in the worktree's evidence dir). The
  wire shape at the fix matches base's: `click idx=0` → press draw `focused=1` → the
  highlight line `focused=0` the judge greps.
- **LUMEN_SMOKE_SCALE trap (new, costly)**: the fix round's first seat run failed
  E1/E2/E4/E5 with a cascade that looks exactly like a code regression — its
  `LUMEN_SMOKE_SCALE=1` was missing, so the compositor ran at the display's preferred
  scale 2 while the uinput injector's coordinates are device pixels: every injection
  landed at HALF the intended logical position (`compositor.wm: focus pointer layer
  surface=6 sx=120.0 sy=8.0` for the intended 240,16), the E2 click hit the panel's
  workspace indicator, which switched to workspace 2 (`workspace activate …
  source=ext-workspace`, both windows suspended) and emptied the strip's task table —
  E4/E5 then fail on the emptied table. Solution: run the notebook smokes with
  `LUMEN_SMOKE_SCALE=1` (AGENTS §10, the closeout's own A/B carried it); diagnose a
  wide-miss smoke by comparing `focus pointer … sx=… sy=…` in compositor.log against
  the injected ax/ay — a clean 2:1 ratio is the scale trap, not the code.
- **Artifact-overwrite family, strike 2** (strike 1: the closeout's final3 panel.log
  overwritten by the f858022 leg, recorded in the parent memory): the fix round's
  invalid first run had its own log and per-scenario artifacts overwritten by reusing
  the same output paths for the valid re-run. Two runs to one path = one run's
  evidence silently gone.
- **M2 packet corrections the owner rules on** (evidence/2026-12-08-t1-closeout/
  m2-decision-packet.md, amended at the fix round): M3 is judged against the packet's
  fresh same-hour interleaved base (503.5-509.6 µs/frame) — the task card's named
  543-589 band traces to [[lumen-adr014-phase4-mgates-landing]] (543.5-553.6, a
  different day, pre-t1 protocol) and was **replaced, not met**; the task reads below
  base under either comparison (491.9-499.5). The M2 rows now carry the task-side
  single-pass max outliers (2.39 / 0.56 / 28.22 ms vs base ≤0.50) — sweep-time
  outliers, p50/p95 unchanged.

**Why:** the smoke's draw line is an interface scripts grep; any state that can consume
the strip's dirty flag while the frame callback pends must carry the line to the frame
that finally answers it — and a smoke that fails WIDER than the known regression is
more likely a scale/injection fault than new breakage; verify the coordinate path
before re-reading the code.

**How to apply:** notebook smokes always `LUMEN_SMOKE_SCALE=1`; when a fix round
re-runs a brokered script, give each attempt its own `--logs` dir (ticket-suffixed) so
no run's evidence is ever overwritten; when editing a module that other binaries embed,
rebuild the whole configured tree before judging ctest results — incremental links
stale-BMI segfault at teardown ("double free or corruption" in a dtor) that a full
rebuild erases.

Rule proposal: seat scripts' `--logs` should refuse or suffix an existing directory
(ticket id in the dir name by default) — the overwrite family needs a mechanical guard,
not prose.

## 2026-12-08 — run close (final)

- **Gate NOT_READY held**: tip `be240ae` (merge `660381e`, 25 files vs `b56293ae`)
  stays branch + evidence, unmerged/unpushed (merge-base re-checked), on the two open
  owner decisions (M2-letter re-baseline; session-lock known_red sign-off) — the E2
  ground closed by the fix. Re-gate at the tip: ctest green modulo the known-red
  (166 tests vs 165 baseline; +1 = test_panel_blur from main's merge; sole failure =
  the 6 session-lock rows, identically at base), pins + hover repro green,
  diff-hygiene clean; m-gates 6-round interleaved brokered A/B at `660381e`: M3
  494.4/491.9/499.5 vs base 503.5/509.6/508.8 µs/frame (below base; the card's
  543-589 band replaced-not-met, m2-decision-packet.md:90), M1 +0.5%, full-strip
  252→3/window, M4 idle 0/0, M5 flat; ui-bench self-stamps the tip
  (results/iritur-08fd3c-none/20261208-be240ae.json, `"git": "be240ae"`, S1-S4
  pass). Review noise: raised 6 / confirmed 6 / refuted 0 / preexisting 1.
- **Residual risk**: the `be240ae` latch ships **unpinned** (`grep -rn line_owed
  tests/` → nothing) — the unpinned-removal shape that let `ee7a6bf` delete its
  predecessor; strike 2 (`ee7a6bf` itself was strike 1, caught only by a seat
  smoke). Pin owed before any merge. The preexisting provenance finding (logs carry
  seat tickets, no git stamp; chain in untracked side-cars — TODO row added).

Rule proposal: ctest-pend the panel surface's frame callback, commit, and assert the
`draw entries=…` line still logs through `line_owed_` — removal must fail a unit
test, never a seat smoke (two strikes: `ee7a6bf`, then the unpinned `be240ae` latch).
