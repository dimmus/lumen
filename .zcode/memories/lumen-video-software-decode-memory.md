---
name: lumen-video-software-decode-memory
description: "2026-12-24 notebook: lumen-video's 106 MB private memory is ffmpeg's software-decoder frame pool (61 MB peak at av_malloc) because VA-API lost H.264 High after the mesa 26.3.3 upgrade; vd-lavc-threads=2 set before the decoder opens cuts it to 86 MB (-19%, 0 drops) and the fallback is now warned about."
summary: "lumen-video memory 2026-12-24: 106 MB private = ffmpeg software decode (VA-API lost H.264 High); vd-lavc-threads=2 → 86 MB (-19%) + a warning on the fallback"
modules: executables, scripts
topics: video, libmpv, memory, vaapi, mesa, hwdec
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-24 on the **notebook** ([[lumen-notebook-hw]]): lumen-video's memory
footprint measured on the real seat (brokered ticket, real DRM master, 3200x1800@scale 1),
clip `probe-h264-1080p60.mp4` (1920x1080 H.264 High, 60 fps), window 960x540 logical.

**What was measured**
- lumen-video: RssAnon 106 120 kB at t=0 → 111 488 kB at t=59 (VmRSS 216 MB, PSS 181 MB),
  34 threads. The bulk is there within the first second; the +5 MB over 60 s has the same
  shape plain mpv shows (+5.5 MB / 40 s) — no leak.
- The compositor does not move (idle 67 340 kB VmRSS / PSS 56 212 kB → 69 572 / 40 023 kB).
- mpv, same seat and clip: `--vo=gpu-next` 64 404 → 69 928 kB RssAnon; `--vo=null`
  85 380 → 88 572 kB.
- mpv's demuxer cache is NOT the cause: `--no-cache` and `--demuxer-max-bytes=16M` change
  nothing (86 572 / 86 720 / 86 464 kB).
- heaptrack (20 s clip): **61.21 MB peak at `av_malloc`** (libavutil, 61 755 calls) — the
  software decoder's frame pool. Then 8.13 MB (unresolved), 1.96 MB gallium, 1.62 MB
  libmpv. **No Lumen module is among the top allocators.**

