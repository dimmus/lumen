---
name: lumen-panel-buildui-hover-split
description: "Found and fixed 2026-12-05, iritur: the M2 hover stall's hermetic repro pinned the real build_ui painting the task cells at x=W/2+130/W/2+354 (two in-flow 100%-width strip_group wrappers split the root's flex row; absolute insets resolve against the parent padding box) while the solver/state machine said 130/354. Fixed by anchoring the groups absolute at the surface origin; repro green (outcome B), full gate 159/159."
summary: "FOUND AND FIXED: build_ui's in-flow 100%-width group wrappers flex-split the root row and re-anchored the cells' absolute insets (+W/2); fixed by strip_group absolute at (0,0)."
modules: lx.shell.panel, lx.layout, lx.ui
topics: hover, panel, m2, flex, geometry, repro, absolute-positioning
metadata:
  node_type: memory
  type: project
---

Found and fixed 2026-12-05 on the notebook (iritur, nouveau+i915; hasvk BDW served the
vulkan probe tier; base `f3eac3a` + task t2): the hermetic repro
(`tests/test_panel_buildui_hover_repro.cpp`, ctest `test_panel_buildui_hover_repro`)
drives the panel's REAL build path — `panel_strip::create` → `strip_describe` →
`build_ui` → the item reducers — under the panel's own tick loop on the in-process
compositor, at the live-calibrated geometry (entries x=130/354 w=220, centers 240/464 at
y=16). It first reproduced the live stall hermetically (OUTCOME A at 37008b2, painted
cells at 770/994 = +W/2, identical on cpu and vulkan), the product fix landed in the same
task (0658762), and at HEAD the repro is green (OUTCOME B, 13/13 on both tiers) and the
full tests-enabled gate is 159/159 (`evidence/2026-12-05-t2-buildui-hover-repro/`).

- **The mechanism (keep this):** `lx.layout` resolves an absolutely positioned child's
  insets against **its parent's padding box** (`flex.cppm:1131-1134`, CSS Flexbox §4.1),
  and skips absolute items when distributing flex flow (`flex.cppm:625`). So
  `build_ui`'s `strip_group` wrappers — width/height 100%, in flow — were the only
  in-flow children of the strip_root row, split it 50/50 (tasks wrapper origin x=W/2),
  and re-anchored the cells' surface-absolute `cell_box` insets to the wrapper's box:
  painted 770/994 vs solver 130/354. Every consumer of the committed boxes (the state
  machine's `panel_hit`, the smokes' `layout idx=` lines, probe calibration) then
  described a strip that was not the painted one — hover and presses resolved empty over
  visible cells, and on a real seat the cells painted over the clock cell.
- **The fix:** `strip_group` is absolute at the surface origin (top/left 0,
  100%×100%, items.cpp:228-241): out of the root's flex row, box = full surface at
  (0,0), so the cells' insets resolve to exactly the committed boxes and the hit walk
  (`lx.ui/interact.cppm:455` bounds-containment per node) still reaches them through the
  wrapper. Paint order and the item reducers unchanged.
- **The test's own trap:** the repro's `engine_hover` originally indexed the hovered
  node over ALL painted `panel_cell`s (7 in tree order) while its rows compare against
  the committed ENTRY index — unsatisfiable in any healthy tree, so it could only report
  -1 (nothing resolved) while the geometry was broken and would have rejected the fixed
  tree. Corrected (bdb1628, owner-sanctioned) to index over `painted_task_cells`.
  Lesson: an identity mapping over a superset silently turns a diagnostic green-in-both
  into green-in-never.
- Not the other sub-variants: the cells carried `int=1 dis=0` (refuting the disabled
  flag) and the hover was empty rather than pointing at a stale/duplicate instance
  (refuting tree identity). The resolve machinery was exonerated by the isolation
  diagnostic (`hit_interactive` answering the cell at the painted centers) — the engine
  was right all along; the geometry it walked was wrong.
- The mirrored repro (`test_panel_hover_repro`) never saw this: it attaches ONE in-flow
  group (full width → no split) at fixed boxes. A repro of a real tree needs the real
  builder.

**Why:** the panel module's tree geometry was never pinned — the parity test pins the
SOLVER only, and the mirrored repro pins a one-group tree. Any second in-flow 100%-width
wrapper halves the absolute coordinate space of everything inside it, silently.

**How to apply:** never wrap surface-absolute children in a node that takes flex flow —
either the wrapper is absolute/anchored (as `strip_group` now is) or the coordinates
must be wrapper-relative. When a hover/press "finds nothing where cells should be", dump
the tree (`type_name`/`bounds`/flags walk) before touching the input path. And when a
repro counts chain links by node identity, index over exactly the set the rows name.
