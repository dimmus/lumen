---
name: lumen-panel-hover-m2-stall
description: "Verified 2026-12-04, notebook iritur: the M2 hover stall's engine chain (router→frame loop→set_hovered→on_interaction_changed→cell_notify→commit) is sound hermetically on cpu AND vulkan (13 PROBE-OK on hasvk); surviving candidate explicit-sync release starvation (waiting_release_), wire-silent. Task READY at tip 3ffd8db, review noise 5 raised/5 confirmed/0 refuted."
summary: "M2 stall: two complementary wire-silent legs — the missing tick wake (fixed, panel-hover-tick-fix d721a3d) and explicit-sync release starvation; probe A (cpu lumen-panel) decides on the seat."
modules: lx.ui.host, lx.shell.panel, lx.gfx, lx.compositor
topics: hover, panel, syncobj, frame-loop
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-04 on the notebook (iritur, hasvk BDW): the standalone panel's M2 hover
stall is NOT in the shared engine chain. `tests/test_panel_hover_repro.cpp` (commit
52dc2e1, branch zcode/task/t1-panel-hover-repro) drives the panel's cell design on a real
`lx.ui.host::surface` against the in-process compositor under the panel's own loop shape —
no poll timer, so the wake→dispatch→check-all pass (lx.runtime.cppm:492-496) is what must
dispatch the frame source — and counts every link: `stats().motions`, `hit_tests` (flush →
`ui_root::pointer_move`), the cell's `on_interaction_changed` + `pointer().hovered()`, the
notify/strip-hover mirror counters, `stats().frames/commits`. Result: the full chain
completes on every pure motion window on cpu AND on the manual `--vulkan` probe (hasvk,
13 PROBE rows, 0 divergences). ctest 158/158 green (+1 over the 157 baseline).

