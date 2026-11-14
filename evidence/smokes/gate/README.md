# Gate-time seat smokes, 2026-11-15 round 4 (this branch's final HEAD 28e2ef3)

Both smokes ran from this worktree's tests build (`build/test`, passed as an
**absolute** `LUMEN_BUILD_DIR`) with `LUMEN_SMOKE_SCALE=1` and **no
`LUMEN_INJECT_*` environment**: the nodes were autodetected by device name and
bound the REL-capable holder this branch's `scripts/uinput-mouse.py` created
(pid 1766725, `/dev/input/event17`, `REL=103`) — line 1 of each `run.log` says
so. Unlike the round-2/3 runs, `WAYLAND_DISPLAY`/`DISPLAY` were unset in the
invoking environment, so the drag `run.log` carries no "another session is
running" preamble either.

- `drag-smoke-logs/run.log` — **`VERDICT: PASS`, exit 0, zero warnings**: rows
  a–j all PASS; row g's window-move p95 sat at 25.6 ms against the 37.3 ms WARN
  bar (cursor p95 19.6 ms). The first attempt was at level — no warm-up retry
  needed this time.
- `app-smoke-logs/run.log` — **158 PASS / 15 WARN / 4 FAIL**: the 15 WARNs are
  the backend-limited rows naming the Vulkan composite path's gaps (the SIGUSR1
  read-back, window capture, capture dma-buf); the 4 FAILs are the owner-owned
  Z1/Z6/Z7 and the PSI clean-log row (`compositor.memory: critical pressure —
  evicting caches`). The portal frontend group **Z2–Z5 passed** — `Z2.ppm` and
  the three PNGs under `Z-pictures/Screenshots/` are its output.
- `precheck-seat-smokes.txt` (01:02:57, before the drag run) /
  `precheck-app-smoke.txt` (01:31:15, before the kept app run) /
  `postcheck-seat-smokes.txt` (01:42:03) — host state around the runs: no
  compositor before or after, no concurrent smoke, the holder alive throughout,
  loadavg ≤ 0.61.

**Not kept, and why (the round-3 "portal flake" root-caused):** two app-smoke
attempts (01:11, 01:23) run with a *relative* `LUMEN_BUILD_DIR=build/test`
failed exactly Z2–Z5 with `response None`. That is not a timing race:
`portal_session_start` does `ln -s "$build/share/.../lumen.portal"` into
`/run/user/1000/lumen-portals-<socket>/`, and a relative target dangles inside
that directory — the frontend journal of every failing restart reads `Error
loading .../lumen.portal: No such file or directory`, so the frontend never
learns the Lumen backend serves Screenshot/PickColor and every frontend-routed
row returns None. The same mechanism explains the 23:32 Nov-14 regression
(relative build dir) and the 22:14 Nov-14 pass plus the VM's 177/177 (absolute
build dir / default `${ROOT}/build/release`). Follow-up: absolutize `$build`
(or copy the files) in `scripts/portal-session.sh`; not fixed in this task.
