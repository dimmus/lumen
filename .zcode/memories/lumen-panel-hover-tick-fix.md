---
name: lumen-panel-hover-tick-fix
description: "Verified 2026-12-04, notebook iritur: d721a3d wakes the standalone panel's tick source on hover transitions (panel_strip::sources::request_tick, 7 poke sites); ctest 163 registered/158 green; READY at 319d275, review noise 3/3/0 + 1 preexisting; neither gate smoke ran lumen-panel — probe A decides sufficiency."
summary: "d721a3d (READY 319d275, review 3/3/0+1): panel hover transitions poke the request_tick sink → tick_pending_; pinned in test_panel_item 158/158; gate smokes never ran lumen-panel — probe A decides."
modules: lx.shell.panel
topics: hover, tick, panel, frame-loop
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-04 on the notebook (iritur; card0=nouveau, card1=i915 re-read this
session): the ADR-014 M2 hover stall's second wire-silent leg is closed in code. Branch
zcode/task/panel-hover-tick-fix, base 9c3ec7a, tip 319d275: one code commit d721a3d
("fix(panel): hover transitions poke the panel's tick source (ADR-014 M2)") plus two
markdown-only commits 7e1d524 + 319d275 (the stall record's dual-leg addendum and the
open-scan carry; they land on main with this branch's merge). Diff:
modules/lx.shell.panel/items.cppm +9, items.cpp +24, app.cppm +8,
tests/test_panel_item.cpp +93. Gate verdict: READY at 319d275; landing (merge + push +
merged-tree re-gate + Mimosa deep scan) was pending at record time — main sat at 9c3ec7a.

**The defect (the leg the repro task's localization missed).** The standalone panel strip
set `dirty_` on every hover transition (pointer_motion/pointer_leave) but nothing woke the
process's tick source: `needs_tick()` (app.cppm:204-210) reads only tick_pending_ /
workspaces_pending_ / toplevel table / calendar — never the strip's dirty_ — and
`after_dispatch()`, the only dirty_ consumer (items.cpp:1089-1108), runs solely from that
tick source's dispatch. With no poke the loop's sources slept (prepare() timeout -1),
dirty_ stayed set, and the hover commit never landed; the strip repainted only when an
unrelated event poked a tick. Complementary to the release-starvation candidate in
[[lumen-panel-hover-m2-stall]] — the poke is necessary regardless; its sufficiency on the
live explicit-sync seat is unproven until probe A runs.

**What landed (d721a3d), in the strip's existing sink style:**
- `panel_strip::sources` gains `void (*request_tick)(void* user) = nullptr;`
  (items.cppm:131) — plain function pointer + one user word, no capture, no allocation,
  like the existing sinks; headless fixtures keep passing a null sink
  (attach_headless_for_test unchanged, items.cpp:773+).
- New private `poke_tick()` (decl items.cppm:261, def items.cpp:961-966) centralizes the
  null guard; all seven dirty_ transition sites poke right after setting it —
  pointer_leave items.cpp:542, :551; pointer_motion :571 (entry hover), :577 (logout),
  :583 (Apps), :591 (clock), :599 (ws-cell loop); pointer_leave's tail
  pointer_motion(-1,-1) pokes through pointer_motion's own sites.
- create_strip wires `src.request_tick = &panel_app::request_tick;` beside the other
  sinks (app.cppm:479); the static (app.cppm:910-911) forwards to `poke_tick()`, i.e.
  `tick_pending_ = true` (app.cppm:83, pre-existing — a bool store).
- Deliberately NOT covered: `pointer_button`'s ten dirty sites (items.cpp:622, :627,
  :642, :647, :657, :662, :671, :677, :698, :703 — verified inside
  pointer_button's 612-770 span) — out of the card's acceptance; now an open TODO row.

**Decisions and reasons:** the sink follows the strip's plain-function-pointer style (no
std::function, no allocation, null sink keeps fixtures unchanged); poke is transition-only
by construction — zero heap allocation, zero log lines on the motion path (AGENTS.md §4.3);
the pin joined the existing test_panel_item binary; the seat gates (M2 re-run, M3
measurement, ADR-014 extension) are the seat task's deliverables per the card.

**Evidence (re-checked this session unless noted):**
- Pin `panel_strip_hover_pokes_tick` (tests/test_panel_item.cpp) drives the headless strip
  through every poke site with exact counts — hover on/off entries +1 each; in-cell and
  in-clock motion +0 (transition-only); ws cell +1; Apps +1; apps→logout and logout→clock
  cascades +2 each (exit+enter); leave with clock hovered +1; press = button path, no
  poke; leave with press held +2 (:541 site + the tail motion's hover loss) — plus a
  null-sink re-attach row and a 0-allocation assertion across two transitions under
  LUMEN_TEST_ALLOC_COUNTING. Counterfactual-verified at write time: poke_tick() suppressed
  → pin fails at its first checkpoint.
- ctest: `ctest -N` re-run by me in the worktree build/test → 163 registered, 158 with
  `-LE bench` (= the pre-change count; nothing lost); all three captured runs report
  100% of 158 (evidence/2026-12-04-panel-hover-tick-fix/: baseline 17:51 pre-change,
  round1 18:07, fix-regate-r1 18:29 — grep-verified). Both post-fix rounds ran code
  identical to d721a3d: no amend, the two later commits are markdown-only
  (`git diff --stat d721a3d..HEAD` re-run by me).
- Seat smokes, brokered, both VERDICT: PASS — drag
  ticket-20261204183146-1489412-27113, app ticket-20261204183206-1490369-21353 (ticket
  lines and verdict tails grep-verified in the worktree's drag-/app-smoke-logs/run.log);
  warnings are the documented GTK B6/G11 family + scoped PSI noise. diff-hygiene clean vs
  9c3ec7a; classifier logic+seat-surface → ctest AND smokes (gate re-run, packet); no
  tolerance knobs set.

**The gap the gate carried openly — do not re-read the PASS as verification:** neither
smoke ever executed the changed code. lumen-panel is the only binary linking
lx.shell.panel (CMakeLists.txt:302-308) and neither smoke launched it (no lumen-panel
process line in either run.log — only the shell's `namespace=lumen-panel` layer lines,
liblx.shell.so, untouched); their panel checks exercise the in-shell strip. The smokes
prove stack health around the change, not the fix's own claim. Probe A is the decisive
unrun experiment: launch lumen-panel (built from the merged tree) on the seat under the
broker, inject pointer motion across the strip (scripts/uinput-mouse.py), and assert
commits land while hovered. Interpretation rule (addendum, 7e1d524): a stall persisting on
the seat after d721a3d is the release-starvation candidate, NOT this change having failed.

**Carry:** the Mimosa security scan of d721a3d is OPEN (pre-commit hook reported
scanner_enobufs, compatibility pass; the MCP scan tools are not exposed to agent roles) —
open TODO row + gate-carry paragraph ride the branch (319d275); the deep scan over the
MERGED tree is a landing-phase obligation; no security claim exists; the diff adds no new
attack surface (process-internal function pointers, no wire parsing).

Review noise: **raised 3 / confirmed 3 / refuted 0 / preexisting 1** (both confirmed
findings hold as fixed at the gate; the preexisting one is the press-sites TODO row).

Fuckups: none in code (implementation deviations: none; no fix round touched code). Process
note: the two memory commits sit on the task branch, where AGENTS.md says memory commits do
not belong — they land on main with this branch's merge (gate noted, not blocking).

**Why:** a dirty flag without a wake is invisible — the state machine is correct and the
wire dispatches, yet nothing repaints because no loop source has a reason to fire. Any
component that dirties shared UI state outside an already-waking event path must own its
wake.

**How to apply:** before touching panel pointer paths run
`ctest --test-dir build/test -R '^test_panel_item$'` (the poke pin lives there); to decide
seat sufficiency run probe A as above and read it by the interpretation rule; when adding
a dirty_ site to the strip, poke it — the sink is nullable, so headless fixtures need no
change.

Rule proposal (second recorded strike of the "gate smokes PASS without executing the
changed code" class — first: [[lumen-panel-hover-m2-stall]] close-out 2026-12-04, "neither
drives a panel-strip hover, so live hover behavior stayed untested"; second: this gate,
lumen-panel never launched by either smoke): add a gate evidence check that maps the diff's
modules to their exec targets (CMakeLists.txt) and greps the delivered smoke artifacts for
that executable's own process invocation — when absent, the verdict carries an explicit
"smokes did not execute <exec>; seat evidence is stack-health only" line, so a PASS can
never read as verification of the fix.
