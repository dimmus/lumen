# Lumen open work

Extracted 2026-11-02 from the archived agent memories (`.zcode/memories/`), the ADRs' own
status sections, and the working tree. The ADRs are authoritative for detail; keep this list
current when an item closes.

## Now

- [ ] **The gamma delivery trunk's lx.drm gamma commit path lands without its doc rows —
  ADR-007 Part 7 + protocols/README + manifest updates ride the wire-layer unit and must
  not be forgotten** (found 2026-12-22 in the review of `zcode/task/gamma-delivery-trunk`;
  low; source: the trunk review, merge commit `e10833b`): the trunk (merge `e10833b` —
  gamma-integrate `086fb85` re-merged onto main `092c2ff`) carries the gamma API extension
  (`atomic_commit_request::gamma_ramp`/`gamma_entries`, `modules/lx.drm/atomic.cppm:162`;
  public `kms_pipeline::gamma_size()`, `modules/lx.drm/lx.drm.cppm:1629`; the GAMMA_LUT
  blob hold and modeset re-apply, `lx.drm.cppm:1705-1736`) with its test
  (`tests/test_drm_gamma.cpp`) but no documentation — `git diff --stat 092c2ff..HEAD`
  touches only CMakeLists.txt, `modules/lx.drm/atomic.cppm`, `modules/lx.drm/lx.drm.cppm`
  and `tests/test_drm_gamma.cpp`; ADR-007 stands at Parts 1–6 (no Part 7 section) and
  `protocols/README.md` has no gamma row. This is the plan's deliberate deferral — the
  merge commit: "Deliberately NOT pushed: the trunk lands only together with the
  zwlr_gamma_control_manager_v1 wire layer, ADR-007 Part 7 + protocols/README + manifest
  updates, and brokered seat evidence (lumen-probe gamma client), as one gated delivery"
  — acceptable only while the trunk is unpushed/unmerged. Fix shape (AGENTS.md §9, owed
  by the wire-layer unit of this same delivery): that unit adds ADR-007 Part 7 (the
  gamma-control protocol and the compositor's gamma commit path), the protocols/README
  row and whatever manifest update the wire layer needs in the same change, and the
  trunk merges/pushes only with those rows present. Note: `protocols/manifest.toml`
  already registers the wire protocol itself
  (`wlr-gamma-control-unstable-v1` → `lx.wayland.protocols.gamma_control`, pre-existing
  at base `092c2ff`, manifest.toml:352-357) — the unit verifies whether the manifest
  still needs a change rather than re-adding the row.
- [ ] **ADR 004's six `compositor_impl` line pins each open one line above the code they cite — the
  cppm consolidation repaired the path token but not the +1 the rename's added import line caused**
  (found 2026-12-29 in review of `zcode/task/cppm-compositor-consolidation`, fix round of tip
  `9baba66`; low): `docs/adr/004-architecture-evaluation.md` :145, :187, :203, :226, :233, :245 read
  `compositor_impl.cppm:656/690/654/702/337/385` and link `#L` the same numbers, but the rename's one
  added line (`import lx.compositor;`, `compositor_impl.cppm:42`) moved every later line +1, so base
  line 656 (`/// Render. The resume procedure (A.5) of one pipeline for generation `gen`.`) is
  `compositor_impl.cppm:657`, and likewise 690→691, 654→655, 702→703, 337→338, 385→386. Left as it
  is because the task card rules "the `#L` anchors are the ADR's dated pins" (9baba66's message says
  so) — the one place where that rule and a working link disagree: the visible text now names the
  `.cppm` with the `.cpp`'s number. Fix shape (owner's call, six numbers): shift both the visible
  text and the anchor by +1, as `docs/invariants.md:30` and the ten
  `tests/test_memory_pressure_cascade.cpp` pins were shifted in the same commit; or keep the numbers
  as dated pins and restore the visible text to `compositor_impl.cpp:NNN`.
- [ ] **The `event_loop` destructor's owner-matched swap-fill has no pin — dropping its `owners`
  column swap leaves the suite green** (found 2026-12-18 in review of
  `zcode/task/remove-source-owner-match`, merge `bae64fb`, whose pin
  `a_live_loop_cannot_remove_another_live_loops_source` covers `remove_source` only; low):
  `~event_loop` frees this loop's slots by moving the table's last entry into each
  (`modules/lx.runtime/lx.runtime.cppm:375-383`: `sources[i] = sources[--source_count]`, then
  `owners[i] = owners[source_count]`). Without the second line a moved entry keeps the departed
  loop's owner beside a live source, so the survivor's owner-matched `remove_source` (`:590`, since
  `1c20f0f`) can no longer remove that source, and the survivor's own destructor cannot free it
  either — the slot is taken for the process's life. Fix shape: one test — two live loops each
  owning a source, the survivor's added second; destroy the first, then remove the survivor's source
  through the survivor and check the table is empty again; record the red/green pair with the swap
  line removed.
- [x] **`tests/test_event_loop.cpp`'s header comment claims "No test here runs a loop" — three tests
  call `run()`** (found 2026-12-18 in review of `zcode/task/remove-source-owner-match`; low): the
  comment (`tests/test_event_loop.cpp:122-124 at main 8bac724`) justifies itself with it — "a leaked
  slot's source is often already destroyed ..., which `run()` would dispatch through" — while
  `:211`, `:334` and `:348` run loops whose sources outlive them. Fix shape: reword it to its true
  scope (the add/remove/destroy bookkeeping tests do not run a loop) in the next touch of the file;
  the pin row above is a natural carrier.
  **Closed 2026-12-28** — the comment now states its true scope (bookkeeping tests don't run a
  loop; the three deadline tests do and are exactly where a leaked slot would dispatch).
- [ ] **`lumen-panel.service` ends `failed` when the compositor stops first at logout — the panel's
  exit 1 on a lost connection is a restart signal, read as a failure when nothing restarts it**
  (observed 2026-12-18 on the notebook's split-VT session while freeing the seat for the TODO rows:
  after `systemctl --user stop lumen-compositor.service` the panel unit's result was `exit-code`;
  low; no memory record): the unit (`deploy/systemd/lumen-panel.service.in`) is
  `PartOf=graphical-session.target`, `After=lumen-compositor.service`, `Restart=on-failure`; the
  binary exits 1 when the connection goes away so the unit restarts it
  (`executables/lumen-panel/main.cpp:22-24`), and under a stopping session target systemd does not —
  but `systemctl --user --failed` lists it after every logout. Fix shape (owner's call):
  `PartOf=`/`BindsTo=lumen-compositor.service` so the panel stops cleanly before the compositor, or
  a clean exit when the compositor's socket goes away under a stopping session; check
  `lumen-shell.service` (the same exit-1 contract, docs/subsystems/shell-state-sync.md:467) for the
  same result.
- [ ] **`scripts/uinput-mouse.py`'s by-name fallback compares the untruncated `--name` with the
  79-byte registered name, and a non-UTF-8 device name raises `UnicodeDecodeError` through it**
  (found 2026-12-18 in review of `zcode/task/uinput-mouse-sysname-ioctl`, merge `4095f35`; low — the
  fallback runs only when `UI_GET_SYSNAME` fails): `main` registers `args.name.encode()[:79]`
  (`scripts/uinput-mouse.py:145`) but passes the untruncated `args.name` on (`:157`) into
  `_events_by_name` (`:82-93`), so a name over 79 bytes never matches the device it created and the
  script exits "its node did not appear"; the fallback reads `/sys/class/input/*/name` in text mode
  (`:87`) and `_sysname` decodes with a bare `.decode()` (`:69`), so one non-UTF-8 name on the host
  aborts the resolve — `except OSError` does not catch it. Fix shape: compare the same truncated
  bytes and decode with an explicit `errors=`, with a row in tests/smoke_harness.sh.
- [x] **`.zcode/skills/lumen-testing/references/script-catalog.md` says `uinput-mouse.py` creates
  "REL_WHEEL only, not REL_X/Y" — the script sets REL_X, REL_Y and REL_WHEEL** (found 2026-12-18 in
  review of `zcode/task/uinput-mouse-sysname-ioctl`; low; a knowledge skill is under eval,
  `.zcode/evals/`): `scripts/uinput-mouse.py:139-141` sets all three REL bits (the X/Y pair so
  libinput gives the device an acceleration config, per the comment above it). Fix shape: reword the
  catalog row to the real bit set while keeping the warning that is still true (an ABS device is not
  the `rel` injection path — verify that against scripts/inject-input.py before keeping it), then
  re-run the `lumen-testing` eval.
  **Closed 2026-12-28** — the catalog claim was corrected in the harness
  hygiene pass (`c80cf08`): uinput-mouse.py creates ABS_X/Y, buttons and
  REL_X/REL_Y/REL_WHEEL on one node; REL motion was never missing.
- [ ] **Nine `sd_bus_call_method_async` calls in `modules/lx.shell.panel/tray_bus.cpp` still inherit
  the bus default method timeout (25 s)** (found 2026-12-19 in review of
  `zcode/task/tray-event-bounded-timeout`, merge `4f256e4`; low): that row made only the dbusmenu
  `Event` no-reply; the remaining calls — `:720`, `:791`, `:796`, `:810`, `:813`, `:825`, `:835`,
  `:873`, `:933` at main `4f256e4` — pass no timeout because the convenience wrapper has none, so a
  stalled host, watcher or menu item parks its slot for 25 s. Fix shape: a bounded timeout per call
  class through `sd_bus_call_async` (it takes an explicit `usec_t`) or the bus-wide
  `sd_bus_set_method_call_timeout` set once where the bus opens — the same seam as the closed Event
  row.
- [ ] **Three `timerfd_settime` arms outside the panel are still unchecked `(void)` casts** (found
  2026-12-19 in review of `zcode/task/panel-timerfd-arm-check`, `4cd461c`, which checked the panel's
  two; low): `modules/lx.runtime/lx.runtime.cppm:411` (the loop's timer),
  `modules/lx.shell/lx.shell.cppm:1409` and `modules/lx.ui.host/context.cpp:78` (a `.cpp`). The
  panel's own clock disarm (`modules/lx.shell.panel/app.cppm:1351`) is a deliberate `(void)` disarm
  and not one of them. Fix shape: check each return and log once at its boundary as the panel row
  does; the runtime site sits on the loop's tick path, so the failure log must stay off the success
  path.
- [ ] **The saved `lumen-gated-change` workflow carries neither the owner-approved
  `test_protocol_conformance` tolerance nor the notebook smoke environment — every row of the
  2026-12-18 TODO round ran from a patched per-row draft instead** (observed 2026-12-18/19 across
  that round's gated runs; low; harness): with a live seat session the saved workflow's baseline
  red-aborts on the known session-lock flake (7 cases; the tolerance was approved by the owner
  2026-12-08), and its two `--join-seat-session` smokes pass no `LUMEN_SMOKE_SCALE=1`, which on the
  notebook's scale-2 eDP puts every injection at half the logical coordinates. Fix shape: fold both
  into `.zcode/workflows/lumen-gated-change.dwf.ts` once (the generator that patched the drafts
  lived under /tmp and is gone), then re-run the `lumen-gated-change` eval.
- [ ] **`docs/api/README.md`'s `module -> partitions` list is stale for most of its modules** (found
  2026-12-19 while closing the link-depth row in the docs-only pass
  `zcode/task/doc-drift-family-pass`; low): the code block at `docs/api/README.md:237-261` is not
  derived from the tree — `lx.compositor` is listed as surface, popup, cursor, output, toplevel, wm,
  ... with "internal (not exported): wire", while `modules/lx.compositor/` holds 47 partitions
  (among them surface_manager, window_manager, keybindings, session_lock, tiling, an exported
  `wire`), and `lx.ui` names a `theme.compile` the tree spells `theme_compile`; only the `lx.shell`
  entry was corrected in that pass. Fix shape: one mechanical pass — re-derive every entry from
  `ls modules/<module>/*.cppm`, keeping the entry order — in the same change that next touches the
  file, or on its own.
  **Narrowed 2026-12-28** (the doc-drift merge `6c93d05` landed the link depths, removed the dead
  `lx.shell/shm_canvas` module row and corrected the `lx.shell` block; the `lx.ui` claim is false —
  the partition really is `theme.compile` per `theme_compile.cppm:8`, and "internal (not exported):
  wire" is now true per `wire.cppm:14`): what remains is the `lx.compositor` entry — it lists ~32
  partitions vs the tree's 44 (missing keybindings, session_lock, session_state, tiling,
  window_animation, window_rules, display_power, idle, presentation_feedback, protocols,
  protocol_managers, among others).
- [ ] **`arm_clock_timer` writes a zero `it_value` when `now` lands exactly on a wall boundary,
  which disarms the clock's timerfd despite the non-zero `it_interval` — a silent clock stop the arm
  check cannot see** (found 2026-12-19 in review of `zcode/task/panel-timerfd-arm-check`, `4cd461c`;
  pre-existing — that fix touched only the settime call; low — about one arm in a billion on a
  fine-grained clock): `modules/lx.shell.panel/app.cppm:2281-2287` computes
  `delta = boundary > now ? boundary - now : 0`, and `clock_next_boundary`
  (`modules/lx.shell.panel/clock.cppm:202-206`) returns `realtime_ns` itself when the remainder is
  0, so `it_value` becomes {0, 0}: a timerfd armed that way is stopped and never fires,
  `timerfd_settime` returns 0, `on_clock_tick` (`app.cppm:2268-2275`) never re-arms, and the clock
  stands still until the next config apply (`:1384`) or a restart (`:2316`). Probe on this host
  (kernel 7.3.7-arch1-1): `it_value` {0,0} + `it_interval` {60,0} — `settime rc=0`,
  `gettime it_value=0`, `poll(1500 ms)=0`; with `tv_nsec=1` it fires at once. Fix shape: the in-tree
  precedent at `modules/lx.shell/lx.shell.cppm:1406-1407`
  (`if (its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0) its.it_value.tv_nsec = 1;`) plus a
  pin that arms exactly on a boundary.
- [ ] **The shell bridge's `zlm_shell_v1.config` listener bound has no edge pin — only the normal
  small-config path is driven** (found 2026-12-19 in review of
  `zcode/task/config-size-bound-from-lx-config`, `2f6c140`; pre-existing — the bridge's bound never
  had one; low): `modules/lx.shell/bridge.cppm:317` reads the memfd only when
  `size <= lx::config::k_max_config_report_bytes`, and hands on an empty configuration (the
  defaults) otherwise. `tests/test_shell_bridge.cpp` drives the listener end to end on the normal
  path — its v7 block (`:757-814`: `set_config_handlers` at `:772`, asserted at `:799-801`) — but
  never with a report at or past the bound, so a `<` for the `<=`, or a smaller constant there,
  fails nothing. The commit message of `2f6c140` says the listener's use of the constant is
  "compile-verified only" — that is wrong (the review corrected it): the normal path is
  runtime-verified by the suite, the edge is not. Fix shape: in that v7 block, which already writes
  a config file the compositor hands over, a case at the edge — the largest legitimate report is
  handed on whole, one byte past it arrives empty.
- [ ] **`docs/subsystems/errors-and-logging.md` never mentions 27 of the 106 log categories the tree
  compiles, and ten more have no table row** (found 2026-12-19 by a lead audit, after the
  `add_source` review noted `runtime.psi` and `scene.container` missing from the category table; low
  — the doc makes no completeness claim, but it is "the contract future greps are written from"): at
  main `8bac724` a regex audit of every `category log_…{"…"}` definition under modules/ and
  executables/ finds 84 table rows; absent from the whole file are `compositor.foreign_toplevel`,
  `compositor.panel`, `compositor.tile`, `panel.calendar`, `panel.link`, `panel.strip`,
  `panel.toplevels`, `panel.tray`, `panel.wire` (this pass registers the `panel*` rows),
  `app.clipboard`, `settings.ipc`, `shell.dbus`, `portal.settings`, `runtime.psi`,
  `scene.container`, `ui.host`, `ui.host.input`, `ui.host.surface`, `ui_demo`, `dm.kms`, `lumen.dm`
  and `wayland.client.{data,dmabuf,layer,seat,surface,xdg}`; named in the text but without a row:
  `app`, `compositor.bell`, `compositor.foreign`, `compositor.icon`, `compositor.inhibit`,
  `compositor.input`, `panel`, `settings`, `shell.icon`, `wayland.client`. **Refreshed
  2026-12-28** — `6c93d05` registered the `panel*` rows (`panel`, `panel.wire/strip/link/
  toplevels/tray/calendar`): still absent are **25 of 107** — `compositor.panel`,
  `compositor.foreign_toplevel`, `compositor.tile`, `app`, `app.clipboard`, `settings`,
  `settings.ipc`, `shell.dbus`, `portal.settings`, `runtime.psi`, `scene.container`,
  `ui.host{,.input,.surface}`, `ui_demo`, `dm.kms`, `lumen.dm`, `video` (new since the video
  campaign), `wayland.client.{data,dmabuf,layer,seat,surface,xdg}`. Fix shape: one docs-only
  pass — a table row per category, derived from its own log calls (level and text verbatim) — and,
  if the owner wants the table kept honest, a check in the spirit of `layer_graph` that diffs the
  category definitions against the table.
- [ ] **`zwp_tablet_seat_v2.destroy` destroys every tablet, pad, group, ring, strip and tool object
  the seat announced — an XML-conformant client that destroys only the seat and binds again is
  disconnected** (found 2026-12-19 while pinning `zcode/task/tablet-v2-discriminating-tests`,
  `6d34f25`; pre-existing on main since `579c265`; medium): the XML says "Objects created from this
  object are unaffected and should be destroyed separately"
  (`protocols/upstream/unstable/tablet/tablet-unstable-v2.xml:144-149`), but the seat's destroy
  handler drains them — five `wl_resource_destroy` loops, for pad axes, pad groups, pads, tablets
  and tools (`modules/lx.compositor/wire_tablet.cpp:1142-1175`). wlroots' seat destroy frees its
  bookkeeping and leaves the child `wl_resource`s alive (`tablet_seat_client_v2_destroy` and the
  `destroy_tablet_*_v2` helpers, which unlink and null the user data). Reproduced on the unmodified
  product: the seat alone destroyed, its objects kept, then a re-bind — display error 22, "not a
  valid new object id (4278190085), message tablet_added(n)" (the freed ids are reused under the
  client's live proxies); the seat destroyed, then `zwp_tablet_v2.destroy` on a kept tablet — error
  22, "invalid object"; the control with the proxies dropped first re-binds cleanly. Fix shape: on
  seat destroy, unlink and free the per-seat bookkeeping and leave the objects' resources alive, as
  wlroots does — each later destroy is the client's to send; pin it with the two scenarios above.
- [ ] **A re-bound tablet seat streams the in-progress stroke's batches on the recreated tool object
  with no `proximity_in` ahead of them — the tool's latch outlives the tool object** (found
  2026-12-19 in review of `zcode/task/tablet-v2-discriminating-tests`; pre-existing; low): the latch
  (`tool_state`'s `in_proximity` / `client` / `surface`,
  `modules/lx.compositor/wire_tablet.cpp:147-149`) is cleared only by `proximity_end` (`:697-704`)
  and `tablet_client_destroyed` (`:1210-1219`); the tool object's own destructor (`:448-460`) and
  the seat's drain (`:1170-1174`) leave it, and the axis branch delivers on it (`:801-832`). So
  after the client destroys the seat's objects and binds again mid-proximity, motion, pressure, up
  and `proximity_out` follow the tool's description with no `proximity_in` — the suite's
  `rebind_case` shows it in its detail string and pins only the announcements
  (`tests/test_tablet_protocols.cpp:1645-1647`). wlroots clears `current_client` at seat-client
  destroy and stays silent until the next hardware proximity-in. Fix shape: clear the latch when the
  tool's object goes (its destructor and the seat's drain), so the next batch waits for a fresh
  proximity — or decide the replay is wanted and pin it; either way it closes the residual the
  ticked row left.
