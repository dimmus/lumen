---
name: lumen-adr014-t5-completion-land
description: "2026-11-30 notebook t5-completion-land: four review-fix pins in test_shell_dbus (:316/:344/:366/:446 + :409) + the strip_enabled startup-line fix + ADR-014 phase-2 shell-side as-built + k_pointer_output_max sizing; branch zcode/task/t5-completion-land tip 5d34761 with 8ff33c5 merged in (3518e99); ctest 156 registered/151 green; regenerated brokered app-smoke FAILED its single run: row on the same harness-cgroup PSI critical (3rd occurrence) → the ask's stop rule held → branch delivered unmerged, main+origin at a420af1; optin legs' broker tickets session-observed only; noise 4/4/0+1"
summary: "t5 completion 2026-11-30: pins+startup-line fix+ADR append at 5d34761; ctest 151/151; app-smoke PSI row recurred (3rd) → STOP branch-only; optin tickets session-observed only; noise 4/4/0+1"
modules: lx.shell, lx.shell.shared, tests, executables.lumen-shell, docs
topics: adr014, no-panel, dbus, review-noise, app-smoke, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); task `t5-completion-land`, worktree
`/home/dimmus/lumen-wt/t5-completion-land` clean at **5d34761** on base a420af1, branch
`zcode/task/t5-completion-land`; the t5 shell branch 8ff33c5 ([[lumen-adr014-t5-no-panel-shell-dbus]])
merged in at **3518e99** (clean: main touched no modules/·tests/·docs/ since abe7e54 — packet record).
Gate **STOP, not landed**: the regenerated brokered app-smoke failed its single `run:` row on the same
harness-cgroup PSI critical — the ask's stop rule binds a recurrence as a real regression and forbids
deciding alone, so the branch is delivered unmerged with the A/B (mine: main and origin/main both at
a420af1; `git branch -a --contains 5d34761` returns only the task branch). "Mine" = I ran/read it here;
the rest are packet/gate/review records.

**Built** (commit chain `git log`-verified, diffs read, mine):
- **e1766db** the four review-fix pins in tests/test_shell_dbus.cpp (socketpair harness; shell_test
  foreach, CMakeLists.txt:1439 — mine), all green: pointer_output_change_is_announced (:316 —
  SetPointerOutput emits PropertiesChanged{PointerOutput} on set and clear; mutation-verified per
  implementation record), detach_drops_the_notice (:344 — detach zeroes notice+deadline, fresh attach
  reads empty LaunchNotice, old deadline drops nothing), launcher_open_leaves_the_notice_armed (:366 —
  launcher_open_changed(true) announces only LauncherOpen, t_notice stays armed, the k_launch_notice_ns
  expire still clears+announces), no_panel_shell_gate_closed (:446 — a panel_enabled=false shell_app
  constructs display-free, strip_enabled reads closed), plus strip_flag_gates_only_the_strip (:409).
  Comments state what stays seat-proven (t_notice arming, the create_panel wiring) — the ask's boundary.
- **fab24d5** the false startup line fixed: `connected to {}; panel requested` now branches on
  strip_enabled(config_) (lx.shell.cppm:2689 `panel requested` / :2692 `no panel requested (--no-panel)`;
  default text unchanged) — closes the TODO.md:309-315 row **in the branch only** (`- [x]` in the
  worktree, mine); main's copy stays open until the branch lands, correctly, since main still has the bug.
