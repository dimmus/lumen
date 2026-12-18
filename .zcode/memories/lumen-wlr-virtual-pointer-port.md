---
name: lumen-wlr-virtual-pointer-port
description: "2026-12-10 notebook iritur task port-virtual-pointer-onto-main (branch zcode/task/port-virtual-pointer-onto-main, base 85c24ce, commits 586d982..9bbb502, 14 files, gate BLOCKED, unmerged/unpushed): f6d9520's complete wlr-virtual-pointer-v1 implementation (the 2026-12-07 interrupted run, base 1de8df3) cherry-picked onto main 206 commits later; git reported exactly 2 content conflicts (CMakeLists.txt, compositor_impl.cpp), both resolved keeping both sides — main's test_tablet_protocols block beside the branch's test_virtual_pointer block, main's tablet sinks and waking-press swallow kept with the swallow gated on origin==pointer_origin::device (a device press that wakes the display is consumed; a virtual press is delivered, dark display or not); the branch shape preserved: pointer_origin{device,virtual_pointer} with defaulted origin params (every existing device-path call site compiles unchanged), fixed-size pointer_axis_batch, virtual_pointer_motion/button/axis, zwlr_virtual_pointer_manager_v1 v2 advertised .privileged=false/.deny_sandboxed=true behind LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1 (wire_install.cpp:83); e77fba7's not_activity_case pins the never-user-activity guarantees against the idle deadline machinery main added after the branch's base (13 rows + 2 device controls; counterfactual: gates removed → 15/61 rows fail with 'resumed,', restored 61/0); review noise 3/3/0, three real fixes in verbatim-ported code: 548a050 destroy released only the lowest 96 of up to 768 held buttons (≥97 held codes wedge the WM implicit grab), 5e22d9c time_us stamped in ms not µs (timestamps 1000× compressed vs libinput), 9bbb502 dead vp->resource field; ctest 168→169 (+test_virtual_pointer 61/0), every captured run failing only the 7 pre-existing session-lock rows; ui-bench 0 FAIL, 5 WARN stages +10.7..20.7% in a single non-interleaved round; both smokes failed environmentally on a dead injection rig and the protocol was never exercised on the seat"
summary: "wlr-virtual-pointer ported onto main (586d982..9bbb502): conflicts semantic, guarantees counterfactualed, 3 review fixes, 61/0 ctest; BLOCKED on dead-rig smokes, seat run owed; unmerged; noise 3/3/0"
modules: lx.compositor, tests, cmake
topics: virtual-pointer, wlr-protocol, cherry-pick, idle-wake, review-noise, gate-blocked, seat-smoke, injection
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-10 on notebook iritur (i915 Broadwell HD 5500 + nouveau, i7-5500U):
`zcode/task/port-virtual-pointer-onto-main` in
`/home/dimmus/lumen-wt/port-virtual-pointer-onto-main`, base `85c24ce` (= the main tip
of record), commits `586d982` (cherry-pick) → `e77fba7` (guarantee pins) →
`548a050`/`5e22d9c`/`9bbb502` (review fixes), worktree clean, `git diff --name-only
85c24ce..HEAD` = exactly the 14 declared files, and
`./build/test/test_virtual_pointer` at the tip = "61 cases, 0 failed" (all my runs).
Gate **BLOCKED** at `9bbb502`: every code acceptance verified, the required
seat-surface evidence missing — branch + evidence for the owner, nothing landed or
pushed; landing awaits the remedy below.

