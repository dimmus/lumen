# Notebook full green matrix — the owner's acceptance (2026-11-15/16)

One recorded session set on the notebook (`iritur`, real hardware: `i915`
`/dev/dri/card1` boot-VGA + `nouveau`, eDP 3200×1800@59 Hz), chained on all four
predecessor fixes — smoke-bench-harness-green, vulkan-capture-green,
memory-pressure-green (this branch's ancestry) and unit-pair-green (merged in,
below). Every leg green; nothing red, nothing papered over.

## Tree and topology

- Base: `zcode/task/notebook-full-green-audit` cut from `zcode/task/memory-pressure-green`
  at `6d68155` (which sits on `zcode/task/vulkan-capture-green` `f84e2dd`, which sits on
  `zcode/task/smoke-bench-harness-green` `062f3e6`).
- **Merge commit `c316906`** — `git merge zcode/task/unit-pair-green` (`255e757`, cut from
  main as a sibling): the task card requires the matrix on a tree that carries all four
  fixes. Scopes disjoint; `git merge-tree` previewed clean; the merge is a plain union
  bringing the ui-gallery golden substitution, the `test_task_model` expectations fix, the
  `/evidence/` gitignore policy and TODO/memory bookkeeping. Only code change vs `6d68155`:
  `tests/test_task_model.cpp` (rebuilt before the matrix; `ninja` then no-work).
- Binaries: the **tests-enabled** build `build/test` (`LUMEN_BUILD_TESTS=ON`) at `c316906`
  — the same binaries the ctest suite ran; `scripts/build-fresh.sh` preflight exit 0.
  All seat/bench invocations used the absolute `LUMEN_BUILD_DIR` (the vulkan-capture
  round-6 lesson: a relative path dangles the portal-session symlinks).
- Seat: smokes via `--join-seat-session`, `LUMEN_SMOKE_SCALE=1`. Injection device
  "Lumen Inject Mouse" = `event16`, holder pid 2692863 (started from the
  `smoke-bench-harness-green` worktree whose `scripts/uinput-mouse.py` is byte-identical
  to this tree's — `diff` clean; `B: EV=f`, `B: REL=103`, so absolute + relative + wheel;
  the same holder served the vulkan-capture and memory-pressure batteries). Both seat
  runs logged `[INFO] compositor.gfx: Vulkan composite path active` — the decisive
  backend on this host.
- Serialized: no `lumen-compositor` process, no smoke script, load ≤ 0.64 before and after
  every leg.

## Verdict per leg

