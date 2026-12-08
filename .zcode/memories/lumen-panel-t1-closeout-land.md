---
name: lumen-panel-t1-closeout-land
description: "2026-12-08 notebook iritur: t1-closeout-land (zcode/task/t1-closeout-land, base 4defc5c, tip a44e4c2) merged be240ae (f68edc4), added RED-FIRST line_owed_ pin (c499a2e), and dropped write-only hover fields/hit-tests in pointer_motion (a44e4c2); ctest 160/161 modulo known_red test_protocol_conformance, brokered seat drag-smoke PASS 10/10 + app-smoke PASS 175/5/0 (E2 PASS), review noise 1/1/0+0; owner M2 decision ('t1 - close') recorded and TODO:212-223 closed; gate BLOCKED (unmerged/unpushed) solely on two provenance docs still stamped c499a2e; host findings: inactive Session 12 / greeter Session 21 drift and dwf.ts:1008 mislabeling ui-bench exit 2 as +25% regression."
summary: "t1-closeout-land (4defc5c..a44e4c2): merged be240ae, RED-FIRST line_owed_ pin (c499a2e), drop dead hover fields (a44e4c2), 160/161 + seat PASS, noise 1/1/0+0; BLOCKED on 2 stale c499a2e docs."
modules: lx.shell.panel, tests, scripts
topics: app-smoke, drag-smoke, frame-callback, evidence-currency, provenance, ui-bench, review-noise, t1
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur (card1 nouveau, card2 i915 / hasvk Vulkan,
eDP-1 3200×1800@59.98 Hz, scale 1, kernel 7.3.7-arch1-1), worktree
`/home/dimmus/lumen-wt/t1-closeout-land`, branch `zcode/task/t1-closeout-land`, base
`4defc5c`, tip **`a44e4c2`** (3 new commits, 5 files in `modules/lx.shell.panel/` and
`tests/test_panel_{item,buildui_hover_repro}.cpp`). Extends [[lumen-panel-t1-closeout]]
(118/120 lines) and [[lumen-panel-strip-damage-scoping]]. Gate **BLOCKED** (hold on two
stale provenance docs — unmerged/unpushed, `main` clean at `4defc5c`, no remote ref).

- **What was built (base `4defc5c`..tip `a44e4c2`):**
  - `f68edc4`: conflict-free merge of `be240ae` (t1 strip damage-scoping chain
    `7c31ce0..be240ae`, carrying `f858022` and `660381e`) onto `main` `4defc5c`
    (carrying t2-closeout `c34a291`).
  - `c499a2e`: RED-FIRST unit pin `LUMEN_TEST(line_owed_survives_callback_throttle)`
    (`tests/test_panel_item.cpp:754`, closing the unpinned-latch strike from
    [[lumen-panel-t1-closeout]]) via an inert headless `panel_strip::test_frame_state`
    pointer seam (`modules/lx.shell.panel/items.cppm`, `nullptr` in production, cleared
    in `destroy()`), capturing `panel.strip` debug lines via `logger::global().set_sink`
    at `level::debug`: (a) throttled content change (`frame_due=false`) arms `line_owed_`,
    external frame advance retroactively emits `draw entries=2 hidden=0 focused=1 ` once
    and clears latch (second idle pass 0); (b) throttled change + `frame_due` flipping
    true falls through via `owed_due`, emits, and clears latch; (c) engine-painted hover
    never arms `line_owed_` and emits 0 lines. Counterfactual RED
    (`evidence/2026-12-08-t1-closeout/line-owed-red.log`, head `f68edc4`, `be240ae`
    latch hunks reverted: 9 tests, 1 failed at `test_panel_item.cpp:814: got 0 lines,
    armed=0`, exit 1) → GREEN (`line-owed-green.log`, head `c499a2e`: 9/9 PASS, exit 0).
  - `a44e4c2`: confirmed review fix (low) — dropped write-only `hovered_`,
    `logout_hovered_`, `apps_hovered_` (`items.cppm`) and three dead `panel_hit*`
    queries in `pointer_motion()` (`items.cpp`), aligning the comment with direct
    `committed_` hit-testing in `pointer_button`/`pointer_scroll`; full rebuild
    (`cmake --build build/test -j2`, 38/38 targets — honoring the stale-BMI trap).
