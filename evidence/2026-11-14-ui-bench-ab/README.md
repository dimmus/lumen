# ui-bench on the notebook: why the committed 2026-11-03 baselines failed, and what changed

Recorded 2026-11-14 on the notebook (iritur, i7-5500U, hasvk Vulkan backend, kernel
7.2.15, Mesa unchanged since 2026-11-03 per /var/log/pacman.log — only the kernel moved
7.2.11→7.2.14 on 11-03 and →7.2.15 on 11-10). Worktree `smoke-bench-harness-green`.

## The question

`scripts/ui-bench.sh` against the committed `iritur-08fd3c-*` baselines failed with six
timing failures (`none` backend): S2 idle paths +300 %, S3 order +26 %, S4 update +371 %.
Regression on main, or the host? Judged per the noise memory's discipline — interleaved
A/B, `setarch -R`, same pin (CPU 3), the script's own frame counts — with four binaries to
separate code from build flags:

| id | code               | CXX flags                                  |
|----|--------------------|--------------------------------------------|
| A0 | 97f59a4 (baseline) | -O3               (what the baseline used) |
| A1 | 97f59a4            | -O3 -march=native -mtune=native            |
| B0 | HEAD (7c3e3a1)     | -O3                                        |
| B1 | HEAD               | -O3 -march=native -mtune=native (the gate) |

(`-march=native` entered the release preset in 43d2831, 2026-11-10 — a week after the
baselines were recorded.) Three interleaved rounds, `ab-driver.log` has the schedule.

## Finding 1: no HEAD code regression

`ab-none-medians.txt` (medians of 3 rounds). A0 — the baseline's own code and flags —
does not reproduce its stored numbers either (S2 tick_idle stored 0.955 µs, A0 today
0.24–2.36 µs): the host moved, not the code. The focused A0-vs-B1 pass over S2
(`rec-ab.txt`, 4 interleaved rounds) overlaps on every stage: reconcile A0
4.9/8.1/8.3/8.6 µs vs B1 12.7/5.9/5.9/6.0 µs, tick_idle A0 0.9/2.1/2.2/2.3 vs B1
3.8/0.4/0.4/1.4 — bimodal per run on both, indistinguishable.

The one stable, code-independent shift: S3 order +26…43 % with `-march=native`
(A0 21.0→29.9, B0 20.2→27.6; p50 within ±1 % across rounds). It is the merged preset
change, not HEAD — for the owner to weigh against the same flag's gains elsewhere.

## Finding 2: the bimodality is deep C-states and schedutil, and it is fixable

One binary's S2 whole-frame p50 read 29 µs or 75 µs with nothing changed; idle ticks
0.17 or 4 µs. The bench's frame clock is 1 ms; between frames the pinned core idles, and
hardware parks an idle core in C3-and-deeper states that flush its caches (exit latency
40 µs–2.6 ms here: C3 40, C6 133, C7s 166, C8 300, C9 600, C10 2600 —
/sys/devices/system/cpu/cpu*/cpuidle) whenever the `menu` governor guesses the sleep is
long enough — per run, not per sample. Under `schedutil` the ~5 % duty cycle moves the
core's frequency besides. Measured (S2, `--backend none`, pin 3):

| conditions                                   | frame p50 (runs)        | tick_idle p50     |
|----------------------------------------------|-------------------------|-------------------|
| nothing held (the old gate)                  | 73.3, 74.8, 43.3, 33.7… | 0.2–5.4           |
| PM-QoS latency 0 (busy-polls — do not use)   | 73.9, 41.9              | 0.18–0.22         |
| PM-QoS latency 10 µs only                    | 26.7, 31.9, 36.9, 42.5  | 0.20–0.24         |
| **PM-QoS 10 µs + cpu3 `performance`**        | **28.9, 28.6, 28.8, 29.3** | **0.169–0.170** |

Reproduce the pinning by hand (what `ui-bench.sh`'s `quiet_cpu_start` now does):

    sudo python3 -I -c 'import os, signal, struct
    fd = os.open("/dev/cpu_dma_latency", os.O_WRONLY)
    os.write(fd, struct.pack("i", 10))
    signal.pause()' &          # hold a 10 µs latency request: C1/C1E stay allowed, so
                               # nothing busy-polls; C3+ (cache-flushing) are never entered
    echo performance | sudo tee /sys/devices/system/cpu/cpu3/cpufreq/scaling_governor
    # … bench; then release the holder (kill it) and restore schedutil.

The QoS request is global and ends when its fd closes. A VM guest has neither deep idle
states nor a governor file and is left alone; a hold that cannot be verified in effect
(no passwordless sudo, a holder that died, a governor that did not take) fails the run
instead of measuring — numbers produced unheld carry the host's mode, not only the
code's, and the held baselines would then fail them on noise.

The five `iritur-08fd3c-*` baselines are re-recorded under that regime; the timing gate
is green on `none`, `cpu`, `gl`, `vulkan` and `client-cpu` (`gate2-summary.txt`).

## Finding 3: G5's mallinfo2 drift is the driver under kernel 7.2.15

`g5-ab.txt`: every one of the four binaries shows the same nonzero steady-frame
mallinfo2 growth on the GPU backends today (gl 2.4–4.5 kB, vulkan exactly 1072 B on S2
and S4, 0 on S3; `cpu`/`none` 0 everywhere) — including A0, the 2026-11-03 baseline
binary whose stored baseline recorded 0. operator-new on the UI thread stays 0 in all.
With Mesa unchanged, the kernel 7.2.14→7.2.15 upgrade is the only host delta. The gate
rule in `scripts/ui-bench.sh` is recalibrated accordingly (operator-new stays absolute;
mallinfo2 fails above the baseline's delta, warns as an open gate at or below it).

## Finding 4: the app-smoke rows that are the Vulkan backend's, not the harness's

Same session, `app-smoke --join-seat-session` on the notebook: baseline 145 PASS /
31 FAIL / 1 WARN; after the host-calibration fixes 158 PASS / 19 FAIL / 0 WARN, twice
with identical row statuses. Of the 19, four belong to other tasks (Z1 Z6 Z7, the
PSI clean-log row). The other fifteen fail on capabilities the Vulkan composite path
does not have, and are reported by the harness as backend-limited WARNs naming the gap
(owner decision, 2026-11-14):

- SIGUSR1 debug read-back, GL path only (`write_screenshot` reads the GL scanout target,
  compositor_impl.cpp; documented on `request_screenshot`, lx.compositor.cppm):
  S2, T4, T7, L2, L3, Q4, O2, O6, M1, N6, Y1 (and Z1).
- Window (toplevel) capture refused on Vulkan ("window capture needs the GL or CPU
  backend", wire_capture.cpp `create_session`): Y2, Y5, Q6 (and Z6, Z7).
- Capture dma-buf buffers offered on GL only (wire_capture.cpp): Y4 `into dmabuf`.

The Z rows fail for these same gaps, not a broken portal frontend — worth knowing before
the follow-up task starts.

## Final gates (after the recalibration)

`gate-final-summary.txt` (the gl re-run's full output is committed as `gate-final-gl.out`,
re-run 2026-11-14 after the quiet-CPU hold verification landed): `none` 0/0, `cpu` 0
failures / 9 warns, `gl` 0 failures / 7 warns, `vulkan` 0 failures / 4 warns, `client-cpu`
0/0 — every backend exits 0; the remaining warns are the open G5 driver-growth rows (the
bench binary's own G5 verdict says fail for them; the script reports that as "still fails,
open in the baseline too", as it does for every open gate).
