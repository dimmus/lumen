---
name: lumen-adr014-phase4-zone-hold-owner
description: "2026-12-07 notebook, task phase4-zone-hold-owner (4 commits 981ef1d..be8eb3f on zcode/task/phase4-zone-hold-owner over base a1727b6 = phase4-redesign-regate, 5 files incl. the ADR the ask's list trimmed): ADR-014 §5.4's owner half — the compositor's bind-side shell entry (on_shell_bound → set_zone_hold_pid) and shell_bridge's set_bound_handler chain deleted; layer_shell's hold_pid_/set_zone_hold_pid replaced by clear_zone_hold_owners() (logout clear unchanged); owners now exactly the zlm_panel_v1.hold_exclusive_zones enterers; kills the pid-0-rebind trap ((re)bind during logout wrote pid 0 → set_zone_hold_pid(0) cleared every owner, panel's included); test_zlm_panel case 9b pins the shape red-proven (claimed: row FAILs 688 vs 720 on the pre-flip modules, artifact not kept); ctest 165 registered/160 −LE bench green ×3 rounds, drag+app smokes brokered PASS (E5 'zone hold fired=False'), ui-bench 4 runs 0 failures (gate arithmetic replicated read-only — base-side JSONs deleted with the /tmp scratch), gate READY, landing owed; noise 5/5/0 + 2 preexisting"
summary: "ADR-014 owner flip 2026-12-07: 981ef1d..be8eb3f shell leaves the zone-hold owner set, panel hold_exclusive_zones owns, pid-0 trap killed, ctest 160/160, smokes PASS, READY; noise 5/5/0+2"
modules: lx.compositor, harness
topics: adr014, phase-4, zone-hold, owner-set, panel, review-noise, gate, ctest, seat-smoke
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-07 on the **notebook** ([[lumen-notebook-hw]]; i915 + nouveau, hardware
Vulkan — drivers re-read by the gate). "Mine" = I ran or read it this memory session; the
rest is the task packet, review, analyst and gate records. Worktree
`/home/dimmus/lumen-wt/phase4-zone-hold-owner`, branch `zcode/task/phase4-zone-hold-owner`,
base `a1727b6`, HEAD **be8eb3f** (4 commits, clean — mine). Evidence dir
`evidence/2026-12-06-phase4-zone-hold-owner/` (5 ctest logs); seat + bench artifacts in
the worktree root and `tests/bench/results/`. Per-commit and fuckup detail:
[[lumen-adr014-phase4-zone-hold-owner-closeout]].

**What the branch holds** (the owner half of §5.4's switchover — who holds, not the
machinery). `981ef1d`: compositor_impl's bind-side entry (`on_shell_bound` →
`set_zone_hold_pid(bridge_pid)` + its `set_bound_handler` registration) deleted with the
dead shell_bridge `set_bound_handler` chain; layer_shell's now-unreachable
`set_zone_hold_pid`/`hold_pid_` slot replaced by `clear_zone_hold_owners()`
(layer_shell.cppm:987 — the logout clear, compositor_impl.cpp:3885, unchanged — mine).
Owners are now exactly the `zlm_panel_v1.hold_exclusive_zones` enterers
(wire_panel.cpp:413-424; remove on client gone :405-408 — mine); the panel path untouched,
no modules/lx.shell change (the bind hold had no shell-side code — packet grep). A shell
restart can neither fire nor drop a hold; zero leftover references (gate grep). The trap
killed (ADR paragraph — mine): a (re)bind during a logout wrote pid 0 and
`set_zone_hold_pid(0)` cleared EVERY owner — the panel's included — so after a shell
restart a later panel crash would have grown windows back into the strip. Fix span:
`7e72ce4` renames/strengthens 9b's shell-exit row, `0abd557` removes 9b's mid-file return,
`be8eb3f` adds the 16-line as-built paragraph (ADR-014 :660-675 — mine), §5.4's draft
kept per the as-built convention (:333-336).

