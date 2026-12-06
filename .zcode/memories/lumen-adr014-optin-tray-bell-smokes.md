---
name: lumen-adr014-optin-tray-bell-smokes
description: "2026-12-06 notebook task optin-tray-bell-smokes (HEAD c6ce8ee on zcode/task/optin-tray-bell-smokes = 83b6633 + 5 wiring commits [panel-tray-wiring] + 2561016 + fixes a6ac981/c6ce8ee, 7 files 1186+/17−): optin-tray-check.sh (standalone, re-exec+tee) 25 rows PASS ticket-20261206123128-201600-14717 with tray assertions on lumen-panel's log; bell PASS -202125-7816; default app-smoke PASS -202633-25386; post-fix drag/app PASS (tickets -246647-32043/-247418-1435, default session only); M2 6 brokered rounds on a77f7e2 binaries 240/240×3, optin p50 0.47–0.48 vs default 0.50–0.51 ms — inside the +0.5/+2 letter; ctest 161/161 (166 registered); gate BLOCKED on evidence freshness — opt-in evidence 12:31–12:49 predates the 13:13:10 review-fix binaries (3rd strike of the staleness family); two seat-found bugs fixed en route (output_record cast SIGSEGV 8535f62, tooltip ui-context a77f7e2); noise 3/3/0 + 1 preexisting; addendum 2026-12-06 close-out: freshness closed by the regate (re-takes 13:57 PASS + M2 240/240×6 inside the letter), READY at e0e94cd — head moved c6ce8ee→e0e94cd (pins) — landed as non-ff merge dde8d6f + pushed; the landing NOTES is the record of record, M6 notebook PASS / VM half owed"
summary: "ADR-014 §5.1 2026-12-06: optin-tray-check.sh 25-row PASS + M2 inside letter; gate BLOCKED on freshness (3rd strike) → regated READY at e0e94cd, landed merge dde8d6f, pushed; noise 3/3/0"
modules: lx.shell.panel, scripts, tests
topics: adr014, tray, sni, dbusmenu, opt-in, seat-smoke, broker, evidence-freshness, review-noise, m2
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git in the worktree, evidence files, tickets, broker logs, mtimes);
the rest is the task packet, review and gate records. Task `optin-tray-bell-smokes` (ADR-014
phase 3's brokered opt-in seat evidence): worktree `/home/dimmus/lumen-wt/optin-tray-bell-smokes`
clean at HEAD **c6ce8ee** on `zcode/task/optin-tray-bell-smokes` — topology (mine):
83b6633 (panel-tray-move tip, [[lumen-adr014-panel-tray-move]]) + 5 wiring commits
(`zcode/task/panel-tray-wiring`, tip **a77f7e2**: 5a52699, 6025e4c, c7525e5, 8535f62,
a77f7e2) + 2561016 (the script) + a6ac981/c6ce8ee (review fixes); merge-base with
panel-tray-move = 83b6633, task diff = exactly 7 files 1186+/17− (mine). Gate **BLOCKED** —
evidence not comparable to the candidate (freshness, 3rd strike; below).

**The dependency decision (escalation):** the ask named panel-tray-move as dependency, but its
tip has no tray wiring — no tray_service instantiation, `want.tray=false` (app.cppm:755), and
the `--no-panel` shell drops its tray (shell_desktop.cpp:313) — the opt-in rows could not run
against it (packet escalation). The caller ordered wiring-first: `zcode/task/panel-tray-wiring`
built the strip's tray cells (items.cppm/items.cpp), lumen-panel
running the moved tray_service with dbusmenu menus, tooltips, the token-bearing Activate and
the `[panel].tray` config key (app.cppm), and both wake directions pinned hermetically —
test_event_loop's late-arming case (fd −1 at add_source arms nothing; remove+re-add with the
live fd wakes on one write, 5 green runs) and test_panel_tray's loop stimulus case (idle pair
wakes nothing; flushed RegisterItem wakes the panel end; registration+announcement+properties
land on loop wakes alone); test_panel_item's three reducer counts 8 → 9. The M2 A/B likewise
moved from 83b6633 to the wired tip (caller's correction) — the move adds panel-loop sources,
exactly what M2 measures.

**Built (this task's scope):** `scripts/optin-tray-check.sh` — harness-extension
implementer's choice recorded in its header: the **standalone script** in the proven
optin-check.sh/optin-bell-check.sh re-exec+tee shape (outside a broker lock it re-execs under
the broker, class smoke, ticket tee'd to evidence/). 25 rows with tray assertions read from
**lumen-panel's log** (the §5.1 point: watcher/host moved, item registered/fetched/laid out,
tooltip on 500 ms hover, click → Activate minting the panel's token, dbusmenu grab
open/activate/close, wheel Scroll) plus the §5.2 notification rows in the same session — the
notification server stays the shell's (ADR-014 §5.2), panel refetches on Changed.

**Seat-found bugs fixed en route (wiring branch, both found on the notebook seat):**
(1) the tray sinks cast the strip's output_record to panel_app — SIGSEGV on the first tick,
localized via a headless repro + core disassembly; fix **8535f62**. (2) the tray tooltip never
joined the ui context — its open was a silent no; fix **a77f7e2**.

**Evidence (headline lines read mine, on disk in the worktree):** ctest baseline 11:17,
round1 12:55, fix-regate **13:16** — all "100% tests passed out of 161"; 166 registered /
161 −LE bench (bench-labeled #76–#80); the regate postdates the 13:13 fix binaries and covers
the final tree (test_panel_tray #98, test_panel_bell #97, test_tray #108, hover repros
#124/#125 Passed). Brokered opt-in runs (12:31–12:32, binaries through a77f7e2, relinked
12:25): **optin-tray 25 rows OPTIN-TRAY VERDICT: PASS, ticket-20261206123128-201600-14717**;
**optin-bell PASS, ticket-20261206123202-202125-7816**; default-config app-smoke
**VERDICT: PASS, ticket-20261206123241-202633-25386** with only the four documented GTK warns
(B6×3, G11 — [[lumen-app-smoke-known-noise]]); N1–N8 all PASS. Post-fix smokes (13:18–13:28):
drag **ticket-20261206131811-246647-32043** and app **ticket-20261206131831-247418-1435**,
both VERDICT: PASS — but in the **default** session, where the tray is served by lumen-shell
whose binary (11:16:11) predates the branch; lumen-panel, the only binary carrying the fixes,
does not run there. **M2 interleaved A/B, 6 brokered rounds 12:43–12:49**
(evidence/2026-12-06-m2-post-tray-wiring/, tickets per round): opt-in **240/240 ×3, p50
0.47–0.48 ms / p95 0.50–0.54** vs default 0.50–0.51 / 0.54 — inside the ADR-014:213 letter
(+0.5 ms/+2 ms) on the favorable side; no regression. Ran on the a77f7e2 binaries — pre-fix
(stale per the gate, fresh per its own ticket at run time). Scale 1 per the m-gates
procedure; M2 and the smokes shared the opt-in session (bench > smoke > screenshot); seat
released 12:53, hours inside the 18:28 lock deadline.

**Review noise 3/3/0 + 1 preexisting** (raised/confirmed/refuted — the cross-run
false-positive ledger; 2 confirmed fixes listed): (1, high) open_tray_menu drops the shell's
guard against opening over an open history menu and open_history doesn't clear
menu_pending_key_ — a GetLayout answering mid-round-trip replaces the history menu with a
half-wired tray menu whose row ids hit the history handler; fixed **a6ac981** on both halves
(menu_pending_key_ spent first app.cppm:1320; fall-through refuses while any menu is open
:1662, the same-key LayoutUpdated replace branch above :1646-1650 making the guard exact).
(2, high) tray_hovered never closes an open tooltip — leaving the tray leaves the popup mapped
indefinitely; fixed **c6ce8ee** (close_tooltip first app.cppm:1632; no flicker — items.cpp
fires tray_hover only on a cell transition). The 1 preexisting (medium, destroy_strip
app.cppm:794 doesn't close the strip-parented popups nor clear
menu_strip_/menu_key_/menu_pending_*/tooltip_strip_ — bounded, not a UAF) got its open
.zcode/TODO.md row. Review also flagged — the gate confirmed — that the fixes relink
lumen-panel, staling every 12:31–12:55 opt-in artifact; the prescription (re-run the brokered
checks) was executed for the default smokes only.

**Gate: BLOCKED (3rd strike of the staleness family).** The opt-in tray/bell checks and all
six M2 rounds — the evidence for acceptance items 1/4/5 — ran 12:31:28–12:49:30 against
binaries built 12:25–12:26, while candidate c6ce8ee's fixes modify exactly the exercised
surfaces (open_tray_menu's guard, tray_hovered's close_tooltip) and relink lumen-panel at
13:13:10 (binary mtime, mine). The fixes also had no pinning test (grep over tests/ found
nothing — removing either fix failed nothing) and the evidence tree carried the pre-fix
app-smoke with the post-fix artifacts at the worktree root — both closed by the same-day
regate (pins at e0e94cd; re-takes + re-archival), [[lumen-adr014-optin-tray-bell-smokes-closeout]].

**Why:** a review fix after the evidence run re-buys the seat rounds — the exact
review-after-evidence ordering [[lumen-adr014-panel-bell-link52-closeout]] already recorded,
now on the evidence side too: a fix to a module invalidates every smoke whose assertions read
that process's log. And a card's named dependency must be checked for actually delivering the
behavior the rows assert, not assumed.

**How to apply:** the unblock path above was executed the same day by the regate
(`regate-optin-tray-bell-smokes`): re-takes 13:57, M2 refresh 240/240 ×6 inside the letter,
pins landed at e0e94cd and counterfactual-bitten — **READY**; freshness rule settled (pins
commits sequenced before the evidence re-take, no standing exemption). Landing of e0e94cd
authorized and pending. Detail: [[lumen-adr014-optin-tray-bell-smokes-closeout]].

**Addendum 2026-12-06 (close-out, task `phase3-records-closeout`).** The record above
freezes at head c6ce8ee / gate BLOCKED; the same-day chain ran to the end. Regate READY at
**e0e94cd** — the branch head moved c6ce8ee → e0e94cd (the pins commit; c6ce8ee is its
parent), freshness 3rd strike closed by the 13:5x refresh (optin tray/bell re-takes
13:57:36/13:57:58 PASS, tickets -276576-29045/-277009-13862; M2 240/240 ×6, 13:58–14:04,
opt-in p50 0.48–0.49 / p95 0.63–0.68 vs default 0.51 / 0.68–0.75 ms — inside the letter
favorable-side every round), pins counterfactual-bitten (guard revert FAIL
test_panel_bell.cpp:852, close_tooltip revert FAIL :877). Landing executed by
`land-optin-tray-bell-smokes`: non-ff merge **dde8d6f** (parents 2c74b7a + e0e94cd;
product diff vs tip empty), merged-tree re-gate 161/161 ×4, pushed `704bf6a..dde8d6f main`
+ the branch over SSH — the full unblock → READY → merged → pushed chain. The landing
packet's NOTES (`evidence/2026-12-06-land-optin-tray-bell-smokes/` in the main checkout)
is the record of record for the landing and supersedes the 08:34 c58ccdd-only READY record
(`evidence/2026-12-06-regate-merge-bell-link52/NOTES.md`). M6 pixel parity: notebook PASS
(`/home/dimmus/lumen/evidence/2026-12-06-m6-pixels/`, strip AE 0 (0) at scales 1 and 2 on
the merged dde8d6f binaries), VM half owed. Detail:
[[lumen-adr014-optin-tray-bell-smokes-closeout]],
[[lumen-adr014-optin-tray-bell-smokes-land]], [[lumen-adr014-m6-pixel-parity]].

Rule proposal: **3rd strike of the decisive-evidence-staleness family** (Dec-5
[[lumen-adr014-panel-bell-link52]]; Dec-6 bell regate strike 2, its standing gatekeeper
proposal — timestamp predicate vs last product commit — still unimplemented; it recurred here
through the review-fix hole: every artifact had a fresh ticket at run time, then the review
round relinked the binary). Refine it into a hard predicate: for every binary an acceptance
item names, `find evidence/ -not -newer build/test/<binary>` over the cited artifacts must be
empty, and a review round touching product code MUST be followed by re-running the
acceptance-cited brokered checks before the gate opens.

Related: [[lumen-adr014-panel-tray-move]] (the move this wires), [[lumen-adr014-panel-bell-link52-closeout]]
(staleness strikes 1–2, the 50 ms precedent), [[lumen-tray-menu-uaf]], [[lumen-app-smoke-known-noise]] (B6/G11), [[lumen-notebook-hw]].
