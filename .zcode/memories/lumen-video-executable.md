---
name: lumen-video-executable
description: "2026-12-22 notebook: lumen-video delivered — libmpv MPV_RENDER_API_OPENGL on a desync wl_subsurface under a minimal lx.ui overlay (7 commits 1df4d02..9902e4e over video-egl-probe 7ca2076, 8 files/1182 ins, 0 modules diff, gate READY, unmerged when written); 8 brokered LIVE-session smoke attempts → VERDICT PASS (vaapi-copy, 5 controls, exit=0); smokes caught swap-deadlock + paused-starvation + fullscreen-polarity; ctest A/B 1/164≡1/165 no new failure; noise 6/6/0+1"
summary: "lumen-video 2026-12-22: libmpv/EGL subsurface + lx.ui overlay, gate READY (unmerged); 8 LIVE-session smokes → PASS (vaapi-copy, 5 controls), 3 smoke-found defects fixed; A/B 1/164≡1/165; noise 6/6/0+1"
modules: executables, cmake, tests, docs
topics: video, libmpv, egl, vaapi, seat, uinput, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the **notebook** ([[lumen-notebook-hw]]; mpv 0.42.0 / libmpv 2.6.0).
Task `lumen-video-executable` delivered `executables/lumen-video/` — the player the
[[lumen-video-egl-probe]] GO unblocked. Gate **READY**; branch `zcode/task/lumen-video-executable`
at **9902e4e** (7 commits `1df4d02..9902e4e`, base `7ca2076` = video-egl-probe tip), 8 files /
1182 insertions, worktree `/home/dimmus/lumen-wt/lumen-video-executable` clean; **not merged to
main, not pushed when written**. Facts marked *mine* I ran this session; the rest are the
packet stages' runs. Chronology/forensics/fuckups/not-proven:
[[lumen-video-executable-closeout]].

**What was built**
- libmpv `MPV_RENDER_API_OPENGL` renders onto a **wl_subsurface placed below** the app
  window's translucent lx.ui surface (desync, empty input region); a minimal lx.ui overlay
  (play/pause, time, seek bar, volume, fullscreen — one reducer, nothing more). A 2 Hz
  `tick_timer_` owns state mirror + stats + geometry sync; mpv's update callback → eventfd
  → `dispatch()` renders frames only.
- Grep-stable 1 Hz stats under the `video` trace category (main.cpp:60):
  `t=<time-pos>s/<duration> hwdec=<hwdec-current> drop=<vo>+<decoder> fps=<estimated-vf-fps>`
  — the instrumentation video-bench-compare depends on; plus 2 s debug input-router stats
  that split "wire drops clicks" from "client drops activations" (anomaly below).
- Build guard `LUMEN_BUILD_VIDEO` (cmake/LumenOptions.cmake) + pkg-config mpv/wayland-egl;
  absent → configure exit 0 with a skip note (gate re-proved live: mpv.pc stripped from
  PKG_CONFIG_LIBDIR → 0 CMakeFiles/lumen-video.dir entries vs 18).
