---
name: lumen-panel-t1-land
description: ADR-014 t1 strip damage-scoping LANDED — a44e4c2 merged 0eca013 + pushed
  after fresh tip-exact seat pair and provenance side-cars; how the close-out was done
  and the traps (overwrite strikes, out-of-scope fixer commits, VT-activate seat method)
metadata:
  type: project
---

2026-12-08: `zcode/task/t1-closeout-land` (tip `a44e4c2`, base `4defc5c`, 5 product
files: items.cpp/items.cppm/layout.cppm + 2 panel tests) **merged into main as
`0eca013` and pushed** — closing the ADR-014 panel strip damage-scoping campaign
([[lumen-panel-strip-damage-scoping]], [[lumen-panel-t1-closeout]],
[[lumen-panel-t1-closeout-land-resume]]). Owner rulings that closed the campaign:
"t1 - close", "drop Unit 1" (VK single-pass — see [[lumen-t3-vk-single-pass-identity]],
falsified +33-37% on hasvk), "drop t4".

What the landing required after the resume run's NOT_READY (its fixer had committed
out-of-scope harness/classifier + panel edits `e796a32`+`b3f401d` onto the pinned
branch and its smokes overwrote the 19:15-19:25 run.logs):

- **Reset the branch to `a44e4c2`** — the two out-of-scope commits are history + the
  resume memory record; nothing from them merges. Lesson: a docs-only task card on a
  pinned branch needs its zero-tracked-edits contract ENFORCED against the fixer —
  the studio's fix rounds will otherwise "help" with unasked code.
- **Fresh full seat pair at the tip instead of a provenance reconstruction**: the
  prescribed reconstruction became impossible (the 19:15-19:25 originals were
  overwritten by the invalid later attempts — overwrite strikes again), so the lead
  rebuilt at `a44e4c2` and ran drag-smoke (PASS 10/10, errors+warnings=0,
  budget-summaries=0, ticket-20261208213417-1118683-19185) and app-smoke (PASS
  175/0, E1–E6 PASS incl. E2 `focused idx now=0`, ticket-20261208213443-1119748-12655)
  in the 21:34–21:44 window. `machine-context.txt` records the real window.
- **Seat method that finally stuck**: session 12 (owner dimmus, tty3) LEFT ACTIVE —
  no VT switch, no DM stop. The non-virtual protocol tests need an active display
  session; the greeter (session 21) stays paused on tty1 and the owner's console is
  undisturbed. Read session ids live (`loginctl list-sessions`); never hardcode them
  (the greeter migrated 15→21 mid-campaign).
- **Provenance side-cars are untracked local evidence** (8086418) — they are WRITTEN,
  never committed: `machine-context.txt` (real window + superseded-attempts ledger:
  18:20 c499a2e pre-fix, 19:15 first tip-exact pair overwritten, 20:49/21:07 invalid
  out-of-scope builds with their T3 FAIL not attributable to `a44e4c2`) and the
  packet's §Tip-composition stamp (chain through `a44e4c2`, decision provenance).
- **Gate evidence that closed it**: classifier [logic, seat-surface] at `a44e4c2`,
  ctest 160/161 (sole red `test_protocol_conformance`, known_red carried), counts
  166 = baseline, diff-hygiene clean, `line_owed_` pin red-first captured, merged
  tree re-gated 160/161 (`evidence/2026-12-08-t1-land-merge-regate/`) before push.

How to apply: when a gate blocks on provenance documents only, prefer re-running the
cheap instrument over reconstructing destroyed artifacts — but check whether the
artifacts were overwritten first; if a fixer starts committing outside its card on a
pinned branch, reset to the pinned tip immediately (the records already carry the
findings); seat windows on this host = keep session 12 active, ticket every job,
read session ids live.

Traps for the next session: `/evidence/` is gitignored (8086418) — branches carry no
artifacts, so a gate's evidence lives only on this host's disk; smoke logs at the
worktree root (`drag-smoke-logs/`, `app-smoke-logs/`) are overwritten by every run —
copy verdict-bearing logs into a dated evidence dir BEFORE any re-attempt.
