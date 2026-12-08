---
name: lumen-t3-vk-single-pass-identity
description: "2026-12-08 notebook iritur hasvk (483759f..d777315, 10 commits): Vulkan single-pass identity composite pixel-exact (F16 RTZ truncation + runtime 1x1 probe) but +33–37% GPU on hasvk (5.00 vs 3.66 ms same-set; 3.33→4.44 ms interleaved) and 22–27x ctest startup inflation from unconditional ensure_single_pipeline(); Unit 2 find_texture cache (649b744) has no base A/B; review noise 5/5/0+0 all fixed; gate NEEDS_REDESIGN, unmerged, t4 skips"
summary: "t3 vk single-pass identity (483759f..d777315): pixel-exact, +33–37% GPU on hasvk + 22–27x ctest startup; review 5/5/0+0 fixed; NEEDS_REDESIGN, unmerged, t4 skips; Unit 2 needs split A/B"
modules: lx.gfx, tests
topics: vulkan, composite, encode, f16, damage, bench-ab, color, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on notebook iritur (`card1` nouveau, `card2` i915 Intel HD 5500 BDW GT2
hasvk hardware Vulkan — decisive backend, not BLOCKED-ON-HOST): `zcode/task/t3-vk-single-pass-identity`
in `/home/dimmus/lumen-wt/t3-vk-single-pass-identity` (re-pointed from survey base `b56293a`
to post-t2-closeout main `483759f`, 10 commits `afc67a4..d777315`; true diff = 31 files
`build`/`logic`/`render-path`; workflow packet classified vs `b56293a` = 70 files adding
`seat-surface`/smokes). Gate **NEEDS_REDESIGN** — branch + evidence to owner, never merged
or pushed; `t4` skips per the ask. Artifacts: `evidence/2026-12-07-t3-vk-single-pass-identity/`
and `evidence/2026-12-08-t3-vk-single-pass-identity/` in the worktree.

