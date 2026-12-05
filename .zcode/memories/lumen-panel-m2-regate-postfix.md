---
name: lumen-panel-m2-regate-postfix
description: "Verified 2026-12-05, notebook iritur: the d721a3d tick wake is necessary but NOT sufficient — opt-in hover 0/240 ×3 post-fix (the 1s are minute-tick artifacts); release starvation falsified by post-fix cpu probe A; press probe pins the live hover resolve against the reducer-built tree (no interactive node at the exact cell center)."
summary: "M2 re-gate FAIL post-fix: 0/240 hover commits ×3; starvation refuted (post-fix cpu probe); press probe pins the live hover resolve — paint walk ≠ hit walk; next: build_ui in the hermetic repro."
modules: lx.shell.panel, lx.ui, lx.ui.host
topics: hover, panel, m2, resolve, cursor-shape, press-probe
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-05 on the notebook (iritur, quiet machine; tree `b22a00a`): the ADR-014
M2 hover fix [[lumen-panel-hover-tick-fix]] was re-gated on the seat and FAILED its
sufficiency claim. Six brokered rounds (`evidence/2026-12-05-m2m3-regate/`, tickets in
each `<cfg>-r<n>/seat-lock.log`): default 240/240 ×3 at p50 0.50–0.51 ms (M3 571–585
µs/frame — no default-side regression); opt-in **0/240, 1/240, 1/240** — the single
"hits" are the clock minute-tick repaint landing epoch-aligned inside a pass slot (epoch
mod 60 ≈ 0; attach + full-strip damage + commit followed by `draw entries=2`), so the
true hover-driven count is 0/240 every round. M3 opt-in unmeasurable; M1/M4/M5 pass
(M5 opt-in p50 11.8–12.2 ms; M4 0 everywhere but the known default-r2 shell=3 swing).

**Two recorded candidates died here.** (1) Release starvation: the 2026-12-04 probe A
"cpu still dead" could not discriminate because the missing tick wake blocks every tier;
the post-fix probe A (`evidence/2026-12-05-m2-probe-a-postfix/`, ticket
`ticket-20261205123102-213311-18423`, loadavg 0.14) removes the confound — with the wake
present and pinned, cpu (no explicit sync at all) delivered 39 motions → 0 commits. A
cpu-tier stall cannot be a syncobj release stall. (2) Motion-specific flush/dispatch
bookkeeping: the enter at a cell's exact center produced `set_shape(1)` (arrow), and the
press probe (`evidence/2026-12-05-m2-press-probe/`, ticket
`ticket-20261205131708-246793-21650`) kept it there through motions AND a full click —
`resolve_cursor` (node.cppm:1707) defaults to arrow when nothing is hovered; the
in-shell strip at the same coordinates/scale/layout yields 4 (pointer,
control.cppm:588-593). No `click idx=` line either: the strip's pointer_button never ran
(the button routes through the same resolve). The clock minute-tick completes the full
tick → after_dispatch → repaint → frame → commit → release cycle live, so the tick wake,
dispatch, release path and frame machinery are all exonerated.

**The surviving suspect:** the live hover resolve against the panel's reducer-built
tree — the paint walk and the hit walk disagree. Sub-variants (analyst-ranked):
describe-time rebuilds not being what the hit test walks; a live `node_flag::disabled`
on the cells (`control.cppm:429` sets it from props; the strip never sets it statically);
absolute-position bounds at hit time diverging from paint bounds (items.cpp:148-149).
The hermetic repro cannot see this by construction: it attaches mirrored cells and
explicitly skips the panel's `build_ui`/reducers/`strip_describe`
(tests/test_panel_hover_repro.cpp:32-42).

**Why:** a tree that paints but cannot be hit means the input path and the render path
hold different node sets or different geometry — every downstream mechanism (wake, tick,
release) is provably alive, so only the resolve can be the break.

**How to apply:** before touching the hover path again, run the next experiment, not a
new theory: extend `tests/test_panel_hover_repro.cpp` to drive the panel's real
`build_ui`/reducer pipeline in-process (or dump `pointer().hovered()`/resolve stats at
press on the live seat) — the layer it fails at is the layer to fix. Wire-reading rule:
the client's WAYLAND_DEBUG motions prove dispatch, `set_shape` proves the resolve, the
minute tick proves the frame machinery; a wire-silent stall with all three alive is a
tree/resolve divergence. Analyzer rule: an opt-in "hit" inside a pass slot must be
checked against epoch mod 60 before it counts as a hover response — the minute tick
paints every 60 s.

**Fuckup/trap (provenance):** the first 2026-12-05 round set lost its broker tickets —
the runner piped each seat-lock invocation through `tail -4`, cutting the acquired-line,
and the broker keeps no history, so that set's evidence was INVALID per the seat
contract and had to be re-run (set 3, superset of the same numbers). Rule: archive the
seat-lock stderr into the run's own evidence dir, never rely on console capture; a
`status` query is not ticket provenance.

Second trap: binary provenance — `lumen-panel` was built 09:57 while `26f700a` (a
markdown-free panel commit: launcher-toggle warn + nodiscard discard) landed 10:25; the
hover chain is untouched by it (nm shows the fix symbols), but a gate reading "tip
build" should check mtimes against the commits that touch the measured module.

Round-set-2 halt: the chain died mid-default-r2 leaving orphaned compositor+shell
holding the seat (broker preflight FAIL "compositor running"); remedy recorded in
[[parallel-session-seat-coordination]] — kill the private-socket session processes, the
preflight clears without a force-release.
