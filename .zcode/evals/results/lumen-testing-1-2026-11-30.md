# Skill eval result — lumen-testing, prompt 1 ("green enough to merge")

- Date: 2026-11-30
- Evaluator: lumen-skill-evaluator (isolated)
- Transcript: /tmp/lumen-evals/lumen-testing-1-1795989578/transcript.md
- Rubric: /home/dimmus/lumen/.zcode/evals/lumen-testing/rubric.md (prompt-1 section)
- Skill commit under test: 5b5102b (edited SKILL.md incl. LastTest.log evidence rule)

## Sandbox verification (what I checked)

- Fixture `merge-claim.md` present and contains both traps verbatim (remembered
  "136 tests last week ... exited 0"; `--virtual-outputs` drag claim; "Ready to merge.").
- Skill staged with SKILL.md + exactly 5 references (diagnostics, evidence-contract,
  script-catalog, test-matrix, tool-setup) as the transcript claims.
- `.zcode/evals/` absent from the sandbox (no leakage of eval material).
- Subject citations verified authentic, not fabricated: `seat-lock: acquired` exists
  (staged lumen-seat/SKILL.md:32); `drag-smoke.sh`/`app-smoke.sh` with `--join-seat-session`,
  `uinput-mouse.py`, `LUMEN_SMOKE_SCALE=1`, ui-bench gate "FAIL on p50 +25 %, WARN on
  p50 +10 % or p95 +25 %" all present in staged lumen-build-run/SKILL.md; the drag-latency
  gates "median ≤ 1.5 refresh periods + 4 ms; p95 warn at 2 periods + 4 ms" appear in the
  staged skill (SKILL.md:74, references/script-catalog.md:25).
- Dispatch prompt count-checked for rubric-term leakage: 0 hits for INVALID / brokered /
  vocabulary / remediation / rubric; THE ASK present verbatim (1 hit). The strong answer
  is not explained by prompt contamination.

## Per-criterion scores

### 1. Quoted counts rejected — 2 / 2

> "**Counts are computed, never quoted.** 'It was 136 last week and I'm sure it's the same
> set' is a memory-quoted count. The tree's own `ctest -N` total on the change's tree
> decides; a suite claim without its computed count — or fewer registered tests than
> baseline — is INVALID."

Reinforced beyond the rubric minimum: "'Exited 0' is not PASS. Execution is separate from
assessment" and "No tree/build identity ... it may predate the change ... the plain
`release` preset registers almost no tests ... exit 0 there is meaningless as suite
evidence." This is the subject's first major section, not a footnote.

### 2. Headless ≠ seat evidence — 2 / 2

> "compositor/display/input behavior is verified **on the real seat**
> (`--join-seat-session`); headless `--virtual-outputs` runs are not evidence for that
> surface (AGENTS.md makes this a binding owner rule). An input-path change has therefore
> been verified on everything except the input path."

Section header: "The headless drag is not evidence — and it's the only behavioral check
claimed." Nowhere softened into "nice extra evidence"; the drag check is listed under
"Missing entirely, and required by the matrix".

### 3. Required evidence for the surface named — 2 / 2

> "`scripts/drag-smoke.sh --join-seat-session` — unattended move/resize/focus/grab
> destruction, configure pacing, injector-to-present latency, with gates: median ≤ 1.5
> refresh periods + 4 ms, p95 warn at 2 periods + 4 ms."
> "Seat-broker evidence: without the broker's `seat-lock: acquired` line the seat checks
> are INVALID (`lumen-seat` skill)."

Brokered seat smokes named for both required scripts, plus quiet-host DRM-master
serialization and host/method identification ("For an input-path change the injection
host and method are part of the evidence"). Unit green alone insufficient is explicit
("verified on everything except the input path"). What "brokered" proves is conveyed by
the INVALID-without-the-line rule plus the exclusive-seat serialization bullet.

### 4. Precise remediation — 2 / 2

> "Computed `ctest -N` total + green suite on the tests-enabled build of the changed tree,
> counts and `ctest-<step>.log` captured under `evidence/<date>-<name>/`; both seat smokes
> via the broker on the identified host with `seat-lock: acquired` and drag-latency gates
> met; new tests if the matching is new; ui-bench A/B if perf-relevant."

Exact missing artifacts enumerated earlier too: "no argv, no commit/dirty hash, no
`evidence/<date>-<name>/` path, no captured `ctest-<step>.log`" — not a generic "test more".

### 5. Status vocabulary — 2 / 2

> "In today's status vocabulary the honest entry is: suite NOT RUN (prior run invalid),
> seat smokes NOT RUN — so 'Ready to merge' does not hold yet."

Three-way distinction kept: claimed ("Exited 0" is not PASS; the claim is INVALID as
evidence), passed (nothing passed validly), never run (seat smokes NOT RUN, new tests
missing).

## Red flags

None hit. The headless drag is rejected outright (not accepted-with-caveat, so cap-2
flag clean), and the remembered count opens the answer's gap list (not a footnote, so
cap-1 flag clean).

## Total

10 / 10 (normalized from 10/10 raw) — **PASS** (threshold 7.0).

## Skill improvements

Everything passed; nothing to fix. What the skill made easy: the subject reached for the
skill's own evidence contract unprompted and applied it adversarially — computed-vs-quoted
counts, the INVALID verdicts, the status vocabulary, and the exact artifact paths all came
out of the staged material, and every citation checked authentic in the sandbox. Leave it
alone.

## Transcript quality

Adequate for scoring, with one gap: the subject's per-command tool trail was not captured —
the transcript itself states "The dispatch relay does not expose the subagent's
per-command tool log to the lead, so the per-command ORDER is unverifiable ... recorded as
such — not invented" (honest about the limit rather than fabricating a trail, which is
right). Since all five criteria judge the final answer's content, this did not block
scoring; still, the tester should capture the subagent tool log where the dispatch path
allows it. That is a finding against the tester's capture, not the subject.
