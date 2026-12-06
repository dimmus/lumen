---
name: lumen-adr014-panel-bell-link52
description: "2026-12-05 notebook task panel-bell-link52 (branch zcode/task/panel-bell-link52, 11 commits f54ae03..3fd17c9, exactly 12 files): ADR-014 phase 3's panel bell — the io.lumen.Shell §5.2 client in lx.shell.panel (GetState at attach/on Changed/on restart, parse \"bbu\"+\"a(uxssb)\" newest-first cap 50, SetDnd, ClearHistory/Forget/Invoke with a panel-minted xdg-activation token), the strip's bell item (indicator + unread badge, middle-click DND per ADR-011 N4, cap-24 history menu as popup_role of the strip's layer role with the on_demand keyboard flip), 10-test test_panel_bell + the invoke-seam token-branch pins; the seat probe caught the bus fd never entering the loop's epoll set (fixed e90806a — outbound sd_bus_call self-pumps, so phase-2's seat checks had certified only the outbound half); review noise 7/7/0 all fixed in-round; ctest 160/160 (regate 23:15, binary freshness by mtime) + both brokered smokes PASS on HEAD; gate BLOCKED — the probe's captured PASS (ticket-20261205222445) predates the fix round and the gate's three fresh probe runs died on probe non-idempotency (shell-persisted dnd, notifications.cpp:871) and injected-click focus variance"
summary: "ADR-014 panel bell 2026-12-05: §5.2 client + bell item (11 commits f54ae03..3fd17c9); bus-fd/epoll trap fixed; ctest 160/160 + smokes PASS; gate BLOCKED on final-tree probe run; noise 7/7/0"
modules: lx.shell.panel, lx.shell.shared, lx.runtime, tests, scripts
topics: adr014, dbus, notifications, bell, epoll, event-loop, review-noise, uinput, seat-smoke, xdg-activation
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-05 on the **notebook** ([[lumen-notebook-hw]]); facts marked "mine" I ran in
this memory-writer session (git/log/file reads only); the rest are packet, review and gate
records. Task `panel-bell-link52` (ADR-014 phase 3, panel side — the client of
[[lumen-adr014-shell-dbus52-tray-gate]]'s landed §5.2), worktree
`/home/dimmus/lumen-wt/panel-bell-link52` clean at HEAD **3fd17c9** (mine), base f54ae03 =
main — 11 commits, exactly 12 files (mine). Gate **BLOCKED** (branch+evidence delivery):
the brokered opt-in seat probe has no run on the final tree; ctest + review legs green,
both required smokes PASS on HEAD.

**Built** (verified mine in the tree unless noted):
- §5.2 client over io.lumen.Shell (shell_link): GetState at attach, deferred refetch on every
  Changed (parsed outside the signal callbacks), restart recovery (failed call forgets the
  name, fresh announce refetches, detach clears); "bbu"+"a(uxssb)" newest-first, wire cap 50
  (60-row fixture → newest 50 pinned); SetDnd; ClearHistory/Forget/Invoke with the
  panel-minted xdg-activation token (xdg_activation_v1 get + set_serial + commit).
- The bell item on the strip: indicator + unread badge (the panel cannot mark history read —
  no §5.2 member — by design); middle-click DND per ADR-011 N4; click opens the history menu
  — a popup_role surface of the strip's layer role that flips the layer to on_demand while it
  can take keys (app.cppm:1126-1127), fixed cap 24 rows with overflow reject, HH:MM stamps,
  Open/Remove submenu mapping into the action table.
- Tests: tests/test_panel_bell.cpp 10 socketpair pins (7 + 3 from f189fda) — attach parse
  incl. the 60→50 boundary, request shapes incl. the empty-token form, Changed refetch,
  restart recovery, menu build/cap/submenu, and the invoke-token table's three branches via
  an `invoke_seam` friend (no-activation/overflow invoke "" without consuming a slot; expiry
  mints REAL token proxies vs an in-process compositor, commits parked out of the drain —
  also pins the wake discipline). test_panel_item: bell click discipline, 8 reducers, G5
  steady frame over 8 items allocates 0. 164→165 registered (160 −LE bench); CMake adds
  lx.compositor test-only; panel_executable_links green — no lx.shell link.

**Evidence** (worktree evidence/2026-12-05-panel-bell-link52/ + evidence/2026-12-05-optin-bell-check/, gitignored — cite through this record/branch):
- Baseline: two ctest runs died on host **disk quota** (20:56/20:58, "Disk quota exceeded" —
  environmental, pre-first-commit 21:40); green 159/159 at 21:02 on the base tree.
- Final tree: ctest-fix-regate-r1.log 23:15 "100% tests passed out of 160"; binary freshness
  by mtime (last source 23:12:16, test binary built 23:12:38, run 23:15).
- Both brokered smokes on HEAD (23:18–23:29, after the last commit 23:13): drag
  ticket-20261205231841-880432-2711 and app ticket-20261205231901-881335-3396 both PASS (5
  WARN, the documented family).
- The opt-in probe: ticket-20261205222445-815687-9562 **full PASS chain on the PRE-FIX tree**
  (SetDnd refetch on Changed, badge redraw, history menu open + keyboard flip, keyboard Open →
  shell ActivationToken(panel token) → Invoke → notify-send's action fired). The fix-round
  order-greps (4cdce19) verified by evidence replay (ActivationToken bell-shell.log:24 <
  Invoke :27), never re-run live on the final tree.

**Fuckups and fixes:**
1. **The bus fd never entered the loop's epoll set** (caught by the probe's failing run
   ticket-20261205221153, fixed e90806a): `event_loop::add_source` reads `poll_fd()` once and
   epoll_ctls that fd; bus_source was added in run()'s sweep before the bus opened (the bus
   opens after the first strip draws, N1 as amended) — poll_fd() answered −1, nothing armed,
   no signal ever woke the link, while outbound calls worked (sd_bus_call pumps the
   connection itself — the half phase-2's seat checks exercised). Fix: run() leaves the
   source unadded; open_session_bus adds it once bus_.open() succeeded; the shell never saw
   it (its ppoll re-reads bus_.fd() each iteration, lx.shell.cppm:2799). No unit pin covers
   the never-wakes direction (grep tests/test_panel_bell.cpp: no bus_source/epoll hits, mine).
2. **Review's 7 findings, all confirmed, all fixed in-round** (noise 7/7/0): bda79ef the tick
   gate reads menu_.needs_dispatch(), not always-true is_open() (busy-spin while the menu is
   open — see Rule proposal); 52071b1 duplicate calendar_.after_dispatch() dropped; ed47b0d
   a malformed GetState reply no longer zeroes the cached history before the parse commits;
   f189fda the three unpinned token branches (above); 173f3a9 open_calendar closes the
   history menu first; 4cdce19 the probe asserts the ActivationToken-before-Invoke order its
   header claims; 3fd17c9 format-only.
3. **The probe is not idempotent** (gate round, new confirmed finding): the shell persists
   dnd in the notification_center state file (notifications.cpp:871 "dnd %u", not
   config.toml); the probe assumes a fresh dnd=false start and never resets — gate re-run 1
   died on the recorded 22:24 run's persisted dnd=true (false negatives only). TODO row added.
4. **Injected-click focus variance** (gate rounds 2–3): the identical base compositor never
   moved pointer focus onto the panel (no "focus pointer layer" line, no client cursor
   shape=4 enter) though the uinput motion was delivered — while the recorded run and gate
   run 1 focused at frames 21/1495. The probe awaits the panel's own layout line and clicks
   ~90 µs later with no compositor-side focus proof. Suspected base-compositor defect; TODO
   row added. The menu-open + invoke rows are therefore NOT RUN on the final tree.

**Deviations (4 recorded; the gate found 2 more, benign):** (1) the branch was fast-forwarded
to f54ae03 — the ask's base (land-shell-dbus52 = c0e0c00) pre-dated the landed §5.2; (2)
app.cppm wiring is outside the card's file list but the acceptance is only reachable through
the driver; (3) lx.shell.shared:menu_popup gained a read-only needs_dispatch() (mirrors
calendar_popup's) — additive; (4) "SetDnd on the bell press" = middle click per ADR-011 N4,
the menu's first entry as the second path, basis the wire's effective dnd. Gate-found: the
card's "registry row already exists, item.cppm:69" was wrong — the diff added the full row;
the lx.shell hunks in the wider range are the landed dbus52 dependency, not this diff.

**Review noise 7/7/0 + 0 preexisting** (raised/confirmed/refuted + preexisting — the
cross-run false-positive ledger): all seven confirmed and fixed; nothing refuted; the
packet's preexistingFindings is empty → no rows owed from it; the gate round's two new
findings got .zcode/TODO.md rows (probe idempotency, click focus).

**Why:** an event-loop source's contract is bidirectional — wake on stimulus, sleep when idle
— and this task failed it in both directions at once (fd never armed → never wakes; a gate
stuck true → never sleeps). The outbound/inbound asymmetry of sd-bus (synchronous calls
self-pump) is what let a half-tested integration look alive for a whole phase.

**How to apply:** the re-gate path, sized and concrete: (1) make optin-bell-check idempotent —
reset the notification state's dnd (or run the shell with a clean state file) before asserting
the start state; (2) harden its click step to wait for a compositor-side proof of pointer
focus ("focus pointer layer" debug line or the client cursor-shape enter), re-issuing the move
on timeout; (3) re-run under the broker on 3fd17c9 and capture under evidence/. If the focus
variance reproduces against a clean base, file it there — the branch is not the suspect.

Rule proposal: **2nd strike of the panel loop's wake-discipline family**
([[lumen-panel-p2-closeout]] 2026-12-04: bus_source prepare/check mismatch, 0-timeout ~830k
wakes/s at idle, fixed 633ff6c; here: fd never armed → never wakes + tick gate stuck true →
never sleeps): every panel loop source lands with a hermetic pin of BOTH directions — idle
prepare() reports timeout −1 (a sleep assertion) and the stimulus (fd readable / pending
term) flips it to 0 with dispatch running. A seat probe must not be the only instrument that
can see a dead source.

Related: [[lumen-adr014-shell-dbus52-tray-gate]] (the landed §5.2 server side),
[[lumen-adr014-shell-dbus52-land]], [[lumen-panel-p2-closeout]] (strike 1 of the wake
family), [[lumen-panel-core-module]], [[lumen-adr014-t5-no-panel-shell-dbus]],
[[lumen-app-smoke-known-noise]].

**2026-12-05/06 night, unblock attempt (post-gate):** the gate's blocking gap (no
final-tree optin-bell probe run) was attacked with the probe fixes the gatekeeper
prescribed, committed on the branch: f271677 — start-state normalization (SetDnd false +
ClearHistory through io.lumen.Shell itself; the shell persists dnd/history in its state
file, so a run after a failed one inherited dnd=true) and a pointer-focus proof (await
the compositor's 'focus pointer layer' line before injecting, re-issue up to 3×);
follow-up — the normalization block originally ran before state() was defined (every
read died 'command not found'; reordered, committed). Three reruns, three DIFFERENT
failures: (1) the ordering bug above; (2) normalization PASS (owned/dnd=false/unread=0)
then the focus variance — 3 move attempts, compositor never logged pointer focus; (3) a
fresh uinput holder (event16 recycled, ABS+REL+wheel confirmed, EVIOCGKEY all-buttons-up
— the stuck-button theory died) → the strip drew LATE (vulkan first-frame 229 ms) and
the panel's shell_link discover missed the shell that was provably on the bus. Forensics:
injected ABS events DO reach the kernel (injector records match), the compositor opens
the device, but the WM never processes motion — INTERMITTENTLY: a bare minimal
compositor processed an injected motion at ~00:10 (cursor-present latency line with the
injector's own input_us, 29 ns apart) and an identical one at ~00:14 processed nothing;
a VT away-and-back (logind device re-arm) did not revive it. Conclusion: the seat's
input pipeline itself is flapping tonight — beyond the probe, the task and the rig.
State: the branch carries the probe fixes (durable); the gate stays BLOCKED (correctly —
no genuine final-tree probe verdict exists); tasks panel-tray-move / optin-tray-bell-smokes
/ m6-asbuilt-landing remain dependency-parked. Next session: healthy-state re-run —
probably after a reboot (16h+ uptime under two parallel sessions' carnage: the /tmp
quota flood, the yes wedge, repeated cgroup joins) — then the continuation run
(re-gate task 2 with the probe, merge, tasks 3-5, M6 + as-built).

Continued 2026-12-06 in [[lumen-adr014-panel-bell-link52-closeout]]: post-reboot probe PASS,
397d37d re-gated, merged c58ccdd into main + pushed, review 4/4/0 fixes (50 ms bus bound,
atomic refetch), second BLOCK on probe freshness (2nd strike → rule proposal).
