---
name: lumen-adr014-phase4-redesign-regate-closeout
description: "Detail companion to lumen-adr014-phase4-redesign-regate (2026-12-07 notebook): commit-by-commit branch contents, the migrated run's full cause table, the evidence walk (smoke tickets, ctest logs and the −3/+2 registry delta), the nine confirmed review findings with dispositions, and the provenance caveats the analysis stage recorded"
summary: "Detail for lumen-adr014-phase4-redesign-regate: per-commit chronology, 23-row cause table, evidence walk, findings 1–9 dispositions, provenance caveats"
modules: lx.shell, lx.shell.panel, scripts, harness
topics: adr014, phase-4, regate, switchover, app-smoke, review-noise, ctest
metadata:
  node_type: memory
  type: project
---

Detail companion to [[lumen-adr014-phase4-redesign-regate]] — same session, 2026-12-07,
notebook; keep the two files in sync when extending either. Anchors below were re-read at
HEAD a1727b6 this session unless marked gate-run.

**Commit-by-commit (branch zcode/task/phase4-redesign-regate; log mine):**
- `7397f89` merge of `zcode/task/phase4-strip-deletions`: parents 9553021 + 48da2b5; the
  recorded tip joined byte-identical (its worktree HEAD = 48da2b5eaec4…, mine); main's
  `start_panel` + 9 call sites present from 9553021 (definition now scripts/app-smoke.sh:732
  at HEAD).
- `1632603` lx.shell: restore the notification overlay's cards — notify_view.cppm/.cpp
  verbatim from `0929d92^` (gate-run: whitespace-normalized sha1 equal, cppm 74dbb496…,
  cpp 243285f9…); pending_token purpose::notify_action (ActivationToken precedes
  ActionInvoked — the ordering N3 pins); notify_output/output_by_name; actions menu;
  image_icon/notification_icon; popup_stack_layout re-pinned in tests/test_notifications.cpp
  (the N1–N3 layout pins: deck order, four actions → two buttons + More…, body height,
  bottom positions, "+n more" — 13/13 in the binary). notifications.cppm/.cpp/notify_bus.cpp
  empty diff vs 9553021 (gate-run).
- `9d862b2` smoke(app): strip rows read lumen-panel's log — panel.log target +
  `panel.strip:` formats (slot not handle); E5 rewritten to §5.4 (no zone hold, usable
  y=32 throughout, fresh snapshot, entry order unchanged); N5/N6/N7 to the panel's
  watcher/bell/tray; J2 via the shell's bridge title line; lumen-panel joins the freshness
  preflight.
- `a2e62a8` smoke(app): SHELL_PID=$LAST_PID captured BEFORE start_panel — 9 sites
  (scripts/app-smoke.sh:1438 among them; 9553021 captured the panel's pid, so every
  group's stop killed the panel and orphaned the shell: the 8 "bridge replaced" warns, the
  orphaned-shell segfaults, O10, N8 attribution).
- `853a4c5` smoke(app): panel.log appends across panels — start_panel truncation had every
  pa/pn range judging the last panel instance; Q2's indicator grep retargeted to
  panel.log/panel.strip.
