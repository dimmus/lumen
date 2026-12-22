---
name: lumen-nv12-dmabuf-import-closeout
description: "2026-12-22 notebook close-out of t2-nv12-dmabuf-import's review/gate round: review noise 5/5/0+0, 3 fix commits (1b4d778 descriptor-pool maxSets 324→328, f2eefcc two-call modifier enumeration, 11d2f13 wire table/memfd rebuild) sit branch-only on zcode/task/t2-nv12-dmabuf-import while main carries the pre-fix tree; gate BLOCKED — both post-fix seat smokes FAILed environmentally (uinput holder gone, injection fell back to event2/event3) and the bench A/B + pre-fix smoke PASS predate the fixes."
summary: "t2 close-out 2026-12-22: review 5/5/0+0; fixes 1b4d778/f2eefcc/11d2f13 branch-only (main has the maxSets 324<328 bug); BLOCKED: post-fix smokes died on a dead uinput holder; bench predates fixes."
modules: lx.gfx, lx.compositor, scripts
topics: review-noise, gate, landing, uinput, seat-smoke, evidence-currency, descriptor-pool, nv12, dmabuf
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the notebook (iritur i915/hasvk): close-out of the
review/gate round on [[lumen-nv12-dmabuf-import]]. Evidence (local-only,
gitignored): `/home/dimmus/lumen-wt/t2-nv12-dmabuf-import/evidence/2026-12-22-t2-nv12-dmabuf-import/`,
plus the post-fix smoke captures that were NOT archived into it
(`/home/dimmus/lumen-wt/t2-nv12-dmabuf-import/drag-smoke-logs/` and
`app-smoke-logs/` — the gap itself is part of the record).

- Review round: **noise 5/5/0+0** (5 raised, 5 confirmed, 0 refuted, 0
  preexisting). All five confirmed findings fixed by 3 commits on
  `zcode/task/t2-nv12-dmabuf-import` tip 11d2f13 (atop the landed pre-fix
  tree through ee6ba64): 1b4d778 — descriptor pool `maxSets = k_max_textures
  + 2u*k_linear_targets + k_blur_sets` = 328 (the one medium: the change
  permanently allocates 4 blur-source sets at initialize like the encode
  sets, so peak demand 328 > the base sum 324 → OUT_OF_POOL_MEMORY once 256
  textures + 64 blur sets are held concurrently; verified `dpci.maxSets` in
  the worktree vk_renderer.cppm); f2eefcc — import_formats two-call modifier
  count query, NV12 enumerated first (dmabuf_import.cppm +18/−4); 11d2f13 —
  wire format table + memfd rebuild when the renderer arrives
  (wire_dmabuf.cpp +22/−5).
- **Landing irregularity, on the record:** main (= origin/main, d523dd0)
  carries the PRE-fix tree (merge 76668d5) — the confirmed descriptor-pool
  maxSets bug (324 vs 328) is live on main right now; the fixes exist only
  on the task branch (`git branch --contains 1b4d778` → task branch only).
  Memory d523dd0 said "landed" ahead of the candidate.
