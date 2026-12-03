---
name: lumen-gate-classifier-panel-paths
description: "2026-11-29 notebook: ADR-014 §1.3 gate hole closed BEFORE the paths exist — classify-change.py SEAT_SURFACE gains modules/lx.shell.panel/, modules/lx.shell.shared/, executables/lumen-panel/; 1 commit b1305f1 on base 882b3dd, +5 lines one file; gate READY (merged into main since); the tuple-startswith holes left open for lx.shell.policy/ and lx.compositor.xwayland/ (plus the positional-REPO TODO) closed 2026-12-03 by harness-hygiene 38cdff6"
summary: "Gate hole: classify-change.py SEAT_SURFACE + ADR-014 panel paths (b1305f1, merged); panel-only diff derives smokes; noise 2/2/0 + 2 preexisting — both closed 2026-12-03 by harness-hygiene 38cdff6"
modules: scripts, docs
topics: gate, classifier, seat-surface, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-29 on the **notebook** ([[lumen-notebook-hw]]). Task `gate-classifier-panel-paths`, worktree `/home/dimmus/lumen-wt/gate-classifier-panel-paths` (clean at record time), branch `zcode/task/gate-classifier-panel-paths`, base 882b3dd, HEAD **b1305f1** — 1 commit, +5 lines in the single file scripts/classify-change.py (base 172 → 177 lines). Gate **READY**; **NOT merged into main at record time** (main still at 882b3dd) — landing = merge b1305f1 + merged-tree re-gate + push. Tolerance knob `known_red=[test_protocol_conformance]` carried explicitly with the verdict, inert here (no C++ changed, no test registration in the diff).

**Built** — the ADR 014 §1.3 mandate verbatim (docs/adr/014-the-top-panel-as-its-own-process.md:76-78): `SEAT_SURFACE` in scripts/classify-change.py:53-62 gains `modules/lx.shell.panel/`, `modules/lx.shell.shared/`, `executables/lumen-panel/` (:60-61) plus a 3-line comment naming the rationale. The hole: classification matches paths by tuple `str.startswith` (scripts/classify-change.py:113), and `"modules/lx.shell.panel/x.cppm".startswith("modules/lx.shell/")` is False — dot vs slash at the split point — so a panel-only diff classified plain `logic` and the gate derived **no smoke requirement**. Scope was exactly the classifier: the three paths exist nowhere in the tree at HEAD or base (verified `ls`), so the change is **latent by design** — the gate tightened before any panel-only diff can exist; no present-path classification changes today.

**Decisions:**
- **No test added for the classifier** — none exists for it anywhere (repo-wide grep: classify-change is referenced only in AGENTS.md, .zcode agents/skills and docs; the only `classify` hits in tests/ are the unrelated `lx::shell::classify_start_error`, tests/test_app_launch.cpp:242-250), and the change is a 5-line data addition verified by the acceptance's own classification checks; the card scopes the ctest gate to the script tests. A small script test asserting the class of a synthetic panel-only diff is the owed closure once phase 2 lands the paths (TODO row).
- **Disclosed deviation:** the card's acceptance command `python3 scripts/classify-change.py .` errors ("unrecognized arguments: .", exit 2 — main() declares only --base/--head/--host/--repo/--max-files, scripts/classify-change.py:156-164); the working equivalent is `--repo .`. Now a TODO row.

**Evidence** (gate READY; facts marked "mine" I ran this session, the rest are packet records):
- **Mine, the A/B** on one synthetic panel-only diff (untracked `modules/lx.shell.panel/scratch.cppm` in a /tmp clone of b1305f1; `python3 -I <script> --repo <clone> --base 882b3dd`): base 882b3dd script → `['harness-scripts','logic']` smokes=false; HEAD b1305f1 script → `['harness-scripts','logic','seat-surface']` **smokes=true**. Third concordant synthetic A/B — the reviewer's md5-verified base-script run (md5 6af6d2a8de60124fde2955b8995dd978) and the analyst's preceded it.
- **Mine, both review findings reproduced** (see noise below).
- Derived evidence reproduced twice independently (analyst + gatekeeper): `classify-change.py --base 882b3dd` → classes=[harness-scripts], required {ctest true; smokes/bench_ab/goldens/display_manager_boot false}, render_path=false, changed_files_count=1, host=notebook (nouveau+i915) — BLOCKED-ON-HOST does not apply.
- Card's ctest gate green (gatekeeper run): `ctest --test-dir build/test -R 'scanner_golden|layer_graph'` → 2/2 passed 0.29 s; `./scripts/diff-hygiene.sh 882b3dd` exit 0. Counts computed, not quoted: 154 tests registered (`ctest -N`), baseline 154 (the diff adds no test registration).
- The change's own diff classifies harness-scripts → ctest-only, as the card expected.

