---
name: lumen-drm-gamma-commit-path
description: "2026-12-21 notebook, t1-drm-gamma-commit-path (a49e52e..5fef3d5, 6 commits on base 5730ed7): lx.drm gains the gamma-LUT commit path (wire ramp on atomic_commit_request, kms_pipeline::gamma_size, blob lifecycle in-module); ctest 164/165 with the known-red A/B'd; review 5/5/0 all fixed; gate BLOCKED on unticketed seat smokes (sway held the seat) — recipe inside"
summary: "lx.drm gamma-LUT commit path + gamma_size (6 commits to 5fef3d5); noise 5/5/0 fixed; ctest 164/165 known-red; gate BLOCKED — seat smokes COULD-NOT-RUN unticketed, recipe inside"
modules: lx.drm
topics: gamma, drm, atomic-commit, seat-smoke, gate, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-21 on the **notebook** ([[lumen-notebook-hw]]; nouveau card0 + i915 card1,
my `readlink` check). Task `t1-drm-gamma-commit-path`, worktree
`/home/dimmus/lumen-wt/t1-drm-gamma-commit-path` (clean at close), branch
`zcode/task/t1-drm-gamma-commit-path`, base `5730ed7`, HEAD **`5fef3d5`** — 6 commits
(a49e52e feat + five review fixes), 4 files, +569/−3. Gate **BLOCKED** at close; the only
missing evidence is brokered seat smokes (environmental — see
[[lumen-drm-gamma-commit-path-closeout]]); the ctest/logic classes are genuinely green.
Captures: `…/evidence/2026-12-19-t1-drm-gamma-commit-path/` (6 ctest logs).

**Built** — minimal gamma-LUT application in the commit path:
- Wire-ramp entry on `atomic_commit_request` (`atomic.cppm:162`): three successive 16-bit
  R/G/B tables = 6 bytes/entry (zwlr set_gamma fd / legacy SETGAMMA layout) vs the kernel's
  `drm_color_lut` at 8 bytes/entry (static_assert pinned in the test); pure exported
  helpers `gamma_action_of()` (null→none, size-match→set, 0→clear, mismatch→refused) and
  `gamma_lut_from_wire()`.
- `kms_pipeline::commit` applies it with the GAMMA_LUT blob create/replace/destroy
  lifecycle inside lx.drm (`lx.drm.cppm:1705-1756`); wrong size → `invalid_argument`
  (:1709). `gamma_cleared_` pending-clear state (`atomic.cppm:419`): GAMMA_LUT=0 re-stated
  on every commit until one lands it.
- `kms_pipeline::gamma_size()` (`lx.drm.cppm:1629-1656`): immutable GAMMA_LUT_SIZE property
  when atomic gamma exists, else legacy `drmModeGetCrtc` gamma_size, else 0.