- **Owner M2 decision recorded:** owner chat 2026-12-08 (`"t1 - close"`) retired the
  falsified 0.05–0.15 ms hover-p50 M2 target and adopted the six-criteria letter (cell
  rect `(130,4,444,24)` only 240/240; full-strip 252→3–4; sweep commits 506→256; M3
  491.9–499.5 vs base 503.5–509.6 µs/frame at `660381e`, no regression; M1 flat
  +0.43%/+0.5%; M2 p50 0.43–0.44 vs 0.45–0.46 ms). Recorded in
  `evidence/2026-12-08-t1-closeout/m2-decision-packet.md` (:76-85, :94-117) and closed
  in `.zcode/TODO.md:212-223` (`- [x]`) on `main` (noting landing stays gated).
- **Measured / tested evidence at tip `a44e4c2`** (`scripts/classify-change.py`:
  `["logic", "seat-surface"]`, `render_path=false`, `bench_ab=false`, `goldens=false`;
  `scripts/diff-hygiene.sh 4defc5c` 0 violations across 5/5 files;
  `scripts/check-layer-graph.py` 333 files / 865 edges clean):
  - **ctest:** `ctest -N` computed 166 tests identically at baseline and gate
    (`evidence/2026-12-08-t1-closeout-land/ctest-count-{baseline,gate}.log`, 161 under
    `-LE bench`); post-fix regate `ctest-fix-regate-r1.log` (19:13, after 19:09 rebuild)
    **160/161 PASS**, all 12 `test_panel_*` PASS, sole red `#112 test_protocol_conformance`
    (owner-signed-off `known_red` session-lock failure, baseline-identical in
    `ctest-baseline.log` 18:01: 6/242 HEADLESS-1, 7/242 active eDP-1).
  - **Brokered real-seat smokes at tip `a44e4c2`** (active Session 12,
    `LUMEN_SMOKE_SCALE=1`, `/dev/input/event16`, 0 foreign input in `watch.jsonl`):
    `drag-smoke-logs/run.log` (19:15:36, `ticket-20261208191517-971569-24244`) **VERDICT:
    PASS** 10/10 (g-latency hover p50 8.6 ms / move p50 9.7 ms, `errors+warnings=0`,
    `budget-summaries=0`); `app-smoke-logs/run.log` (19:25:35,
    `ticket-20261208191536-972328-32254`) **VERDICT: PASS** 175 PASS / 5 WARN / 0 FAIL
    (4 known GTK rows + 1 scoped PSI warn from `zcode.server`, staged 0 KiB/65536;
    E1–E6 PASS incl. E2, N5/N6/N8 PASS, 387 `panel.strip` draw lines in `panel.log`).
    Superseded `c499a2e` window (18:20–18:30) also PASS (`175/6/0`, +1 host present stall).
  - **Review noise:** raised 1 / confirmed 1 / refuted 0 / preexisting 0 (`a44e4c2` clean).
- **Why gate held `BLOCKED` (two stale provenance docs short of HEAD):** after
  `a44e4c2` (19:11:21), the operative 19:15–19:25 seat pair ran on freshly rebuilt
  `lumen-panel` (19:09:53), but `evidence/2026-12-08-t1-closeout/machine-context.txt`
  still stamped `tip_sha: c499a2e` (18:20–18:30 window) with no `machine-context.txt`
  for the 19:15–19:25 window, and `m2-decision-packet.md:94` (mtime 18:17) still
  stamped `"final closeout tip c499a2e"`. Substantive code, binary freshness chain,
  ctest, and seat passes all certified — unblock is documentation-only (re-stamp both
  records at `a44e4c2` faithfully recording the 19:15–19:25 window, or re-run in a
  recorded window, then re-gate READY → merge → merged-tree ctest → SSH push).