- **Gate verdict BLOCKED, one blocking gap:** no green seat smoke on the
  delivered tree. Post-fix drag-smoke (drag-smoke-logs/run.log,
  ticket-20261222224015, VERDICT: FAIL, 13× "/dev/input/event2 has no
  absolute axis 0"; rows a–j all delta +0,+0, grab=none) and post-fix
  app-smoke (app-smoke-logs/run.log, ticket-20261222225206, VERDICT: FAIL,
  82 FAIL rows all pointer-shaped) ran with the broker's uinput holder
  GONE — injection fell back to /dev/input/event2+event3 (the real AT
  keyboard's nodes), which cannot carry motion. Every failing row is
  pointer-dependent; the dmabuf/render rows PASSED post-fix (verified in
  run.log: "PASS Y4 screencast into dmabuf" + into shm, E1/E5, R5), as did
  the compositor page-flip row. Neither capture was archived into evidence/
  — the evidence dir holds only the PRE-fix drag-smoke PASS
  (evidence/drag-smoke-logs/run.log, ticket-20261222214158, VERDICT: PASS).
- Why environmental, not the change: a dmabuf-import diff cannot remove a
  uinput device's axes; the pre-fix PASS on the same stack with a working
  holder corroborates. 4th+ strike of the dead/stale-rig family — see Rule
  proposal. Environmental unavailability never converts to success, so the
  seat-surface class stays uncovered on 11d2f13.
- Evidence-currency strikes (second family): the bench_ab A/B (round JSONs
  carry "git": "a7892d5-dirty", i.e. the pre-fix feature tree) and the
  decisive pre-fix probe + drag-smoke PASS (21:41) all predate the 22:32+
  fix commits — the fix delta was gated by ctest only, no bench re-run.
  3rd strike of the decisive-evidence-staleness family (rule proposed
  2026-12-06, see below).
- What held post-fix: ctest-fix-regate-r1.log 170/171 with both new tests
  (test_dmabuf_nv12 + its validation variant) passing and
  test_panel_buildui_hover_repro green on the quiet host; sole red =
  known_red test_protocol_conformance #114, A/B-identical at base (host
  noise family). test_dmabuf_nv12 direct run 7/7, its advertisement print
  "NV12 advertised with 3 modifier row(s), e.g. modifier 0x0" proving
  f2eefcc's reorder at runtime (formats[0] was an ARGB row pre-fix).
  build/novk (Vulkan compiled out) exists as an artifact — packet-verified,
  not re-run in the gate ask.
- Unclassified residue: one app-smoke row — a provoked protocol error from
  pid 1297394 never appeared (verified row: "expected ['1295188', '1296329',
  '1297394']") — attributable only from the clean re-run.
- Owner sign-off items on the record: the known_red tolerance knob
  [test_protocol_conformance, test_panel_buildui_hover_repro]; the HEVC
  letter-deviation (probe/NOTE.md:41 — the card expected the dmabuf HEVC
  cell to still fail; it plays exit=0 with hwdec-current=no through 64 ipc
  samples: software decode, not zero-copy — the by-nature Broadwell
  limitation stands, documented); the pre-fix-tree-on-main irregularity.
- Review residual (non-blocking, verified in the worktree):
  dmabuf_format_table_fd() :250 reads the fallback latch before
  dmabuf_format_table() :251 refreshes it inside create_dmabuf_feedback —
  unreachable through the wire (every get_feedback follows a bind whose
  handler calls dmabuf_format_table() first); a one-line hardening would
  make 11d2f13 self-contained.

**Why:** a gate is a claim about the delivered tree; environmental
unavailability never converts to success, but a dead injector is not a
verdict on the change. Reading the failure class off the rows themselves
(pointer rows fail, dmabuf/render rows pass) is what keeps the hold honest
— instead of either guessing PASS or re-deriving the whole rig. And the
landing bookkeeping outranks the prose: "landed" in a memory/TODO while the
fix commits sit on a branch is exactly the state a fresh session will
trust.

**How to apply:** to land — restart the uinput holder from THIS tree's
script (sudo python3 scripts/uinput-mouse.py, let autodetect resolve the
three nodes), re-run drag-smoke + app-smoke on 11d2f13 under new tickets,
archive both into evidence/, classify the provoked-error row, re-run the
interleaved bench_ab on 11d2f13, full tests-enabled ctest, merge the task
branch into main and re-gate the merged tree, then supersede this record.

Rule proposal (reinforcement, not new): this round strikes BOTH
already-proposed rules — the fail-closed inject preflight
([[lumen-adr014-shell-dbus52-tray-gate]]:45, 2026-12-05; recurred
2026-12-09 [[lumen-lx-input-tablet-capture]]) and the decisive-evidence-
staleness gate predicate ([[lumen-adr014-panel-bell-link52-closeout]]:111).
Each recurrence keeps burning brokered seat rounds; land the two checks
before the next render-path task.

Cross-reference: [[lumen-nv12-dmabuf-import]],
[[lumen-t1-click-once-anomaly-closeout]], [[lumen-app-smoke-known-noise]],
[[lumen-host-build-run-env]].
