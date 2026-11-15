# Spurious 'critical pressure' under app-smoke — fixed — 2026-11-15

Task `memory-pressure-green` (branch zcode/task/memory-pressure-green, base f84e2dd =
zcode/task/vulkan-capture-green). Host: the `iritur` notebook (i915 HD 5500 + hasvk,
eDP 3200×1800), the host where the PSI clean-log row failed every app-smoke run.

## Root cause (measured)

The verdict never came from PSI or the GPU budget — it was the **staging pool's
measurement**:

- `runtime.psi` produced **zero** transition lines in every failing log (the only
  `runtime.psi` line is the start-up one); `psi_monitor` was armed on the harness
  cgroup's `memory.pressure` and never fired.
- The GPU pool cannot trip it here: hasvk (vulkaninfo, this host) reports one
  DEVICE_LOCAL heap of 15.53 GiB with **budget 8.36 GiB** (available-derived) and
  usage 0 for a fresh process; the compositor's i915 fdinfo during the run shows
  ~207 MB resident → ~2.4 % of budget.
- The arenas are essentially unused (`tick()` reports them near empty).

What fired instead: `tick_ui` reported `shm_store_.bytes_held() +
shm_pool_.bytes_mapped()` against the 64 MiB `staging_budget_bytes`
(compositor_impl.cpp, before the fix). `bytes_mapped()` counts

1. **power-of-two size classes** — a 3200×1800 fullscreen shm update is 23.04 MB but
   takes a 32 MiB block (+39 %), and
2. **cached spare blocks** — a released block stays mapped up to 1 s for reuse
   (`k_staging_idle_ns`), by design.

A fullscreen client therefore maps two 32 MiB blocks = **exactly 67,108,864 bytes =
100 % of the budget** while the bytes actually staged and awaiting upload are ≤ 23–46 MB
and the host has ~9.5–12 GiB available.

Live proof (diagnosis run, before-fix binary = f84e2dd, `lumen-ctl --json status` polled
every 60 ms against the smoke's control socket): during every critical sample
`memory.pressure == "critical"` held with `staging_bytes` **pinned at exactly
67108864**; 53 consecutive critical samples; the rest of the run never exceeded
35,651,584 (one 32 MiB block). Provenance: that poll's raw TSV is **not in the tree** —
the ad-hoc poller truncated and reused a single /tmp output path, and the after-fix run
overwrote the diagnosis run's file (only `after-fix-health-poll.tsv` survives), so these
figures are live-observed, not re-derivable from this repository. What is committed pins
the same conclusion: the size-class arithmetic (`shm_upload_pool` in
lx.compositor/protocols.cppm — a 23.04 MB fullscreen update rounds to a 32 MiB block and
`k_max_in_flight_bytes` is 64 MiB, so two mapped blocks = 67,108,864 = exactly 100 % of
budget, past the 90 % critical threshold) and the battery-log correlation below. All 4–9
warnings per run (this run: 4, from its harness summary, also unretained; the
vulkan-capture battery's final-head log: 9) land after `map id=… app_id=lumen-probe
w=3200 h=1800` — every one follows a fullscreen probe map (correlation scripted over
the battery log: 9/9).

The response made it worse: each critical transition runs `shm_pool_.trim()`, which
unmaps the cached 32 MiB block, so the next fullscreen commit must `mmap` a fresh block
and fault its pages instead of reusing the cached one — mapped climbs straight back to
64 MiB → critical again. 4–9 warnings per run, plus pointless `import_cache`
evictions (staging is host anon memory; evicting GPU imports freed nothing).

## The fix

Pressure now judges the **backlog** — `shm_upload_pool::bytes_in_flight()` (bytes
staged and not yet uploaded) — not mapped bytes (`compositor_impl.cpp` `tick_ui`, the
health report, and one definition everywhere). A cached spare block is capacity, not
consumption; the 64 MiB budget is the pool's own drop point
(`k_max_in_flight_bytes`, where `acquire` starts declining updates), so 100 % means
"updates are being dropped" and critical (90 %) means drops are imminent — thresholds
unchanged, their meaning restored. The warn line now names the pools that moved
(`critical pressure — evicting caches (staged X KiB of Y budget, gpu …)`) so the next
wrong verdict is a grep, not an instrumented run. The log line's stable prefix is
untouched (no script greps past it).

## A/B (same host, same seat, same scenarios)

- Before (f84e2dd binaries): app-smoke 176 PASS / 0 WARN / 1 FAIL — the FAIL is the
  clean-log row, `errors+warnings=4`, all four `compositor.memory: critical pressure`.
  (Battery logs in `../2026-11-15-vulkan-capture/`: 6–9 warnings per run, same single
  FAIL row.)
- After (fixed binary): run 1 176 PASS / 1 FAIL (T3 timing flake — passed on rerun;
  T1/T3 are the documented flake family), run 2 176 PASS / 1 FAIL (N8 idle-sleep —
  caused by this session's own 60 ms `lumen-ctl` poller waking the control socket:
  ~17 wakes / 10 s is exactly the poll rate; disclosed, not a code effect), **final
  run without the poller: 177 PASS / 0 WARN / 0 FAIL, clean-log row
  `errors+warnings=0`, zero `critical pressure` lines** (`final-run/`).
- Fullscreen-probe phase render timings (4000-line window after the first fullscreen
  map; before = the battery's final-head log, after = `after-fix-compositor.log`):

  | metric | before | after |
  |---|---|---|
  | composite_us p50 / p95 | 189 / 4255 | 197 / 4250 |
  | encode_us p50 / p95 | 222 / 6177 | 222 / 6235 |
  | render_us p50 / p95 | 429 / 9445 | **229 / 6473** |
  | critical-pressure warns | 9 | **0** |

  render_us halves at p50 and drops 31 % at p95 — the trim→remmap thrash is gone;
  composite/encode are unchanged (within this host's run-to-run noise).
- Backlog observed after the fix (`after-fix-health-poll.tsv`, 60 ms polls through a
  full run): `memory.pressure` normal in 5875/5875 JSON samples (59 earlier polls
  returned `down` before the compositor served), max `staging_bytes` 23,040,000 —
  exactly one 3200×1800×4 fullscreen frame, 34 % of the 64 MiB budget, held for a
  single 60 ms sample with zeros either side; every other sample ≤ 3,413,124
  (≈ 3.3 MB — the backlog uploads complete within a frame).

## The signal survives where it is real

- Unit: `staging_pressure_judges_the_backlog_against_the_drop_point`
  (test_runtime_memory) — 50/64 MiB backlog → moderate, 61/64 → critical; PSI combine
  tests (test_runtime_psi) untouched and passing; `pool_backlog_reaches_the_cap_where_
  updates_are_declined` (test_shm_staging) pins 100 % of the budget to the pool's
  actual drop point.
- PSI and the GPU budget are untouched: the VM's genuine tmpfs PSI spikes still raise
  critical through `on_external_pressure`, and a genuinely-tight host still trips the
  GPU pool (hasvk's budget shrinks with available memory while usage stays).
