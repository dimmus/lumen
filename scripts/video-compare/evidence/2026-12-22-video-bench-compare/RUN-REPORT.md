# Video bench: lumen-video vs mpv (gpu-next, dmabuf-wayland) vs vlc

Evidence: `scripts/video-compare/evidence/2026-12-22-video-bench-compare` — one brokered bench ticket per cell, the acquired line
is in every `cell-*/run.log` (the report quotes them verbatim below).
Host: notebook `iritur` (i915 HD 5500 + nouveau; drivers below), the LIVE
session's installed lumen-compositor as the display server, eDP-1
3200x1800@2x (logical 1600x900), vulkan composite.

## Method

- Cells: 4 players x 2 clips x >=3 repeats, interleaved rep-major; each
  cell launches the player as an ordinary client, settles 6 s, samples
  60 s at 1 Hz, fullscreens while still PLAYING and grabs, restores
  windowed, pauses, grabs again, quits.
- CPU%: /proc/<pid>/stat utime+stime deltas over the window (steady-state
  = mean of samples 5..60 s; per-repeat values in the table, median across
  repeats is the headline).
- Memory: RssAnon from /proc/<pid>/status and Pss from
  /proc/<pid>/smaps_rollup ONLY (this kernel: status has RssAnon but no
  Pss; smaps_rollup has Pss but no RssAnon — measured, the card's premise).
  Reported per repeat as the in-window median of each.
- Dropped frames: mpv via input-ipc-server drop-frame-count +
  decoder-frame-drop-count; lumen-video via its 1 Hz lx.trace stats lines
  (drop=<vo>+<decoder>); vlc via its verbose log (see its cell note).
  Values are the cumulative counters at the end of the sampling window
  (players start at zero).
- Quality: two grabs per cell, both vs the ffmpeg REFERENCE (the source
  frame at the grab's position, lanczos-scaled to the same size, ffmpeg
  ssim filter). WINDOWED: player paused first, grab vs the exact frozen
  position, scored over a +/-0.25 s frame window (mpv gets one explicit
  frame-step so its paused commit is deterministic). FULLSCREEN: grabbed
  while PLAYING — the paused-to-fullscreen transition blanks the surface
  on this compositor for both clients (measured, see the grab-protocol
  note) — with the position estimated from the player's sample advanced
  by elapsed wall time, scored by a two-stage search (coarse every 4th
  frame over +/-1.2 s, then +/-5 frames). Offsets are recorded per grab;
  windowed offsets sit at ~0 for mpv, which calibrates the method.
- Windowed sizes: mpv --autofit=1600x900 (800x450 logical, 1600x900
  physical buffer at scale 2) and VLC --width 1600 --height 900 (scale-1
  buffer, same physical size) — a real downscale of the 1920x1080 source;
  lumen-video keeps its default centered 960x540 logical (1920x1080
  physical buffer = native res; its window size is not settable and the
  snap actions tile the window into the shell panel's click zone —
  measured, see the cell logs). The scorer scales each reference to the
  player's own grab (largest centered 16:9 area, lumen-video's control
  bar cropped off), so each SSIM is per-player against its own ideal;
  the fullscreen grabs (3200x1800 for everyone) are the uniform case.

## The comparison table

