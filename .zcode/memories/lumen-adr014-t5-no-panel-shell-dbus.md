---
name: lumen-adr014-t5-no-panel-shell-dbus
description: "2026-11-30 notebook t5-shell-no-panel-io-lumen-shell: --no-panel gates only the strip (shell_config::panel_enabled/strip_enabled) + io.lumen.Shell §5.3 (ToggleLauncher, LauncherOpen, LaunchFailed+LaunchNotice 6 s, PointerOutput) served on the shell's own user bus via new lx.shell.shared:shell_dbus; commits f01ba45..8ff33c5 on abe7e54, 9 files 761+/11−; ctest 151/151; default-path smokes identical to baseline but final-tree app-smoke FAILs the run: row on harness-cgroup PSI critical and the opt-in --no-panel check is stale at 6654207 → NOT_READY; noise 10/10/0+1"
summary: "t5 2026-11-30: --no-panel + io.lumen.Shell §5.3 on the shell user bus; ctest 151/151; final-tree app-smoke FAIL on harness-cgroup PSI row, opt-in stale at 6654207 → NOT_READY; noise 10/10/0+1"
modules: lx.shell, lx.shell.shared, executables.lumen-shell, tests, scripts
topics: adr014, no-panel, dbus, review-noise, app-smoke
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); task `t5-shell-no-panel-io-lumen-shell`,
worktree `/home/dimmus/lumen-wt/t5-shell-no-panel-io-lumen-shell` clean at HEAD **8ff33c5** on base
abe7e54 (the t4 re-gate tip, [[lumen-adr014-phase2a-regate-land]]); branch
`zcode/task/t5-shell-no-panel-io-lumen-shell`. Gate **NOT_READY** (the final-tree brokered app-smoke
FAILs one row; details below). Facts marked "mine" I ran this session; the rest are packet/gate
records. Diffstat abe7e54..HEAD = 9 files, 761+/11−, no compositor/render-path file (mine).

