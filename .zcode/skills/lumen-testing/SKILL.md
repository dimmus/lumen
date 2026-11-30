---
name: lumen-testing
description: Lumen's verification discipline — test matrices (tests-enabled ctest, seat smokes, sanitizers, goldens, benches), evidence contracts and status vocabulary for reviewing and testing every code change, with tests required for new functionality. Use when planning or executing Lumen verification, judging evidence, or deciding what a change must pass.
---

> **Scope:** mixed — the discipline (matrices, evidence contracts, status vocabulary,
> no-weakening) is general; the commands, hosts, scripts and ctest labels are
> current-project.

# Lumen testing discipline

Every code change is reviewed and tested; every new piece of functionality gets tests
that exercise it. Compositor/display/input behavior is verified **on the real seat**
(`--join-seat-session`); headless `--virtual-outputs` runs are not evidence for that
surface. Unit ctest and the in-process `ui-bench` engine bench are valid supplementary
evidence. Host facts, verified commands and known noise live in
`.zcode/skills/lumen-build-run/SKILL.md` — read it first.

Deep catalogs (ported 2026-11-19 from the removed DSH archive; environment text there
is superseded by this skill): `references/test-matrix.md`, `references/diagnostics.md`,
`references/tool-setup.md`, `references/evidence-contract.md`, and
`references/script-catalog.md` (all 20 repo scripts) — beside this file.

## What a change must pass (proportionate to what it touches)

| Change surface | Required evidence |
| --- | --- |
| Any code | Tests-enabled ctest suite green (`build/test`; the `release` preset has none). **Counts are computed, never quoted**: the tree's own `ctest -N` total decides — a suite claim without its computed count, or fewer registered tests than the baseline ran, is INVALID. On a tree with a tolerated known-red set, green = no new failures beyond it (the set's semantics: owner-blessed test names, recorded by the studio `known_red` arg or the gated-change tree's baseline; gated-change refuses a red baseline outright — it has no known_red by design) |
| New functionality | New tests exercising it, in the same change |
| Compositor, display, input, shell, protocols | + seat smokes: `drag-smoke.sh --join-seat-session` and `app-smoke.sh --join-seat-session` (quiet host, one DRM master) |
| Rendering/perf-relevant | + interleaved A/B `ui-bench` (≥3 rounds, both binaries pinned) vs the base; FAIL p50 +25 %, WARN p50 +10 %/p95 +25 % |
| Client/UI engine | + goldens (`LUMEN_UI_GOLDEN_UPDATE=1` regenerates only with an authorized pixel change); ASan+LSan proof for new client code (`--preset asan`) |
| Memory behavior | + heaptrack (launch under, don't attach); steady-state frame path must allocate nothing |
| Docs-only | review only; no suite run needed |

Sanitizers: presets `asan` (address+undefined), `tsan`. No ubsan/msan/coverage preset
exists. Suppressions only by third-party shared-object name — never broad symbols, never
Lumen frames, never `detect_leaks=0` globally.

## Evidence contract

Every executed check records: exact argv, working tree + build dir identity (commit or
dirty hash), environment overrides that matter (`LUMEN_*`), exit code, the counts the
output actually printed, artifact paths (logs/JSON) with sha256 when they gate anything,
and who ran it (agent identity — independence is checked at the gate). Store artifacts
under the tree's `evidence/<date>-<name>/` — repo-root `evidence/`, the path
`.gitignore`'s `/evidence/` rule covers (NOT `build/evidence/`, which a reconfigure
wipes; memories citing `evidence/<date>-<run>/` mean this same place). Quote paths in
reports; evidence is never merged.

**LastTest.log is never-readable evidence.** `Testing/Temporary/LastTest.log` is
rewritten by EVERY ctest invocation — any later ctest run in the same build tree
clobbers it in place, so it is never acceptable as quoted evidence. Quoted ctest
evidence always comes from the run's captured `ctest-<step>.log` (stdout+stderr), which
every ctest invocation writes into the evidence dir at capture time — the studio
workflow does this for each of its invocations (baseline, `ctest -N` counts, gate
rounds, re-gates). An evidence reason citing a bare `LastTest.log` path is INVALID as
ctest evidence.

## Status vocabulary (exact)

