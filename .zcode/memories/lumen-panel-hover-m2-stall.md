---
name: lumen-panel-hover-m2-stall
description: "Verified 2026-12-04, notebook iritur: the M2 hover stall's engine chain (router→frame loop→set_hovered→on_interaction_changed→cell_notify→commit) is sound hermetically on cpu AND vulkan; the surviving candidate is explicit-sync release starvation (waiting_release_), wire-silent."
summary: "Repro test_panel_hover_repro exonerates the engine chain on cpu+vulkan; the M2 hover stall narrows to explicit-sync release starvation (waiting_release_), wire-silent; probe: cpu-tier lumen-panel."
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
lx.shell.panel, NOT in the frame loop. Until then, the in-shell strip's 240/240 contrast
(the same compositor signals release points for the shell's surfaces) is the open
compositor-side question. Probes B/C in
evidence/2026-12-04-t1-panel-hover-repro/DIAGNOSIS.md (in the task worktree
../lumen-wt/t1-panel-hover-repro). Disproven here: the wire (delivery),
the loop dispatch pass, the frame-callback throttle, the hover resolve, the cell_notify
guard, the panel state machine.
