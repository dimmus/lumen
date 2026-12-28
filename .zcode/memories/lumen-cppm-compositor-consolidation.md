---
name: lumen-cppm-compositor-consolidation
description: "2026-12-28/29 notebook: all 69 modules/lx.compositor/*.cpp consolidated into .cppm (15 paired merges + 53 orphan→partition renames; control kept as control_impl.cc on -WTU-local-entity-exposure) on zcode/task/cppm-compositor-consolidation c3e0b88..d84eb95, base 8d0e3e6, every commit -k 0 green on clang 23.1.7; the old 'Clang 23 partition rule' did NOT reproduce — all 15 pairs merged green; ctest no-new-failures (7 session-lock rows identical base/tip), smokes PASS under tickets; bench_ab NO verdict: 5 ui-bench exit-2 refusals (owner's lumen-dm pid 427364 holds one core 93-99 %) and the one measured run FAILED 8×S2 +49.7…+56.1 % against a STALE baseline (kernel 7.2.15/7c3e3a1-dirty; the base binary reads the same 3.3x) → gate BLOCKED, branch not merged; noise 7/7/0+3"
summary: "2026-12-28: lx.compositor's 69 .cpp → .cppm (15 merges, 53 orphans, control→.cc fallback), c3e0b88..d84eb95; ctest/smokes ok; bench refused ×5 + FAIL vs stale baseline → BLOCKED; noise 7/7/0+3"
modules: lx.compositor, docs, scripts, cmake
topics: cppm, cxx-modules, consolidation, refactor, review-noise, gate-blocked, bench-stale-baseline, host-load, tu-local
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-29 on the **notebook** (iritur — my probe: card0 nouveau + card2 i915,
4 CPUs, clang 23.1.7; [[lumen-notebook-hw]]): the lx.compositor half of the owner's
2026-12-28 single-.cppm directive. Branch `zcode/task/cppm-compositor-consolidation`,
worktree ../lumen-wt/cppm-compositor-consolidation, 13 commits `c3e0b88..d84eb95` on base
`8d0e3e6`, tree clean; gate **BLOCKED on bench_ab** — NOT merged; main has since advanced
(lumen-perf), so landing is a true merge needing its own re-gate.

- **End state (I ran the finds):** `find modules -name '*.cpp' -not -path '*build*'` = 0;
  `.cc` = 7 — the six pre-existing `*_impl.cc` plus `modules/lx.compositor/control_impl.cc`.
  15 paired bodies merged byte-identical (base .cpp body after its last import = a
  byte-identical EOF tail of the .cppm; tools/verify.py: 33 renames "module line + import"
  only, 21 + comment-only re-anchors, 0 non-comment deltas — verify-d84eb95-fixer-tip.txt);
  53 orphans (52 wire_* + compositor_impl) are R100 git-mv renames to non-export partition
  units `module lx.compositor:<name>;`, each gaining exactly ONE `import lx.compositor;`
  (compositor_impl.cppm:42 after `import std;`; wire_shell's sits at :35 after
  `import :window_rules;` — the one exception to "after `import :wire;`"). Exports
  unchanged (0 export-line diffs), the 702 `log_*.` string lines are set-equal base/tip
  (verify-…:89), layer graph "281 files, 815 import edges / no upward edges" (I ran it).
- **Order worked (canary first):** c3e0b88 merged session_lock — the 2026-era
  importer-breaking pair — green (`-k 0`, 215 s); then the pairs in 3 commits, the wire
  family by theme (0484eb9 18, 9807c7b 19, b1a0a17 15), 6c51e54 compositor_impl, 7cbcaf2
  the lead-authorized comment-only re-anchor, 9baba66 docs/tests/AGENTS.md; fix round
  0b540e2 (phantom `wire_screencopy.cpp` → wire_capture.cppm, capture.cppm:6/
  wire.cppm:1152), 8082da1 (TODO row: ADR 004's six `#L` anchors now open one line high —
  the row lives on the branch only), d84eb95 (message-only gate record: clean-build
  numbers, per-file import lines, corrections).
- **The "Clang 23 partition rule" premise did NOT reproduce:** the old architecture.md note
  and the 16 "Bodies in X.cpp" comments described a session_lock merge that once made
  importers' implicit assignment operators ill-formed; all 15 pairs merged green on
  clang 23.1.7 and the rationale lines were rewritten to what is now true. control.cpp is
  the one body that truly cannot merge: ill-formed `[-WTU-local-entity-exposure]` merged →
  byte-identical control_impl.cc (1 fallback; threshold was 4). Trigger class: TU-local
  entity exposure, NOT the b3862ed partition-cycle class.
- **Build cost of recipe-2, measured:** clean builds base 2544 steps/277 s → tip 2567/340 s
  (+23 steps = −15 objects + 38 dep scans; +23 % wall, host-loaded at -j2; quiet re-measure
  not done) — each non-export .cppm partition unit compiles twice (BMI + object).
  Disclosed in d84eb95 §1.
- **ctest (my reads of the captures):** all three (baseline/round1/fix-regate) end
  "99 % tests passed, 1 tests failed out of 171", 12× "1600x900" (real i915 card, Vulkan
  path active); the only failure is #114 test_protocol_conformance with byte-identical
  FAILED footers base vs post-fix — the owner-tolerated known red. Accurate claim: **no
  new failures**, not green. Counts 176 = 176 (ctest-count logs byte-identical).