- **9cd33cf** ADR-014 phase-2 shell-side as-built append ("branch-only — the landing is stopped pending
  the owner's call on the app-smoke PSI row", grep-verified mine).
- **5d34761** review fix: `char dbus_pointer_output_[32]` → `[k_pointer_output_max]` (lx.shell.cppm:603;
  constant at lx.shell.shared/shell_dbus.cppm:48, value 32 — value-preserving, no behavior change; one
  constant now governs the whole SetPointerOutput route).

**Evidence** (captures under worktree evidence/2026-11-30-t5-completion-land/; gitignored — cite through
the branch + this record):
- ctest: baseline 150 green (155 registered, count-baseline.log), then **151/151** green three times —
  task-tree 13:47, round1 14:03, fix-regate 14:30 post-5d34761 (156 registered, +1 = test_shell_dbus,
  Passed as Test #102 at fix-regate-r1.log:195; count-gate.log Total Tests: 156). All six captures read,
  zero failed lines (mine); the gate additionally re-ran the full suite at the tip (100% of 151, 84.69 s).
- Seat, brokered, tickets in run.log:1 (mine): drag **PASS** 10/10 (ticket-20261130143350, VERDICT: PASS
  drag-smoke-logs/run.log:29); app **FAIL** one row (ticket-20261130144404): 174 PASS / 4 WARN (B6×3,
  G11 — the known GTK family, count-matches the sibling baseline-app run.log) / FAIL at run.log:190
  `run: clean log… errors+warnings=1`, VERDICT: FAIL :195, on `[WARN] compositor.memory: critical
  pressure — evicting caches (staged 1974 KiB of 65536 budget, gpu 145972 KiB of 10497024)`
  (compositor.log:8689); PSI source `…/app.slice/com.zhipu.zcode.server.3b44f6b5.service/memory.pressure`
  (compositor.log:37) — the harness's own cgroup; staged 3% of budget; diff touches no compositor/PSI code.
- Opt-in --no-panel seat check ran live on the completion tree too (extra beyond the ask):
  evidence/2026-11-30-t5-shell-no-panel/optin-shell.log:10 `connected to lumen-t5optin; no panel
  requested (--no-panel)` — the startup-line fix proven on the seat; zero namespace=lumen-panel in
  optin-comp.log. But its broker transcripts are **session-observed only** (tickets 135909/135933 in no
  raw artifact — fuckup 2), and this run predates 5d34761 (13:59 vs 14:28; the fix is value-preserving).

**Decisions:**
- **The stop rule applied, not argued**: third identical one-row PSI flip (12:19 at 6654207, 13:48 regen
  at 8ff33c5 ticket-20261130134835, 14:44 at 5d34761) → recurrence on unchanged code = real regression
  per the ask → no merge, no push; disposition (stochastic vs investigate) is the owner's. This is
  exactly the rule the prior record proposed — it fired mechanically and held a fully-green-but-one-row
  branch out of main.
- Pins pin the smallest seam the socketpair harness reaches; what the harness cannot reach stays
  seat-proven and says so in comments — same unit/seat evidence boundary as the prior record's review.
- The non-default known_red=[test_protocol_conformance] tolerance was present but never consumed (suite
  100% green everywhere); the PSI row is not tolerated — hence NOT_READY, not a tolerated pass.

**Fuckups and fixes:**
1. **PSI row recurred anyway** (prior record's fuckup 2, third strike): even the prior record's
   "regenerate at the tip" plan reproduced the identical one-row FAIL. Not fixed — escalated by design:
   branch held, A/B to owner. A quiet-machine rerun on the unchanged tree still decides it.
2. **The optin legs' broker provenance never hit disk**: optin-check.sh echoes the acquired line +
   OPTIN VERDICT to unredirected stdout (scripts/seat-lock.sh re-echoes on failure only, seat-lock.sh
   cmd_with), so tickets 135909/135933 and the six PASS verdicts exist only as session citations — the
   acceptance clause "acquired line in run.log" holds for the smoke half only. Resolution adopted: the
   sibling NOTES.md optin section amended to disclose session-observed-only, and the next (post-owner)
   optin run must `tee` stdout + the acquired line into the evidence dir.
3. **Cite slips in fresh evidence text**: NOTES.md:85 cited the 12:19 FAIL at run.log:195 (VERDICT line)
   instead of :190 — fixed (grep, mine); the ADR-014 append cites the completion-tree optin logs as
   evidence/2026-11-30-t5-completion-land/ while they live in evidence/2026-11-30-t5-shell-no-panel/ of
   the same worktree — unfixed, branch-only, low (listing, mine). Also fix-regate-r1.log carries no tree
   hash — its pin to 5d34761 rests on the commit→log timeline plus the gate's re-run at the tip.

**Host:** notebook, real seat (eDP-1, uinput "Lumen Inject Mouse", LUMEN_SMOKE_SCALE=1). Both full smokes
carry `seat-lock: acquired … ticket=` at run.log line 1 — the smoke half's provenance is complete; the
optin half is the residual hole.

**Review noise 4/4/0 + 1 preexisting** (raised/confirmed/refuted + preexisting — the cross-run
false-positive ledger, packet record): all three confirmed findings fixed and re-gated green — the
k_pointer_output_max sizing (5d34761), the NOTES.md:85 line cite, the NOTES.md optin-provenance
overclaim (amended to session-observed-only disclosure); nothing re-archived, no new findings.
Preexisting = scripts/diff-hygiene.sh:92 bash `local` error — **already tracked** at .zcode/TODO.md:176
(found 2026-11-24) → no new TODO row added (duplication avoided). Refuted: none.

**Why:** the completion did everything askable — pins, fix, docs, regenerated evidence — and still could
not land, because one environmental row on unchanged code binds the stop rule; and a seat leg whose
broker ticket never reached a file is session-observed, i.e. not evidence, no matter how plausible the
corroboration.

**How to apply:** when the owner rules on the PSI row: if noise → merge zcode/task/t5-completion-land
(5d34761) into main, re-gate the merged tree, push over SSH, close main's TODO.md:309 startup-line row,
fix the ADR's evidence-dir cite in the same landing; if investigate → start at compositor.log:37 (the
watched zcode-server cgroup) and app-smoke.sh's WARN tolerance list. Any future optin/seat leg: tee
stdout and the broker acquired line into the evidence dir before citing tickets. Never fold a recurred
stop-rule row into READY.

Rule proposal: the broker-line capture-gap family gains another member — drag/app/ui-bench were closed
by re-echo ([[lumen-smoke-provenance-vt-agnostic]], 7 strikes), input-smoke/vkmark residuals are already
TODO-tracked (:220/:417), and optin-check.sh now leaks the same way (8th strike) — the gate should grep
each seat leg's evidence artifacts for `seat-lock: acquired` and refuse session-observed tickets as
evidence, mechanically.

Related: [[lumen-adr014-t5-no-panel-shell-dbus]] (the shell side this completes — its "how to apply"
list is exactly what this task executed), [[lumen-adr014-phase2a-regate-land]] (base a420af1's line),
[[lumen-app-smoke-known-noise]] (the PSI WARN family), [[lumen-smoke-provenance-vt-agnostic]] (the
capture-gap family), [[lumen-smoke-harness-broker-fixture]] (tickets), [[lumen-notebook-hw]].
