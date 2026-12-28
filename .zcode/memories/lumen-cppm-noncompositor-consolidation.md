---
name: lumen-cppm-noncompositor-consolidation
description: "2026-12-28 notebook: all 46 modules/**/*.cpp outside lx.compositor consolidated into .cppm (33 paired merges, 8 orphan→partition conversions, 6 *_impl.cc keepers) on zcode/task/cppm-noncompositor 6fed01b..49278fb, base a34d3ba; theme emitter itself emits the partition prologue (regen byte-identical); ctest 171 only-known-red, ui-bench 12/12 sets pass ×3; required seat smokes could-not-run (lumen-dm greeter holds seat0) → gate BLOCKED; host was the NOTEBOOK though the ask said VM — 2nd strike of that class; noise 10/10/0+1"
summary: "2026-12-28: 46 .cpp outside lx.compositor → .cppm (33 merges, 8 orphans, 6 *_impl.cc), 6fed01b..49278fb; emitter emits partition shape; ctest no-new-red; smokes unrun → BLOCKED; noise 10/10/0+1"
modules: lx.wayland.client, lx.gfx, lx.ui, lx.ui.host, lx.theme, cmake, tools, scripts
topics: cppm, cxx-modules, consolidation, refactor, theme-emitter, review-noise, evidence-provenance, gate-blocked, host-detection
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-28 on the **notebook** (iritur, [[lumen-notebook-hw]]): the
cppm-noncompositor half of the owner's 2026-12-28 single-.cppm directive — every
`modules/**/*.cpp` outside lx.compositor consolidated into `.cppm`. Branch
`zcode/task/cppm-noncompositor`, worktree /home/dimmus/lumen-wt/cppm-noncompositor,
20 commits `6fed01b..49278fb` on base `a34d3ba`, worktree clean; NOT merged (gate BLOCKED).

- **End state (I ran it):** `find modules -name '*.cpp' -not -path '*build*'` = exactly 69,
  0 outside lx.compositor; zero export lines added/removed under modules/ (git grep + diff);
  layer_graph green. Six module-implementation units remain by design:
  lx.wayland.client `{display,layer,seat,surface,xdg}_impl.cc` + lx.ui.host/surface_impl.cc
  — byte-identical R100 renames.
- **Three transformations:** (1) 33 paired merges — foo.cpp's body appended verbatim at the
  end of foo.cppm's purview (union GMFs, import union right after `export module`, exactly
  one `import std;`, drop the import of the target partition itself). (2) 8 orphan .cpp →
  partition implementation units `module lx.x:<basename>;` (wire.cppm:14 recipe), each
  needing ONE added `import lx.<module>;` — a partition unit does not see its module's
  facade the way the old non-partition TU implicitly did. (3) 6 keepers as *_impl.cc —
  bodies whose merged form would close a partition-import BMI cycle (lx.wayland.client
  display/seat/layer/xdg/surface) or hit a GMF name collision (lx.ui.host surface): the
  verbatim-merge recipe is unbuildable for them.
- **Generated-file trap (closed):** `modules/lx.theme/theme_builtin.cpp` is emitted by
  `lumen-theme --emit-cpp`, whose emitter writes the whole file including the prologue
  (tools/lumen-theme/main.cpp). The emitter + lx.ui/theme_compile.cppm's builtin_theme_source
  now emit `module lx.theme:theme_builtin;`; the checked-in file was regenerated THROUGH the
  tool and a re-run leaves git status clean (gate-verified byte-identical). Without this the
  next documented regen would recreate a .cpp with the old shape and silently break the build.
- **Import-DAG decisions (beyond the verbatim recipe, all forced):** display.cppm dropped
  `import :dmabuf;` because merged dmabuf.cppm imports `:display`/`:surface` — a
  display→dmabuf→display BMI cycle would be unbuildable; roles.cppm gained `import :context;`
  and dmabuf.cppm `:display`/`:surface` to keep the partition DAG acyclic. Build +
  layer_graph green; dmabuf_feedback still reached via types.cppm's forward declaration.
- **Forced scope deviations, all disclosed:** cmake/LumenCXXModules.cmake:61 impl-units glob
  `*.cc` beside `*.cpp` (CMake treats every .cppm as interface); CMakeLists.txt:1764-1775
  nolayer-test sources renamed + `-fprebuilt-module-path`; tests/test_overflow_caps.cpp +
  test_ui_theme.cpp (tree-auditing tests pinned to old filenames/prologue); the docs
  follow-up landed in docs/api/README.md because the ask's "7 architecture.md lines" premise
  was FALSE — every .cpp mention in docs/architecture.md is an lx.compositor file.
