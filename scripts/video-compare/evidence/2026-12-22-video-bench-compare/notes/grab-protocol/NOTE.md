# Grab protocol finding — paused surfaces go black on fullscreen transitions

Recorded 2026-12-22 during the bench (the first matrix pass had to be
partially redone because of this; the diag evidence lives in
`../diag-grab/`).

## What was measured

The first bench pass grabbed both quality samples while the player was
PAUSED (pause → windowed grab → fullscreen-toggle → fullscreen grab).
Result, all 12 playing cells, both clients:

- every FULLSCREEN grab was a flat black 3200x1800 image (all exactly
  16900 bytes of PNG — pure black, wallpaper and window gone);
- the mpv WINDOWED grabs were black inside the window frame in the
  matrix pass, while the 11:38 pre-matrix probe cell and the diagnostic
  run grabbed the paused video fine — the paused mpv windowed grab is
  NONDETERMINISTIC (mpv's log shows it re-rendered after the pause
  ("(Re)creating 1600x900 texture" at pause+5 ms) — the commit races).
- lumen-video's windowed paused grabs were fine in all runs (its 2 Hz
  tick re-renders on resize-while-paused, commit de3611e), but its
  fullscreen paused grabs were black too.

The controlled diagnostic (diag-grab.sh, one bench ticket, evidence in
`../diag-grab/diag.log`): mpv playing grab luma=38.0, paused+2 s grab
luma=38.0, byte-identical PNGs — a paused windowed mpv CAN hold its
frame on the compositor. The black cases are a race/state of the
paused+fullscreen transition, not a deterministic client behavior.

## What the bench does about it

- FULLSCREEN grab while PLAYING (clients commit constantly; the smoke's
  fullscreen screenshot of a playing player was also correct): position
  sampled right before the grab and advanced by elapsed wall time; the
  scorer searches ±1.2 s two-stage. The window is restored while still
  playing, then the player is paused for the windowed grab.
- mpv windowed grab: one explicit IPC `frame-step` after pausing makes
  the paused commit deterministic; the position is read after the step.
- lumen-video windowed grab: unchanged — its paused commits are
  deterministic (the de3611e fix), 6/6 windowed grabs had content.

## The open product question (not fixed here — out of scope)

Entering fullscreen while paused shows a black surface on
lumen-compositor 0.3.0 for both a plain mpv client and lumen-video —
even though mpv demonstrably re-renders at the new size (its log says
so) and lumen-video has the paused-resize re-render fix. Whether the
compositor discards the pre-fullscreen buffer on the transition or the
clients' first fullscreen commits race it deserves its own ticket; a
user pausing then double-clicking to fullscreen sees black until the
next frame. Recorded as a TODO-row candidate, not silently dropped.
