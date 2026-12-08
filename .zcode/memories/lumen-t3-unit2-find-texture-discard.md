---
name: lumen-t3-unit2-find-texture-discard
description: "2026-12-08 notebook iritur hasvk (branch zcode/task/t3-unit2-find-texture, bdc02bc..e2df6ce, 2 commits): Unit 2 of the parked t3 branch split clean — 512-entry direct-mapped find_texture cache (e2df6ce = 649b744, patch-id 1084112e identical) + dedicated damage-limited lookup bench row (8f1fdaf, 192 tex × 512 draws, 64×64 composite_region); brokered 8+8+2-round interleaved A/B (4-byte PM-QoS, performance governor, taskset pin, per-iteration gpu.take): call −9.35% 6/8 OVERLAPPING (task spread 49.1%), reversal block −2.72% 2/3 with sign flips +21.1%/+10.4%, lookup GPU flat +0.12%, 7 vk hashes byte-identical → DISCARD per AGENTS.md §1.2, gate NOT_READY by design, branch + evidence delivered for owner confirmation, never merged/pushed; review noise 0/0/0+0"
summary: "t3 unit2 find_texture cache (8f1fdaf+e2df6ce on bdc02bc): A/B call −9.35% 6/8 overlapping, reversal −2.72% 2/3, GPU flat, 7 hashes identical → DISCARD per §1.2; review noise 0/0/0+0"
modules: lx.gfx, tests, scripts
topics: bench-ab, vulkan, hasvk, texture-cache, noise-floor, discard, review-noise, ui-bench, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur (`card1` nouveau, `card2` i915 HD 5500 BDW GT2 hasvk
hardware Vulkan — decisive backend, not BLOCKED-ON-HOST): `zcode/task/t3-unit2-find-texture`
in `/home/dimmus/lumen-wt/t3-unit2-find-texture`, cut from `bdc02bc`, tip `e2df6ce`, worktree
clean at tip through review/gatekeeper. Gate **NOT_READY by design** — the acceptance-mandated
DISCARD terminal state (a READY verdict would auto-merge+push in the studio's landing phase,
which acceptance 4 forbids for a sub-noise memo). Never merged or pushed; branch + worktree
kept for owner DISCARD confirmation, deleted only at closeout. Evidence: the worktree's
gitignored `evidence/2026-12-08-t3-unit2-find-texture/` (analysis.txt adjudication,
base/task-r1..8.txt, orig-r1..2.txt, run-ab.sh, run-ab-rev.sh, ctest-*.log, hash captures,
seat-status-*, run1-host-load-contaminated/).

- **What was built (2 commits, scope strictly 3 files, +171/−1):** `8f1fdaf` — dedicated
  damage-limited `find_texture lookup (192 tex, 512 draws)` row (`tests/bench_composite.cpp:423-495`):
  192 distinct textures in slots 4..195 (< `k_max_textures=256`), 512 small quads per frame
  inside a 64×64 damage rect via `composite_region` (fragment/encode GPU work minimal),
  per-call `composite_region` CPU timed separately from the fence poll, `gpu.take(comp)`
  drained every iteration, n=240 frames/round. `e2df6ce` — cherry-pick of 649b744,
  **content-identical** (my `git patch-id --stable` run: both `1084112e10771946a6045506cd54d4efedc27881`),
  zero Unit 1 baggage: 512-entry direct-mapped id→slot cache (`k_texture_cache=512`, Knuth
  hash, `vk_renderer.cppm:760-764`; lookup validated `entry.id==id && textures_[entry.slot].used
  && textures_[entry.slot].id==id` :1597-1599; linear scan kept as ground-truth fallback;
  maintained at the `alloc_texture`/`destroy_texture` slot lifecycle sites, collision drop
  `entry.id==id` :1651) + `texture_lookup_survives_forget_and_reupload` in
  `tests/test_dmabuf_composite.cpp` (collision, forget, slot reuse, re-upload + pixel readback).
- **Correctness evidence:** 25/25 `test_dmabuf_composite` on hasvk at e2df6ce (25 = 24+1,
  suite #148 Passed 1.53 s); the red-proof (break destroy-invalidation + slot-id validation →
  1 failed, then restored) is commit/packet-asserted and NOT archived to evidence — treat as
  claimed. Tests-enabled suite: `ctest -N` = 166 registered identically at baseline and gate
  (`ctest-count-baseline.log` / `ctest-count-gate.log`, both "Total Tests: 166");
  `ctest-round1.log`: 160/161 `-LE bench`, sole red #112 `test_protocol_conformance` failing
  the same 7 session-lock sub-checks at baseline (22:11, base tree) — covered by
  `tolerance.known_red`, an owner sign-off item. `layer_graph` PASS; `diff-hygiene.sh bdc02bc`
  exit 0. Brokered real-seat smokes PASS (operator-added evidence): drag-smoke 11/11, 0 warn
  (ticket-20261208225852-1263952-976); app-smoke 175 PASS / 6 environmental WARN / 0 FAIL
  (ticket-20261208225912-1264755-15833).
- **Zero-GPU-regression gate held:** lookup-row GPU flat 0.423→0.424 ms (+0.12%, spread 2.4%);
  all 7 `hash vk` pixel rows byte-identical between base-hash.txt and task-hash.txt (my diff
  of the hex columns); large scenario GPU rows swing −41.05%..+11.64% in BOTH directions with
  untouched-`bdc02bc` orig mid-range — the wandering hasvk mode
  ([[lumen-ui-bench-noise-and-g7]]) — so those rows neither indict the CPU-side cache nor
  certify GPU flatness above host noise.