- **Host & workflow traps discovered (disproven theories noted):**
  - **Inactive logind Session 12 & greeter session-ID drift**
    (`evidence/2026-12-08-t1-closeout-land/session-12-attribution.md`): round-1 ctest
    failed 3 non-virtual protocol tests (`test_shell_bridge` 19/88,
    `test_window_protocols` 9/50, `test_pointer_protocols` 19/32 — `.zcode/TODO.md:487`
    family; disproven as panel regression — reproduced identically on unmodified `main`
    `4defc5c`). At 18:20:02 logind dropped Session 9, promoting `dimmus` Session 12
    (`tty3`) to `sd_uid_get_display(1000)`; restoring greeter `lumen-dm` (**Session 21**
    on `tty1`, NOT hardcoded `15` — disproven) left Session 12 `Active=no`, starting
    those tests paused (`drm_start_inactive_=true`). `sudo loginctl activate 12` greened
    all 3 (`ctest-active12-rerun.log`, 3/3 PASS, zero code edits).
  - **`ui-bench` exit 2 mislabeled as +25% regression (2nd strike; 1st
    [[lumen-psi-warn-attribution]]:37):** operator-requested `ui-bench` exited 2 at
    19:25:36 (`20261208-a44e4c2.seat.log` only, script-asserted ticket, no JSON, ~93.5 s
    before `ctest-count-gate.log` — matching `scripts/bench-warmup.sh:92` `warm_host`
    settle abort on kernel 7.3.7 vs 7.2.15 baseline; `lumen-ui-bench` does not link
    `lx.shell.panel`). `scripts/ui-bench.sh:1067` exits **1** on regression and **2**
    only on environmental aborts, yet `.zcode/workflows/lumen-development-studio.dwf.ts:1008`
    maps every `exitCode !== 0` to `"gate FAIL (p50 +25% or worse)"` without saving
    stdout/stderr — disproven as regression (establishes neither pass nor regression).

**Why:** any post-review commit invalidates earlier tip-stamped provenance side-cars even
when the fix is dead-field cleanup and binaries/smokes re-ran cleanly; mapping a script's
environmental exit-2 abort to a regression label turns a host-settle refusal into a
phantom failure.

**How to apply:** query `PREV_SESSION=$(loginctl show-seat seat0 -p ActiveSession
--value)` dynamically (never hard-code `15`) and keep Session 12 active until full ctest
completes; after any post-review commit, update `machine-context.txt` and decision packet
tip stamps before gate; treat `ui-bench` exit 2 as environmental COULD-NOT-RUN unless a
JSON exists. Related: [[lumen-panel-t1-closeout]], [[lumen-panel-strip-damage-scoping]],
[[lumen-t2-render-wake-and-micro]], [[lumen-t2-render-wake-and-micro-closeout]],
[[lumen-psi-warn-attribution]]; the 2026-12-08 resume of this landing (fix round broke
the pinned candidate, NOT_READY) continues in [[lumen-panel-t1-closeout-land-resume]].

Rule proposal: (1) 2nd strike of `ui-bench` exit-2 regression mislabel — branch
`.zcode/workflows/lumen-development-studio.dwf.ts:1008` on `bench.exitCode === 1`
(regression) vs `=== 2` (environmental COULD-NOT-RUN) and capture stdout/stderr to the
evidence dir; (2) 4th+ strike of provenance docs stamped short of HEAD — have smoke
wrappers echo `git rev-parse --short HEAD` after `seat-lock: acquired` and add a pre-gate
check asserting `machine-context.txt` and packet `tip_sha` match `HEAD`.
