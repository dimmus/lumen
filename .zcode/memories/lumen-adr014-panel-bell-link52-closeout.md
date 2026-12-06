---
name: lumen-adr014-panel-bell-link52-closeout
description: "2026-12-06 notebook close-out of the panel bell (task regate-merge-bell-link52, branch zcode/task/regate-merge-bell-link52): branch 397d37d re-gated, fresh probe PASS ticket-20261206080555 (08:05, full row chain), true merge c58ccdd into main (parents efcf2a4+397d37d, 12 files +2101/−109), merged-tree ctest 160/160, main 7c1b812..c58ccdd pushed; review noise 4/4/0 → fixes e989cc7/f34d1ea (all-or-nothing refetch, five bus members bounded at 50 ms) + 5d96312 + ce16221; fix-regate ctest 160/160 (08:59) + both smokes PASS (09:00) — gate still BLOCKED: the decisive probe predates the fixes, the exact Dec-5 BLOCK shape again (2nd strike → rule proposal)"
summary: "Bell close-out 2026-12-06: 397d37d regated, merged c58ccdd→main, pushed; review 4/4/0 fixed (50 ms bus bound, atomic refetch); fix-round green, gate BLOCKED again — probe predates fixes (2nd strike)"
modules: lx.shell.panel, lx.shell.shared, scripts, tests
topics: adr014, bell, regate, gate, review-noise, dbus, seat-smoke, evidence-freshness
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-06 on the **notebook** ([[lumen-notebook-hw]]). "Mine" = I ran or read it in
this memory-writer session (git, `git ls-remote`, ctest-log greps, classifier re-run, source
reads); the rest is the task packet, review and gate records. Close-out of
[[lumen-adr014-panel-bell-link52]] (the bell build + the Dec-5/06 night): the re-gate, the
landing, the review-fix round, and the second BLOCK.

**Timeline (all 2026-12-06):**
- 08:05 fresh probe after the overnight reboot: ticket-20261206080555-1172-10502,
  OPTIN-BELL VERDICT: PASS (`panel-bell-link52/evidence/2026-12-06-optin-bell-check-postreboot/
  optin-bell-check.out:36`, mtime 08:05:59 — rows read by me: interface up, normalized
  start, pointer-focus proof, middle-click dnd + persistence, Changed refetch, badge,
  history menu + keyboard flip, invoke round-trip, ActivationToken-before-Invoke). Ran on
  **397d37d** (probe worktree clean, mine) ≡ c58ccdd outside .zcode — first try after the
  reboot: the overnight failures were fixture-environmental ("morning re-run owed"
  resolved; no product change between failing and passing runs).
- Branch regate on 397d37d (packet): freshness by a real build ("ninja: no work to do.",
  exit 0), ctest 165 registered / 160 −LE bench, 160/160 green 100.22 s — its log
  (branch-ctest-regate-r1.log) is NOT on disk (evidence inventory below).
- Landing: true merge **c58ccdd** on main — parents efcf2a4 + 397d37d (mine); vs 397d37d the
  tree differs only in 4 .zcode paths (+181/−1, mine); branch diff f54ae03..397d37d = exactly
  12 files (mine). Merged-tree regate: the regate worktree fast-forwarded efcf2a4→c58ccdd,
  310-edge rebuild exit 0, ctest 160/160 102.38 s (packet; log absent). VERDICT: READY
  recorded 08:34 (packet; NOTES.md absent). Pushed main 7c1b812..c58ccdd + the panel branch
  over SSH — **verified by me via `git ls-remote origin`**: origin/main == c58ccdd,
  zcode/task/panel-bell-link52 == 397d37d.
