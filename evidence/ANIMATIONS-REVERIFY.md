# animations-post-blur-verify — window animations re-verified on the seat with the blur fix in

Date: 2026-11-14 (02:20–03:37), host `iritur` **notebook** (verified per session
prechecks: `/sys/class/drm/card0/device/driver` → nouveau, `card1` → i915; eDP 3200×1800@2x,
logical 1600×900; hasvk hardware Vulkan — the seat the diagnosis reproduced on).

Binaries, two builds:

- **the fixed (chained) tree** — this worktree (`zcode/task/animations-post-blur-verify`,
  source-identical to `zcode/task/panel-blur-fix` HEAD cd6a576 + evidence-only commits),
  its tests-enabled `build/test`; every session except B5.
- **the pre-fix tree** — `/home/dimmus/lumen` (main) at fc92d14 = 0394e7c + memory-only
  commits, its diagnosis-era `build/release` (linked 2026-11-13 18:57/18:58; `ninja -n`
  shows no compile pending); session B5 only.

Config hygiene (every session): `~/.config/lumen/config.toml` backed up per session
(`config-BEFORE.toml`), restored byte-identical afterwards (`cmp` clean; sha256
`3c70e17e0c43ad517b91fb120fb6dae11d2cc862a63104ae8017b055470febc6` before the first edit
and after every restore — see each run's `config-sha256-*`). Seat discipline:
`seat-precheck.sh` output **captaptured per session** (`precheck.txt`/`postcheck.txt` in
every run dir), one untruncated driver session per directory, one session at a time, no
builds during seat runs, compositor confirmed down after every session.

Probes: `grim -t ppm` over the session socket via the Screenshot portal, analysed with the
diagnosis helpers (`ppmdiff.py` per-pixel |a−b|>8, `ppmnonblack.py`, `topbar.py`); every
probe is committed as a lossless PNG converted from its PPM (`ppm2png.py`; the raw PPMs
are not committed). The per-file conversion audit trail is only partially committed:
`run-anim-live2/png-convert.log` covers 5 of that session's 55 PNGs and is the only
conversion log from these sessions (the inherited `png-verify-report.txt` — 17 OK, 0
FAILED — covers only the panel-blur-fix `run-blur-*` probes); no conversion log was
committed for the remaining 139 session PNGs. Input:
`sudo python3 -I scripts/inject-input.py --keyboard
/dev/input/event3 --pointer /dev/input/event16 --output 3200x1800` (the notebook keyboard +
the held-open uinput ABS mouse). Driving between launch and teardown went through the
committed `anim2-ctl.sh` (shot / flip / key / park), so every probe and toggle of the record
is a reproducible command; `toggles.txt` in each run dir holds the wall-clock bracket
[flip, seen] of every `config: generation` line (the generation line lands inside it).

## Acceptance status

1. **Live-enable probed in the four uncovered states — PASS (no toggle-time damage).**
   Session `run-anim-live2`, 13 config generations all accounted for (1 = session start;
   2 = anim-on of the aborted first state-1 attempt — fired by a shell mistake before any
   probe could run, so it is evidence only via its log window; 3/5/7/10/12 = the anim-off
   re-arms between states; 4, 6, 8, 11+13, 9 = the probed toggles below; `toggles.txt`
   holds one line per toggle — gens 2–13, each exactly once — matching the 12 post-start
   `config: generation` lines in `compositor.log`).

   | state | gen | pixel result | log after the generation line |
   |---|---|---|---|
   | fullscreened window (Super+F; panel covered, so no clock — an exact-zero floor) | 4 | **0 px** on every before/during/after probe (fs-*) | one `area=204800` panel composite only |
   | 5 windows across 2 workspaces (3 on ws1 viewed after, 2 on ws2 viewed at the toggle) | 6 | **0 px** on the active workspace (multi-*); ws1 afterwards byte-identical below the panel (rows 64+ = 0 px; its 14759-px diff is panel clock/titles only) | toggle window = one `area=204800` composite; the large-area burst that follows starts at the logged `workspace activate … source=binding` (the Super+1 slide), not at the toggle |
   | mid-drag (enable lands while a Super+left-drag is in flight) | 8 | settled geometry **byte-identical to an animations-off control drag** of the same path (drag-settled vs drag-ctl-settled = 212 px, bbox x3047-3061 y21-41 — the panel clock only) | **zero** `configure id=`/tile-flush lines between the generation line and `grab end` — the drag's own region composites only |
   | the combined blur+animations desktop (blur flipped on live first: panel rebuilt, `surface blur region rects=1 area=51200`) | 11, then sequentially ordered 13 | all bracketing shots **0 px** (combined*/combined2-*), settled after-shots byte-identical | composites only in the panel strip (204800) and the bell block (8000–16992); zero desktop damage |

2. **Startup with the combined config on the FIXED tree — PASS; motions settle byte-clean
   except the close fade, which reproduces a defect (item 3).** Session `run-anim-start2`
   (`[animations] enabled=true` + `[panel] blur=true` at start — the diagnosis run5
   conditions): startup-1/2 black (the compositor-first-frame → shell-first-paint gap,
   identical with animations off per the diagnosis run2/run2b A/B), startup-3..8 and
   settled **fully lit** (5 760 000 px non-black), **zero** lumen-shell restarts, zero
   protocol errors, the panel blur region set at start. No black screen, no flickering
   buttons (run5's broken pattern was 8/8 black + 5 restarts). Motions with animations on:
   - open fade: base-1 == base-2 (0 px), open-during-1 mid-fade (310 120 px, meandiff 70.2)
     rising to the settled two-window desktop;
   - workspace slide (session B2): ws-roundtrip == ws-roundtrip-2 == ws-base — **0 px**;
   - tile reflow (B2): Super+T → Super+minus → Super+equal → Super+T returns the desktop
     **modulo the clock only** (190 px, bbox x3047-3061 y21-41 — the same signature as the
     diagnosis run1b's 171 px); the tiling pass itself moves 70 % of the screen;
   - **close fade: REPRODUCTION — see item 3.**

3. **Recorded verdict on symptom 1.** The toggle-time "visible screen damage" of the
   live-enable is **confirmed non-reproducible with the crash loop gone** — in the three
   diagnosis states and the four states probed here (seven total, including fullscreen,
   multi-workspace, mid-drag and the combined-blur desktop), every probe series bracketing
   a `config: generation` line is pixel-clean and the compositor log shows no damage beyond
   the panel region. This supports the blur attribution for the owner's *severe* symptoms
   (black screen, flickering buttons = the shell crash loop; startup now clean). **But the
   re-verification surfaced a different, real "visible screen damage" that was never probed
   before and is almost certainly what the owner saw after enabling animations: closing a
   window on a FLOATING workspace with animations enabled leaves the closed window drawn on
   screen indefinitely** (frozen close ghost at full visibility). It is **pre-existing on
   main and NOT caused by the blur fix** — the same protocol on main's pre-fix build leaves
   the *identical* stale frame (byte-equal diff signature). Full characterization below.
   **Reported as a finding for a follow-up task; not fixed here.**

4. **Branch source-clean; drag-smoke PASS.** `git log` on this branch: source identical to
   panel-blur-fix HEAD (cd6a576); every later commit touches `evidence/` only.
   `smokes/drag-smoke-anim.log` (+ `drag-smoke-logs-anim/`): **VERDICT: PASS** (exit 0;
   scenarios a–j all PASS; one WARN g latency — window-move p95 48.3 ms, the known host
   present-stall family; 0 errors+warnings in the compositor log, clean exit), run with
   this worktree's build/test on the notebook nodes (`LUMEN_SMOKE_SCALE=1`), precheck and
   postcheck captured.

## The floating close-ghost freeze (the finding)

Protocol: open a terminal with Super+Return (shell-spawned foot), Alt+F4 it, probe.
Sessions B (fixed tree, blur on), B2 (fixed, blur on then live blur-off), B3 (fixed, blur
never on), B4 (fixed, blur off, tiled vs floating in one session), B5 (pre-fix main build).

- **The stale frame**: after the correct WM teardown (`unmap id=N reason=null-buffer`,
  `decoration destroy id=N`, focus moves back, panel entries shrink — all logged, no shell
  restart), the settled screen still draws the closed window: its titlebar (title text
  "dimmus@iritur: ~", a 224-px glyph span measured in the pixels), its content edges and
  its *focused* border, at its exact geometry, solid (not blended), **byte-identical
  between probes 1 s apart, unchanged 8–10 s later, stable**. B: close-settled vs base =
  248 281 px; B3: 248 139 px at bbox x966-2361 y464-1527; B2: 134 220 px (same structure;
  the base there already carried the previous phantom) and it **survives a workspace
  round-trip, mutating** (97 304 px of the phantom region changed across the ws out/in).
- **The animation freezes mid-fade**: the compositor log shows 3–4 large-area composite
  frames (~1.7–2.2 M px) then a single ~410 k-px frame, then the frame clock goes idle with
  only panel/clock composites — the ghost never ramps to invisible.
- **Condition matrix** (all seats/probes committed):

  | tree | blur | animations | layout | close result |
  |---|---|---|---|---|
  | fixed (this) | on | on | floating | STALE — B 248 281 px, B2 134 220 px |
  | fixed (this) | off (live flip) | on | floating | STALE — B2 bluroff 97 128 px |
  | fixed (this) | off from start | on | floating | STALE — B3 248 139 px; B4 109 402 px (two windows remain) |
  | fixed (this) | off | on | **tiled** | **CLEAN** — B4 tiled-close-settled == tiled-close-late == base, 0 px |
  | **pre-fix (main 0394e7c)** | off | on | floating | **STALE** — B5 248 139 px, the *identical* count/bbox/meandiff as B3 |
  | pre-fix (main) | off | **off** | floating | **CLEAN** — B5 animoff; the close even clears an earlier phantom |

- **Why the diagnosis missed it**: the diagnosis run1b's clean close (base-1 vs
  close-settled = 171 px, re-verified here against its committed PNGs) was taken on a
  **tiled** workspace — its log shows the surviving window's re-tile (`tile id=2 … h=814`)
  starting immediately after the unmap, so the concurrent re-tile animation carried the
  frames while the ghost faded. On a floating workspace (the default layout) nothing else
  animates and the ghost's own fade stalls. B4 proves the split on the fixed tree: tiled
  clean, floating stale, same session.
- **Not a regression from the chain** (the no-degradation gate): the pre-fix main build
  shows the byte-identical stale frame, so the panel-blur-fix commits did not introduce
  it. The chain's own paths (startup, live toggles, blur, drag-smoke) are all clean here.
- Suggested follow-up entry point: the close-ghost animation's retire/active accounting
  when no other animation shares the frame clock — the diagnosis's seeded hypotheses
  already name the area (`window_animation.cppm` `active()` / launch(-1.0, 0.0);
  `compositor_impl.cpp` ghost hold/defer_retire; wire_buffer retire). Not investigated
  further here — this task verifies, it does not fix.

## The DND-bell probe artifact (session A, documented so it is not mistaken for damage)

Some rapid `grim` series caught a ~3.4 k-px change at x2775-3121 y17-46 (combined-during-2/3,
combined2-during-2/4): the panel bell switching to its DND state and re-laying out — every
screenshot capture logs `shell.bridge: screen capture active` → `shell.notify: do not
disturb on (screen captured)` → `layout bell x=1516` (vs `x=1536` plain), and back at
capture end. All 12 `bell x=1516` layouts in session A's shell.log follow a
`do not disturb on` line — the DND layout never appears spontaneously; the changed pixels
are exactly that clock/bell block shifting. It is probe-induced, panel-internal, unrelated
to any config toggle (13 rapid control shots without a config change show 0 px — the race
needs the post-generation full re-layout to be catchable), and the settled after-shots are
byte-identical.

## Warnings across the sessions

No `compositor.memory` pressure warnings in any session. Session B logged 3 compositor
WARNs: 2× `no primitive renderer on this path: dropped=26 (solid square quads are drawn as
blits)` and one `tick_ui over budget in recent frames (1 of 600, worst 4489 us)` — single
frame, startup-heavy moment, no recurrence. Driver summaries: every session
`compositor exit=0` (B ended by its `-t 900` time limit mid-suite — the reason B2 exists;
the rest ended by the injected Ctrl+Alt+Backspace logout).

## File index

- `ANIMATIONS-REVERIFY.md` — this report.
- `anim2-ctl.sh` — the committed session-driver helpers (shot/flip/key/park).
- `run-anim-live2*/` — session A: launch/finish scripts, precheck/postcheck, driver/
  compositor/shell/client logs (untruncated), toggles.txt, probe-times.txt, all probes as
  PNGs, config backups + sha256 records, inject logs.
- `run-anim-start2*/` — session B: startup-1..8 + settled, base/open/close series, the
  first close-fade reproduction; postcheck notes the time-limit ending.
- `run-anim-b2/` — ws-slide + reflow round-trips, close repro + persistence + ws-switch
  mutation, live blur-off A/B (teardown artifacts moved here from run-anim-start2/ —
  `teardown-note.txt`).
- `run-anim-b3-bluroff/` — blur-never-on control (fresh session).
- `run-anim-b4/` — tiled (clean) vs floating (stale) close in one session.
- `run-anim-b5-prefix/` — the pre-fix main-build A/B + the animations-off control.
- `smokes/drag-smoke-anim.log` + `drag-smoke-logs-anim/` — acceptance 4.
- Helpers reused from the panel-blur-fix evidence: `seat-precheck.sh`, `ppmdiff.py`,
  `ppmnonblack.py`, `ppmstats.py`, `ppm2png.py`, `topbar.py`.