`PASS / FAIL / NOT RUN / UNSUPPORTED / COULD NOT RUN / INVALID (contaminated measurement
— foreign input, load spike, second compositor on the seat)`. Execution vs assessment are
separate: "completed, exit 0" is not PASS until the printed counts were checked against
what the check gates. A suite that ran fewer tests than the tree's computed `ctest -N`
total registers is INVALID as a suite run. Seat checks: evidence without the broker's
`seat-lock: acquired` line is INVALID (`lumen-seat` skill) — contamination from an
unbrokered concurrent job is exactly what the broker prevents.

Smoke exit semantics: 0 PASS (may warn), 1 FAIL, 2 COULD NOT RUN, 3 INVALID from foreign
input — and through the seat broker additionally: broker 2 (preflight found the seat
contaminated), broker 3 (stale ticket — owner decision), broker 4 (queue wait timeout);
broker-origin exits carry a `seat-lock:` line in the output and are environmental,
never the change's. drag latency gates: median ≤ 1.5 refresh periods + 4 ms; p95 warn at 2 periods
+ 4 ms. Bench artifacts land in `<machine>-<driver>/<date>-<sha>.json` which can collide
on same date/revision — copy/hash after each round; `--update-baseline` needs reviewed
authorization, never during verification.

## Perfetto timelines (timeline evidence, never a gate)

`scripts/ui-bench.sh --perfetto` records a traced pass of the engine scenarios: each of
S1–S4 runs once with `LUMEN_TRACE_FILE` (and `LUMEN_TRACE_EVENTS`, bounded) set for
`lumen-ui-bench` — the env vars `lx.trace` already reads, no others — and writes
`tests/bench/results/<machine>-<backend>/<date>-<sha>[-N]-S<k>.trace.json` (Chrome
trace-event JSON, gitignored like every results artifact; the `-S<k>` suffix is the
per-scenario part convention of the bench JSONs — each scenario is its own process and
`LUMEN_TRACE_FILE` is per-process). The pass is structurally separate from the measured
one: it compares nothing and writes no baseline (`--update-baseline`, `--compare`,
`--client` and `--e2e` are refused) — trace writes cost time on the measured path, so a
traced run's numbers are never judged. The bench instruments the timeline itself (scenario
and stage spans, per-frame counters; `tests/bench_ui.cpp`) through the same
no-op-when-unset path, so an untraced run is unperturbed — `tests/smoke_harness.sh`
exercises the flag hermetically against a stand-in bench.

The compositor side needs no flag and works the same way:
`LUMEN_TRACE_FILE=<path> lumen-compositor …` records startup/KMS/power instants and
UI-thread spans (compositor_impl.cpp `start()` calls `timeline_start_from_env`; the
contract is documented in docs/subsystems/errors-and-logging.md, §Timeline). Load either
artifact at ui.perfetto.dev or with trace_processor.

## Discipline rules

- **Independence**: the agent that implemented does not review; the agent that ran the
  checks does not analyze them; the gatekeeper is read-only. Repeated skill invocations by
  one agent are not independent stages.
- **Serialize the seat**: one compositor, one smoke, one bench at a time on this 2-core
  host; check `grep -l lumen-composito /proc/[0-9]*/comm` (pgrep -x cannot see
  lumen-compositor — comm truncates at 15 chars), `pgrep -f "^bash .*-smoke\.sh"`,
  `/proc/loadavg` before/after. Never measure while another session builds.
- **No weakening to pass**: never edit a test, golden, threshold or baseline to make a
  change pass; that is a critical finding against the change, not a repair.
- **Environmental failure**: one rerun discounts known noise (see lumen-build-run);
  a second failure is reportable as the change's until a clean baseline reproduces it.
- **Regression stop**: any measured regression stops the task; the A/B evidence goes to
  the user before keeping, working around or accepting (AGENTS.md §1.2). Compilation is
  not runtime verification; a screenshot is not latency evidence; a software GPU is not
  hardware Vulkan.
- **New-protocol changes** additionally follow `protocols/README.md`: manifest entry →
  fetch → codegen (never hand-edit generated files) → `LUMEN_PROTOCOL_<STEM>` guards →
  conformance tests that post every protocol error the interface defines.
