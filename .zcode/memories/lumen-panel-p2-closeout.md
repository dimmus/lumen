---
name: lumen-panel-p2-closeout
description: "2026-12-04 notebook: ADR-014 p2 close-out — startup pin drives run()'s own connect_to_display, config memfd ::pread (errno=5 gone, config_done(1,1,0,0) on seat), kept global names; 3 commits 6707b05..fc2bb63 merged 4614e23, ctest 157/157 (162 reg), probe 13/13 (19246 px/228 col, binds=0); discover() self-skip LEFT OPEN (no hermetic pin); tree later grew review-round commits — final tip 7a6e81b NOT_READY unmerged, see lumen-panel-p2-closeout-rounds"
summary: "ADR-014 p2 close-out 2026-12-04: fixes merged (4614e23/6f20701/76f780e), ctest 157/157, probe 13/13; discover() self-skip left open; NOT_READY landing gap on tip 7a6e81b — see closeout-rounds"
modules: lx.shell.panel, tests, .zcode
topics: adr014, panel, wayland-client, dbus-harness, seat-probe, review-noise
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-04 on the **notebook** ([[lumen-notebook-hw]]; i915+nouveau, hasvk hardware
Vulkan). Task `panel-p2-close-not-ready`, worktree
`/home/dimmus/lumen-wt/panel-p2-close-not-ready`, branch
`zcode/task/panel-p2-close-not-ready` (cut from `panel-startup-and-shell-link-fix` `adb1845`).
Tree at this record's writing **`fc2bb63`**, landed as merge **`4614e23`** on main, merged
tree re-gated (ctest 157/157, 162 registered), pushed (main `6c41fe7..4614e23`). (Superseded
same day by the review round: the branch grew `10451b9`/`3df2fb2`/`7a6e81b` — the task's
final tree is `7a6e81b`, left unmerged/unpushed at the NOT_READY verdict;
[[lumen-panel-p2-closeout-rounds]].)

**Built / fixed** (3 commits, each with an executed counterfactual):
- `6707b05` — the startup wire pin's production arm drives `panel_app::connect_to_display`,
  the member `run()` itself connects through (handler registered before `client_.connect`,
  result shape keeps the `get_error()` logging). Counterfactual: inverting the registration
  inside the member → pin FAILs at `CHECK(toplevels_bound)` (the 5th-strike vacuous-pin shape,
  [[lumen-panel-startup-and-shell-link-fix]], origins [[lumen-panel-core-module]] — closed).
