---
name: lumen-adr014-panel-tray-move
description: "2026-12-06 notebook task panel-tray-move (branch zcode/task/panel-tray-move, 4 commits e676c14..83b6633, exactly 12 files 2432+/328−): ADR-014 §5.1 — the whole tray_service (watcher, host, dbusmenu, tooltips, ~1320 lines counted) moved bodies-verbatim from lx.shell into a new :tray partition of lx.shell.panel (namespace lx::panel, log panel.tray, message texts unchanged); prerequisite e676c14 relocates the tray's two lx.shell:notifications deps (markup_to_plain's parser chain, fit_square) verbatim to lx.shell.shared's new :body_markup partition because the panel must not import lx.shell (layer_graph green both runs); the shell's tray copies + tests/test_tray.cpp byte-identical to main (default session unchanged, org.kde names go to lumen-panel only in opt-in sessions once wired); no protocol/manifest/config change; tests/test_panel_tray.cpp 7 socketpair pins incl. the §5.1 watcher-owner-change re-registration takeover; ctest 165→166 registered, 160→161 −LE bench, all green; both brokered smokes PASS on hardware Vulkan (N6 tray item end-to-end, N7 §5.1 re-registration live 6 ms); review noise 3/3/0 + 2 preexisting (dbusmenu Event timeout-0 ~25 s default inherited by the move; classifier smokes deferral to the wiring task); gate READY on 83b6633 — branch delivered UNMERGED (main still 6fc17e1), landing owed: merge + merged-tree regate + push"
summary: "ADR-014 §5.1 2026-12-06: tray_service →lx.shell.panel:tray verbatim (~1320 ln), :body_markup prep; shell copy byte-identical; ctest 161/161+smokes PASS; gate READY, 83b6633 unmerged; noise 3/3/0"
modules: lx.shell.panel, lx.shell.shared, lx.shell, tests, scripts
topics: adr014, tray, sni, dbusmenu, StatusNotifier, review-noise, seat-smoke, byte-fidelity
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git, logs, hygiene); the rest is the task packet, review and gate
records. Task `panel-tray-move` (ADR-014 §5.1, docs/adr/014-the-top-panel-as-its-own-process.md:165-169): worktree
`/home/dimmus/lumen-wt/panel-tray-move` clean at HEAD **83b6633** on
`zcode/task/panel-tray-move`, base 6fc17e1 = main — 4 commits e676c14..83b6633, exactly 12
files 2432+/328− (mine). Gate **READY** (no tolerance knobs); **branch delivered UNMERGED** —
main still 6fc17e1, origin has no branch/SHA (mine: `git ls-remote`) — landing owed per the
standing rule: merge + merged-tree regate (expect the 166-class suite) + push.

**Built** (verified mine in the tree unless noted):
- `:tray` partition of lx.shell.panel: tray.cppm 225 + tray.cpp 156 + tray_bus.cpp 939
  lines, bodies verbatim from lx.shell, namespace lx::panel, log category `panel.tray`
  with message texts unchanged; the facade exports the six names (tray_service, tray_item,
  sni_registry, sni_pixmap, dbusmenu_props, parse_dbusmenu_layout — README row 100 and
  lx.shell.panel.cppm:29).
- Prep e676c14: the tray's two lx.shell:notifications dependencies (markup_to_plain's
  parser chain, fit_square) relocated verbatim to lx.shell.shared's new `:body_markup`
  partition. Reason: the move cannot compile in lx.shell.panel otherwise — those come from
  lx.shell, which the panel must not import (layer_graph, green in both runs, machine-checks
  the edge). Shell callers keep their names via facade re-exports (test_tray,
  test_notifications and test_icon_theme recompiled green); docs/api rows updated per
  AGENTS.md §9.
- Shell copies untouched: modules/lx.shell/{tray.cppm,tray.cpp,tray_bus.cpp} +
  tests/test_tray.cpp byte-identical to main (mine: empty `git diff 6fc17e1..83b6633` over
  the four, and over protocols/manifest.toml + modules/lx.config) — the default session
  binds org.kde.StatusNotifier* as today; the panel's copy takes those names in opt-in
  sessions only, once wired. No protocol/manifest/config change — as the card predicted.
- tests/test_panel_tray.cpp: 7 LUMEN_TESTs over a bus-client socketpair — strings,
  registry (cap 32, tray.cppm:44), pixmaps, menu labels, dbusmenu GetLayout over the
  socketpair, watcher+host (primary→owned, item-registration dedup + malformed-path
  refusal, GetAll with tooltip markup stripped, announcements), and
  watcher_owner_change_reregistration (:604-671) — the §5.1 pin: queued behind another
  watcher → host-only follow + fetch → NameOwnerChanged re-registers the host (1→2) and
  re-reads the listing → owner leaves → the detach+attach takeover lands the followed item
  exactly once, announced. Registered next to test_panel_bell (CMakeLists.txt:1508-1522).
- Wake discipline: the diff adds NO loop source (grep add_source/sd_event/epoll over the
  new files hits only pre-existing app.cppm sources); tray.cppm:22 "Idle: no timers, no
  polling — the bus fd sleeps", pumped passively via after_dispatch (:186-187); the test
  header (:23-26) pins the stimulus direction, owed by whatever wiring lands next.

