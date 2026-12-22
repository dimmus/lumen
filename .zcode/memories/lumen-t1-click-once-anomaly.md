---
name: lumen-t1-click-once-anomaly
description: "Verified 2026-12-22 on the iritur notebook (scale-2 seat): the once-per-control click anomaly was each relabeled toggle resizing under a resting pointer (Pause 47→Play 35 px, Fullscreen 74↔Exit fullscreen 98 px) — wire, lx.ui.host router and lx.ui pointer state exonerated; fixed by fixed-width cells in lumen-video's bar (4387dad + 9bb5215, merged to main as 65fd857); review round re-shaped the test's click() to the seat's no-move repeat (cc67084, branch-only at record time); noise 5/5/0+1."
summary: "Once-per-control click anomaly root-caused 2026-12-22: relabeled toggles resize under a resting pointer; delivery exonerated; fixed-width cells fix it; main 65fd857; noise 5/5/0+1"
modules: executables/lumen-video, lx.ui, lx.ui.host
topics: input, pointer, click, repro, seat
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-22 on the iritur notebook (i915 eDP-1 3200x1800, output scale 2): the
video campaign's carried "once-per-control click anomaly" (lumen-video-executable
attempts 3-5) is **not a delivery defect** — it is the control's own activation geometry.

- The bar's play/pause and fullscreen buttons hug their labels. Activating flips the
  label and re-lays-out the tree: "Pause" measures 47 px, "Play" 35 px; "Fullscreen" 74
  px, "Exit fullscreen" 98 px. The control shrinks or grows at the moment of the click, a
  resting pointer's fixed position lands outside the new bounds, and every later press at
  that spot resolves to nothing — correct hit-testing (`pointer_state::button` re-resolves
  the hover on press; at the seat's click point it finds the bar div, not interactive).
- The delivery chain is exonerated with data: the instrumented router's t1-diag lines on
  the seat (evidence in the task worktree, `evidence/2026-12-22-t1-click-once-anomaly/`)
  show press at (55,512) hitting `control @16,506 47x22` and activating, the re-described
  tree's same node measuring 35x22, then `tree-hit-i null`/`taken0` for the retries with
  the bar div as the deepest node. Attempt-5's `buttons=22` for 11 clicks were correct
  deliveries; its fullscreen rows reconcile (on grew the button so the retry fired; off
  shrank it so the retries died).
- Why the headless engine test never caught it: `test_video_ui` clicks the button's OLD
  CENTRE, which survives the shrink; the seat clicked near the right edge. The
  discriminating shape is an edge point held across same-position press pairs.
- Fix (commit 4387dad, `executables/lumen-video/player_ui.cppm`): each relabeling toggle
  sits in a fixed-width rem-scaled cell (52 / 104 px at the 16 px rem — over both labels'
  widths) with `.full_width()` centring the label; activation can no longer move the
  bounds under a resting pointer. The scope deviation (the task card named lx.ui.host or
  lx.compositor) was authorized by the lead on this evidence; there is no honest fix in
  either delivery module — re-directing a press to the previously hovered node would
  misdirect real clicks.
- Discriminator (commit 9bb5215, `tests/test_ui_host_click.cpp`): the player's own tree
  over the real wire (in-process compositor, virtual output, child-process client,
  scale 1 and 2 registrations). Edge-point sequences (play: right edge; fullscreen: left
  edge, covering grow-then-shrink) fail pre-fix (plays 3/5, fullscreens 1/3 measured) and
  pass post-fix with bounds asserted stable; centre clicks stay as the regression guard.
- Seat repro (brokered, `evidence/2026-12-22-t1-click-once-anomaly/README.md`): 7 clicks,
  7 activations (paused=2 playing=2 fs-on=2 fs-off=1) on two consecutive PASS runs; the
  play button's NO-MOVE same-position second click fires. Fullscreen clicks follow the
  button through the real configure (the window's geometry genuinely changes; a resting
  repeat at the pre-toggle position is impossible there and correctly resolves to
  nothing). Gate: 99% passed, 1/169 — the owner-tolerated `test_protocol_conformance`
  only.

**Why:** a content-sized control that changes width on activation moves itself out from
under a resting pointer; on a seat (fixed absolute injection, no motion events at an
unchanged position) every retry then miss. The anomaly class is "the UI moved the target",
which no input-path fix can or should paper over — toolkits and players (mpv's OSC, VLC)
give toggle controls fixed cells instead.

**How to apply:** click plans may now click a relabeled toggle repeatedly (the cells hold
the bounds), but a click plan that spans a REAL window-state change (fullscreen on/off,
tile) must re-read the button's position from the compositor first — the window itself
moves. A seat repro of input anomalies should log the router's resolved hover and a fresh
tree hit at the press position (the t1-diag shape) — one run localizes "delivery dropped
it" vs "the target moved" immediately. Cross-refs: [[lumen-video-executable]],
[[lumen-video-executable-closeout]], [[lumen-video-bench-compare]].

Disproven theories (do not re-litigate): the wire drops repeat buttons (attempt-5's
counters disprove); hover state stale after re-describe (the router re-resolves on every
press); multi-click timing (clicks were >1 s apart); tooltip/hover-intent overlays
swallowing presses (tooltips are opt-in, the player sets none); scale-2 hit-test drift
(the headless wire repro passes at scale 2 with real clicks at the centre).

**Gate + review close-out (2026-12-22, later the same day).** Review noise **5/5/0+1**
(raised/confirmed/refuted+preexisting; all five confirmed, none refuted). Confirmed: the
push gap (resolved — origin/main = 65fd857, mine); the test's click() sending a
same-position move before every press pair (fixed shape-only by cc67084 on the task
branch: click() moves only on position change, a repeat is the bare press pair, the
injector's exact shape, no assertion touched — mine: read the full hunk); diagnostic-run/'s
uncaptured ticket (README states it; final-verification.log:1 is the ticketed proof); the
authorized scope deviation (holds). The pre-fix discriminator's 4-FAIL numbers are now
captured twice independently (reviewer rebuild + analyst scratch worktree at base b5b865c
with the final test), including the first-ever scale-2 pre-fix run; gate READY re-proven on
cc67084 (99%, 1/169, sole red the known #114 test_protocol_conformance — same session-lock
sub-rows at base 1/167; ctest -N 174; classification [build, logic] → ctest only).
Corrections to the bullets above: "two consecutive brokered PASS runs" and "baseline
green" overstated their captures — per-finding disposition, the corrections in full and
the Rule proposal live in [[lumen-t1-click-once-anomaly-closeout]]. Landing state at
record time (mine): main = origin/main = 65fd857; the gated candidate cc67084 sits on
zcode/task/t1-click-once-anomaly only — landing = merge + push + merged-tree re-gate.
