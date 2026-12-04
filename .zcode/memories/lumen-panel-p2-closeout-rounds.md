---
name: lumen-panel-p2-closeout-rounds
description: "2026-12-04 notebook: panel-p2 review round + gate verdict — noise 6 raised/6 confirmed/0 refuted/2 preexisting, all 4 confirmed low; post-review tip 7a6e81b (dead-return comment fix + registry-dispatch test seam, no production behavior change) left unmerged AND unpushed → NOT_READY; GATES.md final-tree claim stale (says fc2bb63), tip probe missing, 10:23 smokes uncited"
summary: "panel-p2 review+gate 2026-12-04: noise 6/6/0 +2 preexisting; tip 7a6e81b unmerged/unpushed → NOT_READY; GATES final-tree claim stale, tip probe missing, smokes uncited; on_config size cap row added"
modules: lx.shell.panel, lx.runtime, tests, .zcode
topics: adr014, panel, review-noise, gate-provenance, seat-probe, todo-bookkeeping
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-04 on the **notebook** ([[lumen-notebook-hw]]; nouveau card0 + i915 card1)
from the main checkout. This is the review round + final gate verdict for task
`panel-p2-close-not-ready`; [[lumen-panel-p2-closeout]] holds what was built (the three
merged fixes, the two gate-found seat bugs) and the M1–M5 A/B results — this record does
not repeat them.

**Review round** — verdict: all four confirmed findings hold as fixed, none breaks a fix;
noise line **raised 6 / confirmed 6 / refuted 0 / preexisting 2**:
- `bus_source::prepare`'s `return timeout == 0` was a dead value: the runtime loop discards
  prepare's return (`modules/lx.runtime/lx.runtime.cppm:438`, `:513` — verified on main) and
  gates dispatch on `check()` alone (`:494`, `:521`); the 633ff6c comment claimed a mechanism
  that does not exist. Fixed `10451b9`: prepare returns false, comment states the real chain
  (the loop reads only prepare's timeout out-param; check()'s deadline term is the operative
  fix). No behavior change — the value was discarded either way.
- The global-removal pin drove `on_global_remove` at member level, not through the
  wire→registry dispatch. Fixed `7a6e81b`: the test seam now calls
  `app.client_.on_global_remove(name)` — the display's real seat/output/singleton
  classification then the fallthrough into the panel member; counterfactual executed
  (dropping display.cpp's fallthrough FAILs `CHECK(!toplevels_bound)`,
  tests/test_panel_shell_link.cpp:664). Only libwayland's demarshal stays unexercised —
  stated on the seam, unreachable from a pin (toplevel globals are permanent).
- The mapped-parent wire event was unexercised by the pin's client (bare toplevel → only the
  null-parent opcode-7 event). Deepened `3df2fb2` (test-only): the client drives the
  mapped-parent event too; the pinned abort shape was unchanged and was the real killer.
- GATES.md wording nit (:9 vs :80 on where the superseded counts appear) — artifact-internal.

Review-stage checks at tip `7a6e81b`: build no-op, ctest `-LE bench` 157/157 exit 0 (89.6 s),
`ctest -R test_panel_shell_link` 1.51 s, `scripts/diff-hygiene.sh
zcode/task/panel-startup-and-shell-link-fix` exit 0. One disposition was owed: every brokered
seat ticket predated the tip; the review asked for tip-tree smokes OR the recorded
no-behavior-change identity argument.

**The post-review tip is unmerged.** `633ff6c..7a6e81b` = `10451b9` (app.cppm comment + dead
return→false), `3df2fb2` (tests only), `7a6e81b` (app.cppm test seam). Production delta:
a comment, a discarded return value, a test-only accessor — but it lives in production files,
so tree-exact evidence rules apply to it.