- Tests `tests/test_video_ui.cpp`: 5 headless tests over the very `lumen.video.ui` module
  the executable uses (reducer transitions, labels, exactly-five-controls tree, the
  dispatch/bridge seam, the second-click repro). `ctest -N` = **170** vs baseline 169 (the
  +1 is test_video_ui #157); **A/B 1/164 ≡ 1/165** `-LE bench`, identical sole failure
  test_protocol_conformance (SEGFAULT ×2 baseline, "245 cases, 6 failed" at head — the
  session-lock family, .zcode/TODO.md:1010) — NO NEW FAILURE, not "green"; the baseline
  captures predate the first commit (gate's check, *my* re-read).
- Docs: README + docs/architecture.md (1df4d02) + docs/uml/17-systemd-deployment.mmd BIN
  node (13f1ac7). `scripts/diff-hygiene.sh 7ca2076` clean; *my* modules-diff grep → **0**
  (locked no-modules constraint holds).

**Decisions**
1. Subsurface render path; mpv paces commits via report_swap (`eglSwapInterval(dpy, 0)`) —
   the display's vblank stays the compositor's business (closeout fuckup 1).
2. **hwdec=auto, not the card's owner-locked `vaauto`** — mpv 0.42 dropped the alias
   ([[lumen-video-egl-probe]] fuckup 1); auto picks vaapi-copy here — same semantics.
3. `--no-preflight` + one smoke ticket carrying the grim screenshot: the job JOINS the
   owner's LIVE session (preflight's compositor check is for DRM-master jobs); a second
   screenshot-class ticket would deadlock the broker against ourselves.
4. Clean exit via `lumen-ctl action window.close` (quit(0)) instead of EOF — the
   once-per-control anomaly makes the un-pause click unreliable; teardown identical.
   **2026-12-22 correction (lumen-t1-click-once-anomaly): the anomaly was the relabeled
   toggle shrinking under a resting pointer (not a delivery defect) and is fixed by
   fixed-width cells in player_ui.cppm; repeat clicks on the toggles work now.**
5. Declared scope deviation: cmake/LumenOptions.cmake (one `option()` line) — required by
   acceptance criterion 2's own "same pattern as LUMEN_BUILD_PORTAL / DM". All five
   gate-checked deviations held.

**Evidence — seat** (brokered, one smoke-class ticket per attempt; owner's LIVE session,
installed compositor, eDP-1 1600x900@60 scale 2, vulkan composite): 8 attempts in
`evidence/2026-12-22-lumen-video-executable/`; *my* read of final `run.log:1`: broker
line `ticket-20261222094804-695916-17394` → "VERDICT PASS", "player exit=0", "activations:
seek=1 volume=1 fs-on=1 fs-off=0 pause=1", windows-after.json = []. The smokes **caught
three real defects** inspection missed, all fixed in e35c1e6 inside executables/ —
forensics in the closeout.

**Carried anomaly — open TODO row added 2026-12-22**
A button's click-activation works **exactly once per button per run on the live seat**;
later clicks on the same button are delivered (buttons=22 = 11 clicks × press+release)
but never activate; sliders (press-driven) keep working; the headless repro over the real
tree passes (`second_click_on_the_relabeled_button_activates_headless`) — the gap sits
between `input_router::on_pointer`'s `root_->pointer_button()` and the engine's
release-over-pressed activation: lx.ui.host or the compositor, both outside the locked
no-modules scope. Worked around in the smoke (first click per control, pause last, exit
via window.close) — the PASS is a **PASS-with-workaround** for that path; pinned
headlessly; cross-referenced from main.cpp:313-315. Existed only in the worktree NOTE
before this record/TODO row.

**Host findings**
- eglSwapInterval trap, new environment class: **a desync subsurface has no frame clock of
  its own** — blocking-swap designs deadlock under an idle UI; commit on your own clock.
- mpv 0.42 flags: `vaauto` gone (use auto); `mpv_request_log_messages` defaults to "no"
  delivery — without the explicit "warn" call nothing reaches MPV_EVENT_LOG_MESSAGE.
- Scale-2 fullscreen verified here; a buffer-scale flip's transition frame may render
  into stale fbo dims until the next swap (caveat in sync_geometry, scale 2 only). A
  filtered PKG_CONFIG_LIBDIR proves any pkg-config-guarded option's skip path.

**Fuckup — gate-packet record accuracy** (third strike of the transcription class; full
provenance in the closeout): "baseline green"/"green after 1 fix round(s)" contradicted
every capture (honest claim: "no new failure"); the drag-smoke/app-smoke "exit 2" rows
have no captures anywhere (exit 2 = broker COULD-NOT-RUN, refusal precedes LOG_DIR
creation); `changed_files_count` 7 vs the classifier's 8 at final HEAD; the NOTE's PASS
ticket citation (0956) mismatches the captured run.log:1 (ticket-20261222094804-*).

Review noise **6/6/0 + 1 preexisting** (raised/confirmed/refuted — the tally line the
review stage tracks; all 5 detailed findings low and fixed, the preexisting = the
click-activation anomaly, TODO row added). Gate READY with owner sign-off carried
explicitly (known_red: test_protocol_conformance, test_panel_buildui_hover_repro).

**Why:** uinput-driven UI smokes on the live session catch defects inspection cannot see
(all three e35c1e6 defects), and the subsurface-plus-overlay shape keeps mpv's render API
out of lx.* entirely — but seat-only anomalies must land in TODO.md at close.

**How to apply:** for any desync-subsurface/EGL client, set `eglSwapInterval(dpy, 0)` and
pace commits off your own clock; own a periodic timer whenever paused state must still
commit; run seat evidence only via `scripts/seat-lock.sh` — quote run.log:1's ticket,
never a NOTE's prose; the stats-line format above is the video comparison contract. The
click-activation anomaly is lx.ui.host/compositor work (repro: 2 s input-stats lines +
the headless repro as the innocence pin).

Related: [[lumen-video-egl-probe]] (phase-0 GO, vaauto trap, NV12 import gap TODO),
[[lumen-video-executable-closeout]] (smoke chronology + fix forensics), [[lumen-notebook-hw]],
[[lumen-gamma-integrate]] (the gate-packet rule proposal), [[lumen-drm-gamma-commit-path-closeout]].

Rule proposal: third strike of gate-packet rows contradicting or unsupported by their own
captures, and the gamma-integrate validator proposal (rows without ticket lines; green
claims vs ctest summary lines; required-seat contradictions) is still unbuilt — extend it
with (d) classifier-produced numeric fields (changed_files_count, class list) regenerated
at final HEAD, never quoted from planning time, and (e) a NOTE's ticket citation must
match the captured run.log:1. All greps, not judgement.
