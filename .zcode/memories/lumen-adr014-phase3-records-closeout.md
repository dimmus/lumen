---
name: lumen-adr014-phase3-records-closeout
description: "2026-12-06 notebook, task phase3-records-closeout (records-only, docs-only class, zero product diff): ADR-014 phase-3 as-built appended (ebc73a5 — §5.1 tray move 704bf6a + wiring 5a52699..a77f7e2 + merge dde8d6f, §5.2 bell e70c3f0, opt-in evidence + M2/M3 refresh, M1–M5 honesty, M6 recorded notebook-passed with the VM half owed, freshness-trap 3rd strike), TODO reconciled (6744332 — bell-link52 BLOCK row ticked, dbusmenu-Event + destroy_strip stay open), refresh addendum to lumen-adr014-optin-tray-bell-smokes (ace9251 — head e0e94cd, the unblock→READY→merged→pushed chain, landing NOTES = record of record), non-ff merge 4edf728 (one TODO.md conflict, kept both sides), M6-row annotation a6dc9f5, index regen ef3471d on main; merged-tree re-gate 100% of 161 in 102.86 s on freshly rebuilt binaries; pushed dde8d6f..ef3471d + branch over SSH (ls-remote rc=0); the card's 18:28 run-lock deadline missed (released 19:14, holder already dead); review's parent-list finding fixed by f873a9b — still branch-only at record time, landing owed; noise 4/4/0"
summary: "ADR-014 phase-3 closeout 2026-12-06: as-built+TODO+addendum merged 4edf728, re-gate 161/161, pushed ef3471d; noise 4/4/0; lock deadline 18:28 missed; parent-list fix f873a9b branch-only, landing owed"
modules: lx.shell.panel, scripts, harness
topics: adr014, phase-3, as-built, records, landing, run-lock, review-noise, provenance
metadata:
  node_type: memory
  type: project
---

Recorded 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git in the main checkout, evidence/ NOTES + ctest log, TODO rows,
`run-lock.sh status`, ls-remote); the rest is the task packet, review, analyst and gate
records. Evidence worktree: `/home/dimmus/lumen-wt/phase3-records-closeout` (branch
`zcode/task/phase3-records-closeout`, base `zcode/task/land-optin-tray-bell-smokes`); landing
packet: `evidence/2026-12-06-phase3-records-closeout/` in the main checkout. Closes out the
phase-3 chain [[lumen-adr014-optin-tray-bell-smokes]] /
[[-closeout]] / [[-land]] / [[lumen-adr014-m6-pixel-parity]] as the records stage.