- **DISCARD adjudication (card acceptance 4 / AGENTS.md §1.2):** the ~40 µs/call (~78 ns/draw)
  directional win is real and cleanly resolvable in a fast-pole window — forward B→T r1..r3:
  call 0.407→0.368 ms, −9.58%, 3/3, 0.5% spreads, NON-OVERLAPPING — but fails the full
  protocol: all 8 rounds −9.35% (median call 0.406 vs 0.368 ms), 6/8, OVERLAPPING, task
  between-round spread 49.1% (base 26.1%); the card-mandated reversal block r6..r8 collapses
  to −2.72%, 2/3, OVERLAPPING; per-round sign flips (r5 +21.1%, r6 +10.4% — task SLOWER) trip
  the card's "any regression" STOP clause. Never keep a sub-noise memo on faith; at realistic
  desktop draw counts the effect is ~0.5 µs/frame.
- **Measurement provenance (all 18 rounds):** every round meta stamps git sha + isolated
  `liblx.gfx.so.0.3.0` sha256 (7ceeea20… base=orig vs a1cd8d6d… task; LD_LIBRARY_PATH-separated
  binary/library sets, no mid-run rebuilds), 4-byte binary PM-QoS 10 µs hold mark-verified,
  cpu2 governor performance, `setarch -R taskset -c 2`, a `seat-lock: acquired class bench`
  ticket per round. Run 1 invalidated by a concurrent host build (loadavg 6.2–7.9, CPU rows
  ~2.5× inflated) and quarantined under `run1-host-load-contaminated/`.
- **Workflow bookkeeping gap (not evidence against the change):** the studio's ui-bench step
  invoked `./scripts/ui-bench.sh` with no `--backend` flag
  (`.zcode/workflows/lumen-development-studio.dwf.ts:1004`), and `dwf.ts:1008` maps every
  non-zero exit to "gate FAIL (p50 +25% or worse)" — but `scripts/ui-bench.sh:33-36` defines
  exit 2 = COULD NOT RUN (exit 1 = FAIL), so the observed exit 2 (quiet-CPU/warm-up abort on
  the `--backend none` default) is neither pass nor regression evidence; `--backend none`
  would exercise `ui_vk_renderer`, not `vulkan_compositor::find_texture`, anyway. The real-seat
  smoke logs likewise sit outside `evidence/`, omit git HEAD, and carry only the scripts'
  self-echoed ticket lines.
- **Gaps a decisive re-test would close (if the owner wants one instead of confirming
  DISCARD):** the lookup row prints an arithmetic mean over 240 frames
  (`bench_composite.cpp:489-491`), not per-frame p50/p95 — single-frame spikes inflate whole
  rounds (task-r5 0.546 ms, base-r4 0.509 ms); `run-ab-rev.sh` started r6 after a ~104 s
  idle gap with no warm-up round; the `--hash` captures carry tickets but no argv/git/lib-sha
  meta lines (variant attribution rests on filenames). Next experiment: p50/p95 + mandatory
  warm-up + meta-stamped hashes.
- **Test-coverage gap:** `texture_lookup_survives_forget_and_reupload` re-uploads id_a via
  `alloc_texture` (which reseeds through `find_texture`, whose slot-id validation masks a
  stale entry), so `destroy_texture` cache invalidation is not pinned in isolation, and
  colliding-bucket preservation (`entry.id != id` at :1651), `bind_imported`,
  `atlas_page_texture` and `shutdown()` cache paths are uncovered; `test_dmabuf_composite`
  has no `_vk_validation` ctest target (unlike the four other vk-validation tests).

**Why:** a real directional effect with a clean non-overlapping forward block can still be
sub-noise — the variant's own between-round spread (49%) swamped a 9% effect, and the
card-mandated reversal block is what exposed it; the reversal pair is the arbiter, not the
first block.

**How to apply:** never merge a change whose win does not beat its own run-to-run spread
across the full protocol including the reversal block; run interleaved A/B with per-variant
process isolation, per-iteration `gpu.take` drain, and meta-stamped rounds; treat ui-bench
exit 2 as COULD NOT RUN, never as a regression number. Related:
[[lumen-t3-vk-single-pass-identity]] (Unit 1 NEEDS_REDESIGN, the parked branch),
[[lumen-ui-bench-noise-and-g7]], [[lumen-t2-render-wake-and-micro-closeout]].

Review noise: raised 0 / confirmed 0 / refuted 0 / preexisting 0 — the review found nothing
to fix in the diff; the gaps above are analyst-identified measurement-design improvements,
not defects in the change.

Rule proposal: second strike of the unwarmed-round trap (t3's `run-probe.sh` ran
unheld/unwarmed; this task's `run-ab-rev.sh` started r6 after a ~104 s idle gap with no
warm-up) and second strike of hand-rolled bench-ab runners (t3's unbrokered `run-ab.sh`;
this task's disciplined but still hand-rolled pair) — build the shared repo bench-ab wrapper
(t3's standing proposal): brokered via `scripts/seat-lock.sh`, 4-byte PM-QoS, git+lib-sha
meta stamp, mandatory per-variant warm-up round after any idle gap, per-frame p50/p95 (not
means), and reject hand-rolled runners and mean-only rows at gate intake.
