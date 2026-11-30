---
name: lumen-t3-shell-shared-dso-hygiene-n8
description: "2026-11-30 notebook task t3-shell-shared-dso-hygiene-n8 (worktree t3-shell-shared-dso-hygiene-n8, commits bce39ea+eb0a348 on base a850172 = t1 head, gate READY, not merged at record time): E6 hygiene fixed per owner decision (keep the 2a move, fix the copy setup) — app-smoke's E6 fake-shell setup stages BOTH shell DSOs beside the copy (scripts/app-smoke.sh:1478-1481, $BUILD/liblx.shell.shared.so.0.3 + the thin liblx.shell.so.0.3 that NEEDs it), proven locally on the real 2a build d63c350 by ldd/objdump: bare copy died 127 in the loader, staged copy loads to its own Wayland-connect failure (exit 1) — load-successful, still bind-refused, E6 judge untouched; N8 attributed with 12 interleaved real-seat rounds (6/side baseline bce39ea vs moved d63c350, setarch -R + fixed taskset 1-3 pin, ui-bench's quiet-CPU hold fail-closed, LUMEN_SMOKE_SCALE=1, one broker ticket per round): moved 0,0,0,0,0,0 (≤2 criterion MET 6/6, no STOP), baseline 0,3,0,0,0,0 — the single 3/18 pulse sits on BASELINE with the exact signature of the 2026-11-29 moved-tree sample, an environmental co-pulse of the host, not the move; ctest 150/150 (155 registered, -LE bench) incl. smoke_harness; noise 2/2/0 + 1 preexisting"
summary: "E6 copy setup stages both shell DSOs beside fake-shell, exit 127→1 proven; N8 attributed 12 interleaved rounds (moved 6/6 ≤2, 3/18 pulse environmental); bce39ea+eb0a348 READY; noise 2/2/0+1"
modules: scripts
topics: app-smoke, e6-fake-shell, dso-resolution, n8-attribution, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-11-30 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran this
session, the rest are packet/gate records. Task `t3-shell-shared-dso-hygiene-n8`, worktree
`/home/dimmus/lumen-wt/t3-shell-shared-dso-hygiene-n8` clean at HEAD **eb0a348** (mine), branch
`zcode/task/t3-shell-shared-dso-hygiene-n8`, base a850172 = t1's head — 2 commits: bce39ea (stage
the shared DSO, +10) → eb0a348 (stage the thin monolith too, +4; 1 file total, `git diff --stat`
mine). Closes (b)+(c) of TODO:201's phase-2a row. Gate **READY**; NOT merged into main at record
time (mine: main HEAD 556fc8a) — landing = merge + merged-tree re-gate + push.

**Built** (scripts/app-smoke.sh only, the E6 fake-shell setup block; owner decision 2026-11-30:
FIX the copy setup, do not revert the 2a move). (b) Mechanism (evidence/e6-dso-resolution/
NOTES.md): the `cp "$SHELL_BIN" "$LOG_DIR/fake-shell"` copy resolves its lx DSOs via DT_RUNPATH
`$ORIGIN:::::::` — beside the copy, then the default path: a **stale /usr/lib install
(2026-11-26)**, fat pre-split `liblx.shell.so.0.3` (1,293,136 B, md5 cb69092d…) and NO
`liblx.shell.shared.*` → the 2a binary's NEEDED died 127 in the loader. Fix: two guarded `cp -L`
pairs (:1478-1481) stage `$BUILD/liblx.shell.shared.so.0.3` and `$BUILD/liblx.shell.so.0.3`
beside the copy — the build-tree mechanism reproduced; patchelf RUNPATH rejected (tool dependency
+ hard-coded build path); install-tree unchanged. The pair stages as one unit and must: the thin
monolith NEEDs the shared DSO, one-way. The E6 judge (:5160-5164) is untouched — the copy is made
load-successful, never bind-successful. (c) N8 (evidence/n8-attribution/, ROUNDS.md): 12
interleaved rounds, odd baseline/even moved, one at a time, the tree's own script against its own
tests-enabled build; protocol (run-campaign.sh, verified lines): `setarch x86_64 -R taskset -c
1-3`, ui-bench's quiet-CPU hold (PM-QoS latency 10 us + cpu3 performance governor, fail-closed
"not measuring" on failure), LUMEN_SMOKE_SCALE=1 (AGENTS §10), LUMEN_BUILD_DIR=$tree/build/test,
`--only N`, one seat-broker ticket per round (t1 trees echo it into run.log; the moved tree's
sits in console.log — it predates t1).

