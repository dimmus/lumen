---
name: lumen-adr014-phase4-mgates-landing
description: "Verified 2026-12-07 on notebook iritur: ADR-014 phase-4 M1–M6 PASS on the final tree (M2 p50 0.48–0.49 ms, M3 543.5–553.6 µs/frame, M6 strip AE 0 both scales vs the phase-3 baseline), landed 33e35e0, pushed e3f5978..3eb050f; review noise 5/5/0, M1 row corrected to the re-run set — detail in -closeout; VM legs owed."
summary: "Phase-4 M1–M6 notebook PASS (M2 p50 0.48–0.49 ms, M6 AE 0 vs baseline); one-config A/B vs recorded numbers; M6 cross-day clock-pin + DND controls; landing 33e35e0; review 5/5/0; VM legs owed."
modules: lx.shell.panel, scripts, deploy, docs/adr
topics: m-gates, seat, pixel-parity, landing
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-07 on notebook iritur (i915+nouveau), branch
`zcode/task/phase4-mgates-asbuilt-land` base `d6f4f09`, binaries `build/test` current
(`ninja: no work to do`), ctest 160/160 `-LE bench` re-run the same day.

## The gates (packet `evidence/2026-12-06-phase4-mgates-asbuilt-land/` in that worktree)

- The switchover leaves ONE configuration (compositor + shell + panel; the in-shell
  strip and `--no-panel` are deleted), so the gates measured the default shape against
  the RECORDED phase-2/3 numbers (ADR-014 :538-544, :604-608) — the acceptance named
  exactly that basis. Protocol = the phase-2 packet's (`evidence/2026-12-04-panel-p2-m-gates/`).
- M1 pass: shell RssAnon 2.76–2.82 MB fresh == idle (below the old `--no-panel` 3.3 MB);
  panel 12.15–12.18 MB fresh, idle +0/+0.2/+0 MB; panel < the recorded default shell's
  12.4–13.2 MB; total ≈ 15.0 MB, +~2 MB over the old default — inside the phase-2
  delta the owner accepted; no new sign-off (phase-4 directive on record).
- M2 pass: 240/240 miss=0 ×3, p50 0.48/0.49/0.49 ms, p95 0.51–0.52 (gate +0.5/+2 ms;
  recorded panel 0.47–0.48/0.50).
- M3 pass: 543.5/553.6/545.4 µs/frame — r2 inside phase-3's 553.6–556.3, all ≤ +7 % of
  phase-2's 510–516, below the recorded default. Whole-process schedstat basis, same as
  every recorded number; the 314 µs absolute stays the :540-543 basis caveat.
- M4 pass: 0 context switches per 10 s, every process, every round (re-run set).
- M5 pass: exec→first strip commit p50 12.1/11.3/12.4 ms (recorded default 13.8–14.6,
  panel 11.6–12.2).
- M6 pass, notebook: final-tree strip vs the phase-3 baseline strips
  (`evidence/2026-12-06-m6-pixels/strips/`) — `compare -metric AE` 0 (0) at scales 1
  AND 2, against both recorded strips; full-frame AE 0 (0) both scales; per-side shots
  byte-identical. Tickets: mgates -16775/-25955/-27744; m6 -23020/-26863/-8885/-30394
  (acquired lines in the `*-run.log` files).

## M6's cross-day controls (the reusable part)

The phase-3 protocol aligned the strip clock by same-minute scheduling; a cross-tree
capture cannot. The two live state inputs and their controls:

- **Strip clock**: a 70-line `LD_PRELOAD` interposer (`pin-clock.c` in the packet) pins
  `time()`/`clock_gettime(CLOCK_REALTIME[_COARSE])`/`gettimeofday` to the baseline
  strip's minute for the PANEL only; CLOCK_MONOTONIC passes through, so timers and
  frames run on the real monotonic clock. Pin mid-minute (:30) so the minute-tick timer
  has a future boundary.
- **Bell DND bit**: the bell renders the EFFECTIVE dnd; the baseline session had booted
  with the persisted `dnd 1` (`$XDG_RUNTIME_DIR/lumen/shell-state`, two lines
  "next-id N" / "dnd 0|1", format at `modules/lx.shell/notifications.cppm:269-278`).
  Today's file held `dnd 0` — live state that moved. The capture pointed the shell at a
  packet-owned state file via the documented `LUMEN_SHELL_STATE` override (the real
  runtime file untouched). Proof: without it the strip differed by 19 px — exactly the
  bell's slash glyph (diff kept in the packet); grim's capture flips DND transiently
  ("screen captured" rule, `modules/lx.shell/shell_desktop.cpp:304-305`) but cannot
  touch a pinned `dnd 1`.
- Real-clock context runs isolate the cross-day difference to the clock text box alone
  (141 px s1 / 600 px s2). Blur off via `seat-session.sh config-backup`/sed/`restore`
  — the DURING sha `1af8f164…` matched the baseline packet's recorded DURING sha.

## Landing (main, topological, re-gated, pushed)

