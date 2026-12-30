---
name: lumen-flip-wedge-root-cause-fix
description: "2026-12-30 notebook, T2 of the flip wedge: no frozen capture existed (T1 0/48) so no root cause — owner chose HARDENING: kms_pipeline::commit() issued while a flip is in flight re-armed the in-flight flip's cookie bit and EBUSY disarmed it unconditionally (main lx.drm.cppm:1868/:1875), dropping that flip's completion; now refused before request/cookie (branch 58c4ef3); seam test interposes libdrm — exit 1 on parent, 0 on fix; ctest 174/174, ASan 2/2, smokes 11/11 + 175/6/0, interleaved bench NOT MEASURED (settle gate ×3); BLOCKED, branch stacked on T1, must not merge as-is; noise 12/12/0+1"
summary: "flip-wedge-root-cause-fix 2026-12-30: HARDENING — commit() while flip pending refused pre-cookie (58c4ef3); seam test exit1 parent/0 fixed; ctest 174/174; bench NOT MEASURED; BLOCKED; noise 12/12/0+1"
modules: lx.drm, scripts, .zcode
topics: flip-wedge, hardening, drm-atomic, seam-test, negative-result, review-noise, evidence-provenance, injection, bench-settle, gate-packet
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-30 on the **notebook** ([[lumen-notebook-hw]]; kernel 7.3.10-arch1-1). T2 of
the [[lumen-video-bench-compare]] wedge investigation: task `zcode/task/flip-wedge-root-cause-fix`,
worktree `../lumen-wt/flip-wedge-root-cause-fix`, HEAD 6b6196b — **stacked on T1's
`zcode/task/flip-wedge-reproduce-bisect` (cbebc75), so it must not be merged as it stands**;
the hardening proper is 58c4ef3 (guard) + 4c092e5 (doc) + 92bc4c2 (test), four files that
apply on main by themselves. **Status: HARDENING — the 12-22 wedge is undiagnosed and nothing
here may be cited as its fix**; BLOCKED under its own card (acceptances 1/7/8 unmet). Full
report: `scripts/video-compare/evidence/2026-12-29-flip-wedge-fix/REPORT.md` (worktree).
Review noise **12/12/0 + 1 preexisting** (raised/confirmed/refuted + preexisting): of the 11
confirmed findings 6 are fixed and verified in fix round 1 (→ 6b6196b), 3 hold as accurately
reported status, 1 as disclosed (the branch base), 1 honestly unmet (the bench — below).

**The static analysis (T1's hand-off) — negative result, sound.** Under the compositor's
single committing thread every raise of `flip_pending_` (plain commit, modeset) is paired
with exactly one completion path: a kernel flip event matched by cookie bit + generation
(`flip_cookie::take`), a blocking modeset's synthetic sweep (`dispatch_events` drains it
first), or `prepare_resume`'s generation disown. All seven compositor commit sites guard on
`flip_pending()` on that thread, **and so does the display manager** — `lumen-dm`'s
`kms_host.cpp:585/:610` is a second event-bearing caller outside `lx.drm` the hand-off hadn't
listed (one thread, affinity-asserted). epoll is level-triggered; the in-fence is exported
only after `vkQueueSubmit` succeeded. Not covered, and where the wedge may live: a kernel
event that never arrives, a UI thread blocked for good, the capture path (the 12-22 evidence
is screencopy, not KMS scanout).

**The latent hole, closed as hardening.** In main's `kms_pipeline::commit()` a commit issued
while a flip was in flight re-armed the in-flight flip's cookie slot (`next_cookie`,
`modules/lx.drm/lx.drm.cppm:1868`; one `cookies_[gen & 1]` slot per generation, :1489); the
kernel's EBUSY then disarmed that bit unconditionally (:1875 — the flag store is gated on
`raises_flip`, the disarm is not), so the in-flight flip's event failed `flip_cookie::take`
and was dropped — `flip_pending_` forever, even `prepare_resume` gated. Unreachable today
(every caller guards) but a contract case the API documents. **Fix (58c4ef3):** the up-front
refusal `commit_modeset` already made, applied to the plain path before the request is built
or the cookie armed (fixed tree `lx.drm.cppm:1797-1809`) — the disarm becomes correct by
construction; in-fence close, out-fence path and raise-before-ioctl order untouched, no config
key/env/user surface. The doc (4c092e5, `atomic.cppm`) states what the refusal leaves touched:
a `gamma_ramp` request has already replaced the held gamma / applied legacy SETGAMMA before it
— the same order the kernel's EBUSY had ("nothing touched" was false).

**The seam test** (`tests/test_flip_completion.cpp`, registered in the **root**
`CMakeLists.txt` — no `tests/CMakeLists.txt` exists): interposes libdrm's
`drmModeAtomicCommit`/`drmHandleEvent` (plus `drmModeSetCrtc` since 92bc4c2) in the
executable, so the real `kms_pipeline::commit()` runs against a scripted kernel over the
seat card's object table; soft-skips with no usable card. Scenario A is **discriminating**:
same test source, exit 1 on the parent `liblx.drm` (4 FAILs — in-flight event dropped,
`flip_pending` stuck, next commit deferred) and exit 0 on the fix (test-before-fix.log /
test-after-fix.log); scenario B pins `prepare_resume`'s disown. Fixed-test ioctl census:
565 ioctls, all object-table reads/client caps — 0 SETCRTC/AUTH_MAGIC/MODE_ATOMIC/blob.