- **Evidence:** ctest 176 registered / 171 with `-LE bench`; the only failure in all four
  captures (baseline 18:50 pre-change → fix-regate 20:47 post-HEAD) is
  test_protocol_conformance's 6 session-lock cases with byte-identical got/want on clean
  base AND candidate — the known-red reproduces identically (TODO row:1284), no new
  failures. Goldens green: scanner_golden, test_ui_golden, test_ui_golden_vk_validation,
  test_headless_golden. bench_ab: 3 ui-bench engine runs at 49278fb vs stored baseline
  iritur-08fd3c-none.json (2026-11-14, verified ancestor 7c3e3a1 of a34d3ba): all 12 gate
  sets pass ×3; worst single delta +18.3% (S2/tick_idle run 1), only consistent movement
  S3/update +1.6–1.9% ≪ +10% WARN. Captures: worktree
  evidence/2026-12-28-cppm-noncompositor/, results
  tests/bench/results/iritur-08fd3c-none/20261228-49278fb{,-2,-3}.json. Caveats that stay:
  implementer-produced bench (the reviewer's own reproduction refused to measure on a loaded
  host — probes ~97.6–99.7 µs vs 27.284 µs baseline), stored-baseline A/B, not interleaved.
- **Gate verdict: BLOCKED (missing evidence), explicitly NOT blocked-on-host:** the required
  drag-smoke + app-smoke never ran a scenario — exit 2 "no active seat0 session owned by
  dimmus" with every companion log 0 bytes (compositor never started); precondition fails
  regardless of the change: lumen-dm's greeter session (64) holds seat0's ActiveSession while
  the dimmus session on tty2 is Active=no. Only the owner can flip that machine state.
  Unblock = the two smokes under the broker with a dimmus session active on seat0, re-gate
  on those two logs.
- **Host finding — 2nd strike of its class:** the ask/notes said "this VM is GL-path, expect
  decisive_backend_blocked_on_host=true"; the machine was the NOTEBOOK (card0 nouveau +
  card2 i915) → classify-change.py as-run: host=notebook, blocked_on_host=false. Same class
  as [[lumen-toplevel-drag-protocol-registration]] 2026-11-12 ("vmware VM" label disproven
  by host detection).
- **Fuckups and fixes:** (1) commit b3862ed's message: a backtick command-substitution
  swallowed an inline snippet seconds after creation → message-only amend (nothing pushed).
  (2) Review caught: 2 dead links the docs follow-up missed (theme_builtin.cpp,
  icon_raster.cpp → cff9e16); stale comment refs in test_panel_hover_repro.cpp (c7605cb,
  comments only); tray.cppm's rewritten body comment (1b16735 restored byte-for-byte —
  composite diff of the appended tail vs base tray.cpp body is empty); nolayer comment
  accuracy (49278fb). Residuals: items.cppm:419 comment anchors `dirty_` one line low
  (actual :418, I checked); duplicate `using lx::shell::menu_entry;` left as the recipe
  dictates. (3) changed_files_count drift 92→93 (post-derivation fix commit) — cosmetic.
- **Review noise:** 10 raised / 10 confirmed / 0 refuted + 1 preexisting (diff-hygiene's
  carried clang-format debt — its own TODO row now).

**Why:** the single-.cppm end state is only reconstructable if every tool that GENERATES
module files emits the partition shape, and bodies that cannot merge stay *_impl.cc rather
than forcing BMI cycles or GMF collisions; and a gate packet's host claim is only as good as
the probe run at capture time.

**How to apply:** lx.compositor's 69 .cpp are the second half — same recipe, but plan the
*_impl.cc escape hatch from the start for compositor_impl.cpp-scale bodies and the
nolayer-shadow mechanism. Regens of theme_builtin go through
`build/test/lumen-theme --emit-cpp modules/lx.theme/theme_builtin.cppm
assets/themes/one/one.json` and must leave git status clean. Renamed .cppm files count as
ADDED files to diff-hygiene (whole-body format check), so carried debt resurfaces as flags.
Before writing any host claim into a packet/evidence line, run
`ls /sys/class/drm/card*/device/driver` (vmwgfx → VM; i915+nouveau → notebook) or quote
scripts/classify-change.py's `host` field.

Rule proposal: (2nd strike — [[lumen-toplevel-drag-protocol-registration]] 2026-11-12 "VM"
label, this record 2026-12-28 "VM is GL-path" premise) — every packet/evidence line that
names a host must quote the host probe verbatim (the `ls /sys/class/drm/card*/device/driver`
output or classify-change.py's `host` field); the gate's candidate-identity step and the
reviewer checklist re-run the probe and reject any host-named claim made without it.

Related: [[lumen-cmake45-drop-std-shim]] (the CMake-4.5 std-module era this builds on),
[[lumen-panel-core-module]] (the facade+partition shape the merges fold into),
[[lumen-notebook-hw]], the session-lock known-red row in .zcode/TODO.md (~:1284).