**Evidence** (worktree evidence/, gitignored — this record is the durable carrier). Local load
proof: ldd bare copy `liblx.shell.shared.so.0.3 => not found`; after staging both, both resolve
from the staged dir ($ORIGIN; staged monolith md5 dbb1e4f3… = the 2a build's ≠ /usr/lib's
cb69092d…); bare run 127 → `[ERROR] shell: cannot connect to the Wayland display`, exit 1;
binary byte-identical before/after (objdump RUNPATH/NEEDED). ctest at bce39ea: 150/150 (155
registered, `-LE bench`) 84.73 s, incl. smoke_harness; gate re-derived 155/150 via `ctest -N`
and reconciled; the run predates eb0a348 (05:00 vs 06:48) but no ctest test consumes
scripts/app-smoke.sh (gate grep — comments only), so it provably covers HEAD's suite behavior.
bash -n clean; diff-hygiene clean. Seat bonus (ticketed, post-commit, 20 s apart): drag-smoke
ticket-20261130065430-818566-7037 PASS; app-smoke ticket-20261130065450-819333-31644 PASS over
the full a–j suite, N8 row `shell 0, compositor main thread 11`.
N8 numbers (per-round in ROUNDS.md): moved 0,0,0,0,0,0 vs baseline 0,3,0,0,0,0; the judge's
criterion `0 <= sw <= 2` (:7477, mine) MET 6/6 moved — **no STOP**. The campaign's only >2 sample
is BASELINE round 3 (shell 3 / comp 18; run.log:20, mine) with the exact signature of the
2026-11-29 moved-tree gate sample (3/18, phase2a app-smoke-logs/run.log:165): comp 11→18 and
shell 0→3 together, on both trees — an environmental pulse hitting the idle window, not the
move; no link-map profile needed since the moved side never departs from baseline's
distribution (6/6 at 0).

**Coverage boundary — read before citing "E6 fixed on the split tree":** the t3 worktree's own
build/test is PRE-2a (fat monolith, no shared DSO), so the seat app-smoke run's shared-DSO guard
short-circuited — only the monolith was staged and E6's on-seat PASS exercised the pre-split
path; the both-DSO staging the two commits exist for is proven at loader level only, against the
real 2a build (d63c350). The full E6 row on the split tree (exit 1, `error 3: privileged global
denied`) is t4's ticketed seat re-gate, per the ask. **t4 handoff (verified):** the moved tree
d63c350 does NOT carry the fix (grep for the staging lines in its scripts/app-smoke.sh: 0 hits)
— t4 must run a script carrying eb0a348 (merge/cherry-pick first) AND set LUMEN_BUILD_DIR
($BUILD default `${ROOT}/build/release` exists in no worktree; preexisting, TODO row added —
2nd strike, rule proposal below).

**Fuckups and fixes:**
1. **Version mix — the first fix staged only the moved DSO** (confirmed review finding, low,
   fixed same day by eb0a348): staging liblx.shell.shared.so.0.3 alone left the copy's FIRST
   NEEDED, liblx.shell.so.0.3, falling through to the stale /usr/lib monolith —
   fresh-shared-beside-stale-monolith, a pairing the build tree never runs. Fix: stage the pair;
   both guards skip cleanly under `set -uo pipefail` (no errexit). Lesson: a $ORIGIN-copy fixture
   needs the diff's whole NEEDED closure staged.