**Built** (ADR-014 phase 2's shell side; the panel-side :shell_link consumer is campaign run 2):
- **f01ba45** `--no-panel` (the --no-background CLI precedent, main.cpp): new
  `shell_config::panel_enabled` + `strip_enabled()` gates only the strip at the top of `create_panel`
  (lx.shell.cppm:1503, both creation paths; `panels_enabled_` keeps its setup-complete meaning so the
  background stays). Tasks/workspaces/apps/clock/logout/tray/bell/capture/notice drop; launcher,
  background, notifications view, switcher, idle/lock policy, config diagnostics keep running.
  Default path unchanged.
- **6654207** io.lumen.Shell at /io/lumen/Shell — §5.3 exactly: ToggleLauncher; LauncherOpen readback +
  PropertiesChanged; transient launch-failure notice (LaunchFailed signal + LaunchNotice property, the
  strip's 6 s lifetime via the shared `k_notice_ns`/`t_notice` timer); PointerOutput/SetPointerOutput
  feeding `launcher_output()`'s no-focused-window fallback. New `lx.shell.shared:shell_dbus` partition
  (shell_dbus.cppm declarations, sd-bus vtable in shell_dbus.cpp, LUMEN_HAS_LOGIND-guarded with stub
  build), wire-only behind a `shell_dbus_host` table, exported on the shell's existing user bus in
  `start_desktop_services`, detached on bus loss/stop. Bus-open trigger = N1 as amended:
  `any_panel_drawn() || any_own_surface_drawn()`.
- Review fixes: **caeeb43** notice expiry survives launcher open (t_notice stays armed; on_timer's
  `expire_notice` — the sole expire caller, grep-verified in review — always runs); **542d204**
  detach() drops the notice; **c274235** SetPointerOutput emits its declared PropertiesChanged;
  **b9cda2c** LaunchFailed carries the caller's untruncated id/name; **fd3ca57** launch-failure log →
  debug (default-path log silence restored); **aafd557** the bus opens at once in the
  --no-panel+--no-background corner where no own surface will ever draw; **8ff33c5** §5.2 enumeration
  names ActivationToken.
- **tests/test_shell_dbus.cpp** — 4 wire tests over a socketpair (~50 check sites): toggle+open-state,
  notice transience (alive just before 6 s, gone at it, clearing announced, replacement), PointerOutput
  set/get/neutral-null-host, strip-flag independence (strip_enabled follows panel_enabled while
  background stays independent). Registered in the shell_test foreach (CMakeLists.txt:1435-1439, mine).

**Evidence** (artifacts are gitignored in the worktree; cite through the branch + this record):
- ctest **151/151** `-LE bench` at 8ff33c5 (156 registered vs baseline tree's 155 — delta is
  test_shell_dbus; 156−5 bench = 151): packet/analyst record with binaries verified current, not
  re-run by me; layer_graph clean (324 files, 831 edges — reviewer/gate).
- Seat, brokered + ticketed, default path unchanged: baseline tree @ abe7e54 drag PASS + app
  175 PASS/4 WARN/0 FAIL; task-tree app (absolute --logs) 175/4/0 byte-identical rows (ticket
  10:50:52 — VERDICT lines mine). Final tree @ 8ff33c5: drag PASS (ticket-20261130120932, run.log:29,
  mine) and app **FAIL** (ticket-20261130121946, run.log:195, mine) — exactly one row flipped vs
  baseline, `run: clean log…` on `errors+warnings=1`.
- Opt-in --no-panel seat check (ticket-20261130110414): PASS all six sub-checks — zero
  `namespace=lumen-panel` in optin-comp.log (grep empty, mine); `io.lumen.Shell at /io/lumen/Shell on
  :1.2703` (optin-shell.log:16, mine); ToggleLauncher maps lumen-launcher 420x512 (:25, mine);
  LauncherOpen true→false; PointerOutput eDP-1 round-trip (:48, mine). **Ran at 6654207, before the
  six fix commits** — the final tree's seat-level §5.3 behavior rests on the unit tests.

**Decisions:**
- The flag gates via a decision function `strip_enabled(config_)` instead of touching `panels_enabled_`
  — keeps setup-complete semantics, unit-testable; consequence (review-confirmed, low): the unit pin
  covers only the decision, the create_panel wiring's red-proof is the seat check alone.
- §5.3-only members; §5.2 notification members and ActivationToken reserved for run 2's panel core.
- The notice lifetime reuses the strip's `t_notice` timer and `k_notice_ns` — one clock, no parallel
  timer; that sharing is exactly what made expiry fragile when the launcher opened (caeeb43).
- Docs: docs/api/README.md row + partition list only (AGENTS §9); ADR-014 as-built append deferred to
  run 2 per the ask (owner's call, not a gate). No new config keys/env — CLI flag only (AGENTS §1.2).

**Fuckups and fixes:**
1. **Relative `--logs` argument corrupts the smoke run's environment** (mine, invocation error): the
   harness derives the run's XDG env from `--logs` — a relative path made XDG_CACHE_HOME relative and
   missed the XDG_PICTURES_DIR redirect → the first two task-tree app-smokes FAILed 2-3 rows (V2
   cliphist, Z2 pictures dir; once N8; tickets 10:27:10 / 10:38:22). Fix: absolute path → PASS 175/4/0
   identical to baseline (ticket 10:50:52). Both failed runs are kept in evidence/ as the trap's
   record. Not a code regression.
2. **The smoke harness's own systemd service cgroup PSI flips the app-smoke `run:` row** (final tree
   @ 8ff33c5, 12:19–12:29): `[WARN] compositor.memory: critical pressure — evicting caches (staged
   0 KiB of 65536 budget, gpu 139304 KiB of 10148864)` (compositor.log:2373, mine) fired on a PSI
   critical of the shared zcode-server cgroup the monitor watches (moderate→critical→normal transient;
   gate diagnosis; compositor source identical both sides, 0 KiB staged). app-smoke.sh tolerates only
   BUDGET warns (scripts/app-smoke.sh:7928 — mine) so the row FAILs. The gate refused to classify it
   by mechanism argument without a reproduction run → **NOT_READY**; one re-run on the unchanged tree
   decides (PASS → stochastic noise; recurrence → investigate). See [[lumen-app-smoke-known-noise]].
3. **Stale opt-in + stale evidence bundle**: the decisive opt-in check predates the six fixes that
   changed exactly the behavior it exercises; NOTES.md documents only the 11:06 morning round at
   6654207; the fixed semantics (PointerOutput emit, detach clearing, expiry-on-open) have no test
   pins. Gate's path to green: brokered app-smoke re-run at 8ff33c5, fresh-ticket optin-check.sh
   re-run at 8ff33c5, the three pins, evidence-bundle refresh.

**Host:** notebook; every seat artifact real-seat (eDP-1 3200x1800, uinput "Lumen Inject Mouse",
`LUMEN_SMOKE_SCALE=1`), every run.log line 1 carries `seat-lock: acquired … ticket=`.

**Review noise 10/10/0 + 1 preexisting** (raised/confirmed/refuted + preexisting — the cross-run
false-positive ledger, packet record): confirmed = the t_notice expiry trap (high), detach notice
retention, PointerOutput emit, truncated signal fields, the both-flags corner, the default-path
launch-failure log line, the unit-pin coverage gap, the §5.2 enumeration, plus the verification
record; preexisting = the unconditional `connected to {}; panel requested` startup line prints under
--no-panel (lx.shell.cppm:2686 at tip / :2636 at base abe7e54 — both greps mine) → TODO row below.
Refuted: none.

**Why:** the shell side of a D-Bus surface is small; the delivery risk concentrated in evidence
freshness — a fix round invalidates seat artifacts taken before it, and a single environmental WARN
row decides READY vs NOT_READY. Evidence must be regenerated at the tip or explicitly marked stale.

**How to apply:** before closing this task: re-run the opt-in check and app-smoke at 8ff33c5 with
fresh tickets, add the three test pins, refresh NOTES.md. Pass `--logs` an absolute path always.
When an app-smoke `run:` row fails on a memory-pressure WARN, demand a reproduction re-run before
calling it noise. Evidence/ paths are gitignored — cite them through the branch or a memory record.

Rule proposal: this is the second recorded app-smoke `run:`-row failure from a memory-pressure WARN
(2026-10-29 VM PSI; 2026-11-30 notebook harness-cgroup PSI) — when the FAIL's only cause matches
`compositor.memory: critical pressure`, the gate should mechanically require one brokered re-run on
the unchanged tree and classify by recurrence, never by mechanism argument.

Related: [[lumen-adr014-phase2a-shell-shared]] (the moved lx.shell.shared this builds on),
[[lumen-adr014-phase2a-regate-land]] (the base abe7e54), [[lumen-app-smoke-known-noise]] (the WARN
family), [[lumen-notebook-hw]], [[lumen-smoke-harness-broker-fixture]] (tickets), [[lumen-adr014-t5-completion-land]] (executed this list; PSI recurred → STOP).
