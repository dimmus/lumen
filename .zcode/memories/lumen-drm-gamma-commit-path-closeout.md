---
name: lumen-drm-gamma-commit-path-closeout
description: "Close-out of t1-drm-gamma-commit-path (2026-12-21, notebook): the five confirmed review findings and their one-commit-each fixes (48a0e16..5fef3d5), and the gate-blocker chronology — both required seat smokes COULD-NOT-RUN (exit 2) transcribed as FAIL with nonexistent log paths, no broker ticket, sway (the owner's desktop) held the seat"
summary: "close-out: gamma task's 5 confirmed findings fixed (48a0e16..5fef3d5) + gate-blocker chronology — exit-2 smokes mislabeled FAIL, no ticket, sway held seat; rule proposal inside"
modules: lx.drm
topics: review-noise, seat-smoke, gate, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Close-out chronology for [[lumen-drm-gamma-commit-path]] (split 2026-12-21 to keep the
main record under the 120-line cap; facts verified on the notebook the same day).

**Review noise 5/5/0 + 0 preexisting** (raised/confirmed/refuted; all five confirmed,
fixed one commit each, no fix broke or bypassed anything):
1. **High** — the test never exercised the blob lifecycle/SETGAMMA/clear: every host round
   set `test_only=true` and `commit()` skips the entire gamma-application block under
   test_only, so the test could not fail if all application code were deleted (acceptance
   item 2 unmet). Empirical proof: reviewer's LD_PRELOAD libdrm shim — 0 blob/CrtcSetGamma
   calls across a passing run. Fix `48a0e16`: masterless non-test_only rounds (blob create/
   destroy is unprivileged and precedes the ATOMIC ioctl's EACCES; `req.test_only=false`,
   `tests/test_drm_gamma.cpp:241`; drmIsMaster skip guard `:221`).
2. **Medium** — a clear failing at the kernel left the previous ramp live with no re-land
   path (GAMMA_LUT=0 rode only that one commit; later commits state nothing while the
   pipeline believes the output neutral). Fix `2f2f055`: new `gamma_cleared_` pending state
   (`atomic.cppm:419`) re-states GAMMA_LUT=0 on every commit (cursor-only included) until a
   successful non-test_only commit clears it — modeset path deliberately excluded (the
   retry-without-neutral path can succeed without the neutral entry; the plain commit after
   it lands the clear).
3. **Low** — both legacy SETGAMMA failure paths returned `atomic_commit_message(err)`
   (literals name drmModeAtomicCommit), so a SETGAMMA failure was diagnosed as an
   atomic-commit failure. Fix `a65eb03`: `crtc_set_gamma_message` (`lx.drm.cppm:1306`)
   serves both sites.
4. **Low** — the `[[nodiscard]]` `gamma_lut_from_wire` return was discarded bare; cannot
   fail only because action==set statically guarantees the invariants (no build warning:
   0/771 compile commands carry -Wall/-Werror despite the declared policy — PRE gap outside
   this diff). Fix `456d3d5`: `(void)` + justification comment (:1716), the codebase's
   explicit-discard convention.
5. **Low** — the `gamma_ramp` field doc said "0 entries clears it" but clearing requires a
   non-null ramp pointer; a default-nullptr + entries=0 call was a silent no-op. Fix
   `5fef3d5`: doc states the non-null precondition.

**Fuckup — the gate's seat rows** (the sole BLOCKER; a transcription trap, not a code one):
- The classifier-derived seat-surface class requires smokes; both recorded smokes are
  **exit 2 = COULD NOT RUN** (`drag-smoke.sh:34`: "0 PASS, 1 FAIL, 2 could not run, 3
  INVALID"), not FAIL — the gate packet transcribed them as "FAIL (exit 2; failing rows:
  see log)" citing log dirs that do not exist: the scripts mkdir their log dir before any
  precondition check (`drag-smoke.sh:104`), so absent dirs prove the bodies never started.
- No broker ticket anywhere: the ledger `/run/user/1000/lumen-seat` (touched Dec 21 18:44)
  retains none (empty queue, empty seat.lock); unticketed seat evidence is INVALID per
  `.zcode/skills/lumen-seat` (`seat-lock.sh:8-12`); preflight refuses while any compositor
  runs (`:87-92`) and releases + returns 2 before the body (`:327-332`).
- Cause at gate time: **sway pid 1806618 — the owner's unbrokered live desktop** (gpui
  survey config) held the seat; the smokes were attempted (ledger touch 18:44) and refused
  by the environment. Environmental unavailability never converts to success.
- Host state at close (Dec 21 ~19:00, my pgrep): no compositor running — the free-seat
  window the recipe wants may exist now.
- Residual risk carried to the landing decision: a gamma ramp actually applied to a
  displayed CRTC via Lumen's master fd has **no runtime evidence anywhere** (the unit test
  ends at the masterless EACCES gate by design; neither smoke tests gamma) — and GAMMA_LUT
  rides every commit, so a defect there would corrupt all commits, not only gamma ones.
  T3's ticketed seat probe is the designated vehicle per the card.
- Also noted by analysis: the worktree has no `build/release` (the smokes' default
  LUMEN_BUILD_DIR) — even past a passing preflight, drag-smoke would exit 2 at the
  missing-binary check unless `LUMEN_BUILD_DIR` points at `build/test`.

**Why:** exit 2 transcribed as "FAIL" makes a required gate row look satisfied-by-attempt;
seat provenance (the `ticket=` line) is the only thing separating real evidence from an
attempt. The class has prior archive occurrences — rig-less smoke FAILs
([[lumen-notebook-tablet-seat-evidence-closeout]]) and the broker-line strike count
([[lumen-gate-classifier-panel-paths]]).

Rule proposal: a gate-packet validator should refuse any `gate_runs.seat` row whose cited
log path does not exist or whose captured output lacks `seat-lock: acquired … ticket=`,
and must transcribe exit 2 as COULD-NOT-RUN verbatim — the smoke scripts already encode
the verdict tokens (`drag-smoke.sh:34`); the gate should copy them, not paraphrase.

Related: [[lumen-drm-gamma-commit-path]] (the build and its evidence),
[[lumen-notebook-tablet-seat-evidence-closeout]], [[lumen-gate-classifier-panel-paths]].
