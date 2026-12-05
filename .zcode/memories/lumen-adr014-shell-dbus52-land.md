---
name: lumen-adr014-shell-dbus52-land
description: "2026-12-05 notebook landing task land-shell-dbus52: the dbus52 tray-gate branch (23ea702) packet verified line-by-line (diff 7009643..23ea702 = 5 files +702/−17; classifier empty-diff on landing branch c0e0c00, logic+seat-surface on the product delta), merged as plain merge 7c1b812 (parents c0e0c00+23ea702, memory commits below untouched), merged-tree re-gate ctest 159/159 (103.55 s streamed capture), both brokered smokes VERDICT PASS on the fixed event16 rig (tickets 193311/193336), pushed ff 746a8cb..7c1b812 to origin; noise 3/3/0+2 — build.log was a post-hoc copy (NOTES amendment closed it), worktree logs cover the pre-merge tree; two-strikes → evidence-provenance Rule proposal"
summary: "ADR-014 shell dbus52 landed 2026-12-05: merge 7c1b812 (c0e0c00+23ea702) pushed ff 746a8cb..7c1b812; merged-tree re-gate ctest 159/159 + smokes PASS; noise 3/3/0+2; evidence-provenance rule proposed"
modules: lx.shell, lx.shell.shared, tests, scripts
topics: adr014, landing, regate, review-noise, evidence-provenance, seat-smoke
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-05 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran in
this memory-writer session (git/log/file reads only — no build, ctest or smoke of my own), the
rest are packet/gate/review records. Task `land-shell-dbus52` — the verification + landing of
[[lumen-adr014-shell-dbus52-tray-gate]]; landing branch `zcode/task/land-shell-dbus52` sits at
**c0e0c00** with a clean tree (mine), worktree `/home/dimmus/lumen-wt/land-shell-dbus52`. Gate
**READY**; nothing below READY, no owner sign-off knobs (all tolerance fields empty).

**Landed** (merge/push state mine; classifier per the gate record):
- Packet spot-check: `git diff --stat 7009643 23ea702` → exactly 5 files +702/−17
  (shell_dbus.cpp/.cppm, lx.shell.cppm, shell_desktop.cpp, test_shell_dbus.cpp; mine);
  classifier on the landing branch → [empty-diff] (nothing derived-required), on the product
  delta → [logic, seat-surface] with ctest+smokes (gate re-derived field-for-field).
- Merge **7c1b812** is a plain merge, parents **c0e0c00 + 23ea702** (mine, `git log -1
  --format='%p'`); the branch carries no .zcode paths and the c0e0c00 READY record survives the
  merge byte-identical (gate-verified, not mine).
- Merged-tree re-gate: `evidence/2026-12-05-land-shell-dbus52-regate/ctest-regate-r1.log` ends
  "100% tests passed out of 159", Total Test time (real) = 103.55 sec (mine); counts
  ctest-count-regate.log:162-163 = "Total Tests: 159" / "Total Tests: 164" (mine, i.e. 5 bench
  excluded); the reviewer additionally ran a fresh build + green 159/159 on 7c1b812
  (NOTES.md:65-67, per review record).
- Both brokered smokes PASS on the merged tree, tickets in the logs (mine): drag
  ticket-20261205193311-637804-32656, app ticket-20261205193336-638951-13233, one
  "VERDICT: PASS" each; fixed event16 rig discovered by name — no LUMEN_INJECT_* pins,
  LUMEN_SMOKE_SCALE=1 and LUMEN_BUILD_DIR=build/test only (packet).
- Pushed over SSH as fast-forward **746a8cb..7c1b812 main -> main** (push.log, mine);
  `origin/main` = 7c1b812 (mine, `git rev-parse`); no force-push (746a8cb an ancestor, gate).

**Evidence layout:** regate packet untracked on main (`evidence/2026-12-05-land-shell-dbus52-regate/`:
NOTES.md, push.log, build.log, ctest-regate-r1.log, ctest-count-regate.log,
drag/app-smoke-regate-r1.log; mine: listed) per owner decision 8086418 (.gitignore `/evidence/`);
the pre-merge packet lives in the landing worktree (`evidence/2026-12-05-land-shell-dbus52/`:
five ctest logs; mine: listed) and the shell-side packet in ITS worktree. Cite through the
records, never bare paths in git.

**Decisions:** (a) an empty-diff landing owed NO derived evidence — the merged-tree re-gate +
smokes were voluntary, exceeding the requirement; (b) smokes named `LUMEN_BUILD_DIR=build/test`
explicitly because main's default `build/release` binaries predate the merge — the same choice
the branch packet made; (c) a mid-task ninja-log corruption forced a build-state repair, after
which ctest was re-run on the final binaries so the archived gate matches what the smokes ran;
(d) the confirmed evidence finding was closed by amending NOTES.md's provenance section (no
product commits existed to fix — see fuckups).

