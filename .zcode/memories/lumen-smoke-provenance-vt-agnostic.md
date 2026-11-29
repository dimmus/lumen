---
name: lumen-smoke-provenance-vt-agnostic
description: "2026-11-30 notebook task t1-smoke-provenance-vt-agnostic (worktree t1-smoke-provenance-vt-agnostic, 3 commits 703fe90+22c5719+a850172 on base f167c66 = main HEAD, gate READY, not merged at record time): each tee'd brokered smoke now re-echoes `seat-lock: acquired owner=<script> ticket=$LUMEN_SEAT_TICKET` into its own artifacts — the broker prints that line inside the broker process (seat-lock.sh:218) BEFORE the re-exec'd body's tee redirect, so it reached only the invoker's terminal (the 7-strike capture-gap family closed for these scripts); app-smoke V1/W1 VT-switch chords compute lowest_other_vt() (lowest VT != the session's) instead of the fixed F2 that only worked from tty1, with the judge dynamized (vt_target in scenarios.jsonl); smoke_harness gains the perfetto captured-output provenance row + a hermetic drag-smoke tee-ordering fixture; brokered seat smokes PASS with run.log:1 carrying the acquired line and V1 vt_target=1 from a non-tty1 console; ctest 155 registered, 150/150 -LE bench; noise 2/2/0 + 1 preexisting (input-smoke.sh:47 + vkmark-bench.sh:118 still hole); 9th LastTest.log clobber"
summary: "drag/app/ui-bench re-echo `seat-lock: acquired ... ticket=` into run artifacts; V1/W1 chords pick lowest_other_vt not F2; smoke_harness pins both; 703fe90..a850172 READY; noise 2/2/0+1"
modules: scripts, tests
topics: smoke, seat-broker, provenance, vt-switch, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran
this session, the rest are packet/gate records. Task `t1-smoke-provenance-vt-agnostic`,
worktree `/home/dimmus/lumen-wt/t1-smoke-provenance-vt-agnostic` clean at HEAD **a850172**
(mine), branch `zcode/task/t1-smoke-provenance-vt-agnostic`, base f167c66 = main's HEAD —
3 commits: 703fe90 (the provenance echo) → 22c5719 (dynamic VT target) → a850172
(comment-only record of `lowest_other_vt()`'s input contract). Gate **READY**; NOT merged
into main at record time (mine: main HEAD still f167c66) — landing = merge + merged-tree
re-gate + push.

**Built** (4-file diff, mine: `git diff f167c66..HEAD --stat`; scripts/seat-lock.sh a
0-line diff, mine):
- Seat provenance (703fe90): directly after each `exec > >(tee "$RUN_LOG") 2>&1` redirect
  — drag-smoke.sh:113-114 (redirect :109), app-smoke.sh:529-530 (:525) — and right after
  ui-bench.sh's re-exec guard (:113-114; ui-bench has no run.log tee, grep-verified mine —
  stdout is what world.run/fixture capture):
  `[[ -n ${LUMEN_SEAT_TICKET:-} ]] && echo "seat-lock: acquired owner=$(basename "$0") ticket=$LUMEN_SEAT_TICKET"`.
  Root cause: the broker's acquired line is printed by cmd_acquire inside the broker
  process (seat-lock.sh:218) before the re-exec'd body starts, so it reaches the
  invoker's terminal and never the run's artifacts. The broker is untouched — no change
  to preflight, the acquired line, or release semantics (acceptance forbade it).
