---
name: lumen-adr014-m6-pixel-parity
description: "2026-12-06 notebook: M6 pixel-parity PASS — default vs opt-in top strip AE 0 (0) at compositor --scale 1 AND 2, four brokered grim captures (tickets -31532/-32063) on the merged phase-3 binaries (product tree dde8d6f; evidence-only card, zero commits, worktree clean at docs-only 418d74a); blur=true→false flip restored byte-identical (before=restored afd5acd7, during 1af8f164); raw-crop byte diffs 17 (s1)/12 (s2) all in ImageMagick tEXt date chunks, none in IDAT; grim's own probe lights the 2 s capture indicator symmetrically (wire_capture.cpp:97); VM half of ADR :217 owed; noise 6/5/1 + 2 preexisting"
summary: "M6 pixel parity PASS 2026-12-06 notebook: strip AE 0 (0) scales 1+2 on merged phase-3 tree dde8d6f (evidence-only, no commits); blur flip byte-restored; VM half owed; noise 6/5/1 + 2 preexisting"
modules: lx.shell, lx.shell.panel, lx.compositor, scripts
topics: adr014, pixel-parity, m6, grim, screencopy, seat, scale, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]; i915+nouveau — readlink of
card0/card1 → nouveau/i915, mine). "Mine" = I ran or read it in this memory-writer session
(git, the evidence packet's VERDICT/PROTOCOL/logs/sha files, grep on every cited source line);
the rest is the task packet, review and gate records. Closes the **notebook half** of ADR-014
phase-3's M6 gate row (docs/adr/014-the-top-panel-as-its-own-process.md:206 "strips
pixel-identical (M6)", :217 "identical: zero differing pixels" — both re-read by me).

**M6 PASS — zero differing pixels in the top strip at scale 1 AND scale 2** (evidence:
`/home/dimmus/lumen/evidence/2026-12-06-m6-pixels/`, gitignored by .gitignore:14 `/evidence/`
— an evidence-only card, so **zero commits**; worktree `zcode/task/m6-pixel-parity` clean at
`418d74a`, reflog one entry, no commit ever added — all mine):
- Four brokered grim captures on the merged phase-3 `build/test` binaries (product tree = the
  `dde8d6f` merge; `ninja -C build/test` no work to do, per VERDICT.md's table): default
  (`lumen-shell` with its in-shell strip) vs opt-in (`lumen-shell --no-panel` + `lumen-panel`),
  each at `lumen-compositor --scale {1,2}`.
- The gate (VERDICT.md's "Diff tool output"): `compare -metric AE` over the strip band (rows
  0..32·scale−1, full 3200 px width; `k_panel_height = 32`, modules/lx.shell/panel.cppm:42 —
  mine) → **`0 (0)` at both scales**; full-frame AE also `0 (0)` (diffs/*.txt, all four
  files read by me).
- **Protocol alignment was applied proactively and no difference ever appeared** — the ask's
  align-before-verdict and STOP branches never triggered: fixed default→opt-in ordering, both
  pairs inside one clock minute (shot .time stamps 18:07 / 18:09), 4.5 s per-side spacing >
  the 2 s capture-indicator DND flip, default side waits for the top of a minute.

**Gate conditions** (all verified mine unless noted):
- Pointer parked at (3100,1700) — park.jsonl; holder **event16 discovered by name**
  (ABS+REL+wheel, m6-pair.sh:24 — never pin LUMEN_INJECT_*).
- Blur off: `[panel] blur` flipped true→false for the run with the harness's backup/restore
  tooling, restore proven **byte-identical** (sha256 BEFORE = RESTORED = `afd5acd7…` = the
  live config now, DURING-blur-off pin `1af8f164…`; both pairs shot between the 18:06:03
  flip and the 18:09:58 restore). The notebook ships `blur = true` (config.toml:124 — mine)
  against the schema default `bool blur = false` (lx.config/schema.cppm:183 — mine), so
  "blur off" needs this flip on this host.
- **Class smoke tickets, not the card's "class screenshot"** — the correct, stronger class
  (`pair-scale{1,2}.log:1`: `seat-lock: acquired class smoke owner m6-pixel-parity ticket
  ticket-20261206180608-514913-31532` / `ticket-20261206180812-515480-32063`): a job that
  spawns its own compositor sessions is the smoke pattern, and the screenshot class skips
  the preflight this capture needed and ran (`ok: no compositor, no smoke`); binding rule
  (ticket + acquired line saved) met, per lumen-seat SKILL.md:53-59.

**Byte-diff family (known-legitimate, metadata-only)**: raw strip crops differ in 17 (s1) /
12 (s2) **file** bytes (`cmp -l`), every offset inside tEXt chunk regions — ImageMagick's
`date:create`/`date:modify`/`date:timestamp` — **none in IDAT**; `-strip` re-encodes
(`strips/*-nometa.png`) are byte-identical; per-side settled shots byte-identical ×4 sessions.

**Residual screencopy-gate limit** (PROTOCOL.md:51-58, as-built note only): grim's own probe
lights the 2 s privacy indicator in both configurations (2 `screen capture active/ended`
lines per shell.log ×4 sessions; `k_indicator_ns = 2'000'000'000`, wire_capture.cpp:97 —
mine) and the compositor-drawn cursor is in-frame (parked off-strip); both glyphs symmetric
across sides and inside every AE=0, so only a difference hidden under them could theoretically
be masked; per-side byte-identity + the full-frame AE=0 context are the mitigation.

**Surplus baseline-green evidence** (empty diff ⇒ nothing required; gate record): ctest 166
registered / 161 executed `-LE bench`, three green 161/161 logs (~103-104 s; ctest-baseline/
round1/fix-regate-r1); brokered drag-smoke + app-smoke PASS (ticket-20261206183533-539177-28097
/ ticket-20261206183553-540926-28536) with the known pre-existing B6-GTK warn family + one
external-PSI warn (com.zhipu.zcode.server) — environmental; real-seat provenance from
compositor.log (i915 card1 DRM master, eDP-1 3200x1800@59.98, hardware cursor planes).
Disclosed gap: the literal `--join-seat-session` flag/wrapper exit is captured nowhere —
substance proven via broker lines + compositor.log.

**Fuckup — a verified line with no artifact behind it (2nd strike)**: the packet's gate line
"3 confirmed findings fixed, fix delta re-reviewed" had no supporting evidence — no findings
file or fix diff exists under the evidence dir, and the reflog proves no commit was ever
added: the three fixes are working-tree edits to the two gitignored docs PROTOCOL.md/VERDICT.md
(the only post-review mtimes, 18:30:46 / 18:29:10). The gate re-verified all three fixes'
substance directly (chunk map for the 17/12-tEXt claim; the seat-skill text for the ticket
class; 8 'screen capture active' lines for the residual-limit note) — verdict unaffected, claim unprovenanced as worded.

**Review noise 6/5/1** (raised/confirmed/refuted — the cross-run false-positive ledger)
**+ 2 preexisting.** Refuted: the review's own side-note that PROTOCOL.md:43 cites config
":152 off-by-one (actual :153)" — `grep -n 'show-seconds' ~/.config/lumen/config.toml` returns
`152:show-seconds = false` (mine); the citation is correct as written. The three detailed
confirmed findings (17/12-byte qualification + none-in-IDAT; ticket-class reconciliation +
'holder: none' disclosure; the residual screencopy limit) were all verified fixed in
PROTOCOL.md/VERDICT.md. The one open consequence of the preexisting findings — the **VM half
of M6 :217** — is tracked in .zcode/TODO.md.

**Landing note**: tip `418d74a` is NOT an ancestor of main (main 7efa423 contains `dde8d6f`;
ancestry checks mine) — it is the landing task's docs-only fix (`git merge-base --is-ancestor
dde8d6f 418d74a` rc=0, so the product tree is the merge the card requires). Landing this task
means reconciling that docs tip (it ticks the optin landing TODO row on the branch; the row
still reads `- [ ]` on main until it lands), not merging product code. The repo-visible
as-built records (ADR-014 note incl. the VM-half caveat, M6 tick policy) are the records stage.

**Why:** a screencopy pixel gate on a live compositor compares *files*, not scenes — its
differences live in capture metadata (tEXt dates), its capture probe perturbs the very pixels
it compares (the indicator), and its packet's prose can cite evidence that was never saved;
each needs a named counter-proof (−strip byte-identity, per-side determinism, an artifact per
verified line) before a verdict rests on it.

**How to apply:** repeat the M6 protocol (PROTOCOL.md is the recipe): broker class-smoke
tickets, park the pointer by holder name, flip `blur` off with sha-pinned backup/restore,
fixed ordering inside one clock minute, ≥4.5 s per-side spacing, `compare -metric AE` on the
strip band, then `cmp -l` any byte diff and classify its PNG chunk before calling it a pixel
difference. VM half: the same four captures on the vmware VM (vmwgfx GL path). Never state
"findings fixed" in a gate line without the findings file or fix diff that proves it.

Rule proposal: gate/acceptance prose citing nonexistent evidence, strike 2 (strike 1: the
dbus52 landing rows of 2026-12-05 — "review fixes present in the log" matched no log). The
mechanical check: a gate-stage step that, before repeating a verified/acceptance line, stats
every artifact path it names inside the packet and greps it for the claimed content; lines
with no existing artifact are re-worded to what the artifacts do show or dropped.

Related: [[lumen-adr014-optin-tray-bell-smokes-land]] (the merged phase-3 tree + the 418d74a
docs tip this evidence ran on), [[lumen-adr014-optin-tray-bell-smokes-closeout]] and
[[lumen-adr014-panel-tray-move]] (phase-3 predecessors), [[lumen-notebook-hw]] (this host),
[[lumen-smoke-provenance-vt-agnostic]] (broker-line seat proof),
[[lumen-adr014-shell-dbus52-land]] (strike-1 of the unprovenanced-line family).
