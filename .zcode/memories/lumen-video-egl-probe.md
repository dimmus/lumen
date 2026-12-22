---
name: lumen-video-egl-probe
description: "2026-12-22 notebook phase-0 video probe (b7de80b..7ca2076 over 6cb1717, 13 commits, gate READY): probe.c libmpv/EGL GO — 3796 frames/120.1 s, hwdec vaapi-copy; mpv --vo=dmabuf-wayland 0/2 NO-GO root-caused to the NV12/X-tiled import gap (wire_dmabuf AR24/XR24-linear-only, dmabuf_import RGB32-only; wl_drm NOT needed); mpv 0.42 dropped vaauto; noise 7/7/0+0"
summary: "Phase-0 video probe 2026-12-22 (13 commits, video-egl-probe): GO — libmpv/EGL renders on lumen (3796 frames, vaapi-copy); dmabuf-wayland NO-GO = NV12/YCbCr import gap (TODO row cab4dd3); noise 7/7/0+0"
modules: scripts, lx.gfx, lx.compositor, tests
topics: video, libmpv, egl, vaapi, dmabuf, seat, hermetic-tests, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the **notebook** (iritur, i915+nouveau under /sys/class/drm; libmpv
2.6.0 = mpv 0.42.0). Phase 0 of the video stack — prove libmpv/EGL/Wayland clients render on
lumen-compositor before any player code — delivered and gate **READY** (13 commits
`b7de80b..7ca2076` on `zcode/task/video-egl-probe`, worktree `../lumen-wt/video-egl-probe`,
base 6cb1717; not yet merged to main when written). Committed evidence:
`scripts/video-probe/evidence/2026-12-22-video-egl-probe{,-attempt1-aborted,-attempt2-aborted,-attempt3-rootcause}/`.

**What was built** (scripts-only, zero main-build changes)
- `scripts/video-probe/`: `gen-clips.sh` (ffmpeg testsrc2 clips into a non-repo temp dir),
  `build.sh` (plain cc against system wayland-client/wayland-egl/EGL/GLES/mpv), `probe.c`
  (254 lines C: xdg_wm_base + wl_surface + EGL window surface + MPV_RENDER_API_OPENGL),
  `run-probe.sh` (seat-ticketed evidence run), `live-session-run.sh` (seat-session
  launch/finish + idle wiggler). Diff 103 files / 17,908 insertions; my re-run of
  `python3 -I scripts/classify-change.py --base 6cb1717… --head HEAD` → classes
  [harness-scripts, logic], required ctest only, render_path=false, host notebook.
- Gate: `ctest -N` = **169** registered (my re-run, matches both captures), 164 executed
  `-LE bench`, 163/164 green with only known-red test_protocol_conformance. Rounds 1–2 broke
  the shell-bridge/window/pointer protocol fixtures (the probe's seat work left a logind
  session — see host findings), fixed 468fb03 (`cfg.virtual_outputs = "1600x900"` each).

**Verdicts (all seat runs brokered; final ticket ticket-20261222071214-482961-24004)**
- **GO, phase-0 gate:** probe.c logged `MPV_RENDER_API_OPENGL initialized on Lumen-provided
  EGL surface` (probe.log:3-4 GLES + render-API lines), rendered **3796 frames / 120.1 s**
  (:125) with IPC `hwdec-current=vaapi-copy`; standalone mpv `--gpu-context=wayland` played
  the H.264 clip the full 120 s with IPC `hwdec-current={"data":"vaapi",…,"error":"success"}`
  (58 ipc samples, 57 matching the fixed gate regex — my grep); HEVC played with
  `hwdec-current=no` — Broadwell i965 has no HEVC decode, software by design.
- **NO-GO, dmabuf-wayland comparison baseline: 0/2**, fails inside mpv VO init — root cause
  mpv-h264-dmabuf.log:224-225 (compositor advertises only `AR24/XR24(0000000000000000)`
  linear) vs :241 (`NV12(0100000000000002)` not supported by compositor and GPU combination);
  vaapi emits NV12 on INTEL X-tiled. Server side: `wire_dmabuf.cpp:170-173` hardcodes
  ARGB/XRGB8888 @ modifier 0; `lx.gfx/dmabuf_import.cppm:128-139` maps only RGB32 fourccs
  (NV12 → VK_FORMAT_UNDEFINED). Fix is render-path, owned by TODO row (cab4dd3): import NV12
  as VK_FORMAT_G8_B8R8_2PLANE_420_UNORM via VK_EXT_image_drm_format_modifier, YCbCr in the
  composite shaders, derive wire_dmabuf's table from the renderer import set; bench_ab class;
  re-gate = re-run run-probe.sh under a bench ticket, expect 2/2.
- Player path and dmabuf baseline were **split into two decisions** (0a3dbcc) so phase 0's
  question ("can a libmpv/EGL client render at all") stayed answered; next phases (player,
  video-bench-compare) unblocked on the GO path.