- [ ] **Two tablet seats on one client: every seat gets each batch — the declared multi-seat edge
  contradicts wlroots, which serves one tool and one pad object per client** (found 2026-12-10 at
  the compositor-tablet-wire gate; left as a residual 2026-12-19 by
  `zcode/task/tablet-v2-discriminating-tests`, `6d34f25`; low): the closed row's own "pin the
  declared multi-seat edges ... or fix them to the wlroots shape" ends half-way — `second_seat_case`
  asserts only what holds under both shapes. wlroots 0.19 keeps `tool->current_client` and
  `pad->current_client` (`wlr_tablet_v2_tool.c`, `wlr_tablet_v2_pad.c`): one tool and one pad object
  per client, whichever seat announced the device. Lumen sends every batch to each of the client's
  seats. Fix shape (owner's call — a wire-behaviour decision): keep that and pin it as the declared
  edge, or move to wlroots' single-object shape; say which in the closing sentence.
- [ ] **VA-API video decode: fixed for lumen-video, still broken host-wide for mpv/ffmpeg**
  (found 2026-12-24 while measuring lumen-video's footprint on the seat; evidence
  `/tmp/lumen-video-mem/`, `.zcode/memories/lumen-video-software-decode-memory.md`):
  mpv's render API and libva both open the **first** DRM render node (mpv's
  `--vaapi-device` default `/dev/dri/renderD128`; libva's `drmGetDevices2` order), and
  on this host that is the **discrete card** (nouveau, DRM index 0), whose VA driver
  (Mesa 26.3.3) exposes no decode profile → mpv's hwaccel init fails ("h264: No support
  for codec h264 profile 100") → every player decodes in software. On 2026-12-22 the
  same path worked (Mesa 26.3.2's nouveau VA driver still had VLD).
  **Lumen side: DONE** — lumen-video passes its own DRM node
  (`MPV_RENDER_PARAM_DRM_DISPLAY_V2.render_fd` = the compositor's device, from the
  dmabuf feedback), which gives the VAAPI interop and zero-copy `vaapi`:
  CPU 126% → ~13%, private memory 85-91 → 71-72 MB, dropped frames 455 → 5.
  **Host side: open** — standalone mpv and ffmpeg still take the first node; the fix
  is the DRM index order (i915 must register before nouveau at boot, or nouveau not at
  all), which needs a reboot. `intel-media-driver` 26.3.5-1 is installed and works
  (H.264 High VLD); the i915 video engine hung once on 2026-12-24 18:57
  (`GPU HANG: ecode 8:1:8fd8ffff, in vo`, two context resets, fence expiration).

- [ ] **Compositor output wedges under a video workload after `window.fullscreen-toggle` —
  missed-page-flip cascade, frozen framebuffer** (found 2026-12-22 in `zcode/task/video-bench-compare`,
  evidence `scripts/video-compare/evidence/2026-12-22-video-bench-compare/notes/compositor-wedge/`,
  `notes/grab-protocol/NOTE.md`, `diag-grab/`, and the ghosted grabs committed in df14907):
  on the installed 0.3.0 compositor (pid 509228, vulkan composite, up 6h28m), after the bench's
  fullscreen-toggle + video-client churn the health report goes `eDP-1 critical — 41103 missed
  presents, 116 of the last 128 flips missed` and wlr-screencopy captures a stale corrupted
  framebuffer (stacked ghost title bars, byte-identical grabs across minutes) while clients
  keep rendering normally (lumen-video logged 7198 swaps; /proc stats clean). Client-initiated
  fullscreen transitions grab black too; only pre-wedge grabs carry video. A compositor restart
  recovers it (NOT exercised — the owner's active session, owner decision pending). Repro
  sketch: play a 1080p60 video, toggle `lumen-ctl action window.fullscreen-toggle` twice,
  grab with grim; verify against `lumen-ctl health` presentation counters. Display-path class
  ⇒ fix in the compositor's present/presentation path; re-gate with the video-compare harness
  grabs + health counters on a recovered seat.
  **2026-12-30 update:** T1 (`zcode/task/flip-wedge-reproduce-bisect`) did NOT reproduce
  it — 0 stalls in 48 brokered staged sessions (6 video + 6 novideo at each of fb3f668,
  b324b60, 2e2bf81) plus 12 owner-approved exploratory sessions at fb3f668, so no bisect
  ran (the card's acceptance-4 stop branch; upper bound 22 %/leg). The oracle's staging
  lacks this row's recorded conditions (dm session, hours of uptime, 1080p60 hardware
  decode, `lumen-ctl action window.fullscreen-toggle` churn, human at the keyboard) — a
  rerun must name a new condition first. The evidence set's one unexplained present
  stall: `no present in 250ms` ×2 in an invalidated pointer run (BISECT-REPORT §4). A
  `critical` health report alone is steady-state pacing, not wedge evidence (row below).
  Next: T2 static analysis of the deferred/flip state machine; a live freeze is captured
  by one command (`freeze-capture.sh`, validated). Sources:
  `scripts/video-compare/evidence/2026-12-29-flip-wedge-bisect/BISECT-REPORT.md`,
  `.zcode/memories/lumen-flip-wedge-bisect.md`.
- [ ] **The health report is `critical` on every healthy session — 83.6 % of presents
  land ≥ half a period past their aim** (found 2026-12-29 in
  `zcode/task/flip-wedge-reproduce-bisect`; medium — a measured performance question, not
  a stall; source: `scripts/video-compare/evidence/2026-12-29-flip-wedge-bisect/BISECT-REPORT.md`
  §5): all 36 endpoint sessions end `eDP-1 critical … N presented, M missed (K of the
  last 128)` with K = 109–128 — pooled 8175/9779 presents missed; "missed" = landed ≥½
  period past its aim (`compositor_impl.cppm:6718-6735`); the deferred/content profile is
  identical at the pre-upgrade control b324b60, so this is steady-state pacing under a
  5 Hz client on i915/BDW, not a change-induced regression. Consequence: a `critical`
  health pull is NOT stall evidence by itself — the 2026-12-22 wedge row's "41103 missed
  presents" reading carries this caveat (that report's screencopy ghosting stays a
  separate, unexplained observation). Fix shape: measure first why five of six presents
  miss their aim (aim computation vs completion timestamping at
  `compositor_impl.cppm:6718-6735`) before touching pacing; §1.2 bars regressions — A/B
  evidence required.
- [ ] **`scripts/inject-devices.sh` degrades to a FAIL-verdict smoke instead of refusing
  when the uinput holder is missing — the fail-closed preflight proposed 2026-12-05 is
  still unlanded (strike 6)** (found again 2026-12-29/30 in
  `zcode/task/flip-wedge-reproduce-bisect`'s own seat round; medium — invalid evidence
  masquerading as red; source: `.zcode/memories/lumen-flip-wedge-bisect-closeout.md`):
  drag-smoke (10 FAIL / 1 PASS) and app-smoke (92 PASS / 8 WARN / 81 FAIL vs the
  documented 177/0/0) ran on the notebook with no holder running —
  `inject-devices.sh:86/:96` fell back to the dev-VM node numbers (event2 = the Power
  Button, event3 = the AT keyboard) and every absolute pointer write failed EINVAL
  (13 + 283 lines `has no absolute axis 0`); the app-smoke NOTE even blamed "an older
  uinput-mouse.py" for event3's missing REL axes while event3 is the real keyboard.
  Prior strikes of the class: 2026-11-16, 2026-11-18 ×2, 2026-12-05 (the NOTE-detected
  twist), strike 5 2026-12-09, 2026-12-22. Fix shape: the standing proposal — preflight
  fails closed (non-zero exit, no seat work, no ticket burned) when a bound node lacks
  the axes/bits its role needs (REL_X/REL_Y on the relative node, KEY bits on the
  keyboard) or an explicit LUMEN_INJECT_* override names a node that no longer matches
  its class; a printed NOTE has cost at least one brokered round per occurrence.
- [ ] **`tests/test_kms_vkms.cpp` exits 0 with `flipped=0` whenever the first commit
  succeeds — it could never catch a dropped flip completion, and on this host it and
  `test_kms_device` exercise nothing at all** (found 2026-12-30 in
  `zcode/task/flip-wedge-root-cause-fix`'s review as a preexisting gap; low — a seam-test
  blind spot, not a product bug; source: the review of
  `scripts/video-compare/evidence/2026-12-29-flip-wedge-fix/REPORT.md`): the EBUSY round at
  `test_kms_vkms.cpp:185` expects no flip and the ok-path at :196/:206 prints
  `vkms atomic path ok (flipped=0)` — a dropped completion would look green. VKMS is not
  loadable here (`modinfo vkms` → no such module; card0 nouveau without atomic, card2
  i915), so both tests soft-skip (`kms_device::open unavailable: domain=5`) — which is why
  no existing ctest saw the flip-pending hole `test_flip_completion` (on the unmerged
  `zcode/task/flip-wedge-root-cause-fix` branch) now covers hermetically.
  `docs/invariants.md:42` still names `test_kms_device`/`test_crtc_alloc` as the
  atomic-commit coverage. Fix shape: assert the in-flight flip's completion in
  `test_kms_vkms.cpp` (flipped must land after the EBUSY round), keep
  `test_flip_completion` as the committed coverage once its branch lands, and update the
  invariants row.
- [x] **NV12/YCbCr dmabuf import for zero-copy video — the phase-0 video probe's NO-GO
  root cause** — **Landed 2026-12-22** in `zcode/task/t2-nv12-dmabuf-import` (base
  cc67084, commits 87c2cdb/3cdf088/a7892d5/675e8af, evidence
  `evidence/2026-12-22-t2-nv12-dmabuf-import/`): lx.gfx imports NV12 as
  `VK_FORMAT_G8_B8R8_2PLANE_420_UNORM` via `VK_EXT_image_drm_format_modifier`
  (`not_implemented` without it; per-plane views R8/R8G8, descriptor binding 1,
  full-range BT.601 conversion in composite.frag's `k_ycbcr` pipelines — shader-side
  conversion, not samplerYcbcrConversion: wlroots' Vulkan renderer has no YUV support
  yet, issue #3313, so no reference shape exists); `dmabuf_importer::import_formats()`
  enumerates the driver's per-format DRM modifier properties and wire_dmabuf derives
  the v1-v5 advertisement from it (fallback = the old RGB32-linear pair on headless/GL
  hosts). Proven on the seat: worktree compositor, bench ticket
  ticket-20261222212927-1212633-26295 — mpv `--vo=dmabuf-wayland` H.264 went exit-2 →
  PLAYED with `hwdec-current=vaapi` (zero-copy; mpv matched NV12 X-tiled
  0x0100000000000002 straight from the derived table). The card's expectation that the
  HEVC dmabuf cell would still fail was wrong in the letter: it also plays now, but
  `hwdec-current=no` — software decode (i965 has no HEVC), mpv uploads into its own
  NV12 buffers, NOT zero-copy: the by-nature limitation stands. bench_ab: 5
  interleaved + reversal hasvk vulkan rounds, no surviving regression (S3/layout
  +11%→+2% decayed across rounds; sub-µs movers under ABS_FLOOR). Gate: ctest 170/171
  (known_red test_protocol_conformance only), test_dmabuf_nv12 7/7 incl. under
  validation; build proven with Vulkan compiled out
  (CMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON). Original finding text (found 2026-12-22 in
  `zcode/task/video-egl-probe` attempt 3, ticket
  `ticket-20261222070118-480946-14621`, evidence `scripts/video-probe/evidence/2026-12-22-video-egl-probe-attempt3-rootcause/`):
  mpv `--vo=dmabuf-wayland` fails at VO init on lumen-compositor because the dmabuf
  feedback advertises only what the renderer can import — `wire_dmabuf.cpp:170-173`
  (`k_dmabuf_formats`: AR24/XR24 @ modifier 0 linear) — while vaapi NV12 surfaces carry
  INTEL X-tiled `0x0100000000000002`; mpv binds `zwp_linux_dmabuf_v1` v5 and receives the
  feedback fine (the wire is complete; wl_drm is NOT needed — Mesa and mpv both bind the
  standard global). The real gap is import capability: `lx.gfx/dmabuf_import.cppm:129-139`
  maps only ARGB/XRGB/RGBA8888 fourccs (NV12 → `VK_FORMAT_UNDEFINED` → "unsupported dmabuf
  format") and nothing samples YCbCr. Fix plan: lx.gfx — import NV12 as
  `VK_FORMAT_G8_B8R8_2PLANE_420_UNORM` via `VK_EXT_image_drm_format_modifier` (multi-plane
  explicit layouts already plumbed), YCbCr conversion in the composite shaders;
  wire_dmabuf — derive the advertised format/modifier table from the renderer's import set
  instead of the hardcoded pair. Render-path class ⇒ bench_ab required; pairs with future
  direct-scanout work. Note: software-decoded content cannot use this path by nature (HEVC
  on Broadwell decodes in software; mpv's dmabuf VO has no path for it — hwupload→drm_prime
  failed) — hwdec surfaces only. Re-gate: re-run `scripts/video-probe/run-probe.sh` under a
  bench ticket and expect the dmabuf baseline to go 2/2.
- [ ] **test_panel_buildui_hover_repro and test_render_scale fail when the full ctest suite
  runs under concurrent tooling load** (found 2026-12-18 in the refresh-and-regate-unit gate:
  its full-suite capture ran alongside its own clang-format/classify tooling, 199.33s wall vs
  113.72s uncontended, and both tests failed; each passed in isolation (5.45s / 0.52s) and in
  the clean rerun — load-sensitive, not a defect of that tree. The registered load-flake family
  held only test_protocol_conformance's session-lock rows before this; a gate running the suite
  next to other work manufactures new-red families outside the tolerated one. Landing re-gates:
  run the suite on a quiet host and re-run any non-known-red failure in isolation before
  counting it. Source: `.zcode/memories/lumen-refresh-and-regate-unit.md`).
  **Recurred 2026-12-22** in the gamma-integrate gate (worktree `../lumen-wt/gamma-integrate`,
  no concurrent tooling): full-suite run 1 failed test_panel_buildui_hover_repro (test #127);
  it passed standalone in that tree, in the base tree, at base under load, and in full-suite
  run 2 — plain parallel ctest load suffices. Source: `.zcode/memories/lumen-gamma-integrate.md`.
- [x] **Restart the owner's desktop compositor — `lumen-compositor.service` was stopped
  2026-12-18 22:10:27 to free the seat for the refresh-and-regate-unit brokered bench/smokes
  and left inactive (dead)** (still down 2026-12-19, `systemctl --user is-active`; the seat
  broker's preflight refuses tickets while a compositor runs, so brokered seat rounds on this
  notebook require stopping the desktop — the restore step has now been dropped twice: the
  injection-rig strike and this service strike. Owner environment action, not a code task;
  restarting restores the pre-task state since the unit auto-starts at boot. Source:
  `.zcode/memories/lumen-refresh-and-regate-unit.md`).
  **Closed 2026-12-28** — `systemctl --user is-active lumen-compositor.service` reports
  active: the desktop is back (the unit auto-starts at boot; nothing to do).
- [ ] **The Vulkan single-pass identity composite gated `NEEDS_REDESIGN` at `d777315` — needs an
  owner decision, not a second implementation round** (found 2026-12-08 with
  `t3-vk-single-pass-identity`, branch `zcode/task/t3-vk-single-pass-identity`, base `483759f`,
  tip `d777315`, unmerged/unpushed, `t4` skips; source: `.zcode/memories/lumen-t3-vk-single-pass-identity.md`):
  Unit 1 (`afc67a4`, `3f43583`, fix commits `4754c57`, `b668b88`, `55e080c`) is pixel-exact on
  hasvk (runtime 1×1 F16 RTZ probe `r_bits=0x3800` fail-closed), but fails two design-level
  bars: (1) hasvk `bench_composite` A/B (`evidence/2026-12-08-t3-vk-single-pass-identity/`)
  regressed GPU +33–37% (`composite, 2 targets same size` 3.333→4.443 ms +33.3% 5/5 worse;
  post-fix `probe-r1..r3.txt` 2-draw opaque 4.999–5.004 vs 3.655–3.667 ms +36.5%/+37%) because
  BDW GT2's 2.2 ms encode share is encode ALU + target write, not eDRAM intermediate traffic;
  (2) unconditional `ensure_single_pipeline()` on first `composite_frame()` before
  `single_pass_eligible()` (`vk_renderer.cppm:3976-3984`) inflated ctest runtime 4–27×
  (`test_dmabuf_composite` 1.38→30.34 s, `test_vk_capture` 0.25→6.68 s). Note:
  `.zcode/skills/lumen-decisions/SKILL.md:43` already rules out `_SRGB` views for blended draws
  (up to 4-level error vs FP16), so any future single-pass redesign is opaque-only under an
  owner-approved tolerance + lazy pipeline creation. Dropping Unit 1 means splitting Unit 2
  (`649b744` `find_texture` cache) cleanly and verifying it with a brokered (`seat-lock.sh`),
  quiet-CPU-held (4-byte PM-QoS + `performance` governor) interleaved A/B against `483759f`
  (draining `gpu.take` per iteration — `5813354` drained only 4/60 frames and had no base A/B).
  **Update 2026-12-08 — Unit 2 done, adjudicated DISCARD (sub-noise):** split onto
  `zcode/task/t3-unit2-find-texture` (base `bdc02bc`; `8f1fdaf` dedicated 192tex×512draw
  damage-limited bench row + `e2df6ce` = patch-id-identical 649b744): brokered 8+8+2-round
  interleaved hasvk A/B — lookup call −9.35% 6/8 OVERLAPPING (task spread 49.1%), reversal
  block −2.72% 2/3 with sign flips (+21.1%/+10.4%), GPU flat +0.12%, 7 vk hashes
  byte-identical → DISCARD per AGENTS.md §1.2; gate NOT_READY by design, branch +
  `evidence/2026-12-08-t3-unit2-find-texture/` delivered for owner confirmation, never
  merged/pushed (source: `.zcode/memories/lumen-t3-unit2-find-texture-discard.md`). The
  owner decision this row waits on now covers both units: Unit 1 redesign (opaque-only +
  lazy pipeline) and Unit 2 DISCARD confirmation.
- [x] **The phase-4 switchover inherits two fix-round stragglers: `scripts/monitor-smoke.sh`
  asserts the deleted "panel requested on output Virtual-N" line (its verdict row FAILs
  every run), and `policy_bridge::request_logout` has no caller left in the shell** (found
  2026-12-06 in the review/fix round of `zcode/task/phase4-strip-deletions` — the strip
  deletion `0929d92`; medium + low; both outside that change's unit gate: ADR-014's
  phase-4 row owns "move the smokes"):
  monitor-smoke.sh starts only `lumen-shell` and waits on `panel requested on output
  Virtual-1` (`scripts/monitor-smoke.sh:279`) and greps the same for Virtual-2 (:293,
  :305-306) — that line was the deleted `create_panel`'s `log_shell.info`; lumen-shell's
  startup line is now "connected to …; the top strip is lumen-panel's"
  (`modules/lx.shell/lx.shell.cppm:2102`), and the only "panel requested on output"
  logger left is the panel itself (`modules/lx.shell.panel/app.cppm:932`), which the
  script never launches (no `lumen-panel` reference in the script) — so the
  "add: lumen-shell puts a panel on it" row cannot pass and `wait_after` burns its 5 s
  timeout twice per run. Fix shape (the switchover's move-the-smokes): start
  `lumen-panel` beside `lumen-shell` in the script and pin the panel's "panel requested
  on output Virtual-N" line, re-baselining the affected row names. Second: the deleted
  session menu was `bridge_.request_logout()`'s last in-shell caller — grep over
  `modules/`, `executables/` and `tests/` finds only the definition
  (`modules/lx.shell/bridge.cppm:760-766`), the compositor-side wire entry points
  (`wire_panel.cpp:428` "panel", `wire_shell.cpp:345-348` "shell"), and the panel's own
  implementation — it survives the deletion per the ask's MUST-SURVIVE list, so sweep it
  (or re-wire it) at the switchover's dead-code pass. Two siblings of this finding were
  fixed outright in the same round: the invalid `lumen-shell --no-panel` instruction in
  `deploy/systemd/lumen-panel.service.in` (`244c510`) and the launcher warm-up's
  integer-scale trade-off, recorded at the prepare site (`modules/lx.shell/lx.shell.cppm:1383-1393`,
  `8ffa639`).
  **Closed 2026-12-07** on the service-flip branch (`zcode/task/phase4-service-flip-smokes-docs`,
  both fixes verified present at its tip `d6f4f09`): `monitor-smoke` starts `lumen-panel`
  itself (`PANEL_BIN`, `scripts/monitor-smoke.sh:97`) and its panel rows read
  `lumen-panel`'s log (`:284`, `:298` — "the strip is lumen-panel's own process now",
  `:281-282`); the dead `request_logout` shell-side API is swept (`f0f1c98` — grep over
  `modules/lx.shell/`, `executables/`, `tests/` finds no reference left; the
  compositor-side wire entry points remain per the MUST-SURVIVE list). The script's own
  VM run stays owed with the monitor-smoke row (ADR-014 phase-4 as-built; notebook leg
  exits 2 SKIP at its vmwgfx host gate).

- [x] **`lumen-panel`'s strip never repaints on hover — the opt-in strip's task cells give no
  hover feedback, failing ADR-014 phase 2's M2 (and blocking M3's measurement)** (found
  2026-12-04 by the M1–M5 A/B gates on the notebook, main `633ff6c`; high for the phase 2
  acceptance; source: `evidence/2026-12-04-panel-p2-m-gates/M-GATES.md` and the ADR-014
  Phase 2 as-built):
  the wire carries all 240 injected hover alternations to the panel's surface
  (`wl_pointer#28.motion(…, 240/464, 16)` — the two task cells' centers, parsed from the
  strip's own layout log), but no hover-driven commit ever happens (1/240 in every round;
  the in-shell default strip commits 240/240 at p50 ≈ 0.5 ms under the identical protocol).
  The panel-side state machine is correct on its face (`panel_strip::pointer_motion`,
  `modules/lx.shell.panel/items.cpp:556`, sets `dirty_` when `panel_hit`'s cell changes);
  the engine-side interaction callback never fires —
  `strip_cell_node::on_interaction_changed` (`items.cpp:100`) → `cell_notify` →
  `pointer_motion` is not invoked on hover transitions for these cells. A control click DOES
  redraw (the button path works, brokered ticket-20261204094601-1211794-29220).
  **Localized 2026-12-04** (t1-panel-hover-repro, commit 52dc2e1, memory
  `lumen-panel-hover-m2-stall`): the engine chain is exonerated —
  `tests/test_panel_hover_repro.cpp` runs the identical chain hermetically under the
  panel's own loop shape and it completes on every motion on cpu AND the `--vulkan` probe
  tier; the live wire (the panel's own capture) proves client dispatch ran and the
  frame-callback throttle is excluded (#43.done precedes the first motion). Surviving
  candidate: explicit-sync release starvation (`waiting_release_`, surface.cpp:626/699,
  wire-silent — `wl_buffer.release` is ignored under explicit sync, swapchain.cppm:368) —
  reachable only under the live compositor's syncobj global, which the in-process test
  compositor does not advertise. Fix shape: run `LUMEN_UI_BACKEND=cpu lumen-panel` on the
  live seat (probe A) — hover repainting on cpu pins the break to the explicit-sync
  release path (lx.compositor release-point signaling or lx.gfx's wait), not to lx.ui,
  lx.shell.panel or the frame loop; then fix at the layer the probe names. The repro's
  rows are the pin the fix must keep green.
  **Addendum 2026-12-04** (fix branch `zcode/task/panel-hover-tick-fix`, commit `d721a3d`,
  memory `lumen-panel-hover-m2-stall`): the localization above missed a second wire-silent
  leg in lx.shell.panel itself — pure hover dirtied the strip but woke no tick
  (`needs_tick()`, app.cppm:204-210, never reads `dirty_`; the tick source slept;
  `after_dispatch`, its only consumer, app.cppm:695/710 → items.cpp:1088-1108, never ran)
  → zero ticks, zero commits, zero client requests. Fixed: a `request_tick` sink on
  `panel_strip::sources` (items.cppm:131), poked at every `dirty_` transition;
  `poke_tick` (items.cpp:962-968) sets `tick_pending_` (app.cppm:83); pinned by
  `test_panel_item` `panel_strip_hover_pokes_tick`. The legs are complementary — the poke
  is necessary regardless; a stall persisting on the live seat after this change is the
  release-starvation candidate (probe A above), NOT this change having failed; its
  sufficiency is unproven until the probe runs.
  **Probe A ran 2026-12-04** (`evidence/2026-12-04-m2-probe-a/`, brokered ticket
  `ticket-20261204173721-1424700-11619`): with `LUMEN_UI_BACKEND=cpu` the hover was STILL
  dead (40/40 motions delivered, 0 commits) — the explicit-sync release-starvation
  candidate is REFUTED; combined with the code read (the tick setters at app.cppm
  :488/:571/:600/:619/:662/:738/:743/:969 never include the motion path) the stall is the
  missing tick wake, and the fix above is the complete correction. M2/M3 seat re-gate
  rides the fix's landing.
  **Re-gate 2026-12-05 — the tick wake was necessary but NOT sufficient; M2 still
  FAILS** (`evidence/2026-12-05-m2m3-regate/`, six brokered rounds at tree `b22a00a`,
  tickets archived per round in `<cfg>-r<n>/seat-lock.log`; an earlier round set's
  tickets were lost to a `tail -4` in the runner and that set is superseded):
  default 240/240 ×3 at p50 0.50–0.51 ms / p95 0.53 (no default-side regression; M3
  default 571–585 µs/frame reproduces the 577–589 baseline); opt-in 0/240, 1/240, 1/240
  — the single "hits" are the clock minute-tick repaint landing epoch-aligned inside a
  pass slot (epoch mod 60 ≈ 0), so the true hover-driven hit count is **0/240 in every
  round**; M3 opt-in unmeasurable (0–1 frames); M1/M4/M5 re-confirmed (M5 opt-in p50
  11.8–12.2 ms, default 14.4–14.6 ms; M4 all 0 except the known default-r2 shell=3
  swing). The interpretation rule above is **falsified and superseded**: the post-fix
  probe A (`evidence/2026-12-05-m2-probe-a-postfix/`, ticket
  `ticket-20261205123102-213311-18423`, quiet machine) removes the pre-fix confound —
  with the tick wake present and unit-pinned, the cpu tier (no explicit-sync release
  path at all) still delivered 39 motions → 0 commits, so release starvation cannot
  explain the stall on any tier. The press probe
  (`evidence/2026-12-05-m2-press-probe/`, ticket `ticket-20261205131708-246793-21650`)
  pins the layer: a full click at a cell's exact center yields **no cursor-shape
  change** (stays 1/arrow — `resolve_cursor` defaults to arrow when nothing is
  hovered, node.cppm:1707; the in-shell strip at the same coordinates yields 4/pointer),
  no `click idx=` line, no commit — while every motion reaches client dispatch and the
  strip paints those very cells (calibration matches the layout log to the pixel). The
  clock minute-tick completes the full tick → after_dispatch → repaint → commit →
  release cycle live, so the tick wake, dispatch, the release path and the frame
  machinery are all exonerated. **Surviving suspect: the live hover resolve against
  the reducer-built tree** — the paint walk and the hit walk disagree (nodes rebuilt
  at describe-time not being what the hit test walks, a live `node_flag::disabled` on
  the cells, or absolute-position bounds at hit time diverging from paint bounds,
  items.cpp:148-149). Fix shape: extend `tests/test_panel_hover_repro.cpp` to run the
  panel's real `build_ui`/reducer pipeline in-process (it currently attaches mirrored
  cells and skips the panel module — repro comments :32-42), or dump
  `pointer().hovered()`/resolve stats at press on the live seat; fix at the layer that
  names. Phase 4 stays blocked; phase 2 stays opt-in-only.

- [x] **`panel_strip::pointer_button`'s press-path `dirty_` sites carried no tick poke — a
  pressed highlight effectively never painted** (found 2026-12-04 in review of
  `panel-hover-tick-fix`, confirmed pre-existing at base `9c3ec7a`; low; source:
  `.zcode/memories/lumen-panel-hover-tick-fix.md` and the run's gate). **Closed
  2026-12-08** on `zcode/task/t1-strip-damage-scoping` (commit `0f8fc4d`, in review):
  every press and release site carries `dirty_` + `poke_tick()` again — the scoping
  task first removed them (the engine paints press states), but the app-smoke E2 A/B
  showed the click's async consequences starve behind the compositor's flip cadence
  without the strip's own wake (base 2/2 PASS, scoped 4/4 FAIL; see
  `.zcode/memories/lumen-panel-strip-damage-scoping.md`). Pinned in
  `panel_strip_hover_pokes_tick` (a press pokes; a hover still does not).
- [ ] **An idle strip's armed repaint waits for the compositor's flip cadence** (found
  2026-12-07 with t1-strip-damage-scoping's idle-tick probes; pre-existing frame-loop
  property, now reachable from more strip states; source:
  `.zcode/memories/lumen-panel-strip-damage-scoping.md`): the compositor fires
  wl_callbacks only in `release_flip_callbacks` (per output flip), so a client whose
  last commit left a callback pending and whose next repaint arms while that callback
  is outstanding (surface `frame_due` gates on `frame_pending`) draws only when some
  OTHER client damages the output — the probes measured 42 s and one probe never drew
  inside its window. **2026-12-08 correction:** the strip-side wake tried for this
  (`strips_frame_unlogged`, `0f8fc4d`) was removed at `ee7a6bf` — it never fired in
  any seat artifact (grep-verified at HEAD `f858022`) — so the strip ships no
  mitigation and the compositor-side cadence is untouched. Fix shape (t2's
  neighborhood): fire pending callbacks of
  visible surfaces on the frame clock even without a flip, or let the frame clock run
  briefly after arming. Probe artifacts:
  evidence/2026-12-07-t1-strip-damage-scoping/{tick-probe,tick-probe2}-task/.

- [x] **The t1 tip regressed app-smoke E2 (panel entry click, highlight follows) — the
  `draw entries=…` line the smokes parse starved behind the frame callback on the
  content path** (found 2026-12-08 in the t1-closeout HEAD-stamped seat re-stamp; high;
  source: `.zcode/memories/lumen-panel-t1-closeout.md`, worktree
  evidence/2026-12-08-t1-closeout/e2-highlight-regression.md). **Closed 2026-12-08** on
  `zcode/task/t1-closeout` (commit `be240ae`, in review): the content path now latches
  like the arrangement path — a repaint armed while the surface's frame callback was
  pending (the pass that consumes `dirty_` at the `frame_due` gate) sets `line_owed_`;
  the answering frame's line logs whoever ran it (retroactively once a frame past the
  armed count commits, or by running the due frame in `after_dispatch`, which dispatches
  before the frame sources). Engine hover never arms the latch; the tick source is
  unchanged (ee7a6bf's per-wake-cost finding stays honored). Seat A/B (`--only E`,
  scale 1, brokered): base `b56293a` PASS 1/1, `f858022` FAIL 1/1, tip `660381e` FAIL
  2/2, fix **PASS 2/2** with base's wire shape. Attribution corrected on the way in:
  0f8fc4d's "PASS ×3" was one clean pass (final3) — final/final2 were recorded
  intermediate failures, and the failure mode predates `ee7a6bf` (that commit removed
  the term that papered over it). The same record carries the round's
  `LUMEN_SMOKE_SCALE=1` trap (missing it lands every injection at half logical
  coordinates — a cascade that mimics a code regression) and strike 2 of the
  artifact-overwrite family with its rule proposal.

- [ ] **Smoke/bench round logs echo no git stamp — the artifacts-echo-their-tree
  provenance rule is only partially implemented** (found 2026-12-08 in the
  t1-closeout review; pre-existing — the rule was proposed by the
  t1-strip-damage-scoping and t2-render-wake reviews, never implemented; low; source:
  `.zcode/memories/lumen-panel-t1-closeout.md`, worktree
  evidence/2026-12-08-t1-closeout/run-ab.sh): app-smoke/drag-smoke/m-gates round logs
  carry their `seat-lock: acquired` tickets but no `git=` anywhere (grep over
  evidence/2026-12-08-t1-closeout/*.log hits only ui-bench's result JSON, which
  self-stamps `"git": "be240ae"`); the tree→build→run chain lives in untracked
  side-cars (machine-context.txt; run-ab.sh:12-13 hardcodes BASE_BUILD/TASK_BUILD).
  The chain was verified sound this run (worktree clean at `be240ae`, rebuild "no
  work to do", the merge touched no compositor/gfx/scene files) — the proof just is
  not in the artifacts. Fix shape: the smoke wrappers and m-gates/ab drivers echo
  `git=<tip-sha>` after acquiring the seat ticket (or a smoke_harness fixture row
  pins it) — the same guarded-echo shape as the broker-ticket fix `0937f3a`.

- [x] **The M2 gate letter needs the owner's re-baseline — the 0.05-0.15 ms hover
  target is falsified, not missed** (found 2026-12-07/08 with t1-strip-damage-scoping;
  high; source: `.zcode/memories/lumen-panel-strip-damage-scoping.md`,
  evidence/2026-12-07-t1-strip-damage-scoping/mgates-analysis.txt): the metric as
  defined (analyze-m.py: injection stamp → FIRST strip commit) measures the engine's
  cell-scoped hover paint, which strip-side scoping cannot drive into 0.05-0.15 ms —
  task p50 is 0.43/0.43/0.43 ms across all six runs vs base 0.45. What IS proven:
  sweep commits 506→256 (the second full-strip frame per hover eliminated), full-strip
  requests 252→3-4 per run, M3 within noise (no default-side regression), M1 ±0.4%.
  Fix shape (owner decision): re-baseline the M2 letter around strip-side commit count
  / full-strip requests (or retire the p50 target) so t1's gate can pass; until then
  t1 stays branch + evidence per the below-READY rule, never merged or pushed.
  **Closed 2026-12-08 (owner chat `"t1 - close"`):** the falsified 0.05–0.15 ms
  hover-p50 target is retired and t1 strip damage-scoping is adjudicated under the
  six-criteria letter (hover damage cell rect `(130,4,444,24)` only 240/240; full-strip
  252→3–4; sweep commits 506→256; M3 491.9–499.5 vs base 503.5–509.6 µs/frame at
  `660381e`, no regression; M1 flat +0.43%/+0.5%; M2 p50 0.43–0.44 vs 0.45–0.46 ms).
  Note on landing: `zcode/task/t1-closeout-land` (base `4defc5c`, tip `a44e4c2`, source
  `.zcode/memories/lumen-panel-t1-closeout-land.md`) gated **BLOCKED** (unmerged/unpushed,
  no merge SHA yet) solely on two stale provenance documents still stamped `c499a2e`
  (`machine-context.txt`, `m2-decision-packet.md:94`); substantive code, ctest 160/161
  modulo `known_red` `test_protocol_conformance`, and tip-fresh brokered seat smokes all
  pass — re-stamp both records at `a44e4c2` and re-gate READY to merge + push.
  **Update 2026-12-08 (resume run):** that landing attempt returned **NOT_READY** — the
  fix round committed `e796a32`+`b3f401d` onto the pinned branch, moving the tip off
  `a44e4c2` (classify 5→7 files + `harness-scripts`, panel binaries rebuilt 20:43-20:44,
  >77 min after the 19:15-19:25 seat window), the provenance side-cars remain unwritten,
  and app-smoke failed twice on T3 (attempt 2 clobbered attempt 1's logs); branch +
  evidence delivered to the owner, unmerged/unpushed (source:
  `.zcode/memories/lumen-panel-t1-closeout-land-resume.md`; rows below carry the
  open findings).
  **Closed 2026-12-08 (owner rulings "t1 - close", "drop Unit 1", "drop t4"; lead
  close-out):** the branch was reset to the pinned `a44e4c2` (the out-of-scope commits
  are history + memory records, nothing merges), both provenance side-cars were written
  (`machine-context.txt` as a REAL fresh window, not a reconstruction — see the GAP 1
  row; packet §Tip-composition stamp — see GAP 2), a fresh full drag+app pair ran green
  at the tip (drag PASS 10/10 ticket-20261208213417-1118683-19185; app PASS 175/0 with
  E1–E6 PASS, ticket-20261208213443-1119748-12655; session 12 active, no VT switch
  needed), the merged tree re-gated 160/161 (sole red the known_red
  `test_protocol_conformance`), and `zcode/task/t1-closeout-land` merged into main as
  `0eca013` and pushed with main.

- [x] **GAP 1 — the closeout-land machine-context side-car was never written and the
  surviving one stamps a superseded tip** (found 2026-12-08 in the t1-closeout-land
  resume run; pre-existing at the pinned `a44e4c2`, still open at tip `b3f401d`; low;
  source: `.zcode/memories/lumen-panel-t1-closeout-land-resume.md`, worktree
  `/home/dimmus/lumen-wt/t1-closeout-land`): `evidence/2026-12-08-t1-closeout-land/
  machine-context.txt` does not exist (`ls` → No such file), while
  `evidence/2026-12-08-t1-closeout/machine-context.txt:5` still reads
  `tip_sha: c499a2e…` (18:20-18:30 window) — stale against both the 19:15-19:25
  brokered seat window at `a44e4c2` and the post-fix tip `b3f401d`. This missing
  reconstruction is one of the two docs run 1's gate BLOCKED on. Fix shape: after the
  owner adjudicates the branch's fate, verification/steward writes the labeled
  FAITHFUL RECONSTRUCTION at the named path (candidate tip, window from the smoke
  tickets, binary freshness chain, uinput/session state, provenance) — never staged
  or merged (`/evidence/` is gitignored, `.gitignore:13-14`).
  **Closed 2026-12-08:** written as a REAL window, better than the prescribed
  reconstruction — after the reset to `a44e4c2` the 19:15-19:25 originals were found
  overwritten (by the invalid 20:49/21:07 out-of-scope-build attempts), so a fresh full
  drag+app pair ran at the tip (21:34-21:44, tickets 20261208213417-1118683-19185 /
  20261208213443-1119748-12655, both PASS) and `machine-context.txt` records it with
  the binary freshness chain, session/uinput state and the superseded-attempts ledger.
  Untracked local evidence, never merged (8086418).

- [x] **GAP 2 — m2-decision-packet.md still names `c499a2e` the final closeout tip;
  the post-A/B chain omits `a44e4c2`/`e796a32`/`b3f401d`** (found 2026-12-08 in the
  t1-closeout-land resume run; pre-existing; low; source:
  `.zcode/memories/lumen-panel-t1-closeout-land-resume.md`):
  `evidence/2026-12-08-t1-closeout/m2-decision-packet.md:94,104,110` stamp
  "final closeout tip `c499a2e`" and the chain bullets list only
  be240ae/f68edc4/c499a2e — the §Re-stamp composition argument does not cover HEAD
  (zero `a44e4c2` mentions; `e796a32`/`b3f401d` landed after it was written). The
  second of the two docs run 1's gate BLOCKED on. Fix shape: amend :94-118 to name the
  true tip and trace the full post-A/B chain with one line each, preserving the
  composition argument — only after the owner decides whether `e796a32`/`b3f401d`
  stay or the branch resets to `a44e4c2`.
  **Closed 2026-12-08:** the owner reset decision landed ("drop Unit 1"; branch reset
  to `a44e4c2`), and a §Tip-composition stamp (final tip `a44e4c2`) was appended
  tracing the full chain f858022→660381e→be240ae→f68edc4→c499a2e→a44e4c2 with one line
  per post-A/B commit (E2 latch fix, merge, pin, dead-fields cleanup — emission-only +
  test-only deltas) plus the recorded decision provenance.

- [ ] **The clock-tick/hover pins' RED-at-base provenance lives only in the old
  t1-strip-damage-scoping worktree** (found 2026-12-08 in the t1-closeout-land resume
  run; pre-existing; low; source: `.zcode/memories/lumen-panel-t1-closeout-land-resume.md`):
  `/home/dimmus/lumen-wt/t1-strip-damage-scoping/evidence/2026-12-07-t1-strip-damage-scoping/pins-red-at-base.log`
  (868 bytes, Dec 7 21:25) is the only RED-at-base evidence for
  `clock_tick_scopes_dispatch_and_repaint` / `panel_strip_hover_pokes_tick`; the
  t1-closeout-land worktree's evidence dirs contain no copy, so a gate packet citing
  the pins' RED-at-base from this worktree would be unverifiable. Fix shape: copy the
  log into `evidence/2026-12-08-t1-closeout-land/` (or have gate packets cite the
  cross-worktree path verbatim and assert it exists).

- [ ] **The hover-tick poke commit's security scan is open — no security claim exists for
  `d721a3d` either way** (found 2026-12-04 at the commit of `d721a3d` on
  `zcode/task/panel-hover-tick-fix`; low; source: the fixer round on
  `panel-hover-tick-fix`; the Mimosa pre-commit hook reported `scanner_enobufs`
  (incomplete scan) and passed under its compatibility policy, and the full audit could
  not be re-run — the Mimosa MCP tools (`security_scan_*`) are not exposed to the agent
  roles, re-confirmed for the fixer 2026-12-04):
  the diff itself introduces no new attack surface (plain function pointers between
  process-internal components; the sink's user word is the process's own `output_record`;
  no wire parsing, no privileged globals), but the scan being open must not read as
  "audited". Fix shape: the gate stage re-runs the Mimosa scan (deep) over the merged
  tree and records the sealed result before any security claim is made.

- [x] **`lumen-panel` `read_config_fd` uses `::read()` on a memfd left at EOF — every non-empty
  `zlm_panel_v1.config` fails with synthetic EIO (`errno=5`)** (found 2026-12-04 in review of
  `panel-startup-and-shell-link-fix`; pre-existing at base `c4ccfa3` / `panel-core-module`;
  medium; source: `.zcode/memories/lumen-panel-startup-and-shell-link-fix.md`):
  `modules/lx.shell.panel/app.cppm:294` reads the compositor's sealed config memfd with `::read()`,
  but `compositor_impl::build_config_report` (`modules/lx.compositor/compositor_impl.cpp:5261-5278`)
  writes the memfd via `::write()` leaving the shared open-file-description offset at EOF — so
  `::read()` returns 0 bytes (reported as synthetic `EIO`, `errno=5` in `seat-probe/lumen-panel.log:117`)
  and `lumen-panel` never applies `config.toml` `[panel]`/`[clock]` settings on the seat, running on
  defaults (`modules/lx.shell/bridge.cppm:321-323` succeeds on the same memfd by using `::pread()` at
  offset `got`). Fix shape: switch `read_config_fd` to `::pread(fd, out.data() + got, size - got,
  static_cast<off_t>(got))` (matching `bridge.cppm`), with a unit test feeding an EOF-positioned memfd.
  **Closed 2026-12-04** (`ff6f429`, merged `4614e23`): `read_config_fd` reads by offset
  (`::pread` at `got`, mirroring `bridge.cppm`), pinned by
  `panel_config_read_reads_an_eof_offset_memfd` driving the production reader through the
  `config_reader` seam with an EOF-offset memfd (counterfactual-verified: `::read` fails it);
  the brokered seat probe (`ticket-20261204070951-1046935-3663`) records
  `zlm_panel_v1.config → config_done(1, 1, 0, 0)` and zero `errno=` warns — the config applies live.
- [x] **`panel_app::on_config` passes the wire-provided size straight into `read_config_fd`'s
  `out.resize(size)` with no cap** (found 2026-12-04 in review of `panel-p2-close-not-ready`;
  pre-existing; low; source: `.zcode/memories/lumen-panel-p2-closeout-rounds.md`):
  `modules/lx.shell.panel/app.cppm` (`on_config` → `read_config_fd(fd, bytes, size)`) resizes
  the report buffer to whatever integer the wire carried, unlike the shell bridge's defensive
  cap (`modules/lx.shell/bridge.cppm:317`, `size <= 8u * 256u * 1024u + 4096u`). Unreachable
  harm in the current trust model — the peer is the privileged session compositor that created
  the memfd — but the asymmetry invites the cap. Fix shape: mirror the bridge's bound in
  `on_config` (or inside `read_config_fd`), pinned by an over-size row beside
  `panel_config_read_reads_an_eof_offset_memfd`.
  **Closed 2026-12-18** (branch `zcode/task/panel-config-size-cap`): read_config_fd refuses a
  size above the bridge's bound before allocating; pinned by
  `panel_config_read_refuses_an_oversize_size` in tests/test_panel_shell_link.cpp (red with the
  cap removed — captured, not claimed, under
  `evidence/2026-12-18-gated-zcode-task-panel-config-size-cap/`:
  `counterfactual-panel-config-cap-nocap-red.log`).
- [x] **The panel's and the shell bridge's config-size bounds sit 128 bytes under the largest
  report lx.config can legitimately produce — derive the twins from lx.config's constants**
  (found 2026-12-19 in review of `zcode/task/panel-config-size-cap`; low; the run's captures:
  `evidence/2026-12-18-gated-zcode-task-panel-config-size-cap/`): the panel's
  `k_max_config_bytes` (`modules/lx.shell.panel/app.cppm:885`, new on that branch), the shell
  bridge's inline bound (`modules/lx.shell/bridge.cppm:315`, pre-existing) and the pin's `cap`
  (`tests/test_panel_shell_link.cpp:724`, "the bridge's bound, verbatim") are all
  8 × 256 KiB + 4 KiB = 2101248. But lx.config assembles the report per layer as the marker
  (15 bytes, `k_layer_marker`) + the layer path (up to 511 characters of `layer_info::path[512]`)
  + `\n` + the content (at most `k_max_layer_bytes` — exactly 256 KiB is accepted,
  `modules/lx.config/locate.cppm:124` refuses only larger) + a closing `\n` when the content
  lacks one (`modules/lx.config/parse.cpp:864-879`), for up to `k_max_layers` = 8 layers
  (`locate.cppm:79-103`: seven XDG_CONFIG_DIRS entries plus the user file), and the compositor
  reports `bytes.size()` uncapped (`modules/lx.compositor/compositor_impl.cpp:5374`, `:5388`).
  Largest legitimate report: 8 × (262144 + 15 + 511 + 2) = 2101376 > 2101248 — eight layers
  each at the 256 KiB limit with layer paths averaging over ~496 characters. Such a generation
  is refused by the panel (E2BIG → `errno=7`, `on_config` keeps the previous configuration —
  `modules/lx.shell.panel/app.cppm:1260-1268`; at base the panel read any size), and the shell
  bridge reads none of it and hands on an empty configuration, the defaults
  (`bridge.cppm:313-314`). The task dictated the panel's value (the bridge's twin), so both
  stay until they move together. Fix shape: both modules already link lx.config
  (`CMakeLists.txt:202`, `:242`; `app.cppm:48` imports it, `bridge.cppm` needs its own
  `import lx.config;`) — one derived constant, `k_max_layers * (k_max_layer_bytes +
  k_layer_marker.size() + sizeof(layer_info::path) + 2)` = 2101384 (8 bytes over the true
  maximum), replaces all three literals in one change, and the pin's `cap` follows it. The
  pin's current red runs are captured under the evidence directory above (the stock binary on
  scratch libraries, the worktree untouched): `counterfactual-panel-config-cap-nocap-red.log`
  (cap removed → `test_panel_shell_link.cpp:751`),
  `counterfactual-panel-config-cap-exclusive-bound-red.log` (bound exclusive → `:757`) and
  `counterfactual-panel-config-cap-legs-ab-red.log` (legs (a)/(b) blanked, cap-less library →
  `:772`).
  **Closed 2026-12-19** (branch `zcode/task/config-size-bound-from-lx-config`): the bound is
  lx.config's own `k_max_config_report_bytes`, used by the panel, the bridge and the pin;
  pinned by `panel_config_accepts_the_largest_legitimate_report` in tests/test_panel_shell_link.cpp
  (the largest legitimate report is accepted and applied, one more byte refused; the bound is
  the exact maximum, 2101376 — the Fix shape's formula less the path terminator `add_layer`
  never appends; red with the cap removed, with the bound reverted and with the bound loosened
  past the maximum — captured, not claimed, under
  `evidence/2026-12-19-gated-zcode-task-config-size-bound-from-lx-config/`, the fixed pin's
  captures in its `fix-round-1/`).
- [x] **`panel_strip::pointer_button`'s dirty sites still poke nothing — a pressed
  highlight effectively never paints** (found 2026-12-04 in review of
  `panel-hover-tick-fix`; pre-existing at base `9c3ec7a`; low; source:
  `.zcode/memories/lumen-panel-hover-tick-fix.md`): the hover fix (`d721a3d`) poked only
  the `pointer_motion`/`pointer_leave` sites its card named; `pointer_button`'s ten dirty
  sites (`modules/lx.shell.panel/items.cpp:622`, :627, :642, :647, :657, :662, :671,
  :677, :698, :703 — all inside pointer_button's 612-770 span) set `dirty_` with no poke,
  and the Wayland fd dispatch a press arrives on does not satisfy `needs_tick()`
  (app.cppm:205-208 reads only tick_pending_/workspaces_pending_/table/calendar) — a
  press's paint waits for async consequences (calendar open, activation, table updates),
  and by the time a release fires them, `pressed_` is already false. Deliberately outside
  d721a3d's card. Fix shape: poke through the same `request_tick` sink at
  pointer_button's transition sites, pinned by exact poke counts in `test_panel_item`
  beside `panel_strip_hover_pokes_tick`. **Closed 2026-12-28** — duplicate of the checked
  `pointer_button` row above (closed there 2026-12-08 via `0f8fc4d`, in main).
- [x] **`panel_app::on_global` zeroes `zlm_name_`/`wlr_name_` immediately after bind —
  `on_global_remove` teardown check is unreachable dead code** (found 2026-12-04 in review of
  `panel-startup-and-shell-link-fix`; pre-existing at base `c4ccfa3` / `panel-core-module`;
  low; source: `.zcode/memories/lumen-panel-startup-and-shell-link-fix.md`):
  `modules/lx.shell.panel/app.cppm:437` sets `zlm_name_ = wlr_name_ = 0;` immediately after
  `toplevels_.bind(...)`, so `on_global_remove` (`:452-458`, checking `name == zlm_name_ ||
  name == wlr_name_`) can never trigger because Wayland global names are non-zero. Fix shape:
  keep the bound global names (track bound state via `toplevels_.bound()` instead of zeroing)
  so global removal tears down `toplevels_` cleanly. **Closed 2026-12-04** (`fc2bb63`, merged
  `4614e23`): the names stay set after the bind (the `!toplevels_.bound()` guard already
  prevents rebinding); the startup wire pin asserts both names survive the bind and that
  removing the wlr global through `globals::global_removed` tears the toplevels down and
  zeroes both names while the workspace manager stays bound (counterfactual-verified:
  restoring the zeroing fails the pin at `CHECK(zlm != 0 && wlr != 0)`).
- [ ] **`shell_link::discover()` probes its own D-Bus unique name without skipping it** (found
  2026-12-04 in review of `panel-startup-and-shell-link-fix`; pre-existing at base `c4ccfa3` /
  `panel-core-module`; low; source: `.zcode/memories/lumen-panel-startup-and-shell-link-fix.md`):
  `modules/lx.shell.panel/shell_link.cpp:180` iterates every unique name returned by `ListNames`
  and runs synchronous `introspect_shell(bus, name)` without comparing against the connection's
  own unique name (`sd_bus_get_unique_name`), burning `k_probe_timeout_us` (50 ms; previously 25 s)
  whenever its own name precedes the shell's or no shell is present. Fix shape: fetch own unique
  name once and skip it in `discover()`. **Attempted and left open 2026-12-04**
  (`panel-p2-close-not-ready`): the 5-line skip was written and green in end-to-end runs, but
  no hermetic pin exists in the socketpair harness — its client is not a bus client and has no
  unique name (`sd_bus_get_unique_name` → `-EINVAL`, even owning-thread after successful
  calls), incoming messages carry no sender, and making it a bus client breaks the harness
  (Hello dies `EBADR` against the reply-sender validation and the harness's `sd_bus_set_sender`
  stamping). Next attempt needs a name-assigning bus in the loop (a real `dbus-daemon` under
  the test's control) or a production seam that does not depend on bus-client state.
- [x] **panel-executable-tests-deploy NOT_READY: `panel_app::run` installs `global_handler`
  after `client_.connect()` — `lumen-panel` draws no strip on a real seat** (found 2026-12-04
  by gatekeeper brokered seat probe `ticket-20261204015050-794207-32690`, source:
  `.zcode/memories/lumen-panel-executable-tests-deploy.md`; defect originates in base
  `panel-core-module` `8e1de0b`, blocks `zcode/task/panel-executable-tests-deploy` `c4ccfa3`;
  high): `modules/lx.shell.panel/app.cppm:912` calls `client_.set_global_handler(this)` AFTER
  `client_.connect(...)` at `:895`, while `display::connect` runs two `wl_display_roundtrip`
  passes (`modules/lx.wayland.client/display.cpp:361-363`) and `on_output_done` sets
  `o.announced_ = true` before its null-handler check (`:747-753`) — initial globals and
  outputs are silently lost, leaving `lumen-panel` an idle process with zero strips, zero
  window table, zero workspaces, zero zone hold, and zero shell link. Fix shape: move
  `set_global_handler` before `connect` (matching `modules/lx.shell/lx.shell.cppm:2518-2519`),
  add a runtime/unit regression pin (and consider guarding/replaying post-connect
  `set_global_handler` in `lx.wayland.client`), then re-run the brokered opt-in seat probe
  (`lumen-shell --no-panel` + `lumen-panel`) with logs captured under `evidence/`.
  **Closed 2026-12-04** (`4562cb8` + `6707b05`, merged `4614e23`): `run()` registers the
  global handler before the connect through `panel_app::connect_to_display`, and the startup
  wire pin drives that same member (counterfactual-verified: inverting the order inside the
  member fails the pin); the brokered opt-in seat probe passes 13/13
  (`ticket-20261204070951-1046935-3663` — all four startup markers, a drawn strip at
  19246 px / 228 colours, `zlm_shell_v1` binds=0, zero errno warns).
- [x] **`shell_link::on_props` discards the `PropertiesChanged` body interface string** (found
  2026-12-04 in review of `panel-executable-tests-deploy`; pre-existing in `panel-core-module`;
  low; source: `.zcode/memories/lumen-panel-executable-tests-deploy.md`):
  `modules/lx.shell.panel/shell_link.cpp:71-73` reads `interface` from the `PropertiesChanged`
  body (`sd_bus_message_read(m, "s", &interface)`) and never compares it against
  `lx::shell::k_shell_interface`; line 104 passes literal `"LauncherOpen"` to
  `handle_properties_changed` whose first parameter is unnamed/discarded (`:337`). Safe today
  because `accept_sender` gates the sender and the match pins `/io/lumen/Shell`, but a second
  interface at `/io/lumen/Shell` with a `LauncherOpen` property would be conflated into the
  latch. Fix shape: early-return in `on_props` unless `interface && std::strcmp(interface,
  lx::shell::k_shell_interface) == 0`, with a unit test row in `tests/test_panel_shell_link.cpp`.
  **Closed 2026-12-28** — landed in main as `6ca7a54` ("the shell link reads only
  io.lumen.Shell's PropertiesChanged"); foreign-interface pin at
  `tests/test_panel_shell_link.cpp:121`.
- [ ] **`shell_link` restart-recovery comments overstate `"re-discovers on the next signal"`**
  (found 2026-12-04 in review of `panel-executable-tests-deploy`; pre-existing in
  `panel-core-module`; low; source: `.zcode/memories/lumen-panel-executable-tests-deploy.md`,
  `.zcode/memories/lumen-panel-core-module.md`): `modules/lx.shell.panel/shell_link.cppm:12`
  and `tests/test_panel_shell_link.cpp:6-7` claim the link re-discovers on the next signal
  after a shell restart, but with the dead shell's unique name still cached `accept_sender`
  drops a new sender's signals without probing (`shell_link.cpp:112-113`) until a failed
  toggle clears the cache (`:278-280`). Fix shape: fix either the comments or the restart
  recovery path (e.g., watch `NameOwnerChanged` for the cached unique name or re-probe on
  mismatch with cooldown) when `io.lumen.Shell` §5.2 stabilizes.
- [x] **The panel's bus source has no hermetic pin of its never-wakes direction — the seat
  probe is the only instrument that can see a dead source** (found 2026-12-05 in review of
  `regate-merge-bell-link52`; low; source: `.zcode/memories/lumen-adr014-panel-bell-link52.md`
  — the 2nd strike of the panel loop's wake-discipline family, strike 1 in
  `lumen-panel-p2-closeout`): the trap this change fixed (`e90806a`) was `bus_source` added in
  run()'s sweep before the bus opened — `event_loop::add_source` epoll_ctls `poll_fd()` once,
  got −1, armed nothing, and no signal ever woke the link while outbound calls still worked
  (sd-bus's synchronous calls self-pump). Only the failing seat probe run
  (`ticket-20261205221153`) surfaced it. `tests/test_panel_bell.cpp` pins the stimulus
  direction over the socketpair (Changed → one GetState refetch, :389-424) but nothing pins
  the loop's epoll-set arming (`app.cppm:861-862`, `open_session_bus` adding the source after
  `bus_.open()`). The memory record's rule proposal (:109-115): every panel loop source lands
  with a hermetic pin of BOTH directions — idle prepare() reports timeout −1, the stimulus
  flips it to 0 with dispatch running; unproposed as a rule so far, so recorded here. Fix
  shape: a hermetic pin of the late-arming direction at the `event_loop` layer (a source whose
  fd only becomes valid after construction — assert a re-arm succeeds and a write then wakes)
  or at the panel layer against the socketpair harness, noting that harness's own constraint
  (its client has no bus unique name — see the `discover()` own-name row above).
  **Closed 2026-12-28** — both directions pinned hermetically:
  `tests/test_event_loop.cpp` `a_source_armed_after_add_is_dormant_until_readded_then_wakes`
  (the `e90806a` trap) and the panel tray `loop_wake_directions` rows (`c7525e5`, in main).
- [ ] **Push/merge policy flipped — the pre-2026-11-19 "never pushed without asking"
  notes elsewhere in this file are historical** (owner standing rule, 2026-11-19): all
  positive work (gate-READY) now ends committed, merged into main by the run
  (topological order, merged tree re-gated; ff-only on the light path) and pushed to
  origin over SSH. Below-READY outcomes still go to the owner. `gh` is not installed
  and HTTPS has no credential helper, so the PR of record is the PR-text artifact +
  the merge commit — owner may install `gh` if real PR objects are wanted (then the
  workflows gain a PR step).
- [x] **A spool commit parented on a task tip lands that tip by fast-forward — a bypassed
  landing** (found 2026-11-24 with run dwfrun-e4cd1b91; high; source:
  `.zcode/memories/lumen-todo-fixes-round.md`): the memory-writer spool recipe falls back
  to `git rev-parse HEAD` for its parent (lumen-memory-writer.md:31), so f836bc6 was
  spooled on the unlanded tip f936cda; the next memory-writer's contract step
  `git merge --ff-only zcode/memory-spool` then moved main 0796540 → f836bc6 at
  2026-11-23 23:37:46, landing 3f317c8, 9579cdc, bc33b6a, f936cda ahead of the landing
  phase — regardless of the gate, without the merged-tree re-gate. The same commit rule
  rides the workflow prompts (lumen-development-studio.dwf.ts:350,
  lumen-compositor-bench.dwf.ts:232). Fix shape, both halves: a spool commit's parent is
  main's tip (or the spool tip when main is its ancestor), never a task tip; and the
  landing asserts main moved only by its own merges since the base its tasks were cut
  from — `preMerge` as read at :1134 is too late to see an earlier bypass.
  **Closed 2026-12-03** (`6ced711`): `lumen-memory-writer.md` (plus studio and
  compositor-bench personas) now parents every spool commit on `refs/heads/main` (or the
  existing spool when `main` is its ancestor), reads that parent's tree into the temporary
  index, stages `MEMORY.md` alongside the record/INDEX/TODO, and requires
  `main..zcode/memory-spool` to touch only `.zcode/memories/` and `.zcode/TODO.md` before
  fast-forwarding; `lumen-development-studio.dwf.ts` snapshots `runStartMain` at start and
  refuses landing if `main` diverged, moved outside memory/TODO paths, or already contains
  any task branch tip.
- [x] **Studio landing counts untracked tool state as a dirty main** (found 2026-11-24
  with run dwfrun-e4cd1b91; medium; source:
  `.zcode/memories/lumen-todo-fixes-round.md`): the landing's clean-main check is
  `git status --porcelain` (lumen-development-studio.dwf.ts:1123-1124), which lists
  untracked files — Mimosa's `.mimosa/` at the repo root made a clean main read "dirty"
  and the phase declined with "merge by hand or re-run". In this clone only: `.mimosa/`
  in `.git/info/exclude`. Owner decision: change the check or ignore `.mimosa/` in
  `.gitignore`. For that decision: the merge-gate configures `-S MAIN_WS` (:1162-1163)
  and the module build globs `*.cppm`/`*.cpp` from the working tree
  (cmake/LumenCXXModules.cmake:51-56), so a blanket `--untracked-files=no` would let an
  untracked source be gated but not pushed — ignore the tool directory and keep the
  check strict, or scope the relaxation to non-source paths.
  **Closed 2026-12-03** (`552cc38`, owner decision): added `/.mimosa/` to `.gitignore`
  while keeping `git status --porcelain` strict in studio landing.
- [x] **known_red filters the test under repair out of every workflow gate** (found
  2026-11-24 with run dwfrun-e4cd1b91 — card `known_red: ["smoke_harness"]` for the task
  fixing smoke_harness; medium; source:
  `.zcode/memories/lumen-todo-fixes-round.md`): lumen-development-studio.dwf.ts:529,
  :672, :793 and the landing re-gate :1172 all drop known-red names before judging, so
  the orchestrator's "green" said nothing about the one test the task existed to fix —
  its pass rested on the reviewer's unfiltered run and the gatekeeper's targeted run;
  both gatekeepers flagged it. Fix shape: a task whose diff touches a known-red test
  shows that test green UNFILTERED at its gate (run by name, its `Passed` line recorded
  in the gate reasons); READY is refused without it.
  **Closed 2026-12-03** (`552cc38`): `lumen-development-studio.dwf.ts` runs every
  `known_red` test touched by a task's diff unfiltered by name with `-O` capture, appends
  its `Passed` line to gate reasons, refuses `READY` on failure, and excludes touched
  `known_red` tests from the merged-tree re-gate filter.
- [ ] **lumen-studio skill: AmendWorkflow drops a run's arguments — restate them in the
  draft before amending** (found 2026-11-24, two amended runs of dwfrun-e4cd1b91; source:
  `.zcode/memories/lumen-todo-fixes-round.md`): `.zcode/skills/lumen-studio/SKILL.md`
  (:36-39, :110) sends a lead to repair a run with `AmendWorkflow` + `path` edits; the
  first amended run (dwfrun-13a56143) exited at once with "No task was given". Also to
  say there: an amended run does not replay finished stages — `world.run` steps execute
  live again (dwfrun-ed413453 re-took the run lock and re-ran the Planner) — so amending
  repairs a run, it never re-issues a landing. A skill edit owes an eval rerun.
- [x] **~event_loop() leaks its source-table slots** (found 2026-11-24, review of
  invariant-gap-tests; pre-existing; medium): the destructor
  (modules/lx.runtime/lx.runtime.cppm:333-341) unregisters the strand and closes fds but
  never removes the loop's sources from the process-wide table (`loop_state()`,
  k_max_event_sources 32, :287-297; `add_source` returns silently when full, :512-516;
  dispatch walks every remaining slot, :391-396), so a destroyed compositor leaves
  dangling `event_source*` there and a THIRD `compositor::start()` in one process fails
  with "no event source slot" (compositor_impl.cpp:10272-10275) — only four
  `loop.remove_source` calls exist (compositor_impl.cpp:3968, 3983, 3990, 9362). This is
  why test_memory_pressure_cascade runs all four scenarios inside one ctest case.
  Fix shape: remove sources in ~event_loop(), or hand each source an owner hook.
  **Reconciled 2026-12-03:** already landed on `main` via merge `c5fc565`
  (`zcode/task/event-loop-slot-leak`, commit `fe97caf`, `.zcode/memories/lumen-event-loop-slot-leak.md`).
- [x] **add_source silently no-ops when the process-wide source table is full** (found
  2026-11-24, review of event-loop-slot-leak; pre-existing; low): the leak fix (fe97caf,
  branch `zcode/task/event-loop-slot-leak`) removed the cross-lifetime leak that made a
  fresh loop hit the full-table branch, but the branch itself stays result-less —
  `if (!source || state.source_count >= k_max_event_sources) return;`
  (modules/lx.runtime/lx.runtime.cppm:534-535 post-fix) gives no signal, so a genuinely
  full table still drops sources silently; the only guard is the caller's own count
  check (compositor_impl.cpp:10272-10275, "no event source slot for theme completion").
  Fix shape: an overflow_action parameter or a bool/result return, with test_event_loop
  pinning the full-table behaviour.
  **Closed 2026-12-19** (branch `zcode/task/add-source-full-table-warn`, owner decision
  D): add_source keeps its signature and warns once per overflow episode when the table
  is full, re-armed when a slot frees; pinned by
  `a_full_table_warns_once_per_overflow_episode` (red with the warn or the latch removed)
  and `a_dead_loop_freeing_the_table_re_arms_the_full_table_warn` (the destructor's
  re-arm, red with it removed), both in tests/test_event_loop.cpp.
- [ ] **loop_state() — the process-wide event-source table — is unsynchronized** (found
  2026-11-24, same review; pre-existing; low): the `static lx_runtime_loop_state s;`
  (modules/lx.runtime/lx.runtime.cppm:298-301 post-fix) has no lock, and the
  constructor's `register_strand(affinity::ui, …)` (:334) already structurally assumed
  one live UI loop per process. The leak fix adds ~event_loop()'s reclaim loop
  (:347-354) as another writer under the same assumption — it runs on the same thread
  as its loop's add/remove calls, so no new race window. Decide: document/enforce the
  single-live-UI-loop assumption or guard the table.
- [x] **remove_source matches by pointer only, ignoring owners[]** (found 2026-11-24,
  same review; pre-existing; low): the find loop
  (modules/lx.runtime/lx.runtime.cppm:546-557 post-fix) removes the first entry whose
  `sources[i] == source` regardless of which loop added it — a loop removing a source
  another live loop added would pluck that loop's table entry and `EPOLL_CTL_DEL`
  against its own epoll, which does not hold the fd (the ctl is ignored). No current
  caller does this (the four `loop.remove_source` sites: compositor_impl.cpp:3968, 3983,
  3990, 9362 — from the task card, not independently re-verified). Fix shape: require
  `owners[i] == this` in the match before removing. **Closed 2026-12-18** (branch
  `zcode/task/remove-source-owner-match`): remove_source requires `owners[i] == this`
  before removing; pinned by `a_live_loop_cannot_remove_another_live_loops_source` in
  tests/test_event_loop.cpp (red with the condition removed).
- [x] **compositor::start() has no seat-less mode** (found 2026-11-24, same review;
  pre-existing; medium): `logind_session::open()` (compositor_impl.cpp:9592) and
  `begin_input()` (:9744) are unconditional — a compositor built for virtual outputs
  still takes the user's logind session (found via sd_uid_get_display) and opens the
  real libinput seat; observed during the invariant-gap-tests suite,
  `loginctl show-session 1 -p Type` read `wayland` mid-run and `tty` after. Every
  in-process compositor ctest (~20 files) therefore touches the seat without a broker
  ticket. Fix shape: a start option that skips logind/input for virtual-outputs
  instances (or broker coordination for test runs); would also give the cascade test a
  hermetic fixture.
  **Reconciled 2026-12-03:** already landed on `main` via merge `36ee19b`
  (`zcode/task/seatless-virtual-start`, `.zcode/memories/lumen-seatless-virtual-start.md`);
  the five non-virtual protocol tests stay tracked in the row immediately below.
- [ ] **Five non-virtual protocol tests still take the user's logind session on a
  free-display host** (found 2026-11-24 with seatless-virtual-start; pre-existing;
  low): the seat-less start fix (83f99ac, branch `zcode/task/seatless-virtual-start`)
  makes every virtual-outputs compositor test hermetic, but tests that set no
  `virtual_outputs` still ride the real-display path the diff leaves semantically
  identical — the gate ctest's live poller saw six wayland episodes from
  test_protocol_bind, test_shell_bridge, test_protocol_conformance,
  test_window_protocols and test_pointer_protocols (each ~0.1–1.3 s, Type back to
  tty), so a full `ctest -LE bench` on a free-display host is still not session-safe.
  Fix shape: derive seat-less starts for these too if their assertions survive no real
  seat, or broker-coordinate suite runs; re-check once the branch lands.
- [x] **text_input_node::insert treats drop_oldest as reject** (found 2026-11-24 with
  test_overflow_caps; pre-existing; low): modules/lx.ui/text_input.cppm:934 refuses the
  insertion when `overflow_` is `drop_oldest`, but the enum says "Evict oldest, accept
  new" (lx.runtime/memory.cppm:42) and the partition's own contract
  (text_input.cppm:70-76) names only reject / drop_newest / warn_and_drop. Decide:
  honour drop_oldest or narrow the contract; the test prints the departure and pins
  only "no growth".
  **Reconciled 2026-12-03:** already landed on `main` via merge `aa2addd`
  (`zcode/task/text-input-drop-oldest`, commits `4253aaf`+`58aa184`,
  `.zcode/memories/lumen-text-input-drop-oldest.md`).
- [x] **text_layout's line cap ignores overflow_action::reject** (found 2026-11-24 with
  test_overflow_caps; pre-existing since f97a813; medium): under `reject` the pass
  succeeds with the lines that fit and `truncated()` set, where the partition's contract
  (modules/lx.text/lines.cppm:55-57) says reject fails the pass with an empty layout —
  the wrap pass calls `over_cap`, which only warns (:1246-1248, :1274-1278), while the
  byte/glyph/run caps do honour reject (:835-840, :933-938). Also named by the
  "Invariant GAPs" overflow-caps marker.  Fixed on branch
  `zcode/task/text-layout-line-cap-reject` (2026-11-25; 5 commits 4a77de4..cb4dd32 off
  text-input-drop-oldest: both wrap-pass sites return the pass failure under reject,
  refresh() empties the layout on a refused pass, any wrap-input change retries it,
  truncated() stays false on a refuse; tests pin all five caps on both wrap paths incl.
  a face-independent estimate leg; ctest 141/141 at HEAD) — gate was **BLOCKED** on the
  required bench A/B: decisive Vulkan benched only at intermediate 4a77de4 and
  single-run-vs-stored-baseline is below the interleaved discipline.  **Landed
  2026-11-25** (merge 8d7eb41, non-ff, pushed): the unblock A/B collected — 6
  interleaved hasvk vulkan runs (3× base 58aa184, 3× cb4dd32, pin 3, setarch -R,
  quiet-CPU hold + warm-up verified per run, six distinct bench tickets, seat quiet
  before/after); no stage regression survives adjudication (S4 update +26 % is
  0.091 µs — under the bench's own 1 µs sub-microsecond floor, the candidate reads
  where the stored baseline itself records that stage (0.451 µs) and yesterday's
  intermediate tree (0.409–0.433 µs) while the day's base side (0.341–0.373 µs) is
  the outlier era; S4 update is bench-side s4_before_frame, no lx.text on its path);
  merged tree re-gated 143/143 -LE bench (build/merge-gate). Line numbers above are
  base-tree; HEAD: contract :55-59, reject returns :1268/:1300.
- [x] **container_node::add never warns under warn_and_drop** (found 2026-11-24 with
  test_overflow_caps; pre-existing since 1a44c01; low): modules/lx.scene/lx.scene.cppm:547-558
  has no log call on any path, but the enum defines warn_and_drop as "Log warn, then
  drop_newest" (lx.runtime/memory.cppm:43). Also named by the "Invariant GAPs"
  overflow-caps marker. **Landed 2026-11-25** (merge e8b2500, non-ff, pushed): the warn
  in the module's idiom (log_container{"scene.container"}, static "container child cap
  reached", warn-once latch per overflow episode, re-armed by remove() making room —
  commit 4191ed0); the observed() marker flipped to the family's hard pin (exactly one
  warn under warn_and_drop, never otherwise) plus an episode-re-arm pin, red-proven with
  the module hunk reversed; defect confirmed on main 657da67 first ("observed, not
  pinned (1)"); gate READY — classifier logic+render-path -> ctest 143/143 -LE bench in
  the worktree and on the merged tree (build/merge-gate), bench_ab 6 interleaved hasvk
  vulkan runs (3x 657da67, 3x 4191ed0, pin 3, six bench tickets, quiet CPU + host warm-up
  per run, seat quiet before/after) with no surviving stage regression (one >=10% mover,
  S2/update +15.4%, is +0.010 us — 100x under ABS_FLOOR_US=1.0 — and bench_ui.cpp never
  calls container_node::add/remove). Line numbers above are base-tree; HEAD: the warn
  block sits at the tail of container_node::add, the latch beside child_overflow_.
- [x] **lx.scene's CMake DEPENDS omits lx.trace** (found 2026-11-25 in
  scene-container-warn-and-drop's review; pre-existing; low): CMakeLists.txt:139-140
  registers lx.scene with `DEPENDS lx.gfx lx.scheduler lx.runtime lx.sync`, but
  snapshot_buffer.cppm has imported lx.trace since well before base (present at
  657da67) and the facade does since the warn landed (4191ed0, `import lx.trace;`
  lx.scene.cppm:9) — lx.theme's registration (:141) carries `lx.trace` explicitly.
  The module scanner currently resolves the import so builds stay green; the gap is
  latent and surfaces if scanner resolution ever tightens. One-line fix; fold into
  the next CMakeLists touch.
  **Closed 2026-12-03** (`c63831a`): added `lx.trace` to `lx.scene`'s `DEPENDS`.
- [x] **scripts/diff-hygiene.sh prints a `local` error on every run and leaks its
  format log** (found 2026-11-24, same review; pre-existing; low): line 92 uses `local`
  at top level ("local: can only be used in a function" before the summary line) and the
  clang-format temp file is removed only in the failure branch (:96) — 7
  /tmp/diff-hygiene-fmt.* files left from clean runs. One-line fix each; fold into the
  next scripts/ touch.
  **Closed 2026-12-03** (`1114ab6`): removed top-level `local`, cleaned temp file on EXIT
  (respecting `TMPDIR`), pinned in `tests/smoke_harness.sh`.
- [x] **classify-change.py: the SEAT_SURFACE tuple-startswith hole stays open for
  modules/lx.shell.policy/ and modules/lx.compositor.xwayland/** (found 2026-11-29 with
  gate-classifier-panel-paths; pre-existing; low): b1305f1 added the three ADR-014 panel
  paths to SEAT_SURFACE (scripts/classify-change.py:53-62) because
  `"modules/lx.shell.panel/x.cppm".startswith("modules/lx.shell/")` is False (dot vs
  slash at the split point) — but the same prefix hole remains for
  `modules/lx.shell.policy/` and `modules/lx.compositor.xwayland/` (both probes → False
  this session; neither path in SEAT_SURFACE at HEAD b1305f1 or base 882b3dd), so a diff
  touching only one of them classifies `logic` and the gate derives no smoke
  requirement. Fix shape: list both paths explicitly in SEAT_SURFACE, or switch
  SEAT_SURFACE matching to path-segment matching instead of raw prefixes.
  **Closed 2026-12-03** (`38cdff6`): added both paths to `SEAT_SURFACE`, pinned in
  `tests/smoke_harness.sh`.
- [x] **classify-change.py takes no positional argument — the documented invocation
  `python3 scripts/classify-change.py .` errors** (found 2026-11-29 with
  gate-classifier-panel-paths; pre-existing; low): main() declares only
  --base/--head/--host/--repo/--max-files (scripts/classify-change.py:156-164), so the
  acceptance command as written exits 2 with "unrecognized arguments: ." (reproduced
  this session); the working equivalent is `python3 scripts/classify-change.py --repo .`
  (repo defaults to cwd). Fix shape: accept an optional positional repo, or fix every
  documented invocation (task cards, skills) to the --repo form.
  **Closed 2026-12-03** (`38cdff6`): accepted optional positional `REPO` (refusing
  conflicting positional + `--repo`), pinned in `tests/smoke_harness.sh`.
- [x] **ADR-014 phase 2a: the required seat A/B is still owed — the tree sits at
  NOT_READY** (found 2026-11-29 with phase2a-shell-shared-extraction; pre-existing in
  the review packet; medium): the pure-move tree d63c350
  (`zcode/task/phase2a-shell-shared-extraction`, base b1305f1 — modules/lx.shell.shared,
  29-file diff) has acceptance rows 1-5 verified and ctest 149/149 on both trees, but
  the seat gate fails three ways: (a) both task smoke runs carry no `seat-lock:
  acquired` line in any artifact — INVALID as brokered evidence per
  .zcode/skills/lumen-seat/SKILL.md (6th strike of the capture gap); (b) the moved-tree
  app-smoke failed E6 change-caused — app-smoke.sh's fake-shell copy (DT_RUNPATH
  [$ORIGIN]) cannot load the new liblx.shell.shared.so.0.3 from a stale /usr/lib
  install (exit=127; the unchanged bind-refusal logic went untested), baseline 12:11
  PASS vs task 13:06 FAIL; (c) N8 is unattributed (shell 3 vs 0 context switches in
  10 s, one sample per side, no mechanism). Fix shape: owner decision on the E6 A/B
  first (§1.2 no-degradation), then fix the smoke's copy setup (itself a scripts/
  change that re-derives required evidence and re-gates), tee the broker stderr into
  run.log, and rerun ticketed smokes on baseline + moved tree before READY.
  (2026-11-30: the capture-gap half of (a) is delivered — drag-smoke/app-smoke/
  ui-bench now echo `seat-lock: acquired … ticket=` into their own artifacts after
  their redirects, broker untouched [t1-smoke-provenance-vt-agnostic, 703fe90 — the
  re-echo supersedes this row's tee-the-broker-stderr shape; input-smoke/vkmark still
  open, row at :321]; the ticketed reruns on baseline + moved tree stay owed.)
  (2026-11-30: (b) and (c) are delivered — E6's copy setup stages BOTH shell DSOs beside
  fake-shell, exit 127→load-then-connect-fail exit 1 proven locally on the real 2a build
  [t3-shell-shared-dso-hygiene-n8, bce39ea+eb0a348 READY, not merged at record time]; N8
  attributed 12 interleaved rounds — moved 6/6 ≤2, the 3/18 pulse sits on baseline with
  the moved-tree sample's signature, environmental, no STOP; what stays owed is the full
  E6 row ON the split tree at t4's ticketed re-gate, which must run a script carrying
  eb0a348 with LUMEN_BUILD_DIR set — see the two new rows below.)
  **Closed 2026-11-30 (t4-phase2a-regate-land): the phase-2a row is done and landed.**
  Main was merged into the branch (928c723 — the re-gated tree carries t1's smoke fixes,
  t3's DSO staging and the landed [panel] keys; the pure-move diff survives the merge
  unchanged: 29 files, 1 A + 18 M + 2 R098 + 8 R099, 104+/56−). Re-gate on the merged
  base (t4 ac5a9bf): classify = seat-surface (modules/lx.shell.shared/ → ctest + smokes);
  tests-enabled ctest 150/150 (the `-LE bench` count; `ctest -N` registers 155;
  test_protocol_conformance green outright — no known_red filtering needed); the ticketed
  notebook seat A/B — drag + app on baseline (detached worktree at 1a93a68, the pre-move
  tree) and moved trees, LUMEN_SMOKE_SCALE=1: app-smoke 175 PASS / 4 WARN / 0 FAIL on
  both sides with byte-identical environmental WARN sets (the four GTK rows of :305-313),
  drag PASS both sides, **E6 PASS on the split tree** (rc=1, bridge not rebound, real
  shell alive — the exact row the 2026-11-29 gate failed change-caused), every run.log
  carrying `seat-lock: acquired … ticket=`. N8 settled by t3's 12 interleaved rounds
  (above). Evidence: `/home/dimmus/lumen-wt/t4-phase2a-regate-land/evidence/2026-11-30-phase2a-regate/`
  (NOTES.md, ctest-regate.log, ctest-merge-gate.log, classify-regate.txt,
  diff-hygiene-main.log, baseline-{drag,app}, task-{drag,app}). ADR-014's as-built
  section gained the 2a note (da61df9, on the branch). **Landed 2026-11-30** (all non-ff,
  pushed): t1 → 58b3f9d, t2 → f32aa4e, t3 → adcdc44, phase2a → 3aa5c33, t4 → 89fb5fe
  (main tip); merged-tree re-gate in build/merge-gate green — ctest 150/150
  (ctest-merge-gate.log). Residual known-open items spin off, not in this row: the
  BUILD-default row and the split-less 'stage nothing' overclaim row below.
- [ ] **app-smoke.sh (and siblings) default BUILD to ${ROOT}/build/release, which exists
  in no worktree — every worktree smoke run needs LUMEN_BUILD_DIR set or dies on a
  missing binary with no remedy named** (found 2026-11-30 with
  t3-shell-shared-dso-hygiene-n8; pre-existing; low; **2nd strike** of the trap first
  recorded in [[lumen-toplevel-drag-protocol-registration]]):
  `BUILD="${LUMEN_BUILD_DIR:-${ROOT}/build/release}"` (scripts/app-smoke.sh:463) plus
  `SHELL_BIN="${BUILD}/lumen-shell"` (:468) — worktrees only have build/test, so a
  default run fails earlier at the missing SHELL_BIN; harmless when the invoker sets
  LUMEN_BUILD_DIR (the campaign did: run-campaign.sh:136
  `env LUMEN_BUILD_DIR="$tree/build/test"`) and any tree where a DSO were missing from an
  otherwise-valid $BUILD fails E6 loudly (rc 127 vs 1) — recorded so the t4 seat re-gate
  runs with LUMEN_BUILD_DIR set, like every prior worktree smoke.
  Fix shape: the missing-$BUILD failure prints the remedy ("set
  LUMEN_BUILD_DIR=<tests-enabled build>") at the preflight where SHELL_BIN is first
  resolved.
- [x] **app-smoke.sh's E6 comment and the t3 commit/NOTES text claim split-less trees
  "stage nothing and run exactly as before" — false** (found 2026-11-30 with
  t3-shell-shared-dso-hygiene-n8; introduced by eb0a348; low): the monolith guard
  (scripts/app-smoke.sh:1480-1481) is not gated on the split marker and every pre-2a
  build tree ships liblx.shell.so.0.3, so it fires there, staging the build's own
  monolith where the copy previously resolved the stale /usr/lib one (the t3 worktree's
  own pre-2a build/test has it, 1,293,136 B). Verdict-unaffected — the simulated pre-2a
  copy still loads to its connect-failure exit 1 and E6 still judges rc==1 — and
  arguably an improvement (the copy is self-consistent), but the comment (:1476-1477),
  both commit messages and evidence NOTES.md:63-64 assert the opposite of the behavior.
  Fix shape (one line): correct the text, or gate the monolith cp under the
  shared-DSO/split marker.
  **RESOLVED 2026-11-30** (the row's text-fix shape, folded in on
  t4-phase2a-regate-land): the comment now states the actual behavior — a split-less
  tree stages the build's own fat monolith (the monolith guard is not gated on the
  split), self-consistent, verdict unchanged. The eb0a348/bce39ea commit messages and
  the t3 worktree's untracked evidence/e6-dso-resolution/NOTES.md:63-64 keep the
  overclaiming text — immutable history and another worktree's untracked evidence; the
  correction lives in the fixed comment and this row.
- [x] **t4's post-review fix commits (bff0f08 + abe7e54) are not in main — the READY's
  authorized closing landing is still owed** (found 2026-11-30 with
  t4-phase2a-regate-land; low): branch tip abe7e54 on
  `zcode/task/t4-phase2a-regate-land` fixes the E6 comment overclaim
  (scripts/app-smoke.sh:1476, comment-only) and records ADR-014's desktop_entry.cppm
  pure-move exception (two comment re-qualifications beside the module decl), but
  `git merge-base --is-ancestor` fails for both against main 721a5e0 — main ships the
  pre-fix overclaiming comment, lacks the ADR note and the branch's RESOLVED rows, and
  the branch's RESOLVED overclaim row kept an unchecked `- [ ]` (branch TODO.md:244).
  Closing landing (gate-authorized 2026-11-30): merge abe7e54 into main (the TODO.md
  hunks are disjoint from 721a5e0, auto-merges), flip that checkbox, re-gate the merged
  tree with a fresh self-captured ctest log — no artifact postdates the 09:03/09:04
  fixes; safe only because both are docs/bash-comment-only, and the 09:09 post-fix seat
  pair (worktree-root drag-smoke-logs/ + app-smoke-logs/) already exercised the fixed
  script live — then push over SSH.
  **RESOLVED 2026-11-30** (t2-t5-completion-regate-land): the closing landing itself
  happened at a420af1 (bff0f08+abe7e54 are in main since it; `git merge-base --is-ancestor`
  passes), the checkbox was left unflipped. The same landing family completed the rest of
  the prescription tonight: the merged tree re-gated with a fresh self-captured
  `ctest -O` log (evidence/2026-11-30-t2-t5-completion-regate-land/ctest-merge-regate.log,
  151/151 at 43e793c) and the push over SSH rides this landing.
- [x] **Shell logs "connected to {}; panel requested" unconditionally — false under --no-panel**
  (found 2026-11-30 with t5-shell-no-panel-io-lumen-shell; pre-existing at base abe7e54; medium):
  the startup line `log_shell.info("connected to {}; panel requested", …)` has no
  strip_enabled branch (modules/lx.shell/lx.shell.cppm:2686 at branch tip 8ff33c5; :2636 at
  base abe7e54), so under `--no-panel` the shell logs that a panel was requested when none
  was — t5's own opt-in evidence shows it (evidence/2026-11-30-t5-shell-no-panel/optin-shell.log:10
  "panel requested" while create_panel early-returned; zero `namespace=lumen-panel` in
  optin-comp.log). Fix shape: branch the line on `strip_enabled(config_)` — the same gate
  create_panel uses (lx.shell.cppm:1503) — or reword to report the actual strip state.
  **RESOLVED 2026-11-30** (t5-completion-land): the line branches on `strip_enabled(config_)`,
  create_panel's gate — the default-path text is byte-identical, and under `--no-panel` the
  line reads "no panel requested (--no-panel)". No script greps the startup line
  (monitor-smoke's "panel requested on output" is create_panel's per-output line :1568,
  after the gate, untouched).
- [x] **settings_ui: after one successful write, an edit that cannot be written raises no
  banner** (found 2026-11-24 with settings-no-writable-banner; pre-existing; medium):
  `session::repaint()` escalates only from `untouched`
  (executables/lumen-settings/settings_ui.cppm:1258-1262) and the five write-failure
  tails raise through it — so once a write has succeeded (`state == written`) a later
  edit that cannot reach the file is applied to the session silently: no banner, in
  exactly the state the banner exists for. Probe in the unit harness (write OK, directory
  made read-only, `set_enum` applies in memory, state stays `written`, nothing shown);
  not exercised on the seat, no test pins it; until now tracked only inside the ticked
  banner row. Fix shape: escalate from any state that is not `memory_only` (`written`
  included), with the regression test's (f)/(g) legs extended to write-then-fail.
  Fixed on branch `zcode/task/settings-banner-written-state` (2026-11-25; commit 1bc8b2e
  off 87327dd: repaint() escalates from any state that is not `memory_only`
  (settings_ui.cppm:1261), doc comment amended; (f') write-then-fail and (g') recovery
  legs added, red-proven at test_settings_ui.cpp:468 with the fix reverted; ctest 141/141
  -LE bench at HEAD) — gate **READY**; land, then tick. Line numbers above are base-tree.
  **Reconciled 2026-12-03:** already landed on `main` via merge `c4ffa84`.
- [x] **Whole-file clang-format debt trips diff-hygiene on most diffs — decision** (found
  2026-11-24 with settings-no-writable-banner; pre-existing; low): settings_ui.cppm is
  not whole-file clean at base and at HEAD alike (`clang-format --dry-run --Werror`
  exit 1, ~360 offending lines; my diff-count 368), test_settings_ui.cpp 9 — so
  `scripts/diff-hygiene.sh <base>` exits 1 on that change's format step with not one
  added line inside a hunk (104/104 and 8/8 hunks identical base vs head), AGENTS.md
  §4.4 "changed C++ files pass clang-format --dry-run --Werror" is unmeetable there
  short of an unrelated reformat, and 47 of 60 sampled tracked .cppm files are not
  whole-file clean at HEAD. Decide: one whole-tree reformat commit, or diff-hygiene
  judging added lines only. Same debt re-measured 2026-11-24 with seatless-virtual-start
  on modules/lx.compositor/compositor_impl.cpp: 307 distinct violation lines at base
  87327dd and at HEAD alike, zero on the change's added lines (violation-line set ∩
  `git diff -U0` added lines = ∅), so diff-hygiene exits 1 on that 5-file diff with no
  added line at fault. Third instance 2026-11-25 with text-layout-line-cap-reject:
  modules/lx.text/lines.cppm fails whole-file clang-format at base 58aa184 and HEAD
  cb4dd32 alike (9 disagreement regions — :252, :495, :761, :852-853, :1372-1373,
  :1407-1409, :1561-1562, :1614, :1671-1672), none inside the landed diff's 6 hunks —
  diff-hygiene exits 1 with no added line at fault. Fourth instance 2026-11-25 with
  scene-container-warn-and-drop: modules/lx.scene/lx.scene.cppm carries 53
  clang-format replacement operations over 36 distinct violation lines at base
  657da67 and at HEAD 4191ed0 alike under the repo .clang-format (corrected
  2026-11-25 from "1890 violation lines" — that figure is what a style-less
  clang-format run on a bare /tmp copy of the file produces, ~35x the real debt),
  zero on the change's 19 added lines (violation-line set ∩
  added-line set = ∅; the changed test file is clean) — diff-hygiene exits 1 with no
  added line at fault. Fifth instance 2026-11-25 with wlr-foreign-toplevel-management:
  eight modified files whole-file dirty at base == tree alike (protocols.cppm,
  shell_bridge.cppm, wire.cppm, wire_install.cpp, wire_output.cpp, wire_workspace.cpp,
  tests/clients/lumen-probe.cpp, tests/test_window_protocols.cpp; per-line counts base vs
  head 24/24, 33/33, 26/26, 10/10, 18/18, 9/9, 282/282, 83/83), 0 of the 91 added lines
  at fault, all three new C++ files whole-file clean — diff-hygiene exits 1 with no added
  line at fault. (The script's own
  `local`-at-top-level bug is the row above.)
  **Closed 2026-12-03** (`1114ab6`, owner decision): `scripts/diff-hygiene.sh` now checks
  touched lines only on modified C++ files (whole body on newly added C++ files);
  `AGENTS.md` §4.4 updated to match and pinned in `tests/smoke_harness.sh`.
- [ ] **The build-run skill's app-smoke notebook baseline is stale** (found 2026-11-25
  with wlr-foreign-toplevel-management; pre-existing; low): `.zcode/skills/lumen-build-run/
  SKILL.md:37-39` documents app-smoke = 177 PASS / 0 WARN / 0 FAIL; a brokered clean-main
  e80fc1a run on the notebook (2026-11-25) measures 173 PASS / 4 WARN / 0 FAIL, and the
  wlr-foreign task branch 174/4/0 (its new Q8 row the +1) — four WARN rows (B6 GTK
  open+Escape, B6 GTK open+outside click, B6 GTK flip at the bottom, G11 GTK → foot) that
  are not in the skill's environmental list and reproduce on main the same day
  (`evidence/2026-11-25-wlr-foreign-toplevel/app-smoke-main-baseline-1.log` in the task
  worktree). Unjudged: either the four GTK rows are environmental and join the list, or
  they are a real regression to bisect (the 2026-11-26 libinput upgrade is a candidate
  trigger). Fix: re-measure a fresh clean-main baseline, update the skill's number and
  list — a skill edit owes an eval rerun.
- [x] **smoke_harness hermetic fixture lost seat-lock.sh** (found 2026-11-19, notebook,
  pre-existing since the seat-broker merge ba80f18): the perfetto sub-suite copies
  `ui-bench.sh` + `bench-warmup.sh` into the fixture dir but not `seat-lock.sh`, and
  ui-bench.sh now re-execs `$ROOT/scripts/seat-lock.sh` — 13 sub-FAILs, every traced
  pass exits 127. One-line fix in `tests/smoke_harness.sh` (stage seat-lock.sh too, or
  stub the broker in the fixture) + its own gated round.
  **Closed 2026-11-23 (notebook, tests-only — `tests/smoke_harness.sh` alone):**
  `49 ok / 13 FAIL` → **`82 ok / 0 FAIL`**, `smoke_harness: PASS` in 2.0 s under ctest
  (TIMEOUT 60). Design in one line: the fixture writes its own `scripts/seat-lock.sh`
  wrapper — it refuses any `XDG_RUNTIME_DIR` but the fixture's private one, records its
  argv and execs the tree's real broker with `--no-preflight` ahead of the `--`, so the
  acquire/export/release contract runs for real in a private lock dir while the
  host-dependent /proc preflight (exit 2 whenever a compositor or smoke runs) stays off.
  A plain copy of the broker was the wrong "stage it too": it fails on a busy host and,
  with `XDG_RUNTIME_DIR` unset, takes tickets in the host's real lock dir. The harness
  now asserts the broker contract per pass, the two hermeticity guards, and a mechanism
  guard (every `$ROOT/scripts/` reference of the copied ui-bench.sh is staged; the
  verbatim copies are byte-identical).
- [x] **ui_bench_e2e_dry_run is not hermetic — it takes a REAL bench ticket** (found
  2026-11-23, review of smoke-harness-hermetic-broker; pre-existing): `add_test
  (ui_bench_e2e_dry_run` (CMakeLists.txt:1250-1253, TIMEOUT 30) runs
  `scripts/ui-bench.sh --e2e --dry-run --no-build`, whose guard (ui-bench.sh:106-108)
  re-execs the real `seat-lock.sh` in the REAL lock dir (`/run/user/<uid>/lumen-seat`,
  seat-lock.sh:41) with the real /proc preflight — exit 2 whenever a compositor or
  smoke runs on the host, and TIMEOUT 30 expires if a real seat job holds the seat
  (the broker waits DEFAULT_WAIT 900, seat-lock.sh:45) — so the `-LE bench` suite's
  green depends on host state, the same dependence smoke_harness just shed. Observed:
  during the 2026-11-23 full suite (137/137) the real queue/seat.lock mtimes moved
  (~0.14 s ticket; attributed by elimination — smoke_harness left both untouched in
  every isolated run). Fix shape: like smoke_harness's fixture — a wrapper + private
  XDG_RUNTIME_DIR, or a --no-preflight/private-dir path for the dry-run.
  **Reconciled 2026-12-03:** already fixed on `main` at `39bf33c` (`scripts/ui-bench.sh`
  exempts `--e2e --dry-run` from taking a seat ticket; verified PASS on live seat).
- [x] **CMakeLists.txt smoke_harness registration comment is stale** (found
  2026-11-23, same review; low): the comment above the registration
  (CMakeLists.txt:1255-1257) still describes a three-leg harness (build freshness,
  inject-devices lookup, inject-input key table) and omits the bench warm-up gate, the
  --perfetto traced pass and the seat-broker leg the harness now runs. One-line
  comment repair — fold into the next CMakeLists.txt edit rather than a dedicated
  diff.
  **Closed 2026-12-03** (`c63831a`): comment updated to list all harness legs.
- [x] **input-smoke.sh and vkmark-bench.sh still leak the broker ticket past their own
  artifacts** (found 2026-11-30 with t1-smoke-provenance-vt-agnostic; pre-existing;
  medium): both re-exec through seat-lock.sh (input-smoke.sh:24-26 `with smoke …`,
  vkmark-bench.sh:75-77 `with bench …`) and tee their run.log (input-smoke.sh:47,
  vkmark-bench.sh:118) but never echo the acquired line after the redirect — the
  broker's own line (seat-lock.sh:218) predates it, so a brokered run of either leaves
  the ticket on the invoker's terminal only and run.log carries no `seat-lock:
  acquired` line, the proof .zcode/skills/lumen-seat/SKILL.md:32-34 says a gate judges
  brokered evidence by (the residual of the 7-strike capture-gap family:
  drag-smoke/app-smoke/ui-bench got the guarded echo + fixture pin 2026-11-30,
  commits 703fe90/22c5719/a850172). Fix: the same guarded 3-line echo after each
  redirect plus a smoke_harness fixture row each (the drag fixture in
  tests/smoke_harness.sh:255-287, :495-506 is the template).
  **Closed 2026-12-03** (`0937f3a`): both scripts echo the acquired broker line after
  their `tee` redirects, pinned in `tests/smoke_harness.sh`.
- [x] **lumen-gated-change.dwf.ts runs ctest with no evidence capture — its ctest evidence
  is unquotable under the never-readable rule** (found 2026-11-30 with
  t2-gate-evidence-self-capture; pre-existing at base f167c66; low): the sibling saved
  workflow runs ctest at 6 sites (lumen-gated-change.dwf.ts:199, :212, :319, :409, :431,
  :432) with no `--output-log` capture and no evidence dir, while its verified lines
  (:215-216, :335, :427, :440) have no captured path to cite — after the lumen-testing
  rule edit (5b5102b: SKILL.md:51-58, a bare LastTest.log citation is INVALID and every
  ctest invocation rewrites LastTest.log in place) any gate of a gated-change task has
  nothing quotable. The studio workflow got the fix (b7901a6/29764b3: awaited evDirOf +
  `--output-log <evDir>/ctest-<step>.log` at all 7 sites). Fix: the same capture +
  evDirOf pattern at the 6 sites in the change that next touches gated-change;
  mechanical check `grep '"ctest"' .zcode/workflows/*.ts` — every site carries a
  capture.
  **Closed 2026-12-03** (`552cc38`): all 6 ctest sites capture `-O` into non-clobbering
  evidence dirs via `evDirOf`/`withCapture`, and verified lines cite the capture paths.
- [ ] **test_protocol_conformance session-lock rows flake under load** (seen
  2026-11-19 and again 2026-11-23 during heavy parallel session activity — both times
  failing the "session lock" sub-rows, both times PASSING on a quiet standalone rerun;
  2026-11-23 rerun clean on the notebook). Timing-sensitive, not change-caused (the
  harness change touches no product/test code). Next occurrence: capture the failing
  sub-rows with timestamps and check for libinput/seat-event delay correlation before
  considering a stabilization fix (retry-once in the test or a wider timeout).
  Third sighting 2026-11-26 (wlr-foreign-toplevel post-task suite re-run): 6 session-lock
  cases failed deterministically (3/3 re-runs) AND reproduced identically on main's own
  Nov-26 binary — environmental, attributed by clean reproduction; the Nov 26 21:11
  system upgrade incl. libinput is the suspected trigger, mechanism not pinpointed;
  ui_bench_e2e_dry_run failed its seat preflight vs the user's live compositor the same
  day. This row's "capture with timestamps" step is still owed.
  Fifth sighting 2026-12-08 (t1-strip-damage-scoping review; source:
  `.zcode/memories/lumen-panel-strip-damage-scoping.md`): the same 6/242
  ext-session-lock rows failed at the task tip on an incremental build AND after a
  targeted clean rebuild of the target's closure (1109 build steps), and identically
  on main `9f7be3e` (reviewer-verified, not re-run at close-out). This refutes the
  t1 record's Dec-7 "clean rebuild cures it" attribution — the 160/160 cleanbuild
  capture predates the task's final commits — so the failure is deterministic in the
  current environment, not a ccache artifact, and it reproduced with the owner's live
  seat session active (matching the third/fourth sightings' suspected seat-state
  sensitivity).
  Fourth sighting 2026-12-02 (cmake45-drop-std-shim, source:
  `.zcode/memories/lumen-cmake45-drop-std-shim.md`): `test_protocol_conformance` failed
  the same 6/242 session-lock cases (lock state machine stalls `awaiting_surfaces` →
  `abandoned`, never reaching `locked`), A/B-proven pre-existing on main (`49da3ef` with
  the old `lumen-std` shim and merged `2fe0d85` gave identical failures and messages).
  Both runs happened with the owner's live seat session (`lumen-compositor` + `lumen-shell`
  on `seat0`) active — suspected seat-state sensitivity, unverified (matches the 2026-11-26
  live-compositor sighting and the non-virtual protocol tests row at :108). Next: re-run
  with the live desktop paused and investigate if it persists.
  Sixth sighting 2026-12-09 (lx-input-tablet-capture review/gate; source:
  `.zcode/memories/lumen-lx-input-tablet-capture.md`): 7/242 session-lock cases — one
  more than sightings 1–5's 6 — failed identically at base `6e76072` (twice,
  `ctest-baseline.log`/`ctest-baseline-rerun.log`) and tip `998e237`
  (`ctest-fix-regate-r1.log`), captures in the worktree's
  `evidence/2026-12-09-lx-input-tablet-capture/`; the named set: 'destroy after locked',
  'configure at the output's logical size', 'the locker died while locked', 'a new locker
  replaces an abandoned lock', 'an abandoned lock's replacement is locked at once',
  'unlock_and_destroy unlocks', 'the focused window loses the keyboard at the lock
  request'. Note for suite-count claims: this makes "ctest -LE bench green" literally
  false on this host — claim "no new failures" instead.
  Seventh sighting 2026-12-22 (t1-click-once-anomaly gate; source:
  `.zcode/memories/lumen-t1-click-once-anomaly-closeout.md`): failed as #114 at base
  `b5b865c` (1/167, `ctest-baseline.log:1082-1087`) and identically at tip (1/169, sole
  red both times) in the task worktree's `evidence/2026-12-22-t1-click-once-anomaly/`;
  the failing output is the session-lock family again (`awaiting_surfaces` → `abandoned`,
  "a lock surface for this output exists already", "wl_surface@N already has another
  role", :695-:715). Adds the at-base data point for this day's tree — the video-campaign
  cards carried it as owner-tolerated known-red, so "no new failures" is the correct
  claim form for those gates.
- [x] **Agent-level parallelism landed** (2026-11-19, this change): gated-change
  confirmations now dispatch under `Promise.all` (studio already did), and
  `lumen-studio` §Lead duties mandates parallel dispatch of independent role agents.
  Engine-level parallel task LANES remain deferred (row below) — a 2-core host makes
  parallel builds counterproductive; parallelism belongs to agents, not compiles.
- [x] **Commit/PR the ADR-013 settings-app tree** — closed 2026-11-17: everything merged to
  main (`ebe7046` portal Settings, `eaaf7ba` LUMEN_THEME export, `9022e74` settings-startup
  apply); 136/136 ctest at merged main. Push/PR remains the owner's call (never pushed
  without asking).
- [x] **ADR-013 open item 1: in-window key capture** — closed 2026-11-17: shipped in
  `0439bc4` all along (capture state machine, Record button, xkbcommon level-0 keysym,
  shared validation — the TODO text predated that commit); proven live on the notebook
  seat (quiet serialized session, compositor + lumen-settings, injected keyboard):
  Super+Shift+y recorded canonically, Save wrote `"Super+Shift+y" = "shell.launcher"` into
  `[bindings]` with reload generation 2 (57→58 bindings), bare Esc cancelled, bare
  Backspace cleared while Ctrl+BackSpace recorded, reserved Super+Escape showed the inline
  error and Save refused byte-unchanged; Ctrl+Alt+F1 is compositor-consumed before the
  client by design. 136/136 ctest. Evidence: `evidence/2026-11-17-shortcut-capture/`
  (ASSERTIONS.md maps every check to artifacts). One finding recorded to memory:
  injected Super-chords can trip the shell's Super tap grab and steal focus mid-chord
  (launcher open/close in the compositor log) — not a capture defect; see
  `.zcode/memories/lumen-settings-key-capture-seat.md` and the open row below.
- [x] **Super tap grab fires mid-chord (compositor tap-arming corner)** (2026-11-17, found
  by the settings-key-capture seat run; low; pre-existing; **2026-11-24: NOT reproduced at
  any cadence — most plausibly never a tap defect; see below before spending more on it**):
  during an injected Super+Shift+y chord the shell's Super tap grab armed and fired anyway
  — the launcher overlay layer mapped and stole keyboard focus ~20 ms after the meta press
  — although `observe_tap` resets `tap_owner_` on every press
  (`modules/lx.compositor/keybindings.cppm:420-423`). Evidence:
  `evidence/2026-11-17-shortcut-capture/` (inj-s2.jsonl t4-chord: shift press 20 ms after
  meta; launcher-tap-events.txt: layer map surface=6 `lumen-launcher` + focus steal) — see
  `.zcode/memories/lumen-settings-key-capture-seat.md`. To a capture/smoke run it looks
  exactly like "capture silently records nothing" (stale client modifier state until the
  refocus re-sends the keymap). (2026-11-23: the evidence directory is not in the main
  checkout — it lives in the worktree
  `../lumen-wt/settings-key-capture-close-out/evidence/2026-11-17-shortcut-capture/`.)
  **2026-11-24 repro attempt (task super-tap-mid-chord, seat, one class-smoke ticket):
  NOT_REPRODUCED.** 45 injected Super+Shift+y chords under a µs timeline (compositor and
  shell lines stamped on the injector's CLOCK_MONOTONIC; every event's kernel frame
  verified, 0 foreign input): cadence A = the original 20 ms spacing, 20/20 no fire;
  cadence B = human-like 80–200 ms gaps, 100–300 ms holds, both roll and both release
  orders plus meta-first release with y still down, 25/25 no fire; control = lone Super
  taps, 6/6 fired, each action 161–182 µs after the *release of a Super pressed alone*
  (the only shape that ever fires — matching `observe_tap` and its unit tests). No
  `grab activated` line at either session: the configured `"Super"` tap binding shadows
  the shell's tap grab, and the 2026-11-17 config had that binding too. The original
  observation is explained by two by-design mechanisms its untimestamped logs cannot
  separate from a mid-chord fire: the session's own lone-meta tap (`inj-s2.jsonl:137-138`,
  t11-meta — opens the launcher by design) and, after the capture test saved it,
  `"Super+Shift+y" = "shell.launcher"` matching every later chord at `match_binding`
  (compositor_impl.cpp:1788) — logging the same action line as a tap fire. The "~20 ms
  after the meta press" claim has no timestamped artifact behind it. The key path is
  unchanged since that tree (only logging refactors 96e336a/8e925e5), so this was not
  fixed in between. Evidence: `evidence/2026-11-24-super-tap-mid-chord/` in the
  super-tap-mid-chord worktree, mirrored to `/home/dimmus/lumen/evidence/2026-11-24-super-tap-mid-chord/`
  (REPRO.md, VERDICT.md, run/TIMELINE.md + summary.json + raw logs).
  **Closed 2026-11-24 as misattributed (owner decision):** nothing to fix — the
  2026-11-17 sighting is explained by the two by-design mechanisms above, and the
  key path is behaviorally unchanged since that tree. If a mid-chord fire is ever
  seen with real hands, a fresh row opens with timestamped evidence.
- [ ] **ADR-013 open item 2: per-device override editor + window-rules UI** — both are
  schema-side rows in `lumen-settings` waiting on their own compositor feature (rule store
  behind the inert `zlm_window_rules_v1`; `[[input.device]]` override plumbing), not on the app.
  **Corrected 2026-11-23:** the compositor side is on main since `0439bc4` (2026-11-06:
  the window-rules store `window_rules.cpp`, its control methods in `control.cpp`, WM use in
  `window_manager.cppm`, and the `[[input.device]]` edit API in `lx.config/edit.cppm`).
  What remains is the two editor UIs in lumen-settings — an unstarted feature, not a
  blocked row. `docs/adr/013-settings-app.md` carries the same stale "waits on the
  compositor" claim; fix it at the ADR's next touch.
- [ ] **Owed VM golden check (unit-pair-green)** — run `./build/test/lumen-ui-gallery --check`
  on the dev VM (tests-enabled build of the unit-pair-green tree, or main once it merges) at
  the next VM session and record the result; then check this row off. It is the open condition
  of the owner's 2026-11-15 acceptance of the golden substitution
  (`.zcode/memories/lumen-unit-pair-green.md`): cpu expected 0/255 in both themes, gl ≤ 3 vs
  CPU (G10); a VM failure there is a new finding about FreeType-version sensitivity, to be
  handled then — not a regression of the substitution.
- [x] **portal-appearance-settings seat gate red is unattributed** — closed 2026-11-17
  (quiet-host serialized redo on merged main 9022e74, notebook): drag-smoke **10/10 PASS**,
  app-smoke **177 PASS / 0 WARN / 0 FAIL** with Z2 Screenshot `colours [(255,0,0)]` and Z4
  PickColor `255,0,0` as real-pixel PASSes — the Nov-16 "portal answering but capturing
  black" reading is not supported; the 101-FAIL signature matches the concurrent-session
  WARN family. All asserted probe artifacts preserved under
  `evidence/2026-11-17-seat-redo/` (busctl ReadOne u2/u1, SettingChanged dbus-monitor +
  journal, NotFound error-name/message, ReadAll glob, idle-strace: backend parked in
  poll(-1), zero syscalls/zero CPU over 30 s windows). Independent analyst recount
  confirmed every number. Note: this row's "no BTN codes" node reading was a
  `/proc/bus/input/devices` bitmap misreading — see
  `.zcode/memories/lumen-uinput-key-bitmap-format.md`.
- [x] **compositor-theme-env-export seat gate BLOCKED** — closed 2026-11-17 (redo on merged
  main 9022e74): stale holders killed (pids 3604798/3604800 from Nov 16; the original
  2692863 died earlier, boot_id unchanged proves no reboot), node regenerated from this
  tree with button caps EVIOCGBIT-verified, acceptance 2-4 run as written incl. the
  letter — appearance flipped **through the lumen-settings UI** (app wrote exactly the
  `appearance` line; compositor re-exported `LUMEN_THEME=one-dark`/`one-light`; app re-themed
  live 0.179/0.968), startup export with empty ui.theme → one-light, verbatim `ui.theme`
  name export, lumen-hello relaunch light 0.9189 / dark 0.2061, lumen-settings fresh start,
  teardown unset, config byte-restored (sha256 082ce0e5…). Smokes green (see the portal row).
  The lumen-shell SIGSEGV did **not** reproduce — split to its own row below (non-reproduction
  is not attribution). The row's "no BTN codes" mechanism was a bitmap misreading — see
  `.zcode/memories/lumen-uinput-key-bitmap-format.md`; the Nov-15/16 click-loss is best
  attributed to the concurrent-session WARN family. See
  `.zcode/memories/lumen-compositor-theme-env-export.md` (2026-11-17 section).
- [x] **lumen-shell notification_view intermittent SIGSEGV** (split 2026-11-17 from the row
  above): ×2 on 2026-11-16 (coredumps 3499403 @21:41:39, 3521729 @21:53:11, identical
  stacks notification_view::build_ui → lx::ui::image → lx::runtime::memory_arena::allocate,
  SI_KERNEL, EXE = the theme-env worktree build), unreproduced 2026-11-17 on merged main
  9022e74 across both smokes, the N1–N8 notification rows and two interactive sessions —
  intermittent, mechanism unattributed. Original stacks preserved at
  `evidence/2026-11-17-seat-redo/a-smokes/coredump-originals-Nov16.txt`.
  **RESOLVED 2026-11-18** (the TODO's own ASan-shell-on-the-seat prescription, run during the
  sanitizer-sweep seat bisect): the class is **retained text blocks holding pointers into
  build_ui() frame storage** — `text_block_node::apply` re-`strlen`s the pointer at every
  tick's reconcile; notification_view was a downstream victim consuming the poisoned stack,
  never the origin. ASan caught three origins: panel tiles (fixed 655ae13 on this branch),
  switcher letters (`switcher.cppm` `letters_[]` member), menu row labels (`menu_popup.cpp`
  `level::label[]` — the mnemonic-stripped `std::string`'s SSO dangled), plus the launcher
  status line (`launcher.cppm` `status_line_[]`). The 2026-11-18 deterministic 5/5 mass-FAIL
  on this branch vs green base was the panel fix's stack perturbation flipping the
  intermittent bug — evidence in `evidence/2026-11-18-sanitizer-sweep/seat-regression/`.
- [x] **lumen-shell heap-use-after-free at tray-menu close** (found 2026-11-18, ASan shell
  on the seat, sanitizer-sweep branch; FIXED 2026-11-24, task `shell-tray-menu-uaf`):
  `menu_popup::close_from()` destroyed the level's surface — its `ui_context` — while the
  menu's own input router was still delivering the Enter that activated the row; the key
  dispatch's tail (`ui_root::key` → `overlays.after_input()`) then read the freed context.
  Full report captured on the seat (READ + freed-by + allocated-by stacks, written by the
  sanitizer runtime) and reproduced in-process by `test_shell_menu`'s new popup-close
  phase. Fix: the teardown waits for the delivery (and the popup-done listener) to return
  and drains in `after_dispatch()` — the calendar popup's rule; post-fix seat loop 30/30
  clean (capture was 1/1). Evidence:
  `/home/dimmus/lumen/evidence/2026-11-24-shell-tray-menu-uaf/`. Sighting: shell-n.log:184-186
  of `evidence/2026-11-18-sanitizer-sweep/seat-regression/asan-final-shell-n.log` (the tray
  rows had already passed; menu/tray code untouched by the branch → pre-existing on
  main, only observable under ASan). Next: targeted repro (ASan shell + tray menu
  open/activate/close loop) to capture the full report.
- [x] **lumen-settings transient "no writable config.toml" banner** — closed 2026-11-24
  (settings-no-writable-banner: reproduced on the notebook seat, fixed, fix proven there).
  It is not transient: on `a89cbad` the banner is up by +2 s after a fresh launch with no
  input event, through +30 s, over a writable user file, and goes only after a successful
  write. Root cause: `session::repaint()` turned `untouched` into `memory_only` on any
  call, and ten callers that are not edits went through it — `set_current`,
  `toggle_expanded`, `open_group`, `begin_edit_action`, `cancel_edit_action`,
  `begin_binding_capture`, `stop_binding_capture`, `set_open_menu`, `capture_binding_key`
  (two branches). The launch trigger is `main.cpp`'s `shortcut_input::on_keymap` →
  `stop_binding_capture()`: the keymap reaches the client 86 ms into a launch
  (WAYLAND_DEBUG trace). Fix: those callers re-describe through `refresh()`; `repaint()`
  stays with the five failure tails. Regression ctest:
  `settings_banner_is_raised_only_by_an_edit_that_did_not_reach_the_file` — red on the
  pre-fix logic (13 of 13 non-edit callers named), green after. Seat A/B, one
  class-smoke ticket per job, same procedure and the same two keys written: pre-fix
  banner PRESENT on 13 of 17 shots; fixed PRESENT only on the two shots of an edit that
  cannot be written (directory read-only), ABSENT after the next successful write. ctest
  141/141. Evidence, mirrored to the main checkout:
  `/home/dimmus/lumen/evidence/2026-11-24-settings-no-writable-banner/` (REPRO.md, `pre/`,
  `post/`, `post-run1/`, `keymap-trace/`, two recorded pre-fix attempts). **Seen, not
  fixed (outside this fix):** `repaint()` escalates only from `untouched`, so after one
  successful write a later edit that cannot be written applies to the session and shows
  nothing — no banner (probe in the unit harness, `session::repaint()`).
  As written (2026-11-17 seat redo,
  supplement): a "Changes are not being saved / There is no writable config.toml" banner
  showed ~10 s after a fresh lumen-settings launch and vanished after the first successful
  write — while locate_config resolved the real user file and the writes demonstrably
  worked (`evidence/2026-11-17-seat-redo/d-supplements/shot-pre-flip-banner-zoom.png`);
  no startup path setting the banner's memory_only state was found by source reading.
  Reproduce, then fix the stale banner state. **Lead 2026-11-23 (read from source, not
  yet reproduced):** `session::repaint()` flips `save_` from `untouched` to `memory_only`
  on *any* repaint (`executables/lumen-settings/settings_ui.cppm:1250-1254`) and
  `set_open_menu` calls `repaint()` (`:314-317`) — so opening or dismissing a dropdown
  with nothing edited raises the banner until a write succeeds. Decide on the seat by
  opening a dropdown without editing.
- [x] **snprintf-log-migration gate BLOCKED: seat evidence owed + vsnprintf acceptance
  unratified** — closed 2026-11-23 (reconciliation; closing note at the end of this row).
  As written 2026-11-17: branch `zcode/task/snprintf-log-migration` 8e925e5..b556db2,
  unmerged; code side verified — ctest 136/136 gate-verified at b556db2, interleaved
  ui-bench A/B vs 9dabcaf 0 FAIL in all 6 pairs, final grep = 4 documented exceptions):
  the implementer's drag/app-smoke PASS runs left no surviving evidence and the gate-time
  re-runs (drag-smoke-logs/run.log Nov 17 23:26, app-smoke-logs/run.log 23:48) failed
  environmentally — uinput holder dead (pid 3845078), pointer fell back to event2
  "no absolute axis 0" ×13, "another session is running" — every failing row
  injection-dependent, non-injection rows clean. Remediation: regenerate the holder
  (`scripts/uinput-mouse.py`), ensure no concurrent session, re-run both smokes
  `--join-seat-session` on the notebook, commit the logs under `evidence/`, and capture
  the app-smoke PASS/WARN/FAIL row counts vs the ~140 floor. Separate ratification item
  for the owner: the acceptance grep as written allows only `error.cppm:200`, but
  `lx.config/parse.cpp:988` + `lx.input/keymap.cppm:277,283` keep commented vsnprintf
  renders of xkbcommon's run-time printf format (std::format cannot consume it; the task
  notes forbade a helper) — ratify the amended acceptance or direct another resolution
  (see `.zcode/memories/lumen-snprintf-log-migration.md`).
  **Closing note (2026-11-23):** both smokes were re-verified PASS on the notebook on
  2026-11-18 after the uinput-holder restart (the record's "Seat re-verification
  2026-11-18 — the authoritative evidence"), and the branch was merged into main the same
  day (`08bde4e`, tip `95372af`): all 329 sites migrated, 4 documented exceptions — the
  three `std::vsnprintf` renders sit on main at `lx.config/parse.cpp:988` and
  `lx.input/keymap.cppm:277,283`. The amended acceptance is taken as ratified by that
  merge and by the record's own "How to apply" (one commented `vsnprintf` at a
  foreign-printf boundary); reopen if that is not the owner's view.

- [x] **Tracked CRLF files on main past .gitattributes** (found 2026-11-19 by
  scripts/diff-hygiene.sh) — closed 2026-11-23 (owner decision: untrack): 12 blobs under
  `evidence/2026-11-18-sanitizer-sweep/` (app-smoke/drag-smoke/asan logs) had been
  force-added with CRLF bytes against the `eol=lf` policy, and `evidence/` never merges
  (37 files were tracked there in total). `git rm -r --cached evidence/` on main: the files
  stay on disk and in history and the `/evidence/` ignore rule covers them, so
  diff-hygiene no longer reports the debt. Branches cut before this change that edit
  those paths show delete/modify conflicts on `evidence/` when merged — resolve by keeping
  them untracked.
- [ ] **Studio parallel task lanes** (deferred 2026-11-19 from the harness review): the
  engine supports concurrency (confirmers already run under Promise.all) but the task
  loop is strictly sequential with shared mutable state (knownRed, branchOf, the board).
  Design sketch: max_parallel lanes over tasks with disjoint scopes and no dependency
  edges between them, seat steps already serialize through the broker, run lock already
  prevents run collisions. Needs a live workflow run to validate engine semantics
  (report/board interleaving, world.run isolation) before shipping — do not land it
  unexercised.
- [x] **compare.sh broker wiring** (2026-11-19) — closed 2026-11-23 (notebook session,
  owner-approved wrap): ~/lumen-compare's compare.sh lives outside the repo and now
  re-execs itself through `scripts/seat-lock.sh with bench compare --` on a direct run —
  the guard sits before its first side effect, and `LUMEN_SEAT_LOCKED=1` from an outer
  wrap (the lumen-compositor-bench workflow) means it proceeds, so that wrap still
  composes. Verified: `ROUNDS=1 NAMES=lumen ./compare.sh` → `seat-lock: acquired class
  bench owner compare`, ticket held mid-run, released after, exit 0. Next touch of
  `lumen-seat` SKILL.md §"Who holds a ticket": move compare.sh from "Calls the broker by
  hand" to the self-brokering list (left undone here — a skill edit owes an eval rerun).
- [ ] **Invariant GAPs** (docs/invariants.md, 2026-11-19; count corrected 2026-11-23 — the
  row first named four; four designated tests added 2026-11-24): six §5 invariants had no
  designated test. One is closed: GPU pool reuse across frames — `test_gpu_pools` (both
  pools over 64 simulated frames; its semaphore half runs on the notebook's hasvk device).
  Closed is the missing test only: the pools are on no frame path, which is the next row.
  Three keep a narrowed marker for what the new test cannot evidence: the memory-pressure
  cascade — `test_memory_pressure_cascade` drives the import-cache and buffer-lifecycle
  legs from one started compositor's own coordinator; the `shm_pool_.trim()` leg stays GAP
  (a private pool, its bytes only in the health report over the control socket); overflow
  caps — `test_overflow_caps` drives 13 structures and found two that do not do what their
  action says (`text_layout`'s line cap keeps what fits under `reject`,
  lx.text/lines.cppm:1246-1278 against its contract at :55-56; `container_node::add` never
  warns under `warn_and_drop`, lx.scene/lx.scene.cppm:546-559) — left unpinned and marked;
  the present-mode policy — `test_present_mode` pins the selection, but
  `output_manager::present_mode_for` has no caller, so the step from the selected mode to
  the frame path stays marked. Two stay GAP because the invariant is not implemented:
  content-hint scanout priority (`content_hint` is stored and read back and never used to
  choose a scanout — surface_manager.cppm:213, 852-866; no direct scanout exists) and the
  kms_damage contract (the commit half exists, but `page_flip_event::applied_damage` is
  written nowhere — lx.drm/atomic.cppm:120). Close each by adding the check named in the
  row, or by building what the row describes; never by weakening the row.
- [ ] **The §5 GPU pools are on no frame path** (reported 2026-11-24 with `test_gpu_pools`;
  docs/invariants.md "GPU pools" row): AGENTS.md §5 says "GPU pools: use `pipeline_cache`
  and `lx.gfx.semaphore_pool` (`timeline_semaphore_pool`) — no per-frame create/destroy",
  and neither pool is on a frame path. Nothing under modules/ or executables/ calls
  `timeline_semaphore_pool::acquire` — not the `semaphore_pool()` accessor of the
  `syncobj_bridge` that owns one (lx.gfx/syncobj_bridge.cppm:44, 58, 77) — and
  `pipeline_cache::acquire` has one caller, `frame_renderer::draw_to_headless`, which drops
  the id it is handed (lx.gfx/renderer.cppm:536). The Vulkan composite path makes its own:
  `vulkan_compositor::initialize` creates its fences and its exportable semaphores once per
  frame slot (lx.gfx/vk_renderer.cppm:1907-1942), and its pipelines go through a
  `VkPipelineCache` (lx.gfx/vk_renderer.cppm:168-173). `test_gpu_pools` evidences the two
  pools themselves, driven directly; it cannot show a frame getting back what an earlier
  frame used until a frame path uses what a pool hands back. Not measured: whether any
  frame path creates or destroys per frame regardless. Close by a frame path that uses what
  the pools hand back, with a test that sees that frame — or, if the composite path's own
  means are the design to keep, by an owner decision that rewrites the §5 line and the row
  to say so.
- [ ] **Remaining LONG memory records** (2026-11-19; count corrected 2026-11-23): the
  "19" counts "LONG" marker *lines* in the generated `.zcode/memories/INDEX.md` — one per
  module group a record is filed under. They cover 12 distinct records; 13 files under
  `.zcode/memories/` exceed 120 raw lines (127–275). The ≤120-line rule applies at next
  touch, split all of them eventually.
- [ ] **Cgroup isolation for seat smokes** (found 2026-11-30 with t1-judge-warn-attribution;
  medium): seat smokes run inside the harness cgroup — PSI pressure from studio load reads
  as compositor pressure; isolate via `systemd-run --scope`. The 2026-11-30 family: three
  t5 runs' app-smoke `run: clean log…` rows flipped FAIL on one `[WARN] compositor.memory:
  critical pressure` line whose staged-of-budget figures were far under budget (12:19 at
  6654207, 13:48 regen, 14:44 at 5d34761; see
  `.zcode/memories/lumen-adr014-t5-completion-land.md`). t1's judge change scopes that line
  mechanically in the meantime (staged <= 25% of budget → a WARN row with the figures and
  the monitor's source cgroup name); the row closes only when the smokes stop *seeing*
  foreign pressure — run each seat job in its own scope so the watched cgroup is the job's,
  not the harness's. Owner call on the invocation shape (sudo wrapper vs. the broker's
  preflight).
- [x] **dbus52 landing evidence: the card's "164 registered / 159 −LE bench" cites one log
  that holds only half** (found 2026-12-05 by the land-shell-dbus52 review, preexisting from
  the shell-side task's card; low; memory `lumen-adr014-shell-dbus52-land`): the acceptance
  cites "ctest-count-gate.log = 164 registered / 159 −LE bench", but the branch packet's
  `evidence/2026-12-05-shell-side-dbus52-tray-gate/ctest-count-gate.log` holds only
  `Total Tests: 164` (:167, a single `ctest -N` listing); the green end
  (`100% tests passed out of 159`) lives in the neighboring `ctest-fix-regate-r1.log:321`.
  The landing packet's own `ctest-count-regate.log` carries both figures (:162-163). Substance
  proven on both sides; file attribution imprecise. Close by correcting the citing
  cards/records (evidence dirs are untracked and never edited in place). **Closed
  2026-12-28** — durable memory `lumen-adr014-shell-dbus52-land` carries the corrected
  attribution (`ctest-count-regate.log` holds both figures); the wrong citation survives
  only in the immutable archived card.
- [ ] **dbus52 landing evidence: "review fixes 5ab18fa+23ea702 present in the log" matches no
  evidence log** (found 2026-12-05 by the land-shell-dbus52 review, preexisting from the
  shell-side task's card; low; memory `lumen-adr014-shell-dbus52-land`): grep over both dbus52
  evidence packets finds no occurrence of either hash; the underlying fact (fixes in the
  tested tree) stands on commit ancestry (both are ancestors of tip 23ea702 and of merge
  7c1b812), build timestamps (lumen-shell built 17:36, one minute after 23ea702) and code pins
  (tests/test_shell_dbus.cpp:607-618). Close by re-wording the acceptance template ("present
  in the tested ancestry") or by echoing the tip SHAs into the packet's NOTES provenance line
  at assembly.
- [x] **panel-bell-link52 is BLOCKED: its seat probe optin-bell-check is not idempotent and
  has no run on the final tree** (found 2026-12-05 by the task's gate; medium; memory
  `lumen-adr014-panel-bell-link52`): the probe's captured PASS (ticket-20261205222445,
  worktree evidence/2026-12-05-optin-bell-check/) ran on the pre-fix tree — 7 commits
  followed, three behavior-bearing on the paths it exercises (above all bda79ef's tick-gate
  wake change, which the menu-open and keyboard-invoke rows depend on). The gate's three
  fresh brokered runs on 3fd17c9 (tickets ticket-20261205234201/-234304/-234538, artifacts in
  /tmp/optin-bell-gate-20261205*) died before any product verdict: run 1 because the shell
  had persisted dnd=true from the recorded run (the notification_center state file,
  notifications.cpp:871 "dnd %u" — not config.toml) while the probe assumes a fresh dnd=false
  start and never resets it (false negatives only, never false positives); runs 2–3 on the
  click-focus variance (next row). Close by: (1) making the probe idempotent — reset the
  notification state's dnd or run the shell with a clean state file before asserting the
  start state; (2) hardening the click step (next row); (3) one brokered run on 3fd17c9
  captured under evidence/.
  **Closed 2026-12-06** (memory `lumen-adr014-panel-bell-link52-closeout`): all three close
  legs delivered — (1) idempotency: the probe now normalizes the notification state's start
  (its "normalized start" row resets the persisted dnd); (2) the click steps await a
  compositor pointer-focus proof (its "pointer-focus proof" row); (3) the
  idempotency-normalized brokered refresh ran the final tree — OPTIN-BELL VERDICT: PASS
  every row, ticket-20261206093045-59884-4455 on ce16221 (all review fixes in; the final
  tree moved past 3fd17c9 to the bell branch's ce16221), evidence
  2026-12-06-optin-bell-check-regate/ in the regate worktree, the fixes landed via merge
  e70c3f0. The suspected base-compositor click-focus defect keeps its own row below.
- [ ] **Injected clicks sometimes land nowhere: the base compositor intermittently fails to
  move pointer focus onto a layer surface** (suspected base defect, first seen 2026-12-05 in
  the panel-bell-link52 gate; medium; memory `lumen-adr014-panel-bell-link52`): two of three
  gate probe runs (tickets ticket-20261205234304/-234538, the identical base-compositor
  binary as the successful recorded run and gate run 1) show no "focus pointer layer" line
  and no client cursor shape=4 enter in the compositor log, though the uinput motion was
  delivered; the successful runs focused at frames 21/1495. scripts/optin-bell-check.sh
  awaits the panel's own layout line and clicks ~90 µs later with no compositor-side proof
  of pointer focus. Reproduce against a clean base (a move-then-click loop on the stock
  shell/panel); if it reproduces, it is a base-compositor defect to file there, not the
  probe's; either way harden the probe's click steps to wait for a focus proof ("focus
  pointer layer" debug line or the client cursor-shape enter) and re-issue the move on
  timeout.
- [x] **The tray's fire-and-forget dbusmenu Event call inherits sd-bus's ~25 s default
  reply timeout** (found 2026-12-06 in review of `panel-tray-move`, pre-existing at base
  in the byte-identical shell copy and inherited by the verbatim §5.1 move; low; source:
  `.zcode/memories/lumen-adr014-panel-tray-move.md`): both tray_bus copies pass timeout 0
  to `sd_bus_call_async` for com.canonical.dbusmenu Event
  (`modules/lx.shell.panel/tray_bus.cpp:914`, the shell copy identical at 6fc17e1) while
  GetLayout is explicitly bounded at 2 s (`:857`); `grep k_call_timeout` in either copy
  finds nothing — the 50 ms discipline lives in shell_link's synchronous calls, of which
  tray_bus has none (everything is `sd_bus_call_method_async`). All calls are async, so
  nothing blocks the UI thread; the cost is a ~25 s parked reply slot per unresponsive
  menu app. 2nd recorded occurrence of the unbounded-sd-bus-timeout family in panel bus
  code (strike 1: the bell's five members, fixed f34d1ea at 50 ms) — the memory record
  carries the rule proposal. Fix shape: when a task is free to edit both tray copies
  together (the byte-fidelity window closes), give Event an explicit bounded timeout (or
  a drop-the-reply slot) in BOTH copies.
  Updated 2026-12-06 (records stage): still present in the merged phase-3 tree (dde8d6f) —
  the Event call still passes timeout 0 (tray_bus.cpp:914 re-verified on the merged tree);
  the refreshed opt-in evidence (13:57 re-takes) and the landing do not address it. Stays
  open — not a phase-3 blocker and not that run's fix.
  **Closed 2026-12-19** (branch `zcode/task/tray-event-bounded-timeout`): the dbusmenu Event
  call is no-reply — sent with no reply expected (`sd_bus_message_set_expect_reply(0)` +
  `sd_bus_send`), so it parks no reply slot and no deadline at all; the shell copy the row
  also named was deleted at ADR-014 phase 4, so this was the only site; pinned by
  `menu_event_no_reply_slot` in tests/test_panel_tray.cpp (red with the fix reverted: the
  timeout-0 call parks a 25000 ms deadline on the panel's bus).
- [x] **The panel's tray copy has no wired process and no seat coverage of its own — the
  `panel-tray-move` smokes ran the shell's byte-identical copy** (found 2026-12-06 in
  review of `panel-tray-move`, pre-existing as a classifier-derivation tension; low;
  source: `.zcode/memories/lumen-adr014-panel-tray-move.md`): SEAT_SURFACE carries
  `modules/lx.shell.panel/` (b1305f1) so the diff derives required smokes=true, but grep
  tray_service over executables/ hits no process — nothing wires the panel's tray_service,
  so the passing drag/app smokes exercise the shell's copy (byte-identical, verified
  empty diff 6fc17e1..83b6633) serving the default session. The deferral to the wiring
  task is sound and the gate recorded it explicitly; this row keeps the wiring task
  honest. Fix shape: the strip's tray-cells/opt-in wiring task must carry its own
  brokered seat coverage of the panel copy — org.kde.StatusNotifier*/StatusNotifierHost
  names moving to lumen-panel in an opt-in session — and must not cite this diff's smokes
  as that coverage.
  **Closed 2026-12-06** (memory `.zcode/memories/lumen-adr014-optin-tray-bell-smokes.md`):
  the wiring landed (`zcode/task/panel-tray-wiring` 5a52699..a77f7e2 — lumen-panel runs the
  moved tray_service, app.cppm; carried inside `zcode/task/optin-tray-bell-smokes`) and
  `scripts/optin-tray-check.sh` delivers exactly the demanded brokered opt-in coverage
  (25 rows PASS, ticket-20261206123128-201600-14717, watcher/host/item/tooltip/Activate
  asserted on lumen-panel's log). Caveat carried by the gate, not this row: that run's
  evidence is stale against the review-fixed binaries — the gate's unblock re-run is owed
  before landing. (Re-run delivered 2026-12-06 by the regate — 13:57 re-takes PASS + M2
  refresh 240/240×6 inside the letter, READY at e0e94cd;
  `.zcode/memories/lumen-adr014-optin-tray-bell-smokes-closeout.md`.)
- [x] **`zcode/task/optin-tray-bell-smokes` e0e94cd is gate-READY and unmerged — the
  landing (non-ff merge into main + merged-tree re-gate) is owed; the regate task's own
  branch is empty by design** (found 2026-12-06 in review of `regate-optin-tray-bell-smokes`;
  low; source: `.zcode/memories/lumen-adr014-optin-tray-bell-smokes-closeout.md`): the
  regate card named branch `zcode/task/regate-optin-tray-bell-smokes`, whose tip is
  704bf6a = main with a 0-line diff — the card's required class was `empty-diff`; it
  re-gated the candidate in the optin worktree without touching any tree. The packet under
  review lives on `zcode/task/optin-tray-bell-smokes` at e0e94cd (9 commits over 83b6633,
  8 files +1696/−17), READY per its GATE-VERDICT.md; `git merge-base --is-ancestor e0e94cd
  main` fails at main 704bf6a. Fix shape (the verdict's own prescription): merge e0e94cd
  into main (merge, not fast-forward — the branch predates main's memory commits
  3b4c9f3/1005eb9), re-gate the merged tree with a fresh captured ctest log, then push
  over SSH.
  (Landed 2026-12-06 by `land-optin-tray-bell-smokes`: non-ff merge **dde8d6f** — parents
  2c74b7a + e0e94cd, no conflicts, 8 files +1696/−17 — merged-tree re-gate green, ctest
  `-LE bench` 100% out of 161 in 104.23 s (`evidence/2026-12-06-land-optin-tray-bell-smokes/ctest-merge-regate.log`),
  pushed `704bf6a..dde8d6f main` + new branch `zcode/task/optin-tray-bell-smokes` over
  SSH; `git merge-base --is-ancestor e0e94cd main` now passes. That evidence packet is
  the record.)
- [x] **`arm_tooltip` ignores `timerfd_settime`'s return — a failed arm silently never
  fires the tooltip** (found 2026-12-06 in review of `regate-optin-tray-bell-smokes`;
  pre-existing pattern instance, not a regression of the tray diff; low; source:
  `.zcode/memories/lumen-adr014-optin-tray-bell-smokes-closeout.md`):
  `modules/lx.shell.panel/app.cppm:1910` calls `timerfd_settime(tooltip_fd_, 0, &its,
  nullptr)` unchecked — failure mode bounded (the tooltip never fires, nothing else
  breaks) — replicating the file's own unchecked convention at :1981 (`arm_clock_timer`,
  present at the 83b6633 base). Fix shape: check both sites' returns and log a failure
  once at the boundary, or a shared `arm_fd_timer` helper for both; fold into the next
  app.cppm touch.
  **Closed 2026-12-19** (branch `zcode/task/panel-timerfd-arm-check`): both arm sites go
  through a checked helper and warn once on a failed arm; pinned by `panel_timer_arm_*`
  in tests/test_panel_shell_link.cpp (red with the check removed).
- [ ] **`destroy_strip` doesn't close the popups parented to the going strip's layer role
  nor clear menu_strip_/menu_key_/menu_pending_*/tooltip_strip_** (found 2026-12-06 in
  review of `optin-tray-bell-smokes`, pre-existing when the wiring landed; medium; source:
  `.zcode/memories/lumen-adr014-optin-tray-bell-smokes.md`): destroy_strip is only
  `o.strip.destroy(); o.strip_created = false;` (`modules/lx.shell.panel/app.cppm:797-799`),
  while the shell's pre-move remove_output closed the menu/tooltip and reset the pending
  keys on output removal. Bounded, not a UAF: output_record is a fixed array member,
  `panel_strip strip{}` is inline (app.cppm:105-111), key_popup guards `!role_.valid()`,
  and open_tray_menu re-checks strip_created (app.cppm:1653) — but an output hot-unplug
  with a menu/tooltip open leaves half-wired popup state until the next interaction.
  Fix shape: mirror the shell's remove_output discipline — close menu_ and tooltip_ and
  clear the strip-keyed menu/tooltip state when the destroyed strip owns them.
  Updated 2026-12-06 (records stage): still present in the merged phase-3 tree (dde8d6f) —
  destroy_strip still only destroys the strip and clears strip_created (the cited lines
  shifted to app.cppm:939-946); the refreshed evidence does not address it. Stays open —
  not a phase-3 blocker and not that run's fix.
- [ ] **ADR-014's M6 gate row (:217, Host "both") has only its notebook half captured —
  the VM half is owed before the row (or phase-3 :206) is ticked as fully passed** (found
  2026-12-06 with m6-pixel-parity; medium; source:
  `.zcode/memories/lumen-adr014-m6-pixel-parity.md`): the M6 PASS
  (`evidence/2026-12-06-m6-pixels/` — strip AE `0 (0)` at scales 1 and 2, four brokered
  grim captures on the merged phase-3 binaries, product tree `dde8d6f`) ran on the
  notebook only (i915+nouveau); VERDICT.md:43-47 discloses the VM half was not run. The
  ADR row's Host column reads "both" (`docs/adr/014-the-top-panel-as-its-own-process.md:217`).
  Fix shape: run the same four-capture protocol on the VM (vmwgfx GL path; recipe =
  evidence/2026-12-06-m6-pixels/PROTOCOL.md) or annotate the row as notebook-passed when
  the records stage writes the ADR-014 as-built — either way, never tick M6/:206 on this
  evidence alone.
  Annotation half delivered 2026-12-06 by the records stage (task
  `phase3-records-closeout`, merge 4edf728): the phase-3 as-built
  (docs/adr/014-the-top-panel-as-its-own-process.md, "Phase 3 as built") records M6 as
  **notebook-passed, not fully passed**, with the VM half explicitly owed — M6/:206 stay
  unticked on this evidence alone; the VM capture remains owed (recipe =
  evidence/2026-12-06-m6-pixels/PROTOCOL.md). Row stays open for that capture.
  Updated 2026-12-07 (phase-4 M-gates + landing, merge `33e35e0`): the phase-4 gate row
  (:207) has its **notebook half PASS on every gate** (M1–M6 on the final tree — M2 p50
  0.48–0.49 ms, M3 543.5–553.6 µs/frame, M4 all 0, M5 p50 11.3–12.4 ms, M6 strip AE 0
  at scales 1 and 2 vs the phase-3 baseline captures, full-frame AE 0;
  `evidence/2026-12-06-phase4-mgates-asbuilt-land/` in the phase4-mgates worktree,
  VERDICT.md/PROTOCOL.md) and the ADR's phase-4 as-built records them. The **VM half is
  now owed for all six gate rows** (M1–M5's `m-gates-final.sh` is host-agnostic and can
  run the identical packets on a VM seat session; M6's recipe = PROTOCOL.md — the
  cross-day clock-pin + DND-state controls come with it; `monitor-smoke`'s vmwgfx-only
  run is owed beside them). Recorded per the owner's record-don't-block directive; no
  gate row is ticked fully passed on the notebook half alone.
- [x] **m6-pixel-parity citation spot-check: every product-code citation verified correct —
  verification record, nothing to fix** (found 2026-12-06 in the task's review; low;
  source: `.zcode/memories/lumen-adr014-m6-pixel-parity.md`): ADR-014 :206/:217,
  panel.cppm:42 (`k_panel_height = 32`) and :316-317, schema.cppm:183 (`bool blur =
  false`), clock.cppm:158-159, executables/lumen-compositor/main.cpp:63 (`--scale`),
  wire_capture.cpp:97/:1495-1508 and user config :152 all checked out. The review's one
  apparent citation error (PROTOCOL.md:43 citing config.toml ":152, actual :153") was
  itself refuted by the gate: `grep -n 'show-seconds' ~/.config/lumen/config.toml`
  returns `152:show-seconds = false`. Closed with no action.
- [x] **docs/subsystems/shell-state-sync.md:470 still says the compositor "keeps the dead
  shell's exclusive zones (the zone hold, ADR 011 S6)" — the retired pre-switchover
  shape** (found 2026-12-07 with phase4-zone-hold-owner; pre-existing at base `a1727b6`
  and on main, identical line verified both — mine; low; source:
  `.zcode/memories/lumen-adr014-phase4-zone-hold-owner.md`): since the switchover the
  shell maps no strip, and after `981ef1d` it is not even a zone-hold owner — the hold
  keeps the dead PANEL's zones (owners = `hold_exclusive_zones` enterers only; the
  shell's bind enters nothing). Fix shape: rewrite the sentence for the owner-set shape
  when the subsystem doc is next touched.
  **Closed 2026-12-19** (branch `zcode/task/doc-drift-family-pass`, docs-only pass): the
  paragraph now says the hold belongs to the `hold_exclusive_zones` enterers — a shell restart
  holds nothing; the hold keeps a dead panel's zones until release
  (`layer_shell::hold_zone_of` / `release_zone_hold`).
- [x] **docs/subsystems/errors-and-logging.md:159 quotes the zone-hold info line as
  "(the shell went without a logout)" but the code emits "(a zone-hold owner went
  without a logout)"** (found 2026-12-07 with phase4-zone-hold-owner; pre-existing since
  phase 1, verified on main — mine; low; source:
  `.zcode/memories/lumen-adr014-phase4-zone-hold-owner.md`): the emitted line is
  `modules/lx.compositor/layer_shell.cppm:970-971`; smoke scripts grep log text, so the
  spec is the contract future greps are written from. Fix shape: quote the actual line
  in the compositor.layer spec row.
  **Closed 2026-12-19** (same pass): the `compositor.layer` row quotes the emitted lines
  verbatim — `(a zone-hold owner went without a logout)` — and the two release lines beside
  them.
- [ ] **protocols/lumen/zlm_panel_v1.xml:69-70 "The hold the session core (zlm_shell_v1's
  shell) gets at its bind needs no request" is false since the owner flip** (found
  2026-12-07 by the phase4-zone-hold-owner gatekeeper — third of the doc-drift class the
  review missed; text present at base `a1727b6` and at HEAD `be8eb3f`, verified mine;
  low; source: `.zcode/memories/lumen-adr014-phase4-zone-hold-owner.md`): the shell no
  longer receives any hold at its bind — owners are exactly the `hold_exclusive_zones`
  enterers. Fix shape: amend the request description through the protocol pipeline
  (`protocols/manifest.toml` + `protocol_manifest.py` regeneration / `wl-scanner-cpp`) —
  never a hand edit standing in for generated output.
- [x] **docs/adr/011-session-and-window-management.md N4 carries no explicit ownership
  amendment — ADR-014's Consequences commit five ADR-011 amendments and this one never
  landed** (found 2026-12-07 in the phase4-service-flip-smokes-docs review; pre-existing —
  the flip landed S2/S6/N1/N5 + the ADR-005 pointer (`5a54382`) but left N4; low; source:
  `.zcode/memories/lumen-adr014-phase4-service-flip.md`): ADR-014 :265-267 names "N4 (the
  history menu is the panel's)" among the committed amendments; ADR-011 N4 (:616-628)
  still has no ownership re-wording — its facts happen to read correctly under the new
  shape ("a middle click on the panel's bell"). Fix shape: one sentence in N4 in the
  N1/N5 style, folded into the next ADR-011 touch or the landing.
  **Closed 2026-12-19** (same pass): N4 opens with the ownership amendment in the N1/N5 style —
  the history menu is the panel's, per ADR-014's Consequences.
- [ ] **tests/test_zlm_panel.cpp:1298 claims "the literal exit-under-the-hold row stays
  E5's seat row" but E5 asserts the hold does NOT fire on a shell restart — no
  exit-under-the-hold seat row exists anywhere** (found 2026-12-07 in the
  phase4-service-flip-smokes-docs review; pre-existing at the branch base `be8eb3f`
  (base app-smoke.sh E5 already asserts the negative); low; source:
  `.zcode/memories/lumen-adr014-phase4-service-flip.md`): since the owner flip the hold's
  fire→release pair runs only in-process (§9, :1209/:1250/:1257-1263) and every seat-level
  zone-hold row asserts the negative — no script kills the panel mid-run. Fix shape: point
  the stale cross-reference at §9, or add the seat row where a restarted panel's hold
  fires and releases, whichever the phase-4 close-out prefers.
- [ ] **docs/architecture.md §2.2 still describes the in-shell strip: the :25 table row,
  the module list naming lx.shell `:panel`/`:shm_canvas` (:144-145), and the shell
  "drawing its top panel" prose (:178-230)** (found 2026-12-07 with
  phase4-service-flip-smokes-docs; pre-existing, disclosed by the author as owned by the
  doc-drift family — untouched by the flip (which amends only §3 + UML 17, `19a20cb`);
  low; source: `.zcode/memories/lumen-adr014-phase4-service-flip.md`): the code's lx.shell
  has 11 partitions, none `:panel`/`:shm_canvas` — the strip is lumen-panel's own process
  since ADR-014 phase 4. Fix shape: the ADR-014 "Panel process" rewrite of §2.2 when
  architecture.md is next touched.
- [x] **docs/api/README.md's module links mix two depths — 151 rows link `../modules/`
  (resolves to nonexistent docs/modules/) vs 3 rows `../../modules/` (the only depth that
  resolves from docs/api/)** (found 2026-12-07 with phase4-service-flip-smokes-docs;
  pre-existing, file-wide; low; source:
  `.zcode/memories/lumen-adr014-phase4-service-flip.md`): the flip's re-pointed panel rows
  deliberately kept each row's prior depth (:100 `../modules`, :101-102 `../../modules`,
  :112 `../modules`), so the defect persists. Fix shape: normalize to `../../modules/`
  (`ls docs/modules` fails; verified depth) in one mechanical pass.
  **Closed 2026-12-19** (same pass): 162 links normalized to `../../modules/`, the dead
  `lx.shell.shm_canvas` row removed (the module was deleted in `b4745b5`) and the list's
  `lx.shell` entry names the module's real partitions; the rest of the partition list is the
  row opened in the same pass.
- [x] **The panel-drift doc rows: shell-state-sync.md:497 names `lx.shell:panel` and :601
  lists the dead `shell.panel` category in its grep-context list; errors-and-logging.md:200
  still documents `shell.panel` as "lumen-shell's panel"** (found 2026-12-07 with
  phase4-service-flip-smokes-docs; pre-existing — untouched by the flip (0 diff lines on
  docs/subsystems/); low; distinct from the zone-hold trio's :470/:159 rows above; source:
  `.zcode/memories/lumen-adr014-phase4-service-flip.md`): the strip lives in lumen-panel
  and the `shell.panel` log category is gone — scripts grep these docs as the contract
  future greps are written from. Fix shape: fold into the doc-drift family's next pass.
  **Closed 2026-12-19** (same pass): the Panel bullet names lumen-panel's process, the
  launcher warm-up sentence names what the code does now, and the dead `shell.panel` log
  entries are replaced by the panel's real `panel*` categories with their emitted levels and
  text.
- [ ] **The `346a8a7` render-wake past-deadline re-entry arm: a UI-thread stall longer
  than the 2 ms slack spins the render thread in a re-tick loop until the next aim
  store** (found 2026-12-08 in the t2-closeout review as the MINOR the t2 review's own
  `346a8a7` fix introduced; owner-adjudicated — the close-out card pre-scoped "at most
  one fix commit IF the at-tip seat run exposes the arm", and it did not:
  `budget-summaries=0` in all 8 brokered drag rounds
  (drag-smoke-tip-r2.txt:43,79,115,151,187,223,259,295), so no code change shipped;
  medium; source: `.zcode/memories/lumen-t2-render-wake-and-micro-closeout.md`): with a
  stale aim the deadline-bounded wait (`compositor_impl.cpp:9937-9952`) falls straight
  through, the loop clears `render_pending` (:9952) and calls `tick_render()`
  unconditionally (:9957), and nothing re-arms `render_wake_aim_ns_` mid-stall (the
  slack is `hot_path_budget{}.max_tick_ui_us * 1'000`, :1069-1071; the UI re-arms only
  in `rearm_frame_timer`, :3489) — bounded and self-healing when `tick_ui` returns,
  invisible to ctest (only a seat latency run can observe it). Fix shape: the
  aim-cleared fix — an over-budget UI tick (the hot-path budget tracker's summary)
  clears `render_wake_aim_ns_` so a past-deadline wait cannot re-enter; re-enable
  trigger: a tip seat run whose round reads `budget-summaries` > 0.
- [x] **The tablet-v2 review fixes have no committed discriminating tests** (found
  2026-12-10 at the compositor-tablet-wire gate: the three landed fixes — per-seat
  objects `579c265`, per-event tool re-latch `09c4b0b`, pad focus-follow `bfe9e19` —
  are proven only by the reviewer's uncommitted probes; `tests/test_tablet_protocols.cpp`
  (32 cases) covers second-client isolation but not a second `get_tablet_seat` on ONE
  client (the fatal duplicate-object-id case), a pen crossing between surfaces
  mid-proximity, or a pad following the pointer; low): add those three cases so the
  fixes fail-when-removed; while there, pin the declared multi-seat edges (≥2 tablet
  seats on one client: every seat gets each batch; re-bind mid-proximity: no fresh
  proximity_in) or fix them to the wlroots shape. Source:
  `.zcode/memories/lumen-compositor-tablet-wire.md`.
  **Closed 2026-12-19** (branch `zcode/task/tablet-v2-discriminating-tests`): pinned in
  tests/test_tablet_protocols.cpp (51 cases) by `second_seat_case` (a second
  `get_tablet_seat` on one client — red with 579c265's per-seat announce reversed, the
  connection dying on the duplicate id), `crossing_case` (a pen crossing onto another
  client's surface mid-stroke — red with 09c4b0b reverted) and `pad_follow_case` (the pad
  leaving and entering as the pointer focus moves — red with bfe9e19 reverted); of the
  multi-seat edges, `rebind_case` pins what a re-bind mid-proximity announces (fresh
  objects and the tool's description, no fresh proximity_in — wlroots' shape too) and
  leaves unpinned what the latch then delivers to the recreated tool object (the
  stroke's batches with no proximity_in ahead of them, where wlroots is silent until the
  next hardware proximity in); "every seat gets each batch" is left unpinned too,
  because it contradicts wlroots, which serves one tool/pad object per client
  (`current_client` in wlroots 0.19 `wlr_tablet_v2_tool.c`) — both residuals to file.
- [x] **zwp_tablet_manager_v2 has never been driven on a live seat by the committed
  client** (found 2026-12-10 at the compositor-tablet-wire gate: the fresh ticketed
  HEAD probe `ticket-20261210024705` exercises the lx.input sink only — its main never
  starts lumen-compositor, and zwp_tablet shows 0 hits in all four seat smoke
  compositor logs, so the wire on a real seat is covered only by the in-process suite;
  low): one brokered `--join-seat-session` run of `lumen-probe tablet`
  (tests/clients/lumen-probe-tablet.cpp) against a compositor with the t3 uinput
  pen+pad rig closes the gap. Source: `.zcode/memories/lumen-compositor-tablet-wire.md`.
  **Closed 2026-12-10** (notebook-tablet-seat-evidence): the run happened — committed
  `lumen-probe-tablet` driven against a live compositor with the t3 rig on the real
  seat (session-17.scope, ticket `ticket-20261210041606-439501-4387`), 25/25
  assertions, exit "tablets=1 tools=2 pads=1 events=30"; the pad group/mode_switch/
  ring/strip wire is additionally covered 30/30 by an author-side client held in the
  evidence dir only. Source:
  `.zcode/memories/lumen-notebook-tablet-seat-evidence.md`.
- [x] **uinput-mouse.py resolves the created device with the wrong UI_GET_SYSNAME ioctl
  number** (found 2026-12-10 at the notebook-tablet-seat-evidence review, PRE at base
  ec706cf: `scripts/uinput-mouse.py:52` builds `_ior(60, 64)` but the kernel defines
  UI_GET_SYSNAME at nr 44 (`/usr/include/linux/uinput.h:161`,
  `_IOC(_IOC_READ, UINPUT_IOCTL_BASE, 44, len)` — no 'U' nr 60 exists, UI_GET_VERSION
  is 45), so the primary resolve path always ENOTTYs and the script works only through
  its fallback — and had it succeeded it would print a nonexistent
  `/dev/input/inputNN` devnode; medium): set nr 44 as the t3 rig already does
  (`scripts/uinput-tablet.py:103`, branch zcode/task/notebook-tablet-seat-evidence)
  and verify the resolved eventNN node. Source:
  `.zcode/memories/lumen-notebook-tablet-seat-evidence.md`. **Closed 2026-12-18** (branch
  `zcode/task/uinput-mouse-sysname-ioctl`): UI_GET_SYSNAME is nr 44 and the success
  branch resolves the sysname to its event node; pinned in tests/smoke_harness.sh by
  `uinput-mouse.py — UI_GET_SYSNAME is the kernel's request; a sysname resolves to its
  evdev node` (red with nr 60); verified live on the notebook (`/dev/input/event17`).
- [x] **The wlr-virtual-pointer-v1 port has no seat evidence — its gate is BLOCKED and
  the changed surface has never been driven on the seat** (found 2026-12-10 at the
  port-virtual-pointer-onto-main gate: branch `zcode/task/port-virtual-pointer-onto-main`,
  base `85c24ce`, tip `fc57292` since the 2026-12-18 docs closeout (+1 docs commit,
  3 files: ADR-007 Part 6, README text, manifest comment; code gate evidence still
  at `9bbb502`), unmerged/unpushed; both brokered
  smokes ran final-tree binaries but failed environmentally — "no 'Lumen Inject Mouse'",
  every injection errored, every drag scenario n=0 motions, app-smoke VERDICT FAIL with
  the compositor itself clean — and no smoke row or probe run exercises
  zwlr_virtual_pointer: the new `lumen-probe virtual-pointer` subcommand was never
  invoked; low — the change is unit-correct: 61/0 in-process with counterfactual-proven
  origin gates, bench 0 FAIL): restart the injection rig ("Lumen Inject Mouse" was
  present again in /proc/bus/input/devices at record time; `scripts/uinput-mouse.py` /
  `scripts/uinput-tablet.py`), re-run drag-smoke + app-smoke on the unchanged tree at
  `fc57292` (docs-only delta atop `9bbb502`) with fresh broker tickets, and drive
  `lumen-probe virtual-pointer` against a live compositor; then re-gate. Source:
  `.zcode/memories/lumen-wlr-virtual-pointer-port.md` and
  `.zcode/memories/lumen-adr007-part6-closeout.md`.
  **Closed 2026-12-28** — merged into main via `a391753` (refresh-and-regate-unit):
  brokered seat probe 7/7, app-smoke union-green sign-off (memory
  `lumen-refresh-and-regate-unit`). Narrower residue if ever wanted: no evidence dir of a
  live `lumen-probe virtual-pointer` run.
- [x] **The closeout-docs change lives on the port branch and its gate carried a
  phantom fix round** (found 2026-12-18 at the closeout-docs gate: branch
  `zcode/task/closeout-docs` / worktree `/home/dimmus/lumen-wt/closeout-docs` sit
  empty at base `85c24ce` — the change is `fc57292` "docs: ADR-007 Part 6…" on
  `zcode/task/port-virtual-pointer-onto-main`, where acceptance item 6 required the
  docs committed; the gate's suite line claimed "green after 1 fix round(s)" but no
  fix artifact exists anywhere — no commit beyond base, no stash, no rebuild; review
  confirmed both its findings were informational NOTEs, nothing to fix; low — the
  deviation is documented and gate-verified, READY stands): land `fc57292` with the
  port branch when the seat-evidence row above is settled — never merge the docs
  onto main separately; treat "N fix round(s)" gate wording as requiring a named
  commit/stash/diff artifact. Source:
  `.zcode/memories/lumen-adr007-part6-closeout.md`.
  **Closed 2026-12-28** — landed: `fc57292` rode the port branch into main via merge
  `a391753` — never merged separately, exactly as prescribed.
- [ ] **Gate packets must record the current suite's fresh A/B profile, never a superseded
  task's tolerance record** (found 2026-12-22 with gamma-integrate; pre-existing; low): the
  acceptance cited t1-era "ctest 164/165, sole failure test_protocol_conformance
  (session-lock rows)", but on main `26c14df` the suite is 167 tests (`-LE bench`) with 4
  deterministic A/B-identical failures — test_shell_bridge (Failed), test_protocol_conformance
  (now SEGFAULT, at base too), test_window_protocols, test_pointer_protocols (fresh base A/B
  in /home/dimmus/lumen/build/test-ab, identical set and modes) — and the packet's
  "baseline green"/"green after 1 fix round(s)" verified lines contradicted their own captures
  (evidence/2026-12-22-gamma-integrate/ctest-{baseline,baseline-rerun,round1}.log all read
  "4 tests failed out of 166/167"); the "1 fix round" had no round-0 artifact (the three fix
  commits are t1's own, 2026-12-21). Fix shape: every gate states its own fresh base A/B
  numbers; a validator greps each cited capture for its ctest summary line and refuses
  contradictions. Source: `.zcode/memories/lumen-gamma-integrate.md`.
- [x] **Ticketed seat smokes still owed on the gamma delivery trunk
  `zcode/task/gamma-integrate` (`086fb85`)** (found 2026-12-22 with gamma-integrate;
  pre-existing; low): the classifier derives required smokes (modules/lx.drm is in
  SEAT_SURFACE), but the branch holds none — t1's attempts were exit-2 COULD-NOT-RUN
  unticketed (INVALID per .zcode/skills/lumen-seat SKILL.md:15-16), this packet again
  recorded two exit-2 smoke rows with no log and no `seat-lock: acquired … ticket=` line
  anywhere in the worktree, and at gate time the user's live compositor (pid 509228) held
  the seat. Landing of t1 + wire layer + seat evidence as one delivery stays blocked on it.
  Fix shape: at a free-seat window (see the stopped-desktop row above) run drag-smoke +
  app-smoke through scripts/seat-lock.sh with LUMEN_BUILD_DIR=build/test in
  /home/dimmus/lumen-wt/gamma-integrate, capturing logs and ticket lines, then re-gate.
  Source: `.zcode/memories/lumen-gamma-integrate.md`,
  `.zcode/memories/lumen-drm-gamma-commit-path.md`.
  **Closed 2026-12-29** — the delivery trunk landed with the evidence taken at its
  integrated tip `119d758` (gamma chain + main): suite 173/173, drag-smoke PASS,
  app-smoke PASS (tickets in the verdicts; warnings = the documented environmental set;
  rig from the current script at event16, LUMEN_SMOKE_SCALE=1). Evidence:
  `../lumen-wt/gamma-delivery-trunk/evidence/2026-12-29-gamma-delivery-trunk-seat-evidence/`.
- [ ] **The session-unsafe protocol family's red set is logind-session-state dependent — gate
  acceptances must cite fresh same-day A/B numbers, never a fixed red parenthetical** (found
  2026-12-22 with gamma-delivery-trunk; pre-existing; low): the card's acceptance said "the
  four deterministic reds", but the delivered trunk's fresh A/B measured ONE red
  (test_protocol_conformance, "Failed") on both legs — base 1/166 ≡ head 1/167, identical set
  across all five captures in /home/dimmus/lumen-wt/gamma-delivery-trunk/evidence/
  2026-12-22-gamma-control/ — because the user's active logind session greens the family
  (test_protocol_bind, test_shell_bridge, test_window_protocols, test_pointer_protocols);
  `sudo loginctl activate` flips them with zero code edits (attribution in
  `.zcode/memories/lumen-panel-t1-closeout-land.md`), and conformance's failure mode itself
  flips (SEGFAULT 2026-12-21, Failed 2026-12-22). Fix shape: acceptances and tolerances name
  the family, not a count, and every gate records its own fresh A/B (the packet-integrity row
  above); gamma gate records for this day cite 1/166 ≡ 1/167 {test_protocol_conformance}.
  Source: `.zcode/memories/lumen-gamma-delivery-trunk.md`.
- [x] **The main checkout's tests-enabled build tree `/home/dimmus/lumen/build/test` is
  unbuildable — build.ninja truncated, ninja aborts on an internal assertion** (found
  2026-12-22 during gamma-delivery-trunk's review base leg; pre-existing; low):
  `cmake --build /home/dimmus/lumen/build/test` (-j2 and -j4) dies with ninja 1.13.2
  `build.cc:435 Plan::RefreshDyndepDependents Assertion 'edge && !edge->outputs_ready()'
  failed. Subprocess aborted`, and `ninja -n` warns "premature end of file; recovering" — so
  "no work to do" binary-currentness proofs are impossible there (the review fell back to
  indirect proofs: clean tree, binaries postdating the last product commit, no test_drm_gamma
  in the base build). Worktree builds are unaffected. Fix shape: move `build/test` aside and
  re-run the §10 recipe (`cmake --preset release -B build/test -DLUMEN_BUILD_TESTS=ON` +
  build); until repaired, treat the main checkout's build/test as untrusted for
  currentness checks. Source: `.zcode/memories/lumen-gamma-delivery-trunk.md`.
  **Closed 2026-12-28** — premise gone: `ninja -n` in build/test now plans cleanly past
  the dyndep assertion (only the CMake glob re-run remains); the tree is trusted again.
- [x] **A button's click-activation works exactly once per button per run on the live seat —
  every later click on the same button is delivered but never activates** (found
  2026-12-22 in lumen-video-executable's seat smokes, attempts 2–8 of
  `/home/dimmus/lumen-wt/lumen-video-executable/evidence/2026-12-22-lumen-video-executable/`;
  pre-existing in lx.ui.host/compositor code the task did not touch; medium): release-over-pressed
  activation fires once, then the same button dead-ends while the wire keeps delivering
  (host router counted buttons=22 = 11 clicks × press+release at LUMEN_LOG=debug, attempt 5);
  sliders (press-driven) keep working, and the headless repro over the real tree PASSES
  (tests/test_video_ui.cpp `second_click_on_the_relabeled_button_activates_headless`), so the
  gap sits between `input_router::on_pointer`'s `root_->pointer_button()` and the engine's
  release-over-pressed activation on the seat path — lx.ui.host or the compositor. lumen-video
  shipped with it worked around (first click per control, pause last, exit via
  `lumen-ctl action window.close`); fixing it requires a modules/ change. Repro instruments:
  the player's 2 s input-stats debug lines + the headless repro test as the engine-innocence
  pin. Source: `.zcode/memories/lumen-video-executable.md` +
  `lumen-video-executable-closeout.md`.
  **Closed 2026-12-28** — root-caused and landed: merge `65fd857` + fix `4387dad`
  (fixed-width strip cells) + discriminator `cc67084`, all in main; seat repro 7 clicks →
  7 activations (memory `lumen-t1-click-once-anomaly`).
- [ ] **The cppm consolidation's renamed .cppm files carry base clang-format debt as added-file
  whole-body flags — diff-hygiene exits 1 on the branch and the debt has no format pass of its
  own** (found 2026-12-28 in review+gate of `zcode/task/cppm-noncompositor` (49278fb);
  pre-existing carried debt, not introduced lines; low): `scripts/diff-hygiene.sh a34d3ba` on
  the branch exits 1 with one whole-file-rewrite flag (modules/lx.shell.panel/items.cppm,
  +1659/-0 of 543 lines) and 37 files "clang-format disagrees" (gate recount 38); the
  reviewer checked every flagged line greps verbatim into its base counterpart
  (`git show a34d3ba:<counterpart>`) — zero NOT-IN-BASE, e.g. swapchain.cppm's 61 flagged
  lines all present in base swapchain.cpp/.cppm. The 2026-12-03 closure of the whole-file-debt
  row above (1114ab6) made the script judge touched lines only on MODIFIED files, but a
  rename's .cppm counterpart is an ADDED file to the script — whole-body check — so the base
  debt re-homed by the renames surfaces as one wall of flags. Since .clang-format is the style
  contract (AGENTS.md §4.4), the debt deserves a dedicated pass rather than permanent exit-1
  noise. Fix shape: one whole-tree reformat commit (or per-module format passes) after the
  consolidation lands; format-only diff, ctest green, no hunk touching compiled semantics.
  Compositor half re-measured 2026-12-29 (`zcode/task/cppm-compositor-consolidation`
  d84eb95, review): `scripts/diff-hygiene.sh 8d0e3e6` exits 1 with the same class —
  capture_engine.cppm whole-file-rewrite (+1457/-0 of 538) plus 62 files/1102 flagged
  lines under modules/lx.compositor, every flag in-base (1081) except the 21 added
  `import lx.compositor;` lines flagged only because they sit before the base .cpp's own
  double blank (evidence hygiene-tip-adjacent-proof.txt: all 21 clean once collapsed);
  zero NOT-IN-BASE, no carried line reformatted.
- [ ] **`test_protocol_conformance`'s harness never dispatches DRM page-flip events — the
  stable session-lock failure family on the real card is a TEST-HARNESS defect, not a
  compositor one** (found 2026-12-28 by the lumen-perf gated-change run dwfrun-2f27dc6c,
  fixer-verified root cause, NOT fixed; medium; evidence in
  `.zcode/memories/lumen-perf-elementary-bench.md`): the harness runs no event loop, so
  kms dispatch is never reached (only compositor_impl.cpp:3276-3283,
  finish_display_resume :7123 and the UI-executor post :7667-7671 call it — the test
  calls none), the first flip stays pending, commit_output returns "deferred" for every
  later frame (:12371-12373 — a LUMEN_LOG=debug run logged commit=deferred 54,134x vs
  commit=content 1x), ever_lit set once (:12467) keeps output_dark (:7433-7446) false,
  and "locked" only emits when a locked frame presents (:6776-6778, :11553-11555,
  advance_lock :7462-7473). A one-line harness switch to `cfg.virtual_outputs =
  "1920x1080"` was validated 3/3 (0 lock failures) but rejected as a coverage regression
  — it moves the only real-KMS conformance coverage onto the headless path (binding
  no-headless-verification rule). Fix shape: dispatch flips in the harness (wire the kms
  dispatch into the test's loop), or take an owner policy decision on the
  virtual_outputs switch; until then the stable family (row sets vary 7↔8 run-to-run)
  stays the known_red the gates tolerate.
- [ ] **`scripts/seat-lock.sh`'s preflight misses the lumen-dm/lumen-session comm names —
  `status` said "ok: no compositor, no smoke" while the split-vt greeter was live on
  tty3** (found 2026-12-28 during the lumen-perf gated-change run; low; evidence in
  `.zcode/memories/lumen-perf-elementary-bench.md`; the second recorded seat-lock.sh
  preflight defect, after `.zcode/memories/lumen-seat-lock-ppid-parse.md`): the
  preflight's /proc comm pattern matches only lumen-compositor, while the live processes
  are comm "lumen-dm"/"lumen-session" (an earlier session also left a root
  uinput-mouse.py injector running) — seat evidence jobs can pass the preflight on a
  host whose seat is actually held. Fix shape: add the DM/session comms to the
  preflight's compositor-detection pattern (the preflight has exactly one
  implementation, scripts/seat-lock.sh) before trusting "no compositor" on a lumen-dm
  host.
- [ ] **tests/test_memory_pressure_cascade.cpp's ten compositor_impl line pins and
  docs/invariants.md:30 cite the wrong code — already wrong at base 8d0e3e6, only shifted
  +1 by the cppm consolidation** (found 2026-12-29 in review of
  `zcode/task/cppm-compositor-consolidation` d84eb95; pre-existing staleness the task
  knowingly carried; low): the 6 comments (:4, :14, :19, :28, :33, :83) and the 4 printed
  provenance strings (:399, :426, :428, :430) say the pressure handler is
  compositor_impl.cppm:2643-2650 and that start() registered it at :10281; invariants.md:30
  pins the private pool at :1007. At tip those lines are `wm_.cancel_for_pause()` /
  pointer-button dispatch (:2643-2650), `compositor::~compositor() {` (:10281) and a
  `setup_config` declaration (:1007); the real sites are the
  `log_memory.warn("critical pressure … evicting caches` at compositor_impl.cppm:3149,
  the `set_pressure_handler` registration at :11066 and `shm_upload_pool shm_pool_{};` at
  :1141 (base −1 each). Fix shape: re-anchor all eleven pins by grepping those three real
  lines in the .cppm and rewriting by reading, never arithmetic — and say next to each pin
  what it names, so the next file move updates them by meaning.
- [ ] **scripts/check-layer-graph.py scans only .cppm/.cpp — `.cc` implementation units
  are invisible to the "machine-checked" layer graph while AGENTS.md §4.1 now blesses the
  category** (found 2026-12-29 in review of the cppm-compositor consolidation;
  scripts/check-layer-graph.py:86 `if not fname.endswith((".cppm", ".cpp")):`; pre-existing
  for the six lx.wayland.client/lx.ui.host `*_impl.cc`, now a seventh —
  lx.compositor/control_impl.cc; low): `python3 scripts/check-layer-graph.py` prints "281
  files, 815 import edges … all imports resolve" and never opens a `.cc` unit, so an
  upward `import lx.*` inside one would pass unchecked (AGENTS.md §3.1 claims the rule is
  machine-checked). No known bad edge today — control_impl.cc is an R100 rename of
  control.cpp, which the checker did scan at base. Fix shape: add `.cc` to the suffix
  tuple (one line) plus a guard that every `.cc` under modules/ is one of the disclosed
  units (AGENTS.md §4.1 names lx.wayland.client, lx.ui.host, lx.compositor's
  control_impl.cc), so a new `.cc` cannot slip past both the checker and the convention.

## Host-limited gates (ADR-010; VM cannot close these)

- [x] **Vulkan capture green** (replaces the portal task, owner decision 2026-11-14) —
  closed 2026-11-23 (reconciliation; closing note at the end of this row). The ask as
  written then: make
  the Vulkan composite path serve what its GL/CPU siblings do, so the app-smoke rows that
  now WARN naming the gap turn into real PASSes — the SIGUSR1 debug read-back (GL path
  only, `compositor_impl.cpp` `write_screenshot`): S2 T4 T7 L2 L3 Q4 O2 O6 M1 N6 Y1 and
  Z1; window (toplevel) capture (refused in `wire_capture.cpp` `create_session`): Y2 Y5
  Q6, Z6, Z7; capture dma-buf buffers (GL-only, same file): Y4 `into dmabuf`. The harness
  half closed 2026-11-14 in `smoke-bench-harness-green` (host-aware geometry, injector
  pixel-exactness, REL-capable virtual mouse, the backend-limited WARNs and the A/B
  evidence under `evidence/2026-11-14-ui-bench-ab/`).
  **Closing note (2026-11-23; delivered 2026-11-15, on main):** the Vulkan composite path
  serves its GL/CPU siblings' capture — SIGUSR1 read-back (`write_screenshot` via a
  one-shot pooled `read_back`), window capture through the un-gated
  `ext_foreign_toplevel_image_capture_source_manager_v1`, capture dma-buf — all in
  `lx.gfx` behind `void*` interfaces; the rows that WARNed naming the gap are real PASSes
  (notebook app-smoke 177/0/0). Record: `.zcode/memories/lumen-vulkan-capture-green.md`
  (gate READY after two NOT_READY rounds). On main by content: the capture-manager symbol
  in `wire_capture.cpp`, `wire_install.cpp`, `wire_foreign_toplevel.cpp` and
  `lx.portal/desktop.cpp` with the branch tip's counts, `read_back_wait_fence` /
  `vkCmdCopyImageToBuffer` in `lx.gfx/vk_renderer.cppm`, `test_vk_capture` registered in
  `CMakeLists.txt`.
- [x] **Frame-callback / repaint-lead misses for fast-answering clients** (2026-11-03
  found, 2026-11-04 fixed): a wl_surface.frame-driven client answering in ~0.1 ms got
  46–53 fps with ~25 % of frames a period late, while ticks cost 0.4 ms and health said
  0 missed. Root cause was NOT the client-answer adaptation: (1) the aim/health pairing
  kept one slot, overwritten by the next tick before a slow frame's flip landed — the
  late frames were invisible to health and to any feedback; (2) the repaint lead had no
  whole-path feedback (render-thread wake + commit submission + kernel latch slack).
  Fixed by the four-entry aim ring in `output_ui` (health sees the misses again) and
  `repaint_scheduler::observe_commit_late` (a late flip feeds commit-vs-aim distance +
  step into the lead, windowed peak, converging in one miss). Verified: 6× pres-probe
  runs 59.81–59.89 fps, 1 late/200, sd 1.2 ms; vkmark fifo unchanged (60.00, sd 0.00);
  134/134 ctest; drag-smoke PASS (window-move median 16.8 ms, gate 18.7 — the honest
  lead costs ~4 ms against the broken-state 12.7, still ahead of weston/sway's 22/33).
- [x] **"Console fbcon not re-armed after a session exit on i915"** (2026-11-03 raised,
  2026-11-04 resolved — not a compositor bug): the restore was correct all along
  (`kms_pipeline::~kms_pipeline` SetCrtc of the saved console fb returns 0; the plane is
  back at fb 94 within ~2 s of logout, verified by parallel polling and a manual
  run-desktop session). The failing check was session-smoke's driver detection: it ran
  `modetest -M vmwgfx`, and the first two host-generic rewrites read the wrong sysfs
  node (the connector's `device` names the card, a drm_minor whose uevent has no DRIVER
  line; the PCI device is the card's `device`). Fixed with `drm_driver()` resolving
  `readlink -f $connector/device` + `/device/uevent`; session-smoke 24/24 PASS on
  hardware since.
- [ ] **G2 p95**: S2 301-node panel clock frame — p50 passes (95 µs), p95 490–540 µs vs 150 µs
  budget; biggest lever is reshaping the clock label. (ADR-010 §8 says host wake jitter.)
- [ ] **G7 cold on GL**: p95 135–156 ms vs 150 ms budget — driver cost (EGL + Mesa compiles +
  fontconfig ≈103 ms), Lumen ≈5 ms; no GL program binaries on SVGA3D; build-ahead measured
  and rejected.
- [x] **G11 frame rule** (no frame > 2× median) — VM jitter; passed on a quiet host.
  **Closed 2026-12-28** — nothing actionable left on this host (the row's own text: passes
  on a quiet host; no VM-side action exists).
- [ ] **Explicit sync on the wire** untested: no syncobj manager headless, no timeline
  syncobjs on vmwgfx. Needs hardware.

## Notebook (`iritur`) checks

- [x] Notebook `ui-bench` baselines committed (2026-11-03): `iritur-08fd3c-{none,cpu,gl,
  vulkan,client-cpu}.json` — hasvk Vulkan is a hardware backend there now, no longer
  "vulkan-software". The GPU tests take the connected card's render node
  (tests/render_node.hpp; `LUMEN_TEST_RENDER_NODE` overrides).
- [x] Hardware Vulkan numbers landed (Broadwell hasvk, Mesa 26.2 reports 1.3.354 — the
  floor passes; `Vulkan composite path active` verified on the eDP): vkmark immediate
  686–937 FPS / fifo 60.00 sd 0.00, drag-smoke G6 move median 12.7 ms with a measured
  0.8 ms gpu fence leg (rendering-performance.md). The eDP panel is not host_image_copy
  capable, so that upload path stays unmeasured on this host.
- [ ] PRIME offload (PR #71): an app launched "using discrete GPU" should report the
  GTX 950M (look for `shell.apps` "GPUs:" lines). switcheroo-control is not installed.
- [ ] Thread-scheduling tiers re-measure (reverted on GL) and fence-deadline effect —
  now measurable on hasvk/i915.
- [ ] Hyprland in the startup comparison: 0.57 wedges before its IPC socket exists when
  launched from SSH (`start-hyprland` wants a real tty); weston/sway compare fine.
  Needs a console-launched run by the user (`~/lumen-compare`, pres-probe).

## Parked (one fix round each, or waiting for a port)

- [ ] **GL reset recovery** (raise-the-bar S2, reverted): capture cursor lost after reset.
- [ ] **Rounded corners / window shadows** (raise-the-bar F1, reverted): radius 30–32 masked
  client top corners; GL zeroed arrays per draw.
- [x] **Shell background render cache + loop order** — **Closed 2026-12-28, nothing to
  port**: WIP `c8d4499` and branch `claude/shell-first-paint` no longer exist as objects
  (verified 2026-12-28); if the feature still matters it must be re-derived from scratch.
- [ ] **Tiling unbuilt** (ADR-012 trade-offs): pointer-drag split resize, orientations,
  monocle/dwindle.
- [ ] Non-text drag-and-drop with a real app on the real display (uri-list/icon/ask shipped
  and smoke-tested only).

## Do not re-open without new evidence

highp shaders, frozen test clock, malloc replacement, SDR-through-sRGB-view, GL build-ahead,
shell-side tiling, area-filter cost at non-integer render scales — see
`.zcode/skills/lumen-decisions/`.
  **SOLVED 2026-12-05 — root cause: a flex-anchoring bug in the panel's own tree, not the
  engine.** The build_ui repro extension (branch `zcode/task/t2-panel-buildui-hover-repro`,
  gated run dwfrun-49e0dff1, merged ff at `746a8cb` and pushed) drove the real
  `build_ui`/reducer pipeline hermetically and reproduced the divergence on the first run:
  `strip_group` (`modules/lx.shell.panel/items.cpp:228`) wrapped each item's cells as an
  in-flow 100%-width flex item; two wrappers split the root's 1280px row 50/50 and the task
  cells' surface-absolute insets re-anchored to the wrapper's origin (+640px) — paint placed
  the cells at +W/2 while the hover resolve hit-tested the committed boxes. Fix `0658762`:
  the group is absolute at (0,0), 100%×100%. The repro (13 checks, cpu AND vulkan tiers)
  pins the corrected tree: painted cells == committed boxes, cursor resolve 1→4, press fires
  `action task(0)`. **Seat acceptance 2026-12-05** (`evidence/2026-12-05-m2-fix-seat-regate/`,
  six brokered rounds at `746a8cb`, tickets per round, machine idle): **M2 PASS — 240/240 ×3,
  p50 0.47–0.48 ms / p95 0.50 ms** (gate: within +0.5 ms/+2 ms of the default's 0.50–0.51 /
  0.53–0.54 — the opt-in strip is now marginally faster); **M3 measured**: opt-in 510–516
  µs/frame vs default 576–584 — the favorable side of the A/B, but ABOVE the ADR's absolute
  314 µs gate on the whole-process-schedstat basis (which the default also exceeds: the 314
  number derives from the ui-bench in-process basis — a basis mismatch to resolve, not a
  regression); M5 opt-in 11.6–12.0 ms, default 14.0–14.4 (pass); M1 pass; M4 0 everywhere
  except once 4 (optin-r2 panel — the known single-digit swing family, above the gate's
  "at most 2" letter; flagged, not hidden). The press-path poke row below was closed
  2026-12-08 with the t1 strip damage-scoping fix (commit 0f8fc4d on
  zcode/task/t1-strip-damage-scoping).
- [x] **`lumen-settings`' panel-service toggle proceeds to StartUnit/StopUnit even when the
  preceding Varlink `io.lumen.Compositor.Reload` fails** (found 2026-12-08 in review of
  the panel-service-switch landing, `executables/lumen-settings/ipc.cppm:243-285`: the
  reload failure is warned but the unit action runs anyway; on RE-enable this spawns a
  panel into the compositor's STALE accepted bytes — enable=false — which exits 0 cleanly
  so `Restart=on-failure` keeps it stopped, and the later inotify debounce reload does
  not restart it: the panel stays OFF while the UI shows "enabled" until the user
  toggles again — the exact debounce race the reload exists to close; medium):
  `sd_varlink_call` is synchronous and the compositor answers the Reload only after the
  generation is applied (compositor_impl.cpp:5237-5265), so a failed reload means the
  stale bytes WOULD have been served. Fix shape: abort (or defer to the inotify
  debounce) the unit action when the reload call fails or replies not-applied on
  re-enable. Recorded from the reviewer's verdict on the landed
  panel-service-switch feature (review: sound, no blockers). **Closed 2026-12-18** (branch
  `zcode/task/settings-reload-failure-aborts-unit-action`): re-enable aborts StartUnit
  unless the compositor confirmed the reload (`applied`); disable still stops
  unconditionally; pinned by `settings_panel_service_start_needs_an_applied_reload`.
