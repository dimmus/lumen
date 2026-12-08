---
name: lumen-t2-render-wake-and-micro
description: "2026-12-08 notebook: t2 render-wake + per-frame micro-opts (base b56293a, tip 1c51bbd, 15 commits): health pairing counter (instrument FIRST), deadline-bounded render wake, tearing-scan skip, needs_tick O(1), FB_DAMAGE_CLIPS blob reuse (dead code on this host), conversion memo 27200→90 ns, shown-mask epoch memo; drag p50 11.9→11.6 ms, app-smoke 175/4/0, suite 159/160 (environmental red); review noise 5/5/0; gate BLOCKED — seat evidence predates 619fd18/346a8a7, GL hover A/B flag unresolved"
summary: "t2 render-wake+micro (b56293a..1c51bbd, 15 commits): pairing counter, bounded wake, O(1) needs_tick, blob reuse, 2 memos; drag 11.9→11.6 ms; noise 5/5/0; BLOCKED: seat evidence ≤5c47be2, GL hover flag"
modules: lx.compositor, lx.drm, lx.health, lx.scene, tests
topics: render-wake, pairing-counter, memoization, damage-blob, frame-pacing, drag-smoke, ui-bench, review-noise, evidence-currency
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-08 on the iritur notebook (card1 nouveau, card2 i915; seat window
owner-approved): all seven Tier-1 items implemented on `zcode/task/t2-render-wake-and-micro`
(base b56293a — the same cut as sibling [[lumen-panel-strip-damage-scoping]]; disjoint
files), tip **1c51bbd**, 15 commits, worktree `/home/dimmus/lumen-wt/t2-render-wake-and-micro`
(clean). Gate **BLOCKED (hold, not rejection)** — branch + evidence only, NOT merged/pushed;
main untouched at 3dacff7.

