---
name: lumen-video-bench-compare
description: "2026-12-22 notebook: video-bench-compare delivered the measured lumen-video vs mpv vs vlc matrix — lumen loses speed 59% vs 16% CPU (H264) and 94.7% vs 60.7% (HEVC), memory ~90 vs ~77 MB, pacing tie; lumen SSIM 0.6947 pre-freeze; mpv dmabuf N/A (NV12 gap), VLC unplayable on host; compositor wedge found (116/128 missed flips)"
summary: "video-bench-compare 2026-12-22: lumen-video loses to mpv gpu-next 59 vs 16% CPU (H264), 94.7 vs 60.7% (HEVC), +13 MB; SSIM 0.6947 pre-freeze; found compositor flip-miss wedge + VLC host breakage"
modules: scripts, executables
topics: video, bench, mpv, vlc, seat, compositor-wedge, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the **notebook** ([[lumen-notebook-hw]]; mpv 0.42.0, VLC 3.0.24-7,
ffmpeg 9.1). Task `video-bench-compare` (branch `zcode/task/video-bench-compare`, commits
9183b45 → 994ee8a over video-egl-probe/lumen-video-executable) delivered
`scripts/video-compare/` (run-cell.sh, measure.sh, score_ssim.py, report.py, diag-grab.sh)
and the measured seat matrix: 24 cells = 4 players × 2 clips (the phase-0 probe clips,
reused unchanged) × 3 reps, one brokered bench ticket per cell (`--no-preflight`, the
recorded live-session join), the acquired line opening every `cell-*/run.log`. Evidence:
`scripts/video-compare/evidence/2026-12-22-video-bench-compare/` (RUN-REPORT.md = the
verdict; all numbers below are medians of 3 reps from `/proc/<pid>` sampling, valid
regardless of display state).

**Measured verdict (the honest split)**
- **Speed: lumen-video loses decisively.** H264 1080p60 hw-decodable: lumen 59.0% vs mpv
  gpu-next 16.0% of one core (3.7×); HEVC 1080p30 software-by-design: 94.7% vs 60.7%
  (1.6×). Premium = vaapi-copy (standalone mpv picks vaapi direct) + the render-API →
  EGL-subsurface round trip. Pacing tied in the final pass: fps nominal 60/30 everywhere,
  cumulative drops at window end 0-8 (lumen) vs 0-3 (mpv).
- **Memory: loses modestly.** RssAnon 90 vs 77 MB (H264), 108 vs 105 MB (HEVC); Pss 157
  vs 130 MB, 168 vs 158 MB.
- **Quality: lumen SSIM 0.6947** on the only pre-freeze grab (native-res H264, paused,
  calibrated in_range=tv/bt601 reference — swscale's default for untagged content is
  already bt601/tv; the four-variant test proved it). mpv's quality cell is NOT MEASURED:
  paused mpv windowed grabs race (re-render log-visible, commit loses), and the display
  wedge ate everything after ~11:55. The 1:1 fullscreen cross-check is instrumentally
  impossible on the wedged build — fullscreen surfaces never reach screencopy.
- **mpv dmabuf-wayland: N/A on lumen** — VO init fails (`AVHWFramesContext: Unsupported
  format: gray`), 6/6 cells exit 2 = the NV12 import gap ([[lumen-video-egl-probe]],
  TODO cab4dd3).
- **VLC 3.0.24-7 plays NO local file on this host** (host breakage, not Lumen): input
  EOFs right after demux open, prefill 0/296/1024 B nondeterministic; strace shows the
  media fd opened and NEVER read; reproduced across rc/dummy/rc-unix, systemd-run, clean
  env, tmpfs+ext4, three containers. -I dummy gets furthest; --log-file does not exist in
  this build. Evidence chain: `notes/vlc-host-blocker/` (NOTE + strace + logs).

**Finding — compositor flip-miss wedge (TODO row added, display-path class)**
With video clients + `lumen-ctl action window.fullscreen-toggle` churn the installed
compositor wedges: `lumen-ctl health` → `eDP-1 critical — 41103 missed presents, 116 of
the last 128 flips missed`; screencopy returns a stale ghost-frozen framebuffer (stacked
title bars, byte-identical across minutes) while clients render normally (lumen-video
logged 7198 swaps; /proc clean). Client-initiated fullscreen grabs black too on the wedged
display. Recovery = compositor restart — owner decision, NOT exercised (their session was
active; escalation said deliver with pre-freeze evidence). Repro sketch + evidence paths in
`.zcode/TODO.md`. The wedge is why the matrix re-ran three times: only the first-pass
lumen-h264-1 grab (11:52) predates it; everything later is frozen-framebuffer.

**Harness lessons (scripts/video-compare/, all committed)**
- A paused client = idle compositor = screencopy hangs (grim waits for a frame forever):
  the harness wiggles the cursor 1 px every 400 ms around grabs and runs grim under
  `timeout 10`.
- mpv `--autofit` is PHYSICAL px on Wayland: 800x450 → a 400x225 logical window; 1600x900
  gives 800x450 logical (1600x900 buffer). The IPC drop property is `frame-drop-count`
  (the card's `drop-frame-count` spelling returns empty on mpv 0.42).
- mpv paused commit is racy: one explicit `frame-step` after `pause` makes it
  deterministic; read time-pos AFTER the step.
- lumen-video must stay at its default centered 960x540: snap actions TILE the window
  (measured 960x830 "tiled") and a tiled bar can sit under the shell's bottom panel which
  eats injected clicks (press+release on the wire, client button count 0).
- The once-per-control anomaly shapes every lumen click plan: one click per control per
  run; hence lumen cells run TWO launches (windowed phase + fullscreen phase via the
  overlay's own Fullscreen button).
- Sampling: RssAnon from status + Pss from smaps_rollup (kernel has them split); CPU% =
  utime+stime deltas at 1 Hz; drops = cumulative counters at window end.

**Fuckup — editing harness scripts while the matrix executes them (twice in one task)**
bash reads scripts lazily; rewriting run-cell.sh mid-cell shifted bytes under a running
interpreter → `Permission denied` + phantom syntax errors, the cell died without its
metadata, and an orphaned player had to be cleaned. Cost: two full cell reruns and a
broker-idle gap. **Rule proposal:** measure.sh should record `sha256sum` of every harness
script at start and re-verify before each cell launch, aborting the matrix on mismatch
("harness changed mid-run — rerun the matrix"); a reviewer checklist line "no edits to
scripts a running driver executes" would have caught both.

**How to apply:** rerun the bench with
`scripts/video-compare/measure.sh` (resumes by cell.json; `measure.sh DIR P C R` reruns
one cell) then `score_ssim.py DIR` then `report.py DIR` — on a HEALTHY display only
(check `lumen-ctl health` presentation counters first; post-wedge grabs are
frozen-framebuffer and byte-identical). Never edit harness scripts while a matrix runs.
For mpv grabs: pause + frame-step; for lumen grabs: pause click works once (windowed
coords x=WX+55, y=WY+WH-28). The compositor wedge repro: video + fullscreen-toggle
action + grim — verify presentation counters.

Related: [[lumen-video-egl-probe]] (phase-0 GO, NV12 gap), [[lumen-video-executable]]
(the player under test, stats-line contract), [[lumen-seat]] (per-cell tickets,
--no-preflight live-session join), [[lumen-notebook-hw]].