- Legacy SETGAMMA apply path (beyond the card's letter — decision 4 below).
- `tests/test_drm_gamma.cpp` (291 lines, registered `CMakeLists.txt:1870-1876`): pure
  classification/conversion byte checks + real-card rounds — gamma_size cross-checked
  against the kernel's own GAMMA_LUT_SIZE/legacy values, wrong-size TEST_ONLY commit
  refused, blob lifecycle + SETGAMMA round driven masterless (drmIsMaster guard `test:221`,
  `test_only=false` `:241`, every round must fail EACCES/EPERM never-commit `:237-249`).
  ctest #137; suite 169→170 (count logs verify).

**Decisions** (four flagged for ADR-007 Part 7 — T2 records them):
1. Disproven theory: the ask's "no new lx.drm API is implied; keep all new code in
   lx.compositor" is false — GAMMA_LUT existed only in the modeset-RESET table; no set path
   existed, and raw DRM ioctls in lx.compositor would violate the layer map. The card's own
   recommended shape was followed.
2. The request carries the **wire ramp, not a pre-built blob id** — a blob id would force
   `drmModeCreatePropertyBlob` above lx.drm.
3. **Modeset re-apply**: a held table is re-stated in every modeset commit (VRR precedent,
   kept on the retry-without-neutral path) and re-applied via SETGAMMA post-success
   (legacy); T2 sends `failed` on output loss rather than re-serving.
4. Legacy SETGAMMA apply added for coherence: the size query falls back to the legacy size,
   nonzero on legacy-only CRTCs (vmwgfx = 256, kernel vmwgfx_stdu.c — packet's kernel-source
   verification); serving a size with no apply path would be a lie.
5. Honest scoping: the blob lifecycle is exercised through **masterless non-test_only
   commits** — `DRM_IOCTL_MODE_ATOMIC` needs DRM_MASTER (kernel drm_ioctl.c) and the live
   desktop held card1; vkms has no gamma. The application block runs for real, then ATOMIC
   is EACCES-refused.

**Evidence** (facts marked "mine" I ran this session; the rest gatekeeper/tester records):
- Mine: `python3 -I scripts/classify-change.py <worktree> --base 5730ed7 --head HEAD` →
  build/logic/seat-surface, required {ctest, smokes}, render_path=false, host=notebook.
- ctest gate 164/165 (`108/165`, #113 failed, `ctest-fix-regate-r1.log`): sole failure
  `test_protocol_conformance` (ext_session_lock_v1 session-lock rows) A/B-identical at base
  (108/164 in both Dec 19 baseline captures, tree 5730ed7) — the documented notebook
  known-red ([[lumen-cmake45-drop-std-shim]], [[lumen-adr014-phase4-mgates-landing]]).
  Minimal knob is `known_red=[test_protocol_conformance]`; the packet carried 5 tolerated
  tests where 4 pass — inert but wider than needed, an owner sign-off item
  ([[lumen-gate-classifier-panel-paths]] documents the knob practice).
- Mine: `./build/test/test_drm_gamma` exit 0 — "gamma actions/conversion: ok",
  "gamma: card1: size 1024 (atomic GAMMA_LUT)", "gamma host rounds: ok", no soft-skip.
- Reviewer's LD_PRELOAD libdrm probe (not re-run by me): 7 gamma-blob creates / 7 destroys
  balanced, 0 CrtcSetGamma (round card is atomic; legacy branches covered by pure tests).
- `scripts/diff-hygiene.sh 5730ed7` clean; `ctest -R "layer_graph|test_drm_gamma"` green;
  no new layer edge (lx.compositor already DEPENDS lx.drm, `CMakeLists.txt:184-185`).

**Review noise 5/5/0 + 0 preexisting** (raised/confirmed/refuted — the tally line the
review stage tracks; all five confirmed findings verified fixed, one commit each; the
per-finding detail, fixes and the gate-blocker chronology live in
[[lumen-drm-gamma-commit-path-closeout]]).

**Why:** DRM_MASTER is the wall between unit-level gamma coverage and real application —
anything gated on master must be driven masterless (unprivileged blob ioctls + an
EACCES-refused commit) or proven on the seat.

**How to apply:** Unblock recipe — at a free-seat window run both smokes ticketed through
`scripts/seat-lock.sh` in this worktree with `LUMEN_BUILD_DIR=build/test` (the worktree has
no `build/release`; `drag-smoke.sh:126-131` exits 2 at the missing-binary check otherwise),
capture the `seat-lock: acquired … ticket=` lines in the artifacts, then re-gate; or an
explicit owner waiver (phase-4 precedent, [[lumen-adr014-phase4-mgates-landing]]). T2
serves `gamma_size` and records decisions 1-4 in ADR-007 Part 7; T3's ticketed seat probe
is the designated vehicle for the first ramp-lands-on-a-CRTC proof. Never claim a smoke
from its exit code alone — copy the script's own verdict token.

Related: [[lumen-drm-gamma-commit-path-closeout]] (review findings + gate chronology),
[[lumen-adr014-phase4-mgates-landing]] (known-red + waiver precedent),
[[lumen-gate-classifier-panel-paths]] (knob practice),
[[lumen-cmake45-drop-std-shim]] (known-red provenance).