**Fuckups the review caught, fixed in fix round 1 (→ 6b6196b):** (1) the test's "read-only, no
master" claim was false — the card opens O_RDWR and on a free seat the test was master, its
destructor restoring the console with two real SETCRTC ioctls; fixed with an RAII
`forget_saved_state()` guard on every exit path, a counted `drmModeSetCrtc` interposer, and
`main` failing on a non-zero count. (2) `refused_locally` printed, not asserted — asserted.
(3) the card's staged sessions hadn't run — run: 12 sessions (6 video + 6 novideo) on
92bc4c2 under one broker ticket, T1's `verdict.py` 12/12 `protocol on`, **0 stalls** —
no-regression evidence for the commit path, not a fix test (the new refusal never fired in
any seat run). (4) the provenance trap ([[lumen-flip-wedge-bisect-closeout]]'s class)
repeated: the first gate's diff-hygiene count (1389) was a dirty-tree snapshot — the real
run names its tree (2244 checked of 2263 vs main); raw smoke/bench captures sat in
gitignored dirs (now committed: `smokes/`, `bench/stored-baseline-run/`); the first gate's
four ticket lines are the scripts' echo, unverifiable (the broker erases records on release)
— fix-round seat jobs carry `seat-records/held-<ticket>.txt` read while held (`poll-held.sh`).

**Gate:** ctest `-LE bench` 174/174; ASan+UBSan 2/2; diff-hygiene clean; drag-smoke 11/11;
app-smoke 175 PASS / 6 WARN / 0 FAIL vs same-day parent 175/5/0 — the one differing row
(`host present stalls — 1`) sits beside the smoke's own 253 ms screenshot frame
(`render_us=253284`); a recorded noise family (swings 0→84 on one binary), reported to the
owner under AGENTS.md §1.2, not waived. **The workflow gate's own smokes ran INVALID** (no
uinput holder: 13 + 283 `has no absolute axis 0` lines) — the passing smokes are the
implementer's self-brokered runs, weaker by contract. **The interleaved ui-bench A/B is NOT
MEASURED**: three attempts each died at the script's settle gate (exit 2; probes 35–73 µs vs
the 31.38 pole; the stored baseline `iritur-08fd3c-none.json` is from 2026-11-14 on kernel
7.2.15, today's host reads 7.3.10) — nothing improvised around the gate; unblock = owner
re-baselines or a settling host.

**Owner corrections carried** (BISECT-REPORT §11, on the owner's instruction; the branch's
TODO paragraph): the 12-29/30 ad-hoc "reproductions" were harness artifacts — the arms'
player never played (`fixture="lumen"`, positional bug; the grabs were a static desktop, not
a stall) — and the card's "12-29 healthy reference" is withdrawn; the capture kit stays
archived for the wedge's next occurrence (`freeze-capture.sh …`, `probe-fds.py`). The TODO
row stays open deliberately.

**Host findings:** VKMS is not available (`modinfo vkms` → no such module; card0 nouveau
without atomic, card2 i915), so `test_kms_device`/`test_kms_vkms` exercise nothing here — the
preexisting review finding, TODO-rowed: the VKMS test exits 0 with `flipped=0` whenever the
first commit succeeds and could never catch a dropped completion. The ui-bench settle pole
derives from a six-week-old baseline on another kernel — a stale-baseline trap until
re-recorded; one cleanup shell died to a self-matching `pkill -f` (the build-run skill's
documented trap; holder already stopped, seat verified clean).

**Rule proposal:** the gate's INVALID smokes are strike 7 of the stale-rig class — the
fail-closed `inject-devices.sh` preflight proposed 2026-12-05
([[lumen-adr014-shell-dbus52-tray-gate]]) is **still unlanded** and burned two more brokered
runs; land it. The provenance class got its mechanical checks this round (raw captures
committed into the evidence dir; `poll-held.sh` reads broker records while held) — make both
part of the workflow's gate stage.

**How to apply:** to land the hardening, carry 58c4ef3 + 4c092e5 + 92bc4c2 onto a branch cut
from main (the lx.drm pair, `tests/test_flip_completion.cpp`, root `CMakeLists.txt`) — never
merge the stacked branch as-is. For the wedge's next occurrence, run the freeze kit before
touching anything; never cite this task as the wedge fix — the TODO row stays open until a
captured freeze says otherwise. Smokes need the holder from the **current**
`scripts/uinput-mouse.py` + `LUMEN_SMOKE_SCALE=1` under broker tickets; bench needs the
re-recorded `iritur-08fd3c-none` baseline first.

Related: [[lumen-flip-wedge-bisect]] (T1's 0/48 + the reading guide),
[[lumen-flip-wedge-bisect-closeout]] (packet strikes), [[lumen-video-bench-compare]] (the
wedge's discovery), [[lumen-notebook-hw]], [[lumen-adr014-shell-dbus52-tray-gate]] (stale-rig
proposal), [[lumen-psi-warn-attribution]].
