---
name: lumen-perf-elementary-bench
description: "2026-12-28 notebook: lumen-perf — EFL's elementary_perf (efl checkout 7e1359b1aa) rebuilt as a Wayland client on Lumen's own UI stack — landed on main 563a2b6 (lumen.perf.core, executables/lumen-perf/perf_core.cppm) + 399621a (lumen.perf.ui + the executable), delivered by the lumen-gated-change workflow run dwfrun-2f27dc6c, gate READY, 4/4 review findings confirmed and fixed before landing; 14 ctest cases incl. compiled-EFL-oracle goldens; stdout diff-identical to elementary_perf; fidelity trap: perf_test_01-03 truncate the offset before adding, 04-06 truncate the sum (74.7% of 04-06 objects 1px off under a uniform port); recipe: redVerdict() known-red/flake classification (AmendWorkflow with path drops args, hit twice); pre-existing defect root-caused NOT fixed: test_protocol_conformance's harness never dispatches DRM page flips (commit=deferred 54134x vs content 1x); seat preflight misses lumen-dm/lumen-session comms"
summary: "2026-12-28: lumen-perf (elementary_perf port) landed 563a2b6+399621a READY; offset-form trap; redVerdict() flake recipe; conformance flip defect + seat preflight blind spot = 2 TODO rows"
modules: lumen.perf, lx.ui, lx.ui.host, lx.app, tests, harness, scripts
topics: benchmark, elementary-perf, efl, fidelity, gated-change, known-red, flake-classification, session-lock, seat-broker, amendworkflow
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-28 on the **notebook** ([[lumen-notebook-hw]]): `lumen-perf` — EFL's
elementary_perf (efl checkout 7e1359b1aa, `/home/dimmus/efl/src/bin/elementary/perf.c`
+ `perf_test_01..06.c`) rebuilt as a Wayland client on Lumen's own UI stack — landed on
main as 563a2b6 + 399621a (pushed), delivered by the lumen-gated-change workflow
(run dwfrun-2f27dc6c, gate READY, 4/4 review findings independently confirmed and fixed
before landing). Brief: `.zcode/plans/briefs/lumen-perf-elementary-brief.md`.

- **What landed:** 563a2b6 = `lumen.perf.core` (`executables/lumen-perf/perf_core.cppm`,
  427 lines) — the six elementary_perf tests, the motion equations in EFL's integer
  arithmetic, load-normalized FPS accounting, CLI parsing; pure — no clock, no window,
  no output of its own. 399621a = `lumen.perf.ui` (`perf_ui.cppm`) + the executable
  (`main.cpp`) — lx.ui quad primitives over lx.ui.host, one 800x800 gray (128,128,128)
  retained-node stage, frame-callback pacing; registered in the root CMakeLists.txt like
  lumen-ui-demo/lumen-hello. Test: `tests/test_lumen_perf.cpp`, 13→14 cases, registered
  as `test_lumen_perf`.
- **Purpose + usage:** the owner compares rendering speed Enlightenment vs Lumen by
  running the same benchmark on both. Run `lumen-perf` (all six tests, 5 s each); flags
  identical to elementary_perf: `-h`/`-l`/`-t N` (repeatable, unbounded)/`-r N` (seconds
  per test)/`-d N` (spin-up delay). stdout is format-identical line for line — per-test
  `FPS (fr=N load=X tick=N@Hz) | weight desc` and a final `Average weighted FPS: X` — so
  the two outputs diff cleanly.
- **Fidelity trap (review finding 1, medium) — EFL's six tests are NOT uniform:**
  perf_test_01/02/03.c truncate the sin/cos offset BEFORE adding
  (`x += (Evas_Coord)(sin(...)*(w0/2.0))`) but perf_test_04/05/06.c add in double and
  truncate the SUM. A uniform port puts ~75% of test-4/5/6 objects 1 px off (74.7% over
  a Python sweep; verified by compiling perf_test_05.c verbatim as an oracle).
  `lumen.perf.core` therefore carries `offset_form::{truncated_offset, truncated_sum}`
  per test row; goldens in test_lumen_perf.cpp pin the compiled-EFL values.