- `01bdb85` smoke(app): E2 judges the panel's wlr activate path (§2.1: raise+focus+
  activated configure+highlight; no policy-bridge request lines exist since the panel binds
  no privileged global); the E log row scopes its own panel (its no-warn check no longer
  sweeps later groups' provoked R-config warns).
- `d5dd394`/`e8ae44a` smoke(app): E2 waits for the highlight redraw before its range
  closes; the wait is 8 s (runs 5/6 measured ~3.4 s; documented for M2).
- `41ec027` panel: wake the tick source for an armed strip frame — strips_frame_due()
  (modules/lx.shell.panel/app.cppm:328-334), tick_source::prepare arming 16 ms only while
  a strip frame is due, else −1 (app.cppm:465-479), panel_strip::frame_due()
  (items.cpp:1154-1156); diag ticket-20261207013107 (click 01:34:17.15, draw
  01:35:00.008 — the next wall minute); idle stays −1 (M4 untouched);
  surface::frame_due() (modules/lx.ui.host/surface.cpp:625-646) cannot latch (no
  busy-loop); no new env vars or config keys.
- Review round: `7369151` monitor-smoke starts lumen-panel (binary check) into panel.log,
  start/add/remove/workspaces rows repoint — all three grep targets verified to exist in
  product code ("panel requested on output" lx.shell.panel/app.cppm:946; "output {} gone:
  its strip closes" app.cppm:1011; "workspaces [{}]" items.cpp:1334, emitted per-change per
  strip via strcmp dedup); `c77374a` optin header states the shell-only shape (comments +
  ok-line only, no assertion changed); `f0f1c98` request_logout sweep (−17/+2 in
  bridge.cppm; logout_requested_ survives, setter now solely the session_ending handler
  bridge.cppm:285-289 feeding the four describe_connection_error consumers; compositor wire
  untouched: wire_shell.cpp:345-348, wire_panel.cpp:428-429); `752d714` parity comments
  past tense (strictly comment-only per review's filter); `a1727b6` ADR-014 "Phase 4 as
  built" (docs/adr/014-the-top-panel-as-its-own-process.md:645, 51 lines after Phase 3's).

**The migrated run's cause table** (VERDICT.md, condensed): overlay cards deleted →
:notify_view restore (N1–N5 + R5/R6's card); rows judged the strip through the shell's log
→ script migration (E1–E4, Q5, N5–N7); the SHELL_PID bug → pid before start_panel (E5's
destroyed, the run row's warns, O10, N8); panel.log truncation → append-only (E1–E5, N6);
E5 encoded zone-hold → §5.4 rewrite; E2 demanded policy-bridge lines → §2.1 path; Q2
grepped shell-q.log → panel.log; the armed-frame stranding → 41ec027. Rows needing no
product change on the correct shape: J2, O1–O4, O9–O11 (switcher/bridge/held-action code
survived 0929d92 byte-identical), T4, Y1, Y3, the run row. Y1/Y3 (grim pixel diffs
4290/4533 px) were the stale-shape two-strip geometry — NOT the known-noise families
(PSI/portal), per the card's own classify instruction.

**Evidence walk** (evidence/2026-12-06-phase4-redesign-regate/, gitignored; ls mine):
- app-smoke-regate-final.log: line 1 `seat-lock: acquired class smoke owner app-smoke.sh
  ticket ticket-20261207014346-998986-8197` (mine); 175 PASS / 0 FAIL; :199 `VERDICT:
  PASS (warnings: B6 GTK open+Escape, B6 GTK open+outside click, B6 GTK flip at the
  bottom, G11 GTK → foot: text dragged from widget-factory is dropped into foot, run: PSI
  critical warns scoped (staged <= 25% of budget))` — the four carried GTK/drag warnings
  plus the PSI judge's own scoped row (compositor held 0 KiB staged). E5's PASS row shows
  destroyed=True, zone hold fired=False, usable y=32, panel draw `panel.strip: draw
  entries=2` (read mine). app-smoke-migrated.log: 23 FAIL rows (`grep -cE '^FAIL'` mine)
  — the exact set the card named; its T4 "0/140 samples half green" cleared with the
  correct shape, per the card "regardless of grouping".
- drag-smoke-logs/run.log: ticket-20261207023639-1057072-25746, 11 PASS / 0 FAIL,
  VERDICT: PASS (mine).
- ctest: ctest-count-baseline.log "Total Tests: 166" / ctest-count-gate.log "Total Tests:
  165" (greps mine; my own `ctest --test-dir build/test -N` at a1727b6 → 165). The CMake
  diff re-registers exactly {−test_clock, −test_clock_popup, −test_panel_layout_parity;
  +test_panel_clock, +test_panel_clock_popup} (analysis-verified) — net −1, the parity
  retirement. Pass counts: ctest-baseline.log 161/161; ctest-gate.log, ctest-round1.log,
  ctest-fix-regate-r1.log each "100% tests passed out of 160" (greps mine); fix-regate-r1
  102 s, 02:32 (post-f0f1c98 02:27); count-gate re-captured 02:46.
- Provenance caveats (analysis stage): no artifact pins the smoke-time binary content (the
  02:27 build overwrote it; later deltas are comments/scripts/dead-API — behaviorally nil);
  the discarded ctest-gate.log v1's KMS-contention diagnosis is asserted, not evidenced;
  smoke exit codes corroborated by the logs' VERDICT lines; the VERDICT's pin tallies are
  its own count, not recounted.

**Findings 1–9 dispositions** (all confirmed, none preexisting; noise 9/9/0): 1 VERDICT:24
citation → fixed on disk (cites `git diff 7397f89 9553021 -- scripts/app-smoke.sh` = 0
lines; start_panel :732; review re-ran all three commands); 2 missing as-built → a1727b6;
3 optin header overclaim → c77374a (still unexercised by any run); 4 monitor-smoke deleted
line → 7369151 (unexercised — needs the vmware seat); 5 request_logout orphan → f0f1c98;
6 stale parity comments → 752d714; 7 VERDICT:31 overwritten quote → fixed (cites the E1
row); 8 41ec027 scope deviation → disclosed, gate-accepted (latency A/B owed to M2);
9 cosmetic dir name / "10 call sites" wording → recorded (9 call sites + the definition;
the evidence dir is 2026-12-06-phase4-redesign-regate, not the card's -strip-deletions).

**Gate record**: READY at a1727b6 — topology PASS (parents + three ancestors, start_panel
present), acceptances a–d PASS, seat gate PASS (both brokered smokes), suite counts
computed from the tree, hygiene PASS (diff-hygiene 9553021 clean, bash -n on five
scripts, layer_graph green in-suite), the 41ec027 deviation accepted, the parity
retirement carried as the OWNER SIGN-OFF ITEM with the −4/+3 prose off-by-one noted as a
doc line, residual risks named (unexercised monitor-smoke/optin rewrites; the stale
stragglers TODO row to tick at landing). Landing: not yet done at record time — main at
e3f5978 does not contain a1727b6 (merge-base check mine).