**Evidence:** ctest 165 registered both sides (count logs identical md5 — gate), gate
**160/160 −LE bench** in all three rounds (baseline 03:30 pre-change, round1 04:28 —
green before the review fixes, fix-regate-r1 04:47 after the last commit 04:45; the 5
delta is the LABELS-bench set); test_zlm_panel 207 checks / 0 failed (review's own run),
case 9b 11 happy-path rows + 1 connect row (:1291-1403 — mine; the packet's "10 rows"
undercounts), red-proven: its shell-strip row FAILs on the stashed pre-flip modules (688
vs base 720, the bind-armed hold — claimed, artifact not kept). Seat: drag-smoke
ticket-20261207045034-1164761-25059 PASS; app-smoke ticket-20261207045054-1165539-14304
PASS (named GTK/PSI warns — [[lumen-app-smoke-known-noise]]); both compositor logs open
'card /dev/dri/card1 (i915)' — the real seat; **E5 row app-smoke-logs/run.log:60
'zone hold fired=False (want no)'** — this change's seat-level behavior (tickets mine).
bench_ab (required: compositor_impl.cpp is in the classifier's present pipeline): four
stored runs `tests/bench/results/iritur-08fd3c-{vulkan,none}/20261207-*.json` (+.seat.log
each, ls mine) — vulkan ×3 at 981ef1d vs the standing baseline, none ×1 at exact HEAD;
gate + analyst each replicated the gate arithmetic read-only: **0 failures every run**;
the single r2 S4/gpu p50 +16.3 % WARN sits inside the script's own same-binary jitter
letter, unrepeated in r1/r3 → single-round noise; exit codes NOT captured (no run.log by
design) — 'exit 0' rests on the two replications. Gate **READY** at be8eb3f; classifier
re-derived [logic, render-path, seat-surface], ctest+smokes+bench_ab required,
goldens/dm-boot not; the ask's changed_files_count=4 vs the classifier's 5 — the ask's
`changed` list omits docs/adr/014 (trim only).

**Decisions and reasons:** slightly beyond the literal call-site flip — the unreachable
shell-owner path (setter, slot, bound handler) removed rather than left dead, so no
shell-side path can fire or clear a hold (machinery behavior unchanged, gate-verified).
The shell stays the session core (io.lumen.Shell, notifications, key-binding
interpretation) — only its zone-hold ownership goes. In-process 9b CANNOT exercise the
literal exit-under-armed-hold: all three roles share one PID, so any later disconnect
removes the owner entry via the pid collision the test orders around (header comment) —
that shape stays E5's seat row, and E5-as-run covers the shell-restart shape (review
confirmed the row now claims only what it runs). VM-leg smokes, M1–M6 and the merged-tree
regate deferred to later phase-4 tasks per the ADR's plan (disclosed deviation c).

**Review noise 5/5/0 + 2 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger, packet record). The 5 confirmed = 3 in-diff (the weak
shell-exit row → 7e72ce4, the ADR §5.4 sentence → be8eb3f, the mid-file return →
0abd557) + 2 preexisting (the doc-drift TODO rows below). None refuted.

Rule proposal (evidence-prose family, recurring strike of the m6 rule): the packet's "3
confirmed findings fixed, fix delta re-reviewed" line has no review artifact to verify
(gate gap). Before a record repeats such a line, stat/grep the re-review receipt it names
(m6's standing check); absent one, record it as unverified and let the fix commits + the
re-gate stand on their own — as this record does.

**Open items:** (1) landing owed — merge be8eb3f into main per Positive-work-lands
(merged-tree re-gate, push over SSH); main sits at 73ab831 and does not yet contain the
base a1727b6 (mine). (2) Three open TODO rows added 2026-12-07 (doc-drift trio).

**Why:** an ownership flip is only as trustworthy as the dead paths it leaves behind — an
unreachable re-arm is a latent pid-collision bug — and a deleted scratch tree can take the
only auditable copy of a comparison side with it.

**How to apply:** when removing a registration path, grep the whole chain (handler setter,
slot, field), not just the call site; keep BOTH sides' bench result JSONs under
`tests/bench/results/` — never only in a /tmp scratch; pin a switchover behavior
in-process with a role-playing client (`cfg.shell_binary_path` = the test binary) and say
in a comment which shapes stay seat-only; fix ADR-vs-code drift by the as-built
convention, never by rewriting a drafted sentence.

Related: [[lumen-adr014-phase4-zone-hold-owner-closeout]] (fuckups + evidence detail),
[[lumen-adr014-phase4-redesign-regate]] (the base this flips),
[[lumen-zlm-panel-adr014-phase1]] (the owner-set machinery + the one-PID test idiom),
[[lumen-adr014-phase4-strip-deletions]] (the deletion that made the bind entry dead),
[[lumen-adr014-m6-pixel-parity]] (the evidence-prose rule), [[lumen-notebook-hw]] (host).