| player | clip | rep | verdict | exit | CPU% (mean/p90) | RssAnon kB | Pss kB | comp CPU% | drops vo+dec | fps | SSIM win | SSIM full |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| lumen-video (libmpv/EGL subsurface) | H.264 1080p60 (hw-decodable) | 1 | ok — hwdec active: vaapi-copy | 0 | 56.62/62.00 | 91432 | 160758 | 11.51 | 7+0 (0.0/s) | 60.0 | n/a | n/a |
| lumen-video (libmpv/EGL subsurface) | H.264 1080p60 (hw-decodable) | 2 | ok — hwdec active: vaapi-copy | 0 | 59.18/64.00 | 92248 | 155945 | 11.42 | 8+0 (0.0/s) | 60.0 | n/a | n/a |
| lumen-video (libmpv/EGL subsurface) | H.264 1080p60 (hw-decodable) | 3 | ok — hwdec active: vaapi-copy | 0 | 59.00/64.00 | 100348 | 169499 | 11.84 | 7+0 (0.0/s) | 60.0 | n/a | n/a |
| **median (3 reps)** | H.264 1080p60 (hw-decodable) | — | — | — | 59.00/64.00 | 92248 | 160758 | 11.51 | 7+0 | 60.0 | n/a | n/a |
| lumen-video (libmpv/EGL subsurface) | HEVC 1080p30 (software decode) | 1 | ok | 0 | 94.73/103.00 | 108940 | 169986 | 6.09 | 0+0 (0.0/s) | 30.0 | n/a | n/a |
| lumen-video (libmpv/EGL subsurface) | HEVC 1080p30 (software decode) | 2 | ok | 0 | 88.73/100.00 | 110680 | 171714 | 5.44 | 3+0 (0.0/s) | 30.0 | n/a | n/a |
| lumen-video (libmpv/EGL subsurface) | HEVC 1080p30 (software decode) | 3 | ok | 0 | 96.36/104.00 | 114108 | 175069 | 6.27 | 2+0 (0.0/s) | 30.0 | n/a | n/a |
| **median (3 reps)** | HEVC 1080p30 (software decode) | — | — | — | 94.73/103.00 | 110680 | 171714 | 6.09 | 2+0 | 30.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | H.264 1080p60 (hw-decodable) | 1 | ok — Using hardware decoding (vaapi) | 0 | 15.09/17.00 | 78488 | 132554 | 8.55 | 2+0 (0.0/s) | 60.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | H.264 1080p60 (hw-decodable) | 2 | ok — Using hardware decoding (vaapi) | 0 | 16.44/19.00 | 76464 | 130619 | 8.29 | 1+0 (0.0/s) | 60.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | H.264 1080p60 (hw-decodable) | 3 | ok — Using hardware decoding (vaapi) | 0 | 16.00/18.00 | 78768 | 133200 | 8.07 | 2+0 (0.0/s) | 60.0 | n/a | n/a |
| **median (3 reps)** | H.264 1080p60 (hw-decodable) | — | — | — | 16.00/18.00 | 78488 | 132554 | 8.29 | 2+0 | 60.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | HEVC 1080p30 (software decode) | 1 | ok — Using software decoding | 0 | 61.85/69.00 | 106524 | 161435 | 5.20 | 0+0 (0.0/s) | 30.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | HEVC 1080p30 (software decode) | 2 | ok — Using software decoding | 0 | 60.71/70.00 | 107660 | 163023 | 4.93 | 0+0 (0.0/s) | 30.0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | HEVC 1080p30 (software decode) | 3 | ok — Using software decoding | 0 | 58.98/71.00 | 107164 | 162117 | 4.95 | 0+0 (0.0/s) | 30.0 | n/a | n/a |
| **median (3 reps)** | HEVC 1080p30 (software decode) | — | — | — | 60.71/70.00 | 107164 | 162117 | 4.95 | 0+0 | 30.0 | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | H.264 1080p60 (hw-decodable) | 1 | startup-failed | 1 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | H.264 1080p60 (hw-decodable) | 2 | startup-failed | 0 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | H.264 1080p60 (hw-decodable) | 3 | startup-failed | 0 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| **median (3 reps)** | H.264 1080p60 (hw-decodable) | — | — | — | n/a/n/a | n/a | n/a | n/a | n/a+n/a | n/a | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | HEVC 1080p30 (software decode) | 1 | startup-failed | 1 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | HEVC 1080p30 (software decode) | 2 | startup-failed | 0 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | HEVC 1080p30 (software decode) | 3 | startup-failed | 0 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| **median (3 reps)** | HEVC 1080p30 (software decode) | — | — | — | n/a/n/a | n/a | n/a | n/a | n/a+n/a | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | H.264 1080p60 (hw-decodable) | 1 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | H.264 1080p60 (hw-decodable) | 2 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | H.264 1080p60 (hw-decodable) | 3 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| **median (3 reps)** | H.264 1080p60 (hw-decodable) | — | — | — | n/a/n/a | n/a | n/a | n/a | n/a+n/a | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | HEVC 1080p30 (software decode) | 1 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | HEVC 1080p30 (software decode) | 2 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | HEVC 1080p30 (software decode) | 3 | startup-failed | 2 | n/a/n/a | n/a | n/a | n/a | n/a+n/a (n/a/s) | n/a | n/a | n/a |
| **median (3 reps)** | HEVC 1080p30 (software decode) | — | — | — | n/a/n/a | n/a | n/a | n/a | n/a+n/a | n/a | n/a | n/a |

## Per-cell evidence index

