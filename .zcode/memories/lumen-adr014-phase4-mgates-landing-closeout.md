---
name: lumen-adr014-phase4-mgates-landing-closeout
description: "2026-12-07 records pass on the phase-4 M-gates record: review noise 5/5/0 + 0 preexisting (all low, all fixed) — M1 row quoted the superseded first set (12188/12388/12184/12156 mixed vs the re-run's 12180/12388/12156, corrected to 12.15–12.18 MB fresh idle +0/+0.2/+0, fix b71f5eb); PROTOCOL 'numbers matched' and 'byte-identical' reworded; push.log gap disclosed; ticket -7021 lost to a `>` overwrite (ticket-loss strike 3); b71f5eb landing owed — main ADR :768 + :791-792 residuals."
summary: "Phase-4 mgates records pass 2026-12-07: review 5/5/0 all low fixed; M1 row quoted the superseded set → corrected 12.15–12.18 MB idle +0/+0.2/+0 (fix b71f5eb); b71f5eb landing owed."
modules: lx.shell.panel, docs/adr, harness
topics: review-noise, m-gates, pixel-parity, landing, ticket-loss
metadata:
  node_type: memory
  type: project
---

Close-out of [[lumen-adr014-phase4-mgates-landing]] (the gates and the landing live
there): the records pass and the review. Verified 2026-12-07 on the notebook. Facts
marked "mine" I ran this session (git ancestry checks; the raw `m1.txt`/`m4.txt`,
VERDICT.md, PROTOCOL.md and NOTES.md reads); the findings and noise counts are the
review record and gate verdict in the task packet.

**Review noise 5/5/0 + 0 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger). All five confirmed, all low, all fixed:

1. **The M1 row quoted the superseded first set.** VERDICT.md:23's r2 fresh-panel
   `12188` mixed superseded cells into the re-run row (`12148/12148, 12188/12388,
   12184/12156`), propagating `12.15–12.19 MB fresh (idle +0/+0.2/−0.03)` into the
   landed ADR's :768. The brokered re-run set — the packet's stated evidence — reads
   fresh 12148/12180/12156, idle 12148/12388/12156 KiB → **12.15–12.18 MB fresh,
   idle +0/+0.2/+0 MB** (mine: r1 bottom half 12148/12148, r2 bottom 12180/12388,
   r3 bottom 12156/12156; the superseded top halves carry 13968, 12188, 12184/12884).
   Fixed by `b71f5eb` (ADR, mine: worktree `git diff main..HEAD` on the ADR = 1 file,
   2 lines) + the local VERDICT.md correction. Gate outcome unchanged — every value far
   under the recorded default shell's 12.4 MB bar.
2. **PROTOCOL.md's "their numbers matched" was false.** The first set's m1 rows
   (r1 fresh/idle panel 13968/13968 KiB) and m4 rows (panel=3 twice) contradict the
   re-run's (12148/12148; all-zero); reworded to "do not match" with the raw files
   named, and it now also records that the first set's M2/M3/M5 output was
   `>`-overwritten (m-gates-final.sh `>>` for m1/m4 vs `>` for the rest) — nothing of
   the first set corroborates any gate.
3. **PROTOCOL.md's "byte-identical" overstated.** The raw phase-3 baseline
   default/optin PNGs differ in embedded metadata chunks (cmp differs at byte 152);
   byte-identity holds only for the `-nometa` copies, pixel-identity as AE 0. The
   baseline paragraph now says exactly that.
4. **NOTES.md over-claimed the push log.** push.log records only `e3f5978..3eb050f`;
   the memory commit `5e8eb30` went out in a second push push.log predates
   (origin/main == main == 5e8eb30 by `git fetch` + rev-parse, mine). NOTES.md:5-9
   now discloses the second push.
5. **Ticket -7021's acquired line survives only as prose.** The first pinned-s1 M6
   attempt (pre-DND-control) lost `pinned-s1-run.log` to the re-run's `>` overwrite;
   `grep -rl 7021` over the packet hits only PROTOCOL.md and coincidental numerics
   (mine). The kept `diffs/s1-vs-baseline-diff.png` (16x16+3142+8 — the bell glyph
   box) carries the control's proof. PROTOCOL.md:141-146 discloses the loss. Third
   strike of the ticket-loss family (tail -4 ate the 12-05 regate's and this task's
   first set; `>` overwrite ate this one) — the main record's Rule proposal (save the
   WHOLE stream unconditionally, unique per-round filenames, superseded sets stay in
   the raw files) covers all three mechanisms.

**Landing status at record time:** `b71f5eb` is branch-only (mine:
`git merge-base --is-ancestor b71f5eb main` fails; main at `5e8eb30`), so main's
docs/adr/014:768 still carries the superseded row, and :791-792 still says "default
and opt-in are byte-identical there" — unfixed on the branch too (the worktree diff
touches the ADR in exactly the M1 line; the phrase wraps across :791/:792, so a
line-based grep misses it — read it). Both ADR residuals fold into the phase-4
landing commit the gate verdict authorizes (a true merge — main has diverged since
`2bcfe61`); the memory-record side (the M1 cells in
[[lumen-adr014-phase4-mgates-landing]]) is fixed by this records commit.

**Kept as noise/observations (non-blocking):** the gate verdict's independent AE runs
printed 143.867/613.986 px for pinned-vs-real clock where the packet says 141/600
(bbox shape and location identical — edge noise of the shot pairing); the ADR's shell
range "2.76–2.82 MB" mixes MiB/MB bases (raw re-run 2820–2824 KiB;
direction-conservative, no gate impact); the "ninja: no work to do" freshness claim
has no capture but is moot (d6f4f09→b71f5eb is docs-only; the merged tree's product
code equals d6f4f09's — the gate verdict's diff). The packet's "5 confirmed findings
fixed" was not auditable from captures alone at review time (only b71f5eb's message
documented one) — the list above is that audit.

Rule proposal (extends the evidence-prose family,
[[lumen-adr014-phase4-service-flip]]'s mechanical check): gate numbers in verdicts,
ADRs and memory records are transcribed from the raw capture files the protocol
names — never from an earlier draft, a superseded run set, or another prose layer.
Reviewer checklist form: for every number in a changed evidence-prose paragraph, read
the raw file cell it claims; quote a superseded set only when the prose says
"superseded" and names the file halves.

Related: [[lumen-adr014-phase4-mgates-landing]] (the gates, the landing, the
ticket-loss Rule proposal), [[lumen-adr014-phase4-service-flip]] (the evidence-prose
rule this extends), [[lumen-adr014-m6-pixel-parity]], [[lumen-notebook-hw]].
