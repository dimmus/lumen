---
name: lumen-refresh-and-regate-unit
description: "2026-12-18/19 notebook iritur task refresh-and-regate-unit (branch zcode/task/refresh-and-regate-unit, base 85c24ce, tip f180c79 = merge of main b245e46 into port tip fc57292, 24 files, zero conflicts, gate READY, UNLANDED as of 2026-12-19): the wlr-virtual-pointer revival refreshed onto the main tip and fully re-gated — tests-enabled build (protocols/upstream copied in) 845 steps exit 0; ctest registry 168→169 (+test_virtual_pointer at #129, pure renumbering), 164 executed −LE bench, exactly 1 failure = test_protocol_conformance's 7 session-lock subcases byte-identical to the 2026-12-10 baseline (the ask said 'five session-unsafe tests', TODO.md's known-red row 6 cases, captures 7 — acceptance was byte-identity, not a count); test_virtual_pointer 61/0; test_window_protocols unfiltered PASS + layer_graph 2/2; the never-user-activity counterfactual reproduced on the final tree by the FIXER role (condition-only edit: gates compositor_impl.cpp:2441 'if (!virtual_pointer)' + :2592 'origin == pointer_origin::device' removed → 61 cases 15 failed, my raw-count 4 idle + 11 not-activity rows all 'resumed,'-polluted; restored 61/0; deleting the whole call instead reads a misleading 12/61 — fixer header documents); ui-bench brokered 0 FAIL/4 WARN (S3 p50 +10.0..+11.4%, milder than the port's +10.7..+20.7%) after two honestly-kept failed ticket attempts ('compositor running (625)' preflight, 'host would not settle' rc=2); drag-smoke PASS 10/10; lumen-probe virtual-pointer on-seat 7/7 request shapes bound v2 errors+warnings=0; app-smoke union-green (run1 173 PASS FAIL V2+Z2 instrument-invalid, run2 174 PASS FAIL T3 same-tree A/A flake in the registered T1/T3 family) accepted by the gatekeeper as an explicit owner sign-off against app_smoke_tolerated_failset=[]; classify-change classes build/logic/protocol/render-path/seat-surface, required ctest+smokes+bench_ab, decisive_backend_blocked_on_host=false; diff-hygiene clean; the packet's trailing required_seat_missing:true contradicted by the captures; finish-round exit-0 smoke re-runs left NO captured logs (record-only); PROVENANCE's 'byte identical except pid' overstates (t= differs too); the owner's desktop compositor (lumen-compositor.service pid 625) was stopped 22:10:27 for the seat work and left dead — still inactive 2026-12-19; contended-suite trap strike 2: test_panel_buildui_hover_repro + test_render_scale failed under concurrent tooling, passed isolated + clean rerun; review noise 3/3/0 + 1 preexisting"
summary: "refresh-and-regate: merged main at f180c79 (0 conflicts), READY unlanded — ctest only-known-red, counterfactual 15/61→61/0 fixer-run, bench 0 FAIL; owner compositor left dead; noise 3/3/0+1"
modules: lx.compositor, tests, scripts
topics: virtual-pointer, regate, counterfactual, ui-bench, seat-broker, review-noise, gate-landing, contention
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-18–19 on notebook iritur (i915 Broadwell HD 5500 hasvk + nouveau): branch
`zcode/task/refresh-and-regate-unit` in `/home/dimmus/lumen-wt/refresh-and-regate-unit`,
clean at `f180c79311ca0a20b579aa5a7e9030084f7e42a5` = merge of main `b245e46` into the port
tip `fc57292`; `git diff --name-only 85c24ce..HEAD` = exactly the 24 declared files. My
re-checks (2026-12-19): `cmake --build build/test -j2` → "ninja: no work to do" (binaries =
the reviewed tree), `ctest -N` → "Total Tests: 169", direct `./build/test/test_virtual_pointer`
→ "61 cases, 0 failed". Gate **READY**, NOT landed: `f180c79` not in main (main at
`4095f35`, past `b245e46`; verified 2026-12-19).

