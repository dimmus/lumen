# Gate-time seat smokes, 2026-11-14 round 2 (this branch's final HEAD)

Both smokes ran from this worktree's tests build with **no `LUMEN_INJECT_*`
environment**: the injection nodes were autodetected by device name and bound the
REL-capable holder this branch's `scripts/uinput-mouse.py` created (pid 1766725,
`/dev/input/event17`) — line 1 of each `run.log` says so. The pre-REL trap of the
round-1 committed gate run (pointer `/dev/input/event16` via
`LUMEN_INJECT_POINTER`, no REL_X/REL_Y) is gone: R1/R4/W1/W2/W4 pass.

- `app-smoke-logs/run.log` — **158 PASS / 15 WARN / 4 FAIL**: the 15 WARNs are the
  backend-limited rows naming the Vulkan composite path's gaps (the SIGUSR1
  read-back, window capture, capture dma-buf), the 4 FAILs the owner-owned
  Z1/Z6/Z7 and the PSI clean-log row. The portal frontend group Z2–Z5 passed this
  time (the frontend came up; in the round-1 run it had not).
- `drag-smoke-logs/run.log` — **`VERDICT: PASS` with zero warnings, exit 0**:
  row g's window-move p95 sat under the 37.3 ms threshold (the run before it, not
  kept here, WARNed at 47.8 ms on the host's display-side tail — one retry).
- `precheck-seat-smokes.txt` / `postcheck-seat-smokes.txt` — host state around
  the runs: no compositor before or after, no concurrent smoke, the holder alive.
