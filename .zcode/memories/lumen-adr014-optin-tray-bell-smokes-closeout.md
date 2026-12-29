---
name: lumen-adr014-optin-tray-bell-smokes-closeout
description: "2026-12-06 notebook: the regate (task regate-optin-tray-bell-smokes) re-gated optin-tray-bell-smokes BLOCKED→READY at e0e94cd (83b6633 + wiring a77f7e2 + script 2561016 + fixes a6ac981/c6ce8ee + pins e0e94cd, 8 files +1696/−17): optin tray/bell re-takes 13:57:36/13:57:58 PASS (tickets -276576-29045/-277009-13862) post the 13:13:10 review-fix relink — freshness 3rd strike closed; M2 refresh 240/240×6 (13:58–14:04), optin p50 0.48–0.49 / p95 0.63–0.68 vs default 0.51 / 0.68–0.75 ms — inside the ADR-014:213 letter favorable-side every round (default r3 p95 0.75 makes that Δ −0.12); ctest 161/161 (166 registered, 5 bench-labeled excluded) ×4 green runs; both pins counterfactual-bitten (guard revert FAIL test_panel_bell.cpp:852, close_tooltip revert FAIL :877, restored 11/0, run detached at e0e94cd 15:49:58–15:53:48); freshness rule settled: pins commits sequenced BEFORE the evidence re-take, no standing exemption; landing authorized pending (e0e94cd not an ancestor of main 704bf6a); regate smokes ran the BASE tree (tray_service 0 vs 2); noise 5/5/0 + 2 preexisting"
summary: "ADR-014 regate 2026-12-06: optin re-takes PASS + M2 240/240×6 inside letter → READY at e0e94cd; pins bitten (:852/:877); freshness rule = pins before re-take; landing owed; noise 5/5/0"
modules: lx.shell.panel, scripts, tests
topics: adr014, tray, regate, evidence-freshness, m2, counterfactual, review-noise, provenance, landing
supersedes: lumen-adr014-optin-tray-bell-smokes
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git in both worktrees, GATE-VERDICT.md, evidence files, mtimes,
binary symbol greps); the rest is the regate task packet, review, analyst and gate records.
Companion to [[lumen-adr014-optin-tray-bell-smokes]] (the BLOCKED verdict this closes).

**The regate (task `regate-optin-tray-bell-smokes`; candidate worktree
`/home/dimmus/lumen-wt/optin-tray-bell-smokes` at e0e94cd, regate worktree
`/home/dimmus/lumen-wt/regate-optin-tray-bell-smokes`) executed the BLOCKED gate's full
unblock prescription with no commits in either tree** (evidence/ is gitignored per the
owner's untrack decision, main 8086418; the gated branch must stay on the same commit):

- Diff review 83b6633..e0e94cd, 8 files +1696/−17: both wake-direction pins exist
  (test_event_loop late-arming fd case; test_panel_tray `loop_wake_directions`); e0e94cd's
  `tray_seam` follows the `invoke_seam` precedent exactly (friend decl beside it, static
  drivers/readers on `panel_app&`, behavior-free, confined to app.cppm + test_panel_bell.cpp);
  the card's test-only-struct split is impossible across C++ modules (clang error recorded in
  the commit message).