- **What was built:** Unit 1 (`afc67a4`, `3f43583`, fix commits `4754c57`, `b668b88`, `55e080c`)
  — eligibility-gated single-pass identity composite (`vk_renderer.cppm` + `composite_single.frag`),
  gated after `plan_frame` on `pass_full_ && encode_full_`, black F16-exact clear, and every draw
  `blend_mode::opaque`/untinted/sRGB/no-blur/no-CM/no-lowered (premultiplied/lowered draws stay
  on the F16 intermediate to preserve linear-light blending). `slot_single_pass_` (reset in
  `begin_timing` after a stale-flag bug poisoned the next test's `encode_ns`) reports `encode_ns=0`.
  Unit 2 (`649b744`, `5813354`) — 512-entry direct-mapped id→slot cache over `find_texture`'s
  256-slot scan (scan retained as ground truth) + `find_texture memo (64 tex, 128 draws)` row.
  Tests added in `tests/test_dmabuf_composite.cpp`: `single_pass_frames_match_the_intermediate_path`
  (byte-equal readbacks + `encode_ns==0` via an invisible premultiplied probe draw) and
  `texture_lookup_survives_forget_and_reupload` (red-proven).
- **Binary16 traps:** the F16 color attachment store truncates (RTZ), not RTNE — `packHalf2x16`
  read one 8-bit level bright (6144 diff bytes). Branch-free RTZ (`3f43583`): normals via
  `((b - (112<<23)) >> 13) & 0x7FFF`, clamped 2^-24 subnormals, selected by all-ones mask (trap:
  `uvec4(bvec4)` gives 0/1, not bit masks — first rewrite rendered black). Pre-existing worktree
  build dir was wiped/reconfigured fresh (ccache-stale trap).
- **Decisive hasvk GPU regression (falsifies acceptance #3, AGENTS.md §1.2 STOP):**
  - Interleaved A/B (`base-r1..r5.txt` vs `task-r1..r5.txt`, 1920×1080): `composite, 2 targets
    same size` GPU median **3.333→4.443 ms (+33.3%, 5/5 worse)**, `(2/3)` **1.463→1.988 ms (+35.9%,
    5/5 worse)**, `alternating sizes` **2.377→3.203 ms (+34.7%, 5/5 worse)**, `fullscreen + small
    opaque menu` **4.475→4.693 ms (+4.9%, 5/5 worse)**; mixed two-pass `full damage` held flat
    (4.093→4.093 ms).
  - Post-fix same-binary A/A probe (`probe-r1..r3.txt`, 60 frames/row): 2-draw opaque single-pass
    **4.999–5.004 ms (`encode 0.000`) vs two-pass 3.655–3.667 ms (+36.5% / +37%)**; branchy (4.97)
    and branch-free (5.00) match. The 2.2 ms encode share is encode ALU + target write, not
    intermediate round-trip traffic (eDRAM-backed on BDW GT2); fusing per-draw decode+F16+encode
    loses occupancy.
- **Second design-level regression (suite startup 4–27× slower):** `composite_frame()` calls
  `ensure_single_pipeline()` unconditionally before `single_pass_eligible()`
  (`vk_renderer.cppm:3976-3984`, compiling monolithic `composite_single.frag` + `b668b88`'s sync
  1×1 `vkWaitForFences` probe): `test_dmabuf_composite` 1.38→28.31→30.34 s (22×),
  `test_vk_capture` 0.25→6.68 s (27×), `test_deco_titles` 0.31→1.32 s (4×) across
  `ctest-baseline.log` → `ctest-round1.log` → `ctest-fix-regate-r1.log`.
- **2026-12-08 review & fix close-out (review noise: raised 5 / confirmed 5 / refuted 0 /
  preexisting 0):** all five confirmed findings fixed and re-verified at `d777315`: (1) `4754c57`
  moved stale-claimant sweep above `finish_frame`'s early returns (`vk_renderer.cppm:3371-3374`);
  (2) `37dbdcd` committed `run-probe.sh` + `probe-r1..r3.txt` backing the 5.00 vs 3.66 ms quote;
  (3) `5813354` added `find_texture memo (64 tex, 128 draws)` row; (4) `b668b88`+`55e080c` added
  the one-time 1×1 F16 RTZ probe (`r_bits=0x3800`, fail-closed into `single_failed_`);
  (5) `d777315` added `PROVENANCE.txt` documenting `ctest-baseline.log`'s `b56293a` capture
  (165 total / 160 `-LE bench` vs 166 / 161 at `483759f`, +1 = `test_panel_blur` from `127c10d`).
- **Suite, pixel identity, and provenance/host gaps:**
  - `ctest-fix-regate-r1.log` at `d777315`: **160/161** `-LE bench` (166 via `ctest -N`),
    `layer_graph` clean (333 files, 865 edges), `test_dmabuf_composite`, `test_deco_titles`
    (+`_vk_validation`), `test_ui_golden_vk_validation` all green; sole red
    `test_protocol_conformance` #112 (6/242 session-lock, `card2` DRM-open denial, matching
    baseline #111; `tolerance.known_red` requires owner sign-off on any future READY). Pixel
    identity passes in `single_pass_frames_match_the_intermediate_path` and pre-fix `--hash`
    (`base/task-h1..h2-hash.txt`; post-fix `--hash` at `d777315` not re-run).
  - **Bench provenance invalid for landing & Unit 2 A/B unrun:** `run-ab.sh` and `run-probe.sh`
    ran outside `scripts/seat-lock.sh` (no broker ticket); `run-ab.sh:12` wrote 3-byte ASCII
    `echo 10` to `/dev/cpu_dma_latency` (vs `ui-bench.sh:637`'s 4-byte binary int32) and looped
    only r1–r3 (r4–r5 scriptless; predates `3f43583`–`d777315`; base worktree deleted);
    `run-probe.sh` ran unheld/unwarmed (`call` 0.047→0.063 ms); `37dbdcd` silently altered
    `bench_composite.cpp:378-386` (doubling `one terminal line` damage 50976→103680 px); Unit 2
    `649b744` has no base-vs-task A/B and `5813354` drains only 4/60 frames' GPU timestamps
    (`bench_composite.cpp:470-479`). `test_dmabuf_composite` lacks unit pins for `4754c57` sweep
    and `b668b88` fallback + no `_vk_validation` ctest target.
  - **Host/seat findings:** brokered `drag-smoke`/`app-smoke` (`ticket-20261208152341-807696-8014`,
    `ticket-20261208152343-807920-31544`) exited 2 at preflight ("no active seat0 session owned by
    dimmus" — `lumen-dm` greeter session 17 active on `tty1`, `dimmus` session 12 inactive on
    `tty3`; 0-byte compositor logs — environmental abort; true base `483759f` classifies
    `smokes: false`). `ui-bench` (`20261208-d777315.json`) ran `--backend none` (zero Vulkan
    samples, script-asserted `.seat.log:2`).
- **Redesign lead (corrected vs `lumen-decisions/SKILL.md:43`):** `_SRGB` views for blended draws
  are already settled-ruled-out (8-bit storage off up to 4 levels vs FP16). Dropping Unit 1 means
  splitting `649b744` cleanly and verifying it with a brokered, quiet-CPU-held (4-byte PM-QoS +
  `performance` governor) interleaved A/B against `483759f` (draining `gpu.take` per iteration).
  Keeping any single-pass fast path requires an owner call relaxing bit-exact identity for
  opaque-only draws plus lazy `ensure_single_pipeline()` gated behind `single_pass_eligible()`.
- **2026-12-08 Unit 2 executed & DISCARDed:** split onto `zcode/task/t3-unit2-find-texture`
  (`8f1fdaf` dedicated damage-limited lookup bench row + `e2df6ce` = 649b744 patch-id-identical,
  base `bdc02bc`); brokered 8+8+2-round interleaved hasvk A/B: lookup call −9.35% 6/8
  OVERLAPPING (task spread 49.1%), reversal block −2.72% 2/3, sign flips +21.1%/+10.4%, GPU
  flat, 7 vk hashes byte-identical → sub-noise, DISCARD per §1.2, NOT_READY for owner
  confirmation — [[lumen-t3-unit2-find-texture-discard]].

**Why:** on eDRAM-equipped iGPUs the encode pass is ALU, not intermediate traffic — pass-merging
with bit-exact F16 emulation trades a fast linear pass for an ALU-heavy fused shader (+33–37%
GPU), and eager pipeline+probe creation taxes every Vulkan test 4–27× even on ineligible frames.

**How to apply:** run the invisible-premultiplied-draw A/A probe FIRST before investing in
Vulkan pass-merging; keep `ensure_single_pipeline()` strictly lazy behind eligibility; never
re-derive F16 RTZ (`3f43583`) or `uvec4(bvec4)` (0/1). Related: [[lumen-umbriel-scenefx-review]],
[[lumen-vulkan-13-floor]], [[lumen-panel-strip-damage-scoping]],
[[lumen-t2-render-wake-and-micro-closeout]].

Rule proposal: recurring strike of unbrokered/ad-hoc bench scripts + uncited evidence prose
(implementer's `a3c949b` quoted 3.66 ms with no committed artifact; `run-ab.sh` bypassed
`seat-lock.sh`, wrote 3-byte ASCII `echo 10` to `/dev/cpu_dma_latency`, and omitted r4–r5) —
provide a shared repo bench-ab wrapper (brokered via `seat-lock.sh`, binary 4-byte PM-QoS from
`scripts/ui-bench.sh`, git-SHA stamp) and reject any hand-rolled runner or unbacked figure at
gate intake.
