---
name: lumen-cmake45-drop-std-shim
description: "2026-12-02 notebook (cmake 4.5.1, upgraded from 4.4.5 on 2026-11-20): CMake >= 4.5 builds std itself (@cmake_cxx_std@synth_N), causing dyndep disagreement with homegrown lumen-std; dropped cmake/LumenStdModule.cmake, raised floor 3.28->4.5, replaced no-op CMAKE_TEST_BUILD_DEPENDS with CMAKE_SKIP_TEST_PREP_TARGETS=ON (a24e7a2, merge 2fe0d85, pushed); 652/652 build/test, ctest 150/151 with test_protocol_conformance 6/242 session-lock A/B-proven pre-existing under a live seat"
summary: "CMake 4.5.1 builds std itself (@cmake_cxx_std@synth_N), colliding with lumen-std; shim dropped (a24e7a2, merge 2fe0d85), floor 4.5; 652/652 build, 150/151 ctest (session-lock pre-existing A/B)"
modules: cmake, docs
topics: cmake, cxx-modules, std-module, build, presets, session-lock
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-02 on the **notebook** ([[lumen-notebook-hw]], `cmake --version` = 4.5.1,
upgraded from 4.4.5 via pacman on 2026-11-20). Task `cmake45-drop-std-shim`, landed on
`main` via commit **a24e7a2** and merge **2fe0d85** (base `49da3ef`, 6 files, +10/−87),
pushed to `origin/main`.

**Root cause:**
- CMake ≥ 4.5 constructs its own `import std;` support automatically — per-flag-variant
  `@cmake_cxx_std@synth_N` targets built from the toolchain's modules manifest, with no
  experimental gate (standalone `clang++` + libstdc++ 16 probe confirmed builtin `import std;`
  builds and runs).
- Lumen's homegrown `cmake/LumenStdModule.cmake` (`lumen-std` archive) also provided logical
  module `std`, so every module target carried two by-name resolutions and the build died at
  dyndep:
  `CMake Error: Disagreement of the location of the 'std' module.`
  Location A `CMakeFiles/@cmake_cxx_std@synth_0.dir/<hash>.bmi` vs
  Location B `CMakeFiles/lumen-std.dir/std.pcm`.

**Fix (a24e7a2, merged 2fe0d85):**
- Deleted `cmake/LumenStdModule.cmake` (74 lines); removed `include(LumenStdModule)` from
  `CMakeLists.txt` and `target_link_libraries(${target} PUBLIC lumen-std)` from
  `lumen_apply_module_properties` in `cmake/LumenCXXModules.cmake`.
- Raised the minimum CMake floor: `cmake_minimum_required(VERSION 4.5)` in `CMakeLists.txt:1`
  and `cmakeMinimumRequired` 3.28 → 4.5 in `CMakePresets.json:4-5`.
- Removed obsolete `CMAKE_TEST_BUILD_DEPENDS` from `CMakePresets.json` (no-op since CMake
  4.5, where `test_prep` targets are default-on); the `release` preset now sets
  `CMAKE_SKIP_TEST_PREP_TARGETS=ON` to keep its no-test-prep intent.
- Same-change doc maintenance: `AGENTS.md` §4.1 updated to describe CMake ≥ 4.5's builtin
  `std` module handling; `docs/architecture.md` §3 drops the `lumen-std` archive sentence.

**Evidence:**
- `classify-change.py` → class `build` → `ctest` required; `diff-hygiene.sh` clean.
- Full `build/test` rebuild: **652/652** targets green.
- `ctest --test-dir build/test -LE bench`: **150/151**. The sole failure
  (`test_protocol_conformance`, 6/242 session-lock cases — lock state machine stalls
  `awaiting_surfaces` → `abandoned`, never reaching `locked`) is A/B-proven pre-existing:
  identical failure (same 6 cases, same messages) at base HEAD `49da3ef` with the old
  `lumen-std` shim in a probe worktree.
- Environmental context (unverified hypothesis): the owner's live seat session
  (`lumen-compositor` + `lumen-shell` on `seat0`) was running during both runs — suspected
  trigger for the session-lock failure (aligns with the 2026-11-26 live-compositor sighting
  and `test_protocol_conformance` still taking the real logind session; recorded as fourth
  sighting in `.zcode/TODO.md`). Needs a re-run with the live desktop paused and
  investigation if it persists.

**Traps:**
1. **Stale mixed-generation build directories:** an existing build dir configured before
   CMake 4.5 (or before `a24e7a2`) can still hit the `std` dyndep location disagreement even
   after pulling the fix — wipe the build dir and reconfigure cleanly.
2. **Never define a project target providing logical module `std` under CMake ≥ 4.5:**
   CMake synthesizes `@cmake_cxx_std@synth_N` per flag variant automatically; any project
   target also providing `std` guarantees a dyndep disagreement on every importer.
3. **`CMAKE_TEST_BUILD_DEPENDS` is a no-op since CMake 4.5:** `test_prep` targets default
   on; opt out with `CMAKE_SKIP_TEST_PREP_TARGETS=ON` instead.

**Why:** homegrown toolchain shims that fill an experimental gap become collisions the moment
upstream CMake ships first-class non-experimental support. Dropping the shim and raising the
floor keeps every unit on plain `import std;` with zero project maintenance.

**How to apply:** require CMake ≥ 4.5 in every checkout/preset; wipe and reconfigure any
pre-4.5 build tree before diagnosing module dyndep errors; use
`CMAKE_SKIP_TEST_PREP_TARGETS=ON` (never `CMAKE_TEST_BUILD_DEPENDS`) when suppressing test
prep targets. Before blaming a build or protocol diff for `test_protocol_conformance`
session-lock failures (`awaiting_surfaces` → `abandoned`), verify whether a live desktop
session is active on `seat0` and check the open TODO row.

Rule proposal: **4th archive sighting** of `test_protocol_conformance` session-lock failures
coinciding with live seat/session load (2026-11-19 [[lumen-harness-evals-green]],
2026-11-23, 2026-11-26 [[lumen-wlr-foreign-toplevel-management-closeout]], 2026-12-02 here):
make `test_protocol_conformance` start seat-less on virtual outputs like the rest of the
hermetic compositor tests ([[lumen-seatless-virtual-start]]), or add a ctest preflight/log
line recording active `seat0` compositor ownership and timestamps on lock-state transitions
so live-seat interference is detected mechanically instead of re-proven by A/B every task.

Related: [[lumen-notebook-hw]], [[lumen-wlr-foreign-toplevel-management-closeout]],
[[lumen-seatless-virtual-start]], [[lumen-harness-evals-green]].
