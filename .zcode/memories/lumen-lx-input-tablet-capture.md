---
name: lumen-lx-input-tablet-capture
description: "2026-12-09 notebook iritur task lx-input-tablet-capture (zcode/task/lx-input-tablet-capture, e4874fd..3e64392 on base 6e76072, 5 files +590/−4, gate READY at 3e64392, merge pending): lx.input handles LIBINPUT_EVENT_TABLET_TOOL_{AXIS,PROXIMITY,TIP,BUTTON} + TABLET_PAD_{BUTTON,KEY,RING,STRIP} (DIAL behind LUMEN_HAS_LIBINPUT_PAD_DIAL, host libinput 1.32.0 compiles it) into tablet_tool_event/tablet_pad_event/tablet_device_info via three new sync allocation-free event_sink callbacks (null by default — no consumer yet, seat-invisible by design); tablet-only devices join devices_ as class other; tablets_ tracks in-proximity/pressed-button neutral state cleared on DEVICE_REMOVED and carried through the move ops; libinput 1.26+ header has NO TOOL DOWN/UP and NO pad MODE-SWITCH event type (libinput.h:902-972/989-1025) — tip rides tablet_tool_event::tip, modes ride per-event group/mode; evidence: registry 166→167 (+test_input_tablet 7/7), ticketed uinput pen+pad probe 'tablet capture works end to end' (tablet_added=2, 24 tool + 8 pad events, probe-out-fresh.log), input-smoke A/B identical (A=/tmp/base-tree-lxinput, B=worktree), drag+app smokes PASS — probe+A/B captured under evidence/-finish/, smoke captures still in git-ignored worktree dirs; round-1 NOT_READY (998e237's own clang-format miss, stale uinput holder) fixed by 3e64392 + holder restart; review noise 5/5/0+1"
summary: "lx.input tablet/pad capture e4874fd..3e64392 READY: 3 sync null-default sinks, libinput has no TOOL DOWN/UP/MODE-SWITCH; uinput probe + brokered smokes PASS; merge pending; noise 5/5/0+1"
modules: lx.input, tests, cmake
topics: tablet, libinput, uinput, event-sink, seat-smoke, gate-ready, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-09 on notebook iritur (i915+nouveau per AGENTS §10, libinput 1.32.0):
`zcode/task/lx-input-tablet-capture` in `/home/dimmus/lumen-wt/lx-input-tablet-capture`,
base `6e76072`, commits `e4874fd` (feat) → `8538575`/`998e237` (fixes) → `3e64392`
(style-only reflow), worktree clean. Gate **READY** at candidate `3e64392` — round 1
was NOT_READY (three legs, fixed below), the finish round closed every one; the branch is
NOT merged into main as of this update (my `git merge-base --is-ancestor
zcode/task/lx-input-tablet-capture main` fails): landing (merge + push + merged-tree
re-gate per Positive-work-lands) is authorized and pending.

- **What was built** (5 files +590/−4: `CMakeLists.txt`, `cmake/LumenPlatform.cmake`,
  `docs/api/README.md` lx.input row only, `modules/lx.input/lx.input.cppm` +469,
  `tests/test_input_tablet.cpp` +107): `input_manager::handle_event` handles the tool
  and pad event families (struct field detail in the description above), delivered
  synchronously and allocation-free through three new `event_sink` callbacks
  (`tablet_tool`, `tablet_pad`, `tablet_added`), each defaulting to null. Tablet-only
  devices join `devices_` at DEVICE_ADDED as `device_class::other` (`configure_device`
  skips pointer config); a `tablets_` table tracks neutral state (in-proximity tools,
  pressed pad buttons), swap-erased on DEVICE_REMOVED beside `absolute_`, `998e237`
  carries it through the move ctor/assign; suspend stays neutral via `drain()`.
