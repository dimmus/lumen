---
name: lumen-t2-render-wake-and-micro-closeout
description: "2026-12-08 notebook: t2 closeout ran the named deciding evidence at tip 1c51bbd — drag A/B 8/8 brokered PASS (task p50 11.5-11.8 ms in the ~12.7 band; reversal round collapsed the 1 ms first-position artifact), GL hover flag resolved as the unheld prior run's host mode (held re-run within noise, hover 95.5-96.5 vs 94.8-95.2 us), 346a8a7 re-entry arm never exposed (budget-summaries=0 x8); suite 159/160 baseline-identical; gate READY, merged c34a291, merged tree 160/161.
Review close-out: noise 4/4/0+0, all four confirmed findings disposed without code
(fe4b94e TODO-only), the packet analysis section superseded by the identity chain."
summary: "t2 closeout: drag 8/8 in band (reversal collapses position artifact), GL flag = unheld host mode, arm unexposed, 159/160, READY c34a291, 160/161, review noise 4/4/0+0, fix set fe4b94e TODO-only."
modules: lx.compositor, lx.drm, scripts, tests
topics: drag-smoke, ui-bench, interleaved-ab, evidence-currency, landing, render-wake, review-noise, evidence-attribution
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur (t2-closeout run, worktree
`/home/dimmus/lumen-wt/t2-render-wake-and-micro` at tip `1c51bbd`). Extends
[[lumen-t2-render-wake-and-micro]] (at its 120-line cap — read that first for the
branch, the review and why the gate was BLOCKED). Artifacts under
`evidence/2026-12-08-t2-closeout/` in that worktree; NOTES.md refreshed in place.

- **The BLOCKED gate unblocked exactly as the memory's unblocking path named.** All four
  deciding checks ran at the final tip, under the quiet-CPU hold (all-governor
  performance + PM-QoS 10 µs holder) and `setarch -R`, seat window 10:47:10–10:54:20
  (stop lumen-dm, `loginctl activate 12`, restore):
  - Brokered drag-smoke A/B (warm-up + rounds 1–3 interleaved + **round 4 reversal**,
    `drag-smoke-tip-r2.txt`): 8/8 VERDICT PASS, window-move p50 task 11.5/11.6/11.8/11.5 ms
    — inside the ~12.7 ms notebook band, **NOT worse**; `budget-summaries=0` in all 8
    rounds, so the `346a8a7` past-deadline re-entry arm never exposed and **no fix commit
    was needed** (the card's "at most one" stayed at zero).
  - ui-composite GL A/B re-run held (`ui-composite-gl-r2.log`): every pre-existing row
    within ~1–2 % (hover NEW 95.5/96.2/96.5 vs BASE 95.2/95.4/94.8 µs) — **the flagged
    hover/full elevations do not reproduce at the same tip**; the original rounds ran
    unheld and the shape (2-of-3 ~2.3× spikes) is the documented hold-immune host mode.
    Memo-hit rows 28–29 ns; NEW `+gpu` stream rows ~10 % below base. Flag resolved as
    host mode, not code.
  - bench_frame/bench_composite interleaved ×3 (`frame-timing-r2.log`): budgets self-assert
    green, NEW at or below base (bench_frame avg 0.006/0.006/0.006 vs 0.006/0.006/0.007 ms).
  - Suite at the tip 159/160 (`ctest-tip-r2.log`), sole red `test_protocol_conformance`
    environmental and baseline-identical (i915 card-open denial); pins 5/5 (memo pin,
    test_health/test_control pairing, bench budgets). ui-bench at HEAD fact confirmed
    (results json `"git": "1c51bbd"`, S2 p50 24.1 µs, ticket script-asserted).
- **New artifact trap: interleaved A/B position dependence.** Rounds 1–3 (base always
  first) read base 9.9/10.9/10.6 vs task 11.5/11.6/11.8 — a ~1 ms gap that would have
  looked like a regression and contradicts the morning run's direction (base 11.0–12.0,
  task 11.2–11.8). The reversal round (task first, base second, back-to-back) collapsed
  it: task 11.5, base 11.5; the whole gap sat in the present-split `compositor` segment
  with queued/gpu/display equal. The task side was stable against its own morning self
  across both days; the base side moved by a millisecond between the same clock times.
