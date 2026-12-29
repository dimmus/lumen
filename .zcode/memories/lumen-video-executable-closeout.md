---
name: lumen-video-executable-closeout
description: "Closeout of lumen-video-executable (2026-12-22, notebook): 8-seat-attempt smoke chronology (deadlock→starvation→once-per-click→polarity→PASS, ticket-20261222094804), the five review fixes with line cites, the not-proven list, and the gate-packet record-accuracy fuckups (green wording, exit-2-without-captures, stale file count, ticket citation) — split from [[lumen-video-executable]] per the 120-line cap"
summary: "lumen-video-executable closeout 2026-12-22: smoke chronology attempts 1-8, five review fixes, not-proven list, gate-record-accuracy fuckups (green/exit-2/stale-count/ticket-cite)"
modules: executables, scripts
topics: video, seat, uinput, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Closeout chronology for [[lumen-video-executable]] (2026-12-22, notebook; branch
`zcode/task/lumen-video-executable` 1df4d02..9902e4e). Evidence:
`/home/dimmus/lumen-wt/lumen-video-executable/evidence/2026-12-22-lumen-video-executable/`
(attempt1…7 dirs + final run files; all seat work under smoke-class tickets, `--no-preflight`,
screenshot via grim inside the same ticket — see the main record's decisions 3-4).

**Smoke chronology (owner's LIVE session, one ticket per attempt)**
1. **attempt1-swap-deadlock:** UI thread hung inside eglSwapBuffers — default
   `eglSwapInterval(1)` waits the surface's Wayland frame callback, and a desync
   subsurface under an idle UI has no frame clock (measured: ppoll on the wl_display fd
   in /proc/<pid>/task/<tid>/syscall; exactly one stats line; compositor marked the
   client not-responding at +5963 ms). Fix: `eglSwapInterval(dpy, 0)` — mpv paces via
   report_swap.
2. **attempt2-timer-pause-resize:** no periodic waker + paused mpv emitting no frames =
   nothing committed: video never resized into a fullscreen configure, stats stopped
   dead. Fix: the 2 Hz `tick_timer_` owns mirror/stats/geometry sync.
3. **attempt3-second-click-fails / attempt4-once-per-control / attempt5-wire-delivers-all:**
   the anomaly — a button activates exactly once per run; the host router counted
   buttons=22 = 11 clicks × press+release (LUMEN_LOG=debug), so the wire is fine and the
   drop is client-side; sliders (press-driven) keep working. Gap localized between
   `input_router::on_pointer`'s `root_->pointer_button()` and the engine's
   release-over-pressed activation — lx.ui.host or compositor, out of the no-modules
   scope; carried (see main record). **2026-12-22 correction
   (lumen-t1-click-once-anomaly): disproven — nothing drops the repeat activation.** The
   control's own activation geometry: the relabeled toggle resizes under a resting
   pointer (Pause 47 -> Play 35 px), so every retry press correctly resolves to nothing;
   wire, router and engine exonerated; fixed by fixed-width cells in the player.
4. **attempt6-fullscreen-ok:** inverted polarity fixed — the bridge runs after the
   reducer dispatch, so `s.fullscreen` is already the user's ask:
   `set_fullscreen(s.fullscreen)`, not `!s.fullscreen`; screenshot proves
   fullscreen-on + "Exit fullscreen" label.
5. **attempt7-clean-exit + final run:** EOF-unreachable pause workaround → exit via
   `lumen-ctl action window.close`; final ticket ticket-20261222094804-695916-17394 →
   VERDICT PASS (main record has the read-back numbers).
Also fixed en route: the stats line's drop counters lost their forced signs
(drop=+1++0 → drop=1+0).

**The five review fixes (all low, all landed before the final regate)**
- a4eb9a5: `std::atomic<bool> stopping_` (main.cpp:593) — wake() reads it from mpv's
  threads; teardown ordering unchanged.
- de3611e: paused-resize re-render `if (sync_geometry() && !ui_state().playing)
  render_frame();` (main.cpp:314-318) — bounded to one extra commit per resize
  (sync_geometry is [[nodiscard]], true only on real dims/scale change).
- b71d272: `mpv_request_log_messages(mpv_, "warn")` before mpv_initialize (main.cpp:193)
  + MPV_EVENT_LOG_MESSAGE case (main.cpp:365-378) mapping ERROR-level to log_video.error,
  else warn, newline-stripped, run-time text via {} — literal format strings.
- 13f1ac7: docs/uml/17-systemd-deployment.mmd BIN node lists lumen-video.
- 9902e4e: buffer-scale-flip transition-frame caveat recorded verbatim in sync_geometry
  (main.cpp:536-543). Fix range e35c1e6..9902e4e touches only main.cpp + the UML file —
  no test weakened or skipped.

**Not proven (explicit, for the next session)**
- fs-off=0: Exit-fullscreen never exercised in the PASS run (fs-on and the fullscreen
  configure are proven; the workaround exits via window.close).
- The mpv/EGL video chain has no unit coverage by design (test_video_ui.cpp:8-10) — it
  stands on the seat smoke + [[lumen-video-egl-probe]] only.
- Implementer reports an explicit `-DLUMEN_BUILD_VIDEO=OFF` configure/build green —
  uncaptured; the gate independently proved the mpv.pc-absent skip path live.
- Scale-flip transition frame verified at scale 2 fullscreen only.
- The packet's gate_runs listed "drag-smoke/app-smoke → exit 2" rows with **no captures
  anywhere** (worktree evidence tree, scripts' LOG_DIRs, /tmp, main checkout) — exit 2 is
  the broker's COULD-NOT-RUN code and the refusal precedes LOG_DIR creation
  (drag-smoke.sh exec :67-70 before LOG_DIR :81), so environmental/invocation, not
  product behavior; not required evidence (smokes=false); formally unclassifiable without
  stderr.

**Gate-packet record-accuracy fuckups (the transcription class, third strike)**
- "baseline green"/"green after 1 fix round(s)": every cited capture carries the identical
  pre-existing test_protocol_conformance failure — the honest claim is "no new failure
  (1/164 ≡ 1/165)".
- `changed_files_count` 7 vs the classifier's **8** at final HEAD (the UML file omitted);
  identical required set, no material effect.
- The evidence NOTE cites the PASS as "attempt 8, ticket ticket-202612220956-*" but the
  captured run.log:1 carries ticket-20261222094804-* — the PASS stands on the capture's
  own broker line (both read this session).

Rule proposal: see [[lumen-video-executable]] — the gamma-integrate gate-packet validator
proposal extended with classifier-field regeneration at final HEAD and NOTE-ticket vs
run.log:1 match.