- `ff6f429` — `read_config_fd` reads the compositor's sealed config memfd by offset
  (`::pread` at `got`, mirroring `bridge.cppm:321-323`), keeping the errno-naming. Pinned by
  `panel_config_read_reads_an_eof_offset_memfd` through the `config_reader` seam (the
  production reader defined in app.cppm's anonymous namespace), whose memfd's offset sits at
  EOF exactly as the compositor's `::write` loop leaves it. Counterfactual: `::read` fails
  it at `CHECK(config_reader::read(...) == 0)`.
- `fc2bb63` — the bound toplevel globals keep their names after the bind (the
  `!toplevels_.bound()` guard prevents rebinding), so `on_global_remove`'s teardown is no
  longer dead code. Pin: after a wire bind on the in-process compositor,
  `globals::global_removed(app, wlr_name)` drives `on_global_remove` on the app's own
  connection — toplevels torn down, both names zeroed, workspaces stay bound.
  Counterfactual: restoring the zeroing fails at `CHECK(zlm != 0 && wlr != 0)`.

**disclaimer:** the 5th-strike item (bypassed/vacuous pin) is CLOSED here — the seam's call site is inside `run()`, the counterfactual runs against the production member.

**Left open — `discover()` skips its own unique bus name** (TODO row current): the 5-line
skip (`sd_bus_get_unique_name` + strcmp-skip) was written and green end-to-end, but **no
hermetic pin exists in the socketpair harness**: its client is not a bus client — no
`Hello`, no unique name (`sd_bus_get_unique_name` → `-EINVAL`, even owning-thread after
successful calls), incoming messages carry no sender — and making it a bus client breaks the
harness outright (Hello handshake dies `EBADR` "Invalid request descriptor" against the
reply-sender validation plus the harness's `sd_bus_set_sender` stamping). Next attempt needs
a name-assigning bus in the loop (a real `dbus-daemon` under the test's control) or a
production seam independent of bus-client state. The harness findings are new (not in
[[lumen-panel-startup-and-shell-link-fix]] or [[lumen-panel-executable-tests-deploy]]).

**Evidence** (artifact dir `evidence/2026-12-04-panel-p2-close-not-ready/`, ignored by git;
`GATES.md` inside cites exactly the tickets below):
- Suite: `ctest --test-dir build/test --output-on-failure -LE bench` → 157/157 (100%),
  `ctest -N` = 162 registered; `diff-hygiene.sh zcode/task/panel-startup-and-shell-link-fix`
  → exit 0; build/release and build/test `liblx.shell.{panel,shared}.so.0.3.0` cmp-identical.
- Brokered default smokes (final tree): drag-smoke **PASS** 11/11
  (`ticket-20261204064814-1011883-17745`); app-smoke run 1 FAIL on T3 only (`fifo discarded
  2 > 1`) / run 2 **PASS** with the 5 documented WARNs (`ticket-20261204065937-1029828-19772`)
  — the documented T1/T3 timing-flake family ([[lumen-app-smoke-known-noise]]: "alternate
  runs before calling it a regression"); the A/B pair is on disk.
- Brokered opt-in seat probe: `seat-lock.sh with smoke panel-p2-probe` →
  `ticket-20261204070951-1046935-3663`, **13/13 PASS** — 4 startup markers,
  **zero `errno=` warns** and wire `zlm_panel_v1#26.config(fd 9, 11107, 1)` →
  `config_done(1, 1, 0, 0)` (the config now applies live; before the fix every non-empty
  generation died synthetic-EIO and the panel ran on defaults), `zlm_shell_v1` advertised +
  `binds=0` + no protocol error, grim 3200×1800 with **19246 differing px / 228 unique
  strip colours** (supersedes 19249/226 and 19234/229; no round-1 or 03:28 tickets remain).
- Landed: merge `4614e23` (main content identical to the gated branch over
  modules/tests/CMakeLists/deploy/executables — diff empty), re-gated (157/157, 162 reg),
  pushed main + the task branch over SSH.

**Why:** the pin must have its call site inside the production function it purports to pin —
when the seam and `run()` duplicated two lines, only the seam was pinned and the ordering fix
was unproven; and a one-line OS-semantics fix (offset-ful read of an EOF-offset fd) needs its
counterfactual run, not asserted.

**How to apply:** next time a socketpair sd-bus harness needs "the connection's own name",
don't reach for bus-client mode — the server-mode socketpair has no name assignment and the
Hello handshake conflicts with `sd_bus_set_sender`; either run a real `dbus-daemon` in the
test or design the production code so the self-name is derivable without bus-client state.
And a T1/T3-family smoke FAIL gets one alternate run before it is a regression — keep both logs.

Rule proposal: **counterfactual-first pins** — a pin whose counterfactual was not executed
this session is not evidence (the ask's 5th-strike discipline, now three strikes as a class:
ad930b1's bypass, the 03:28 stale-smoke family, vacuous seams). Mechanical check: every
commit message claiming a regression pin cites the counterfactual run's failing CHECK line,
and the gate greps for it.

Rule proposal: **smoke-flake alternates** — a smoke FAIL whose row is in a documented flake
family is dispositioned by one alternate run with both tickets recorded; a second consecutive
fail is a regression to stop on.

**Update 2026-12-04 (later, main `76f780e`): the ADR-014 M1–M5 gates ran and reshaped the
tree.** Two seat bugs found and fixed by the gates themselves: (1) the panel's wlr v3 handle
listener had no `parent` slot — the compositor sends `parent` in every dump to v3 clients
(`sync_parent`, wire_wlr_foreign_toplevel.cpp:338), so any mapped window aborted the panel
("listener function for opcode 7 … is NULL"; the opt-in probe never saw it — it runs no xdg
toplevels); fixed `c8a43f0`, pinned by a real mapped xdg client in the startup pin
(counterfactual: slot removed → the exact seat abort). (2) `bus_source::prepare` reported
sd-bus's timeout but `check()` honored only fd-readability — a standing expired deadline
woke the loop at 0-timeout ~830k/s without ever dispatching `process()`: one core at idle
(9989 ms CPU per 10 s vs the shell's 0); fixed `633ff6c` (prepare ready at `timeout_ms()==0`,
check matches; A/B `panel-idle-fixed2` ticket-20261204083728-1127300-14163: ctxt=0 cpu_ms=0).
Gate verdicts on `633ff6c` (3 brokered rounds per config, `…/m-gates/M-GATES.md`): M1 pass
(panel 11.7–12.2 MB ≤ default shell 12.4–13.2 MB; total increase ~2.6–2.9 MB goes to the
owner), M4 pass, M5 pass (panel starts ~2 ms faster), **M2 FAIL for the opt-in strip**: 240
hover alternations reach the surface on the wire, zero hover-driven commits (default 240/240
at p50 0.5 ms) — `strip_cell_node::on_interaction_changed` never fires on hover transitions
(clicks DO redraw); filed as an open TODO row, M3 unmeasurable until fixed.
**Measurement lessons (notebook)**: `scripts/inject-input.py --pointer` defaults to the VM's
event2 — pass the held uinput mouse's node (`/tmp/uinput-mouse.log` records it); this
kernel's `smaps_rollup` has no `RssAnon` field (use `Pss_Anon`, same field both sides);
`/proc/*/status` has no `ctxt_switches:` — N8's method sums `voluntary_` +
`nonvoluntary_ctxt_switches`; libwayland debug stamps are **UTC** (`calendar.timegm`, not
`mktime`); bridge CLOCK_MONOTONIC→epoch **in-session** (an offset measured minutes later
drifts tens of ms under NTP slewing); the strip commits immediately rather than on frame
callbacks, so a hover pin reads p50 ≈ 0.5 ms.
