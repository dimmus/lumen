---
name: lumen-nv12-dmabuf-import
description: "2026-12-22 notebook: NV12 zero-copy dmabuf import landed (t2-nv12-dmabuf-import, merge 76668d5) — mpv dmabuf-wayland H.264 exit-2→PLAYED hwdec=vaapi, NV12 X-tiled 0x0100000000000002 matched from the derived advertisement; 4 spec traps hit under validation. Review round 5/5/0: fixes 1b4d778/f2eefcc/11d2f13 branch-only, landing BLOCKED — see the closeout."
summary: "NV12 zero-copy 2026-12-22: modifier-ext import, k_ycbcr dual-plane sampling, derived advertisement; mpv H.264 hwdec=vaapi; 4 Vulkan traps; review 5/5/0 fixes on branch; landing BLOCKED."
modules: lx.gfx, lx.compositor, scripts
topics: dmabuf, nv12, vulkan, ycbcr, wayland, video, validation
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the notebook (hasvk BDW GT2, i965 VAAPI 2.4.5, mpv 0.42.0):
the NV12 zero-copy dmabuf path landed in `zcode/task/t2-nv12-dmabuf-import`
(commits 87c2cdb, 3cdf088, a7892d5, 675e8af, merge 76668d5 on main). Evidence:
`evidence/2026-12-22-t2-nv12-dmabuf-import/` in the task worktree (local-only;
`/evidence/` is gitignored by design), probe baseline comparison in
`scripts/video-probe/evidence/2026-12-22-video-egl-probe-attempt3-rootcause/`.

- The acceptance flipped: mpv `--vo=dmabuf-wayland` H.264 exit-2 → PLAYED with
  `hwdec-current=vaapi` (ipc, 58 samples) — VAAPI NV12 surfaces are the submitted
  buffers, zero-copy end to end. mpv's log names the match: "Supported Wayland
  display format nv12: 'NV12(0100000000000002)'" — INTEL X-tiled, straight from
  `dmabuf_importer::import_formats()`'s driver query (hasvk lists NV12 with 3
  modifier rows; wire_dmabuf advertises exactly those, fallback = RGB32 linear
  on headless/GL hosts).
- By-nature fact confirmed, letter corrected: the HEVC dmabuf cell also plays
  now (exit=0) — the old exit-2 was VO INIT failing against a RGB32-linear-only
  table, not a decode-mode wall — but `hwdec-current=no`: software decode (i965
  has no HEVC), mpv uploads into its own NV12 buffers. NOT zero-copy; the task
  card's "still fails" expectation was wrong in the letter, right in substance.
- Design: shader-side BT.601 (composite.frag `k_ycbcr` spec-constant pipelines,
  plane views R8/R8G8 on descriptor bindings 0/1), NOT samplerYcbcrConversion —
  wlroots' Vulkan renderer has no YUV support at all (open issue #3313), so
  there is no reference shape to match, and this keeps the colour transform in
  one inspectable place with no extra device feature.
- bench_ab: 5 interleaved base/new hasvk vulkan ui-bench rounds (+1
  full-output discipline round), 0 failures. S3/layout mover +11% in rounds
  1-3 DECAYED to +2-3% in reversal rounds 4-5 — warm-in transient on a stage
  the diff cannot touch, not a regression; sub-µs movers are under
  ABS_FLOOR_US=1.0. S2/frame −6.8%, S4/frame −1.1%.
- Gate: tests-enabled ctest 170/171 (only known_red test_protocol_conformance);
  test_dmabuf_nv12 7/7 incl. under VK_LAYER_KHRONOS_validation; the tree
  builds with Vulkan compiled out (CMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON) and
  the test passes there (mapping pins run, GPU cases skip cleanly).

Four Vulkan-spec traps hit, each caught by running the suites under
VK_LAYER_KHRONOS_validation (not part of most suites' ctest variants):

1. MUTABLE_FORMAT + VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT requires
   VkImageFormatListCreateInfo with non-zero viewFormatCount in the pNext chain
   (VUID-VkImageCreateInfo-tiling-02353) — vkCreateImage succeeds on hasvk
   without it; only validation says no.
2. vkGetImageSubresourceLayout on a modifier-tiled image needs
   VK_IMAGE_ASPECT_MEMORY_PLANE_i_BIT_EXT, not PLANE_i (VUID
   -vkGetImageSubresourceLayout-tiling-09433).
3. Adding a binding to a shared descriptor layout breaks every
   definition-identity dependency silently: the blur passes read the linear
   intermediate through its one-binding ENCODE set under the composite
   pipeline layout — legal while both layouts were 1-binding, invalid the
   moment composite gained binding 1 (VUID-vkCmdBindDescriptorSets
   -pDescriptorSets-00358, "2 vs 1 total descriptors"). Fix: a composite-layout
   set per linear intermediate for blur's level-0 source.
4. A shader that DECLARES a binding under a spec-constant branch statically
   uses it in every variant: unwritten binding-1 descriptors are invalid draws
   even when the code path never samples (VUID-vkCmdDraw-None-08114). Standard
   fix: a 1x1 dummy image (transitioned out of UNDEFINED once at initialize —
   an untransitioned dummy trips VUID-vkCmdDraw-None-09600) written into
   binding 1 of every set.

Test-infrastructure findings:
- Mesa 26 GBM refuses NV12 bo creation entirely (every modifier set, both
  create calls return NULL on i915) and /dev/dma_heap/system is root-only
  (crw-------): the test's NV12 source is a Vulkan self-export instead — a
  host-visible linear-modifier NV12 image allocated on the device under test,
  mapped, filled, exported via vkGetMemoryFdKHR, re-imported like a client
  buffer.
- The probe's live-session-run.sh takes LUMEN_PROBE_COMPOSITOR/LUMEN_PROBE_SHELL
  now (default: the installed /usr stack), so a render-path task's acceptance
  run can put its own worktree stack on the seat; the deviation note in each
  run dir records which stack ran.
- drag-smoke on the notebook needs the uinput holder ALREADY running (it
  probes once at startup: a holder started seconds before is missed) AND
  LUMEN_SMOKE_SCALE=1 (2x panel); without the scale flag 0/120 motions reach a
  flip.

Rule proposal (second recorded occurrence of layout-equality breakage class —
the encode-set reuse here, and t3's pass-pipeline reuse before): every ctest
suite that creates descriptor sets or pipelines gets a LUMEN_VK_VALIDATION
ctest variant (`test_X_vk_validation`, ENVIRONMENT
"LUMEN_VULKAN_VALIDATION=1;LUMEN_VK_VALIDATION_LAYER=..."), so definition-
identity and binding-validity breaks fail the gate instead of surfacing as a
driver crash or a black frame in a seat session. Registered this round for
test_dmabuf_nv12; the composite/backdrop/color suites carry theirs; sweep the
rest when a change next touches a shared layout.

2026-12-22 close-out (review/gate round — full chronology in
[[lumen-nv12-dmabuf-import-closeout]]): review noise 5/5/0+0, all five
confirmed findings fixed by 1b4d778/f2eefcc/11d2f13 — but those sit
branch-only on `zcode/task/t2-nv12-dmabuf-import`; main (through d523dd0)
still carries the pre-fix tree with the descriptor-pool maxSets 324<328
bug live. Gate BLOCKED: both post-fix seat smokes failed environmentally
(broker uinput holder gone, injection fell back to event2/event3), and
the bench A/B + pre-fix smoke PASS predate the fixes. Landing = holder
restart + smokes + bench on 11d2f13 + merge + merged-tree re-gate.

Cross-reference: [[lumen-video-executable]], [[lumen-host-build-run-env]].