**Decisions (both owner-authorized via escalation, in each dir's deviation.txt)**
1. **/usr installed stack instead of a live session:** the card's "join the owner's LIVE
   session" predates the owner freeing the seat — none existed. The INSTALLED /usr/bin
   compositor/shell (owner's own, rebuilt+installed 2026-12-21, never worktree code) ran on
   the real seat inside the dimmus logind session under the bench ticket, greeter restored on
   stop (mechanics: `live-session-run.sh`).
2. **The card's reserved NO-GO fix was disproven, not implemented:** "most plausibly nothing /
   wl_drm in wire_dmabuf.cpp" — the probe shows mpv binds `zwp_linux_dmabuf_v1` **v5** +
   feedback fine (mpv-h264-dmabuf.log:192); wl_drm is NOT needed. The real gap is lx.gfx
   import capability, outside the card's scripts-only scope → TODO row instead of improvising.

**Fuckups and fixes (review noise: raised 7 / confirmed 7 / refuted 0 / preexisting 0 — all fixed)**
1. **mpv 0.42 dropped the `--hwdec=vaauto` alias** ("Unsupported hwdec: vaauto", attempt1
   NOTE.txt) — run-probe.sh probes at runtime and falls back to `--hwdec=auto` (ebe5e85);
   acceptance intent met via IPC hwdec-current, the recorded evidence.
2. **pipefail misdetected the vaauto probe:** a grep inside a `set -o pipefail` pipeline made
   the probe look failed — capture-then-grep (99fc13d).
3. **The GO gate's IPC check was born dead:** it greped a literal `hwdec-current=<no-ipc>` no
   code path ever writes, so broken IPC would still print GO (0908785) — fixed 2bd4726 to test
   the reply mpv_get actually writes (regex at run-probe.sh:173); MISS branch proven reachable.
4. **gen-clips.sh parsed `--force` after `PROBE_HOME=$1`** → bare `--force` generated clips
   into a dir literally named `--force` — flags parsed first (f160c78).
5. **`stop-wiggle` never cleared at start** → re-running start on the same RUN_DIR wiggled
   zero times (blank-after-600 s risk) — rm at start, create before the kill loop (be91919).
6. **TZ-derived evidence dir names:** run-probe.sh:27 uses `$(date +%Y-%m-%d)`, computed in a
   different-TZ environment → dirs named 2026-12-22-* while every mpv log's `--log-file=`
   references `…/2026-12-21-video-egl-probe/` (verified :15) — documented, not renamed
   (7ca2076 NOTE.txt provenance notes pin identity to run.log:1's ticket).
7. **The task record's drag-smoke/app-smoke rows say "FAIL (exit 2)"** — exit 2 is COULD NOT
   RUN (drag-smoke.sh:34) and no log or broker line exists (a pre-mkdir bail writes nothing):
   INVALID as seat evidence per lumen-seat SKILL; mislabel corrected here; non-load-bearing.
8. Self-reported: probe.c 254 lines vs the card's "~150"; HEVC clip 1080p30 (clips.txt:2),
   1080p60 was only ever specified for H.264.

**Host findings (new)**
- **Broadwell i965 (vainfo 2.4.5) hwdec = MPEG-2/H.264/VC-1 only** — no HEVC; HEVC content on
  this host is always the software-decode case (and mpv's dmabuf VO has no path for it:
  hwupload→drm_prime failed — the NV12 fix serves hwdec surfaces only).
- **Leftover-session environment trap:** with a logind session left on the machine (the
  probe's own seat work), in-process compositor tests that set no virtual_outputs open real
  KMS (card 226:1, "session 7 vt=2") — test_protocol_conformance SEGFAULTed ~86 cases in on
  every post-change capture vs completing its 245-case run with 6 failures on a virtual
  output at baseline; binary identical, diff touches no code it uses. Diagnosed environmental,
  never reproduction-confirmed; 468fb03 pins the fixtures seat-less
  ([[lumen-seatless-virtual-start]] family).
- Worktree-root `/evidence/` ctest captures are **gitignored** — disk-level provenance only;
  the seat evidence that matters is committed under scripts/video-probe/evidence/.

**Disproven theories (do not re-litigate)**
- "wl_drm needed for video clients" — no: Mesa and mpv both bind zwp_linux_dmabuf v4/v5 +
  feedback, which Lumen serves; the wire is complete.
- "phase-0 GO means dmabuf-wayland works" — it does not; zero-copy needs the NV12/YCbCr
  import work (TODO row cab4dd3).

**Why:** the unknown was never the wire (linux-dmabuf v4 already served) but the renderer's
import set — a client-side "format not supported" is a server capability statement.

**How to apply:** before any video/player work, read the TODO row (cab4dd3) and its re-gate
procedure; never assume a flag alias survives an mpv major version — probe at runtime and
record IPC property replies, not stdout claims; run seat evidence only through
`scripts/seat-lock.sh with bench <owner>` and quote run.log:1's acquired line.
Related: [[lumen-notebook-hw]], [[lumen-gate-evidence-self-capture-closeout]],
[[lumen-smoke-provenance-vt-agnostic]].

Rule proposal: date-derived evidence-dir identity has now bitten twice (same-day reuse on
resume, [[lumen-gate-evidence-self-capture-closeout]] fuckup 2; TZ-shifted name vs log paths,
fuckup 6 above) — propose a reviewer/hook check that greps run scripts for bare
`$(date +%Y-%m-%d)` evidence-dir derivations and requires an explicitly passed, TZ-independent
EVIDENCE_DIR instead.
