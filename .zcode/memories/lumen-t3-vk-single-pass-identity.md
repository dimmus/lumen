---
name: lumen-t3-vk-single-pass-identity
description: "2026-12-08 notebook hasvk: Vulkan single-pass identity composite is pixel-exact (F16 store = truncation, emulated branch-free) but +37% GPU vs the pair it replaces (5.00 vs 3.66 ms, same opaque draw set, full 1920x1080 frames) — the 2.2 ms encode share is encode ALU + target traffic, not intermediate round-trip; NEEDS_REDESIGN, evidence to owner; unit 2's find_texture cache landed clean"
summary: "t3: vk single-pass identity composite pixel-exact but +37% GPU vs two-pass on hasvk (5.00 vs 3.66 ms same-set) — encode share is ALU not traffic; find_texture cache landed; NOT_READY, t4 skips"
modules: lx.gfx, tests
topics: vulkan, composite, encode, f16, damage, bench-ab, color
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on the iritur notebook (hasvk, Intel HD 5500 BDW GT2, Mesa 1.3.363,
1920×1080): `zcode/task/t3-vk-single-pass-identity` (base 483759f = post-t2-closeout main,
tips afc67a4 unit 1, 649b744 unit 2, 3f43583 emulation fix) implemented the ask's
eligibility-gated single-pass identity composite and the find_texture cache. Gate
NOT_READY — branch + evidence, never merged or pushed. Evidence:
`evidence/2026-12-08-t3-vk-single-pass-identity/` in the task worktree.

- **The gate** (refined from the ask's per-draw list, which alone would admit premultiplied
  draws and change pixels): after plan_frame, `pass_full_ && encode_full_`, black clear with
  F16-exact alpha (the clear must survive decode→F16-store→encode bit for bit), and every
  draw blend_mode::opaque, untinted, sRGB, no blur, no colour transform, no lowered draw
  (coverage and rounded solids always blend premultiplied — ui_cpu.cppm:1599, lower_to_blits
  :1558). Any destination read would blend against encoded values where the intermediate
  blends in linear light. Timestamps 1+2 both written at the pass end;
  `slot_single_pass_` (reset by begin_timing — a stale flag once poisoned the next test's
  encode_ns) makes read_timing report encode_ns = 0 exactly.
- **Pixel identity held bit for bit** on hardware: single_pass_frames_match_the_intermediate_path
  (same frame + an invisible premultiplied probe draw → the two paths, byte-equal readbacks),
  test_dmabuf_composite 26/26, test_deco_titles 18/18, vk hashes base==task on every scene
  (bench_composite --hash, two rounds). The identity test's probe trick — an invisible
  premultiplied draw (opacity 0, culled before any pixel) takes a frame out of the gate —
  is the reusable way to A/A one draw set through both paths.
- **The bench verdict (interleaved, 5 rounds/side, quiet-CPU hold, setarch -R, taskset -c2):**
  full-damage mixed frames UNCHANGED (4.09 vs 4.09 ms GPU, composite 1.88 + encode 2.21 both
  sides); cursor rows UNCHANGED (medians 0.164 vs 0.145 ms wall); terminal-line rows swing
  ±60% per round both sides (documented small-frame noise). The single pass itself: **5.00 ms
  GPU (encode 0.000 ✓) against 3.66 ms for the two-pass path on the SAME opaque draw set
  (same binary, probe row) — +37%.** The ask's premise — full-repaint frames improve by ~the
  encode share — is falsified on the gate hardware: merging saves only the intermediate
  round-trip traffic and keeps the encode ALU, and on BDW GT2 (eDRAM-backed intermediate)
  the traffic was nearly free while the fused shader runs ALU/latency-bound. Two emulation
  implementations measured the same (branchy 4.97, branch-free 5.00): it is the merge, not
  the emulation.
- **The binary16 trap:** the F16 color attachment store truncates (round toward zero), it
  does not round-to-nearest-even — packHalf2x16's RTNE read one 8-bit level bright on solid
  fills (measured, 6144 differing bytes). Branch-free RTZ: normals via `((b - (112<<23)) >>
  13) & 0x7FFF`, subnormals via a clamped 2^-24-unit shift, selected through an all-ones
  arithmetic mask. Second trap in the same rewrite: `uvec4(bvec4)` converts to 0/1, not
  bit masks — the first mask-select rendered black and the suite caught it.
- **Unit 2 (clean, own commit 649b744):** find_texture's 256-slot scan per draw replaced by
  a 512-entry direct-mapped id→slot cache maintained at alloc_texture/destroy_texture, the
  scan retained as ground truth (a miss heals the entry). texture_lookup_survives_forget_
  and_reupload churns it (bucket collisions, forget, slot reuse by a third id) — verified
  red by breaking maintenance+validation together, green with either alone. Bench rows show
  no CPU delta above the rows' 10 µs resolution and no GPU delta (expected: ~µs/frame).
- **Redesign lead for the owner (t4 skips per the ask):** the encode share on hasvk is
  encode ALU + target write, so a faster full-repaint path must eliminate the encode
  computation, not the intermediate. Candidate: render the composite pass into an **sRGB
  view of the 8-bit scanout image** (mutable format view; hardware blends linear and
  encodes on store) — removes intermediate AND encode ALU, but the hardware encode differs
  from encode.frag's pow path at the ulp level (and 10-bit targets have no sRGB variant),
  so the bit-exact identity bar must become a ±1 tolerance — an owner decision. Blur and
  colour-managed paths still need the F16 intermediate either way.

**Why:** the analysis priced the encode pass as intermediate bandwidth; on eDRAM-equipped
iGPUs it is ALU, so pass-merging saves nothing and the fused shader's register pressure
loses occupancy. Pixel-exactness and speed are separate axes: the implementation proves the
first and falsifies the second.

**How to apply:** before proposing any composite-pass restructure on Vulkan, run the
same-set A/A probe (invisible premultiplied draw) through both paths FIRST — one bench
round answers whether the premise survives the host; do not re-derive the F16 truncation
(the branch-free form above is the tested one); treat `uvec4(bvec4)` as 0/1. If the owner
licenses the sRGB-view redesign, start from the identity-tolerance question, not the code.

Cross-refs: [[lumen-umbriel-scenefx-review]] (the damage-limited intermediate work this
extends), [[lumen-vulkan-13-floor]] (hasvk on this host), [[lumen-panel-strip-damage-scoping]]
(the t1 evidence-currency and gate discipline this follows).
