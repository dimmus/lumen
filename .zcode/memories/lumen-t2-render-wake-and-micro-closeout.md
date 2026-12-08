---
name: lumen-t2-render-wake-and-micro-closeout
description: "2026-12-08 notebook: t2 closeout ran the named deciding evidence at tip 1c51bbd — drag A/B 8/8 brokered PASS (task p50 11.5-11.8 ms in the ~12.7 band; reversal round collapsed the 1 ms first-position artifact), GL hover flag resolved as the unheld prior run's host mode (held re-run within noise, hover 95.5-96.5 vs 94.8-95.2 us), 346a8a7 re-entry arm never exposed (budget-summaries=0 x8); suite 159/160 baseline-identical; gate READY, merged c34a291, merged tree 160/161."
summary: "t2 closeout: drag 8/8 PASS in band (reversal collapses position artifact), GL flag = unheld host mode, arm unexposed, 159/160, READY, merged c34a291, re-gated 160/161."
modules: lx.compositor, lx.drm, scripts, tests
topics: drag-smoke, ui-bench, interleaved-ab, evidence-currency, landing, render-wake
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

**Why:** the gate held on evidence stamped short of HEAD; re-stamping the two named
instruments at the tip turned BLOCKED into READY with no code change — and the extra
reversal round was what kept a position artifact from being misread as the
`346a8a7` hot-spin regression the seat run was hunting for.

**How to apply:** when an interleaved seat A/B shows a same-day inter-tree gap the
morning data contradicts, add one reversal-order pair (2 min on the seat) before
adjudicating; run benches with their dump artifacts out of tree roots; the unblocking
sequence for a stale-evidence gate is exactly this: tip-stamped drag A/B + GL A/B +
NOTES refresh + suite, then classifier, merge `--no-ff`, merged-tree re-gate, push.
(e) FB_DAMAGE_CLIPS still waits for a host whose planes expose the property.

Related: [[lumen-t2-render-wake-and-micro]], [[lumen-panel-t1-closeout]] (the same
window procedure, the scale-1 trap), [[lumen-ui-bench-noise-and-g7]] (the host mode).