- `cell-lumen-video-h264-1`: lumen-video × h264 × rep1 — ok, exit=0.0, pos=75.2, hwdec=hwdec active: vaapi-copy; seat-lock: acquired class bench owner video-compare ticket ticket-20261222130531-935944-28929
- `cell-lumen-video-h264-2`: lumen-video × h264 × rep2 — ok, exit=0.0, pos=78.1, hwdec=hwdec active: vaapi-copy; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131127-942529-6462
- `cell-lumen-video-h264-3`: lumen-video × h264 × rep3 — ok, exit=0.0, pos=76.1, hwdec=hwdec active: vaapi-copy; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131727-952206-5153
- `cell-lumen-video-hevc-1`: lumen-video × hevc × rep1 — ok, exit=0.0, pos=72.9, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222130707-937675-17534
- `cell-lumen-video-hevc-2`: lumen-video × hevc × rep2 — ok, exit=0.0, pos=74.3, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131307-945691-389
- `cell-lumen-video-hevc-3`: lumen-video × hevc × rep3 — ok, exit=0.0, pos=73.1, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131904-953883-16359
- `cell-mpv-dmabuf-h264-1`: mpv-dmabuf × h264 × rep1 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222120156-842881-6582
- `cell-mpv-dmabuf-h264-2`: mpv-dmabuf × h264 × rep2 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222121223-855089-25054
- `cell-mpv-dmabuf-h264-3`: mpv-dmabuf × h264 × rep3 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222122047-869729-23340
- `cell-mpv-dmabuf-hevc-1`: mpv-dmabuf × hevc × rep1 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222120157-843086-28196
- `cell-mpv-dmabuf-hevc-2`: mpv-dmabuf × hevc × rep2 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222121224-855294-18537
- `cell-mpv-dmabuf-hevc-3`: mpv-dmabuf × hevc × rep3 — startup-failed, exit=2, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222122049-869983-26937
- `cell-mpv-gpunext-h264-1`: mpv-gpunext × h264 × rep1 — ok, exit=0.0, pos=78.066667, hwdec=Using hardware decoding (vaapi); seat-lock: acquired class bench owner video-compare ticket ticket-20261222130840-939420-6558
- `cell-mpv-gpunext-h264-2`: mpv-gpunext × h264 × rep2 — ok, exit=0.0, pos=77.883333, hwdec=Using hardware decoding (vaapi); seat-lock: acquired class bench owner video-compare ticket ticket-20261222131441-949280-26302
- `cell-mpv-gpunext-h264-3`: mpv-gpunext × h264 × rep3 — ok, exit=0.0, pos=77.716667, hwdec=Using hardware decoding (vaapi); seat-lock: acquired class bench owner video-compare ticket ticket-20261222132037-955539-17854
- `cell-mpv-gpunext-hevc-1`: mpv-gpunext × hevc × rep1 — ok, exit=0.0, pos=77.8, hwdec=Using software decoding; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131003-940982-19303
- `cell-mpv-gpunext-hevc-2`: mpv-gpunext × hevc × rep2 — ok, exit=0.0, pos=77.4, hwdec=Using software decoding; seat-lock: acquired class bench owner video-compare ticket ticket-20261222131604-950737-22929
- `cell-mpv-gpunext-hevc-3`: mpv-gpunext × hevc × rep3 — ok, exit=0.0, pos=77.366667, hwdec=Using software decoding; seat-lock: acquired class bench owner video-compare ticket ticket-20261222132200-957003-15181
- `cell-vlc-h264-1`: vlc × h264 × rep1 — startup-failed, exit=1, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222120046-841736-29524
- `cell-vlc-h264-2`: vlc × h264 × rep2 — startup-failed, exit=0, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222121115-853967-20623
- `cell-vlc-h264-3`: vlc × h264 × rep3 — startup-failed, exit=0, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222122045-869331-28810
- `cell-vlc-hevc-1`: vlc × hevc × rep1 — startup-failed, exit=1, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222120155-842707-16205
- `cell-vlc-hevc-2`: vlc × hevc × rep2 — startup-failed, exit=0, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222121222-854906-24826
- `cell-vlc-hevc-3`: vlc × hevc × rep3 — startup-failed, exit=0, pos=None, hwdec=n/a; seat-lock: acquired class bench owner video-compare ticket ticket-20261222122046-869546-30140

## Computed rankings per clip (medians across repeats)

### H.264 1080p60 (hw-decodable)

| player | CPU% med | RssAnon kB med | Pss kB med | drops vo+dec med | SSIM window med | SSIM full med |
|---|---|---|---|---|---|---|
| lumen-video (libmpv/EGL subsurface) | 59.00 | 92248 | 160758 | 7+0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | 16.00 | 78488 | 132554 | 2+0 | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | n/a | n/a | n/a | n/a+n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | n/a | n/a | n/a | n/a+n/a | n/a | n/a |

- CPU: lumen-video 59.00% vs mpv gpu-next 16.00% — lumen-video HIGHER — lumen-video loses to mpv gpu-next on CPU
- RssAnon: lumen-video 92248 kB vs mpv gpu-next 78488 kB — lumen-video HIGHER — loses on memory
- SSIM (window): lumen-video n/a vs mpv gpu-next n/a — unmeasured — not comparable

### HEVC 1080p30 (software decode)

| player | CPU% med | RssAnon kB med | Pss kB med | drops vo+dec med | SSIM window med | SSIM full med |
|---|---|---|---|---|---|---|
| lumen-video (libmpv/EGL subsurface) | 94.73 | 110680 | 171714 | 2+0 | n/a | n/a |
| mpv --vo=gpu-next --gpu-context=wayland | 60.71 | 107164 | 162117 | 0+0 | n/a | n/a |
| vlc 3.0.24 (wl_shm auto) | n/a | n/a | n/a | n/a+n/a | n/a | n/a |
| mpv --vo=dmabuf-wayland | n/a | n/a | n/a | n/a+n/a | n/a | n/a |

- CPU: lumen-video 94.73% vs mpv gpu-next 60.71% — lumen-video HIGHER — lumen-video loses to mpv gpu-next on CPU
- RssAnon: lumen-video 110680 kB vs mpv gpu-next 107164 kB — lumen-video HIGHER — loses on memory
- SSIM (window): lumen-video n/a vs mpv gpu-next n/a — unmeasured — not comparable

## Verdict

(written from the tables above after the run — see the report text that
follows this line)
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
