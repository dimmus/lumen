---
name: lumen-adr014-optin-tray-bell-smokes-land
description: "2026-12-06 notebook: the landing task merged zcode/task/optin-tray-bell-smokes (gate-READY at e0e94cd) into main as true merge dde8d6f (parents 2c74b7a + e0e94cd, no conflicts, 8 files +1696/−17); product source identical to the tip (git diff e0e94cd dde8d6f -- modules tests scripts → empty, exit 0; full-tree diff exactly 6 .zcode/ paths); merged-tree re-gate 100% of 161 (166 registered) four times — baseline 16:52 at 704bf6a (md5 2d032c72), merge-regate 16:59 104.23 s (7eccbf2f), round1 17:03 103.32 s (59e9865e), fix-regate 17:20 (a5adb90d, worktree-only) — plus build_fresh 'ninja: no work to do'; seat evidence carried by source identity (13:13:10 relink builds, sole delta the declared behavior-free 14:49:34 pins relink), no fresh smokes taken; NOTES supersedes the 08:34 READY record (covered c58ccdd only); pushed 704bf6a..dde8d6f main + the new remote branch over SSH; fix round 418d74a (branch-only, docs-only) ticks the landing TODO row; noise 3/3/0"
summary: "ADR-014 land 2026-12-06: e0e94cd → main true-merge dde8d6f (product diff vs tip empty), merged-tree re-gate 161/161 ×4, seat validity by source identity; pushed main+branch; noise 3/3/0"
modules: lx.shell.panel, scripts, tests
topics: adr014, tray, landing, merge, evidence-freshness, provenance, review-noise
supersedes: lumen-adr014-optin-tray-bell-smokes
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git in the main checkout and the landing worktree, the landing
packet's NOTES/pr-text/push.log/ctest logs, md5sums, TODO row). The rest is the task packet,
review, analyst and gate records. Closes the closeout record's "landing authorized and
pending" ([[lumen-adr014-optin-tray-bell-smokes-closeout]]).

**Landed** — no code authored on this task; the only main-side commit is the merge (mine):
- True merge **dde8d6f8bef…** (`--no-ff`, parents 2c74b7a + e0e94cd, no conflicts,
  8 files +1696/−17: modules/lx.shell.panel/{app.cppm,items.cpp,items.cppm},
  scripts/optin-tray-check.sh, tests/{test_event_loop,test_panel_bell,test_panel_item,
  test_panel_tray}.cpp).
- **Source identity** (mine): `git diff e0e94cd dde8d6f -- modules tests scripts` → empty,
  exit 0; full-tree diff exactly 6 `.zcode/` paths (TODO rows + 3 memory records; main's
  704bf6a merge carries product content = the merge base 83b6633, verified pre-merge per
  NOTES §2). `git merge-base --is-ancestor e0e94cd main` rc=0 post-merge.
- The 9 branch commits (pr-text.md = the PR of record, no gh/HTTPS here): 5a52699 strip
  draws tray cells; 6025e4c panel runs tray_service; c7525e5 wake pins; 8535f62
  output-record fix; a77f7e2 tooltip ui-context fix; 2561016 optin-tray-check.sh; a6ac981
  tray-menu guard; c6ce8ee hover-out tooltip close; e0e94cd tray_seam pins.

**Merged-tree re-gate** (evidence/2026-12-06-land-optin-tray-bell-smokes/ in the MAIN
checkout — the record of record; worktree packet holds only the ctest captures):
- Pinned worktree build dir used: branch ff'd 704bf6a → dde8d6f 16:57:04 (reflog, clean).
  Reconfigure 0.2 s + build exit 0 (244 edges) + `build_fresh` over the 7 touched binaries
  → rc=0 "ninja: no work to do" — narrative per NOTES §4, coherent with binary mtimes,
  not captured.
- Counts (mine, grep): count-baseline.log `Total Tests: 166`; the green runs say
  "100% tests passed out of 161" (−LE bench excludes the 5 bench-labeled tests).
- **Four green 161/161 runs, distinct md5s** (mine): baseline 16:52 while the branch was
  still at 704bf6a (2d032c72), merge-regate 16:59, 104.23 s (7eccbf2f), post-push round1
  17:03, 103.32 s (59e9865e), fix-regate-r1 17:20 post-418d74a (a5adb90d, worktree-only).
  The three packet copies are byte-identical to the worktree originals (md5 match, mine);
  count-gate.log d9a7d771 = count-baseline d9a7d771 (same listing captured twice).

**Seat-evidence provenance — carried, not fresh** (the load-bearing decision):
- Zero fresh seat observations were taken of the merged tree. Validity rests on source
  identity: the 13:18:11/13:18:31 drag/app smokes and the 13:57:36/13:57:58 optin re-takes
  (PASS tickets -276576-29045 / -277009-13862) ran the **13:13:10 review-fix relink**
  builds; the merged tree's sources differ from those builds' sources only by the declared
  **behavior-free 14:49:34 pins relink** (friend decl + tray_seam struct + two test pins),
  and the merge carries the tip byte-identically (§ above). The card's fresh-smokes trigger
  (any product file changed in the merge) did not fire, so none were taken.
