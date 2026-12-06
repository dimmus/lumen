---
name: lumen-adr014-phase4-strip-deletions-closeout
description: "Detail companion to lumen-adr014-phase4-strip-deletions (2026-12-06 notebook): commit-by-commit branch contents, the full evidence walk (5 ctest logs with counts, registry arithmetic, gate re-runs), the app-smoke 14-row failure mechanism, and the six confirmed findings with dispositions"
summary: "Detail for lumen-adr014-phase4-strip-deletions: per-commit chronology, ctest log walk, app-smoke 14-row diagnosis, findings 1–6 dispositions"
modules: lx.shell, lx.shell.panel, scripts, harness
topics: adr014, phase-4, deletion, ctest, seat-smoke, review-noise
metadata:
  node_type: memory
  type: project
---

Detail companion to [[lumen-adr014-phase4-strip-deletions]] — same session, 2026-12-06,
notebook. Everything below was read or run in that session; keep the two files in sync when
extending either.

**Commit-by-commit (branch zcode/task/phase4-strip-deletions, base e7a4f0f, HEAD 48da2b5;
log/name-status/diffstat mine):**
- 92a493c tests: pin the clock and calendar contracts on the panel side — 12 tests moved
  from the shell's test_clock.cpp into tests/test_panel_clock.cpp (419 L): 9 format/boundary/
  calendar tests verbatim, 3 clock-layout tests adapted to lx::panel::layout_panel/task_view
  without the shell-only filter arg.
- 0929d92 lx.shell: delete the in-shell strip — deleted modules/lx.shell/{panel.cppm,
  clock.cppm, calendar_popup.cppm, calendar_popup.cpp, tray.cppm, tray.cpp, tray_bus.cpp,
  notify_view.cppm, notify_view.cpp}; shell_desktop.cpp tray gating + strip wiring; facade
  export-imports; strip_enabled/create_panel/destroy_strip/pointer_target::panel paths;
  the startup-line branch (now "connected to {}; the top strip is lumen-panel's");
  main.cpp --no-panel parse/help/usage; the visual bell's no-window fallback now flashes a
  local `k_panel_height=32` top zone. Whole diff: 29 tracked
  files, +1340/−8557 (≈8.1k of the deletions are the strip partitions + shell_desktop
  wiring). notifications.cppm/.cpp + notify_bus.cpp: 0-line diff (byte-identical, mine).
- 48ad327 tests: restore the calendar popup's view pins panel-side — test_panel_clock_popup.cpp
  (627 L): the 18 original view pins one-to-one on lx::panel::calendar_popup (imports
  lx.shell.panel only), plus 2 new deterministic keyboard_flip pins (flip counter reads (1,0)
  after open, (1,1) after full Escape dismissal); registered in CMakeLists with the old
  test_clock_popup shape (lx.compositor + lx.shell.panel + lx.ui.host, TIMEOUT 90).
- 244c510 deploy: lumen-panel.service.in:10 now instructs plain `lumen-shell`; the only
  --no-panel mentions left in-tree are the two disclosed flip-task comments
  (lx.shell.panel/tray.cppm:8, lumen-panel/main.cpp:18).
- 8ffa639 lx.shell: comment-only (+6 lines, verified in the diff) at the launcher prepare
  site — records the accepted warm-up scale trade-off and honestly states no A/B was taken,
  naming the switchover fix shape.
- 48da2b5 todo: .zcode/TODO.md +28 — monitor-smoke.sh (asserts the deleted "panel requested
  on output Virtual-N" line at :279/:293/:304-306; wait_after burns its 5 s timeout twice;
  fix shape: launch lumen-panel beside lumen-shell and pin the panel's own line,
  lx.shell.panel/app.cppm:932) + policy_bridge::request_logout (last shell-side caller was
  the deleted session menu; compositor wire + lx.shell.panel/app.cppm:1946 still call it).
  **Branch-only at record time** — lands only if the branch does.