Live wire re-read (evidence/2026-12-04-panel-p2-m-gates/optin-r1/panel-wire-10.log — the
panel process's OWN capture, so its demarshal lines are client-side dispatch):
- The client dispatch ran for every motion (L1 exonerated live).
- The enter's callback #43.done (:264) precedes the first motion (:265): the frame-callback
  throttle (frame_due's frame_pending branch) is excluded — no callback can be outstanding
  afterward (none requested — no commits happen).
- `wl_buffer#37.release` (:262) is a client-side no-op under explicit sync
  (swapchain.cppm:368-370: "ignored with explicit sync").
- Four commits (:163, :193, :243, :260), then motions produce zero client requests for ~6 s:
  the stall is wire-silent. The only wire-silent stall mechanism in the client is
  `waiting_release_` (set on an empty acquire, surface.cpp:699-703; blocks frame_due at
  :626; cleared ONLY by the timeline eventfd → collect_releases, surface.cpp:405-419) —
  reachable ONLY when the compositor advertises wp_linux_drm_syncobj_manager_v1. The live
  compositor does; the in-process test compositor does not, which is why the hermetic repro
  (cpu and vulkan-probe) cannot reproduce.

**Why:** a hover stall that shows no client requests on the wire while the socket keeps
dispatching is a swapchain-release starvation signature: dispatch works, the frame source
is wire-silently blocked on `waiting_release_`. The wire cannot show it; only the client's
counters (or the tier A/B) can.

**How to apply:** before re-deriving: run `ctest -R test_panel_hover_repro` (the chain
contract), then the decisive probe — `LUMEN_UI_BACKEND=cpu lumen-panel` on the live seat:
cpu = implicit sync → wl_buffer.release frees images (releases flowed live at :196, :245,
:262). Hover repainting on cpu confirms the explicit-sync release path as the break layer
(compositor-side release-point signaling in lx.compositor, or the client wait in
lx.gfx:drm_timeline/swapchain) — the fix is NOT in lx.ui's hover routing, NOT in
lx.shell.panel, NOT in the frame loop (addendum below: a second wire-silent leg — the
missing tick wake — WAS in lx.shell.panel; fixed in panel-hover-tick-fix d721a3d). Until then, the in-shell strip's 240/240 contrast
(the same compositor signals release points for the shell's surfaces) is the open
compositor-side question. Probes B/C in
evidence/2026-12-04-t1-panel-hover-repro/DIAGNOSIS.md (in the task worktree
../lumen-wt/t1-panel-hover-repro). Disproven here: the wire (delivery),
the loop dispatch pass, the frame-callback throttle, the hover resolve, the cell_notify
guard, the panel state machine.

**2026-12-04 close-out (t1-panel-hover-repro finished):** branch zcode/task/t1-panel-hover-repro,
5 commits on base 892752e, tip 3ffd8db (52dc2e1 repro + review fixes 5095b9f, b859134,
e2cf754, 3ffd8db); diff = CMakeLists.txt +12 (registers ctest `test_panel_hover_repro`,
#122, TIMEOUT 120) + tests/test_panel_hover_repro.cpp +900 — no product code.

- Gate **READY**: tests-enabled ctest 163 registered (162 baseline), 158 run (−5 bench
  labels), 100% green (evidence/…/ctest-fix-regate-r1.log); diff-hygiene clean vs 892752e;
  layer graph clean; the gatekeeper re-ran build+ctest at the exact tip. Seat smokes
  (drag-smoke, app-smoke, both VERDICT: PASS, brokered tickets) were hygiene only — neither
  drives a panel-strip hover, so live hover behavior stayed untested.
- Review noise: **raised 5 / confirmed 5 / refuted 0 / preexisting 0**.
- Fixes from review: 5095b9f — the child's summary line never reached ctest/pipe captures:
  `::_exit(code)` (test :181) skips stdio's flush, so the fully-buffered "N checks, M
  failed" was silently dropped (fixed: `std::fflush` at :840). b859134 — the `--vulkan`
  parent summary printed the parent's fork-copied counters ("0 rows, 0 divergences" beside
  13 child PROBE rows); now cites the child's real counts. e2cf754 — hovered_ cite drift.
  3ffd8db — the fork hazard recorded at :170-175. The gatekeeper re-verified the review's
  one claimed remaining citation drift and refuted it — the committed cites are exact.
- Fuckup (trap): the Mimosa security hook blocked execv/argv construction twice, forcing
  **fork-without-exec** in a process with a live pump thread: fork → `fflush` (:169) →
  `sanitize_client_fds` (:92-106, keeps only stdio + the socketpair) → `client_main` in
  place → `_exit` (:181). Residual hazard (review finding 5, theoretical): if the pump
  thread holds an allocator lock at the fork instant, the child can deadlock on its first
  allocation — stable across every run this session; suspect this shape if a fork-based
  test ever hangs under load.
- Counterfactual limitation (accepted knowingly): the in-process compositor does not
  advertise wp_linux_drm_syncobj_manager_v1 (test :48; surface.cpp:392 gates `explicit_sync`
  on it), so `waiting_release_` starvation — the surviving suspect — is NOT forceable
  hermetically; both counterfactual rows pass trivially because the chain already works.
  Probe C (teach the in-process compositor syncobj) is a compositor change, outside this
  task's tests/+CMake scope; DIAGNOSIS.md names it.
- Host: notebook iritur confirmed (card0=nouveau, card1=i915). Post-fix `--vulkan` probe at
  the tip: 13 PROBE-OK, 0 divergences on real hasvk (gatekeeper's own run; the archived
  repro-vulkan-run1.log predates the fix commits and lacks the then-dropped summary line).
- Landing pending at record time: main sat at fd1777a (this record's first round); tip
  3ffd8db was READY, awaiting merge + push + merged-tree re-gate. The fix commits touch
  only probe plumbing and citations — the localization above stands. Live wire context
  from the panel-p2 M-gates round: [[lumen-panel-p2-closeout-rounds]].

**2026-12-04 addendum (fix branch zcode/task/panel-hover-tick-fix, commit d721a3d):** the
"only wire-silent mechanism" claim above is outdated — a second wire-silent leg existed in
lx.shell.panel and is fixed there: at base nothing woke the process's tick source on a pure
hover (dirty_ set; needs_tick() app.cppm:204-210 never reads it; tick_source slept;
after_tick → after_dispatch — dirty_'s only consumer, app.cppm:695/710 → items.cpp:1088-1108
— never ran): zero ticks, zero commits, zero client requests, so the record's "motions
produce zero client requests" is equally and more simply explained by this leg. Fix:
request_tick sink on panel_strip::sources (items.cppm:131), poked at every dirty_=true
transition; poke_tick (items.cpp:962-968) sets tick_pending_ (app.cppm:83). The legs are
complementary — the poke is necessary regardless; a stall persisting on the seat after it
is the release-starvation candidate (probe A above), NOT this change having failed.

**2026-12-04 gate carry (same branch):** d721a3d landed with the Mimosa pre-commit hook
reporting scanner_enobufs under its compatibility pass; no full audit exists — the Mimosa
MCP tools are not exposed to the agent roles (fixer re-confirmed 2026-12-04). No security
claim for the commit either way. Gate: treat the scan as OPEN — re-run via Mimosa MCP
over the merged tree before any security claim.

Rule proposal (third recorded strike of the Mimosa-hook-declines-a-standard-pattern class —
std::printf forms declined in the invariant-gap round, `.exec`→`.match` scanner-forced in
the gate-evidence round, now execv): add one line to `.zcode/skills/lumen-testing/SKILL.md`
test-authoring guidance — fork-based client tests fork + sanitize fds + call the client body
in place (never execv; the hook blocks argv construction) and flush stdio before `_exit`.