- The seat lines' `--join-seat-session` is a real flag of drag-smoke.sh/app-smoke.sh but
  echoed in no capture — seat-real-ness rests on the broker `seat-lock: acquired` ticket
  lines + /dev/input injection banner, what the gate contract itself requires.
- NOTES.md:3-13 **supersedes** the 08:34 READY record
  (evidence/2026-12-06-regate-merge-bell-link52/NOTES.md), which covered merge c58ccdd
  (parents efcf2a4 + 397d37d) only.

**Push** (mine): git@github.com:dimmus/lumen.git over SSH; push.log `704bf6a..dde8d6f
main -> main` + `* [new branch] zcode/task/optin-tray-bell-smokes`; ls-remote: origin/main
= dde8d6f8…, branch = e0e94cd…; `git merge-base --is-ancestor dde8d6f origin/main` rc=0.
The push carried main's one-memory-commit head start 2c74b7a (the card's "level at
704bf6a" note predates it) — disclosed in NOTES §5 + deviations.

**Review round and fix round** — three confirmed low findings, all fixed (packet record):
1. NOTES §3's headline "compile from the very sources those builds ran" was **false as
   stated** (the 13:5x re-takes predate the 14:49:34 pins relink) — rewritten in the
   record of record to name the 13:13:10 basis + sole delta; worktree duplicate NOTES.md
   deleted so the record is single.
2. Extra captures existed only in the git-ignored worktree (baseline pair + round1) —
   copied byte-identical into the main packet (md5-verified, mine).
3. Merged main carried the unchecked landing-owed TODO row + closeout "pending" text —
   fixed by **418d74a** (the branch's only commit; docs-only: TODO.md `[ ]`→`[x]` +8/−1
   + closeout Update paragraph, historical body untouched; its two ancestor re-checks
   re-run by me, rc=0 both).
Open deltas, expected, not defects: main at dde8d6f still shows the row unchecked
(.zcode/TODO.md:1102-1115) and the closeout "pending" until the run lands the landing
branch (418d74a, parent dde8d6f, worktree clean); fix-regate-r1.log stays
worktree-only/unreferenced; the closeout's digest surfaces on the branch tree still read
"landing owed" while its body records the landing — cosmetic lag, the TODO row is ticked.

**Review noise 3/3/0** (raised/confirmed/refuted — the cross-run false-positive ledger)
**+ 0 preexisting.** Refuted: none. The two further low non-blocking reviewer notes
(unreferenced fix-regate log; digest-surface lag) are recorded above, not TODO-tracked.

**Evidence-chain caveats** (analyst record — what this landing's evidence does NOT
establish): ctest logs carry no commit header — baseline-at-704bf6a rests on the NOTES
reflog account + mtime ordering, not the captures; reconfigure/build numbers are narrative;
no bench A/B was owed (render_path false — no render/present path touched; the M2
240/240×6 numbers in the memory records are the regate's); no fresh seat observation of
dde8d6f itself exists — a reasoned transfer of 13:18–13:57 observations across a
relink-and-merge, exactly the construction the card prescribes for a product-identical
merge.

**Why:** a merge whose product diff is empty transfers the tip's evidence wholesale — the
merged tree needs only a suite re-gate plus a build-freshness proof, and the freshness
predicate is satisfied by source identity, not mtime; but the provenance prose must state
exactly that, never claim a stronger identity than the diff shows.

**How to apply:** landing a gate-READY branch: `git merge --no-ff`; prove
`git diff <tip> <merge> -- modules tests scripts` empty; re-gate the merged tree with a
captured ctest log + `source scripts/build-fresh.sh && build_fresh <targets>`; copy every
worktree capture into the main-checkout packet (md5-compare); write NOTES.md + pr-text.md;
push main + the branch over SSH. A stale memory-spool that is already an ancestor of main
merges as "Already up to date" (ff-only) — correct no-op; a non-ff spool is a stop-and-report.

Rule proposal: evidence-prose misdescription, third strike — the t5-completion-land cite
slips (wrong run.log line + wrong evidence dir), the closeout's pin-body line slip, and now
§3's false "compile from the very sources" headline; all caught by review, all low. The
mechanical check: the reviewer/gate refuses any NOTES.md provenance claim that does not
name the exact command + artifact proving it, and re-runs that command — here
`git diff e0e94cd dde8d6f -- modules tests scripts` would have refuted the headline on sight.

Related: [[lumen-adr014-optin-tray-bell-smokes-closeout]] (the READY verdict + landing
prescription this executes), [[lumen-adr014-optin-tray-bell-smokes]] (the BLOCKED record),
[[lumen-adr014-panel-tray-move]], [[lumen-adr014-panel-bell-link52-closeout]] (freshness
strikes 1–2), [[lumen-adr014-t5-completion-land]] (the cite-slip family),
[[lumen-notebook-hw]].