**Evidence** (worktree evidence/2026-12-06-panel-tray-move/ + the two smoke-logs dirs,
gitignored — cite through this record; all headline lines read mine):
- ctest: baseline 160/160 at 09:46 on the base tree (predates e676c14 09:58); registered
  165→166, −LE bench 160→161 (delta = test_panel_tray at #98, test_tray shifted to #108);
  ctest-round1.log 10:17 161/161 after the last code commit 2bc2a5c (10:12);
  ctest-fix-regate-r1.log 10:31 161/161 after docs-only 83b6633 (10:29) — the final tree
  is covered by a green run (test_panel_tray Passed, line 187). Binary mtimes corroborate
  (panel/test binaries 10:12–13; lumen-compositor still the 09:45 baseline — correct, the
  diff touches no compositor source).
- Both brokered smokes PASS on the worktree binary with hardware Vulkan (i915, "Vulkan
  device Intel(R) HD Graphics 5500 (BDW GT2)", "Vulkan composite path active"): drag
  ticket-20261206103206-113433-10585, app ticket-20261206104218-130960-7735 (broker
  seat-lock lines first in both run.logs — the lumen-seat proof; VERDICT: PASS; the app
  run's 4 warnings are the documented GTK B6/G11 family,
  [[lumen-app-smoke-known-noise]]). N6 exercises the tray item end-to-end (pixmap
  "orange px 140", tooltip, Activate, busctl listing, dbusmenu popup, wheel), N7 the §5.1
  re-registration live (6 ms after a shell restart, ids continue), N8 idle.
- Required evidence: review + gate each re-ran scripts/classify-change.py, reproducing the
  packet's block byte-for-byte — classes [build, logic, seat-surface], required {ctest,
  smokes}, render_path false, 12 files, notebook. The smokes requirement is real:
  SEAT_SURFACE carries modules/lx.shell.panel/ since b1305f1
  ([[lumen-gate-classifier-panel-paths]]); the acceptance prose's "harness-scripts" class
  does not appear (no scripts/ file changed). Hygiene: `./scripts/diff-hygiene.sh
  6fc17e1` exit 0 (mine: 12 files ending/rewrite-checked, 10 format-checked).
- Residuals (stated, not hidden): the literal `--join-seat-session` argv is inferred from
  broker tickets + real-KMS/uinput logs — no capture echoes it; the "1 fix round"
  (2bc2a5c, format) has no failing pre-fix capture; the smokes are one sample each and
  exercised the shell's byte-identical copy — the panel's copy serves no process until
  the wiring task, which owes it real seat coverage (TODO row).

**Review noise 3/3/0 + 2 preexisting** (raised/confirmed/refuted — the cross-run
false-positive ledger): confirmed docs/api/README.md:100's lx.shell.panel names column
missed the six :tray exports — fixed by 83b6633 (docs-only +1/−1, names now matching the
lx.shell.tray row's convention); 2bc2a5c was the round's format fix; nothing refuted.
The 2 preexisting findings each got an open .zcode/TODO.md row (2026-12-06):
1. The fire-and-forget com.canonical.dbusmenu Event call passes timeout 0 to
   sd_bus_call_async (panel tray_bus.cpp:914) — sd-bus's ~25 s default reply timeout,
   while GetLayout is bounded at 2 s (:857). Identical line in the shell copy at base —
   inherited by the verbatim move; the fidelity rule forbade diverging it. All tray_bus
   calls are async (nothing blocks the UI thread); the cost is a parked ~25 s reply slot
   per unresponsive menu app.
2. The classifier derives required smokes=true for this panel diff while nothing in it is
   seat-visible-wired (grep tray_service over executables/ hits no process); the deferral
   of the panel copy's seat coverage to the wiring task is sound and the gate recorded it
   explicitly — the row keeps the wiring task honest.

**Why:** a verbatim move's value is the reviewable zero-diff against its source — keeping it
costs relocating shared dependencies instead of forking them, and every divergence tempting
mid-move (the timeout-0 call is the example) is a finding to file, not a line to edit.

**How to apply:** landing exactly as the gate prescribed: merge zcode/task/panel-tray-move
into main, re-gate the merged tree (expect 166 registered / 161 −LE bench), push main + the
branch over SSH. The strip's tray-cells/wiring task must give the panel's tray copy its own
brokered seat coverage (org.kde names move to lumen-panel only in opt-in sessions) and must
not cite this diff's smokes (shell copy) as it. When the fidelity window closes, bound the
Event call in BOTH copies per the TODO row.

Rule proposal: **2nd strike of the unbounded-sd-bus-timeout family in panel bus code**
([[lumen-adr014-panel-bell-link52-closeout]]: the bell's five members ran the ~25 s default,
fixed f34d1ea at 50 ms; here the tray copy's Event call inherits it via timeout 0): a
reviewer hook — grep every panel/shell bus source for sd-bus calls whose usec argument is 0
(library default ≈25 s) and require an explicit bound (a k_call_timeout_us-style constant
synchronously, the usec parameter asynchronously) or a comment justifying fire-and-forget
with the slot dropped.

Related: [[lumen-adr014-panel-bell-link52-closeout]] (phase-3 predecessor, 50 ms precedent,
the family's strike 1), [[lumen-gate-classifier-panel-paths]] (why a panel diff derives
smokes), [[lumen-tray-menu-uaf]] (the tray bus code's known trap),
[[lumen-app-smoke-known-noise]] (B6/G11), [[lumen-notebook-hw]].
