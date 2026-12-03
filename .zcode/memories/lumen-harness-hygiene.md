---
name: lumen-harness-hygiene
description: "2026-12-03 notebook: harness-hygiene — 8 commits 6ced711..5ee69c6 on base 860c802 (origin/main at record time), merged into main 5409fae, unpushed; gate READY (build+harness-scripts+logic → ctest only). Memory-writer spool pinned to refs/heads/main ($parent tree, MEMORY.md staged) + studio runStartMain landing guard; /.mimosa/ gitignored; known_red tests the diff touches run unfiltered with the Passed line recorded and leave the re-gate filter; gated-change's 6 ctest sites capture -O (14/14 across dwf.ts); diff-hygiene.sh per-line clang-format (--lines from git diff -U0, whole body on new files) + fail-closed mktemp; classify-change.py SEAT_SURFACE gains lx.shell.policy + lx.compositor.xwayland and a positional REPO; input-smoke/vkmark echo the broker ticket; lx.scene DEPENDS lx.trace; TODO 5 landed + 11 closed rows ticked. Review 0C/0M/2 MINOR (fixed 5ee69c6); smoke_harness 160/0; suite 150/151 — the conformance failure byte-identical on untouched main (242 cases, 6 failed; live desktop held seat0). Trap: a symlinked protocols/upstream evades the /protocols/upstream/ gitignore rule and misclassifies."
summary: "harness-hygiene merged 5409fae (unpushed): spool pinned to main, landing guard, .mimosa ignored, known_red unfiltered pass, ctest capture everywhere, diff-hygiene per-line fmt, classifier fixed; READY"
modules: harness, scripts
topics: landing, memory-spool, gate, diff-hygiene, classifier, ctest, seat-broker, todo-reconciliation
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-03 on the **notebook** ([[lumen-notebook-hw]]); every code claim below was
re-grepped in merged main (5409fae) and every count re-read from the two evidence dirs by the
memory writer this session — the rest is the run's packet. Task `harness-hygiene`, worktree
`/home/dimmus/lumen-wt/harness-hygiene` (kept as evidence), branch `zcode/task/harness-hygiene`,
8 commits `6ced711..5ee69c6` on base 860c802 (= origin/main at record time), merged into main at
**5409fae**; main is 9 ahead of origin — nothing pushed.

**Built** (8 commits, all verified in the merged tree):
- `6ced711` — `lumen-memory-writer.md` spool recipe pins the spool parent to
  `refs/heads/main` (or the existing spool when main is its ancestor), reads `$parent`'s tree and
  stages `MEMORY.md` — closes the 2026-11-23 bypass ([[lumen-todo-fixes-round]] fuckup 2:
  f836bc6 parented on the unlanded task tip and ff-landed it). Studio landing gains
  `runStartMain` (dwf.ts:231-233, refusal at :1272): landing refuses when main moved since run
  start or the task branch is pre-landed ancestry; studio and compositor-bench personas updated.
- `552cc38` — `/.mimosa/` into `.gitignore` (:41; owner decision — the strict
  `git status --porcelain` landing check stays; [[lumen-todo-fixes-round]] fuckup 1 closed);
  known_red discipline in studio: a known-red test the task's diff touches must pass unfiltered
  by name with its `Passed` line recorded in the gate reasons, READY refused without it, and
  touched tests leave the merged-tree re-gate filter; gated-change's 6 ctest sites now
  self-capture (`-O/--output-log` via evDirOf/withCapture, dwf.ts:134) — all 14 `"ctest"` sites
  across `.zcode/workflows/*.ts` capture (studio 8, gated-change 6).
- `1114ab6` — diff-hygiene.sh checks clang-format on touched lines only (`--lines=A:B` from
  `git diff -U0`) on modified C++ files, whole body on new files (owner decision closing the
  whole-file clang-format debt); top-level `local` removed, temp fmt log cleaned on EXIT
  honoring TMPDIR; AGENTS.md §4.4 updated; pinned in tests/smoke_harness.sh:713-741.
- `38cdff6` — classify-change.py SEAT_SURFACE gains `modules/lx.shell.policy/` and
  `modules/lx.compositor.xwayland/` (:54, :56 — the tuple-startswith hole left open 2026-11-29,
  [[lumen-gate-classifier-panel-paths]] residual 1) and an optional positional `REPO`
  (residual 2); both pinned in smoke_harness.sh:743+.