**Evidence walk (evidence/2026-12-06-phase4-strip-deletions/, 5 logs — ls mine):**
- ctest-count-baseline.log "Total Tests: 166"; ctest-count-gate.log "Total Tests: 165"
  (both greps mine). Registered delta traced in the CMakeLists diff: −4 (test_clock,
  test_clock_popup, test_panel_layout_parity, test_tray leaving the shell foreach) +3
  (test_panel_clock, test_panel_clock_popup, test_tray against lx.shell.panel). Net −1 =
  the parity test's deliberate retirement — owner sign-off item; the green runs are
  baseline-NON-equivalent until accepted.
- ctest-baseline.log: 161/161 pass (166 registered, 5 bench-labeled excluded), 104.0 s.
  ctest-round1.log: 159/159, post-0929d92. ctest-fix-regate-r1.log: 160/160 in 101.3 s
  (tail mine) on the fixed tree.
- Gate re-ran at HEAD, first-hand per the gate record: full ninja build green;
  `ctest --test-dir build/test --output-on-failure -LE bench` 160/160 (101.5 s per gate);
  `ctest -R 'layer_graph|scanner_golden'` both PASS; `bash scripts/diff-hygiene.sh e7a4f0f`
  clean (18 ending/rewrite-checked, 11 format-checked);
  `python3 scripts/classify-change.py . --base e7a4f0f --host notebook` → classes
  build/harness-scripts/logic/seat-surface, required ctest+smokes, render_path false —
  identical to the packet's 26-file derivation (stale by the 3 fix-round files, immaterial).
- Delete-list exactness (gate-verified, packet-cited): facade export-imports of the dead
  partitions gone (grep empty), no no_panel/panel_enabled/strip_enabled/cli_panel identifiers
  survive (re-confirmed mine), io.lumen.Shell 5.2 members keep their test_shell_dbus pins.

**App-smoke FAIL mechanism (run.log + gate/analyst records):** brokered
ticket-20261206215207 (run.log:1), VERDICT: FAIL (:196), rows E1–E5, J2, Q2, Q5, N1, N3–N7 —
14/14 assert on strip outputs: `namespace=lumen-panel` layer maps the compositor.log no
longer contains (shell.log has zero `shell.panel:` lines) and org.kde.StatusNotifierWatcher
"not activatable" (nothing in the session owns it — the script launches no lumen-panel).
Sibling-tree /tmp/app-smoke-final.log (12:32, PASS) drove the pre-strip shape — an implicit
A/B (strip rows PASS before, FAIL after; non-strip rows PASS both times), explicitly not
this task's evidence. drag-smoke same worktree: ticket-20261206214108, VERDICT: PASS
(both broker lines + verdicts re-read mine).

**Findings 1–6 dispositions** (all six confirmed, none preexisting; noise 6/6/0):
1. popup view coverage dropped — fixed 48ad327 (see above); "genuinely fixed, not papered
   over" per review.
2. monitor-smoke.sh staleness — deferred 48da2b5; script rightly untouched (ADR-014's
   phase-4 row owns "move the smokes").
3. lumen-panel.service.in --no-panel comment — fixed 244c510.
4. launcher warm-up scale (prepare at integer wl_output scale vs base `o->bar->scale120()`;
   at 1.25x the first Super press re-pays rasterization) — accepted trade-off recorded at
   the prepare site 8ffa639; no A/B; latent on both gate hosts (scale 1).
5. test_tray ≈ test_panel_tray near-dup (same 6 names; panel adds
   loop_wake_directions + watcher_owner_change_reregistration) — unchanged, the owner's
   flip-task call (recorded in 0929d92's message).
6. request_logout shell-side orphan — deferred 48da2b5.

**Provenance caveats carried from the gate:** the ctest logs carry no commit markers
(baseline provenance rests on its registration list matching base CMakeLists — it does);
the seat captures were never packaged into the evidence dir; the review's lx.shell.cppm
line numbers drifted slightly at HEAD (startup :2102→:2108, warm-up :1391→:1397).