**Residuals (stated, not hidden):**
- Full-suite green is a tester claim only: the worktree's LastTest.log was clobbered to 121 bytes before the gate (the recurring issue, [[lumen-unit-pair-green-closeout]]), and no test in the 154 exercises scripts/classify-change.py, so ctest-green proves nothing about the change's behavior — that rests on the synthetic A/Bs.
- The two seat lines (drag-smoke, app-smoke "exit 0") carry no broker ticket, no `seat-lock: acquired` line, no log path — INVALID as seat evidence per .zcode/skills/lumen-seat/SKILL.md:16 — but non-load-bearing (the derived class requires no smokes): the **5th broker-line strike**, standing proposal still prose ([[lumen-zlm-panel-adr014-phase1]]).
- "1 fix round(s)" is unprovenanced — the reflog shows one commit (b1305f1) and no artifact names what the round fixed; the committed tree is the gated candidate.
- Bench: not required by the diff, not requested.

**Review noise 2/2/0 + 2 preexisting** (raised/confirmed/refuted; both confirmed findings are the preexisting pair, both pre-existing at base, low):
1. The same tuple-startswith prefix hole stays open for `modules/lx.shell.policy/` and `modules/lx.compositor.xwayland/` — mine: both paths' `startswith("modules/lx.shell/")` / over the compositor prefix → False, and neither appears in SEAT_SURFACE at HEAD b1305f1 or base 882b3dd; a diff touching only one of them classifies `logic` with no smoke requirement.
2. The acceptance command as written (`python3 scripts/classify-change.py .`) errors — no positional argument, only --repo (mine: exit 2). The author disclosed it in the packet; confirmed.

Both are open rows in .zcode/TODO.md (2026-11-29).

**Why:** the gate's evidence requirements are only as strong as the classifier's path table; a module whose path nests textually inside an existing prefix (dot vs slash at the segment split) silently escapes every derived requirement. Tighten the table in the change that opens the paths — or before them, as here.

**How to apply:** ADR-014 phase 2 creates the three paths; from then on every panel-only diff derives `required.smokes=true` automatically — spot-check with `python3 -I scripts/classify-change.py --repo <worktree>`. When adding or renaming any module path, run it against every classifier prefix first (`python3 -c` startswith probe) and add it to SEAT_SURFACE explicitly when the prefix does not match — in the same change. The classifier takes `--repo`, never a positional. The phase-2 panel diff also owes the suite-coverage test named above.

Rule proposal: the tuple-startswith prefix hole is recorded here three times (the panel paths fixed; lx.shell.policy and lx.compositor.xwayland still open) — first archive record of the class, so the mechanical check now, before a fourth instance: reviewer checklist item "a new or renamed module path is probed against every classifier prefix and added to SEAT_SURFACE when it does not match, in the same change" — or classify by path segments instead of raw prefixes.

Related: [[lumen-zlm-panel-adr014-phase1]] (the ADR-014 phase-1 record this gate work protects), [[lumen-harness-review-green]] (the derived-evidence contract the classifier feeds), [[lumen-notebook-hw]].

Update 2026-12-03 ([[lumen-harness-hygiene]]): both residuals closed by `38cdff6` (merged into
main 5409fae) — SEAT_SURFACE now lists `modules/lx.shell.policy/` and
`modules/lx.compositor.xwayland/`, and the script accepts an optional positional `REPO`;
both pinned in tests/smoke_harness.sh, the TODO rows ticked in abf298f.