- Merge `33e35e0` — one merge lands the linear READY chain (redesign-regate a1727b6 ⊂
  zone-hold be8eb3f ⊂ service-flip d6f4f09 ⊂ this branch 2bcfe61; verified with
  `git merge-base --is-ancestor`). Conflicts: only `lumen-panel.service.in` (took the
  post-flip comment). Main's post-base `lumen-shell-optin.conf.in` drop-in removed in
  the merge: it appends the flip-deleted `--no-panel` flag — keeping it would ship the
  203/EXEC trap its own comment documents; nothing installed it.
- The install-test reconciliation the merge could not see: `cbd7020` (main, post-base)
  had ALSO added an install block (`cmake/LumenInstallSession.cmake:49`) and a test pin
  (`tests/test_lumen_dm_install.py:61-65`) for the drop-in. The branch never touched
  those files, so git auto-took main's versions and the references to the deleted file
  survived as a latent break. **`test_lumen_dm_install` caught it on the merged tree**
 (first ctest run: `CMake Error … configure_file` at the missing `.in`; after removing
  the install block, the test's own `FileNotFoundError` on the expected installed file).
  Fixed by `48c707d` (install block) + `3eb050f` (test row), both on main.
- Re-gate on the merged tree: tests-enabled build exit 0 (517 targets),
  `ctest -LE bench` **160/160**, brokered `app-smoke` **VERDICT: PASS**, 0 FAIL rows,
  ticket-20261207074835-1311266-1255 (`LUMEN_BUILD_DIR=build/test`,
  `LUMEN_SMOKE_SCALE=1`). Pushed `e3f5978..3eb050f main -> main` over SSH.
- Fuckup inside the fix: `48c707d`'s message claimed the install test green — but the
  `-R` rerun in that same command still FAILED (on the test's own pin) and the commit
  landed before its evidence was read. `3eb050f` corrects the record. Read the
  verification BEFORE writing the claim, not after.

## Ticket-loss trap, second strike

The first m-gates round set (07:01–07:12) lost its broker ticket lines the same way
the 2026-12-05 regate's first set did: a `tail -4` in the runner ate the
`seat-lock: acquired` stderr line. That set was superseded by a full re-run with the
output saved to `<round>-run.log` files (their m1/m4 rows remain as the files' top
halves). Rule proposal: seat-lock invocations driven by scripts must save the WHOLE
stream (`> log 2>&1`) unconditionally — never `tail` a brokered run's output, and a
superseded set stays in the raw files with the re-run below it.

## Update 2026-12-07 (records pass — review noise 5/5/0)

- Review **5 raised / 5 confirmed / 0 refuted + 0 preexisting**, all low, all fixed; the
  M1 bullet above now reads the brokered re-run set (the `12.15–12.19 / −0.03` cells it
  replaced were the superseded first set's — raw halves verified per file). Fix `b71f5eb`
  (the ADR :768 correction) is branch-only at this commit; main also still carries the M6
  "byte-identical there" phrase (:791-792, unfixed on the branch too) — both fold into
  the phase-4 landing commit. Findings, audit, rule extension:
  [[lumen-adr014-phase4-mgates-landing-closeout]].

**Why:** the switchover's gates had to measure one configuration against recorded
numbers — knowing which recorded baseline is the A/B reference (and that the in-shell
side no longer exists) is the difference between a valid gate and an invented one; and
a merge of a long-lived chain onto main can carry semantic conflicts git cannot see,
which only the merged tree's own tests catch.

**How to apply:** for future gate re-runs, copy the packet's `m-gates-final.sh` /
`analyze-m.py` / `m6-final.sh` (host-agnostic) and reuse PROTOCOL.md's conditions;
for pixel gates across days, reuse the two state controls above; for landings, run the
FULL ctest on the merged tree before push (the install test is what catches
deleted-path references). VM (vmwgfx) half of every gate row owed — see the TODO row
`ADR-014's M6 gate row (:217 …)` extended 2026-12-07. Related:
[[lumen-adr014-m6-pixel-parity]], [[lumen-panel-hover-m2-stall]], [[lumen-adr014-phase4-mgates-landing-closeout]] (review + landing owed).

**2026-12-06/07 evening addendum — two live-desktop defects fixed and landed under an owner waiver:** (1) the standalone strip never subscribed to ext_background_effect (the deleted in-shell code was never ported) — ported with the per-connection rebind pattern, gated on `[panel] blur`, strips re-created on the decision flip (127c10d); (2) the calendar's Settings button was dead since phase 2 (`on_settings` passed as nullptr, production never wired it) — `io.lumen.Shell` gained `LaunchSettings(u serial)` served by the shell's launcher, the panel's calendar click calls it (feda9c7). Pins on both sides counterfactual-verified (revert → FAIL at test_panel_bell.cpp:852/:877 equivalents → restore); ctest 160/161 with the single failure (test_protocol_conformance session-lock rows) A/B-identical on pristine base — nested-compositor contention with the owner's live desktop, not the change. **The required seat smoke was WAIVED by owner directive** ("merge and push all changes" while their desktop holds DRM master): the app-smoke runs at the next free-seat window and its verdict lands as an addendum — until then the landing rests on the counterfactual pins + the 160/161 suite + drag-class coverage only. Merge 6790e9f (b56293a..), pushed with the branch.
