---
name: lumen-adr014-phase4-redesign-regate
description: "2026-12-07 notebook, task phase4-redesign-regate (HEAD a1727b6 on zcode/task/phase4-redesign-regate; merge 7397f89 = main 9553021 + recorded tip 48da2b5 NOT rewritten; 14 commits, 38 changed files): the ADR-014 phase-4 switchover re-gated — the migrated run's 23 app-smoke FAIL rows diagnosed as a PRE-DELETION shell binary beside lumen-panel (main's SHELL_PID-after-start_panel bug orphaned shells, 8 × 'bridge replaced' warns); genuine gaps = the deleted :notify_view overlay cards + strip-row script wiring + a real panel defect (armed strip frame had no wakeup — highlight drew at the next wall minute); :notify_view restored verbatim from 0929d92^, smokes migrated to lumen-panel's log and the §5.4/§2.1 shapes, panel tick-source wakeup 41ec027 (disclosed, gate-accepted scope deviation); final brokered app-smoke VERDICT: PASS 175/0/5 ticket-…8197; ctest 166→165 registered, 160/160; parity retirement recorded PRESENT-FOR-ACCEPTANCE; gate READY — landing owed; noise 9/9/0; detail in [[lumen-adr014-phase4-redesign-regate-closeout]]"
summary: "ADR-014 phase-4 regate 2026-12-07: 7397f89=9553021+48da2b5; 23-row smoke FAIL was a stale shell binary (SHELL_PID bug); :notify_view restored; smoke PASS 175/0; ctest 165/160; READY; noise 9/9/0"
modules: lx.shell, lx.shell.panel, scripts, harness
topics: adr014, phase-4, regate, switchover, app-smoke, review-noise, gate, ctest
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-07 on the **notebook** ([[lumen-notebook-hw]]; i915 + nouveau, re-verified
by the gate). "Mine" = I ran or read it in this memory session; the rest is the task packet,
review, analyst and gate records. Worktree `/home/dimmus/lumen-wt/phase4-redesign-regate`
clean at HEAD **a1727b6**, branch `zcode/task/phase4-redesign-regate`. Evidence dir
`evidence/2026-12-06-phase4-redesign-regate/` (gitignored; ls mine).

**What the branch holds** (14 commits; per-commit detail in
[[lumen-adr014-phase4-redesign-regate-closeout]]): merge `7397f89` = parents `9553021`
(main at cut) + `48da2b5` (the recorded strip-deletion tip, byte-identical to that
worktree's HEAD — NOT rewritten); 9553021/48da2b5/fdc2fe1 all ancestors (mine). main has
since moved to e3f5978 — NOT merged at record time, landing owed. `1632603`: `:notify_view`
restored verbatim from `0929d92^` (gate-run), token ordering ActivationToken→ActionInvoked,
actions menu, icons, popup_stack_layout re-pinned; the SERVER stays in the shell. Six
script-migration commits: strip rows read lumen-panel's append-only panel.log, E5 → §5.4,
E2 → §2.1, N5–N7 → the panel's watcher/bell/tray, **SHELL_PID=$LAST_PID captured BEFORE
start_panel at 9 sites** (scripts/app-smoke.sh:1438; 9553021 captured it after and
orphaned the shell in every teardown). `41ec027` panel: tick source arms 16 ms while a
strip's frame is due (app.cppm:328-334, items.cpp:1154-1156 — read mine); idle stays −1.
Review round: 7369151 monitor-smoke, c77374a optin header, f0f1c98 request_logout sweep,
752d714 parity comments, a1727b6 ADR-014 "Phase 4 as built" (:645).

**The diagnosis (why the migrated run FAILed exactly 23 rows)**: it executed a
PRE-DELETION shell binary beside lumen-panel — kept derivable evidence: the migrated E1 row
`usable=('0', '64', '3200', '1736')` (two strips) plus a draw grep only a pre-deletion
shell satisfies. Root cause: the SHELL_PID bug above (its orphaned shells made the 8
"bridge replaced" warns and the N8/O10 misattributions). Genuine gaps: the deleted
overlay-card view, the strip-row wiring, one real panel defect — an armed strip frame had
no loop wakeup (diag ticket-…013107: click 01:34:17.15, draw 01:35:00.008).

**Evidence** (paths relative to the evidence dir; markers mine):
- **Final brokered app-smoke: VERDICT: PASS, 175 PASS / 0 FAIL / 5 WARN**, ticket
  `ticket-20261207014346-998986-8197` (line 1 mine) — the identical 175/0 row set as the
  pre-deletion phase-3 PASS run; the one new warning is the PSI judge's scoped row
  ([[lumen-app-smoke-known-noise]] §2026-11-30); "bridge replaced": 0 (mine).
- drag-smoke: ticket-20261207023639-1057072-25746, 11 PASS / 0 FAIL, VERDICT: PASS (mine);
  migrated input kept as app-smoke-migrated.log — exactly 23 FAIL rows (grep mine).
- ctest: baseline 166 registered / 161 pass; gate **165 registered / 160 pass −LE bench**
  (count logs grepped mine; my own `ctest -N` at a1727b6 → 165); name delta vs base
  {−test_clock, −test_clock_popup, −test_panel_layout_parity; +test_panel_clock,
  +test_panel_clock_popup} = −3/+2, net −1 = the parity retirement; fix-regate-r1.log
  (02:32) and count-gate.log (02:46) postdate the last product commit (02:27).
- Gate **READY** at a1727b6: acceptances a–d PASS, hygiene clean, classifier
  build/harness-scripts/logic/seat-surface, render_path false. OWNER SIGN-OFF carried:
  test_panel_layout_parity's retirement (accepted by the phase-4 directive at the
  strip-deletions NOT_READY delivery — record, not re-ask). Bisection: five FAIL
  runs + 12 diagnostic tickets (/tmp).

