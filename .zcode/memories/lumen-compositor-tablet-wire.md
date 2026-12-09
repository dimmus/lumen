---
name: lumen-compositor-tablet-wire
description: "2026-12-10 notebook iritur task compositor-tablet-wire (zcode/task/compositor-tablet-wire, base 3e64392 = lx-input-tablet-capture tip, 49f4821..ec706cf, 13 files +3171/−1, gate READY at ec706cf, merge pending): lumen-compositor serves zwp_tablet_manager_v2 v1 (.privileged=false, pointer-protocols block, #ifdef LUMEN_PROTOCOL_TABLET_UNSTABLE_V2, wire_install.cpp:735-744; bind_tablet_manager wire.cppm:1090) — wire_tablet.cpp (1285 lines) serves all 8 interfaces (manager/seat/tablet/tool/pad/group/ring/strip) with descriptor bursts done-terminated, exactly one frame per tool batch, wlroots-order closing sequences (up + button releases + proximity_out in one frame), pad enter/mode_switch/button/ring/strip source-before-frame, set_cursor cursor-role+proximity-serial validation, inert-after-removed teardown + destructor-hook unlinking for mid-flight client death; compositor_impl hooks the three lx.input sinks and exposes inject_tablet_added/tool/pad/removed (lx.compositor.cppm:234-246); input_router gained pointer_sx/sy accessors (:246-247); tests/test_tablet_protocols.cpp 32 cases green + a lumen-probe 'tablet' mode; classifier [build, logic, render-path, seat-surface] → bench_ab required (compositor_impl.cpp is in PRESENT_PIPELINE, the card predicted otherwise) and satisfied by 4 interleaved vulkan A/B runs (the S4 +15.6% WARN noise-dispositioned: the base binary's own rerun swing −11.9% exceeds the A→B delta); review noise 5/5/0 with three real fixes landed (per-seat objects 579c265, per-event tool re-latch 09c4b0b, pad focus-follow bfe9e19); round-1 NOT_READY was a comment-alignment hygiene hold closed by 7afba3b+ec706cf; the wire on a live seat is still in-process-suite-only"
summary: "compositor tablet-v2 wire 3e64392..ec706cf READY: 8 interfaces, 32-case suite, 3 review fixes, bench A/B noise-dispositioned; live-seat wire run still open; merge pending; noise 5/5/0"
modules: lx.compositor, lx.input, tests, cmake
topics: tablet, tablet-v2, wayland-protocol, wire, gate-ready, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-10 on notebook iritur (i915+nouveau, hasvk hardware Vulkan):
`zcode/task/compositor-tablet-wire` in `/home/dimmus/lumen-wt/compositor-tablet-wire`,
base `3e64392` (tip of [[lumen-lx-input-tablet-capture]]), commits `49f4821` (feat) →
`77d16ea` (32-case suite + probe) → `665643e` (test positions the re-latch requires) →
`579c265`/`09c4b0b`/`bfe9e19` (review fixes) → `7afba3b`/`ec706cf` (comment-only style),
worktree clean. Gate **READY** at candidate `ec706cf` — round 1 was NOT_READY on a
formatting-only diff-hygiene hold, closed by the two style commits (receipt-verified
1/1-line diffs); the branch is NOT merged into main as of this record (my ancestry
check fails): landing (merge + push + merged-tree re-gate) is authorized and pending.
- **What was built** (13 files +3171/−1, diff-stat re-run by me): `wire_tablet.cpp`
  (1285 lines) serves all 8 tablet-v2 interfaces with per-request `.destroy` handlers
  everywhere, inert-after-removed objects and destructor-hook unlinking (mid-flight
  `wl_display_disconnect` loses nothing — the suite pins it); the global is advertised
  at v1, `.privileged = false`, in wire_install.cpp's pointer-protocols block behind
  `#ifdef LUMEN_PROTOCOL_TABLET_UNSTABLE_V2` (`wire_install.cpp:735-744`, macro from
  GeneratedProtocols.cmake — sandboxed clients included, verified by my read);
  `bind_tablet_manager` beside `bind_pointer_gestures` (`wire.cppm:1090`);
  `inject_tablet_added/tool/pad/removed` on the public API
  (`lx.compositor.cppm:234-246`); `input_router::pointer_sx/sy` accessors
  (`input_router.cppm:246-247`) name the surface-local position tool motion uses;
  `tests/test_tablet_protocols.cpp` (32 cases, like test_pointer_protocols) + a
  `lumen-probe tablet` mode (its 2-line dispatch entry in `lumen-probe.cpp` goes
  beyond the card's literal file list — without it the probe is dead code).
- **Design decisions (commits/file header):** descriptor bursts done-terminated,
  every tool batch ends with exactly one `frame(ms)`; closing sequences follow wlroots
  order (proximity end or focus switch: up + button releases + proximity_out in one
  frame; re-entry: proximity_in + still-down tip + buttons + motion + one frame);
  tool identity = hardware serial (one object across tablets), non-unique tools keyed
  by type; pad key/dial dropped by design — tablet-v2 has no representation;
  ring/strip `source` precedes every finger frame, not deduped per interaction
  (XML-conformant, review-confirmed); tool wheel/slider and pad strip are exercised
  ONLY by this in-process suite (the t3 uinput rig cannot produce them); lx.input
  events name no source device, so >1 tablet/pad attributes to the first matching
  device (header-declared limit).
- **Review (noise 5/5/0 — raised/confirmed/refuted, preexisting 0) — three real
  fixes:** (1) HIGH per-seat objects: one shared tablet/pad object per (client, device)
  re-announced on a second `get_tablet_seat` → libwayland kills the connection ("not a
  valid new object id", proven live; wlroots keeps per-seat-client lists) → `579c265`:
  objects carry seat back-pointers, introduce/announce are per-seat, the seat dtor
  drains what it announced. (2) HIGH per-event tool latch: re-evaluated only on
  hardware proximity, a pen crossing onto another surface streamed motion to the
  stale client in the NEW surface's coordinates while the new client got nothing →
  `09c4b0b`: re-latch per event, `proximity_end(keep_down)` preserves physical
  tip/button state, the new client gets the XML re-entry burst (crossing probe 5/5).
  (3) MEDIUM pad focus never released (one latch for the pad's life) → `bfe9e19`:
  pad_leave + per-event re-evaluation in `tablet_pad_bridge` (pad probe 3/3). Low
  NOTEs, no change: `set_cursor` does not detect a surface already another tool's
  cursor (XML mandates a protocol error; declared `wire_tablet.cpp:47-49`);
  source-before-frame compliant, kept. Per-seat residuals (≥2 tablet seats on a
  client only): R1 every seat receives each batch once per seat's object (wlroots
  delivers to one); R2 seat destroy + re-bind mid-proximity gives batches with no
  fresh proximity_in on the recreated tool.
- **Evidence** (gate-run; captures under worktree `evidence/2026-12-09-compositor-tablet-wire/`
  and `-finish/`): classifier re-run BY ME (`python3 scripts/classify-change.py --base
  3e64392 --head HEAD --repo .`) = [build, logic, render-path, seat-surface], required
  {ctest, smokes, bench_ab}, render_path true — byte-identical to the gate's
  derivation; the CARD's prediction ([logic, seat-surface], no bench) was wrong because
  the mandated compositor_impl.cpp sink hooks sit in PRESENT_PIPELINE — bench_ab was
  satisfied (4 interleaved ticketed vulkan A/B runs on BDW: A1 2964 / B2 3427 / A2 2608
  / B3 2624 µs; 0 failures; the single S4 gpu p50 +15.6% WARN shown to be noise — the
  base binary's own rerun swing −11.9% exceeds the A→B delta), NOT waived; residual:
  n=2 per arm, A2/B3 logs unretained → a sub-~12% real S4 effect unexcluded; the
  .seat.log ticket line is script-asserted, not broker-written. ctest: registry 167→168,
  delta exactly test_tablet_protocols (#128); suite 163 executed, 1 failed —
  test_protocol_conformance's 7 session-lock cases, byte-identical at base (recorded
  known-red, TODO :933); new suite 32/0; READY carries the owner sign-off `known_red`
  five-test set (only test_protocol_conformance was ever red).
- **Seat evidence:** input-smoke A/B (broker tickets `…09235813`/`…10004220`) identical
  modulo time/serial — the new wire does not disturb the pointer/keyboard path;
  drag-smoke (`ticket-20261210023233`) and app-smoke (`ticket-20261210023253`) both
  VERDICT: PASS post-`ec706cf` (build pinned by the binary-newer-than-sources gate);
  the fresh HEAD tablet probe (`ticket-20261210024705`, tablet_added=2, 24 tool + 8
  pad events, VERDICT pass) proves the lx.input SINK only — it never starts
  lumen-compositor, and the committed `lumen-probe-tablet` client has never been
  driven against a live compositor (zwp_tablet: 0 hits in the seat logs) — one
  brokered run of it closes the wire-on-seat gap (TODO row added).
- **Deviations from the card (all declared):** (1) the classifier prediction above;
  (2) `scripts/input-smoke.sh` has NO `--join-seat-session` flag — it self-brokers via
  seat-lock.sh and runs from the invoking session (the unattended seat was driven by
  the t3 scripted-injection wrapper; both arms ticketed); (3) the lumen-probe dispatch
  entry; (4) pad key/dial dropped; (5) source-per-frame.
- **Host findings:** run input-smoke from your session — it brokers itself; the
  drag-smoke uinput-mouse.py holder was left ALIVE after the finish (pid 370030,
  "Lumen Inject Mouse" at input34/event16) while the tablet rig fully cleaned — same
  stale-rig family as the sibling's strike 5; the finish smoke logs do not record
  their build dir (tree pinned indirectly).

**Why:** the wire layer's hardest problems were not the happy path but focus: a tablet
latched at first contact misdelivers every later event the moment the pointer crosses a
window edge — tablet-v2's per-frame re-latch + closing-sequence discipline is the whole
game, and wlroots is the reference for the closing burst's order.
**How to apply:** for tablet wire work — objects are PER SEAT (never re-announce a
server-allocated id; a duplicate id is a fatal client disconnect, not a warning); the
tool latch re-evaluates per event and preserves physical tip/button state across focus
switches; pad focus follows the pointer per pad event; pad key/dial have no wire form.
For gating: hooking compositor_impl.cpp pulls a wire task into PRESENT_PIPELINE —
expect bench_ab and budget interleaved A/B runs for it. Before landing, the merged
tree must be re-gated (branch tip `ec706cf`, not merged as of this record).
Related: [[lumen-lx-input-tablet-capture]] (the sinks this consumes), [[lumen-notebook-hw]].
Review noise: raised 5 / confirmed 5 / refuted 0 / preexisting 0 — the three fixed
above (`579c265`/`09c4b0b`/`bfe9e19`), one declared spec gap noted (set_cursor
dual-tool), one XML-conformance question confirmed compliant (keep).
Rule proposal: SECOND consecutive tablet task whose gate round 1 died on a
formatting-only nit ([[lumen-lx-input-tablet-capture]]: `998e237`'s clang-format
disagreement; this task: stale comment alignment at `wire_tablet.cpp:216`/`:181`) —
the implementer contract should end every task with a mechanical pre-gate hygiene
pass on the exact final tree (`git clang-format --diff <base>` +
`scripts/diff-hygiene.sh <base>` clean after the LAST commit), re-run after any
reviewer-mandated fix commit.
