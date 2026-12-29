---
name: lumen-t1-click-once-anomaly-closeout
description: "Close-out detail for t1-click-once-anomaly (2026-12-22, notebook): review noise 5/5/0+1 with per-finding disposition (cc67084's click() shape fix, the uncaptured diagnostic-run ticket, the resolved push gap), twice-captured pre-fix discriminator numbers incl. the first scale-2 pre-fix run, the analyst's evidence-provenance corrections, and the landing state (main 65fd857, gated cc67084 branch-only at record time)."
summary: "Detail for lumen-t1-click-once-anomaly: review 5/5/0+1 disposition, cc67084, captured pre-fix A/B at both scales, provenance corrections, landing state 65fd857+cc67084"
modules: executables/lumen-video, tests, lx.ui.host
topics: review-noise, gate, evidence-provenance, click
metadata:
  node_type: memory
  type: project
---

Close-out detail for [[lumen-t1-click-once-anomaly]] (the once-per-control click anomaly,
gate READY; facts marked "mine" ran in the memory-writer session, the rest are
packet/review/gate records). Evidence tree: the task worktree
`/home/dimmus/lumen-wt/t1-click-once-anomaly/evidence/2026-12-22-t1-click-once-anomaly/`.

**Review noise 5/5/0+1 — per-finding disposition (packet):**
- Push gap (medium): main was merged but unpushed at review time — resolved; origin/main =
  65fd857 (mine: `git log origin/main..main` empty).
- Test shape (low): 9bb5215's click() sent an explicit same-position move before every
  press pair while its comment claimed to replay the seat's sequence. Fixed by cc67084
  ("test(ui-host-click): replay the seat's no-motion repeat shape exactly"): shape-only
  9+/4− in tests/test_ui_host_click.cpp, function-local statics with a (−1,−1) sentinel —
  the pointer moves only when the position changes, so a same-position repeat is the bare
  press/release pair, the injector's exact shape; no assertion, count or bounds check
  touched (mine: read the full hunk).
- Ticketing (low): diagnostic-run/ cannot evidence its own ticketing — no captured
  `seat-lock:` line in any of its logs (only the README asserts
  ticket-20261222185722-1109335-16251 from broker stdout at run time); the README states
  this plainly and the run stands as instrumentation detail only. The ticketed proof is
  final-verification.log:1 (`ticket-20261222191917-1118940-6389`; mine: read).
- Scope deviation (low): the fix in executables/lumen-video/player_ui.cppm outside the
  card's two candidate modules — documented, lead-authorized, holds.
- Preexisting (the +1): #114 test_protocol_conformance, the gate's sole red.

**Pre-fix A/B, captured twice (packet; had been prose-only before):** the reviewer rebuilt
the pre-fix tree with the NEW test (identical 4-FAIL: plays 3/5, play bounds 47x22+16 →
35x22+16; fullscreens 1/3, 98x22+846 → 74x22+870; centre guard passing), and the
gate/analyst scratch worktree at base b5b865c + final test ran BOTH scales pre-fix for the
first time (4 checks fail at scale 1 and 2 — nobody had run scale 2 pre-fix before).

**Gate READY on cc67084 (two independent full tests-enabled gate runs, reviewer +
analyst):** 99% passed, 1/169 — sole red #114 test_protocol_conformance, failing
identically at base 1/167 (ctest-baseline.log:1082-1087, mine; the session-lock sub-rows
again: awaiting_surfaces → abandoned, duplicate lock-surface role errors, :695-:715 —
seventh sighting of the test_protocol_conformance session-lock TODO family, appended
there); ctest -N = 174
(new tests #126/#127); classification [build, logic] → ctest only, render_path false,
host notebook nouveau+i915.

**Evidence-provenance corrections (analyst, packet):** "two consecutive brokered PASS
runs" overstates — only final-verification.log carries a broker line (the first PASS run's
logs carry none); "baseline green" meant green only modulo the same known red (166/167);
the tester's own pre-fix discriminator run was never captured (its numbers were prose; the
two reproductions above are the proof); the ui-bench exit-0 is script-asserted from
LUMEN_SEAT_TICKET with no captured stdout and no broker-captured acquired line anywhere;
the drag-/app-smoke exit-2s are environmental (no active seat0 session, stale REL-less
injector), not change signal.

**Landing state at record time (mine):** main = origin/main = 65fd857 (merge 65fd857 +
memory 55eb4be); the gated candidate cc67084 sits on zcode/task/t1-click-once-anomaly
only; delta main→cc67084 is the shape-only test change plus memory files main-only —
landing = merge + push + merged-tree re-gate (the one remaining action item).

Rule proposal (second recorded occurrence of the "evidence claim exceeds its captures"
family after the 7-strike capture-gap [[lumen-smoke-provenance-vt-agnostic]] — here: a
"brokered PASS run" without a broker line, a "baseline green" hiding the modulo, a claimed
pre-fix run with no capture): every close-out claim must cite one capture per claim — one
`seat-lock: acquired` line per claimed brokered run, one ctest log per claimed
baseline/regate, green claimed only as "no new failures" — grep the evidence tree before
accepting a claim (memory-writer + gate checklist item).
