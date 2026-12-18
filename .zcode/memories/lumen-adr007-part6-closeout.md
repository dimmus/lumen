---
name: lumen-adr007-part6-closeout
description: "2026-12-18 notebook iritur task closeout-docs (change fc57292 'docs: ADR-007 Part 6 (virtual pointer)', docs-only 3 files +74/−7, committed on branch zcode/task/port-virtual-pointer-onto-main, parent 9bbb502, base 85c24ce): the wlr-virtual-pointer revival's owed closeout docs — ADR-007 gains '## 2f. Decisions (Part 6: virtual pointer)' at :306 between 2e (:270) and '## 3. Consequences' (:349), recording the owner-accepted 2026-12-04 decision in the change's own labels: V1 zwlr_virtual_pointer_manager_v1 v2 advertised session-wide privileged=false/deny_sandboxed=true (wire_install.cpp:612-618, behind LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1→LUMEN_HAS_VIRTUAL_POINTER :83-86); V2 injected virtual-pointer events never user activity — activity note skipped compositor_impl.cpp:2441, waking-press swallow gated pointer_origin::device :2592, liveness ping gated input_router.cppm:1193; the wire paragraph reconciles the f6d9520 test header's scope items (a)-(i) + two routing decisions (the ask's '(a)-(h)' was stale — the header carries (i)); protocols/README.md gains the virtual-pointer paragraph (wlrctl, wayvnc's input path, the guard chain); manifest.toml's four-protocol comment stops claiming 'glue only — no global is advertised' for the virtual pointer (comment-only, tomllib parse equal, 56 entries); committed on the PORT branch per acceptance item 6 while the assigned closeout-docs worktree stayed empty at base (empty-diff gate class); gate READY but fc57292 NOT authorized to merge — lands with the port branch when its BLOCKED seat-evidence gate settles; review noise 4/3/1/1, both detailed confirmed findings informational NOTEs; the gate's '1 fix round' claim has no artifact anywhere"
summary: "ADR-007 Part 6 + README/manifest closeout docs = fc57292 on the BLOCKED port branch (9bbb502→fc57292); empty-diff READY, unmerged; noise 4/3/1/1; gate's fix-round claim has no artifact"
modules: docs, protocols
topics: virtual-pointer, adr-007, documentation, empty-diff, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-18 on notebook iritur (i915 Broadwell + nouveau): commit `fc57292`
"docs: ADR-007 Part 6 (virtual pointer) and the manifest-promised README text" at the
tip of `zcode/task/port-virtual-pointer-onto-main` in
`/home/dimmus/lumen-wt/port-virtual-pointer-onto-main` (parent `9bbb502`, base
`85c24ce`, tree clean — my `git log`/`git status`). The task's own worktree
`/home/dimmus/lumen-wt/closeout-docs` stayed clean at base with an empty diff: the
docs were committed on the port branch because acceptance item 6 requires it there
(the branch is checked out only in the port worktree — the ask's documented
deviation). Gate **READY** for the closeout task (empty-diff class,
`scripts/classify-change.py --base 85c24ce` → `classes [empty-diff]`, all required
evidence false); `fc57292` is **not** authorized to merge by that verdict — it lands
with the port branch when that branch's BLOCKED seat-evidence gate is settled.

- **What was built** (`fc57292`, 3 files, +74/−7, docs/comment-only, my
  `git show fc57292 --stat`): (1) `docs/adr/007-everyday-protocols.md` —
  `## 2f. Decisions (Part 6: virtual pointer)` at :306 directly between 2e (:270) and
  `## 3. Consequences` (:349) per the file's own 2b–2e per-part conventions, plus the
  Part 6 line in the Status blockquote (:6), the Scope header (:27) and a Consequences
  bullet (:385). (2) `protocols/README.md` — the virtual-pointer paragraph beside the
  virtual-keyboard text: what speaks it (wlrctl, wayvnc's input path), the v2
  session-wide global hidden from sandboxed clients, the guard chain. (3)
  `protocols/manifest.toml` — the four-protocol comment block no longer claims "until
  then this is glue only — no global is advertised" for the virtual pointer (false
  since the global was advertised at wire_install.cpp:612-618); the claim stays scoped
  to gamma-control/drm-lease/transient-seat, whose entries are untouched.
