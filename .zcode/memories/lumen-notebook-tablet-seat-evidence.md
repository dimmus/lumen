---
name: lumen-notebook-tablet-seat-evidence
description: "2026-12-10 notebook iritur task notebook-tablet-seat-evidence (zcode/task/notebook-tablet-seat-evidence, base ec706cf = compositor-tablet-wire tip, 3378a32..75e4980, one new file scripts/uinput-tablet.py +459/−0, gate READY at 75e4980, landing pending): uinput pen+pad rig for seat evidence (pen ABS_X/Y/PRESSURE/DISTANCE/TILT_X/Y + BTN_TOOL_PEN/RUBBER/TOUCH/STYLUS/STYLUS2; pad BTN_0..5 + ABS_WHEEL ring + ABS_RX strip + ABS_MISC terminator; held open like uinput-mouse.py, JSON config, SIGUSR1 bounded sequence, --output WxH 1:1 pixel convention LUMEN_SMOKE_SCALE=1, UI_ABS_SETUP resolution, self-managed udev rule + classification self-check that refuses a misclassified rig); review confirmed all 4 raised findings, fixed by 8644ddf/c76c760/9f55305/75e4980 — the HIGH one: the rig set/emitted the tool serial on code 4 (MSC_SCAN, ignored by libinput) instead of MSC_SERIAL 0x00, and its docstring + PROVENANCE had recorded serial-0 as a platform limitation — a self-inflicted fault archived as platform truth; fixed + proven live (diff vs preserved probe-run.serial0 = exactly the two tool lines now carrying serial=4660/22136); live seat: committed lumen-probe-tablet 25/25 vs a live compositor (closes t2's wire-on-seat TODO), author-side client 30/30 (pad group/mode_switch/ring/strip), input-smoke A/B identical modulo 12 zwp_tablet descriptor lines, guard-check 2×SIGUSR1→1 sequence; ctest registry 168, 163 executed, only known-red test_protocol_conformance; drag/app smokes VERDICT FAIL environmentally (no injection rig open — staging, not code)"
summary: "notebook uinput-tablet.py rig 3378a32..75e4980 READY: live-seat probe 25/25+30/30, MSC_SERIAL=0x00 fuckup fixed + corrigendum, A/B clean, wire-on-seat TODO closed; noise 5/5/0+1; merge pending"
modules: scripts, lx.input, lx.compositor
topics: tablet, uinput, injection, seat-smoke, libinput, gate-ready, review-noise, evidence-provenance
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-10 on notebook iritur (i915+nouveau per AGENTS §10 — card1→nouveau,
card2→i915, my check): `zcode/task/notebook-tablet-seat-evidence` in
`/home/dimmus/lumen-wt/notebook-tablet-seat-evidence`, base `ec706cf` (tip of
[[lumen-compositor-tablet-wire]]), commits `3378a32` (feat) → `8644ddf` (missing-module
message) → `c76c760` (drop --name-pen/--name-pad) → `9f55305` (SIGUSR1 re-fire guard) →
`75e4980` (MSC_SERIAL fix), worktree clean, `git diff --numstat` vs base = exactly
`scripts/uinput-tablet.py` +459/−0 (my run). Gate **READY** at `75e4980`; classifier =
[harness-scripts] → required ctest only (smokes/bench not required). Landing NOT
executed by the task (acceptance item 6): bound to never push, no gatekeeper verdict
existed then; t1 `3e64392` and t2 `ec706cf` remain READY-but-unmerged, origin/main
(`f40b827`, gate-verified ls-remote) holds none of the three — deliverable is branch +
evidence; landing = merge t1→t2→t3 topological, re-gate the merged tree, push over SSH.

- **What was built** (`3378a32`): `scripts/uinput-tablet.py`, a uinput pen+pad rig
  modeled on `uinput-mouse.py` — held open, JSON-line config, SIGUSR1-triggered bounded
  sequence (one SYN_REPORT per event group), `--output WxH` 1:1 pixel convention
  (`LUMEN_SMOKE_SCALE=1`), UI_ABS_SETUP axis resolution, self-managed udev rule for the
  two device nodes, and a classification self-check that refuses a misclassified rig.
  Every run held a seat-lock broker ticket; the t2 leftover mouse holder (pid 370030,
  input34/event16) was deliberately killed pre-run per the stale-rig discipline.