- **What was built:** refresh-only, no code. `85c24ce→fc57292` fast-forwarded to the existing
  port tip (closeout docs `fc57292` included, no new commit); main `b245e46` merged as
  `f180c79` with ZERO conflicts (message documents the `5ec8348→b245e46` drift: 1c20f0f
  runtime fix + test_event_loop pins, ecfd9d7 TODO close, b245e46 memory record — none
  overlapping a port file). Tests-enabled build: configure + ninja -j2, 845 steps, exit 0.
- **Decisions:** (1) merged main TIP `b245e46`, not the card-pinned `5ec8348` — tip is a
  strict superset and the extra runtime commit is gate-READY main work this re-gate covers.
  (2) No test extension: the ask's trigger ("if the refresh surfaces semantic drift") did
  not fire — the merge added no semantic content to the ported surface, and e77fba7's 13
  not_activity rows + 2 device controls were proven to still bite via the counterfactual.
  (3) ui-bench was parked COULD-NOT-RUN mid-round (the owner's desktop, pid 625, held the
  seat; escalation ruled do-not-stop; see Fuckup 2).
- **Evidence** (worktree `evidence/2026-12-18-refresh-and-regate-unit/` + finish dir
  `2026-12-10-refresh-and-regate-unit-finish/`): full `ctest -LE bench` = 164 executed,
  1 failed (#113 test_protocol_conformance), its 7 session-lock subcase rows byte-identical
  to the card-named 2026-12-10 baseline capture (my diff) — counting honestly: ask said
  five, TODO.md 6, captures 7; acceptance was byte-identity, not a count.
  test_virtual_pointer 61/0; unfiltered test_window_protocols + layer_graph 2/2 PASS.
  Counterfactual (condition-only edit at `compositor_impl.cpp:2441` `if (!virtual_pointer)`
  and `:2592` `origin == pointer_origin::device`): gates removed → 61 cases, 15 failed (my
  raw-count 4 `idle:` + 11 `not activity:` FAIL rows, all `resumed,`-polluted = virtual
  input counted as user activity); restored → 61/0, tree clean; reproduced by the FIXER
  role (non-implementer) at 22:57; raw md5s match PROVENANCE.txt, both headered "virtual
  outputs: seat-less start". ui-bench: first ticket failed preflight ("FAIL: compositor
  running (625)"), a later
  attempt rc=2 "the host would not settle" — both preserved (ui-bench-blocked-on-seat.log);
  retry ticket-…-16618 → gates G1–G5 pass, "== 0 failure(s), 4 warning(s)", the 4 WARNs all
  S3 p50 +10.0..+11.4%, below the +25% FAIL gate and milder than 2026-12-10's, no
  lx.ui/lx.text/lx.layout file touched — one non-interleaved round vs the stored baseline
  (the pre-registered weaker evidence class). drag-smoke VERDICT PASS rc=0, 10/10 scenarios
  (ticket-…-8602); `lumen-probe virtual-pointer` on a live join-seat compositor: bound v2,
  7/7 request shapes incl. destroy-with-held-button, errors+warnings=0 (ticket-…-5276);
  finish demo (ticket-…-9696): raw acquired line, full wl_pointer sequence, clean
  compositor log. app-smoke union-green: run1 (ticket-…-1288) 173 PASS / FAIL V2+Z2,
  run2 (ticket-…-5049) 174 PASS / FAIL T3 — T3 passed in run1, failed in run2 on the
  identical tree (A/A flake, registered T1/T3 family); V2/Z2 instrument-invalid per their
  own row text (cliphist XDG path; screenshot outside the checked dir). The gatekeeper
  accepted the union-of-flaky-passes — explicit owner sign-off,
  `app_smoke_tolerated_failset` being []. classify-change.py (--base 85c24ce --head HEAD
  --host notebook) → classes build/logic/protocol/render-path/seat-surface, required
  ctest+smokes+bench_ab, decisive_backend_blocked_on_host=false; diff-hygiene clean; the
  packet's `required_seat_missing:true` is contradicted by these captures.
- **Landing state (2026-12-19):** READY certifies `f180c79`, authorizes landing (merge
  main ff carrying `fc57292`, push over SSH, merged-tree re-gate — not skippable, QUIET
  host). Carried owner sign-offs: the non-default known_red set of 5 (only
  test_protocol_conformance ever failed); app-smoke union-green; bench one round.
- **Fuckups and fixes:** (1) first smoke attempts ran WITHOUT `--join-seat-session` (wrong
  cgroup) — preserved VOID-labeled with cause, redone brokered. (2) The seat-for-bench
  trade: broker preflight refuses tickets while a compositor runs, so the fix round STOPPED
  `lumen-compositor.service` (pid 625) at 22:10:27 and left it dead — still inactive
  2026-12-19 (my `systemctl --user is-active`) = OWNER ACTION ITEM. (3) The counterfactual's
  wrong first variant (deleting the whole `on_user_activity()` call) reads a misleading
  12/61; condition-only removal is truthful. (4) PROVENANCE's "byte identical except the
  test client pid" overstates — t= differs too; proven is outcome equivalence (identical
  FAIL signatures modulo t=/pid). (5) The finish-round exit-0
  drag/app-smoke re-runs left NO captured logs (evidence/, /tmp, seat ledger all checked) —
  record-only corroboration; the load-bearing smoke evidence is the 22:26–22:47 brokered
  captures. (6) No configure/build log; the tie to `f180c79` rests on a no-op rebuild.
