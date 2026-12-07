---
name: lumen-adr014-phase4-service-flip
description: "2026-12-07 notebook, task phase4-service-flip-smokes-docs (9 commits 4b9c834..d6f4f09 on zcode/task/phase4-service-flip-smokes-docs over base be8eb3f = zone-hold-owner, 14 files): ADR-014 phase-4 service flip — lumen-compositor.service.in:15 Wants= pulls lumen-panel.service (default session = compositor+shell+panel, the opt-in shape gone); run-desktop.sh/session-smoke.sh moved to the default shape (scope ran past the card's itemized list — the acceptance demanded it); optin-* kept with the decision recorded; monitor-smoke structurally vmwgfx-only (SKIP exit 2, VM leg owed); ADR-011 S2/S6/N1/N5 + ADR-005 step-5 pointer + architecture §3 + UML 17 amended; ctest 165 registered/160 −LE bench green ×3, six brokered seat runs PASS; gate READY, landing owed; review noise 8/8/0 + 6 preexisting"
summary: "ADR-014 service flip 2026-12-07: 4b9c834..d6f4f09 Wants= lumen-panel (default shape), optin kept, monitor-smoke VM-owed, ctest 160/160, 6 seat runs PASS, READY, landing owed; noise 8/8/0+6"
modules: deploy, harness, docs
topics: adr014, phase-4, systemd, service-flip, panel, review-noise, seat-smoke, monitor-smoke
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-07 on the **notebook** ([[lumen-notebook-hw]]; i915+nouveau, hasvk Vulkan
on the HD 5500 — packet). "Mine" = I ran or read it in this memory session (the 9-commit
range, the Wants= line, the comment-only review-fix diff, the evidence VERDICT/tickets, the
TODO/spool greps); the rest is the task packet, review, analysis and gate records. Worktree
`/home/dimmus/lumen-wt/phase4-service-flip-smokes-docs`, branch
`zcode/task/phase4-service-flip-smokes-docs`, base **be8eb3f** (the unlanded zone-hold-owner
tip), HEAD **d6f4f09** (7 implementation + 2 review-fix commits, clean — mine). Evidence
lives in TWO worktree dirs: ctest logs in `evidence/2026-12-06-phase4-service-flip-smokes-docs/`,
all seat artifacts in `evidence/2026-12-07-service-flip/` (the ask named only the first).

