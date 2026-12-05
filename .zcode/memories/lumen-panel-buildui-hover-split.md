---
name: lumen-panel-buildui-hover-split
description: "Verified 2026-12-05, iritur: the M2 hover stall is hermetically reproduced — the real build_ui paints the task cells at x=W/2+130/W/2+354 (the two 100%-width strip_group wrappers split the root's flex row) while the solver/state machine say 130/354; the engine resolve is exonerated."
summary: "M2 root cause candidate pinned: build_ui's group wrappers flex-split the root row 50/50, cells land at +W/2; solver boxes (and the probe centers) hover empty strip. Not disabled, not stale identity."
modules: lx.shell.panel, lx.ui
topics: hover, panel, m2, flex, geometry, repro
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-05 on the notebook (iritur, nouveau+i915; hasvk BDW served the vulkan
probe tier; base `f3eac3a` + task t2): the extended hermetic repro
(`tests/test_panel_buildui_hover_repro.cpp`, ctest `test_panel_buildui_hover_repro`)
drives the panel's REAL build path — `panel_strip::create` → `strip_describe` →
`build_ui` → the item reducers — under the panel's own tick loop on the in-process
compositor, at the live-calibrated geometry (entries x=130/354 w=220, centers 240/464 at
y=16; solver rows pass verbatim). OUTCOME A: the live divergence reproduces hermetically,
identically on cpu and vulkan (`evidence/2026-12-05-t2-buildui-hover-repro/`).

- The painted task cells sit at **x=770/994** — offset **+640 = W/2** — while the solver's
  committed boxes (the state machine's `panel_hit` input and the probe calibration) put
  them at 130/354. Full-tree dump per resolve:
  `RESOLVE-DUMP` blocks in `cpu-run.log`/`vulkan-probe.log`.
- Mechanism: `build_ui` (items.cpp:1057-1086) hangs 7 item reducers off the strip_root
  flex_row; the workspaces and tasks subtrees are `strip_group` wrappers carrying
  width=100%/height=100% (items.cpp:228-235) and are the only in-flow children (the
  apps/clock/logout cells are absolutely positioned = out of flow; capture/notice empty).
  The flex row splits the two 100% groups 50/50 → the tasks group's box starts at x=W/2,
  and `cell_box`'s absolute coordinates resolve against the GROUP box, not the surface.
- The engine resolve machinery is **exonerated** (the isolation diagnostic): at the
  painted centers (880/1104, 16) `hit_interactive` answers the panel_cell; at the solver
  centers (240/464, 16) it answers none; `resolve_cursor` = arrow(1) at the solver
  centers — the live set_shape(1) discriminator, reproduced. Paint and hit walk agree
  with each other; both disagree with the solver.
- Not the other sub-variants: the cells carry `int=1 dis=0` (no `node_flag::disabled`,
  refuting (b)); the hover is empty rather than pointing at a stale/duplicate instance
  (refuting (a) tree-identity). The recorded ranking's (c) "absolute-position bounds at
  hit time diverging from paint bounds" is confirmed with the mechanism nailed one level
  deeper: it is the wrapper's flex origin, not the engine's bounds bookkeeping.
- The press reproduces the other live half: `pointer_state::button` re-resolves and
  delivers nothing (interact.cppm:557-564) → no `on_pointer`, no strip action, no commit —
  the live "no `click idx=` line". Enter/motions: Δmotions=1 Δhit=1, hovered=none, 0
  commits — the live 0/240.
- The mirrored repro stays 13/13 green and could never see this: it attaches ONE
  in-flow group (full width → no split) at fixed boxes. The live strip logs
  `workspaces [1*+ 2]` (two ws cells → the ws group present → split active) at
  `configure w=3200` → live painted cells at 1730/1954 while the probe hovered 240/464 —
  empty strip.

**Why:** the panel module's tree geometry was never pinned — the parity test pins the
SOLVER only, and the mirrored repro pins a one-group tree. Any second in-flow 100%-width
wrapper halves the absolute coordinate space; every consumer of the committed boxes
(the state machine, smokes, probe calibration, the `layout idx=` lines) then describes a
strip that is not the painted one.

**How to apply:** the follow-up fix (owner's call; this task is test-only by contract) is
in `build_ui`'s item wrappers — the groups must not take flex flow (flex_none or absolute
anchoring), after which this repro goes green (painted == solver) and becomes the
regression pin. Until then: never trust `panel_hit`/committed boxes against the standalone
panel's pixels; and when a hover resolve "finds nothing where cells should be", dump the
tree (`type_name`/`bounds`/flags walk) before touching the input path — the resolve was
right all along.