- ctest **161/161** (166 registered; −LE bench excludes the 5 bench-labeled #76–80,
  ui_bench_e2e_dry_run #81 runs) on the 14:49:34 relink; four green runs across the day
  (13:16, 15:15, 15:29, 15:56; the regate tree's three cover its empty-diff base tree).
- Opt-in re-takes post the 13:13:10 review-fix relink — **freshness 3rd strike closed**:
  optin-tray 25 rows **VERDICT: PASS** ticket-20261206135732-276576-29045 (13:57:36) and
  optin-bell **PASS** ticket-20261206135754-277009-13862 (13:57:58), assertions read from
  lumen-panel's own log.
- **M2 refresh: 240/240 ×6, miss=0 every round** (13:58–14:04, tickets in
  `analyze-all-refresh.txt`), opt-in p50 **0.48–0.49 ms** / p95 **0.63–0.68** vs default
  0.51 / 0.68–0.75 — inside the ADR-014:213 letter favorable-side every round (Δp50
  −0.02/−0.03/−0.03, Δp95 0.00/−0.03/−0.12); M3 secondary favorable (553.6–556.3 vs
  598.7–617.8 µs/frame). The parse (`analyze-all-refresh.txt`) was produced by the regate
  with the dir's own `analyze-m.py` — the stale 12:49 `analyze-all.txt` sat next to
  overwritten round dirs and misdescribed them.
- Hygiene: pre-fix app-smoke copy labeled (NOTES.md names the 12:25–12:26 a77f7e2 binaries);
  post-fix drag/app artifacts re-archived under evidence/ with their own NOTES.md;
  untracked `Testing/` ctest residue removed.

**Review round and fix round:** the review's three low findings all hit GATE-VERDICT.md
itself — no product defect, **no fix commits**. The ask's premise ("git diff shows the
fixes") was unsatisfiable because the card's own branch `zcode/task/regate-optin-tray-bell-smokes`
has zero commits by design: HEAD = 704bf6a = main, `git diff` empty (mine); the packet under
review lives on the optin branch. The real deliverables, sanctioned as untracked evidence:
(1) the counterfactual **executed** in the regate worktree detached at e0e94cd (reflog
15:49:58 detach → 15:53:48 back; certified 14:49:34 lumen-panel untouched): guard revert →
**FAIL test_panel_bell.cpp:852 CHECK(menu_strip_is)**, close_tooltip revert → **FAIL :877
CHECK(!tooltip_open)**, restored **11 tests / 0 failed** — the pins bite in both directions;
(2) the freshness rule recorded; (3) the 600 ms pre-connect sleep (test_panel_bell.cpp:701)
left as-is — the output global is unobservable before connecting (site comment :696-700),
test_panel_hover_repro.cpp:882 precedent, all later waits bounded settles.

**Freshness rule settled** (resolves the standing proposal in the BLOCKED record): pins
commits are sequenced **before** the evidence re-take; **no standing exemption** for
no-behavior test-seam relinks; the strict timestamp predicate stays as proposed.

**Provenance nuances (verified mine):** the refreshed opt-in/M2 evidence (13:57–14:04)
predates the 14:49:34 pins-commit relink — GATE-VERDICT.md's recorded nuance declares that
relink behavior-free (tray_seam + test pins), and the card's freshness bar (postdate 13:13)
is met. The regate worktree's own seat smokes — drag ticket-20261206155957-378950-23185,
app ticket-20261206161015-399027-1200, both VERDICT: PASS (16:00/16:20, seat-lock acquired)
— ran the **base tree**: `grep -ac tray_service build/test/lumen-panel` = **0** in the regate
worktree vs **2** in the optin worktree; they certify main at 704bf6a (exactly the regate
branch's empty-diff candidate), not the nine branch commits — the branch's seat coverage is
the optin tree's 13:18/13:57 runs. One stale wrapper wording: the app-smoke's flip-stall WARN
carries canned "SVGA3D flip/fence latency" cause text on this i915 host (verdict unaffected).

**Verdict: READY; landing authorized and pending.** `git merge-base --is-ancestor e0e94cd
main` fails (main = 704bf6a, mine): merge e0e94cd into main non-ff (the branch predates
main's memory commits 3b4c9f3/1005eb9), re-gate the merged tree, then the phase-3 close-out
items (ADR-014 as-built, TODO ticks). GATE-VERDICT.md +
`evidence/2026-12-06-optin-tray-bell-smokes/` in the optin worktree is the record.

Update 2026-12-06 (finish, task `land-optin-tray-bell-smokes`) — the pending landing
executed: non-ff merge **dde8d6f** (parents 2c74b7a + e0e94cd; `git merge-base
--is-ancestor e0e94cd main` now passes), merged-tree re-gate ctest `-LE bench` 100% out
of 161 in 104.23 s, pushed `704bf6a..dde8d6f main` + new branch
`zcode/task/optin-tray-bell-smokes` over SSH; the landing record with the
seat-evidence provenance statement and all captured logs is
`evidence/2026-12-06-land-optin-tray-bell-smokes/` in the main checkout. TODO landing
row ticked; the phase-3 close-out items named above (ADR-014 as-built) stay with the
phase-3 tasks.

**Review noise 5/5/0** (raised/confirmed/refuted — the cross-run false-positive ledger)
**+ 2 preexisting.** Confirmed (the three the packet details): the freshness nuance above;
the pins bite structurally (CHECKs at :852/:877 match menu_popup.cpp:390-393's
close-over-open and tray_hovered's close_tooltip); the 600 ms sleep wart. Preexisting: the
empty regate branch (TODO row); `arm_tooltip` ignores `timerfd_settime`'s return
(app.cppm:1910, same shape as :1981's `arm_clock_timer`, present at the 83b6633 base — TODO
row). Known citation slip: the pin body is test_panel_bell.cpp:801-885, not :305-388
(content and FAIL lines correct).

**Why:** a regate certifies the tree its binaries were built from, not the branch its card
names — empty-diff tasks prove base green, and candidate seat coverage must be traceable to
binaries containing the candidate's symbols. And a review round over an evidence-only packet
produces evidence + recorded rules, not commits.

**How to apply:** land per the verdict (non-ff merge of e0e94cd, merged-tree re-gate with a
fresh captured ctest log, push over SSH). Schedule pins commits before any evidence re-take;
never exempt a relink wholesale. Re-parse M2 with the dir's own analyzer
(`for d in default-r{1,2,3} optin-r{1,2,3}; do python3 -I analyze-m.py $d; done` in
`evidence/2026-12-06-m2-post-tray-wiring/`). Binary provenance check:
`grep -ac tray_service build/test/lumen-panel` per worktree.

Related: [[lumen-adr014-optin-tray-bell-smokes]] (the BLOCKED record + the staleness rule
proposal this resolves), [[lumen-adr014-panel-tray-move]], [[lumen-adr014-panel-bell-link52-closeout]]
(strikes 1–2), [[lumen-app-smoke-known-noise]] (B6/G11), [[lumen-notebook-hw]].