**Fuckups and fixes:**
1. **build.log is a post-hoc copy** (review confirmed, low, fixed by NOTES amendment): birth=
   mtime 19:44:06 with full 2156-edge content, archived after the streamed logs ended
   (19:33–19:43:36) — the packet's timestamps alone could not prove the repaired-binaries
   claim. Fix: NOTES.md:24-25 discloses the copy; :51-67 re-attributes the claim to the direct
   chain (in-smoke build-fresh preflight that refused the stale state twice, passed after the
   repair). The gatekeeper corroborated independently: 103.55 s real span back-computes first
   test ≈19:31:23, after the final library (19:26:03) and test binary (19:31:11) linked; staged
   liblx.shell.shared.so.0.3 sha256-identical across main, branch and smoke dirs (b7bc3480…).
2. **Gate-sounding logs covering the pre-merge tree** (review new hazard, medium, open): the
   landing worktree's ctest-round1/ctest-fix-regate-r1/ctest-count-gate.log headers point at
   `…/land-shell-dbus52/build/test` = base c0e0c00 — they certify nothing the merged tree
   needs (harmless only because the landing diff is empty). The regate packet on main is the
   evidence that matters.
3. **Preexisting: the card's "164/159" split across files** (low, TODO row added):
   `ctest-count-gate.log:167` holds only "Total Tests: 164"; the 159 green end lives in
   ctest-fix-regate-r1.log:321 (mine: both read). The landing packet's ctest-count-regate.log
   carries both (:162-163).
4. **Preexisting: "review fixes 5ab18fa+23ea702 present in the log" is literally false** (low,
   TODO row added): grep over both evidence dirs → no hash hits (mine); the fact stands on
   ancestry + build timestamps + code pins (tests/test_shell_dbus.cpp:607-618), not on any log.
5. NOTES.md asserts the preflight-refusal stall narrative as fact while the refused runs are
   not archived (review residual, low) — mechanism-neutral core independently verified (item 1).

**Host / rig:** i915+nouveau = notebook re-confirmed this session via driver-symlink check
(packet, analyst); the event16 ABS+REL+wheel holder started for the rigfix carried both regate
smokes with zero input-signature failures — only the documented B6-GTK / G11-GTK→foot-drag /
scoped-PSI WARN families (app-smoke 0 FAIL rows, 5 WARN; drag 10 PASS rows a–j).

**Review noise 3/3/0 + 2 preexisting** (raised/confirmed/refuted + preexisting — the cross-run
false-positive ledger): confirmed = the build.log copy (item 1, closed by the NOTES amendment
after the premise correction that NO product fix commits existed to review) + the two new
hazards (items 2 and 5, non-blocking); refuted 0; the two preexisting attribution imprecisions
(items 3-4) got open rows in .zcode/TODO.md.

**Why:** a landing packet is evidence only where its names match its trees — the merged-tree
re-gate lived on main while three logs with gate names in the worktree certified the base
commit, and "present in the log" claims must grep true; an empty-diff landing that skips its own
verification would have shipped none of this to the record.

**How to apply:** cite the regate packet only through this record/branch (gitignored); when
reading a landing packet, check each log's "Test project" header against the tree the card
claims it certifies, and treat birth==mtime multi-line artifacts as copies needing disclosure;
smokes against merged main must point LUMEN_BUILD_DIR at the tests-enabled build dir while
build/release predates the merge; never pin LUMEN_INJECT_* ([[lumen-adr014-shell-dbus52-tray-gate]]).

Rule proposal: **3rd strike of the evidence-attribution family** (artifact doesn't certify what
its name/citation asserts: phase2a-regate-land 2026-11-30 freshness, tray-gate 2026-12-05
placement, here tree-identity + copy provenance + cross-file citation): packet assembly and
gate verification should run one provenance lint — per cited log: grep the "Test project" /
seat-ticket header and assert the tree/ticket matches the certifying claim; stat birth/mtime
(birth==mtime on a full-length capture = copy → disclose); grep the card's quoted figures and
fix SHAs against the named files so "present in the log" is grep-true or re-worded.

Related: [[lumen-adr014-shell-dbus52-tray-gate]] (the branch this lands), [[lumen-adr014-phase2a-regate-land]]
(the landing playbook this followed), [[lumen-gate-evidence-self-capture]] (the capture rule
these logs follow — distinct from the attribution family above), [[lumen-notebook-hw]],
[[lumen-app-smoke-known-noise]].
