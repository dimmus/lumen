---
name: lumen-flip-wedge-bisect-closeout
description: "Close-out chronology of flip-wedge-bisect 2026-12-29: review noise 10/10/0+0, all 10 confirmed fixed in 956e67a..cbebc75 (taxonomy, H1==H2 scope, no-present column, R2 blind spot + runner hash, batch.sh exec fall-through, --tsv crash, README, selftest); the run's own drag/app smokes ran INVALID without a uinput holder (dev-VM node fallback, 13+283 EINVAL writes, strike 6 of the stale-rig class) and ui-bench was NOT MEASURED (exit 2, no results JSON); the gate packet's transcription class struck again (4 commits vs 16, classes []/host unknown, stale ctest cite, 67 vs 81 FAIL rows)"
summary: "flip-wedge-bisect closeout 2026-12-29: review 10/10/0+0 all fixed (956e67a..cbebc75); own smokes INVALID (no uinput holder, strike 6), ui-bench not measured; gate-packet transcription strike 5+"
modules: scripts, .zcode
topics: flip-wedge, review-noise, injection, evidence-provenance, gate-packet
metadata:
  node_type: memory
  type: project
---

Chronology companion to [[lumen-flip-wedge-bisect]] (the result and lessons live there).
All paths under `scripts/video-compare/evidence/2026-12-29-flip-wedge-bisect/` in worktree
`/home/dimmus/lumen-wt/flip-wedge-reproduce-bisect` (branch
`zcode/task/flip-wedge-reproduce-bisect`, HEAD cbebc75, clean).

**Review round** — noise **10/10/0 + 0 preexisting** (raised/confirmed/refuted+preexisting);
all 10 confirmed findings fixed across 956e67a..cbebc75, none blocking, four low findings
remain open (not itemized in the packet):
1. §5 attributed every `composite=0 … commit=deferred` line to the cursor-only reservation
   deferral; all 109 in the 48 logs are the flip-in-flight return re-firing on a
   still-pending frame (956e67a; ca66244 then counted the 852 superseded deferrals
   exactly) — the reading guide handed to T2 was wrong until this fix.
2. §3 claimed H1 == H2 for all 24 video sessions; it holds for the 18 endpoint sessions,
   5/6 pointer sessions differ (353c32b).
3. The report omitted the compositor's own `no present in 250ms` warning ×2 in the
   invalidated nodevice-6 run — the closest thing to the symptom in the set — and verdict.py
   had no column for it (3a4aa5b: `no-present warns`, tabulated, not a rule).
4. §6/§7/§8 gained the memory-pressure asymmetry (all post-22:35 sessions, none of the 36
   endpoints) (828447a).
5. R2's blind spot in the two sessions recorded before the kit's first commit (runner did
   not mark the probe's exit; that runner is in no commit) — stated in §3, and
   run-session.sh now writes `runner_sha256` into every meta.txt (8bad308).
6. batch.sh's `exec … | tee` did not replace the shell: every finished batch fell through
   to the ticket check and exited 2 "not under a broker ticket" (06e4eeb — the re-exec
   under the broker now replaces the shell).
7. `verdict.py --tsv PATH` without SESSIONS-DIR consumed the path as the sessions root and
   crashed (d2a9dd7 — real argparse now).
8. README.md described BISECT-REPORT.md as containing frozen captures, an A/B/C/D
   classification, a bisect table and a guilty commit — none exist (b311b92).
9. §8 now names the 12-22 wedge's own recorded conditions among the untested (257456d).
10. `verdict-selftest.py` added as the committed positive control (f492353): 12/12 exit 0
    on the healthy sessions; seven rule-breaking mutations of verdict.py each fail it with
    exit 1 on the expected case — the negative result's sensitivity is now auditable.

**Invalid seat evidence the run itself produced (strike 6 — see the Rule proposal in
[[lumen-flip-wedge-bisect]])**: the workflow's drag-smoke (10 FAIL / 1 PASS) and app-smoke
(92 PASS / 8 WARN / 81 FAIL vs the documented 177 PASS / 0 WARN / 0 FAIL) ran on the
notebook with no uinput holder running — inject-devices.sh:86/:96 fell back to the dev-VM
node numbers (event2 = the Power Button, event3 = the AT keyboard), every absolute pointer
write was rejected EINVAL (13 lines in drag-smoke-logs/run.log, 283 in app-smoke-logs/run.log),
and app-smoke's own NOTE misattributed event3's missing REL axes to "an older
uinput-mouse.py" while event3 is the real keyboard. The evidence diff carries no code, so
nothing is indicted — but these runs are INVALID evidence that graded themselves FAIL, and
no clean-baseline rerun exists. ui-bench exited 2 with only a 262-byte .seat.log (no
results JSON, no S1–S4 parts): **NOT MEASURED** (ui-bench.sh:917-918 refusal path exits 2;
a measured FAIL exits 1 after writing JSON), so the workflow's "ui-bench gate FAIL
(p50 +25 %)" line has no numbers behind it and contradicts the exit code.

**Gate-packet transcription class, strike 5+** (proposal checks (a)–(f) from
[[lumen-video-bench-compare]]/[[lumen-gamma-delivery-trunk]] still unbuilt) — this packet
vs its own artifacts: `implementation.commits` listed 4 commits (16 real);
`required.classes []`/host "unknown" vs the classifier's actual `harness-scripts`/notebook
(reproduced twice, byte-identical to the committed classify-change.json); "green after 1
fix round(s)" cited ctest-round1.log (23:46, before the 12 fix commits 00:19:52–00:30:03)
while the post-HEAD capture ctest-fix-regate-r1.log (00:33, green) sat uncited; the
app-smoke failing-row list named 67 rows vs the log's 81. Also: the smoke/bench captures
live only in gitignored working-tree dirs, the smoke ticket lines are the scripts' own
echo (no broker line in the session artifacts to cross-check), and the diff commits its
own gate artifacts (ctest-gate.log, classify-change.json) — the gate output is part of the
change it gates.

**Gate + landing**: classify-change → `harness-scripts`, required ctest only; ctest
**173/173** (ctest-gate.log, `-LE bench`, serial, no seat session); `scripts/diff-hygiene.sh`
0 findings; the diff is the evidence directory and nothing else. At record time main is
ab2951d (one memory commit past the base), so landing is a true merge + re-gate; the three
candidate worktrees (`../lumen-wt/flip-wedge-bisect-<sha>/`) stay as build trees for T2.

**Kit mechanics worth keeping**: the first pointer batch was invalidated — the device
lookup fell back to the dev VM's default node so six sessions never moved a pointer (kept
under `sessions-invalidated/`, their profiles equal the plain video leg's); two runner
bugs surfaced and were fixed with it (03af005's message records them). Endpoints ran
20:53–22:29 under ticket-20261229205306-1115790-10340; the exploratory batches under
ticket-20261229223509-1429527-29038 and the two pointer re-run tickets; the runs' own
app/drag-smoke tickets (ticket-20261230004411…, -005602…) are the invalid ones above.
Sessions 1 and 2 of the batch predate the runner that marks the probe's exit — R2 cannot
see a stall confined to their probe's last ~6 s (bounded: both logs end in a content
commit of a new frame).

Related: [[lumen-flip-wedge-bisect]] (the record), [[lumen-video-bench-compare]] (4th
strike note), [[lumen-gamma-delivery-trunk]] (3rd strike), [[lumen-adr014-shell-dbus52-tray-gate]]
(the stale-rig proposal), [[lumen-nv12-dmabuf-import-closeout]] (2026-12-22 occurrence).