- **Known-red/flake gate recipe (worth keeping):** the saved lumen-gated-change workflow
  has NO known_red arg, and AmendWorkflow with `path` DROPS `args` (hit twice — bake the
  args into the script body when amending). The run's script carries a `redVerdict()`
  classification used at baseline/fix-rounds/re-gate/final-gate: only-
  test_protocol_conformance reds are isolated once
  (`ctest -R '^test_protocol_conformance$'`) — stable failing rows must all be the
  session-lock family (row sets vary 7↔8 run to run; suite-only rows and
  stdout-contaminated rows are load flakes); any OTHER failing test gets one isolation
  retry of the failed subset — pass = load flake (seen: test_panel_buildui_hover_repro
  and test_render_scale die by child-timeout/SIGKILL under full-suite load on this
  2-core host, pass in isolation), fail = real red. Tolerated reds are never sent to
  the fixer. The amended script lives at
  `.zcode/workflow-drafts/lumen-perf-benchmark-app.dwf.ts` — copy the redVerdict block
  (and the baked-args pattern) into future gated-change launches on flaky-seat hosts.
- **Pre-existing defect discovered, root-caused by the fixer, NOT fixed (TODO row 1):**
  test_protocol_conformance's stable session-lock failure on the real card is a
  TEST-HARNESS defect: the harness never dispatches DRM page-flip events (no event
  loop; kms dispatch only reached from compositor_impl.cpp:3276-3283,
  finish_display_resume :7123, UI-executor post :7667-7671 — the test calls none), so
  the first flip stays pending, commit_output returns "deferred" for every later frame
  (:12371-12373; a LUMEN_LOG=debug run logged commit=deferred 54,134x vs commit=content
  1x), ever_lit set once (:12467) keeps output_dark (:7433-7446) false, and "locked"
  only emits when a locked frame presents (:6776-6778, :11553-11555, advance_lock
  :7462-7473). A one-line harness switch to `cfg.virtual_outputs = "1920x1080"` was
  validated 3/3 (0 lock failures) but REJECTED as a coverage regression — it moves the
  only real-KMS conformance coverage onto the headless path (binding
  no-headless-verification rule). The proper fix (dispatch flips in the harness) or a
  policy decision is the owner's follow-up.
- **Seat-broker blind spot (TODO row 2):** while the split-vt lumen-dm greeter/desktop
  is live on tty3, `scripts/seat-lock.sh status` reported "ok: no compositor, no smoke"
  — the preflight's /proc comm pattern matches lumen-compositor, but the live processes
  are comm "lumen-dm"/"lumen-session" (an earlier session also left a root
  uinput-mouse.py injector running). Seat evidence jobs must not trust the
  "no compositor" line while a lumen-dm/lumen-session process exists — the second
  recorded seat-lock.sh preflight defect ([[lumen-seat-lock-ppid-parse]] was the first).
- **Seat run skipped, not waived:** the post-gate on-seat demo of lumen-perf did NOT
  run — the owner was logged out (greeter on tty3), the parallel cppm-consolidation run
  (dwfrun-0c168551, [[lumen-cppm-noncompositor-consolidation]]) was actively building,
  and the seat-coordination rule says wait. The owner's own comparison run is the
  intended seat usage. (A development seat pass exists — ticket
  ticket-20261228232752-542467-24187, on the implementer's pre-review tree: 800x800
  window mapped as app_id org.lumen.perf, srgb(128,128,128) background, `-t 2 -r 3` and
  the default run exit 0 with well-formed lines, 0 compositor ERROR lines; the FPS are
  not a measurement, the host was loaded.)

**Why:** a benchmark is only a comparison instrument if its arithmetic is the
reference's arithmetic — the offset-form split is invisible until the two outputs diff;
and a gate on a flaky-seat host needs its known-red class written down as code, or every
run re-litigates which reds are load.

**How to apply:** run `lumen-perf` beside elementary_perf for any rendering-speed
comparison (the owner runs both). When launching a gated change on a flaky-seat host,
copy the `redVerdict()` block and the baked-args pattern from
`.zcode/workflow-drafts/lumen-perf-benchmark-app.dwf.ts`; never amend a run with `path`
alone and expect args to survive. The conformance flip-dispatch fix and the seat
preflight comm names are open TODO rows (.zcode/TODO.md, found 2026-12-28) — check
their current state before re-using either finding.

Rule proposal: (2nd strike — [[lumen-todo-fixes-round]] recorded 2026-11-23 that
AmendWorkflow drops a run's args; this run hit it twice more) — any AmendWorkflow
amendment that passes `path` must be followed by a mechanical check that the amended
script body still contains every launch arg (grep the draft for each arg name before
ResumeWorkflowRun); a `path`-only amendment that strips args fails the check.

Related: [[lumen-cppm-noncompositor-consolidation]] (the parallel run that held the
seat), [[lumen-todo-fixes-round]] (the launch/spool recipes this run amends), the
session-lock known-red row (.zcode/TODO.md ~:1284) and the load-flake family
([[lumen-refresh-and-regate-unit]], [[lumen-gamma-integrate]]),
[[lumen-seat-lock-ppid-parse]] (the seat preflight family).
