# close-ghost-fix — evidence

Host: `iritur` **notebook** (i915 card0 + nouveau card1 per each run's `precheck.txt`;
eDP 3200×1800@2x, logical 1600×900, hasvk Vulkan). Two seat sessions on the worktree's
tests-enabled `build/test` (fix commit f1391e2 for V2; its temporarily instrumented
predecessor for the B1 diagnosis). Config hygiene per session: `config-BEFORE.toml`
backed up, `[animations] enabled=true` sed'd in (V2 also sed'd back off for the control),
restored byte-identical (`cmp` clean; sha256 `3c70e17e…febc6` before the first edit and
after every restore). One session at a time, no builds during seat runs, compositor
confirmed down after (`postcheck.txt`). Probes: `grim -t ppm` over `WAYLAND_DISPLAY=
lumen-0`, analysed with `ppmdiff.py` (per-pixel |a−b|>8), committed as lossless PNGs
(raw PPMs not kept). Input: `inject-input.py` with keyboard `/dev/input/event3` and the
held-open uinput ABS mouse (this session's node: `/dev/input/event18`), driving through
`ghost-ctl.sh`.

## run-ghost-b1 — instrumented reproduction (the mechanism)

The pre-fix tree with temporary `GHOSTDBG` debug lines in `window_animation.cpp`
(reverted before the fix commit; the lines are what this session exists to collect).
B3 protocol: animations on, one floating foot, close with Alt+F4.

- Screen froze at the close: `close-during-1` vs `close-during-2` and `close-settled`
  vs `close-late` both **changed=0**; `base-1` vs `close-settled` only **21 836 px** —
  the window image still on screen.
- `compositor.log`: the null-buffer commit logs `surface geometry … size=0x0`, then
  `GHOSTDBG close id=1 frame=451,200,2x38` — **the ghost's rest is a collapsed 2×38
  sliver** (the window's real frame was 451,200,698×531). The fade then ticks 16 frames
  at ~450 px composites (the sliver) while the ghost's copied nodes draw the window at
  full size at an identity pose, and the frame clock idles at settle: the window's area
  is never damaged again. Render sequence: 3 big composites (unmap teardown) then
  `area=444–468` per frame — the seat signature from the diagnosis.

## run-ghost-v2 — the fix verified (B3 protocol + controls)

Same protocol on the fixed tree (f1391e2):

| check | probes | result |
|---|---|---|
| floating close settles byte-clean, stable 10+ s | `close-settled` vs `close-late` (10 s apart) | **changed=0** |
| no frozen window image | `base-1` vs `close-settled` | **1 506 809 px** changed — the whole window area repainted to the desktop (B1, unfixed: 21 836 px) |
| the fade ran | `compositor.log` render frames 79–96 | **18 consecutive full-window composites** (1.21–1.52 M px, shrinking with the 0.9 scale), then the settle frame and quiet — vs B1's 3 big + ~450 px slivers |
| tiled close stays clean (B4 control) | `tiled-close-settled` vs `tiled-close-late` | **changed=0** (workspace `master-stack` per the `layout … source=binding` line; two foot windows tiled 865×814 + 707×814) |
| animations-off floating close stays clean | `animoff-close-settled` vs `animoff-close-late` | **134 px, bbox x3047-3060 y21-41 — the panel clock only**; window gone from the area (`animoff-base-1` vs settled: 380 924 px) |

`close-during-1` vs `close-during-2`: 0 px — both portal captures landed after the
~270 ms fade (grim's round trip is ~1 s); the fade's advance on the seat is the log
row above and the unit test.

## smokes

- `smokes/drag-smoke.log`: **VERDICT: PASS** (notebook env: `LUMEN_INJECT_POINTER`/
  `RELATIVE`=event18, `KEYBOARD`=event3, `LUMEN_SMOKE_SCALE=1`).
- `smokes/app-smoke.log`: exit 1 with **145 PASS** rows (notebook envelope ≥140). The
  12 FAIL rows are the documented environmental families (portal screenshots, rows
  embedding the VM's geometry); row-by-row against the prior same-host gate log
  (`animations-post-blur-verify/evidence/smokes/app-smoke.log`, source-identical to
  main): **identical FAIL set except N8 (passed this time) and N6's run-varying
  activation token/pid** — no new failures, one fewer.

## suite

Tests-enabled ctest (`ctest -LE bench`): **131/133**, failures exactly the tolerated
{ui_gallery, test_task_model}. `test_window_animations` 30/30 including the new
null-buffer close case; on the stashed-unfixed tree the same binary fails 3 of its
checks (no ghost animates, no draw, no damage).
