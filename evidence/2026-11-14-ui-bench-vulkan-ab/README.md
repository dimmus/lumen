# The ui-bench vulkan ~2x mode: what it is not, and what triggers it

Recorded 2026-11-14 evening (notebook `iritur`, i7-5500U, hasvk, kernel 7.2.15, AC
power, battery full), worktree `smoke-bench-harness-green`, build `build/test`
(preset `test`). Every round below is a fresh
`setarch -R build/test/lumen-ui-bench --scenario S2 --backend <B> --frames 36000
--warmup 120 --pin 3` under the gate's quiet-CPU hold (global PM-QoS latency 10 µs +
cpu3 `performance`), as `scripts/ui-bench.sh` runs it. Artifacts: `ab-vulkan.log`,
`rounds/`, `procstat-samples.log`, `profile/`.

## The question

The gate's three held vulkan runs of 2026-11-14 14:32
(`tests/bench/results/iritur-08fd3c-vulkan/20261114-143237a{,-2,-3}.json`) read S2
frame p50 71.0 / 34.7 / 33.5 µs against the 36.74 µs baseline — the first FAILED the
p50 gate, the next two passed. The task's prime hypothesis: hasvk rasterizes on the
CPU and its worker threads run off the held core — hold ALL cores (or pin the whole
process) and the mode goes away.

## The prime hypothesis is refuted

`ab-vulkan.log` (4 interleaved rounds per arm, same pin, `setarch -R`):

| arm                                                   | S2 frame p50 (rounds)        |
|-------------------------------------------------------|------------------------------|
| A — the gate's hold (PM-QoS + cpu3 performance)       | 71.0, 70.5, 78.2, 72.2       |
| B — PM-QoS + performance on ALL FOUR CPUs             | 73.6, 70.1, 71.0, 53.1       |

The arms are indistinguishable. `ps -L` sampling (`rounds/*.placement`) shows the
bench's every thread on cpu3 (main, bench thread, Lumen's disk/traceq workers) —
nothing of the process runs elsewhere; hasvk spawns no worker threads at all.

## Six more mechanisms excluded, with the instrument that excluded each

1. **The pinned core's clock.** `/proc/cpuinfo` MHz (APERF/MPERF) sampled at 2 Hz
   through slow rounds (`procstat-samples.log`, hunt rounds): cpu3 sits at
   2.39–2.89 GHz, identical in slow and fast rounds. `scaling_cur_freq` (the
   request) is constant 2.394 GHz under the performance governor.
2. **Deep idle states.** PM-QoS 10 µs held throughout (the gate verifies it);
   `tick_idle` p50 0.17–0.21 µs in every round, slow and fast alike.
3. **Package heat / turbo budget.** `x86_pkg_temp` 51–62 °C in slow rounds; forcing
   the slow pole by heating (GPU pinned at RP0 for two rounds, `profile/s2-heat-*`)
   produced fast rounds (37.3, 36.1) — heat does not trigger it.
4. **The iGPU's own frequency.** Pinning `rps_min_freq_mhz` to RP0 (950 MHz) cut the
   `gpu` stage 81→30 µs and changed nothing on the CPU side (arm C 50.1/44.0/44.2 vs
   arm D 46.9/42.7/44.2 — within the era's drift).
5. **The SMT sibling.** cpu1 (cpu3's sibling, own policy under `intel_cpufreq`) is
   0.0 % busy during slow rounds (`/proc/stat` deltas).
6. **Process memory state.** Slow vs fast run JSONs differ in nothing structural:
   RSS 19540 vs 19544 kB, minor faults 194 vs 195, `pipeline_cache_bytes_loaded`
   equal, `layout_solve.warm.p50` 1.68 vs 1.66 µs. `/proc/buddyinfo` shows hundreds
   of order-10 blocks free through the slow eras (no THP scarcity).

Also excluded by construction: kernel 7.2.15 driver growth (G5's finding — the mode
is pure timing) and anything code-side — the mode moves the same binary between
33 and 78 µs within minutes.

## What the mode is

- **Vulkan-backend-only.** An S2 `--backend none` round run amid a slow vulkan era
  read 26.31 µs against its 27.28 µs baseline (`rounds/s2-none-check.json`).
- **Uniform ~2.1x on the memory-bound CPU stages** (tick, reconcile, layout, emit,
  order, encode, submit), while `update` (register-bound xorshift), `tick_idle`
  (L1-resident) and `layout_solve.warm` (small working set) stay at baseline and the
  `gpu` stage moves only +7–10 %. `perf stat` on a fast round: IPC 1.84, 0.30 M
  dTLB-load-misses, 0.52 M LLC-load-misses — flat counters across eras.
- **A per-sample mixture, not a per-run state.** A fast run's S2 layout p95
  (45.5 µs in the baseline itself) sits at the slow pole's p50 — every run carries
  both poles; only the ratio drifts, on a minutes timescale, with sharp transitions
  between consecutive 37 s rounds (71.2 → 35.9).
- **A wandering state, not a deterministic trigger.** Onset was not reproducible:
  4-minute idle gaps followed by a first round read 32.9 and 32.6 µs (fast pole,
  `rounds/s2-idle-*`) — but a slow first round also appeared 30 s after a fast one
  (the hunt block) and after 7 quiet minutes (the ring block). What IS
  reproducible: sustained bench load usually relaxes it — blocks that opened slow
  reached the fast pole by round 2–4 (ring: 71.2 → 35.9; hunt: 72.6, 70.0, 57.4 →
  38.8) — with one era that never recovered in 8 consecutive rounds (the first A/B
  block, governor toggles interleaved) and one that sat mid-pole for 6 rounds (the
  GPU-pin block, rps writes interleaved).

That signature — memory-bound work halved at constant core clock, everything small
or register-bound untouched, GPU activity required (`none` immune), relaxed by
sustained load — is the package's uncore/ring domain dwelling in a low state and
ramping back under load. The knob that would pin it (MSR 0x620,
`UNCORE_RATIO_LIMIT`) was first recorded here as refusing writes (EIO); that was
wrong — no transcript of the refusal exists in `ab-vulkan.log` or `rounds/s2-ring-*`,
and a direct test on this host (2026-11-14) reads 0x620 as 0x71b on all four CPUs
(min ratio 7 — a floor allowed to dwell low — max ratio 27) and writes the same
8 bytes back with no error (kernel lockdown `[none]`). Whether the hardware honors
a *raised* min ratio is untested (the value was not changed on the owner's host),
so holding the state via the MSR is an open, untried avenue — not a closed one;
there is no turbostat on the host to read the live ratio either.

## What the gate does about it

`scripts/ui-bench.sh` warms the host into its measured state before the measured
scenarios and refuses to judge a host that will not settle: a short unmeasured S2
probe of the run's backend runs first; while its frame p50 sits above the settle
threshold derived from the baseline, the script runs full-length unmeasured warm-up
rounds (bounded), re-probing; if the pole is not reached it exits 2 — the run is not
comparable to the baseline, exactly like a quiet-CPU hold that cannot be verified.
The baselines stay the fast-pole numbers they were recorded as; a slow-mode run is
never called a regression and never called green.

Three consecutive held `--backend vulkan` gate runs after the change (commit
b5eac2b, 22:10–22:15): probe settled on the first try each time; S2 frame p50
36.06 / 40.16 / 35.88 µs against the 36.74 µs baseline — `0 failure(s), 4 warning(s)`
(the open G5 driver-growth rows), exit 0 each. Full outputs:
`gate-vulkan-{1,2,3}.out`, result JSONs under `gate-results/`.
