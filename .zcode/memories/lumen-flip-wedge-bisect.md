---
name: lumen-flip-wedge-bisect
description: "2026-12-29 notebook: flip-wedge-reproduce-bisect ran the 12-29 oracle to the card's protocol — 36 endpoint sessions (6 video + 6 novideo at fb3f668, b324b60, 2e2bf81; pristine detached builds, constant player/fixture/oracle, VT 8 scale 2, rotated order) plus 12 owner-approved exploratory (vtswitch pause/resume, uinput pointer) — 0 stalls anywhere ⇒ acceptance-4 stop, no bisect, no captured freeze; commit=deferred settled as normal pacing (composite=1 = new frame waiting on the previous flip; composite=0 = same-frame re-fire; the stuck-flip signature is one frame number repeating with no commit=cursor between); freeze-capture.sh + the pidfd_getfd fd probe validated on a live compositor hand T2 a one-command capture; side findings: health `critical` on every healthy session (83.6% of presents ≥½ period past aim) and an unexplained no-present-in-250ms ×2; host drifted 12-24 (mesa 26.3.3, kernel 7.3.10, systemd 263 — logind, not on the card's list); the workflow's own smokes ran INVALID (no uinput holder → dev-VM node fallback, strike 6); noise 10/10/0+0"
summary: "flip-wedge-bisect 2026-12-29: 48 staged sessions at fb3f668/b324b60/2e2bf81 + 12 exploratory — 0 stalls, oracle does not reproduce the wedge, no bisect; deferred = normal pacing; noise 10/10/0+0"
modules: lx.compositor, scripts, .zcode
topics: flip-wedge, bisect, seat, video, negative-result, deferred-pacing, health-latency, review-noise, injection, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-29 on the **notebook** ([[lumen-notebook-hw]]; kernel 7.3.10-arch1-1, mesa
26.3.3-1, systemd 263 — the 12-24 upgrade). Task `zcode/task/flip-wedge-reproduce-bisect`
(base 2e2bf81, 16 commits e9b9343 → cbebc75, all under
`scripts/video-compare/evidence/2026-12-29-flip-wedge-bisect/`): T1 of the
[[lumen-video-bench-compare]] wedge investigation — reproduce the flip-miss stall with the
12-29 oracle, freeze a stalled session, bisect `b324b60..fb3f668`. **The oracle does not
reproduce it** (BISECT-REPORT.md §1): 48 staged sessions, 0 stalls, so by the card's
acceptance 4 T1 stopped — no bisect, no captured stall, no A/B/C/D classification, no
guilty commit ("with both endpoints clean, naming one would be a guess"); upper bound at
fb3f668 22 %/leg. Review chronology, invalid seat evidence, packet discrepancies:
[[lumen-flip-wedge-bisect-closeout]].

**The result, mechanically tabulated** (verdict.py is the only judge; I re-ran it: 48 rows,
`stall=False`, `rules=-` in every row; verdict-selftest.py 12/12 guards the rules):
endpoints 36 = 6 video + 6 novideo at each of fb3f668 (bad), b324b60 (control), 2e2bf81
(tip) — video leg defers 33–52 (max run 2–5) against 336–360 content commits, novideo
10–21 (1–2) against 200–206, per-candidate medians coincide; health answers ≤ 38 ms at
worst, identical at the control. Staging and provenance (ENVIRONMENT.md, `provenance.txt`):
VT 8 login, `--join-seat-session --scale 2`, eDP-1 3200x1800 (i915 card2), 150 s, hardware
Vulkan, constant player/fixture/oracle from the 12-29 polish round, pristine detached
candidate builds, order rotated per round. The `lumen-compositor` sha256 is identical at
all three candidates — a 16 KB launcher — so candidate identity is the hashed
`liblx.*.so.0.3.0` set.

**Decisions, with reasons.** R1 replaced by owner approval (escalation, verified from the
harness event log, seq 96/97): the card's literal "H1.png == H2.png" is true of *every
healthy session* (held.mkv is three still images and the grabs land 0.78 s apart in one
segment) — the approved rule is any byte-identical grab pair from *different* held
segments, within-segment equality tabulated only (H1 ≠ H2 in 5/6 pointer sessions is the
healthy outcome of a moving pointer). R4 = 3 s timeout (rc 124) — `lumen-ctl health`
exits non-zero on healthy sessions under load; status is not liveness. A liveness probe
at 100 s (a foot window, 175 content commits over 35 s): the clip is 24 s and after it
nothing asks for a frame, so "≥100 trailing commit=deferred" is undecidable without a
driver. Exploratory phase beyond the card, owner-approved first (seq 148/150, after 0/36):
12 sessions at fb3f668 — `novideo-vtswitch` (the pause/resume path; 0/6) and
`video-pointer` (uinput holder + an injected move every 2 s; 0/6), reported apart; T2
pivots to static analysis per the owner's condition 3. Stop without a bisect when both
endpoints are 0 — the card's own stop branch.