**Gate verdict: NOT_READY on `7a6e81b`** (10:15 +0500; ancestry verified from main:
`merge-base --is-ancestor` exit 1, merge-base 633ff6c; origin's branch copy sits at 633ff6c —
the packet's "branch tip 633ff6c pushed" was false for the branch):
- Identity misstated: `GATES.md:6` still declares "Final tree = fc2bb63 … every ticket on
  that exact tree" — never refreshed after `c8a43f0`/`633ff6c`/the tip landed; and the tip
  was never merged (true merge required: main 4e422f7 does not contain it), never re-gated
  as a merge, never pushed.
- Capture provenance: `evidence/…/ctest-final.log:183` records test_panel_shell_link at
  **0.28 s** (mtime 07:11, measured) — plausible only for the pre-c8a43f0 pin shape,
  impossible for the final tip (the pin's unconditional xdg-client loop forces ≥~1.4 s; real
  runs 1.52–1.78 s, `ctest-fix-regate-r1.log:183` = 1.52 s). As final-tree evidence that row
  is unproven; the suite green rests on ctest-fix-regate-r1.log (10:19, 157/157, 100%) plus
  the review's own tip run. Likewise the packet's "green after 1 fix round" cited
  ctest-round1.log (09:52), which predates the tip commits (10:12–10:15).
- Seat: the card's opt-in probe has NO run at all on 7a6e81b — the newest brokered probe
  certifies `633ff6c` (ticket-20261204090052-1165250-7111, 13/13 PASS, 19266 px / 225
  colours per M-GATES.md:91, on disk
  `/home/dimmus/lumen/evidence/2026-12-04-panel-p2-m-gates/probe-final-run.log` — brokered;
  an earlier "unbrokered" read of it was wrong). Tip-tree smokes DO exist — brokered drag
  (ticket-20261204102322-1249116-18871, VERDICT: PASS) and app (ticket-20261204102341-1249875-25407,
  VERDICT: PASS with the 5 documented notebook WARNs) at 10:23 on the tip's own binaries —
  but they live only in scratch dirs (`drag-smoke-logs/`, `app-smoke-logs/` in the worktree),
  copied into no evidence record and cited nowhere.
- Landing bookkeeping: the three closed TODO rows sat `- [ ]` with `**Closed 2026-12-04**`
  prose on main (pread `ff6f429`, kept bound-global names `fc2bb63`,
  executable-tests-deploy `4562cb8`+`6707b05` — all three fixes verified ancestors of main) —
  ticked by this record's commit; the size-cap preexisting finding below was recorded
  nowhere — open row added by the same commit.
- Asserted-not-captured (a recurrence of the vacuous-pin class): GATES' counterfactual FAIL
  executions cite exact CHECK lines but no capture exists on disk; the bus-fix A/B
  (ticket-20261204083728-1127300-14163, 9989→0 ms CPU per 10 s) is citation-only, though the
  brokered M4 rounds (tickets 09:24–09:47) independently show the post-fix idle; `c8a43f0`'s
  parent fix has unit-pin wire coverage only — no brokered post-fix run starts lumen-panel
  with mapped windows.
- Evidence hygiene: the worktree's `evidence/…/seat-probe/` per-run artifacts (compositor.log,
  lumen-panel.log, PNGs, mtimes 09:00:52–09:01:02, measured) are an unbrokered re-run — no
  ticket line anywhere — that OVERWROTE the ticketed 07:09 probe's raw logs; the ticketed run
  survives only as probe-run.log (mtime 07:10) plus GATES citations ([[lumen-seat]]: seat
  evidence without a ticket is INVALID). Per-run artifact dirs must be written fresh per run,
  never re-used in place.

**Preexisting findings** (packet): (1) the unticked rows above — resolved by this record's
commit, not re-tracked; (2) `panel_app::on_config` passes the wire-provided size straight
into `read_config_fd`'s `out.resize(size)` with no cap — verified on main — unlike
`modules/lx.shell/bridge.cppm:317` (`size <= 8u * 256u * 1024u + 4096u`); unreachable harm
today (the peer is the privileged session compositor that created the memfd) but the
asymmetry invites the cap; open TODO row added.

**Why:** a gate attests a tree, not a task — every capture, ticket and identity claim in a
gate artifact must be re-derivable against `git rev-parse HEAD` at gate time, and when the
tree moves after the artifact is written the artifact must be rewritten or the new delta
re-gated; prose ("no behavior change") substitutes for none of it.

**How to apply:** when post-review commits extend a gated branch, re-run the cheap gate half
(suite + hygiene — both green on this tip) AND the seat half if any runtime file changed at
all, then perform the true merge and re-gate the merged tree before claiming the task
landed. Copy brokered transcripts out of scratch dirs into the evidence tree and cite exact
tickets; capture counterfactual runs, not their claims.

Rule proposal: **tip-currency gate check** (second consecutive NOT_READY of exactly this
class — [[lumen-panel-startup-and-shell-link-fix]] blocker (b), now this verdict): a
mechanical gate-stage script recomputes `git rev-parse HEAD` and `git rev-parse
origin/<branch>`, then FAILS the verdict listing every cited ticket whose
`ticket-YYYYMMDDHHMMSS` timestamp predates the tip's committer date, every cited capture
whose mtime predates it, and any gate-artifact line whose declared final tree differs from
HEAD.

Rule proposal (recurring, still unimplemented): **counterfactual-first pins**
([[lumen-panel-p2-closeout]]) — this round's corollary: the counterfactual's failing run
needs a capture on disk, not a claimed CHECK line in prose.