- **Landing:** classifier on the branch diff demanded ctest + smokes + bench_ab (classes
  logic/render-path/seat-surface, render-path true, notebook) — all satisfied at the tip;
  `diff-hygiene.sh b56293a` clean. Merged `--no-ff` into main as `c34a291`; merged tree
  re-gated green: 160/161 (166 registered, +1 test_panel_blur from main's blur merge),
  same sole environmental red; pushed to origin over SSH.
- Housekeeping finding: `bench_frame` drops `bench_frame_last.ppm` into its cwd — running
  the A/B from tree roots put an untracked artifact into both worktrees and into the
  classifier's changed-file set until removed; run benches from an artifact dir or clean
  before classifying.
- **Review close-out of the landed tree (review noise: raised 4 / confirmed 4 /
  refuted 0 / preexisting 0).** The fix set is exactly one commit, `fe4b94e` —
  `.zcode/TODO.md` only, +17 lines, one row; all four confirmed findings disposed
  without a code change: (1) the `346a8a7` past-deadline re-entry arm (medium) is
  structurally real (deadline-bounded wait `compositor_impl.cpp:9937-9952`,
  `render_pending = false;` :9952, unconditional `tick_render()` :9957, 2 ms slack
  :1069-1071, the aim stored only at :3489/:3494) but owner-adjudicated unexposed
  (`budget-summaries=0` ×8) — parked fix shape: an over-budget UI tick clears
  `render_wake_aim_ns_`; its TODO row is the `fe4b94e` commit; (2) the pairing-counter
  published−rendered gap conflates back-pressure coalescing with a missed wake (low) —
  the honest caveat stands in code (:11497-11500) and the no-level-judgment pin
  (test_health) asserts it; (3) the tearing scan is dead until TEST_ONLY wiring (low) —
  `async_pipeline_tested_any_` declared :1800, read :3067/:3082, never assigned true;
  the guard's comment (:3058-3067) is the named re-enable trigger; (4) the deciding
  artifact's header carries three failed wrapper rounds (ad-hoc non-repo `drag-ab.sh`,
  exit=1) before the measured rounds — disclosed inline, hygiene note only.
- **The packet's mid-run analysis section was superseded by the gate verdict — and its
  summary lines are the archive's second strike of the overstated-capture class.** It
  certified the `t2-closeout` worktree (at base `b56293a`, 0-file diff; re-ran
  `scripts/classify-change.py` there: classes `[empty-diff]`, nothing required) as if
  it covered main and overstated its captures: "green" where every ctest capture reads
  `1 tests failed out of 160` (ctest-baseline.log:1045 — sole red, the environmental
  session-lock family); "FAIL (exit 2; failing rows: see log)" where the 11:46
  post-window re-attempt logs are 0 bytes (join-seat precondition; the deciding
  brokered 8-round run was the 10:48 evidence, correctly the one used); "4 confirmed
  findings fixed, re-gated green" where zero commits and zero file changes exist; "10
  commits behind" where `b56293a..fe4b94e` = 28. The gate disposed it on the identity
  chain, re-verified: `git diff --name-only c34a291 fe4b94e` over
  modules/tests/executables/protocols/scripts/CMakeLists/docs = 0 files — main's code
  is byte-identical to the re-gated merged tree; `fe4b94e` is docs-only per the
  classifier and awaits the run's final push.

**Why:** the gate held on evidence stamped short of HEAD; re-stamping the two named
instruments at the tip turned BLOCKED into READY with no code change — and the extra
reversal round was what kept a position artifact from being misread as the
`346a8a7` hot-spin regression the seat run was hunting for. A review can confirm
every finding and still ship no code — its dispositions live in TODO rows and in-code
comments; a summary line is a claim until someone re-opens the capture it names.

**How to apply:** when an interleaved seat A/B shows a same-day inter-tree gap the
morning data contradicts, add one reversal-order pair (2 min on the seat) before
adjudicating; run benches with their dump artifacts out of tree roots; the unblocking
sequence for a stale-evidence gate is exactly this: tip-stamped drag A/B + GL A/B +
NOTES refresh + suite, then classifier, merge `--no-ff`, merged-tree re-gate, push.
(e) FB_DAMAGE_CLIPS still waits for a host whose planes expose the property. To
adjudicate a packet analysis against a gate verdict, use the identity chain — classify
the worktree diff, `git diff` merged tip vs main over code paths, count the range —
instead of re-running evidence it already shows identical.

Related: [[lumen-t2-render-wake-and-micro]], [[lumen-panel-t1-closeout]] (the same
window procedure, the scale-1 trap), [[lumen-ui-bench-noise-and-g7]] (the host mode).

Rule proposal: gate packets and close-out records cite artifact path:line on every
evidence assertion (suite counts, verdict/exit lines, finding lists) and the gate stage
greps each citation against its capture before READY — a summary line that cannot be
re-verified from its artifact counts as unproven (two strikes: 0f8fc4d's "PASS ×3" = one
clean pass, t1-closeout `1cfa675`; this packet's "green"/"failing rows: see log"/"4
findings fixed" lines).
