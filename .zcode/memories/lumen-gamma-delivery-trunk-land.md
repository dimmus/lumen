---
name: lumen-gamma-delivery-trunk-land
description: "2026-12-29: gamma trunk LANDED — main integrated 119d758, suite 173/173, ticketed smokes PASS, merged; landed = gamma-LUT commit path only; gamma-control wire deferred (TODO row 9)"
summary: "gamma trunk land 2026-12-29: main integrated 119d758, suite 173/173, ticketed smokes PASS, merged; landed = gamma-LUT commit path, NOT the gamma-control wire (deferred, TODO row 9)"
modules: lx.drm, lx.compositor, tests, .zcode
topics: gamma, wlr-gamma-control, commit-timing, landing, seat-evidence, integration, broker
supersedes: lumen-gamma-delivery-trunk
metadata:
  node_type: memory
  type: project
---

# Gamma delivery trunk landing (2026-12-29, notebook iritur)

The 2026-12-22 BLOCKED state (ticketed smokes owed, seat occupied) closed this session:

- **Integration first, smokes second** (freshness rule): main (fb3f668 — video campaign,
  NV12, cursor idle, wl_compositor v7, the single-cppm consolidation, conformance
  hermeticity, lumen-perf) merged INTO `zcode/task/gamma-delivery-trunk` in its worktree
  → `119d758`. The `git merge-tree` preview said `.zcode/TODO.md` was the ONLY conflict —
  the cppm consolidation auto-merged with the gamma chain's code cleanly. TODO resolved to
  main's rows + the trunk's one gamma doc-rows row (its open shell-background duplicate
  dropped — main's closed version stands).
- **Gate:** tests-enabled build green (2104 steps, no dyndep assert); ctest 173/173 —
  **no known-red needed**: the conformance hermeticity fix (27a1b07) is in this tree via
  main, so `test_protocol_conformance` passes outright.
- **Seat round** (desktop compositor down, broker queue empty; rig
  `scripts/uinput-mouse.py --output 3200x1800` from the CURRENT script → event16):
  drag-smoke VERDICT PASS (204 content presents); app-smoke VERDICT PASS — warnings
  exactly the documented environmental set (B6 GTK rows, G11 GTK→foot, host-present-stalls
  12), protocol errors exactly the provoked ones, Z portal rows PASS. Tickets recorded in
  both verdicts. Evidence:
  `../lumen-wt/gamma-delivery-trunk/evidence/2026-12-29-gamma-delivery-trunk-seat-evidence/`.
- **Trap worth keeping:** app-smoke demands `lumen-probe`, which is a tests-enabled
  target — `LUMEN_BUILD_DIR=build/release` fails its preflight ("lumen-probe is missing");
  point app-smoke at `build/test` (drag-smoke is fine on the release tree). The release
  build is still wanted for drag-smoke's production-binary legs.
- **Gate by tree identity:** the trunk already contained main (fb3f668 is the integration
  merge's parent), so `git diff zcode/task/gamma-delivery-trunk HEAD` post-merge is empty —
  the merged tree IS the tree the gate measured; no redundant re-run, and no CPU load
  added under a parallel session's A/B.
- **Parallel-seat coordination observed live:** a `video-polish` A/B round (socket
  `lumen-ab-1003090-*`) grabbed the seat at 19:19 — one minute after my smokes finished.
  Left strictly alone per the owner's 2026-11-28 rule; the landing is pure git work.
- TODO row "Ticketed seat smokes still owed on the gamma delivery trunk" closed with the
  evidence pointer. Still open in the gamma family: the trunk's own row — the lx.drm gamma
  commit path landed without its doc rows.
- **PROVENANCE CORRECTION (2026-12-29, later the same day):** the landing commit message
  (ee6b1e6) says "wlr-gamma-control-v1 lands" — that OVERSTATES what the trunk carried.
  The trunk's commits are the lx.drm gamma-LUT commit path (a49e52e) + fixes + tests; the
  `zwlr_gamma_control_manager_v1` wire layer, ADR-007 Part 7, the protocols/README and
  manifest updates and a brokered lumen-probe gamma client round were a DELIBERATE
  DEFERRAL recorded in the trunk's own TODO row ("...ride the wire-layer unit, as one
  gated delivery"). wlr-gamma-control-unstable-v1 is fetched + manifested but NOT
  advertised as of this landing. The merge commit message is immutable (pushed); this
  record and TODO row 9 are the corrected attribution.
