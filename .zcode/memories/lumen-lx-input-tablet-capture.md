---
name: lumen-lx-input-tablet-capture
description: "2026-12-09 notebook iritur task lx-input-tablet-capture (branch zcode/task/lx-input-tablet-capture, e4874fd..998e237 on base 6e76072, 5 files +590/−4, gate NOT_READY, never merged): lx.input handles LIBINPUT_EVENT_TABLET_TOOL_{AXIS,PROXIMITY,TIP,BUTTON} + TABLET_PAD_{BUTTON,KEY,RING,STRIP} (DIAL behind LUMEN_HAS_LIBINPUT_PAD_DIAL) into three typed structs via three new sync allocation-free event_sink callbacks (null by default — no consumer yet, so seat-invisible by design); tablet-only devices join devices_ as class other (configure_device skips pointer config); tablets_ tracks in-proximity/pressed-button neutral state cleared on DEVICE_REMOVED; the libinput 1.26 header has NO TOOL DOWN/UP and NO pad MODE-SWITCH event type (blocks 902-972/989-1025) — tip rides tablet_tool_event::tip, modes ride group/mode on every pad event; evidence: suite 166→167 registered (+test_input_tablet 7/7), ticketed uinput pen+pad probe 'VERDICT: tablet capture works end to end' (2 descriptors, 24 tool + 8 pad events) and input-smoke A/B byte-identical — but both sit in /tmp, not evidence/; gate fails three-legged: diff-hygiene exit 1 on 998e237's own move-ctor init list (the mandated reformat commit was never made), both required smokes FAIL environmentally on the stale uinput holder (event2 without 'Lumen Inject Mouse', event3 without REL_X/REL_Y — another strike of the dbus52 stale-rig rule), suite green only under known_red (test_protocol_conformance 7/242 session-lock, pre-existing, TODO :934 sixth sighting); review noise 5/5/0+1"
summary: "lx.input tablet/pad capture e4874fd..998e237 NOT_READY: 3 sync null-default sinks, libinput has no TOOL DOWN/UP/MODE-SWITCH; uinput probe PASS but /tmp-held; gate: hygiene + stale rig; noise 5/5/0+1"
modules: lx.input, tests, cmake
topics: tablet, libinput, uinput, event-sink, seat-smoke, not-ready, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-09 on notebook iritur (i915 card2 HD 5500 BDW, eDP-1 3200×1800 per
`ctest-baseline.log:217-225`): `zcode/task/lx-input-tablet-capture` in
`/home/dimmus/lumen-wt/lx-input-tablet-capture`, cut from base `6e76072`, tip `998e237`
(feat `e4874fd` 21:08 + fixes `8538575`/`998e237` 21:52), worktree clean at tip. Gate
**NOT_READY** — the branch is NOT merged into main (my `git merge-base --is-ancestor`
run fails); my own re-run of `./scripts/diff-hygiene.sh 6e760722…` at HEAD exits 1 with
"clang-format disagrees on touched lines in: modules/lx.input/lx.input.cppm". Evidence
captures: the worktree's `evidence/2026-12-09-lx-input-tablet-capture/` (six ctest logs).

- **What was built** (5 files +590/−4: `CMakeLists.txt`, `cmake/LumenPlatform.cmake`,
  `docs/api/README.md` lx.input row only, `modules/lx.input/lx.input.cppm` +469,
  `tests/test_input_tablet.cpp` +107): `input_manager::handle_event` now handles the
  tablet tool types AXIS/PROXIMITY/TIP/BUTTON and pad types BUTTON/KEY/RING/STRIP (DIAL
  guarded by the new `LUMEN_HAS_LIBINPUT_PAD_DIAL` — libinput 1.26+), translating into
  `tablet_tool_event` (per-event tool identity + per-axis `*_changed` flags),
  `tablet_pad_event` (control index, position/source, dial delta, mode group + mode) and
  `tablet_device_info` (vid/pid, devnode/syspath, pad topology with mode groups and
  members), delivered synchronously and allocation-free through three new `event_sink`
  callbacks (`tablet_tool`, `tablet_pad`, `tablet_added`), each defaulting to null.
  Tablet-only devices join `devices_` at DEVICE_ADDED as `device_class::other`
  (`configure_device` skips pointer config, `lx.input.cppm:1442-1443`); a `tablets_`
  table tracks neutral state (in-proximity tools, pressed pad buttons) that DEVICE_REMOVED
  swap-erases beside `absolute_`; suspend stays neutral through `drain()`'s existing flush.