- **Decisions:** (1) Part 6 records ONLY the owner-accepted decision of 2026-12-04
  (the ask's STOP note) plus factual wire behavior read off the change's own labels —
  V1: the manager v2 advertised session-wide, `privileged=false`/`deny_sandboxed=true`
  (the virtual keyboard's sibling; wire_install.cpp:609-618 behind the
  `LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1` → `LUMEN_HAS_VIRTUAL_POINTER`
  guard chain :83-86, my sed read); V2: injected virtual-pointer events are never
  user activity — no idle resume (activity note skipped, compositor_impl.cpp:2441),
  no display wake, exempt from the waking-press swallow (gated
  `pointer_origin::device`, compositor_impl.cpp:2592), no liveness ping
  (input_router.cppm:1193). (2) The wire paragraph reconciles the `f6d9520` test
  header's scope items — that header carries (a)–(i) plus two routing decisions
  (a virtual press never pings the client; axis with no source says wheel), so the
  ADR says "(a)-(i)"; the ask's "(a)-(h)" was stale, not a doc defect. (3) Docs-only
  delta, no new tests: the recorded behavior is already pinned by test_virtual_pointer's
  61 cases at the same tip. (4) Authoring now means every later gate capture runs on
  the final tree, and the manifest's own "README text lands with their own change"
  promise stops being stale.
- **Evidence** (gate-stage runs per the verdict; the greps/git/line checks re-run by
  this record today): `grep -c 'Part 6'` on the ADR = 4 at `fc57292` (Status :6,
  Scope :27, 2f :306, Consequences :385), rc=1 on main and at `9bbb502`;
  `python3 -I` tomllib re-parse of manifest.toml at `9bbb502` vs `fc57292` = parse
  equal with 56 entries — provably codegen-input-neutral; `scripts/diff-hygiene.sh
  9bbb502` rc=0 (3 files ending-checked, no C++ so no format checks); `ctest -N` =
  168 tests both sides (163 executed under `-LE bench`, the 5 bench tests excluded);
  the gate ran the port tip's `build/test/test_virtual_pointer` binary first-hand:
  "61 cases, 0 failed" — upgrading [[lumen-wlr-virtual-pointer-port]]'s recorded
  figure to gate-verified. All four captured ctest runs
  (`evidence/2026-12-10-closeout-docs/ctest-*.log`, 6 files) end "1 tests failed out
  of 163 — test_protocol_conformance", byte-identical across runs and present at the
  base — the registered session-lock family (TODO row + the five-test known-red
  list), i.e. tolerated known-red, NOT green runs.
- **Fuckup — the phantom fix round:** the gate's suite line claimed "green after 1
  fix round(s)" but no fix-round artifact exists anywhere — no commit beyond base on
  any branch, no working-tree change, no stash, no rebuild, no memory/TODO/spool row
  naming what was fixed; the review verdict states outright "the fix round does not
  exist in this repository". Substantively nothing was owed: both detailed confirmed
  findings were informational NOTEs ((a)-(i) ask staleness; the 61-cases figure being
  a recorded port-run measurement, not review-executed), and the reviewed content at
  `fc57292` is untouched and byte-identical to the previously approved review — the
  approval stands for exactly that commit. The gate verdict carries the bookkeeping
  correction: no fix round happened and the wording must not be read as claiming
  post-review content changes. Related: the packet analysis's "unregistered code
  regression" reading of the session-lock red was contradicted by the verdict — the
  red IS registered (TODO session-lock row + known-red list); the verdict's reading
  is the one of record, and the row's owed timestamp/delay-correlation capture is
  only now partially served by these captures naming the 7 failing sub-rows.
- **Host findings:** notebook re-confirmed by the detection rule — card0 nouveau
  (10DE:139A), card1 i915 (8086:1616); the captured run logs name the Vulkan device
  "Intel(R) HD Graphics 5500 (BDW GT2)". No render-path or seat work in this task
  (empty diff on the task branch; seat evidence not required and none run).

**Why:** a docs closeout still has a real gate: the empty-diff class is honest only
if the work landed where acceptance says (the port branch, not the assigned
worktree), and evidence wording must never exceed the artifacts that exist — a "fix
round" nobody can point to is process fiction future sessions would waste time
searching for.

**How to apply:** to land these docs, settle the port branch's seat-evidence gate
first (TODO row "The wlr-virtual-pointer-v1 port has no seat evidence"): restart the
injection rig, re-run drag-smoke + app-smoke on the unchanged tree at `fc57292`
(docs-only delta atop `9bbb502` — the code gate evidence carries), drive
`lumen-probe virtual-pointer`, re-gate; the merge then lands `fc57292` with it.
Never merge the docs onto main separately from the port branch — the ADR/README text
describes that branch's tip state. When authoring an ADR part, ground every sentence
in the change's own labels (test-header items, code comments, commit messages) and
record only owner-accepted decisions.

Cross-reference: [[lumen-wlr-virtual-pointer-port]] (the code these docs close out;
the BLOCKED hold and its remedy), [[lumen-t2-render-wake-and-micro-closeout]] (the
green-wording rule this gate's phantom fix round violates again).

Review noise: raised 4 / confirmed 3 / refuted 1 / preexisting 1 (counts per the
review stage; false-positive tracking) — the two detailed confirmed findings were
informational NOTEs needing no fix; the one preexisting finding (the ask's named
diff is empty; the change lives as `fc57292` on the port branch) is this record and
its TODO row.

Rule proposal: FIFTH strike of evidence wording exceeding its artifacts — this
gate's suite line asserted "1 fix round(s)" with no observable artifact (review
verdict: "the fix round does not exist in this repository"). The standing rule of
[[lumen-t2-render-wake-and-micro-closeout]]:109 (cite artifact path:line on every
evidence assertion) covers captures; extend it to process claims: a gate line
asserting N fix rounds must name the commit/stash/diff that IS the round, and the
gatekeeper greps that identifier against the tree before READY.
