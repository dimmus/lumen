---
name: lumen-panel-strip-damage-scoping
description: "2026-12-07/08 notebook: panel-strip invalidation scoped (item-id reducer dispatch, cell-rect ledger, clock-only hover) — sweep full-strip commits 252→3/window, window CPU 243→118 ms, M2 p50 0.45→0.43 ms (the 0.05-0.15 hypothesis falsified), M1 ±0.4%; review 2026-12-08: the never-firing unlogged-frame term removed (ee7a6bf), noise 8/8/0+3, gate NOT_READY on the falsified M2 letter; app-smoke E2 regression root-caused to the draw line's emission point"
summary: "t1 strip damage-scoping (7c31ce0..f858022): sweep fulls 252→3, window CPU 243→118 ms, M2 0.45→0.43 (letter falsified); noise 8/8/0+3; never-firing unlogged-frame term removed (ee7a6bf)"
modules: lx.shell.panel, lx.shell.panel:items, scripts
topics: panel, m-gates, damage, frame-callbacks, app-smoke, ccache, review-noise, evidence-attribution
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-07/08 on the iritur notebook (i915 Broadwell + nouveau, seat window
owner-approved in chat): panel-strip invalidation scoping implemented on
`zcode/task/t1-strip-damage-scoping` (base b56293a, tip f858022) and A/B-measured per
the m-gates protocol. Gate NOT_READY — branch + evidence only, never pushed.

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
  line the smoke's verdict greps was missing. Fix 0f8fc4d: an unlogged-frame emission
  term + a tick_source re-arm (mechanism removed at ee7a6bf — never fired, see review),
  and pointer_button restored base's dirty+poke on every press/release — the click's
  async consequences time against the compositor's flip cadence and the strip's own
  damage keeps it primed. Hover scoping untouched (M2/M3 re-verified post-fix:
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
  trustworthy as baselines. **2026-12-08: that cure did not reproduce** — at the final
  commits the same 6 rows failed through a targeted clean rebuild AND on main
  `9f7be3e` (fifth sighting; the 160/160 capture predates them): not staleness
  without an isolated rerun.
- **A pre-existing frame-loop pathology, reported not chased**: an idle strip's pending
  wl_callback fires only when the output next flips (release_flip_callbacks runs per
  flip); a tick repaint arming while a callback is pending therefore waits for some
  OTHER client's damage — the idle-tick probes saw 42 s (one probe never drew inside
  its window). The scoping makes this reachable from more states (armed repaints with
  nothing else damaging); the tick_source wake tried for this was removed at ee7a6bf
  (see review) — no strip-side mitigation ships; the compositor-side cadence is as
  it was.
- **Review 2026-12-08 (tip f858022, 5 commits over base — ee7a6bf, f858022 joined).
  Review noise: raised 8 / confirmed 8 / refuted 0 / preexisting 3.** Both fix commits
  hold, no test weakened. ee7a6bf removed the unlogged-frame draw-line term: it never
  fired in any seat artifact (task builds logged 4-6 `draw entries` lines for 256-257
  commits vs base 254/506; the lone sweep-time line was the clock minute boundary) —
  grep-verified at HEAD: zero hits for the four removed terms in modules/ + tests/;
  app.cppm net-zero vs base. The line survives minus the latch (dirty-path emission as
  at base); press/release dirty+poke stays. Also removed: the truncating
  `unsigned logged_frames_` latch (uint64 frames vs it — a permanent 16 ms debug wake
  after 2^32 surface frames). f858022 is comment-only: a dirty pass while the pointer
  rests on a cell adds that cell's rect to the ledger on the seat (panel_diff compares
  full hover flags, layout.cppm:661-667) — "only the clock cell" holds headless, can
  be two cells live.
- **Wire-reading correction (acceptance 3 overtaken):** hovers emit NO strip draw line
  and NO strip-side damage at all (0 pokes, pinned) — the per-hover
  damage_buffer(130,4,444,24) on the wire is the ENGINE's cell-scoped hover paint;
  only the clock tick's line shows damage=1. Re-run here: task-r4 6 draw lines /
  4 startup fulls / 250 cell rects vs base-r1 254 / 252 / 250 (ab/ in the worktree).
- **Evidence currency → gate NOT_READY (branch + evidence, never pushed):** seat,
  m-gates and ui-bench artifacts all predate ee7a6bf/f858022 (gathered at 0f8fc4d,
  02:34 vs window close 01:58:44) — the tip differs by exactly the proven-never-firing
  path, so HEAD-stamped smokes + ui-bench re-runs are owed next owner window.
  ui-bench is stamped git=0058dcd; run 1 held an undisclosed FAIL S4 encode row
  (+45.4%) the 60-s-later rerun resolves (-1.4%, bench-currency-and-fail-disclosure.md).
  Sole blockers: falsified M2 letter (owner re-baseline, TODO row added), known_red
  tolerance on test_protocol_conformance (owner sign-off), owed re-runs. No
  regression: M3 within noise, M1 flat, smokes PASS brokered (app-smoke final3,
  drag-smoke 11/11), 165 tests, none lost.
- **4th strike of the evidence-attribution family** (prior: phase2a-regate-land
  2026-11-30, tray-gate 2026-12-05, psi-warn): the run's verified lines
  ("drag-smoke FAIL (exit 2)", "app-smoke FAIL (exit 2)", "ctest green after 1 fix
  round") were contradicted by their own captures — the final smokes PASS (the exit-2
  lines described real intermediate E2/E3/E4 failures, since fixed) and both "green"
  ctest logs read "1 tests failed".

**Why:** scoping invalidation changes WHO runs each redraw; the smokes' instruments
(the draw line) and the wake discipline (pokes) are part of the contract those changes
touch — an A/B on the seat is the only way to see which of the three broke.

**How to apply:** for future panel frame-path work, keep the pins
(clock_tick_scopes_dispatch_and_repaint, panel_strip_hover_pokes_tick) red-first, run
the m-gates A/B from the task tree's own parameterized script (phase-4 default =
lumen-panel as the owner), and treat an unexplained smoke-line absence as an emission
  point question before chasing pixels. Before trusting any t1-adjacent seat/bench
  number, re-stamp it at HEAD (artifacts predate ee7a6bf/f858022 — delta verified
  inert but unrun). Related: [[lumen-panel-hover-m2-stall]],
  [[lumen-adr014-phase4-mgates-landing]], [[lumen-panel-hover-tick-fix]],
  [[lumen-adr014-shell-dbus52-land]].

Rule proposal: 4th strike of the evidence-attribution family (verified lines their own
captures contradict) — the provenance lint already proposed at
[[lumen-adr014-shell-dbus52-land]] covers it; enforce at packet assembly, not review:
grep each cited log's header/stamp against the certifying claim before writing the line.
