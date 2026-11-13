# raise-the-bar-repro-diagnose — seat reproduction + root-cause diagnosis

Date: 2026-11-13, host `iritur` **notebook** (verified: `/sys/class/drm/card0/device/driver`
→ nouveau, `card1` → i915; eDP 3200×1800@2x, logical 1600×900), main checkout
`/home/dimmus/lumen` at **HEAD 0394e7c**, release build rebuilt to HEAD this session
(`cmake --build --preset release`, exit 0, 520 ninja steps, `lumen-compositor` linked
18:58). Every session ran via `./scripts/run-desktop.sh --join-seat-session` with
`LUMEN_LOG=debug` and compositor+shell stdout/stderr redirected to this directory by the
script. Config sha256 before first edit: `3c70e17e0c43ad517b91fb120fb6dae11d2cc862a63104ae8017b055470febc6`
(backed up to `/tmp/lumen-config-ORIGINAL-backup.toml`), restored byte-identical at the end
(`cmp` clean, sha256 re-verified — see `config-sha256-FINAL.txt`).

Probes: `grim -t ppm` through ext-image-copy-capture (per app-smoke Y-tests), analysed with
`ppmdiff.py` (per-pixel |a−b|>8 stats), `ppmstats.py` (brightness), `ppmnonblack.py` (where
content is). The PPMs themselves are not committed: every probe is committed as a lossless
PNG (`ppm2png.py`), byte-verified to decode to exactly its PPM's pixels (`verify-png.sh` →
`png-verify-report.txt`); file references in this report are to the committed `.png` files.
Input: `sudo python3 -I scripts/inject-input.py --keyboard /dev/input/event3
--pointer /dev/input/event16 --output 3200x1800` (notebook nodes per build-run skill; the
tool's default `--keyboard event1` is the VM's and hits the Power Button here — every
injection in this session passed event3 explicitly). Seat discipline: `seat-precheck.sh`
before every session (no compositor, no smoke, loadavg, DRM holders), one session at a time,
no builds during seat runs. The precheck's per-session output was not captured — only the
script is committed, nothing under `evidence/` holds its output — so those specific checks
rest on this note alone and are not artifact-backed (the one-session-at-a-time structure is:
the per-run launch scripts and each run's `driver.log`).

---

## Acceptance status (task card)

Item 1 — "all three user symptoms reproduced on main" — is **partially delivered: 2 of 3**.
Symptom 3 reproduced in both variants (3a live toggle, 3b session start); symptom 2
reproduced (run5-both-start, the owner's combined config, via the 3b crash-loop). Symptom 1
did **not** reproduce in any probed state: reported as not reproduced with the evidence in
its section below, not claimed as met.

## Symptom 3 — `[panel] blur=true`: no blur, ever. REPRODUCED (both variants) + root cause

### 3a. Live toggle (run3-blur-live)

Session up with the user's config (blur=false), topbar probe, then `sed` flip
`blur = false → true` in `~/.config/lumen/config.toml` (config watch + 100 ms debounce,
compositor_impl.cpp:4347-4360 → generation 2).

Evidence:
- shell.log: `[WARN] shell.panel: panel blur changed after create: it applies to the next panel`
  (panel.cppm:1962) — the exact seeded line. The live panel is NOT re-created.
- Pixel probes `blur-off-before.png` vs `blur-on-after.png`: 171/5 760 000 px differ = the
  topbar clock only (bbox x3047-3061 y21-41). Topbar mean RGB 214.6 → 214.6 (opaque
  one-light panel, unchanged).
- Absent: `panel.blur: the compositor offers no blur here` (lx.shell.cppm:1155 — the
  capability IS offered), `backdrop blur pipeline creation failed` (vk_renderer.cppm:3914),
  debug `surface blur region` (wire_surface.cpp:1618) — no effect object was ever created.

**Conclusion (seeded hypothesis (a) CONFIRMED for the live path):** a live `[panel] blur`
change is a logged no-op. `shell_app::apply_config` only flips `panel_blur_` and calls
`update_panel_blur()` (lx.shell.cppm:2995-2999 → :527-531), which calls each existing
panel's `set_blur()` (panel.cppm:1955-1963) — and since the surface already exists it just
warns: the opaque/translucent buffer choice (`so.opaque = !blur`, panel.cppm:1979-1981) is
made once at `panel::create` and panels are only created per output (lx.shell.cppm:2469-2471,
1498-1499). No path re-creates a panel on config change.

### 3b. Session start with blur=true (run4-blur-start): the shell crash-loops

`[panel] blur=true` (animations off) at session start → **lumen-shell exits(1) on a protocol
error every start**; run-desktop restarts it 5× then gives up. The desktop ends with NO
panel and NO background (settled probe: topbar mean 0.0, screen 25.8 % non-black = only the
foot window over black).

Evidence (six identical cycles in shell.log / compositor.log):
- shell.log: `wl_display#1: error 1: invalid arguments for ext_background_effect_manager_v1#20.get_background_effect`
  ×6, `[run-desktop] lumen-shell exited (1); restarting it` ×5, `keeps failing; not restarted again`.
- compositor.log: `unknown object (34), message get_background_effect(no)` ×6 followed by
  `error in client communication (pid …)` — libwayland-server could not resolve the wl_surface
  argument of `get_background_effect` on that client connection.
- Absent: `backdrop blur pipeline creation failed`, `surface blur region` — the compositor
  never created an effect object, so the hasvk blur pipeline (vk_renderer.cppm:3884-3921)
  was never even attempted.

**Root cause (a cause none of the seeded hypotheses names — the evidence shows it):**
`panel::create` marshals a **cross-connection object id**. The ext_background_effect_manager_v1
is bound on the shell's *raw* connection (`wl_registry_bind(reg, …)` in the registry handler,
lx.shell.cppm:1145-1148, registry from `wl_display_get_registry(d)` at :2433-2435 — the
connection that carries zlm_shell_v1), while the panel's wl_surface belongs to the separate
lx.wayland.client/ui_host connection (panel.cppm:2011-2013:
`ext_background_effect_manager_v1_get_background_effect(g_.background_effect,
surface_.wl().native())`). The request goes out on the raw connection carrying the surface's
numeric id *from the other connection* (id 34 here), which does not exist there →
libwayland-server posts `invalid arguments` (unknown object 34) → the raw connection is
killed → the shell dies. Same happens on shell restart and (by inspection) on any later
per-output panel creation with blur enabled.

Seeded-hypothesis verdicts:
- (a) panels never re-created on config change — TRUE and governs the live toggle (3a);
- (b) capabilities-vs-create ordering — REFUTED: `blur_offered_` was true and
  `panel_blur_manager()` non-null at create time (the create reached the get_background_effect
  call at panel.cppm:2008-2021);
- (c) hasvk lazy-pipeline failure (vk_renderer.cppm:3837/3914) — REFUTED for this symptom:
  the failure never got a chance to fire; no blur frame ever began.
- The capability advertised at bind (compositor_impl.cpp:3401-3403 → wire_background_effect.cpp:99-112)
  is `supports_blur() = ready() && !blur_failed_` (vk_renderer.cppm:3815-3821), true before
  the lazy pipeline is built — harmless today only because the client dies first.

## Symptom 2 — session start with `[animations] enabled=true`: black screen + flickering buttons

### What reproduces (run5-both-start) — the user's exact broken state

With `[animations] enabled=true` **and** `[panel] blur=true` at session start (the owner's
combined config per the plan): startup probes 1-8 are **all black** (mean 0.00; probe 3 has
0.016 % non-black = a panel flash from a shell restart), settled screen = the foot window
alone on black (mean 12.71, 25.8 % non-black, topbar 0.0). The panel (and its buttons)
flashes on/off with each of the 5 shell restarts — "flickering buttons" — before the shell
gives up entirely. This is the blur crash-loop of symptom 3b; animations are bystanders.

### What animations alone do at session start (run2-anim-start vs run2b-anim-off-start A/B)

Identical probe protocol with only `[animations] enabled=true`: startup-1/2 fully black
(mean 0.00), startup-3 a panel-only frame (204 800 px = exactly the topbar strip, rest
black), startup-4+ full content (mean 68.4); the foot window then fades in over ~0.3 s
(probes 11-14: 68.40 → 68.11 → 65.63 → 63.90; compositor.log frames 3913-3919 show the open
animation compositing at output rate, damage shrinking 1 501 760 → 1 400 036 px).
**A/B with the user's exact config (animations off, run2b): the SAME two black frames**
(startup-1/2 mean 0.00), content from startup-3 (68.45) — the ~0.3 s black transient is the
compositor-first-frame → shell-first-paint gap, identical with and without animations.

Seeded-hypothesis verdicts (all three REFUTED as the cause of a persistent black state on
this seat):
- present-clock sampling of the predicted next vblank (compositor_impl.cpp:10460-10469):
  the sampled `present` advanced every tick here — the open animation progressed at ~60 fps
  to settlement (run2 log) and every other motion settled;
- opacity stuck near 0 while `active()` keeps the frame clock running (window_animation.cppm:118,
  window_animation.cpp:188-189 `launch(-1.0, 0.0)`): never observed — windows opened, faded
  and settled in run1b/run2; open+close round-trips leave the screen byte-clean;
- ghost hold/defer_retire interplay (compositor_impl.cpp:4666-4673, wire_buffer.cpp:66-95):
  close-ghost animations ran and retired cleanly (`close-settled` == `base-1` modulo the
  clock, 171 px).

**Conclusion:** the severe black-screen/flickering-buttons state at session start is the
shell crash-loop caused by the blur cross-connection marshal (symptom 3b). With blur off,
animations-enabled startup is visually indistinguishable from animations-off apart from the
window fade-in. The persistent-black animation mechanisms remain unproven on this seat —
they did not manifest in any run of this session.

## Symptom 1 — live-enable of `[animations] enabled=true`: "visible screen damage"

Live-enables probed before/during/after (each covering the `config: generation N` line at
compositor_impl.cpp:4695-4699 and everything after it in the redirected log), in three
window states:

1. two tiled windows at their tiles (master-stack): 0 px change at the toggle (only the
   clock, 153-171 px, in later shots); compositor.log after the generation line shows only
   `composite=… area=204800` frames (the panel-clock/cursor region) — no full-screen or
   window damage;
2. a tiled window resized off its tile via Super+right-drag: same — no reflow, no damage,
   no `tile`/`configure` lines after the generation;
3. a tiled workspace with the second window dragged and re-tiled: same at rest.

Reload accounting — the committed run1/run1b compositor logs hold eight `config:
generation` lines (run1 lines 45/339/418/793; run1b lines 45/225/884/1706): two
session-start loads (generation 1) and six reloads. Three reloads are the log-verified
live-enable windows probed above: run1 generation 2 (state 1) and generation 4 (state 2),
and run1b generation 2 (the pre-motion enable — only `area=204800` composites follow it
until the open motion's window appears). The other three:

- run1 generation 3 (line 418): only panel/cursor composites until the state-2
  Super+right-drag setup begins (grab at line 431) — not a probe window;
- run1b generation 3 (line 884): one full-frame re-commit (`area=5712000`, frame 481), then
  cursor-only until the window-2 move-drag (grab at line 896) and its animated settle; the
  two at-rest captures that close the suite follow at frame 661 — state 3's observation
  window;
- run1b generation 4 (line 1706): after the last probe; only a panel composite and the
  session teardown (foot unmap, final re-tile) follow — not a probe window.

The compositor logs no per-key diff for a reload, so an edit's content is identifiable only
from what follows it; where nothing does (run1 generation 3, run1b generation 4) the log
cannot say which key changed. An earlier revision of this section said "four live-enables":
the committed logs verify the three windows above. run1's directory holds two driver
sessions (`driver.log`, 300 s; `driver2.log`, 600 s) and `run-desktop.sh` truncates the
compositor/shell/client logs at each session start, so the committed logs are the second
session's; only the first session's `probe-before-*` shots survive (the committed log's 21
capture clients account exactly for the other 21 probe files). If a fourth enable was
probed in that first session, its log window does not exist.

Post-enable motions (animations now on) all ran and settled **byte-clean** (round-trips
return to the pre-motion frame modulo the clock):
- open (new terminal): frames mid-animation differ exactly over the affected tiles; after
  settle correct layout;
- close (ghost fade): `close-settled` vs `base-1` = 171 px (clock only) — no stale pixels;
- workspace slide out/in (`ws-roundtrip` vs `ws-base`): **0 px** differ;
- tile reflow (Super+minus): animated, settled layout correct.

Seeded-hypothesis verdicts:
- `set_tiling_config` unconditionally sets `tiling_dirty_` and flushes on every cfg_windows
  change (window_manager.cppm:5939-5948; animations ride cfg_windows — config_apply.cpp:71-77):
  TRUE as code reading, but the flush moves nothing: `aim_tile` early-returns for
  maximized/fullscreen and in-flight grabs (window_manager.cppm:6016-6024) and skips the
  move when geometry already matches (6041-6056); renderer damage after each probed toggle
  generation stays at the ~200k-px panel region (the one exception, run1b generation 3's
  single full-frame re-commit, is in the reload accounting above). Toggle-time screen
  damage did NOT reproduce in any of the three states.
- first-pose damage ordering in `window_animator::tick` (window_animation.cpp:398-411):
  no artifact in any captured motion (all round-trips byte-clean).

**Conclusion:** the live-enable itself was visually clean in every state probed, and
animations engaged correctly afterwards on this seat. The user's "screen damage" was not
reproduced as a toggle-time event; given the owner's config also had blur=true (symptom 3),
the most plausible reading of their report is damage observed on the degraded
(blur-crash-looped) desktop, or a state not covered here — reported as not reproduced, with
the above evidence.

## Evidence index

- `run1-anim-live/` — toggle states 1-2, generations 1-4 (compositor.log lines 45/339/418/793), probes `probe-*`, `tiled-*`, `toggle-*`, `float-*`. Two driver sessions here (`driver.log` 300 s, `driver2.log` 600 s); the launch truncates compositor/shell/client logs per session start, so the committed logs are the second session's and `probe-before-*` are the first session's only survivors.
- `run1b-anim-motion/` — motion suite: `base-*`, `open-*`, `close-*`, `ws-*`, `snap-*`, `ratio-*`; generations 1-4 (compositor.log lines 45/225/884/1706).
- `run2-anim-start/` — startup-with-animations probes 1-14 (2 black, 1 panel-only, fade-in tail), logs.
- `run2b-anim-off-start/` — A/B: same probes, animations off.
- `run3-blur-live/` — live blur toggle: `blur-off-before`, `blur-on-during-*`, `blur-on-after`; shell warn line.
- `run4-blur-start/` — blur at start: shell protocol-error crash loop (6×), compositor `unknown object (34)` (6×), `settled.png` (black topbar).
- `run5-both-start/` — animations+blur at start: probes 1-8 black, `settled.png` (window on black), crash-loop logs.
- Helpers: `ppmdiff.py`, `ppmstats.py`, `ppmnonblack.py`, `ppm2png.py`, `verify-png.sh` (report: `png-verify-report.txt`), `seat-precheck.sh`, `startup-probe.sh`, `run2-launch.sh` … `run5-launch.sh`.
