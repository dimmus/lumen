---
name: lumen-app-smoke-known-noise
description: app-smoke groups that fail on unmodified main on this host (Z2–Z6 portal frontend) or flake (T1/T3 timing); check a baseline before blaming a change
summary: "app-smoke groups failing on unmodified main here (Z2–Z6 broken portal frontend) and T1/T3 timing flakes — environmental; check DRM master and a baseline before blaming a change"
modules: scripts
topics: app-smoke, noise
metadata:
  node_type: memory
  type: project
  originSessionId: 04e71aee-9694-428b-9a54-da5aa0caad1c
  modified: 2026-10-28T15:07:54.083Z
---

Measured 2026-10-28 against a clean build of main 6296931 on the vmwgfx VM:
- `app-smoke --only Z`: Z2–Z6 FAIL on main too ("No such interface org.freedesktop.portal.Screenshot" from the xdg-desktop-portal frontend; Z1/Z7/Z8 straight to the backend pass). Environmental, not a regression.
- `app-smoke --only T`: T1 (vkcube rate) and T3 (FIFO dt) flake on both main and branches (SVGA3D present timing); alternate runs before calling it a regression.
- Other sessions run app-smoke/drag-smoke on the same console; a concurrent run makes the second compositor come up without DRM master and every scenario FAIL. Check `pgrep -x lumen-composito` and `pgrep -f "^bash .*-smoke\.sh"` first (a plain `pgrep -f smoke.sh` matches your own shell).

Update 2026-10-29: on main f42b085 Z2–Z6 PASS (177/177 in two runs), so they are no longer known-broken; the new environmental failure is run:(clean log) from '[WARN] compositor.memory: critical pressure' when /tmp tmpfs and other sessions push PSI, reproducible on base binaries. Another session's lumen-vkmark-bench compositor can hold DRM master.

Update 2026-11-15: on the notebook the critical-pressure WARN was **not** PSI — PSI never fired (zero transitions in every failing log); it was the staging pool judging `bytes_mapped()` (size-class rounding + cached spare blocks = two 32 MiB blocks = exactly 100% of the 64 MiB budget). Fixed in memory-pressure-green d24e1f3 by judging `bytes_in_flight()`; final run has zero critical lines — [[lumen-memory-pressure-green]]. The PSI/tmpfs attribution above stays true for the VM's genuine spikes only (PSI path untouched, still fires where real).

Update 2026-11-30 (notebook, first PSI firing seen there — the 11-15 note said PSI never fired on this host): during t5's final-tree app-smoke the monitor watched the smoke's **own** systemd service cgroup (`…/user@1000.service/app.slice/com.zhipu.zcode.server.*.service/memory.pressure`, not /tmp) and a foreign consumer's moderate→critical→normal transient emitted the critical-pressure WARN with the compositor holding 0 KiB staged — one-row flip, `run: clean log` FAIL. Not tolerance-eligible (only BUDGET warns pass, scripts/app-smoke.sh:7928) and not proven by reproduction, so the gate held NOT_READY ([[lumen-adr014-t5-no-panel-shell-dbus]]); a single re-run on the unchanged tree classifies it.

Update 2026-11-30 (t1-judge-warn-attribution): the judge side is now mechanical — app-smoke scopes a critical-pressure [WARN] whose own staged figures read ≤25% of budget into a WARN row (figures + the source cgroup name), and the compositor warn names the watched cgroup itself ([[lumen-psi-warn-attribution]]); the three failed runs this family caused now pass. drag-smoke's judge has no scoping yet (still FAILed on the same line on the t1 final tree), and app-smoke would also scope a genuine own-cgroup event with staged ≤25% — the real fix stays cgroup isolation (systemd-run --scope; debt row on the t1 branch).

Update 2026-11-30 (t1 finish, 34e4bab): drag-smoke's judge got the identical scoping (b41c693) — on the seat both judges now scope the harness-cgroup warn live: drag-smoke PASS (evidence copy 21:02 ticket-…210251 and final tree 21:35 ticket-…213520) and app-smoke PASS 21:35, each WARN row reading `staged 0 KiB of 65536 budget, source com.zhipu.zcode.server.3b44f6b5.service; 1 warn(s) stay verbatim` ([[lumen-psi-warn-attribution]]). The family's open item is unchanged: cgroup isolation (`systemd-run --scope`) — the debt row rides the t1-finish branch and lands with its merge.

**Why:** a session spent a baseline build proving these were not caused by the tiling change.
**How to apply:** treat Z2–Z6 as known-broken and T as flaky until fixed; compare with a baseline when they fail. Related: [[lumen-host-build-run-env]].