- `0937f3a` — input-smoke.sh:53 and vkmark-bench.sh:124 echo
  `seat-lock: acquired owner=… ticket=…` past the tee redirect — the last two capture-gap
  scripts ([[lumen-smoke-provenance-vt-agnostic]] family complete); pinned in smoke_harness.
- `c63831a` — lx.scene CMake DEPENDS gains lx.trace; smoke_harness registration comment
  refreshed.
- `abf298f` — TODO reconciled: 5 already-landed rows ticked on content (c5fc565
  event-loop-slot-leak, 36ee19b seatless-virtual-start, aa2addd text-input-drop-oldest,
  c4ffa84 settings-banner, 39bf33c ui_bench_e2e_dry_run), 1 duplicate E6 row removed, 11 rows
  closed by this branch ticked.
- `5ee69c6` — both MINOR review findings: diff-hygiene mktemp failure exits 2 (fail-closed,
  :92-96); the spool-merge contract checks `merge-base --is-ancestor main zcode/memory-spool`
  and `memory:` subjects BEFORE the path diff (lumen-memory-writer.md:50-56).

**Gate & evidence** — reviewer on abf298f: 0 CRITICAL / 0 MAJOR / 2 MINOR (both fixed in
5ee69c6), 0 PRE; smoke_harness 160 ok / 0 fail; `diff-hygiene.sh main` exit 0; layer_graph 324
files / 831 edges exit 0. Gatekeeper on 5ee69c6: **READY**, classified build + harness-scripts
+ logic → required {ctest: true} only (no smokes/bench/goldens — no seat evidence owed).
Counts: 156 registered on base, postfix and merged tree (`ctest -N` captures); suite 150/151
(`-LE bench`), test_protocol_conformance the sole failure — preexisting, proven by the A/B: a
standalone run on untouched main 860c802 → "242 cases, 6 failed", the six session-lock FAIL
lines byte-identical to the postfix run, while the live tty7 desktop lumen-compositor
(PID 57292) held seat0 (nested run, no DRM master). Artifacts: worktree
`evidence/2026-12-03-harness-hygiene/` (ctest-count-main/-count-postfix/-postfix/
-main-conformance-ab.log) and merged-tree re-gate `/home/dimmus/lumen/evidence/
2026-12-03-harness-hygiene-merge-regate/` (150/151, failure set byte-identical to the A/B;
ListSavedWorkflows loaded all 3 workflows, 0 invalid).

**The trap:** worktree prep symlinked `protocols/upstream` in instead of copying. A gitignore
rule with a trailing slash matches directories only — a symlink is a file to git — so the
existing `/protocols/upstream/` rule did not cover it, `classify-change.py` saw an untracked
`protocols/upstream` entry, and the diff misclassified as protocol + seat-surface (wrong
evidence demands). Copy it as a real directory (`cp -a`).

**Why:** every harness check that reads the worktree (clean status, classifier) is only as
good as the tree's hygiene — prep shortcuts (symlinks, tool-state dirs) surface as
misclassification or false-dirty verdicts; and a gate stays honest only when the test under
repair runs unfiltered and preexisting failures are proven by an untouched-base A/B.

**How to apply:** prep worktrees with `cp -a protocols/upstream`, never `ln -s`; spot-check a
diff with `python3 -I scripts/classify-change.py --repo <wt> --base <base>`; expect the
unfiltered by-name run (Passed line in the gate reasons) whenever your diff touches a
known-red test; A/B any suite failure against the untouched base before calling it a
regression; merge the spool only after the ancestry + `memory:`-subjects + paths checks in
lumen-memory-writer.md.

Rule proposal (second recorded strike of the untracked-tool-state class — untracked .mimosa/
blocked a landing 2026-11-23, the symlinked protocols/upstream misclassified a diff
2026-12-03): the studio worktree-prep step asserts `[ -d protocols/upstream ] && [ ! -L
protocols/upstream ]` before the classifier runs — a prep hook or smoke_harness fixture, so a
symlink can never reach the classifier again.

Related: [[lumen-todo-fixes-round]] (the three 2026-11-23 rule proposals this task made
mechanical), [[lumen-gate-evidence-self-capture]] (the ctest-capture rule now green
everywhere), [[lumen-gate-classifier-panel-paths]] (both residuals closed),
[[lumen-smoke-provenance-vt-agnostic]] (broker-echo family complete),
[[lumen-harness-review-green]], [[lumen-notebook-hw]].
