---
name: lumen-notebook-tablet-seat-evidence-closeout
description: "Close-out chronology of notebook-tablet-seat-evidence (2026-12-10, iritur): the MSC_SERIAL=4 fuckup forensics and its live proof, the overwritten first probe round, the environmental drag/app-smoke FAILs (no injection rig open), the two declared-but-unfixed new defects, and the disclosed evidence-hygiene residuals"
summary: "close-out: uinput-tablet rig forensics — serial-0 was the rig's MSC_SCAN bug (corrigendum), probe logs overwritten once, drag/app smoke FAILs staged rig-less, 2 defects declared unfixed"
modules: scripts
topics: tablet, uinput, evidence-provenance, seat-smoke
metadata:
  node_type: memory
  type: project
---

Close-out chronology for [[lumen-notebook-tablet-seat-evidence]] (split off 2026-12-10 to
keep the main record under the 120-line cap; facts verified on iritur the same day).

- **MSC_SERIAL fuckup, full story:** `3378a32` shipped `MSC_SERIAL = 4` — kernel truth
  (`/usr/include/linux/input-event-codes.h`) is MSC_SERIAL 0x00 and code 4 is MSC_SCAN;
  libinput 1.32.0's `tablet_process_misc` assigns `current_tool.serial` only from
  EVDEV_MSC_SERIAL and `break`s on MSC_SCAN, so the rig's serial events hit the ignored
  case and `wire_tablet.cpp:463`'s `if (t->serial != 0)` never sent hardware_serial —
  while the rig docstring (:26-27, :37-38) and PROVENANCE.txt (:30-31) recorded
  "libinput reads the uinput pen's serial as 0 (non-unique)" as a platform limitation.
  `75e4980` fixes the constant (bit `scripts/uinput-tablet.py:123`, emit `:192` follow
  it) and PROVENANCE gains a CORRIGENDUM (:159) retracting the claim. Live proof: the
  post-fix probe re-run (ticket `ticket-20261210041606-439501-4387`) vs the preserved
  pre-fix capture — `diff probe-run.serial0/probe.log probe-run/probe.log` = exactly the
  two tool-added lines now carrying serial=4660 (0x1234) / serial=22136 (0x5678). Run 2
  (author-side client, 30/30) and both input-smoke A/B arms ran the faulty rig, but no
  assertion of theirs keyed on the serial — verdicts stand, declared rather than re-run.
- **Overwritten evidence:** the first probe round's probe.log/outer.log were overwritten
  by the final green run — a disclosed never-overwrite violation; only the deliberately
  preserved `probe-run.serial0/` kept the original, and without it the serial fix would
  be unprovable. Preserve pre-fix artifacts under their own dir when a fix changes
  observable output.
- **Environmental smoke FAILs:** drag-smoke (`ticket-20261210042233-446594-3542`) and
  app-smoke (`ticket-20261210043412-470928-7515`) both VERDICT: FAIL — staging, not
  code: no injection rig was open at all (the t2 leftover mouse holder pid 370030 was
  deliberately killed pre-run and never restarted; no compositor log contains any
  "Lumen Inject" device). Every FAIL row is injection-dependent (drag: 11×
  "no absolute axis 0 (EINVAL)" zero-motion; app: 282 EINVALs + the script's own NOTE to
  restart the holder; 80 FAIL / 93 PASS where PASS = exactly the rows not needing
  injected pointer motion), while both compositors' own run: rows PASS with 0
  errors/warnings. Required smokes=false for this diff class, so not gate-blocking; a
  clean same-day post-ec706cf PASS baseline exists (t2's record, tickets
  `…023233`/`…023253`). Corrective rerun NOT done — smallest deciding experiment: start
  this tree's `scripts/uinput-mouse.py` holder, re-run both smokes ticketed.
- **New defects declared by review, un-fixed, non-blocking** (unreachable via the
  committed drivers' usage): `8644ddf`'s `sys.exit` raises SystemExit, bypassing the
  `except Exception:` cleanup (`scripts/uinput-tablet.py:397-407`) and leaking the
  already-installed udev rule on the no-/dev/uinput path (pre-fix the raw OSError was
  caught and the rule removed); the busy-guard (:421-443) is check-then-set — a
  one-bytecode re-entry window only an adversarially timed second SIGUSR1 could hit
  (the committed drivers wait for "sequence done", so latent only).
- **Evidence-hygiene residuals, disclosed:** no result.json/hash bundles for any
  capture; ctest argv unrecorded (the 163-of-168 reading is from output shape; counts
  recomputed via `ctest -N` = 168 both ends); the gate ledger's "baseline green /
  re-gated green" wording is known-red shorthand — every cited ctest capture shows the
  one known-red failure and no filtered-green capture exists in this task's evidence;
  drag-smoke-logs/ + app-smoke-logs/ sit at worktree root, not under `evidence/`;
  captures split across 2026-12-09/2026-12-10 dir names though all runs are Dec 10;
  the pad ring/strip/mode_switch wire proof (full-probe-run, 30/30) rests on
  `tablet-full-probe.c` which is intentionally not committed; the rig has no unit test
  (harness-scripts demands ctest only — suite coverage indirect, functional proof
  seat-side).
- **Stale-rig strike count:** the unlanded preflight rule of
  [[lumen-adr014-shell-dbus52-tray-gate]]:45 gains another entry — smokes failed with no
  rig open after a deliberate kill-without-restart; t1's record counted strike 5.