- **Smokes (brokered, real seat):** post-fix drag ticket-20261229013421-686478-9506
  VERDICT PASS 11/11, app ticket-20261229013442-687232-5171 VERDICT PASS 175 PASS /
  6 WARN (read in the worktree's run.logs); earlier per the packet: base app …01854-6619,
  tip app …000811-23110, tip drag …000706-25387; app-smoke's 181 rows equal base/tip;
  the 6 WARN rows (B6×3, G11, host present stalls, PSI) are WARN on both sides.
- **BENCH — the gate's only unmet item, and the record correction owed:** five scripted
  attempts exit 2 "the host would not settle" (probes 46.7–104.6 µs vs stored 27.284,
  settle ≤ 31.38; tickets …02939/…03250/…03521/…010653/…011518). The broker stage then ran
  the script once at 01:46 on d84eb95 (tests/bench/results/iritur-08fd3c-none/
  20261229-d84eb95.json) — **the comparison DID run and FAILED**: my replay of its own rule
  (P50_FAIL_PCT 25.0, ABS_FLOOR_US 1.0, scripts/ui-bench.sh:969,1053) gives 8 FAIL rows,
  all S2 +49.7…+56.1 % p50 (S2/frame 27.284 → 41.197 µs, +51.0 %) + 3 S3 WARNs,
  0 allocations, gates G1–G5 pass both sides. NOT comparable: I read the stored baseline —
  kernel **7.2.15**, git **7c3e3a1-dirty** — vs tonight's 7.3.10, and interleaved probes
  show the BASE binary at S2/frame p50 ≈ 89.7 µs (3.3× stored). Host cause: the owner's
  lumen-dm helper (pid 427364, `--split-vt`) held one core at 93–99 % for hours, drifting
  cpu0-3 — no quiet window exists. Supplementary A/Bs mixed: the 3-round fixed-order run
  crosses the FAIL rule on S4/order +51.2 % (its "no consistent delta" summary withdrawn),
  while the 20-round alternating run under the PM-QoS hold reads order 21.651 → 19.506 µs
  (−9.9 %), 0/20 rounds above +10 %. evidence/…/README.txt:67-68 and d84eb95 §4 still say
  "BENCH_AB HAS NO VERDICT — the comparison never ran" — **false since 01:46; the hand-off
  must say it ran once and failed**. Per §1.2 the measured FAIL goes to the owner; owed:
  a quiet-host ui-bench with the base binary through the same script in the same session;
  re-baselining is the owner's call.
- **Fuckups:** (1) f1d43e1:43's disclosure line is false ("toplevel_icon.cppm and
  workspaces.cppm also trip the whole-file-rewrite heuristic" — the heuristic needs a
  >300-line base; only capture_engine.cppm trips it); the fixer contract forbids amending,
  so d84eb95 §3 carries the correction — verify a heuristic claim against the script's
  thresholds BEFORE it enters a commit message. (2) The card planned 15 in-body comment
  re-anchors; the real count was 39 (renamed units' GMF header comments included) — needed
  a lead escalation for the comment-only commit 7cbcaf2. (3) The README bench line went
  stale within the hour (above). (4) The card's "three primary facades use `module
  :private;`" was wrong — I count 11 (lx.drm/input/gfx, runtime, scene, scheduler,
  session, shell, shell.policy, trace, wayland.server); AGENTS.md:272 says "among them".
- **Host findings:** the lumen-dm split-vt helper makes "quiet host" unproducible — bench
  attempts must record the settle probes AND a top-CPU `ps` line; the stored ui-bench
  baseline records kernel+git in its JSON — diff those before trusting a comparison
  (stale here: 7.2.15/7c3e3a1-dirty vs 7.3.10/d84eb95).
- **Review noise (this run):** raised 7 / confirmed 7 / refuted 0 + 3 preexisting —
  (a) the ten test_memory_pressure_cascade.cpp pins + docs/invariants.md:30 already wrong
  at base, only shifted +1 (TODO row); (b) carried clang-format debt 62 files/1102 flags =
  1081 in-base + 21 adjacent (added facade imports before the base's own double blank,
  all 21 clean once collapsed), zero NOT-IN-BASE (extends the existing debt row);
  (c) `.cc` invisible to check-layer-graph.py:86 while AGENTS.md §4.1 blesses it (row).

**Why:** the single-.cppm end state survives only with mechanical proofs (byte-identical
tails, export/log set equality, per-file import disclosure) — and a bench gate on this
host is only as good as the host's quietness and the baseline's freshness; both were
absent, so the measured FAIL is the owner's evidence, not the gate's pass.

**How to apply:** landing this branch is a TRUE MERGE onto the advanced main with a
re-gate. A future ui-bench gate run: quote the settle probes + `ps` hog line, take the
BASE binary through the same script in the same session, and diff the baseline JSON's
host.kernel/git first. The control_impl.cc fallback and wire_shell's import placement are
the precedents for any future orphan conversion; never write a heuristic claim into a
commit message without running the check it names.

Rule proposal: (3rd strike — [[lumen-ui-bench-noise-and-g7]] 2026-10-28 "host drift, not
code"; [[lumen-cppm-noncompositor-consolidation]] 2026-12-28 "refused to measure"; this
record's 5 refusals + 1 measured FAIL vs a stale baseline) — every ui-bench run or refusal
must capture its settle probes and the top-CPU `ps` line; a gate whose named bench check
produced no verdict must not close without a same-script base-binary run in the same
session (or an owner decision); any stored-baseline comparison must first diff the
baseline JSON's `host.kernel`/`git` fields and refuse when they differ.

Related: [[lumen-cppm-noncompositor-consolidation]] (the landed half), [[lumen-ui-bench-noise-and-g7]],
[[lumen-no-degradation-rule]], [[lumen-notebook-hw]]; the session-lock known-red rows in .zcode/TODO.md.