**Decisions and reasons:** the §5.2 server/bell split kept — the restoration touched the
card VIEW only (the strip bell-item VIEW stays dead). The script migration grew from
"E5/Q5 expectations" to the whole strip-row set — that IS phase-4's "move the smokes" row,
forced by "every other FAIL row clears" (deviation flagged). 41ec027 exceeded the "(c)
notice-path" carve-out — disclosed, gate-accepted defect repair; the click→state latency
A/B is owed to the M2 gate, not waved. panel.log append-only across restarts.

**Fuckups and fixes:**
- **A smoke FAIL set can be the harness's own artifact**: most of the 23 red rows were a
  stale-binary session shape, not redesign breakage. Diagnose the shape first (usable
  rect, layer maps, which binary) before believing row semantics.
- **Wall-minute stranding** (latent phase-3 defect the switchover exposed): a tick source
  that wakes only via needs_tick() strands an armed frame until the next wall-minute
  boundary. Fixed 41ec027.
- **Registry arithmetic prose off-by-one**: VERDICT.md:83-84's "166 − 4 + 3" is the
  deletion branch's arithmetic vs e7a4f0f; for regate base 9553021 the measured name diff
  is −3/+2 (net and both count logs correct) — gate-flagged doc line to correct.
- **Evidence-prose strike (again)**: VERDICT.md:24/:31 first cited `git diff HEAD 9553021`
  as the empty-diff proof (607 lines at HEAD) and quoted an overwritten log line; both now
  cite the merge diff and the derivable E1 row.
- **Stale TODO row**: the branch's stragglers row still lists monitor-smoke.sh and
  request_logout as open at a1727b6 although f0f1c98/7369151 fixed both — tick at landing.

**Host findings:** notebook; the seat broker held every run (ticket lines — mine). KMS
contention trap: a ctest capture concurrent with the smoke's compositor failed
test_protocol_conformance (lock sub-tests saw the fallback 1600x900) — capture with the
seat idle. The final smoke ran on binaries later overwritten by the 02:27 build — only
comments/scripts/dead-API differ, behaviorally nil (analysis gap, stated).
monitor-smoke.sh + optin-check.sh rewrites are UNEXERCISED (`bash -n` only).

**Review noise 9/9/0 + 0 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger, packet record). All nine confirmed fixed or recorded:
VERDICT:24 citation fails when run; missing ADR as-built (a1727b6); optin header overclaim
(c77374a); monitor-smoke deleted-line assertions (7369151); request_logout orphan
(f0f1c98); stale parity comments (752d714); VERDICT:31 overwritten quote; the disclosed
41ec027 deviation (gate-accepted); cosmetic wording.

Rule proposal (evidence-prose family, strike 5+; strikes 1–3 dbus52-land, m6-pixel-parity,
phase3-records-closeout; strike 4 in [[lumen-adr014-phase4-strip-deletions]]): gate/review
stages re-run every shell command a VERDICT quotes as proof — diff-empty claims, count
arithmetic, line anchors — at the tip it describes, from kept artifacts only; a claim
whose re-run disagrees blocks READY.

**Open items:** (1) landing owed — merge a1727b6 into main per Positive-work-lands (merged
tree re-gated, push over SSH); the pid-capture, monitor-smoke and request_logout fixes ride
back to main. (2) Tick the stale stragglers TODO row at landing. (3) The M2 click→state
latency A/B ([[lumen-panel-hover-m2-stall]] gate). (4) First runs for monitor-smoke/optin
rewrites.

**Why:** a wholesale smoke FAIL after a redesign is usually three problems wearing one
list — a harness bug that corrupts the session shape, deleted code the rows still expect,
and wiring that moved; the pid bug even made the smoke kill the wrong process.

**How to apply:** when a migrated smoke fails wholesale, diff the session shape first
(usable=('0',…) rows, `namespace=` layer maps, which binary drew) and only then judge
rows. Capture a group's shell pid BEFORE spawning sibling processes; keep tick sources
able to wake for armed frames; make harness logs append-only across restarts. `ctest -N`
both sides of any suite claim.

Related: [[lumen-adr014-phase4-redesign-regate-closeout]] (per-commit detail),
[[lumen-adr014-phase4-strip-deletions]] (the deletion this re-gates),
[[lumen-adr014-phase2a-regate-land]] (phase 2a's regate-land), [[lumen-app-smoke-known-noise]], [[lumen-notebook-hw]].