- **Host findings:** notebook iritur (card0=nouveau, card1=i915), "Vulkan composite path
  active" on the HD 5500. Contended-suite trap, strike 2: the gate's full-suite run
  alongside its own clang-format/classify tooling (199.33s vs 113.72s uncontended) failed
  test_panel_buildui_hover_repro AND test_render_scale — both passed in isolation (5.45s /
  0.52s) and in the clean rerun; until now the load-flake family held only
  test_protocol_conformance's session-lock rows ([[lumen-adr014-phase4-redesign-regate]]:83
  precedent). A gate running the suite next to other work manufactures new-reds outside the
  tolerated family; no captured full-suite run is plain green — cite capture + known-red,
  never bare "green".

**Why:** a re-gate's job is making old evidence fresh again, and its traps are provenance
traps: binaries that no longer match the tree, captures nobody kept, a seat someone else's
desktop holds, and a host whose load invents failures.

**How to apply:** to land — merge main ff to `f180c79`, push over SSH, re-gate the merged
tree on a quiet host citing capture paths; if the owner's desktop is still dead, restart
`lumen-compositor.service` first, and end every future brokered seat round with an explicit
restore + `systemctl is-active` check. For counterfactuals on activity gates: remove the
CONDITION, never the call, expect the 4 idle + 11 not-activity signature.

Review noise: raised 3 / confirmed 3 / refuted 0 / preexisting 1 — the cross-run
false-positive ledger, packet record. Both confirmed findings were cured in the fix round:
FINDING 1 (no seat-level evidence) → brokered drag PASS, on-seat probe 7/7, bench 0 FAIL;
FINDING 2 (counterfactual implementer-run only) → fixer reproduction plus gate
re-certification of the restored side. The preexisting finding (contended-suite load
sensitivity) is the new TODO row.

Rule proposal (evidence-prose family, next strike after the four in
[[lumen-wlr-virtual-pointer-port]]): this round added record-only exit-0 smokes, a "byte
identical" overstatement and assertion-only superseded tickets — the standing rule of
[[lumen-t2-render-wake-and-micro-closeout]]:109 (cite artifact path:line; the gate greps
every citation) is still unlanded; landing it retires the family.
Rule proposal (contended-capture family, strike 2 — [[lumen-adr014-phase4-redesign-regate]]:83):
gates run the full ctest suite on a quiet host and re-run any non-known-red failure in
isolation before counting it.
Rule proposal (seat-restore family, strike 2 — the rig strike in
[[lumen-wlr-virtual-pointer-port]]:87): every brokered seat round that stops a host service
ends with an explicit restore step and a recorded post-round `systemctl is-active` check.

Related: [[lumen-wlr-virtual-pointer-port]], [[lumen-adr007-part6-closeout]] (docs commit),
[[lumen-adr014-phase4-redesign-regate]] (contended-capture precedent),
[[lumen-app-smoke-known-noise]] (T1/T3 family), [[lumen-notebook-tablet-seat-evidence]].
