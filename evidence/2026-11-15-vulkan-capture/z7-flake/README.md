# Z7 (portal window screenshot) — the flake's layers, 2026-11-15 evening session

Host: the iritur notebook (hasvk). Reproduction: LUMEN_SMOKE_SCALE=1 LUMEN_BUILD_DIR=$PWD/build/test
bash scripts/app-smoke.sh --join-seat-session --only Z   (uinput holder open)

## Rates observed this session

- original build (no fixes): 5 FAIL / 6 streak runs (run2-style passes appear when
  the compositor is slowed by an attached tracer: every strace/gdb-slowed run passed)
- full-suite runs (the committed evidence): ~50% — run1 FAIL, run2 PASS

## Layer 1 — the portal backend SIGSEGV (FIXED: service.cpp)

coredumpctl: pid 2575731, SIGSEGV at run 9 (10:23:28), in lx::portal::run_service;
disassembly: after_events() returns having answered (req_.reset()), then
  mov 0xa0(%rax),%rdi with rax=0  →  req_->ov->pump_ui() on the null req_.
Trigger: the key dispatched by pump_ui finishes the overlay (Z3's Esc); the very
next after_events() answers and destroys it. Timing-dependent (~1 in 10 runs).
Fixed by re-checking req_ after every after_events() in the service loop.

## Layer 2 — the system-installed backend stealing the interface (FIXED: portal-session.sh)

journal, original committed run1: 09:01:37 a /usr/libexec/xdg-desktop-portal-lumen
  instance logs 'serving ... on display lumen-z5r' MID-RUN (a previous session's
  display, via the user manager's stale activation environment).
journal, run 9: after the layer-1 crash dropped the bus name, systemd D-Bus
  activation started that binary and it answered Z4, Z7, Z8:
  10:23:40 xdg-desktop-portal-lumen[2576240]: Screenshot ... target=2
  10:23:40 ... connection lost: Broken pipe / the ui connection broke / answered 2
The stale binary predates 416e7c7; when it serves Z7, Z7 fails.
Fixed by masking xdg-desktop-portal-lumen.service for the session's duration.

## Layer 3 — remaining: the compositor kills the backend's fresh ui connection

With layers 1-2 fixed the build backend serves Z7 (its log carries target=2), and
the connection still dies. strace on the compositor, three failing runs:

run 4 (09:57): accept4(fd 62) at .466055 = the portal's ui connection;
  the render thread, whose fence churn had been closing number 62 all second,
  closes 62 at .466969 → wl_client destroy (.4676) → the portal's first
  roundtrip: 'connection lost: Connection reset by peer'.
run 3 (09:53): same shape, close(62) at .857222, 113 ms after the accept.
run 11 (10:35): the worker thread (the meminfo-ticking one) closes
  69,68,62, then 68 AGAIN (0.5 ms apart, both succeeding) at .114 — fd 62 was the
  ui socket accepted at .10x; the main thread's client-destroy cascade follows.

Related real defect found and FIXED on the way (not the killer): a rejected atomic
commit left p.composited_fence holding a consumed fd — every retry re-passed the
corpse to the kernel (unbounded 'no present in 250ms' streaks) and dup-EBADF'd 170×/run
(publish_commit_timing); the corpse's number, once reused, was closed again by the next
composite's discard_fence. Fixed by drop_consumed_fence() on the failed-commit paths;
verified: 0 EBADF lines, 0 present-stall warnings in 10 streak runs since.

The killer's close itself still needs a symbolized backtrace from a FAILING run —
every tracer-slowed run passes (the ~1 ms exposure window after accept4 closes).
Next step for the owner: debug build, gdb 'catch syscall close' conditioned on the
socket's fd (read live from the accept), one unthrottled streak.

## RESOLVED (round 6, same day) — see ../z7-fixed/README.md

The killer's close was caught from failing runs with an LD_PRELOAD close
auditor (tracer-slowed runs pass, so gdb could not see it):
`release_fence_mailbox::publish`'s `close(old)` of a stale number that
accept4 had reused for the portal's fresh UI connection — line-level via
the publish_release_fence tail call at compositor_impl.cpp:11143. The
stale number came from `take_sample_fence(!wanted)` returning the fence it
had just closed; the kernel never closes an IN_FENCE_FD (mainline source —
`sync_file_get_fence` only takes a reference), so the kernel-consumption
theory above and the F_GETFD probe were guarding a fiction. Fixes:
b6b1f55 (KMS-layer in-fence ownership + syncobj mailbox + probe deleted),
f7640f9 (take_sample_fence never hands on a closed fd). Seat proof at
final head: three consecutive full-Z runs 8/8 PASS, full app-smoke 176/0/1
(the PSI tmpfs row only), drag-smoke PASS, zero import-refused lines.
