---
name: lumen-adr014-shell-dbus52-tray-gate
description: "2026-12-05 notebook task shell-side-dbus52-tray-gate (branch zcode/task/shell-side-dbus52-tray-gate, f672a5c..23ea702 on base 7009643, 5 files +702/−17): io.lumen.Shell §5.2 bell members (GetState bbu + a(uxssb) capped at k_notify_history_max=50, SetDnd, ClearHistory, Forget, Invoke in the begin_invoke→link-ActivationToken→org.fdn-pair→finish order, Changed off the desktop rev watch) + --no-panel now stops tray_.attach while the notification-server attach/name stays unconditional; review's 2 findings (copy_bounded's unconditional UTF-8 trim; the lookalike fixture) fixed by 5ab18fa+23ea702 with discriminating non-ASCII pins; ctest 164 registered / 159 −LE bench green ×3; both brokered seat smokes VERDICT FAIL on a stale injection rig (stale LUMEN_INJECT_* pins + old no-REL_X/Y holder) → gate BLOCKED; N8 sample 3/17 matches t3's environmental signature; review noise 2/2/0"
summary: "ADR-014 ph3 shell 2026-12-05: io.lumen.Shell §5.2 bell + --no-panel tray stop (f672a5c..23ea702); ctest 159/159 ×3; smokes FAIL on stale rig → BLOCKED; N8 3/17 = t3 signature; noise 2/2/0"
modules: lx.shell, lx.shell.shared, tests
topics: adr014, dbus, notifications, no-panel, utf8, review-noise, uinput, n8
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-05 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran this session (git/log/file reads only — no build, ctest or smoke of my own); the rest are packet, gate and analyst records. Task `shell-side-dbus52-tray-gate` (ADR-014 phase 3, shell side), worktree `/home/dimmus/lumen-wt/shell-side-dbus52-tray-gate` clean at HEAD **23ea702** (mine), base 7009643 = main — 5 commits: f672a5c (§5.2 members over the panel link), 35a9ff7 (--no-panel tray stop), 22d14be (null-host answers), 5ab18fa (copy_bounded's trims gate on a cut), 23ea702 (exported shared body + wire pins). Diff exactly the 5 scope files, +702/−17 (mine, `git diff 7009643..HEAD --stat`). Gate **BLOCKED**: required seat evidence is a hold — both brokered smokes VERDICT FAIL on documented rig breakage predating the task; no failing row implicates the diff except the unadjudicated N8 sample (below). ctest + review legs are green.

**Built** (verified mine in the tree unless noted):
- §5.2 bell members on io.lumen.Shell (lx.shell.shared:shell_dbus, the t5 wire-only shell_dbus_host table pattern): GetState → "bbu" (owned/dnd/unread) + "a(uxssb)" history newest-first (id/unix-seconds/application/summary/has-actions=can_invoke), SetDnd, ClearHistory, Forget(u), Invoke(u,s,s), signals Changed + ActivationToken(id,token). Wired in shell_desktop.cpp's start_desktop_services to the existing notification_center + notification_server — zero behavior change to the server (N1–N3 intact).
- Invoke order reproduced exactly: center.begin_invoke → link ActivationToken(id,token) (shell_desktop.cpp:302) → notification_server::action_invoked's pair (org.freedesktop.Notifications ActivationToken before ActionInvoked) → finish_invoke; the 4-signal sequence + empty-token and refusal cases pinned in test invoke_relay_ordering.
- §3.5 wire cap: k_notify_history_max=50 (shell_dbus.cppm:73) = the model's bound (notifications.cppm:131, mine); get_state_history_cap configures history=60 (unread 60) and pins exactly 50 wire rows newest-first (tests/test_shell_dbus.cpp:652-659, mine); the panel history MENU's 24 stays a panel concern.
- Changed emitted from the existing desktop_after_dispatch rev watch (shell_desktop.cpp:440 tray_rev/notes_rev compare) — event-driven, nothing per frame.
- --no-panel: `if (strip_enabled(config_)) (void)tray_.attach(bus_);` (shell_desktop.cpp:313-314, mine); the notification-server attach and request_name(k_notifications_name) stay unconditional (:309); the startup line branches on the same gate (:322 `? " and tray" : ""`) so the default text is byte-identical. Phase-2 pins strip_flag_gates_only_the_strip / no_panel_shell_gate_closed still stand.
- 5 new socketpair pins in tests/test_shell_dbus.cpp: get_state_shape (null-host neutral answers of 22d14be; non-ASCII pins :607-618), get_state_history_cap, set_dnd_clear_forget_roundtrips (documents: the model's unread does not follow a Forget — unchanged N-behavior, newly observable), invoke_relay_ordering, changed_emission. Suite 164 registered / 159 −LE bench (delta 5 = bench_*, reconciled).

**Decisions:** (a) ActivationToken(id,token) is a relay on io.lumen.Shell emitted by the invoke path before the org.fdn pair — the ADR §5.2 sentence holds under either reading (the org.fdn token-before-ActionInvoked order was already pinned in test_notifications); (b) SetDnd persists (reviewer-endorsed); (c) copy_bounded extracted to an exported inline in `export namespace lx::shell` (shell_dbus.cppm:83) so one body serves shell, fixture and future consumers — the fixture calls the very function the shell calls (tests:302-303 vs shell_desktop:266-267, mine); (d) M6 pixel parity and the panel-side phases belong to the campaign's later stages — not run here.

**Evidence** (worktree evidence/2026-12-05-shell-side-dbus52-tray-gate/ + gitignored app-smoke-logs/, drag-smoke-logs/ at the worktree root — cite through this record/branch):
- ctest: three runs all "100% tests passed out of 159" (baseline 16:29 pre-commit, round1 17:22, fix-regate 17:38 with test_shell_dbus #108 Passed — regate log, mine); `ctest -N` = 164 both sides.
- Smokes, brokered + ticketed, proven post-fix HEAD (liblx.shell{,.shared} md5-match build/test; lumen-shell built 17:36, one minute after 23ea702): drag ticket-20261205174159 VERDICT FAIL, row e only (Super+left: grab=client, 1 button line — Super never arrived); app ticket-20261205175421 VERDICT FAIL (run.log:199, mine), 104 PASS/68 FAIL. Every input-dependent FAIL shares the zero-input signature (keys [] / motions 0) while clicks and absolute motion pass (A2 +147,+79 exact); the header NOTE (run.log:3-6) itself declares event3 has no REL_X/REL_Y and names the remedy. The unchanged notification server proved itself on the same seat: N1–N5/N7 PASS incl. the ActivationToken→ActionInvoked(ok)→NotificationClosed(2) order, O11 shows the new bell drawing live ("layout bell x=3136 w=28"), both run-cleanliness rows PASS.

**Fuckups and fixes:**
1. **copy_bounded trimmed UTF-8 unconditionally** (review finding 1, medium): the continuation/lead-byte trims ran even when no truncation happened — every GetState history row ending in a non-ASCII character lost its last character on the wire. Proven by compiling a verbatim copy of the pre-fix body: `café`→`caf`, `Да`→`Д`, `音乐`→`音`, while cap-edge cuts landed boundary-clean. Fix 5ab18fa: `const bool cut = s.size() > cap - 1;` gates both trims.
2. **The fixture mirrored instead of calling** (review finding 2, low — why finding 1 was invisible): the fixture's notify_history appended via raw std::format_to_n, so no pin exercised copy_bounded. Fix 23ea702: export + share the body; get_state_shape gained a discriminating whole-string pin (`st.history[1].application == "音乐" && … == "café ✓"`, tests:618 — the pre-fix body fails both halves) and a 189×'a'+音乐 boundary-cut pin (:615).
3. **22d14be**: the five new bell members answered nothing against a null host; all five now answer neutrally, pinned in get_state_shape.
4. **Evidence-placement gaps** (analyst): smoke captures sat at the worktree root, not the evidence dir; the baseline ctest log is timestamp-pinned only (16:29, pre-commit) and both `ctest -N` captures are byte-identical (new cases live inside the existing test binary) — the logs alone cannot discriminate baseline from gate tree state.

**Host / rig (notebook):**
- The injection rig was stale before the task: holder pid 36898 (started 09:43 by an older session) predates this tree's scripts/uinput-mouse.py (mtime 16:19) which adds REL_X/REL_Y (:31,:83-86); stale LUMEN_INJECT_* env pinned pointer→event16, relative→event3 (no REL_X/REL_Y), keyboard→event1. Nodes have since renumbered: event1=Power Button, event3=the real AT keyboard, only event16 survives. The NOTE detected the breakage and named the remedy — the run proceeded anyway to ~6 minutes of brokered seat time and 68 meaningless FAILs.
- N8 (run.log:170): `shell 3, compositor main thread 17 in 10 s` vs the `0 <= sw <= 2` judge — the exact signature t3's 12-round interleaved campaign adjudicated environmental (3/18 co-pulse on BOTH trees, [[lumen-t3-shell-shared-dso-hygiene-n8]]; 3rd recorded occurrence of the signature). §1.2 still owes this gate its own baseline A/B before folding the row into any pass — precedent says environmental, precedent is not proof.
- Expected app-smoke shape when the rig is healthy: PASS + 5 documented WARN rows (2026-12-04 baseline).

**Review noise 2/2/0 + 0 preexisting** (raised/confirmed/refuted + preexisting — the cross-run false-positive ledger): both findings confirmed and fixed; the fix round raised nothing new; review.preexistingFindings is empty → no .zcode/TODO.md rows owed. Immaterial nit: 23ea702's commit message says the pre-fix strip sent "音 / café" — precisely "音" and "café " (the trailing space survived the ✓ strip).

**Why:** a bounded-copy helper that "also cleans up" outside the branch that needed cleaning corrupts exactly the inputs the cap was meant to protect from the other direction — every untruncated non-ASCII tail lost its last byte; and a fixture that reimplements a helper pins the fixture, not the helper — extract one shared body before pinning. On the rig side: a preflight that detects a known-broken injection node but proceeds anyway converts a 5-second refusal into a full brokered round of unattributable FAILs.

**How to apply:** for the re-gate: kill the stale holder by exact pid, start `sudo python3 scripts/uinput-mouse.py --output 3200x1800` from THIS tree, clear the LUMEN_INJECT_* exports (let inject-devices.sh autodetect — the round-4 rule), verify the three nodes resolve fresh (relative node carries REL_X/REL_Y; keyboard classified as keyboard), re-run both brokered smokes unchanged on 23ea702; if N8 still fails, one clean-baseline A/B of that row alone (t3's run-campaign protocol: interleaved rounds, quiet-CPU hold, SCALE=1, ticket per round). Never treat a harness NOTE as advisory-only when the node it names is load-bearing. Smoke/ctest captures are gitignored — cite them through this record or the branch.

Rule proposal: **2nd+ strike of the run-to-FAIL stale-rig trap** (dead/stale uinput holder or stale LUMEN_INJECT_* pins: [[lumen-compositor-theme-env-export]] 2026-11-16, [[lumen-snprintf-log-migration]] and [[lumen-perfetto-bench-baseline]] 2026-11-18, here 2026-12-05 with the twist that the harness NOTE detected the bad node and ran anyway): inject-devices.sh should fail closed at preflight — refuse (non-zero exit, no seat work, no ticket burn) when a bound node lacks the axes/bits its role needs (REL_X/REL_Y on the relative node, KEY bits on the keyboard) or an explicit LUMEN_INJECT_* override names a node that no longer matches its class. A printed NOTE has now cost at least one full brokered round per occurrence.

Related: [[lumen-adr014-t5-no-panel-shell-dbus]] (§5.3 + the shell_dbus table pattern this extends), [[lumen-t3-shell-shared-dso-hygiene-n8]] (the N8 3/17-18 signature's attribution), [[lumen-uinput-key-bitmap-format]] (caps via EVIOCGBIT; holders from the current tree), [[lumen-smoke-bench-harness-green-rounds]] (never set LUMEN_INJECT_* on the notebook), [[lumen-app-smoke-known-noise]], [[lumen-notebook-hw]].

**2026-12-05 evening, unblocked:** the gate's BLOCKED rested on a broken injection rig,
not on the change — the session's uinput holder predated the REL-capable injector world
and the studio's smoke_env pinned stale node numbers (LUMEN_INJECT_RELATIVE=event3 was
the real AT keyboard, LUMEN_INJECT_KEYBOARD=event1 the power button), so every
input-dependent row received zero events. Holder restarted from the current script
(event16, ABS+REL+wheel), the stale env overrides dropped in favour of discovery by
name, and both smokes re-run unchanged on 23ea702: drag-smoke PASS
(ticket-20261205183725-534103-30786; row e now exercises the real Super+left keybinding
grab) and app-smoke PASS with the documented B6/G11 WARN family only
(ticket-20261205183801-534958-9169) — N8 passed on the fixed rig, no A/B owed. Logs:
worktree evidence/.../drag-smoke-rigfix-r1.log, app-smoke-rigfix-r1.log. The task's gate
evidence is complete; the branch is READY for landing. Trap for the record: NEVER pin
LUMEN_INJECT_* node numbers across holder generations — they renumber; discovery by
device name is the contract.

**Landed 2026-12-05:** verified + merged as plain merge **7c1b812** (parents c0e0c00 +
23ea702) on main, merged-tree re-gate green (ctest 159/159; both brokered smokes PASS on the
fixed event16 rig, tickets 193311/193336), pushed ff 746a8cb..7c1b812 to origin —
[[lumen-adr014-shell-dbus52-land]].