**What the branch holds** (the service half of ADR-014 §5.4's switchover — the default
session shape, not the machinery). `4b9c834`: `deploy/systemd/lumen-compositor.service.in:15`
now `Wants=lumen-shell.service lumen-panel.service xdg-desktop-autostart.target` (read —
mine); the default session is compositor + shell + panel, no opt-in left. `e906720`:
`scripts/run-desktop.sh` + `scripts/session-smoke.sh` moved to that shape — both still had
the dead `shell.panel: configure` greps (no logger since the strip deletions — failed every
run) and staged no panel unit. `1e0f68c`: lumen-panel main.cpp + tray comments state the
post-flip shape. `cdbc2f3`: docs/api/README.md's four dead panel rows re-pointed at the
post-deletion module map. `5a54382`: ADR-011 amended S2 (unit graph), S6 (zone-hold owners),
N1 (shell opens the bus after its first own surface drew), N5 (tray is the panel's) + the
ADR-005 step-5 forward pointer. `19a20cb`: architecture §3 module map + UML 17 unit graph
carry the panel process. `42789a6`: ADR-014 phase-4 as-built records the flip + evidence.
Review fixes `1b4d5b5` + `d6f4f09` are comment-only — mine: `git diff --stat 42789a6..d6f4f09`
= scripts/session-smoke.sh +6/−3, non-comment changed lines over that diff: none (rc=1) —
the seat evidence stays valid for the final tree. The `request_logout` orphan was already
resolved on the base branch by `f0f1c98` (no lx.shell caller left; the panel calls it at
wire_panel.cpp:428 — decision in [[lumen-adr014-phase4-strip-deletions]]; sweep verified
this task — packet/gate).

**Decisions and reasons:** (1) scope ran past the card's itemized file list to
run-desktop.sh/session-smoke.sh — the title says "smokes move to the default-configuration
shape" and the acceptance's session-smoke row was impossible with the dead greps; ADR-014
§1.4 assigns run-desktop the panel duty (disclosed deviation, gate-accepted). (2) optin-*
kept, not retired: optin-bell/tray PASS against the default chrome configuration;
optin-check's shell-only session is that check's deliberate §5.3 scope AND the smoke_harness
broker-provenance fixture — retiring it would break tests/smoke_harness.sh:674-710; recorded
in the ADR-014 as-built. (3) monitor-smoke's notebook leg reported NOT satisfiable rather
than substituted: the script is vmwgfx-only by construction (host gate monitor-smoke.sh:127;
captured `SKIP: no vmwgfx Virtual-N connectors` exit 2, ticket …055000 — mine); its rows
already read the new shape (moved by `7369151` on the base branch) — owed on the VM per the
card's both-host directive, recorded in the ADR as-built. (4) no new tests — the behavior
checks are seat smokes + doc amendments; session-smoke itself gained the flipped-shape rows.

**Evidence:** ctest 165 registered both sides (count logs), gate **160/160 −LE bench** green
×3 — baseline 05:32 pre-change, round1 05:56, fix-regate-r1 06:13 postdating the last commit
06:11 (packet; no suite drift). Seat, all brokered, `evidence/2026-12-07-service-flip/` —
session-smoke ticket-20261207055042 VERDICT PASS (:41 — mine) with the post-flip rows:
panel.service active pid 1207704 strip configured (:12), no zone hold on the shell's death
(:21), panel pid untouched through the restart (:20), reload generation 2 (:24); optin-check
…055148 / optin-bell …055118 / optin-tray …055129 all PASS; run-desktop-direct …055327
proving the direct-mode spawn; drag-smoke ticket-…061425 (a–j PASS, 0 errors/warnings) and
app-smoke …061445 PASS with five cause-stated warns ([[lumen-app-smoke-known-noise]]). Gate
**READY** at d6f4f09; classifier: classes build/harness-scripts/logic/seat-surface,
ctest+smokes required, render_path/bench/goldens/dm-boot all false (comment-only CMake/unit
hunks verified), host notebook (reproduced verbatim).

**Fuckups and fixes** (the review's two in-diff findings, both low, both comment-only):
- **session-smoke.sh:263's dropped hold-release row rested on a false coverage claim** —
  "the pair is app-smoke's E5, where the panel process itself dies and comes back"; in fact
  E5 asserts the hold does NOT fire on a shell restart (app-smoke.sh:5215 'fired=False') and
  no script kills the panel mid-run (the only stop is scenario teardown :1405) — every
  seat-level zone-hold row asserts the negative; the fire→release pair runs only in-process
  (tests/test_zlm_panel.cpp §9, :1209/:1250/:1257-1263). Fixed `1b4d5b5`: comment points at §9.
- **session-smoke.sh:221's restart-group header still said "(zone hold)"** while the rows
  rewritten right below it assert the opposite mechanism (no hold may fire; the place is
  kept by the panel's persistent strip) — the header contradicted its own group. Fixed
  `d6f4f09`. Both fixes verified comment-only (above), prior seat evidence unaffected.

**Review noise 8/8/0 + 6 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger, packet record). The 8 confirmed = 2 in-diff (above) + 6
preexisting. None refuted.

Rule proposal: evidence-prose strike — a script comment attributing a behavior's coverage
to a named row/script that does not assert it (E5 named for the hold's fire/release while
E5 asserts the negative); same family as m6's strike 2 ("gate/acceptance prose citing
nonexistent evidence") and zone-hold's packet-prose gap — third recorded strike. Mechanical
check (reviewer checklist): for every changed comment naming a coverage source ("is X's",
"covered by", "stays X's row"), grep the named file and read the named row before accepting.

**Host findings:** monitor-smoke is vmwgfx-only by construction — a structural SKIP on this
host, not a regression; notebook smokes must never be judged by it (the card's
"monitor-smoke passes on the notebook" clause is unsatisfiable here and was reported as
such, not worked around).

**Open items:** (1) landing owed — merge d6f4f09 into main per Positive-work-lands
(topological: the base be8eb3f is itself unlanded; merged-tree re-gate; push over SSH); the
VM monitor-smoke leg and the M6 VM half travel with it. (2) the worktree's TODO straggler
row (:9) lands still open though both halves are resolved on the branch (7369151, f0f1c98)
— flip it at the landing; main's TODO has no such row (grep — mine). (3) five TODO rows
added 2026-12-07 (ADR-011 N4, test :1298 cross-ref, architecture §2.2, docs/api link depth,
panel-drift doc trio). (4) carried gaps (analysis): no red-side captures of the fix round
(what failed is not auditable from evidence/); session-smoke/run-desktop-direct ran two
comment-commits before HEAD; the literal `--join-seat-session` string appears in no
captured output (seat reality proven behaviorally — DRM 3200x1800@59, evdev injection,
broker tickets); diff-hygiene checked 13/14 files and predated the docs/adr/014 + comment
commits.

**Why:** a switchover task's acceptance is mostly prose-shaped (unit lines, comments, docs); its traps were stale
prose contradicting the new behavior, and a scope list lagging its acceptance must be extended, not obeyed.

**How to apply:** when moving smoke rows to a new session shape, grep the whole row family
(run-desktop/session-smoke/monitor-smoke/optin-*) for the old greps, not just the named
script; before retiring a legacy check script, enumerate its dependents (smoke_harness fixtures first).

Related: [[lumen-adr014-phase4-zone-hold-owner]] (the unlanded base — the owner flip),
[[lumen-adr014-phase4-strip-deletions]] (the deletions that killed the greps + the
request_logout sweep), [[lumen-adr014-phase4-redesign-regate]], [[lumen-zlm-panel-adr014-phase1]],
[[lumen-adr014-m6-pixel-parity]] (evidence-prose strike 2), [[lumen-app-smoke-known-noise]],
[[lumen-notebook-hw]].
