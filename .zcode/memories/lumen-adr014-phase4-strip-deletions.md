---
name: lumen-adr014-phase4-strip-deletions
description: "2026-12-06 notebook, task phase4-strip-deletions (HEAD 48da2b5 on zcode/task/phase4-strip-deletions, linear over e7a4f0f, 6 commits, 29 files +1340/−8557): the in-shell strip deleted from lx.shell — :panel/:clock/:calendar_popup/:tray/:notify_view, --no-panel, shell_config panel_enabled/strip_enabled/cli_panel; launcher/background/switcher/notification server/bell/idle-policy/io.lumen.Shell all survive, notifications+notify_bus byte-identical; coverage moved before deletion (test_panel_clock 419L, test_tray retargeted to lx.shell.panel, test_panel_clock_popup 627L as fix 48ad327); build green, ctest −LE bench 159/159 round1 then 160/160 regate (registry 166→165: the parity retirement is an owner sign-off item), layer_graph+scanner_golden+diff-hygiene green; gate NOT_READY — brokered app-smoke FAIL is the deleted strip's own 14 rows and the new default shape has zero seat evidence; noise 6/6/0; detail in [[lumen-adr014-phase4-strip-deletions-closeout]]"
summary: "ADR-014 phase-4 strip deletion 2026-12-06: lx.shell −8.5k lines, 6 commits → 48da2b5, NOT_READY — app-smoke strip rows FAIL, new-shape seat evidence owed, registry 166→165 owner sign-off; noise 6/6/0"
modules: lx.shell, lx.shell.panel, scripts, harness
topics: adr014, phase-4, deletion, strip, review-noise, gate, seat-smoke, ctest
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]; card0 nouveau + card1 i915,
mine). "Mine" = I ran or read it this session; the rest is the task packet, review, analyst
and gate records. Worktree `/home/dimmus/lumen-wt/phase4-strip-deletions`, branch
`zcode/task/phase4-strip-deletions`, base e7a4f0f, HEAD **48da2b5** (clean except untracked
calendar-popup.ppm — all mine); detail: [[lumen-adr014-phase4-strip-deletions-closeout]].

**What the branch holds** (6 commits — never merged: gate NOT_READY, delivered branch +
evidence). 92a493c moved the clock/calendar pins BEFORE the deletion into
`tests/test_panel_clock.cpp` (12 tests on the surviving `lx::panel` copies) per the ask's
"do not silently drop coverage of surviving code". 0929d92 the deletion: the 9 strip files
(:panel/:clock/:calendar_popup/:tray/:tray_bus/:notify_view) + strip wiring + facade exports
+ `strip_enabled`/`panel_enabled`/`cli_panel` + --no-panel; the startup line now reads "the
top strip is lumen-panel's". Survivors verified mine: notifications+notify_bus
byte-identical, io.lumen.Shell keeps every 5.2 member, no strip identifier survives (grep),
DEPENDS untouched, no module gone. Fix round: 48ad327 test_panel_clock_popup.cpp (the 18
view pins restored panel-side + 2 new keyboard_flip pins), 244c510 lumen-panel.service.in
--no-panel comment dropped, 8ffa639 warm-up trade-off comment, 48da2b5 TODO +28
**branch-only**. Three strip test files died, five survivors trimmed, test_tray retargeted
to lx.shell.panel (near-dup 6/8 — the owner's flip-task call).

**Evidence** (evidence dir holds 5 ctest logs only — ls mine; seat captures stayed in
worktree-root app-smoke-logs/ + drag-smoke-logs/):
- Baseline: build green, ctest `-LE bench` 161/161, **166 registered** (count log — mine).
  Round 1: 159/159. Regate: **160/160 in 101.3 s** with the new popup-test binary (log
  tails mine).
- **Registry 166→165**: −4 registrations, +3 re-registrations against lx.shell.panel; the −1
  is test_panel_layout_parity's deliberate death (its both-solvers premise died with the
  shell-side solver) — the green 160/160 is **INVALID as a baseline-equivalent suite run**
  until the owner accepts that named retirement.
- Gate first-hand at HEAD: `ctest -R 'layer_graph|scanner_golden'` PASS; `diff-hygiene.sh
  e7a4f0f` clean (18 ending/11 format); `classify-change.py` → build/harness-scripts/logic/
  seat-surface, required ctest+smokes, render_path false — matching the packet.