2. **Residual MINOR — the written text overclaims** (verdict-unaffected, TODO row): the comment
   (:1476-1477), both commit messages and NOTES.md:63-64 claim split-less trees "stage nothing
   and run exactly as before" — false: the monolith guard is NOT gated on the split marker and
   every pre-2a build tree ships liblx.shell.so.0.3, so it fires there, staging the build's
   monolith instead of the stale one. Arguably an improvement (self-consistent copy; simulated
   pre-2a load still exits 1 at connect), but the text is wrong — owed: a text correction, or
   gate the monolith cp under the split marker.
3. **Two campaign-protocol iterations discarded before the recorded campaign** (archived in
   superseded-*/ with diagnoses, not silently rerun): a literal single-cpu pin demonstrably
   distorts the click rows (the ask's "setarch -R pinned" implemented as setarch -R + a FIXED
   1-3 cpu pin set), and one run without LUMEN_SMOKE_SCALE=1 halved the layout geometry.

**Review noise 2/2/0 + 1 preexisting** (raised/confirmed/refuted + preexisting; kept for the
cross-run false-positive ledger): the mix finding confirmed and fixed (eb0a348); the residual
text-overclaim MINOR confirmed, verdict-unaffected, TODO'd; the preexisting BUILD-default
coupling confirmed (low) and TODO'd.

**Why:** a smoke fixture that copies a binary under a $ORIGIN RUNPATH is change-sensitive twice
over — a diff that adds a NEEDED entry breaks the copy's loader (2a's exit 127), and a partial
fix silently pairs DSO versions the build tree never co-runs — so staging must cover the diff's
whole NEEDED closure from one build. And a single-sample measured delta is not attribution:
interleaved repeated rounds under a pinned, quiet-CPU protocol with the criterion fixed in
advance are what reclassified the 2026-11-29 "N8 regression" as an environmental co-pulse (shell
and compositor counters rising together on both trees).

**How to apply:** on a split tree the E6 copy needs BOTH `$BUILD/liblx.shell.shared.so.0.3` and
`$BUILD/liblx.shell.so.0.3` staged (one build, the pair) — a bare copy of a 2a+ binary dies 127.
For the t4 re-gate: run a script carrying eb0a348 on the moved tree with
LUMEN_BUILD_DIR=$tree/build/test, `--join-seat-session --only N`, broker ticket; pass shape =
exit 1 + `error 3: privileged global denied` + both paths named in the compositor warning.
Measuring idle context switches: replicate run-campaign.sh's protocol — interleave the sides one
round at a time, quiet-CPU hold, SCALE=1, ticket per round; never conclude from one sample per
side.

Rule proposal: **2nd strike** of the smoke-scripts' BUILD-default trap
([[lumen-toplevel-drag-protocol-registration]] first; here app-smoke.sh:463
`BUILD="${LUMEN_BUILD_DIR:-${ROOT}/build/release}"` — build/release exists in no worktree, so
every worktree run must pass LUMEN_BUILD_DIR or die on a missing binary with no remedy named):
make the smoke scripts' missing-$BUILD failure print the remedy ("set LUMEN_BUILD_DIR=<tests-enabled
build>") at the preflight where SHELL_BIN is first resolved.

Related: [[lumen-adr014-phase2a-shell-shared]] (the move whose E6/N8 this closes; the 3/18
signature's origin), [[lumen-smoke-provenance-vt-agnostic]] (t1: the ticket-echo this campaign's
provenance relies on), [[lumen-toplevel-drag-protocol-registration]] (the BUILD-default trap's
first strike), [[lumen-notebook-hw]], [[lumen-app-smoke-known-noise]] (E6/N8 still not noise
families; N8 now adjudicated), [[lumen-smoke-harness-broker-fixture]].
