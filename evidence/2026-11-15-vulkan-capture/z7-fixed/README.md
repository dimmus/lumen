# Z7 closed (round 6, 2026-11-15) — the killer caught, the chain fixed

Final head: f7640f9 on zcode/task/vulkan-capture-green. Host: the iritur
notebook (hasvk), uinput holder live throughout (pid 2692863, event16,
started from this tree's script — REL-capable).

Correction (the tip commit was not evidence-only): 3a4441e, the commit
that wrote this directory and claims "all seat evidence at final head",
also changed code — the `release-fence import refused` debug line in
modules/lx.gfx/drm_timeline.cpp gained its errno argument (log text only;
no code path, fence or fd touched). The seat evidence below was therefore
taken at exactly f7640f9, one code change below the certification-time tip
3a4441e = f7640f9 + that log-format change. Behaviorally inert, but the
claim as written is wrong: it is f7640f9's code that was certified, not
the tip's.

## The catch

The z7-flake README's plan (gdb `catch syscall close`) could not work: every
tracer-slowed run passes (its own caveat). Instead: an LD_PRELOAD close
auditor (kept out of the tree; ~50 ns per close: fd + caller return address
+ CLOCK_MONOTonic ns into a 1M ring, accept4 marked, dumped at exit) ran on
failing runs — Z7 failed 3/3 at the round-6 starting head, so the window
stayed open and the killer was caught with line-level attribution.

Findings, all from those runs:

1. The kernel-consumption theory is disproven from mainline source:
   `drm_atomic_plane_set_property` handles IN_FENCE_FD with
   `sync_file_get_fence`, which only takes a fence reference — the kernel
   NEVER closes an in-fence fd, on any path. The F_GETFD probe guarded a
   fiction.
2. The kill (3/3 runs, same shape): `release_fence_mailbox::publish`'s
   `close(old)` closed a stale fd number that `accept4` had just reused for
   the portal's fresh overlay UI connection (fd 62, wl_client_create;
   killed 68-71 ms later via the publish_release_fence tail call at
   compositor_impl.cpp:11143; wl_client_destroy within 2 ms; the portal
   logged 'the ui connection broke').
3. The stale number's source (the chain's first domino, pinned by
   disassembly of the close preceding each failure):
   `capture_renderer::take_sample_fence(!wanted)` closed the sample fence
   AND returned its dead number; the capture drain published it into the
   mailbox. Unwanted is exactly Z6's window screencast (its cast client
   uses no explicit sync) — 117-119 dead publishes per run, matching Z6's
   cast frame count, every one on the recycled fd 62.

## The fixes (commits b6b1f55 + f7640f9)

- lx.drm owns the in-fence for the commit call: success closes it and
  reports consumption by clearing the request's field; failure leaves it
  untouched and open (the proven kernel contract). The F_GETFD probe is
  deleted; the compositor follows the reported word.
- The release-fence mailbox holds the newest composite fence as a
  persistent DRM syncobj (import on publish — the fd closed inside the
  call; drmSyncobjTransfer onto client release points — Mutter's shape).
  No fence fd number crosses a frame boundary.
- take_sample_fence(!wanted) consumes the fence and returns -1 — a dead
  number is never handed on.

## Seat evidence at final head (this directory)

- z-streak-final{1,2,3}.log: three consecutive `--only Z` runs, 8/8 Z rows
  PASS each, VERDICT PASS, and **0 `release-fence import refused` lines**
  in the compositor logs (the origin fix's signature; the pre-fix runs
  showed 117-119).
- app-smoke-final-head.log: full suite, **176 PASS / 0 WARN / 1 FAIL** —
  the FAIL is the PSI clean-log row (`compositor.memory: critical
  pressure`, tmpfs; red on clean baselines too). All 15 backend-limited
  read-back rows, Y4 dmabuf+shm and Z1-Z8 PASS (24 named rows verified).
- drag-smoke-final-head.log: VERDICT PASS (the known window-move p95
  latency warning family).
- Prechecks beside each run: holder pid/etime, loadavg, no stray
  compositor.

Reproduce: LUMEN_SMOKE_SCALE=1 LUMEN_BUILD_DIR=$PWD/build/test
bash scripts/app-smoke.sh --join-seat-session --only Z (holder open).
Pre-fix contrast: the same three runs at the round-6 starting head failed
Z7 3/3 (the auditor logs of those runs are summarized above; the auditor
itself lives outside the tree).