- Seat (broker lines + verdicts mine): drag-smoke ticket-20261206214108 VERDICT: **PASS**;
  app-smoke ticket-20261206215207 VERDICT: **FAIL**, exactly 14 rows E1–E5, J2, Q2, Q5, N1,
  N3–N7 — every one asserts on outputs of the strip this change deletes while
  scripts/app-smoke.sh launches no lumen-panel. Change-caused session-shape mismatch — but
  NOT evidence the new shell+lumen-panel shape is broken: that shape was never driven on the
  seat in this task (the shell's surviving duties ran correct inside the failing rows).

**Decisions and reasons:** deletions only, no service flip (the ask's bisectability
requirement; main transiently stripless until the switchover; the optin scripts keep working
because they exec lumen-panel directly). Coverage moved before deletion (12 pins); test_tray
retargeted not deleted because tray_service survives byte-identically in
lx.shell.panel:tray (phase-3 move). Optin trio kept with reworded headers and the dead flag
dropped — the standing seat checks for panel-side behavior; gate caveat: optin-check.sh
launches no lumen-panel and its rewritten :122-125 "zero namespace=lumen-panel" assertion
has never been exercised by a run. Findings 2/6 deferred to the switchover with TODO rows on
the branch (48da2b5): ADR-014's phase-4 row owns "move the smokes"; the script itself is
rightly untouched. Warm-up scale (finding 4): glyph prepare now rasterizes at the integer
wl_output scale, not the deleted bar's fractional scale120() — accepted trade-off recorded
at the site (8ffa639), honestly without A/B.

**Fuckups:**
- **Calendar-popup view coverage silently dropped in round 1** (review finding 1, high):
  test_clock_popup's 12 view pins died with the file, but `lx::shell::calendar_popup` had
  MOVED to lx.shell.panel:calendar_popup in phase 3 (review: moved copy ≡ deleted copy modulo
  namespace) — live code lost its only test, and 0929d92's message misclassified the file as
  pinning "the dying partitions". Fixed by 48ad327; trap: the round-1 disposition was
  applied per file, not per partition — one file pinned two partitions with different fates.
- **Green-but-not-baseline-equivalent suite run (strike 4 of the evidence-prose family** —
  strikes 1 dbus52-land, 2 [[lumen-adr014-m6-pixel-parity]], 3 phase3-records-closeout): the
  executed-count arithmetic (161−3+1=159; +popup=160) was true and every cited artifact
  existed and was fresh, yet the run proves nothing about baseline equivalence because the
  registry shrank 166→165. The standing stat/grep/timestamp check would NOT have caught it —
  the missing comparison is registry-vs-registry.

Rule proposal (strike 4): extend the standing check (m6, extended by phase-3) — before
calling a suite run baseline-equivalent, compare the REGISTRIES (`ctest -N` at base and
head, or count captures), not executed pass counts; any delta must name its retirement and
carry explicit owner sign-off, or the packet labels the run non-equivalent.

**Host findings:** the seat broker held two acquisitions from this worktree (ticket lines
above — mine); render_path false → no BLOCKED-ON-HOST. ctest logs carry no commit markers —
baseline provenance rests on its registration list matching base CMakeLists (it does).
Review line numbers drift at HEAD (:2102→:2108 startup, :1391→:1397 warm-up) — re-derive
from the tree, not from review text.

**Open items the switchover owes** (also in 48da2b5's branch-only TODO rows): (1) new-shape
seat evidence on this worktree — brokered optin-trio runs or a migrated app-smoke.sh
(launch lumen-panel, repoint the 14 rows); (2) parity-test retirement presented for explicit
owner acceptance; (3) monitor-smoke.sh migration + request_logout dead-code sweep (48da2b5
rows land only if the branch does); (4) test_tray/test_panel_tray dedup and the warm-up
scale — the flip task's recorded calls.

**Review noise 6/6/0 + 0 preexisting** (raised/confirmed/refuted — the cross-run
false-positive ledger). Confirmed: (1) popup view coverage dropped (high, fixed 48ad327);
(2) monitor-smoke.sh asserts the deleted log line, its verdict row FAILs every run (medium,
deferred 48da2b5); (3) lumen-panel.service.in still instructed --no-panel (medium, fixed
244c510); (4) warm-up scale unmeasured trade-off (medium, recorded 8ffa639); (5) test_tray
near-dup of test_panel_tray (low, owner's call); (6) request_logout lost its last shell-side
caller (low, deferred 48da2b5).

**Why:** a deletion task inside a phased migration inherits a moving target — a partition can
be gone in one place and alive in another, and a green suite over a shrunken registry is
indistinguishable from a passing one until the registries are diffed.

**How to apply:** before deleting a test file, list each partition it pins and check each
partition's fate independently (facade grep + `git log --follow`); before trusting a suite
run, `ctest -N` both sides and require equal counts or a named owner-accepted retirement;
harness scripts that assert strip artifacts (log lines, layer maps, bus names) migrate in
the switchover that launches lumen-panel — never call rewritten assertions "exercised" until
a run has executed them.

Related: [[lumen-adr014-phase4-strip-deletions-closeout]] (per-commit detail),
[[lumen-adr014-phase3-records-closeout]] (strike-3 + the move that made calendar_popup/tray
survivors), [[lumen-adr014-m6-pixel-parity]] (strike-2 rule proposal),
[[lumen-adr014-optin-tray-bell-smokes]] (the rewritten optin trio),
[[lumen-app-smoke-known-noise]] (these 14 rows are structural, not that noise),
[[lumen-notebook-hw]] (this host).
