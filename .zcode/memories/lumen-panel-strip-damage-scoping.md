---
name: lumen-panel-strip-damage-scoping
description: "2026-12-07/08 notebook: panel-strip invalidation scoped (item-id reducer dispatch, cell-rect ledger, clock-only hover) — sweep full-strip commits 252→3/window, window CPU 243→118 ms, M2 p50 0.45→0.43 ms (the 0.05-0.15 hypothesis falsified), M1 ±0.4%; app-smoke E2 regression root-caused to the draw line's emission point"
summary: "t1 strip damage-scoping (7c31ce0/0058dcd/0f8fc4d): sweep fulls 252→3, window CPU 243→118 ms, M2 0.45→0.43; the E2 trap was the draw line's emission point vs the frame-callback throttle"
modules: lx.shell.panel, lx.shell.panel:items, scripts
topics: panel, m-gates, damage, frame-callbacks, app-smoke, ccache
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-07/08 on the iritur notebook (i915 Broadwell + nouveau, seat window
owner-approved in chat): panel-strip invalidation scoping implemented on
`zcode/task/t1-strip-damage-scoping` (base b56293a) and A/B-measured per the m-gates
protocol. Branch + evidence only — never pushed.

- **The change** (commits 7c31ce0 pins-RED-at-base, 0058dcd the scoping, 0f8fc4d the E2
  fix): per-item `item_rev_[]` + `item_stale()` dispatch exactly the reducers whose
  described slice changed (described_ copied in build_ui); `refresh_layout()` diffs
  frame_→next_ at cap 8 — content changes arm cell-rect repaints, arrangements keep the
  whole-strip path; pointer_motion/leave scope their dirty+poke to the clock's hover and
  press (the cells' hover/press painting is the engine's); the clock width is memoized
  per text+scale (the shape probe no longer runs per dirty frame). Pins proven RED at
  base (test_panel_item.cpp:572/:673, pins-red-at-base.log) — base dispatched all nine
  reducers on a clock tick and poked on every hover.
- **A/B (m-gates, phase-4 default = the standalone lumen-panel owner under
  WAYLAND_DEBUG, quiet-CPU hold, brokered; evidence/2026-12-07-t1-strip-damage-scoping/
  in the task worktree):** base 252 full-strip commits per 240-pass hover sweep → task
  3-4 (startup only); sweep-window owner CPU 239-244 ms → 117-121 ms (frames 481 → 241);
  M2 p50 0.45/0.45/0.45 → 0.43/0.43/0.43 ms (the first commit per hover is the ENGINE's
  cell-scoped hover paint — the strip-side scoping cannot speed it; the analysis's
  0.05-0.15 ms target is falsified, no regression either); M1 RssAnon 13940-14008 →
  14004-14064 kB fresh, idle==fresh (base-r2 idle +792 kB is a base-side swing).
- **The draw-line trap (app-smoke E2, 4 task FAILs vs 2 base PASSes before the fix):**
  the click's focused-highlight redraw ran through the surface's frame loop — the click
  frame's own wl_callback was pending when the activation state batch arrived, so
  after_dispatch armed the repaint and its frame_due check held — and the
  `draw entries=…` line only ever emitted from after_dispatch's own frames. The wire
  showed the pixels fine (activation commit at +25 ms, focused=0 applied); only the log
  line the smoke's verdict greps was missing. Fix 0f8fc4d: the line emits whenever the
  surface frame count moves past the last logged one (log_draw_line()), the no-work pass
  logs frame-loop frames and clears the arrangement latch they answered, and the tick
  source arms its one-refresh wake on frame_unlogged() **in prepare AND check** —
  prepare alone arms a poll the check gates off (lx.runtime's loop dispatches only on
  check()). pointer_button also restored base's dirty+poke on every press/release: the
  click's async consequences time against the compositor's flip cadence and the strip's
  own damage keeps it primed. Hover scoping untouched (M2/M3 re-verified post-fix:
  0.43 ms, 498-502 µs/frame, fulls 3-4).
- **The m-gates script went stale at the phase-4 switchover**: the copied
  evidence/2026-12-07-t1-strip-damage-scoping/m-gates.sh had to launch lumen-panel as
  the strip owner (the in-shell strip is gone; `--no-panel` deleted) — the first three
  round sets produced "no lumen-panel layer surface in shell-wire-10.log". Copy and
  parameterize ROOT/BUILD/RUN per the ask; do not edit main's copies.
- **ccache-stale worktree builds (fresh instance of the known trap)**: the task
  worktree's pre-existing build/test failed test_protocol_conformance (6 session-lock
  rows) while the same test passed on a fresh main build — `ninja -t clean <target>`
  of the failing target's closure fixed it (2165 objects); after that, a full clean
  rebuild gated 160/160. Worktree build dirs configured before a session are not
  trustworthy as baselines.
- **A pre-existing frame-loop pathology, reported not chased**: an idle strip's pending
  wl_callback fires only when the output next flips (release_flip_callbacks runs per
  flip); a tick repaint arming while a callback is pending therefore waits for some
  OTHER client's damage — the idle-tick probes saw 42 s (one probe never drew inside
  its window). The scoping makes this reachable from more states (armed repaints with
  nothing else damaging); the tick_source's one-refresh wake now covers the strip's own
  armed case, but the compositor-side cadence remains as it was.

**Why:** scoping invalidation changes WHO runs each redraw; the smokes' instruments
(the draw line) and the wake discipline (pokes) are part of the contract those changes
touch — an A/B on the seat is the only way to see which of the three broke.

**How to apply:** for future panel frame-path work, keep the pins
(clock_tick_scopes_dispatch_and_repaint, panel_strip_hover_pokes_tick) red-first, run
the m-gates A/B from the task tree's own parameterized script (phase-4 default =
lumen-panel as the owner), and treat an unexplained smoke-line absence as an emission
point question before chasing pixels. Related: [[lumen-panel-hover-m2-stall]],
[[lumen-adr014-phase4-mgates-landing]], [[lumen-panel-hover-tick-fix]].