- **Decisions/deviations, all declared in the commits:** (1) PAD_KEY handled beyond the
  card list — completes the pad family. (2) The card's "TOOL DOWN/UP" and "PAD MODE
  SWITCH" are **not libinput event types** (header read: tool block AXIS=600/PROXIMITY/
  TIP/BUTTON only, `libinput.h:902-972`; pad block BUTTON=700/RING/STRIP/KEY/DIAL,
  `:989-1025`) — tip rides `tablet_tool_event::tip` (`lx.input.cppm:1183-1190`), modes
  ride group/mode from `libinput_event_tablet_pad_get_mode_group` (`fill_pad_group`,
  `:655-663`); do not hunt for DOWN/UP/MODE-SWITCH handlers. (3) `compositor_impl.cpp` deliberately
  untouched — the new callbacks stay null (the zero-init test pins this); the capture is
  seat-invisible until a `zwp_tablet_manager_v2` consumer lands. (4) The libinput parsing
  itself is **not unit-testable** (`libinput_event` is opaque) — per the card's honest
  limitation, `tests/test_input_tablet.cpp` covers only libinput-free contracts (7 tests:
  9 tool-type names, default states, null callbacks).
- **Test evidence:** tests-enabled registry 166 → 167 (`ctest-count-baseline.log` /
  `ctest-count-gate.log`, delta is exactly `test_input_tablet`, registered
  `CMakeLists.txt:1279-1285`, suite #67); new test 7/7; `ctest -R "layer_graph|
  test_input_tablet"` 2/2 (gate re-run); builds green at every round. The suite's sole
  failure is the pre-existing `test_protocol_conformance` 7/242 session-lock cases —
  byte-identical at base (twice) and final tree, i.e. **"no new failures", not "green"**
  (sixth sighting, TODO :934). Recompile emits only the pre-existing GCC-16 `is_trivial_v`
  deprecation family (20 instances, `inplace_vector:853`), no new kind.
- **Seat evidence (author-produced, in /tmp — NOT under evidence/):** (a) ticketed uinput
  pen+pad probe (`/tmp/tablet-probe/probe-out.log`, ticket `…213432-138733-9815`): a /tmp
  consumer linked against the worktree module, driven by a uinput pen (BTN_TOOL_PEN/
  RUBBER, BTN_TOUCH/STYLUS, ABS pressure+tilt, MSC_SERIAL) + pad (BTN_0..5, ABS_WHEEL)
  under a temporary udev rule → `tablet_added` ×2 with correct descriptors (tool
  vid=0x6e75/pid=0x0fab with devnode+syspath; pad buttons=6 rings=1, one mode group
  b:6/r:1/s:0), 24 tool events (8 axis matching injected x/y/pressure/tilt with changed
  flags, 6 tip down/up, 8 proximity incl. pen→eraser swap, 2 BTN_STYLUS) + 8 pad events
  (4 buttons, 4 ring with degrees/finger source), exit 0, "VERDICT: tablet capture works
  end to end". (b) `scripts/input-smoke.sh` A/B (base isolated in `/tmp/base-tree-lxinput`
  vs worktree): identical VERDICT "input reaches the client", identical counts
  (keyboard.enter=1 key=10 modifiers=1 pointer.motion=10 button=2), all 10 motion
  positions byte-identical — the no-degradation gate for the existing input path holds.