**Root cause — the host lost hardware decode**
- lumen-video's stats line printed `hwdec=no`; mpv: `h264: No support for codec h264
  profile 100` + `Failed setup for format vaapi: hwaccel initialisation returned error`.
- `vainfo`: only `Mesa Gallium driver 26.3.3-arch1.1 for NV117` with VAProfileNone /
  VAEntrypointVideoProc — no decode entry point.
- The installed Intel VA driver is the legacy one (`libva-intel-driver` ships only
  `i965_drv_video.so`): forced, it fails `get chip id failed: -1 [22]` on this Gen9 iGPU.
  The Broadwell+ driver is `intel-media-driver` (installed 2026-12-24 — it still fails to
  init: `unsupported drm device by media driver: nouv`, `vaInitialize` error 18).
- `dmesg`: `i915 ... GPU HANG: ecode 8:1:8fd8ffff, in vo` + 2 context resets +
  `Fence expiration time out i915-0000:00:02.0:vo[62186]` at 18:57; nouveau
  `MMIO read of 00000000 FAULT at PRIVRING` on every VA init.
- `pacman.log`: `mesa 1:26.3.2-2 -> 1:26.3.3-1` on 2026-12-24 17:18, boot 17:27. The last
  known-good VA state is the repo's own bench evidence of 2026-12-22: lumen-video
  `hwdec active: vaapi-copy`, mpv `Using hardware decoding (vaapi)`, 90 MB vs 77 MB.
- **Disproven**: mpv's cache (above); a Lumen-side leak (heaptrack: no Lumen allocator);
  the EGL buffer size (December ran at scale 2 = 4× the buffers and still used less).

**The change**
- `executables/lumen-video/main.cpp`: `vd-lavc-threads=2` set **before** the decoder
  opens; the decode path is reported once — `hwdec active: <name>`, or a warning when
  mpv settled on software decoding.
- `executables/lumen-video/player_ui.cppm`: the one-shot decision lives here
  (`hwdec_report` / `hwdec_verdict`) so `tests/test_video_ui.cpp` drives it headlessly
  (3 new tests; 12/12 pass).
- **Why the cap is set at startup, not on the fallback**: mpv resolves
  `vd-lavc-threads` per decoder; changing it later re-initialises the decoder and the old
  pool is never given back (measured: 78 MB → 104 MB RSS, no saving). It must be set
  before the decoder opens, which is before the fallback is known.
- Thread count measured (software 1080p60, 30 s): 4 → 81 216 kB / 44.1% CPU / 0 drops;
  2 → 63 376 kB / 45.1% / 0 drops; 1 → 55 248 kB / 34.5% / **6 drops**.
- A/B on the seat, same clip and window: **106 120 → 85 592 kB RssAnon at t=0 (−19.3%)**,
  111 488 → 91 888 kB at t=59; VmRSS 216 560 → 197 228 kB; PSS 180 759 → 161 491 kB;
  34 → 31 threads; dropped frames 40 → 17.

**Update 2026-12-24 (late) — the VA decode is back: the render fd was the fix**
- The iHD driver install was never the problem: `intel-media-driver` 26.3.5-1 works and
  offers `VAProfileH264High : VAEntrypointVLD`. Nothing pointed at it. Both mpv's render
  API and libva open the **first** DRM render node they see — mpv through its
  `--vaapi-device` option (default `/dev/dri/renderD128`, *the first GPU to get that
  DRM minor*), libva through `drmGetDevices2`'s first entry. On this host that is the
  **discrete card** (nouveau, DRM index 0), whose VA driver (Mesa 26.3.3) exposes only
  `VAProfileNone`/`VAEntrypointVideoProc` → mpv's hwaccel init failed ("h264: No support
  for codec h264 profile 100") → software decode. On 2026-12-22 the *same* path worked
  because Mesa 26.3.2's nouveau VA driver still had VLD.
- The fix is one render parameter: `MPV_RENDER_PARAM_DRM_DISPLAY_V2` with `render_fd` =
  the **client's own DRM node** (`win.gpu().drm_fd()` — the compositor's device, chosen
  from the dmabuf feedback, the same GPU the EGL context runs on). mpv then builds its VA
  display on that node, the VAAPI interop works, and the frames never leave the GPU.
- Measured on the live session (1080p60, 960x540 window, 35 s): **CPU 126.0% → 12.5-13.3%**,
  **RssAnon 85 336 → 71 256-71 852 kB at t=0**, **dropped frames 455 → 5**, and
  `hwdec active: vaapi` (zero-copy). The copy mode (`--vaapi-device`, which needs no
  interop) was measured too: CPU 107.4%, memory 99 264-105 120 kB — the CPU copy pool
  costs more RAM than the capped software decode, so the interop is what matters.
- **Host-wide, still open**: standalone mpv and ffmpeg hit the same first-node problem
  (mpv's own VO only gets zero-copy `vaapi[nv12]` when the *first* render node is the
  iGPU; ffmpeg's `-init_hw_device vaapi` picks the same node). Fixing those means the
  Intel must hold DRM index 0 — the driver registration order at boot (i915 before
  nouveau), or no nouveau at all. The `intel-media-driver` package installs the modern
  iHD driver, but `libva-intel-driver` (the legacy i965 one) is still the only Intel VA
  driver in `/usr/lib/dri` unless `intel-media-driver` is installed — it is now.
- **Host state left by the diagnosis**: the discrete card's DRM nodes were renumbered by
  an unbind/rebind probe (card1/renderD128 → card0/renderD130; `/dev/dri/renderD128` is
  now a dangling minor still held by the compositor's fd). The Intel is untouched and the
  compositor is healthy; a compositor restart (or a reboot) restores the numbering.

**Why:** a player that silently loses hardware decoding costs ~20 MB of private RAM and a
lot of CPU, and nothing in the player said so; the footprint looked like a Lumen leak
because the heap lives in mpv, not in Lumen's own code.

**How to apply:** before blaming lumen-video's memory, read its `hwdec=` stats field and
`vainfo`'s profile list — with `hwdec=no` the 61 MB frame pool is the reason, and the fix
is the host's decode path, not the player. Keep `vd-lavc-threads=2` (0 drops; 1 drops
frames). Re-measure the hwdec path once the VA driver works: the two-thread cap was
measured on the *software* path only.

Related: [[lumen-video-bench-compare]] (the 2026-12-22 vaapi-copy baseline),
[[lumen-video-executable]] (the player), [[lumen-notebook-hw]].