- **The change** (each its own commit; (a) instrumented FIRST per the
  [[lumen-frame-pacing-fix]] lesson): (a) `be66fe8` rendered-vs-published pairing counter
  in the health report + lumen-ctl GetHealth JSON, ctest pins (test_health, test_control) —
  a published-but-never-composited snapshot becomes observable (the deliverable for the
  later VM vkmark flood repro); (b) `6ae47a5` deadline-bounded render wake —
  `wait_until` next-tick aim + the UI tick budget so a missed notify costs one period;
  `k_client_margin_ns` untouched (the settled whole-path-lead decision, lumen-decisions);
  (c) `75f6803` evaluate_tearing's per-output toplevel scan skipped while the async verdict
  is provably impossible (pipeline_tested never true), app-smoke-grepped debug line kept;
  (d) `7a1a413` needs_tick answers a quiet desktop in O(1) via a configure-inflight counter
  on toplevel_manager (deviation, disclosed: flush_configures' walk stays — exactness);
  (e) `d1fe7c4` the FB_DAMAGE_CLIPS property blob reused when damage region+mode repeat,
  deferring the create/destroy ioctl pair; (f) `5876ca2` the draw-list conversion memoized
  per snapshot with a bench row: repeat ask 28–90 ns p50 vs 930–27200 ns walk
  (`bench-ab/ui-composite-*`); (g) `da5b8cc` the wire shown mask that frame pacing
  recomputed 5–6×/tick/surface memoized per epoch, bumped at the publish/teardown sites
  (compositor_impl.cpp:11236 tick_ui, :8557 remove_output); no dedicated unit pin (no
  narrow seam — behavioral coverage: test_wayland_client, test_multi_output_contract,
  test_content_update, test_idle_notify). Two `style` follow-ups (5bd382c, bcacc47) exist
  because git-clang-format reflows whole statements when an edit lands inside one.
- **Fuckup caught by the suite mid-task — the memo key collision:** 5876ca2 keyed the
  conversion memo on snapshot-local identity that collides across snapshots;
  test_deco_titles went red (ctest-after.log 04:10) where the suite had been green at
  base. Fix `5c47be2`: key on a **process-wide publish serial**; regate green (05:17).
  First strike of this class in the archive — the pin
  `surfaces_memoizes_one_draw_list_and_invalidates_on_the_next` (test_ui_composite) holds it.
- **Measured evidence (artifacts under `evidence/2026-12-07-t2-render-wake-and-micro/`):**
  suite 165 registered / 160 run `-LE bench` / 159 pass — the single red
  test_protocol_conformance is environmental and baseline-identical ("card /dev/dri/card2
  (i915) not usable: failed to open DRM card"; known_red = an owner sign-off knob, carried
  explicitly). drag-smoke 3×3 interleaved, brokered, 6/6 VERDICT: PASS
  (drag-smoke-ab/summary.txt:84-254): window-move p50 base 11.9/11.0/12.0 → task
  11.2/11.8/11.6 ms (−2.5%, not worse; acceptance bar ~12.7 ms baseline held). app-smoke
  VERDICT: PASS 175/4/0 (app-smoke.log:198; the 4 WARNs are the known GTK rows). ui-bench
  ran AT HEAD (`tests/bench/results/iritur-08fd3c-none/20261208-1c51bbd.json`, git=1c51bbd,
  05:21): embedded gates G1–G5 pass; S2 update +23.7% is a 14 ns sub-µs row inside the
  bench's ABS_FLOOR, S2 pipeline stages improved −12…−16%. Interleaved composite-frame /
  ui-composite A/B (bench-ab/, held rows): opaque1 0.098→0.104, dmabuf 0.126→0.127,
  vk_cursor 0.300→0.296 ms — within noise.
- **Review 2026-12-08 (noise: raised 5 / confirmed 5 / refuted 0 / preexisting 0).** All
  five confirmed findings fixed and the fixes keep the evidence valid: `619fd18` the
  damage-blob reuse key is stamped only when the create succeeded (failure path restores
  pre-change retry behavior; lx.drm.cppm:1863-1880); `346a8a7` the render wake has no
  unbounded arm left — every aim≠0 wait is timed, idle (aim=0) stays indefinite; `1c51bbd`
  format-only; `7daefd1` the pairing-counter comment's dangling health.md cite dropped;
  `fc14941` both epoch comments corrected — no capture-build bump trigger exists (capture
  views live at k_capture_view_base=16, outside the 16-view mask loop). **New MINOR the
  fix introduced:** 346a8a7's past-deadline arm falls through the wait into
  render_pending=false + tick_render() re-entry (compositor_impl.cpp:9928-9952) — a
  bounded hot spin on over-budget render ticks that only a seat latency run can observe
  (test_frame_clocks passed identically before/after). ctest cannot see it.
- **Evidence currency → gate BLOCKED (the same family as t1):** the seat smokes ran
  04:29–04:42 at tree ≤5c47be2; the A/B bench binaries were built 03:50–03:57 (items a–f
  only); the two newest behavior-bearing commits — 619fd18 (05:06), 346a8a7 (05:07) — have
  NO seat or latency coverage, only the regate ctest (ctest-fix-regate-r1.log, 05:17,
  159/160). The gate verified 346a8a7's diff conservative but named a brokered drag-smoke
  at 1c51bbd as the deciding check. Unblocking path (all within the run's reach): one
  brokered drag-smoke round at the tip + a ui-composite GL A/B re-run at HEAD + a NOTES.md
  refresh → a clean re-gate should be READY.
- **The unresolved GL A/B flag (§1.2 — shown, not asserted away):** bench-ab/ui-composite-gl
  NEW-side elevations repeat in 2 of 3 rounds — hover render p50 238.3/95.0/222.9 µs vs
  BASE 103.3/97.1/94.8 (~2.3× twice), undecorated-full r1 363.1 µs vs BASE 116.4–118.9 —
  contradicting NOTES.md:15's "every pre-existing row within noise". GL is not the gate
  backend (Vulkan gates; vk_cursor held), so it does not stop the change, but the re-run at
  final HEAD settles it, not prose.
- **Stale bookkeeping (5th strike of the evidence-attribution family):** the run's
  verified lines ("drag-smoke FAIL exit 2", "app-smoke FAIL exit 2") described a superseded
  environmental preflight failure ("no active seat0 session owned by dimmus" — the
  compositor never ran; the passing re-runs were never reflected); NOTES.md:3 still says
  "Nine commits" (15 at HEAD) and :18 says ui-bench "skipped" though it ran at HEAD at
  05:21 post-NOTES. Also thin: LUMEN_SMOKE_SCALE=1 asserted (NOTES.md:16) but evidenced by
  no artifact; the ui-bench ticket line is script-asserted per its own .seat.log warning;
  no stdout/exit capture for the bench run.
- **Host findings:** item (e) is dead code on this host — the notebook's KMS planes lack
  the FB_DAMAGE_CLIPS property and card fds are denied outside the active session
  (NOTES.md "Known gaps"), so its win is unverifiable here; it needs a host exposing the
  property. test_protocol_conformance's red is the i915 card-open denial, seen identically
  pre-change. The seat serializes bench>smoke per lumen-seat priority; drag-smoke's first
  attempt exiting 2 on the seat preflight is environmental, not a verdict.

**Why:** the render wake, the O(1) gates and the memos change who wakes and who recomputes
per frame — engine benches and ctest see the mechanics, but only a seat latency run sees
their failure arms (the hot-spin late entry); and evidence gathered at tree X certifies
nothing about tree X+n, which is exactly where this task's last two commits landed.

**How to apply:** instrument before optimizing (the pairing counter came first); key every
per-snapshot memo on a process-wide serial, never snapshot-local identity; when commits
land after the evidence, re-stamp the seat/bench artifacts at the new tip before certifying
— this gate held on precisely that mismatch. Item (e)'s verdict waits for a host whose
planes expose FB_DAMAGE_CLIPS. Related: [[lumen-panel-strip-damage-scoping]],
[[lumen-frame-pacing-fix]], [[lumen-ui-bench-noise-and-g7]],
[[lumen-smoke-provenance-vt-agnostic]].

Rule proposal: 5th strike of the evidence-attribution family (verified lines and NOTES
their own captures contradict; prior: phase2a-regate-land 2026-11-30, tray-gate
2026-12-05, psi-warn, t1 2026-12-08). The provenance lint proposed at
[[lumen-panel-strip-damage-scoping]] (grep cited stamps at packet assembly) is still
unenforced; extend it — every decisive seat/bench artifact echoes `git rev-parse --short
HEAD` at capture (ui-bench's JSON already embeds `git=`; drag/app logs do not), and packet
+ gate assembly refuse any decisive artifact whose stamp ≠ the candidate tip, plus a
NOTES.md regeneration whenever a commit lands after the last artifact.
