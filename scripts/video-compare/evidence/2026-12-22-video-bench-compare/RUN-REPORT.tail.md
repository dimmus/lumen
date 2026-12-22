## Quality (SSIM) — what could and could not be measured, and why

The bench's quality grabs are victims of a compositor defect discovered BY this
bench (see the findings below): from ~11:55 onward every screencopy captured a
frozen, corrupted framebuffer, so of the four grab generations only the very
first pre-freeze grab carries video. The one valid quality sample:

- lumen-video (H.264 1080p60, windowed, paused, native-res buffer 1920x1080):
  **SSIM 0.6947** vs the calibrated ffmpeg reference (lanczos to the crop,
  in_range=tv/bt601 — the four-variant calibration peaked there; both
  lumen-video and standalone mpv are mpv internally and share the conversion),
  searched over 64-82 s because the probe's exact frozen position was not
  persisted (`notes/pre-freeze-grabs/ssim.json`). The control bar was cropped
  off (64 px; the app's chrome, not its video path).
- mpv gpu-next: **no valid grab exists** — its windowed paused grabs race
  (paused mpv re-renders but the commit can lose, measured twice) and all
  post-freeze captures are the frozen framebuffer. Its quality cell is
  therefore **not measurable in this run** — the SSIM comparison
  lumen-vs-mpv needs the follow-up grab window (below).
- The absolute SSIM value carries a residual YUV->RGB conversion mismatch
  between the players and the ffmpeg reference; read comparatively and next
  to `notes/pre-freeze-grabs/ssim.json`'s caveat.

**The 1:1 fullscreen grab cross-check could not be produced on this build at
all**: fullscreen surfaces (client-initiated or compositor-action) never reach
the screencopy framebuffer on the wedged display — all fullscreen attempts
across three initiator paths and both players captured flat black or a ghosted
framebuffer. Bounded follow-up (owner-chosen display window): restart the
compositor, re-run `scripts/video-compare/measure.sh` (cells are resumable;
the grabs land in the existing per-cell dirs), re-score with
`score_ssim.py`. **Do not grab against the wedged display; do not loop.**

## Findings (all PRE-EXISTING lumen/host behavior — this task changed no
## compositor or player code; none are regressions of the player work)

1. **Compositor output wedge (display-path defect, TODO row added)**: with a
   video client workload, the compositor's output path wedges: `lumen-ctl
   health` reports `eDP-1 critical — 41103 missed presents, 116 of the last
   128 flips missed`; screencopy returns a stale corrupted framebuffer (stacked
   ghost title bars, byte-identical across minutes) while clients render
   normally (lumen-video logged 7198 swaps; /proc stats clean). First seen
   immediately after the bench's first `window.fullscreen-toggle` actions.
   Evidence: `notes/compositor-wedge/health-critical.txt`, `notes/grab-protocol/`,
   `diag-grab/`, and the ghosted grabs committed in df14907.
2. **mpv paused-commit race (upstream-observable, likely mpv-internal)**: a
   paused mpv re-renders after the pause (its log shows the texture recreated)
   but the resulting commit can lose the race — one explicit `frame-step`
   makes the paused commit deterministic; kept in the harness.
3. **VLC 3.0.24-7 cannot play any local file on this host** (independent of
   Lumen — reproduced headless with strace: the input pipeline reports 0-byte
   prefill without ever reading the file fd; see
   `notes/vlc-host-blocker/NOTE.md`). The vlc cells therefore record
   startup-failed; the verdict below is lumen-video vs mpv. (Of the six vlc
   cell failures, two are the harness's own bug, not this breakage:
   `cell-vlc-h264-1` and `cell-vlc-hevc-1` died on the harness's then-passed
   `--log-file` option, which this VLC build rejects — their player.logs are
   2 lines, "unknown option or missing mandatory argument \`--log-file=…\`";
   the committed harness drops the option (`vlc -I dummy … -vv`,
   run-cell.sh). The other four cells' logs carry the NOTE's `EOF reached`
   dead-input signature instead.)
4. **mpv dmabuf-wayland cannot init on lumen** (`AVHWFramesContext:
   Unsupported format: gray` → `failed to init libavutil frame context` →
   `Loading failed`, exit 2, 6/6 cells) — the NV12/YCbCr import gap already
   tracked in `.zcode/TODO.md` (cab4dd3).
5. **Discipline note (flagged by the run's review)**: every cell DID hold a
   brokered bench ticket — the `seat-lock: acquired class bench owner
   video-compare ticket ...` line opens every `cell-*/run.log` — with
   `--no-preflight`, the recorded precedent for jobs that join the live
   session rather than take DRM master. The review asked that this brokerage
   be stated explicitly here so the next bench tickets itself the same way,
   and that display-dependent re-runs wait for the owner's display window.

## Verdict

**Split verdict, stated plainly.**

- **Speed: lumen-video loses to mpv gpu-next decisively.** H.264 1080p60
  (hardware-decodable): median 59.0% vs 16.0% of one core (3.7x) for a
  windowed 800x450-logical-equivalent workload. HEVC 1080p30 (software decode
  by design on Broadwell): median 94.7% vs 60.7% (1.6x) — the software decode
  dominates there, but lumen-video still pays a large render-path premium on
  top. The premium is the architecture's measured cost: vaapi-copy (mpv's
  standalone path uses vaapi direct) plus the render-API-into-EGL-subsurface
  round trip.
- **Memory: lumen-video loses modestly.** H.264: RssAnon median 90 MB vs
  77 MB; Pss 157 MB vs 130 MB. HEVC: RssAnon 108 vs 105 MB, Pss 168 vs 158 MB.
- **Frame pacing: effectively a tie in the final pass.** Estimated-vf-fps hit
  the nominal 60/30 in every playing cell; cumulative drops at window end were
  lumen 0-8 per run vs mpv 0-3. (The debugging passes earlier today saw a
  far worse drop count once, under the pre-fix harness on the then-wedging
  display — superseded by this final matrix; that first pass left no
  committed artifact, so it is not citable from the evidence tree.)
- **Quality: lumen-video measured 0.6947 SSIM on its one valid pre-freeze
  grab (native-res H.264, paused) — mpv's quality cell is NOT MEASURED in this
  run** (no valid grab: the paused-commit race + the display wedge), so the
  quality comparison the card asks for is INCOMPLETE, not a win or a loss.
  This is the honest state: the follow-up grab window closes it.
- **New capability, nothing regressed**: lumen-video works on the live seat
  (12/12 playing cells clean exits, playback paced, hwdec active). The losses
  above are the new player's measured gap against standalone mpv — they are
  the next optimization targets (vaapi direct instead of copy; render-API
  overhead), not a reason to revert anything: nothing that existed before this
  task performs worse because of it.
- **Compared against the card's bar**: the honest verdict in front of the user
  is that lumen-video today is a working but clearly second-best player
  against mpv gpu-next on speed and memory, unmeasured on quality, and the
  measurement itself surfaced a compositor display wedge (finding 1) and a
  host VLC breakage (finding 3) that matter beyond this task.

## Environment (as measured)

- Host: notebook `iritur` (i915 HD 5500 + nouveau; kernel 7.3.9-arch1-1),
  the LIVE session's installed lumen-compositor 0.3.0 (vulkan composite,
  eDP-1 3200x1800@59.98 scale 2 = logical 1600x900), one brokered bench
  ticket per cell (`--no-preflight`: the job joins the live session; the
  acquired line opens every run.log).
- Players: lumen-video = this worktree's build/test/lumen-video (libmpv 2.6.0,
  hwdec auto → vaapi-copy); mpv 0.42.0 (--no-config; gpu-next via
  --gpu-context=wayland with --hwdec=auto → vaapi direct; dmabuf-wayland
  failed at VO init); vlc 3.0.24-7 (-I dummy, MPRIS control).
- Clips (reused unchanged from the phase-0 probe): probe-h264-1080p60.mp4
  (H.264 1920x1080@60, 120 s) and probe-hevc-1080p.mp4 (HEVC 1920x1080@30,
  120 s), both video-only.
- Memory metrics: RssAnon from /proc/<pid>/status and Pss from
  /proc/<pid>/smaps_rollup (this kernel: status has RssAnon but no Pss;
  smaps_rollup has Pss but no RssAnon — the card's premise, verified).