| # | Leg | Verdict | Evidence here |
|---|-----|---------|---------------|
| 1 | Full tests-enabled ctest | **PASS — 134/134, exit 0** (77.39 s; a second consecutive full run 77.37 s) | `ctest/LastTest.log`, `ctest/summary.txt` |
| 2 | drag-smoke | **PASS — exit 0, `VERDICT: PASS`, zero warnings** (11/11 rows PASS; run row `errors+warnings=0`) | `drag-smoke-logs/` |
| 3 | app-smoke | **PASS — exit 0, `VERDICT: PASS`, 177 PASS / 0 WARN / 0 FAIL** (all Z portal rows Z1–Z8 PASS; clean-log row `errors+warnings=0`) | `app-smoke-logs/` |
| 4 | ui-bench gate | **PASS — vulkan exit 0, 0 failures** (4 warnings, all `G5 still fails (open in the baseline too)` — driver-side mallinfo2 growth 1072 B, identical to the baseline's own); **none exit 0, 0 failures, 0 warnings** | `ui-bench/gate-vulkan.out`, `ui-bench/gate-none.out`, copied result JSONs |
| 5 | Memory-pressure warnings | **PASS — zero** `critical pressure` lines and zero memory-related WARN/ERROR lines in both seat compositor logs (only `compositor.memory` line is the INFO DRM-fdinfo report) | `grep` over `app-smoke-logs/compositor.log`, `drag-smoke-logs/compositor.log` |

### Leg detail

1. **ctest** — `ctest --test-dir build/test --output-on-failure -LE bench` on the merged
   tree: `100% tests passed out of 134`, exit 0. The task card says "133/133" after
   unit-pair-green's record; this lineage carries one more non-bench test than that tree —
   `smoke_harness`, registered in the root `CMakeLists.txt` by smoke-bench-harness-green
   (verified `Test Passed.` at slot 74/139 in `ctest/LastTest.log`; the load-bearing claim
   is the ctest registry — diffing the two trees' `add_test(NAME …)` sets in the root
   `CMakeLists.txt` leaves exactly `smoke_harness` — while the `tests/` dir itself differs
   by 12 files, not one: `tests/smoke_harness.sh`, added by smoke-bench-harness-green,
   plus 11 files this branch's ancestry modified relative to unit-pair-green's tree
   (`tests/bench/baseline/iritur-08fd3c-{client-cpu,cpu,gl,none,vulkan}.json`,
   `tests/clients/lumen-portal-probe.cpp`,
   `tests/test_{content_update,kms_vkms,runtime_memory,shm_staging,vk_capture}.cpp`;
   unit-pair-green's own `tests/` change, `test_task_model.cpp`, is identical in both
   trees after the merge)) — so
   the merged tree's all-green is **134/134** — the same "everything green" bar, count
   explained. `test_kms_vkms` and
   `test_kms_vulkan_scanout` really ran on i915 (the latter SKIPs only its vkms half:
   `LUMEN_TEST_VKMS=1` gates it). The `failed` strings in `LastTest.log` are "N tests,
   0 failed" sub-summaries and expected error-path fixtures (xkb compile-failure tests).
2. **drag-smoke** — `LUMEN_BUILD_DIR=…/build/test LUMEN_SMOKE_SCALE=1 bash
   scripts/drag-smoke.sh --join-seat-session --logs …/drag-smoke-logs`: `VERDICT: PASS`,
   exit 0, **no `(warnings: …)` suffix**. The g-latency row that WARNed in the
   memory-pressure gate-time corroboration (p95 46.7 ms, display-dominated) passes on the
   quiet serialized host: cursor p95 24.3 ms, window move p95 22.7 ms — both under the
   37.3 ms (2× refresh + 4 ms) tail budget; window-move **median 12.8 ms** (median split
   compositor 8.2 / gpu 0.8 / display 1.4). Presents logged: content 195, cursor 150.
3. **app-smoke** — same env, `scripts/app-smoke.sh --join-seat-session --logs
   …/app-smoke-logs`: `VERDICT: PASS`, exit 0, **177 PASS / 0 WARN / 0 FAIL** — matching
   the memory-pressure final acceptance. The Vulkan-capture capability rows that WARNed
   before vulkan-capture-green are real PASSes now (Y1/Y2/Y4 dmabuf, Z1–Z8 incl. the
   interactive frontend Z2/Z3/Z4/Z5/Z6 and locked Z8); the PSI clean-log row that FAILed
   before memory-pressure-green is a PASS (run row `errors+warnings=0`).
4. **ui-bench** — `LUMEN_BUILD_DIR=…/build/test bash scripts/ui-bench.sh --backend
   {vulkan,none}` on the merged tree (result JSONs keyed `20261116-c316906`): both gate
   outputs carry `== quiet CPU: PM-QoS latency 10 us held, cpu3 governor schedutil ->
   performance` and `== host warm-up: probe 1 S2 frame p50 …` (37.26 µs vulkan / 29.4 µs
   none, both under the settle threshold) — the hold and the warm-up discipline were in
   effect, so the numbers are comparable to the stored baselines. vulkan: 0 failures,
   4 warnings, every one `G5 … open in the baseline too` (the driver's own 1072 B
   mallinfo2 growth, disclosed open gate, not a regression — run and baseline agree);
   two consecutive exit-0 runs (first unpiped, `gate-vulkan.out` is the second). none:
   0 failures, 0 warnings. Copied JSONs: `ui-bench/vulkan-20261116-c316906{,-2}.json`,
   `ui-bench/none-20261116-c316906.json` (originals also live under
   `tests/bench/results/iritur-08fd3c-{vulkan,none}/`, local-only per the results-dir
   policy).
5. **Memory-pressure** — `grep -c "critical pressure"` = 0 on both seat compositor logs;
   `grep -cE "\[(WARN|ERROR)\].*memor"` = 0 on both. This is the memory-pressure-green
   acceptance holding on the merged tree with the fullscreen probe maps and screencast
   dmabuf sessions of app-smoke exercised (the exact workload that produced 9/9 spurious
   critical WARNs before `d24e1f3`).

## What is committed vs kept local

- Committed: everything under here **except the 22 raw `.ppm` frames** (~313 MB) the
  suites capture (`Y*.ppm`, `Z*.ppm`, `lumen-screenshot-*.ppm`) — the accepted
  vulkan-capture convention (`evidence/2026-11-15-vulkan-capture/app-smoke-final/`, 273
  files, zero PPMs) keeps the PNG/mkv renderings and all logs; the PPMs stay on disk in
  this worktree, untracked (and `/evidence/` is gitignored since the unit-pair-green
  merge, so the commit adds them explicitly with `git add -f`).
- Timeline (all +05): ctest 23:50–23:51, drag-smoke 23:54, app-smoke ~00:00–00:04,
  ui-bench 00:05–00:08 on 2026-11-15/16.

## Escalations

None — no leg is red. The only deltas against the recorded predecessor numbers are
explained above (ctest 134 vs the card's 133; ui-bench vulkan's four open-gate G5
warnings, identical to baseline and disclosed as open by the bench itself).
