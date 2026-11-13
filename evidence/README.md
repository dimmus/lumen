# panel-blur-fix — seat evidence

Date: 2026-11-13, host `iritur` **notebook** (`/sys/class/drm/card0/device/driver` →
nouveau, `card1` → i915; eDP 3200×1800, logical 1600×900 @2x; hasvk hardware Vulkan —
the same seat the diagnosis dwfrun-84f301da reproduced on). Binaries: **this worktree's
tests-enabled build** (`build/test`, `LUMEN_BUILD_DIR` for every script below) — the same
build the ctest suite ran on (131/133, only the owner-tolerated {ui_gallery,
test_task_model}). Config hygiene: `~/.config/lumen/config.toml` backed up per session
(`config-BEFORE.toml`), restored byte-identical afterwards (`cmp` clean; sha256
`3c70e17e0c43ad517b91fb120fb6dae11d2cc862a63104ae8017b055470febc6` before first edit and
after final restore — see each run's `config-sha256-*` and the `restore-config.sh` output
in the console logs). Seat discipline: `seat-precheck.sh` output **captaptured per
session** (`precheck.txt` / `postcheck.txt` in each run dir; the diagnosis-gate finding —
no precheck output, no claim), one session at a time, no builds during seat runs,
compositor down after every session.

Probes: `grim -t ppm` over the session socket, analysed with the diagnosis helpers
(`ppmdiff.py`, `ppmstats.py`, `ppmnonblack.py`, `topbar.py`); every PPM is committed as a
lossless PNG byte-verified to decode to exactly its pixels (`ppm2png.py`; see
`png-verify-report.txt`). Input: `sudo python3 -I scripts/inject-input.py --keyboard
/dev/input/event3` (the notebook's keyboard node — the tool's default is the VM's).

## What was fixed

1. **The cross-connection marshal** (the crash loop): `ext_background_effect_manager_v1`
   is now bound on the **views' connection** (the `lx.wayland.client`/ui_host connection
   the panel surfaces live on, through that connection's `global_handler`), not on the raw
   connection that carries `zlm_shell_v1`. `get_background_effect` names a panel surface,
   and an object id resolves only on the connection that owns it.
2. **The live-toggle no-op**: a `[panel] blur` change now re-creates the panels
   (`rebuild_panels()`): the opaque/translucent buffer choice and the blur effect are
   picked at `panel::create`, so the panels are made again (as `rebuild_backgrounds()`
   already did for backgrounds). `panel::set_blur` (the logged no-op) is gone.

## run-blur-session — the owner's combined config at session start (acceptance 1 + 3)

`[animations] enabled=true` **and** `[panel] blur=true` at session start
(`run-blur-session.sh`; the exact edits in `config-edits.txt`). Results:

- **Zero lumen-shell restarts** (`driver.log`: no "restarting"/"exited" lines; the
  diagnosis's broken run had 5 restarts + 6 exits). No `invalid arguments` in `shell.log`,
  no `unknown object` in `compositor.log`.
- Startup probes 1–8 + settled (`startup-*.png`, `settled.png`): **startup-1/2 black
  (mean 0.00), startup-3 the panel flash (582 px), startup-4..8 and settled fully lit
  (5 760 000 px non-black)** — exactly the healthy pattern of the diagnosis's run2/run2b
  A/B (the two black frames are the compositor-first-frame → shell-first-paint gap,
  present with animations off too), against the broken run5's **all-8-black**. Panel,
  background and the foot window all visible.
- The wire path works at start: `compositor.log` shows the initial panel (surface 2)
  receiving `surface blur region … rects=1 area=51200` — the effect object was created
  and its region set, no protocol error. The blur region line appears for every blur-on
  panel and for no blur-off panel.
- This session's fullscreen probe (`blur-*-full.png`) taught us the geometry instead:
  a fullscreen window covers the panel entirely (all three probes byte-identical, whole
  screen = the uniform dark window), and a moved window is constrained to the usable area
  (`apply_grab` → `constrain_on_output(usable_area(...))`) — **no window can sit under
  the topbar; the background layer is the only content behind it.** The blur pixel
  probes below put the bright content there.

## run-blur-pixels — the topbar blurs what is behind it (acceptance 1 + 2)

`run-blur-pixels.sh`: blur=true at start, background `gradient:#ff00ff:#101010:90`
(magenta top — bright content directly under the topbar), then two live toggles.

| probe | topbar strip mean RGB (rows 0–63) | below-strip (rows 70–400) |
|---|---|---|
| `bright-on.png` (session start, blur on) | **[243.0, 21.8, 243.0]** — magenta shows through | [239.7, 2.2, 239.7] |
| `bright-off.png` (live toggle off) | **[214.2, 214.2, 214.6]** — the opaque panel | [239.7, 2.2, 239.7] |
| `bright-on-2.png` (live toggle on again) | **[243.0, 21.8, 243.0]** | [239.7, 2.2, 239.7] |

- on vs off: **180 208 px differ, bbox exactly x0–3199 y0–63** — the whole topbar strip
  and nothing else (the screen below is byte-identical).
- on vs on-2: **0 px differ** — toggling back reproduces the blurred look exactly.
- The opaque [214.2, 214.2, 214.6] matches the diagnosis run3's opaque-panel measurement
  (214.6) — the off state is the same panel as before the feature.
- No shell restart across both toggles; `shell.log` has 3 "panel requested" lines
  (initial + both toggles) and the compositor layer log shows the panels destroyed and
  re-created per toggle (surfaces 2 → 8 → 9), with blur regions on 2 and 9 and none on 8.

## run-blur-stripes — the blur is a convolution, not just translucency

The hasvk blur pipeline was never reached before (the shell died first); a smooth
gradient cannot distinguish blur from plain alpha. `run-blur-stripes.sh` puts an 8-px
black/white striped background (`stripes.png`, made by `make-stripes.py`) behind the
topbar and measures contrast inside the strip:

| region (glyph-free span x700–2828) | mean | std |
|---|---|---|
| below the strip (row 100, both probes) | 127.5 | **127.5** (sharp square-wave stripes) |
| topbar, blur on (`stripes-on.png`) | 188.0 | **0.00** — stripes smeared flat |
| topbar, blur off (`stripes-off.png`) | 220.0 | **0.00** — opaque panel, no stripes |

Plain 0.72-alpha translucency would keep std ≈ 35.7 inside the strip; measured 0.00 —
**the blur convolves the stripes away while they stay razor-sharp everywhere else on
screen.** The hasvk blur pipeline works on this seat (first time it was ever reached; no
`backdrop blur pipeline creation failed` in any log).

## smokes — acceptance 5

- `drag-smoke.log` (+ `drag-smoke-logs/`): **VERDICT: PASS** (warnings: g latency —
  window-move p95 46.4 ms, the known host present-stall family; scenarios a–j all PASS,
  0 errors+warnings in the compositor log, clean exit).
- `app-smoke.log` + `app-smoke-rerun.log`: **144 and 145 PASS rows — inside the notebook
  envelope (≥140)**, against a **baseline of main** run the same way (tests-enabled build
  of b8d9277, same seat, same injection): `app-smoke-baseline.log`, **138 PASS**. Row-by-row:
  - **31 rows fail in both runs of this build, 28 of them in all three runs** (the gap
    is Z1/Z6/Z7 below, which never ran in the baseline) — the documented host noise:
    VM-geometry rows (B6, D1, D6, H1, S1, R1, R4…) and the "no screenshot"
    pixel-evidence family (S2, T4, L2, L3, Y1…). T7 — app-smoke's own
    ext-background-effect row — **passed its
    blur assertions** (caps=1, region applied, `surface blur region … rects=1 area=38400`)
    and starved only on "no screenshot".
  - **N8** (idle shell ≤2 context switches/10 s) measured 3 in the first run — over the
    line — and **PASSes on the rerun** (the skill's one-rerun flake rule; the diff adds
    no recurring shell work — the bind and its capabilities event are one-shot at
    connect, and the smoke's config has blur=false).
  - **Z1/Z6/Z7** (portal screenshot pixel-identity) fail in both runs of this build;
    the baseline's Z group aborted wholesale instead ("FAIL Z portals", the rows never
    ran) — the known environmental portal-stack family either way
    (lumen-app-smoke-known-noise), with no baseline evidence those rows pass today.
  - **E/R5** failed only in the baseline (the documented PSI "critical pressure" WARN
    family) and pass with this change both times. That side of the delta is partly
    environmental: the baseline was measured hot — its own precheck
    (`precheck-app-baseline.txt`) records loadavg **4.12**/2.30/1.06 on this 2-core
    host (the baseline build still finishing), where both change runs' prechecks are
    quiet (0.66/0.27/0.25, 0.19/0.35/0.58) — and the PSI family is exactly what
    elevated load feeds.
  Net: **no degradation** — resting on the change runs clearing the ≥140 envelope in
  both runs and on the 28 rows failing identically in all three, not on the +6/+7 PASS
  margin over that hot baseline; every row difference sits inside the noise families
  that swing both directions.

## Files

- `run-blur-session/`, `run-blur-pixels/`, `run-blur-stripes/` — per-session: precheck,
  driver/compositor/shell/client logs, probes (PNG), config backups + edits, inject logs,
  postcheck.
- `smokes/` — drag-smoke and app-smoke logs (+ baseline), prechecks per run.
- Helpers: `seat-precheck.sh`, `startup` probe logic inline in the run scripts,
  `ppm2png.py`/`ppmdiff.py`/`ppmstats.py`/`ppmnonblack.py`/`topbar.py`,
  `verify-png.sh` (report: `png-verify-report.txt`), `make-stripes.py`,
  `restore-config.sh`.