- **What was built** (`586d982`): cherry-pick of `f6d9520` (the 2026-12-07 interrupted
  run's complete wlr-virtual-pointer-v1, base `1de8df3`) onto main 206 commits later.
  Exactly 2 content conflicts, both resolved keeping both sides (full resolution record
  in the commit message): CMakeLists.txt — main's test_tablet_protocols block and the
  branch's test_virtual_pointer block adjacent after test_pointer_protocols;
  compositor_impl.cpp — main's tablet sink handlers beside
  virtual_pointer_motion/button/axis, the waking-press swallow keeping main's exact
  condition gated on `origin == pointer_origin::device`. My own auto-merge audit:
  `git diff f6d9520 HEAD -- compositor_impl.cpp` has 24 deletions, every one
  legitimate — 1de8df3-era lines main itself removed post-base (the `on_shell_bound`/
  `set_zone_hold_pid` block and `pipeline_tested` comment; absent at `85c24ce`,
  removal commit `981ef1d` — my grep + `git log -S`) plus the ms→µs fix lines — none
  touch main's tablet/idle/activity/wake logic; the merged tree differs from main in
  exactly the branch's 14 files.
- **Decisions:** (1) fresh worktree from current main per the ask (supersedes the
  assessment's continue-in-old-worktree; `…/serve-wlr-virtual-pointer-v1` stays
  read-only reference at `f6d9520`). (2) The branch's defaulted origin params are the
  resolution property kept — every existing device-path call site compiles unchanged.
  (3) not_activity_case exists because test_virtual_pointer postdates the branch:
  guarantee (iii)'s deadline machinery (`6ae47a5` arming, key-path consume) arrived
  after 1de8df3, so the branch's own suite never faced it. (4) The swallow's
  dark-display consumption half has NO headless observable (seat-less start opens no
  card; zwlr_output_power fails without DRM master — scoped honestly in e77fba7's
  message); the idle-notification half is pinned, the display-wake half stays an open
  seat-level risk. (5) e77fba7's counterfactual: both origin gates removed → 15/61
  rows fail with 'resumed,'; restored, 61/0 (implementer-run, message-recorded; not
  independently reproduced by the gate or this record).
- **Evidence** (captures under worktree `evidence/2026-12-10-port-virtual-pointer-onto-main/`):
  ctest registry 168→169, the +1 exactly test_virtual_pointer; executed 163/164 (the 5
  bench-class tests excluded from both sides); all four captured runs
  (baseline/baseline-rerun/round1/fix-regate) fail exactly test_protocol_conformance's
  7 session-lock subcases, byte-identical across runs and pre-existing on base
  (baseline log 05:50 predates the first commit 06:08) = tolerated known-red, NOT
  "green" runs; test_window_protocols unfiltered PASS; layer_graph PASS.
  ui-bench brokered (`ticket-20261210065759-612387-27152`, JSON records `9bbb502` on
  i7-5500U): gates G1–G5 pass, 0 FAILs, 5 WARN stages +10.7..+20.7% (worst
  S2/tick_idle +20.7) in a single non-interleaved round against a stored baseline from
  an older dirty tree (7c3e3a1-dirty) — no-fail-at-threshold, weaker than an
  interleaved A/B; evidence quality, not a hold.
- **Review (noise 3/3/0) — three real fixes, ALL in code the branch ported verbatim:**
  (1) MEDIUM `548a050`: the destroy path snapshotted held codes into `unsigned
  codes[96]` — bit==0 junk below 0x110 still reaches the client and sets held bits, so
  ≥97 held codes left BTN_LEFT uncollected → button_mask_ never cleared → the WM
  implicit grab wedged until restart; now releases every held code inside the
  for_each walk (safe: the walk iterates a local word copy at input_router.cppm:137,
  nothing dispatches mid-destroy, the keyboard path's release-inside-walk is
  precedent). (2) LOW `5e22d9c`: `time_us = now_ns()/1'000'000` — milliseconds into
  the microseconds field, compressing virtual-pointer timestamps 1000× vs the libinput
  µs producers/consumers; now `/1'000` at both sites (compositor_impl.cpp:2651,
  :2663, comment corrected). (3) LOW `9bbb502`: never-read `vp->resource` dropped.
  The ms bug is the faithful-port case: `f6d9520` carries it verbatim — a cherry-pick
  re-imports the source's bugs; conflict markers say nothing about them.
- **The BLOCKED hold (evidence, not code):** both required smokes ran brokered on
  final-tree binaries (06:31 build, after the 06:29 fixes) — drag
  `ticket-20261210063455-564528-8553`, app `ticket-20261210064635-588921-24011` — and
  failed environmentally: "pointer /dev/input/event2 (default: no 'Lumen Inject
  Mouse')", every injection errored (no absolute axis 0), event3 lacks REL_X/REL_Y so
  R1/R4/W1/W2/W4 "cannot pass here", every drag scenario n=0 injected motions,
  app-smoke VERDICT FAIL — while the compositor itself was clean (errors+warnings=0,
  exit 0): the instrument broke before any input reached the compositor, and per the
  gate contract that is still not passing evidence. Seat coverage of the changed
  surface is additionally zero: no virtual-pointer row in app-smoke.sh/drag-smoke.sh
  and the new `lumen-probe virtual-pointer` subcommand (+122 lines) was never invoked
  on the seat.
- **Host findings:** the injection rig is transient — "Lumen Inject Mouse" absent
  during the 06:34–06:57 smokes yet present again in /proc/bus/input/devices (line
  167) at this record's time (my grep): the stale-rig preflight rule of
  [[lumen-adr014-shell-dbus52-tray-gate]]:45 (still unlanded) gains another strike —
  the sibling task killed the leftover holder pre-run and nobody restarted a rig
  before this task's smokes. `scripts/uinput-mouse.py` and `scripts/uinput-tablet.py`
  are the restart paths (`--pointer <device>` accepts the absolute tablet).

**Why:** a cherry-pick's danger is not the conflicts git reports but everything it
doesn't: auto-merged files can drop parent logic silently (here 24 deletion lines
that all traced to main's own post-base refactor — but only line-by-line auditing
proves that), and verbatim-ported code re-imports the source's own bugs, which no
conflict resolution can surface.

**How to apply:** to land this branch — bring the rig up (`sudo python3
scripts/uinput-mouse.py` or `scripts/uinput-tablet.py`), re-run drag-smoke +
app-smoke on the UNCHANGED tree at `9bbb502` with fresh broker tickets, and drive
`lumen-probe virtual-pointer` against a live compositor so the protocol path is
exercised where the seat-surface class demands it; then re-gate. For future ports:
after resolving conflicts, audit `git diff <branch-tip> HEAD` on each auto-merged hot
file line-by-line (attribute every deletion to a known main-side commit or a fix),
and diff the ported logic's units against their producers/consumers; record suite
results by citing the capture line, never bare "green".
Related: [[lumen-compositor-tablet-wire]] (the tablet wire that anchored both
conflicts and added the post-base wake machinery), [[lumen-notebook-tablet-seat-evidence]]
(the rig and the kill-without-restart lineage), [[lumen-notebook-hw]],
[[lumen-t2-render-wake-and-micro-closeout]] (the green-wording rule).

Review noise: raised 3 / confirmed 3 / refuted 0 / preexisting 0 — all three fixed
(`548a050`/`5e22d9c`/`9bbb502`); the gate's mutation test and full-suite rerun were
not re-run (reported as such by the gate).

Rule proposal: FOURTH strike of evidence wording exceeding its captures — this task's
gate lines called four captured ctest runs "green" while every capture shows "1 tests
failed" (the tolerated known-red set). The rule of
[[lumen-t2-render-wake-and-micro-closeout]]:109 stands — cite artifact path:line on
every evidence assertion and have the gate stage grep each citation against its
capture before READY — and is still unlanded; landing it mechanically retires this
family.
