# The battery at the branch's true final head (fixes round, 2026-11-15 evening)

Code head: 7fbfccb on zcode/task/vulkan-capture-green (this directory's
commit adds the evidence on top, as every evidence commit before it; the
binaries below were built at exactly 7fbfccb). Host: the iritur notebook
(hasvk on i915), the round-6 uinput holder live throughout (pid 2692863,
/dev/input/event16, REL-capable). Injection explicit on every run:
pointer and relative `/dev/input/event16`, keyboard `/dev/input/event3`,
`LUMEN_SMOKE_SCALE=1`, absolute `LUMEN_BUILD_DIR=$PWD/build/test` — and
the prechecks beside each run carry the injection-device line the
acceptance asks for (precheck-app-smoke.txt, precheck-drag-smoke.txt,
precheck-z-relative.txt, postcheck.txt).

## The runs

- `app-smoke-logs/` — the full battery: **176 PASS / 0 WARN / 1 FAIL,
  VERDICT: FAIL** on the clean-log row only — the PSI tmpfs family
  (`compositor.memory: critical pressure`, 9 lines; red on clean
  baselines too, the same row the round-6 battery failed). All other
  warning lines are the provoked ones (the R-config's deliberately
  broken toml, the fake-shell zlm_shell_v1 denial, the L-row's abandoned
  locker) plus 3 tick_ui budget lines — the baseline's own families,
  nothing new. **Z1–Z8 all PASS**, Y4 dmabuf+shm, N8 PASS.
- `app-smoke-first-attempt-run.log` — the first battery attempt this
  round: 175/0/2, the extra FAIL being N8 (idle context switches: shell
  3 vs the 0 it wants, with tick_ui budget noise in the same run). A
  rerun of the N group (`n8-rerun-run.log`) PASSes N8 with the
  baseline's own numbers (shell 0, compositor main thread 11) — a
  one-run timing flake, discounted by rerun; the kept battery above
  passed N8 anyway.
- `drag-smoke-logs/` — VERDICT: PASS, the known window-move p95 latency
  warning family only (p95 47.6 ms over the 37.3 ms bar, slowest part
  display 21; the same family the round-6 drag PASS carried). The run's
  preamble noted a `WAYLAND_DISPLAY=lumen-0` env var inherited from this
  SSH session — the round-4 README's "another session" preamble, no row
  reads it.
- `z-relative-logs/` — `--only Z` run with a **relative**
  `LUMEN_BUILD_DIR=build/test`: **8/8 Z rows PASS, VERDICT PASS, exit
  0** — the exact invocation shape that failed Z2–Z6 with "response
  None" (round 3's 01:11/01:23 runs and the round-5 gate-workflow
  battery at the old tip). portal-z2.log answers `response 0` where the
  failing runs' frontends logged "No such interface". This is the fix
  (scripts/portal-session.sh absolutizes `$build`) verified under the
  original failure conditions, and the root cause of the tip-level
  Z2–Z6 "regression": a relative build dir dangled the `lumen.portal`
  symlink inside `/run/user/1000/lumen-portals-<socket>/`, the frontend
  journal read "Error loading .../lumen.portal" (evidence in
  ../../smokes/gate/README.md), and the frontend never learned the
  Lumen backend serves Screenshot/PickColor — a harness cause, not a
  code regression. The backend-direct rows (Z1/Z7/Z8) passed all along.

## The EINVAL disclosure (and its non-reproduction)

The round-6 battery (`../app-smoke-final/compositor.log:28730`, at
f7640f9, 09:13:14) contains one `drmModeAtomicCommit rejected: invalid
state (EINVAL)` during the Z7 window-screenshot session, followed by 131
`commit=failed` frames and 8 consecutive "no present in 250ms" warnings
— a ~2 s screen freeze inside a run whose clean-log FAIL was attributed
to the PSI row alone. That family exists nowhere in the pre-branch
round-4 battery; the misattribution is corrected here.

Across today's runs at this head (two full batteries, a Z run, an N run,
a drag run — ~15 000 debug-logged commits) the family did not reproduce
(grep counts 0 in every compositor.log kept here), and the kernel log of
the original window is silent on the refusing check, so the kernel-side
trigger stays unproven. The product defect it exposed is fixed in
7fbfccb's history ("drm: a state-rejected commit can no longer wedge the
present path blind"): a persistent EINVAL-class rejection now forces a
full modeset after 10 consecutive failures (bounded recovery, under the
250 ms watchdog) and the one error per failure streak names the rejected
request's facts, so a recurrence is root-causeable from the compositor
log alone.

## History note

This branch's history was rewritten (authorized: nothing pushed) before
these runs: the round-6 commit that mixed the z7-fixed evidence with the
drm_timeline errno log-format change is now two commits (the code one
below the evidence one, its message no longer claiming "all seat
evidence at final head"), and the follow-up correction commit is folded
into them. Hashes above f7640f9 therefore differ from the morning
records and memory notes.
