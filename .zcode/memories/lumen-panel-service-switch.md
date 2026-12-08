---
name: lumen-panel-service-switch
description: Settings switch [panel] enable (bool, default true, live) to stop lumen-panel cleanly and free its ~12 MiB RssAnon, and start it back up — ADR-014 4.2 addendum, merged into main as e9149b2 (2026-12-08, notebook iritur)
summary: Settings switch [panel] enable (default true, live) stops/starts lumen-panel cleanly (rc=0, 12.0 MiB RssAnon -> 0) via config push + Varlink Reload + sd-bus Start/StopUnit; merged e9149b2.
modules:
  - lx.config
  - lx.shell.panel
  - lumen-settings
topics:
  - panel
  - config
  - settings
  - systemd
  - memory
  - adr-014
type: project
---

# Panel service switch (`[panel] enable`) — landed 2026-12-08

Branch `zcode/task/panel-service-switch` (`4a0fd6b..dd39b33` on base `4218b3a`) merged into `main` as `e9149b2` and pushed over SSH (`git@github.com:dimmus/lumen.git`).

## Design & implementation

1. **Schema & config flow** (`modules/lx.config/schema.cppm`, `deploy/lumen/config.toml`):
   - Added `[panel] enable` (`bool`, default `true`, live, shell owner) as the first key of `panel_settings` (amending ADR-014 4.2's nine-key `[panel]` surface; `docs/adr/014-the-top-panel-as-its-own-process.md` updated).
   - Verified `compositor_impl::build_config_report` serializes the full raw accepted config bytes (`config_.accepted_text().bytes`) into the sealed memfd sent over `zlm_panel_v1.config`, so the key flows end-to-end with zero `lx.compositor` edits.
2. **Panel clean exit** (`modules/lx.shell.panel/app.cppm`):
   - `apply_config` handles `panel_enabled_ = c.panel.enable`. On `false`, it closes open popups (`calendar_`, `menu_`, `tooltip_`), destroys all strips, disarms `clock_fd_`, clears pending tick/workspace flags, logs `panel disabled by configuration; exiting`, and calls `loop_.quit(0)` (so systemd `Restart=on-failure` leaves it stopped and frees its memory).
   - At bind-time `enable = false` (delivered during `connect_to_display`), `run()` skips `ui_host_.start(...)`, skips strip creation and `hold_zones()`, and drains the already-queued exit `0`.
   - On live disable, `needs_tick()`, `strips_frame_due()`, `after_tick()`, `on_synced()`, `bus_source::prepare()`, and `bus_source::check()` gate on `panel_enabled_` (while `bus_source::poll_fd()` keeps returning `bus.fd()` while open so `remove_source` runs `EPOLL_CTL_DEL`), and `run()` removes all loop sources before teardown.
3. **Settings live toggle** (`executables/lumen-settings/{ipc.cppm,settings_ui.cppm,main.cpp}`):
   - Renders automatically in Appearance → Panel via the ADR-013 catalog.
   - `session::set_bool` writes through `lx.config:edit` first, then invokes `panel_service_fn_` only on `[panel] enable` and only after a successful write (`main.cpp` wires `settings::set_panel_service`; unit tests leave it null or install a recorder so ctest never stops the host user's panel).
   - `settings::set_panel_service` runs on the IPC thread (woken via `std::condition_variable`, never blocking UI): calls `io.lumen.Compositor.Reload` over Varlink first (closing the inotify debounce race on re-enable so the newly started panel reads `enable = true`, and pushing `enable = false` immediately on non-systemd sessions), then calls `org.freedesktop.systemd1.Manager.StartUnit`/`StopUnit("lumen-panel.service", "replace")` over sd-bus on the user bus (chosen over spawning `systemctl`: libsystemd is already linked, avoids fork/exec/PATH, matches `lx.session`/`lx.shell`).

## Evidence & measurements (notebook `iritur`, `i915`+`nouveau`)

- **Counterfactual pins** (all reverted → failed → re-applied → passed):
  - `test_panel_config`: 38/38 checks (revert schema key → 7/38 failed).
  - `test_panel_shell_link`: 12/12 tests — `config_reader::deliver` memfd EOF-offset report + `run_bounded` live transition (revert `apply_config` enable handling → 2/12 failed).
  - `test_settings_ui`: 17/17 tests — `settings_panel_enable_renders_writes_and_triggers_service_action` (revert `set_bool` hook → 1/17 failed).
- **Hygiene & tests**: `scripts/diff-hygiene.sh 4218b3a` clean (10 files, 8 C++ format-checked); `layer_graph` 333 files / 865 edges clean; `ctest -LE bench` 160/161 on both worktree and merged `main` (166 total registered; the sole failure is the pre-existing `known_red` `test_protocol_conformance` 7/242 session-lock cases, A/B-rebuilt and confirmed identical on clean base `4218b3a`).
- **Brokered seat evidence** (`evidence/2026-12-08-panel-service-switch/` in worktree):
  - `app-smoke --join-seat-session` (panel enabled, default): **VERDICT: PASS** (`175 PASS / 5 WARN / 0 FAIL`, `errors+warnings=0`, ticket `ticket-20261208230352-1275265-6371`).
  - Disabled-state probe (ticket `ticket-20261208231236-1298997-28529`):
    - Before disable: `panel_pid=1321123`, `RssAnon=12260 kB (11.97 MiB)`, `VmRSS=61276 kB`, strip mapped.
    - Live `enable = false`: compositor reloaded gen 2, logged `layer unmap surface=1 reason=destroyed` and `usable=0,0,3200x1800`; panel logged `panel disabled by configuration; exiting`, exited `rc=0`, PID gone → **`RssAnon=0 kB` (12,260 kB / 11.97 MiB freed)**.
    - Disabled bind (persistence): fresh `lumen-panel` created 0 strips, exited `rc=0`.
    - Restore `enable = true`: compositor reloaded gen 3, restarted `lumen-panel` (`pid=1321195`), strip drew, `RssAnon=12308 kB (12.02 MiB)`.

## Traps to remember

- **Re-enable debounce race**: writing `enable = true` to `config.toml` and immediately calling `StartUnit` races with the compositor's inotify debounce timer; calling Varlink `io.lumen.Compositor.Reload` synchronously before `StartUnit` guarantees the compositor's accepted bytes hold `enable = true` when the panel binds.
- **Unit tests vs live systemd**: `test_settings_ui` toggles the first boolean in Appearance (now `[panel] enable`) with `session{true}`; keeping `panel_service_fn_` null unless wired in `main.cpp` prevents ctest from stopping the host user's live `lumen-panel.service`.
- **`bus_source::poll_fd()` on remove**: keep `poll_fd()` returning `bus.fd()` while open (gate `prepare()` and `check()` on `panel_enabled_` instead) so `event_loop::remove_source` still executes `EPOLL_CTL_DEL`.
