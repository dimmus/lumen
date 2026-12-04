---
name: lumen-panel-p2-closeout
description: "2026-12-04 notebook: ADR-014 p2 close-out — startup pin drives run()'s own connect_to_display, config memfd ::pread (errno=5 gone, config_done(1,1,0,0) on seat), kept global names; 3 commits 6707b05..fc2bb63 merged 4614e23, ctest 157/157 (162 reg), probe 13/13 (19246 px/228 col, binds=0); discover() self-skip LEFT OPEN (no hermetic pin)"
summary: "ADR-014 p2 close-out 2026-12-04: 3 commits merged 4614e23, ctest 157/157, probe 13/13 (19246 px/228 col, binds=0, zero errno warns); discover() self-name skip left open (no hermetic pin)"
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
Final tree **`fc2bb63`**; landed as merge **`4614e23`** on main, merged tree re-gated
(ctest 157/157, 162 registered) and pushed (main `6c41fe7..4614e23`).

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

**disclaimer:** this record documents the 5th-strike item (bypassed/vacuous pin) as CLOSED:
the seam's call site is inside `run()` itself, and the counterfactual runs against the
production member — not a copy behind a flag.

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
  strip colours** (supersedes 19249/226 and 19234/229; round-1 numbers and the 03:28
  pre-final tickets appear nowhere in the new record).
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
And when a smoke row in the T1/T3 family fails once, run the alternate before calling it a
regression — but keep both logs.

Rule proposal: **counterfactual-first pins** — a pin whose counterfactual was not executed
this session is not evidence (the ask's 5th-strike discipline, now three strikes as a class:
ad930b1's bypass, the 03:28 stale-smoke family, vacuous seams). Mechanical check: every
commit message claiming a regression pin cites the counterfactual run's failing CHECK line,
and the gate greps for it.

Rule proposal: **smoke-flake alternates** — a smoke FAIL whose row is in a documented flake
family is dispositioned by one alternate run with both tickets recorded; a second consecutive
fail is a regression to stop on.