- **Decisions/deviations, all declared in the commits:** (1) PAD_KEY handled beyond the
  card list — completes the pad family. (2) The card's "TOOL DOWN/UP" and "PAD MODE
  SWITCH" are **not libinput event types** (header read: tool block
  AXIS=600/PROXIMITY/TIP/BUTTON only, `libinput.h:902-972`; pad block
  BUTTON=700/RING/STRIP/KEY/DIAL, `:989-1025`) — tip rides `tablet_tool_event::tip`
  (`lx.input.cppm:1183-1190`), modes ride per-event group/mode from
  `libinput_event_tablet_pad_get_mode_group` (`fill_pad_group`, `:655-663`); do not
  hunt for DOWN/UP/MODE-SWITCH handlers. (3) `compositor_impl.cpp` deliberately
  untouched — callbacks stay null (the zero-init test pins this); capture is
  seat-invisible until a `zwp_tablet_manager_v2` consumer lands. (4) The libinput
  parsing is **not unit-testable** (`libinput_event` opaque) — `tests/test_input_tablet.cpp`
  covers libinput-free contracts only (7 tests); the functional proof is the uinput probe.
- **Build/test evidence** (captures: worktree `evidence/2026-12-09-lx-input-tablet-capture/`,
  seven ctest logs): registry 166 → 167, delta exactly `test_input_tablet` (registered
  `CMakeLists.txt:1279-1285`, suite #67); new test 7/7 and
  `ctest -R "layer_graph|test_input_tablet"` 2/2 (I ran both this session);
  `scripts/diff-hygiene.sh 6e760722…` exit 0 and `git clang-format --diff` clean (I ran
  the hygiene check; round 1 it exited 1); suite on final HEAD: 162 run, 1 failed — the
  pre-existing `test_protocol_conformance` 7/242 session-lock cases, byte-identical at
  base and tip (sixth sighting, TODO :934), so green holds only under the `known_red`
  tolerance; recompile emits only the pre-existing GCC-16 `is_trivial_v` family
  (20 instances, `inplace_vector:853`).
- **Seat evidence (brokered; probe + A/B under `evidence/…-finish/` with PROVENANCE.txt):**
  (a) fresh uinput pen+pad probe against the final tree (`tablet-probe/probe-out-fresh.log`,
  ticket `…232319-259778-13881`, 23:23 — libs mtime 23:06 postdate commit 3e64392
  23:00; readelf NEEDED `liblx.input.so.0.3`): `tablet_added` ×2 with correct
  descriptors (tool vid=0x6e75/pid=0x0fab with devnode+syspath; pad buttons=6 rings=1,
  one mode group), 24 tool events (8 axis matching injected x/y/pressure/tilt with
  changed flags, 6 tip down/up, 8 proximity incl. pen→eraser swap, 2 BTN_STYLUS) +
  8 pad events (4 buttons, 4 ring), "VERDICT: tablet capture works end to end".
  (b) `scripts/input-smoke.sh` A/B (tickets `…212150-105338-16651` A,
  `…212222-110607-20676` B; compositor-log identities A=/tmp/base-tree-lxinput/build,
  B=worktree build/test): identical verdicts, identical counts (keyboard.enter=1
  key=10 modifiers=1 motion=10 button=2), wev streams identical modulo time/serial —
  the no-degradation gate holds; arms ran post-feature pre-fix (21:21–21:22),
  disclosed in PROVENANCE.txt, final tree covered by (c). (c) Re-run smokes:
  `drag-smoke-logs/run.log` (ticket `…231033-241662-27628`) and
  `app-smoke-logs/run.log` (ticket `…231053-242430-18426`) both VERDICT: PASS, 0
  ERROR/FATAL (drag: 0 WARN; app: 4 script-classified GTK warnings).
- **Fuckups and fixes:** (1) `998e237` introduced a clang-format disagreement in its
  own move-ctor init list and the reviewer's mandated reformat commit was initially
  never made → gate NOT_READY on hygiene; fixed by `3e64392`, byte-identical to the
  `git clang-format` demand (matching blob hashes), +11/−5 formatting-only. (2) Round-1
  smokes FAILED environmentally on a stale uinput holder (event2 without "Lumen Inject
  Mouse", event3 without REL_X/REL_Y — another dbus52 stale-rig strike,
  [[lumen-adr014-shell-dbus52-tray-gate]]); restarting the holders produced clean
  brokered passes — environmental, not code. (3) The broker correctly refused the
  concurrent input-smoke re-run while another session held the seat
  (`input-smoke-A/outer.log`: "preflight failed inside the lock — the seat is
  contaminated by an unbrokered job") — kept as incident evidence. (4) Evidence-in-/tmp
  struck again (Rule proposal below): the finish round copied probe+A/B under `evidence/…-finish/`,
  but the passing smoke captures remain in git-ignored `drag-smoke-logs/`/`app-smoke-logs/`,
  unmentioned by PROVENANCE.txt.
- **Residuals, disclosed and within the card's Phase-0 scope:** pad KEY/STRIP/DIAL
  dispatch, the DEVICE_REMOVED `tablets_` reset, the suspend-drain interplay and the
  move-ctor carry have unit-default + code-read evidence only (the uinput injector
  emits none of those kinds; its pad has no dial axis, so dials stay unexercised even
  though host libinput 1.32.0 compiles the branch). READY carries the owner
  sign-off `known_red` set {test_protocol_bind, test_shell_bridge,
  test_protocol_conformance, test_window_protocols, test_pointer_protocols}; of those
  only test_protocol_conformance was actually red in the gate run.
- **Review findings on the code (both fixed, both low):** `tablet_entry.in_proximity`/
  `pressed_buttons` were write-only → `8538575` marks them reserved until the
  compositor's cancel-drawing task lands; the move ctor/assign dropped `tablets_` → `998e237`.

**Why:** the module captured correctly (probe-proven) yet round 1 still failed the gate on a
formatting-only miss and a stale injection rig — each independently blocks READY — and /tmp-held
evidence converts proof into author claims: gate-cited evidence must resolve under `evidence/`.

**How to apply:** for the tablet consumer task — the sinks are the only integration
point (assign `tablet_tool`/`tablet_pad`/`tablet_added`; do not touch lx.input's
libinput connection), tip is not a separate event, pad mode is per-event group/mode,
dials need `LUMEN_HAS_LIBINPUT_PAD_DIAL` + a pad with a dial axis. Before landing: the
merged tree must be re-gated (branch tip `3e64392`, not merged as of this update).
Related: [[lumen-adr014-shell-dbus52-tray-gate]], [[lumen-t3-unit2-find-texture-discard]]
(same known_red conformance failure, same /tmp-evidence gap), [[lumen-notebook-hw]].

Review noise: raised 5 / confirmed 5 / refuted 0 / preexisting 1 — the two code findings fixed by
`8538575`+`998e237`, one confirmed the acceptance list names nonexistent libinput event types,
one flagged the seat A/B as author-claimed (closed by the finish provenance); preexisting row =
the session-lock conformance failure (TODO :934).

Rule proposal: fourth recorded strike of cited evidence living outside `evidence/`
([[lumen-memory-pressure-green]] 2026-11-15 TSV in /tmp; [[lumen-t3-unit2-find-texture-discard]]
2026-12-08 smoke logs; this task's round-1 probe+A/B in /tmp, then its re-run smoke captures
left in git-ignored worktree dirs) — gate intake should mechanically reject cited artifact
paths that do not resolve under the worktree's `evidence/` dir (grep verify/analysis lines for
`/tmp/` and uncaptured paths, fail closed), and the smoke/seat steps should copy cited
artifacts in as their last step. The stale-rig rule ([[lumen-adr014-shell-dbus52-tray-gate]]:45
— `inject-devices.sh` fail-closed preflight) remains unlanded and is now strike 5.