- Review round, noise **4/4/0 + 0 preexisting** (raised/confirmed/refuted — the cross-run
  false-positive ledger): (1, medium) refetch_state committed bell_ before the history parse
  → half-written cache on the malformed path; (2, medium) the five bell bus members ran with
  sd-bus's 25 s default timeout on the UI thread; (3, low) a vestigial `|| true` close-menu
  grep in the probe; (4, low) the never-wakes direction still unpinned hermetically. Fixes,
  one file each (git show --stat, mine): **e989cc7** refetch_state parses into locals
  (`rows[lx::shell::k_notify_history_max]{}`, shell_link.cpp:497) and commits
  bell_/history_/history_n_ together only after a clean parse (:528/:531 — bell_ now after
  the parse); **f34d1ea** all five members route through call_shell bounded at
  k_call_timeout_us = k_probe_timeout_us = 50 ms (:45/:52/:75-93) — trade-off (packet): a
  shell slower than 50 ms drops the link (re-discovered on the next signal) instead of
  freezing the panel 25 s, the bound the discovery probes always ran under; **5d96312** the
  grep line deleted (1 deletion); **ce16221** the never-wakes TODO row (.zcode/TODO.md:231,
  mine — lands on main with the fix merge, not duplicated now).
- Fix-regate (read by me): ctest-fix-regate-r1.log **08:59, 100% out of 160** — postdates the
  last product commit (f34d1ea 08:55:45) and the final build wave (test_panel_bell 08:55:43,
  lumen-panel/test_panel_item 08:57:25; `find modules tests executables CMakeLists.txt
  -newer build/test/test_panel_bell` → empty). Both smokes re-run on the fixed binaries
  (logs at the regate worktree root): drag ticket-20261206090052-40012-14380 VERDICT: PASS,
  errors+warnings=0 (run.log:29); app ticket-20261206090112-40822-20822 VERDICT: PASS
  (run.log:195) with exactly the documented B6×3/G11 warning families.
- **Gate: BLOCKED.** The decisive probe PASS (08:05) attaches to 397d37d ≡ c58ccdd, while the
  candidate ce16221 carries e989cc7/f34d1ea — which rewrote exactly the bus-call/refetch path
  the probe drives. The ctest socketpair pins' shell answers immediately (nothing exercises
  the 50 ms bound near its edge) and the smokes cover only the SetDnd click — the probe's
  unique rows (menu click-open, keyboard invoke, token order) have no seat run on the final
  code; same shape as the Dec-5 BLOCK (**2nd strike**, rule below). Unblock (packet): one
  brokered `scripts/optin-bell-check.sh /home/dimmus/lumen-wt/regate-merge-bell-link52`
  (~6 min; binaries already fresh) → PASS ⇒ READY ⇒ landing: merge e989cc7..ce16221,
  re-gate the merged tree, push main + the branch, supersede the READY record.