- VT robustness (22c5719): `lowest_other_vt()` (app-smoke.sh:734-744) prints the lowest
  VT 1..12 other than the session's (session VT read as before from
  /sys/class/tty/tty0/active, :2713/:2817/:4031); V1 (:2714-2715) and W1 (:2818-2819)
  inject Ctrl+Alt+F${TARGET_TTY}; the judge matches the computed target —
  `vt_target = s.get("vt_target", 2)` (:7262), `f"VT switch to {vt_target} requested"`
  (:7269) replacing the hard-coded "VT switch to 2 requested" — and V1's verdict title
  reads Ctrl+Alt+F{vt_target} (:7279); chvt-back legs keep START_TTY; W1's judge phases
  from the probe log and needs no target. Root cause (packet, the 2026-11-28 wftm
  evidence — ask's material, not re-opened): identical V1/W1 failures on and off tty2,
  all pass from tty3 — a fixed F-key chord only works from the console VT its author
  sat on.

**Decisions:**
- The run re-echoes its own provenance rather than the broker tee'ing stderr into
  run.log: 3 guarded lines per script, the broker untouched, line text grep-stable
  (AGENTS.md §4.3).
- The echo MUST sit after the tee redirect or it re-lands on the terminal only — the
  regression pin is a fixture row, not prose.
- Deviation (packet-disclosed): TWO fixture rows, not one. The ask's perfetto
  captured-output row (tests/smoke_harness.sh:389-391, needle
  `seat-lock: acquired owner=ui-bench.sh ticket=ticket-` — spacing no broker line
  matches) cannot pin tee ordering because ui-bench has no run.log tee; the new
  drag-smoke fixture (:261-287; wrapper exec's the tree's real broker with
  --no-preflight into a private 0700 XDG_RUNTIME_DIR) runs to the exit-2 missing-binary
  precondition and asserts the tee'd run.log carries the acquired line exactly once and
  the seat is released (:499-506); the mechanism guard stages the four $ROOT/scripts/
  refs verbatim. V1's verdict title dynamized too — no external consumer pins the title
  text (packet grep).

**Evidence:**
- Classifier (gate run, reproduced field-for-field): classes [harness-scripts, logic] →
  required ctest only; render_path false; 4 changed files; host notebook.
- ctest: 155 registered, 150 executed `-LE bench` (5 bench-tagged), 100% green at
  a850172; baseline-155 is structural (scripts-only diff, no registration inputs) plus
  main's own memory commit 608400d recording 154→155 exactly at f167c66.
- Brokered seat smokes on the notebook (both postdate a850172 01:43:33, so the evidence
  is of the final diff state): drag-smoke ticket-20261130014901-642408-6174, app-smoke
  ticket-20261130015914-659939-28490 — run.log:1 of each now carries exactly one
  `seat-lock: acquired owner=<script> ticket=…` line (mine: head -1 + grep -c = 1), both
  end VERDICT: PASS; app-smoke with the four B6-GTK/G11 WARN rows (tracked unjudged at
  .zcode/TODO.md:266-277, not in [[lumen-app-smoke-known-noise]]). The fix's substance
  proven on hardware: scenarios.jsonl V1 record `vt_target":1` (mine), run.log:156
  "Ctrl+Alt+F1 still switches VT … VT requested=True paused=True resumed=True", :167 W1
  vt=True/True, compositor.log:25725/:25973 "VT switch to 1 requested" with session
  paused/resumed — a real VT switch to a computed target from a non-tty1 console;
  compositor.log:5-6 hardware Vulkan (Intel HD 5500 BDW, "Vulkan composite path active").

**Fuckups and fixes:**
1. **The provenance capture gap itself — the family this closes** (1st
   [[lumen-text-input-drop-oldest]], 3rd+4th [[lumen-text-layout-line-cap-reject]], 5th
   [[lumen-zlm-panel-adr014-phase1]], 6th [[lumen-adr014-phase2a-shell-shared]], 7th
   [[lumen-panel-config-keys]]): seven strikes of gates correctly invalidating correct
   brokered work because the acquired line never survived in an artifact. Fixed here for
   drag-smoke/app-smoke/ui-bench with a ctest-pinned mechanical check; **still open for
   input-smoke.sh:47 and vkmark-bench.sh:118** (tee'd + brokered, no echo — preexisting
   finding, TODO row added; script greps mine).
2. **9th LastTest.log clobber**: the packet analyst's own ctest probe rewrote the task's
   green build/test/Testing/Temporary/LastTest.log to 121 bytes, Start/End only (mine:
   stat 121 bytes, mtime 02:22) — "green after 1 fix round" rests on the 150 per-test
   stamps plus the gate's independent full rerun.
3. Confirmed review finding (low): `lowest_other_vt()` has an implicit input contract —
   non-ttyN input fails `(( i != cur ))` loudly (bash arithmetic error, empty stdout →
   malformed KEY_F chord, `"vt_target":` invalid JSON in the record). Unreachable from
   both call sites (both pass `$(cat /sys/class/tty/tty0/active 2>/dev/null || echo
   tty1)`); put on the record comment-only (a850172), no validation added.

**Review noise 2/2/0 + 1 preexisting** (raised/confirmed/refuted + preexisting; kept for
the cross-run false-positive ledger): the low contract finding confirmed and recorded
comment-only; the preexisting input-smoke/vkmark hole confirmed (medium) and TODO'd.

**Why:** a gate judges brokered evidence by the acquired line in the run's OWN artifact
(.zcode/skills/lumen-seat/SKILL.md) — and the broker's line structurally cannot get
there; only the re-exec'd body can print after its redirect. Likewise a VT-switch
scenario that injects a fixed F-key passes only on the console VT its author sat on.

**How to apply:** every new tee'd brokered smoke script echoes the provenance line
directly after its redirect; every new VT-switch leg computes its target via
lowest_other_vt(), records vt_target in the scenario record, and judges against the
record — and each gets a smoke_harness fixture row pinning that the line lands in the
artifact (the drag fixture is the template). Never run any ctest invocation (even -N)
once a green LastTest.log is the evidence — copy it first.

Rule proposal: the capture gap's mechanical check now EXISTS as ctest rows (the perfetto
captured-output row + the drag tee-ordering fixture) for drag-smoke/app-smoke/ui-bench —
any tee'd brokered script without the echo is a live strike of the same class; the fix is
the 3-line echo + a fixture row, not prose.

Rule proposal: **9th strike** of the LastTest.log clobber ([[lumen-unit-pair-green-closeout]],
[[lumen-gate-classifier-panel-paths]], [[lumen-zlm-panel-adr014-phase1]],
[[lumen-adr014-phase2a-shell-shared]], [[lumen-panel-config-keys]]): every ctest
invocation, including -N, rewrites build/test/Testing/Temporary/LastTest.log — forbid any
ctest invocation once a green LastTest.log is the evidence, or copy it first.

Related: [[lumen-smoke-harness-broker-fixture]] (the fixture the new rows extend),
[[lumen-panel-config-keys]] (7th strike, the record before this one),
[[lumen-notebook-hw]], [[lumen-app-smoke-known-noise]],
[[lumen-unit-pair-green-closeout]] (the clobber's origin).