- **Why the gate failed (three legs):** (1) `998e237` — the fix commit carrying `tablets_`
  through the move ctor/assign (`lx.input.cppm:694-706`, `727-733`) — introduced a
  clang-format disagreement in its own init list (one member per line required); the
  reviewer's mandated reformat commit was never made, and my live re-run confirms HEAD
  still fails. (2) Both required smokes (`drag-smoke`, `app-smoke --join-seat-session`)
  ran under valid broker tickets but ended FAIL environmentally: the uinput injection
  holder was stale (drag log: pointer `/dev/input/event2` "no 'Lumen Inject Mouse'";
  app-smoke NOTE: event3 has no REL_X/REL_Y from an older `scripts/uinput-mouse.py`) —
  though both runs incidentally prove the changed tree's compositor boots, serves a full
  app-smoke and exits clean. (3) The suite's green claim
  holds only under the `known_red` tolerance (owner sign-off item) because of the
  pre-existing session-lock breakage above.
- **Path to READY (mechanical, no code defect stands):** commit the clang-format reflow
  of the move-ctor init list (`git clang-format --style=file 6e760722…`) + re-run
  diff-hygiene/build/targeted tests; kill the stale holder and restart
  `scripts/uinput-mouse.py` from this tree (setup: [[lumen-notebook-hw]]), re-run both
  smokes under fresh tickets; copy the input-smoke A/B and tablet-probe artifacts from
  /tmp into `evidence/`.
- **Review findings on the code (both fixed, both low):** `tablet_entry.in_proximity`/
  `pressed_buttons` were write-only → `8538575` marks them reserved until the compositor's
  cancel-drawing task lands (`lx.input.cppm:539-545`); the move ctor/assign dropped
  `tablets_` → `998e237`. Until the counters gain a reader the entries are
  comparison-only; the move ops are already correct for that day.

**Why:** the module can capture correctly (probe-proven) yet still not gate: a
formatting-only miss on the fix commit and a stale injection rig each independently block
READY, and un-captured /tmp evidence converts real proof into author claims. Evidence a
verify line cites must live in `evidence/`, or it does not exist for the gate.

**How to apply:** for the tablet consumer task — the sinks are the only integration point
(assign `tablet_tool`/`tablet_pad`/`tablet_added`; do not touch lx.input's libinput
connection), tip is not a separate event, pad mode is per-event group/mode, and dials
need `LUMEN_HAS_LIBINPUT_PAD_DIAL` + a pad with a dial axis (the uinput probe pad had
none, so dials remain unexercised). Before re-gating: reformat commit, fresh uinput
holder, smokes, evidence captures. Related: [[lumen-adr014-shell-dbus52-tray-gate]]
(stale-rig rule), [[lumen-t3-unit2-find-texture-discard]] (same known_red conformance
failure, same /tmp-evidence gap).

Review noise: raised 5 / confirmed 5 / refuted 0 / preexisting 1 — the two code findings
fixed by `8538575`+`998e237`, one confirmed the acceptance list names nonexistent libinput
event types (substance delivered as tip/group/mode), one flagged the seat A/B as
author-claimed; the preexisting row is the session-lock conformance failure (TODO :934).

Rule proposal: third recorded strike of evidence living outside `evidence/`
([[lumen-memory-pressure-green]] 2026-11-15 diagnosis TSV overwritten in /tmp;
[[lumen-t3-unit2-find-texture-discard]] 2026-12-08 smoke logs outside `evidence/`; here
the e2e tablet probe and A/B streams in /tmp, flagged by the gate as unverifiable) —
gate intake should mechanically reject cited artifact paths that do not resolve under the
worktree's `evidence/` dir (grep verify/analysis lines for `/tmp/` and uncaptured paths,
fail closed), and the smoke/seat steps should copy cited /tmp artifacts in as their last
step. The stale-rig strike here is covered by the standing dbus52 rule
([[lumen-adr014-shell-dbus52-tray-gate]]:45 — `inject-devices.sh` fail-closed preflight,
still unlanded, now strike 5).