**State:** main == pushed c58ccdd (carries the bell); the four fixes exist only on
zcode/task/regate-merge-bell-link52 (unpushed — ls-remote, mine): the evidence gates the
branch, not main. Counts (mine): registered 164 → 165 (+test_panel_bell, #97), −LE bench
159 → 160; baseline 159/159 (ctest-baseline.log 08:21); ctest-round1.log (08:37) is PRE-fix
— the packet's gate_runs wrongly cites it as the fix-round capture; post-fix = fix-regate log.

**Evidence inventory (read by me):** surviving —
`panel-bell-link52/evidence/2026-12-06-optin-bell-check-postreboot/` (probe),
`regate-merge-bell-link52/evidence/2026-12-06-regate-merge-bell-link52/` (5 ctest logs:
baseline+count 08:21, round1 08:37, fix-regate 08:59, count-gate 09:11) and
`regate-merge-bell-link52/{drag,app}-smoke-logs/run.log`. **Absent everywhere under
/home/dimmus/lumen-wt** (exhaustive find, mine): branch-ctest-regate-r1.log,
merged-ctest-regate-r1.log, branch-classify.log, NOTES.md, push.log, the branch-evidence/
copies — packet-cited but not on disk; those legs rest on the packet's word. Classifier
re-derived by me: `python3 -I scripts/classify-change.py . --base efcf2a4 --head ce16221
--host notebook` → [build, harness-scripts, logic, seat-surface], required {ctest, smokes},
changed_files_count 13 (the packet's 12 omitted .zcode/TODO.md), notebook, render_path false.

**Fuckups:**
1. **Gate BLOCKED twice on the same shape** — Dec-5: no probe verdict on the final tree;
   Dec-6: the probe PASS predates the product fixes. The class: decisive seat evidence must
   attach to the exact candidate tree; ANY product commit after the evidence run invalidates
   it. Review ordering invited it — fixes landed 08:54–56 after the 08:05 probe, so the
   re-gate re-spends a seat round that a probe-after-fixes order would not have.
2. **The regate packet's richer half never persisted** (or was cleaned): the READY NOTES.md,
   both branch/merged regate logs, the classify log, push.log — all packet-cited, all
   absent. What survives is this record + git + ls-remote. Evidence that exists only in a
   packet's narration is not evidence.
3. Reporting corrections (analyst/gate, packet): the stale ctest-round1.log pointer (above);
   changed_files_count 12 → 13; the card's "main is one memory commit ahead" was actually
   two (8ef2174 + efcf2a4) — the merge was a true merge either way.

**Why:** a gate is a claim about a tree, not about a branch's history — evidence older than
the candidate's last product commit certifies a different tree. And review-after-evidence
inverts the dependency: every late fix re-buys the seat rounds the earlier evidence paid for.

**How to apply:** finish the unblock exactly as scoped — one brokered optin-bell-check.sh run
on the regate worktree; on PASS merge e989cc7..ce16221 into main, re-gate the merged tree
with the full tests-enabled ctest, push main + the branch, supersede the READY record. When
ordering a close-out: land review fixes BEFORE the decisive probe run, or plan the extra
probe round explicitly. Copy every packet-cited artifact into the evidence dir as it is
produced; cite from disk, never from the summary.

Rule proposal: **2nd strike of the decisive-evidence-staleness family** (Dec-5
[[lumen-adr014-panel-bell-link52]]: probe PASS predates the fix round; Dec-6 here: same
shape). The gatekeeper should mechanically fail any gate whose decisive artifact's timestamp
(broker ticket line, log mtime) is older than the candidate tree's last product-code commit
(`git log -1 --format=%ct -- modules executables tests scripts protocols CMakeLists.txt`) —
a one-line check that turns both BLOCKs from a per-run judgement call into a hard predicate.

Related: [[lumen-adr014-panel-bell-link52]] (the build + the night),
[[lumen-adr014-shell-dbus52-tray-gate]] (§5.2 server), [[lumen-panel-p2-closeout]],
[[lumen-app-smoke-known-noise]] (B6/G11), [[lumen-notebook-hw]].

**2026-12-06 morning, UNBLOCKED and LANDED:** the continuation run's review had found 4
findings on top of the merge (2 medium product: refetch_state committed bell_ before the
history parse — a half-written cache contradicting the adjacent invariant; the five bell
bus members ran unbounded 25 s sd-bus timeouts on the panel's UI thread — the file's own
50 ms discovery bound exists because of that exact freeze) — all fixed on
zcode/task/regate-merge-bell-link52 (atomic parse-into-locals commit; every member through
call_shell at k_call_timeout_us = 50 ms). Its gate BLOCKED once more on probe freshness
(the 08:05 PASS predated the fixes — 2nd strike of that family) — closed this morning:
brokered probe on ce16221, OPTIN-BELL PASS every row, ticket-20261206093045-59884-4455
(evidence/2026-12-06-optin-bell-check-regate/ in the regate worktree). Landing executed
per the gate's own prescription: merge e70c3f0 (parents ec8f602 + ce16221), merged-tree
re-gate 160/160, pushed main + branch (c58ccdd..e70c3f0). The bell/history link — the
panel side of §5.2 — is now fully in main. Remaining phase 3: panel-tray-move (the tray
service into lx.shell.panel), optin-tray-bell-smokes, m6-asbuilt-landing.