- **Decisions:** (1) the card's pad "mode-switch key" is modeled as BTN_0 — a literal
  KEY_* makes udev tag the pad ID_INPUT_KEY, opening a second libinput device role and
  polluting the "tablet present must not disturb pointer/keyboard" A/B; genuine mode
  changes stay not-producible (libwacom-gated), reported, inject-covered from t2.
  (2) The rig carries ABS_RX (strip) + ABS_MISC beyond the t1 model — pad strip PROVEN
  producible live, correcting t2's record claim "the t3 uinput rig cannot produce them".
  (3) Group/mode_switch/ring/strip wire assertions ride an author-side fully-subscribing
  client (`tablet-full-probe.c`, evidence-dir only, NOT committed —
  `lumen-probe-tablet.cpp` is t2's file, write scopes disjoint), per t1's pattern.
  (4) Post-fix serial model: `MSC_SERIAL = 0x00` (`scripts/uinput-tablet.py:54`, bit
  `:123`, emit `:192`).
- **Evidence** (all ticketed; tickets read by me from the outer.log/run.log first
  lines): probe-run (committed `lumen-probe-tablet` vs a live compositor, real seat,
  session-17.scope) `ticket-20261210041606-439501-4387`, exit "tablets=1 tools=2
  pads=1 events=30", 25/25 assertions — the only direct exercise of lx.input's new
  parsing through the full wire, closing t2's wire-on-seat TODO row; full-probe-run
  (author-side client) `ticket-20261210035542-424736-29234`, 30/30 assertions (pad
  group announce, mode_switch burst on pad-enter, ring/strip source+value+stop, 16
  frames closing tool batches, exit events=39); guard-check
  `ticket-20261210041548-439229-28318`, "GUARD OK: 2x SIGUSR1 -> 1 sequence done";
  input-smoke A/B `…035323-423740-18875` (A, no tablet) / `…035421-424248-1717`
  (B, holder open) — both arms keyboard.enter=1 key=10 modifiers=1 pointer.motion=10
  button=2 VERDICT pass, matching the t1/t2 baselines, and my `diff
  input-ab-*/wev.log.norm` yields 12 lines ALL zwp_tablet* descriptor arrivals → no
  input-path regression (no-degradation holds). Decide-and-report (acceptance 3):
  strip producible (proven); genuine mode change, tool wheel/slider, pad key not
  producible with reasons — inject-covered from t2.
- **ctest:** registry 168 at both ends (count logs byte-identical; my `ctest -N` on
  the worktree build agrees); full suite 163 executed, 1 failed =
  test_protocol_conformance (7 session-lock rows — the recorded known-red set, TODO
  :934, byte-consistent with the t2 gate); narrow `test_input_tablet` 7/7 +
  `test_tablet_protocols` 32/32. The ledger's "green" is known-red shorthand: no
  filtered-green capture exists in this task's evidence; the owner sign-off
  (`known_red` five-test set) is carried by t2's READY. diff-hygiene vs base exit 0.
- **Host findings:** kernel truth worth keeping — MSC_SERIAL 0x00 vs MSC_SCAN 0x04;
  `UI_GET_SYSNAME` is ioctl nr 44 (`/usr/include/linux/uinput.h:161`), so
  `uinput-mouse.py:52`'s `_ior(60, 64)` is wrong (no nr 60 exists; UI_GET_VERSION is
  45) — PRE finding, TODO row added; the new rig uses `_ior(44, 64)`
  (`scripts/uinput-tablet.py:103`). Rig lore: BTN_0-as-mode-toggle avoids the
  ID_INPUT_KEY double-role; classification self-check + self-managed udev rule is the
  pattern for future rigs.

The full fuckup/fix forensics (the MSC_SERIAL story, the overwritten first probe round,
the environmental drag/app-smoke FAILs, the two declared-but-unfixed new defects) and
the disclosed evidence-hygiene residuals live in
[[lumen-notebook-tablet-seat-evidence-closeout]].

**Why:** the rig is the seat-evidence instrument every later tablet task leans on — its
worst bug was not functional but epistemic: a rig fault recorded as a platform
limitation sends every future session chasing a kernel/libinput ghost.

**How to apply:** build tablet seat evidence with this rig (`sudo python3
scripts/uinput-tablet.py`, SIGUSR1 the sequence, hold the seat-lock ticket); never
trust a "cannot produce X" claim about a rig without a live probe line; when a fix
changes observable output, preserve the pre-fix artifacts under their own dir so the
diff is the proof. Before landing: the merged tree must be re-gated (branch tip
`75e4980`, unmerged as of this record).
Related: [[lumen-lx-input-tablet-capture]] (the parsing this exercises),
[[lumen-compositor-tablet-wire]] (the wire), [[lumen-notebook-hw]],
[[lumen-adr014-shell-dbus52-tray-gate]] (stale-rig family), [[lumen-uinput-key-bitmap-format]].

Review noise: raised 5 / confirmed 5 / refuted 0 / preexisting 1 — the four in-task
findings fixed (`8644ddf`/`c76c760`/`9f55305`/`75e4980`), preexisting =
uinput-mouse.py's UI_GET_SYSNAME nr (TODO row added).

Rule proposal: SECOND strike of a rig-capability claim recorded without live proof —
t2's memory asserted "the t3 uinput rig cannot produce pad strip" (disproved live by
ABS_RX this task) and this task's docstring/PROVENANCE asserted serial-0 was a platform
limitation (actually the MSC_SERIAL=4 bug). Rule: any "not producible / libinput reads
X as Y" claim about a synthetic rig must cite a live probe artifact from the same task
or be recorded as "unproven", never as a limitation — mechanical check: reviewer
checklist item greps the diff + PROVENANCE for limitation phrasing and fails the
finding without an attached probe citation. (The stale-rig preflight rule of
[[lumen-adr014-shell-dbus52-tray-gate]]:45 remains unlanded and gains another strike:
this task's smokes failed with no rig open after a deliberate kill-without-restart.)