**What landed** — the records-only close-out, three branch commits merged non-ff into main as
**4edf728** (parents ddb7d36 + ace9251, mine; one TODO.md conflict — main's two m6 rows vs the
branch's destroy_strip note — resolved keeping both sides, no content lost):
- **ebc73a5** docs(adr): ADR-014 phase 3 as built, all six card acceptance elements — §5.1
  tray move (`704bf6a`; wiring delivery `5a52699..a77f7e2` + review fixes/pins merged
  `dde8d6f`), §5.2 bell (`e70c3f0`; refetch-all-or-nothing `e989cc7`, 50 ms-bounded bus calls
  `f34d1ea`), opt-in re-takes 13:57 + M2 240/240×6 refresh, **M1/M4/M5 honestly marked NOT
  re-measured** with phase-2 pointers (ADR :609-613), **M6 notebook-passed** (AE 0 (0) at
  scales 1+2, `evidence/2026-12-06-m6-pixels/`, VM half owed), freshness-trap 3rd strike note.
- **6744332** todo: bell-link52 BLOCK row ticked (Closed 2026-12-06, ticket-20261206093045
  citation); the dbusmenu-Event ~25 s timeout row (:1079) and destroy_strip popups row (:1150)
  stay OPEN with merged-tree re-verification notes (not phase-3 blockers, not this run's fixes).
- **ace9251** memory: refresh addendum to [[lumen-adr014-optin-tray-bell-smokes]] — the
  record's head is **e0e94cd** (its frozen description still says c6ce8ee/BLOCKED), the
  unblock→READY→merged(dde8d6f)→pushed chain, and the T2 landing NOTES named record of record
  superseding the 08:34 c58ccdd-only READY record.
- Main-only follow-ups: **a6dc9f5** (annotates the M6 VM-half TODO row :1166 — the as-built's
  notebook-passed recording is delivered; the row exists only on main's side of the
  divergence) and **ef3471d** (index regen **on main** — the worktree's memories dir lacks the
  land/m6 records a worktree regen would silently drop).

**Evidence** (re-verified mine unless noted):
- Merged-tree re-gate on freshly built binaries: main's `build/test` was stale — ninja rebuilt
  (326 edges, exit 0), then ctest `-LE bench` → **100% of 161 in 102.86 s** (166 registered,
  5 bench-labeled excluded; `ctest-merge-regate.log` in the landing packet).
- docs-only class, mine: `git diff dde8d6f ef3471d -- modules tests scripts executables
  protocols CMakeLists.txt cmake deploy` → **0 lines**. diff-hygiene `dde8d6f` → 4 files
  ending/rewrite-checked, 0 format-checked (packet).
- Seat coverage (packet): drag-smoke + app-smoke on the real seat, brokered tickets
  -20261206194654-595785-17801 / -20261206194714-596557-674, both VERDICT: PASS post-fix —
  the ticket lines prove the broker path (drag-smoke.sh:62-68 re-execs under seat-lock.sh,
  failed acquire = exit 2); compositor.log shows card1 i915, KMS page-flip, 3200x1800@59.98.
- Push: `dde8d6f..ef3471d main` + the branch over SSH rc=0 (push.log); ls-remote now:
  origin/main = ef3471d, origin branch = ace9251 (mine).

**Decisions and reasons:**
- **M1–M5 honesty over the card's letter**: the card said "M1–M5 re-confirmed with pointers";
  phase 3's packets re-measured only M2 (240/240×6) and M3-secondary. The as-built records
  exactly that instead of claiming a re-confirmation the evidence does not support — the
  card's own principle ("the as-built records the failure, not a pass"); the review confirmed
  this as the right deviation.
- **Index regen committed directly on main** (ef3471d): gen-memory-index.py walks the checkout
  it runs in, so only a main-checkout regen sees the full record set.
- **The memory addendum rode the task branch** and reached main via merge 4edf728 — a
  disclosed deviation from the run's direct-to-main precedent (review flagged it low; end
  state satisfies the rule's intent: records on main and pushed). Pure memory commits stay
  direct-to-main in future records stages.
- **"Never push" (task header) vs "Final push" (card acceptance)**: the card's own acceptance
  item governs — pushed with captured log + ls-remote verification.

**Fuckups:**
- **The 18:28 run-lock deadline was missed by ~46 min** — released 19:14 via the MAIN
  checkout's `scripts/run-lock.sh release` (the worktree copy computes a different lock dir
  and silently defeats exclusion — run-lock.sh header); holder pid 329979 was already dead
  ("alive NO"). Irreversible delivery miss; the card's fallback held (land at a clean boundary
  without the lock; the four-protocol virtual-pointer run auto-resumes). Lock verified free
  now (mine: `bash scripts/run-lock.sh status` → "no studio run lock in
  /home/dimmus/lumen-wt"). First recorded missed lock deadline.
- **Merge parents transcribed between records, not re-derived from git (strike 1 of this
  class).** ADR :562 and the pre-existing [[lumen-adr014-panel-bell-link52-closeout]] :132
  both state e70c3f0's parents as `c58ccdd + ce16221`; git truth is **`ec8f602` + `ce16221`**
  (c58ccdd is the grandparent via the bell-closeout memory commit; `git show -s
  --format='%h parents=%p' e70c3f0`, mine). The new as-built copied the list from the old
  record. Fixed one line in each file by **f873a9b** — **still branch-only at record time**:
  branch tip = f873a9b, not an ancestor of main, origin branch = ace9251 (all mine, this
  session). Until that landing, main/origin carry the wrong list in both files.
- **Unprovenanced verified lines, strike 3** (strike 1 dbus52-land, strike 2 m6; the standing
  gate-stage proposal in [[lumen-adr014-m6-pixel-parity]] is still unimplemented): the
  packet's "green after 1 fix round (captures: ctest-round1.log)" cited the 19:29 pre-fix
  capture for the post-fix tree (the covering capture is `ctest-fix-regate-r1.log`, 19:45,
  green), and "4 confirmed findings fixed, fix delta re-reviewed" had no findings artifact —
  only the 2-line fix commit and its green regate exist.

**Review noise 4/4/0 + 0 preexisting** (raised/confirmed/refuted — the cross-run
false-positive ledger). Confirmed: (1) the parent list (fixed f873a9b, landing owed); (2) the
lock-deadline miss (medium, disclosure item); (3) the M1–M5 literal-wording deviation
(correct, evidence-backed); (4) memory-commit-via-merge (process note, end state compliant).

Rule proposal: 3rd strike of the gate-prose-citing-missing-evidence family — the standing
mechanical check (stat + grep every artifact path a verified/acceptance line names) extends
verbatim to this new variant: also **timestamp-check** each named artifact against the claim's
subject (a pre-fix capture cannot evidence a post-fix tree), and drop or re-word lines whose
artifact is absent — as written in [[lumen-adr014-m6-pixel-parity]].

**Why:** records-only closeouts carry their own provenance risk — a fact copied from an
earlier record propagates its error into the document of record, and a verified line can cite
the wrong capture even when the right one exists; every provenance sentence in an as-built
needs a git command, not a source record.

**How to apply:** verify merge parents with `git show -s --format='%h parents=%p' <sha>`
before writing them anywhere; regenerate memory indexes only in the checkout holding all
records (main); release the studio lock only via the MAIN checkout's `scripts/run-lock.sh`;
when review fixes records on a branch, the landing stage must merge + re-gate + push before
the run ends — f873a9b is the open example: check
`git merge-base --is-ancestor f873a9b main` and push the branch (origin still ace9251).

Related: [[lumen-adr014-optin-tray-bell-smokes]] and its -closeout/-land records,
[[lumen-adr014-panel-bell-link52-closeout]] (the transcribed-error source),
[[lumen-adr014-m6-pixel-parity]] (strike-2 rule proposal this extends),
[[lumen-notebook-hw]] (this host).