**The premise, settled against 48 healthy logs** (BISECT-REPORT §5 — the reading guide T2
should use): `commit=deferred` is this compositor's **normal pacing**. Every deferred line
is the flip-in-flight return (`compositor_impl.cppm:12372-12374`): `composite=1` with a
new frame number (1286 lines) or `composite=0` re-firing on the same frame + render_us
(109 lines); the cursor-only reservation deferral (`:12538-12539`) produced **zero** lines
in 48 logs; healthy deferrals end within ≤5 lines (434 in content, 852 superseded — exact
count, ca66244). A **stuck flip has a signature
none of the logs shows**: `composite=0 commit=deferred` repeating ONE frame number with
**no `commit=cursor` between** — `commit_output` answers cursor-only commits with "none"
while a flip is in flight (`:12533-12535`) and "none" is not logged (`:11908-11909`). The
~100 cursor lines per session are the render-thread idle glow, so "cursor commits continue
while content defers" implies the *reservation* return (`:12412-12413`, bounded by
retry_at), **not** a stuck flip — "the UI thread dies" is the wrong reading of a log whose
only living lines are cursor commits.

**Hand-off to T2** (§9): `freeze-capture.sh OUTDIR PID SOCKET compositor.log player.log
START BUILD` takes everything in one command (threads/wchan/utime ×3, kernel stacks, fd
table, i915 display state twice, journal, `sudo -n gdb -p … bt`); validated on a live
healthy fb3f668 compositor. Its discriminator, `probe-fds.py`: DRM fd + epoll fd
duplicated via `pidfd_getfd` — card fd readable while deferring ⇒ the completion event is
queued-unread (A); not readable ⇒ read-and-dropped (B) or never queued (C).

**Side findings for the owner** (neither caused by the diff): (a) the health report is
`critical` on every healthy session — pooled 8175/9779 presents missed (83.6 %; missed =
landed ≥½ period past aim, `compositor_impl.cppm:6718-6735`) — so the 12-22 RUN-REPORT's
"critical 41103 missed presents" is this same steady-state signature, not wedge evidence
by itself (TODO row added); (b) the one present stall in the whole set is unexplained —
`no present in 250ms` ×2 in the *invalidated* nodevice-6 run (frames 1241→1270, a 211 ms
health answer in the same window; dated addendum on the wedge TODO row); (c) every session
after 22:35 (the 20 later sessions) ran under harness-cgroup `critical pressure` with
compositor evictions (`:3131-3154`), none of the 36 endpoints did — the
[[lumen-psi-warn-attribution]] family.

**Host findings**: 2026-12-24 mesa 1:26.3.2-2 → 1:26.3.3-1, linux 7.3.9 → 7.3.10 booted
17:27 (every session's kernel), systemd 262.3 → 263 (logind — seat-relevant, not on the
card's list); 12-28 linux 7.3.11-2 + firmware installed **not booted**. The control
settles the environment question: b324b60 (the pre-upgrade tree) is 0/12 on the new stack
and nothing stalls at fb3f668 either — "window regression vs environmental" has no
positive case to attribute. Untested, not disproven (§8's list of what the staging lacks):
the display-manager session (lumen-dm, the dm-only source-table guard), hours of uptime
(the 12-22 wedge was 6 h 28 m old), many clients + fullscreen churn, 1080p60 hardware
video (this leg: FFV1 5 fps stills, software), `lumen-ctl action window.fullscreen-toggle`
(all 72 `fullscreen` lines say `source=client`).

**Rule proposal:** strike 6 of the run-to-FAIL stale-rig class ([[lumen-adr014-shell-dbus52-tray-gate]]
proposed the fix 2026-12-05; strike 5 [[lumen-lx-input-tablet-capture]]; again
[[lumen-nv12-dmabuf-import-closeout]] 2026-12-22): `inject-devices.sh` must **fail closed
at preflight** — refuse non-zero (no seat work, no ticket burned) when a bound node lacks
the axes/bits its role needs (REL_X/REL_Y on the relative node, KEY bits on the keyboard)
or an explicit LUMEN_INJECT_* override names a node that no longer matches its class —
still unlanded, and this round burned two brokered smoke runs on it; a TODO-pinned owner
row now exists.

**How to apply:** a real freeze → one command: `$EV/freeze-capture.sh OUTDIR PID
CONTROL_SOCKET compositor.log player.log "SESSION START ISO" BUILD/test` with
`EV=scripts/video-compare/evidence/2026-12-29-flip-wedge-bisect`; read the capture against
§5's signatures (stuck flip vs reservation return) and hand it to T2's state-machine
analysis (`commit_output`/`defer_cursor_commit` `compositor_impl.cppm:12368-12553`,
`retry_at` `cursor_manager.cppm:150-154`). Do **not** rerun the 48-session sweep without a
named new condition (§8's list); regenerate the table with
`python3 -I verdict.py sessions --tsv …` and guard verdict.py edits with
`python3 -I verdict-selftest.py sessions`; before any pointer session verify the injector
resolved "Lumen Inject Mouse", not a dev-VM default node.

Related: [[lumen-video-bench-compare]] (the wedge's discovery + its "critical" caveat now
reinterpreted), [[lumen-notebook-hw]], [[lumen-psi-warn-attribution]],
[[lumen-flip-wedge-bisect-closeout]] (review round, invalid smokes, packet strikes),
[[lumen-video-executable]] (the player under test).
