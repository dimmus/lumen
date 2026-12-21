---
name: lumen-soname-brick
description: "2026-12-21 notebook iritur: pacman -Syu 17:34 upgraded libdisplay-info 0.3.0-1→0.4.0-1 (soname .so.3→.so.4); every C++ binary of the hand-installed /usr Lumen stack (installed 2026-12-09) failed at load status=127 — lumen-dm's greeter died in ~81 ms ×3 → start-limit-hit with zero Lumen logs; readable evidence only in the PREVIOUS boot's user-unit journal (19:07 login attempts, status=127 + missing-library line); fixed 19:14–19:18 by rebuilding main 98c003d + sudo cmake --install build/release --prefix /usr; side effect: install snapshot moved 2026-12-09→main 98c003d"
summary: "2026-12-21 iritur: libdisplay-info .so.3→.so.4 bricked the /usr Lumen stack (lumen-dm greeter silent status=127); fix = rebuild main + cmake --install /usr; diagnose via prev-boot journal + ldd"
modules: deploy, cmake
topics: environment, lumen-dm, packaging, install, soname, pacman, systemd, host-iritur
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-21 on the **notebook** (iritur, [[lumen-notebook-hw]]): a `pacman -Syu`
soname bump silently bricked the hand-installed `/usr` Lumen stack and took down the
ADR-015 split-VT display manager (docs/adr/015-display-manager.md); fixed the same
evening by rebuilding main and reinstalling. First recorded strike of this class (the
2026-12-02 cmake 4.5 pacman upgrade, [[lumen-cmake45-drop-std-shim]], was a build-tool
adaptation caught at configure time — this one fails at process load, invisibly).

- **Symptom (19:08, after the day's reboot):** `lumen-dm.service` failed three times with
  "split VT: greeter exited during startup" → `start-limit-hit`; each attempt's greeter
  PAM session for `lumen-dm` (uid 964) opened and closed within the same second (~81 ms
  per attempt). No Lumen error output anywhere in the journal — a shared-library loader
  failure happens before any logging.
- **Root cause:** `pacman -Syu` at 17:34 upgraded `libdisplay-info` 0.3.0-1 → 0.4.0-1
  (soname `.so.3` → `.so.4`). The system install (`/usr` prefix, from 2026-12-09) still
  required `libdisplay-info.so.3`; only `.so.4` existed. Every C++ Lumen binary failed at
  load with `status=127` "error while loading shared libraries: libdisplay-info.so.3":
  `lumen-compositor`, `lumen-shell`, `lumen-panel`, `lumen-settings`, `lumen-ui-demo`,
  `/usr/libexec/lumen-dm` (the greeter). NOT affected (verified: no libdisplay-info
  linkage): the Rust split-VT broker `/usr/libexec/lumen-greetd-split-vt` and
  `lumen-ctl`.
- **Key diagnostic:** the broken greeter logs nothing — the readable evidence was in the
  PREVIOUS boot's user-unit logs: the owner's 19:07 login attempts (after the upgrade,
  before the reboot) showed `lumen-compositor.service: Main process exited, code=exited,
  status=127` plus the missing-library line from the lumen-compositor unit. When the DM
  greeter "exits during startup" silently, read the previous boot's user-unit journal for
  `status=127` loader failures and `ldd` every installed binary for "not found".
- **Fix (19:14–19:18):** rebuild current main at `build/release`
  (`cmake --preset release`, `ninja -j4`, ~1486 steps), then
  `sudo cmake --install build/release --prefix /usr` — the same flow as the 2026-12-09
  install. The install re-ran the ADR-015 provision idempotently (sysusers conf
  up-to-date, broker payload content-verified, "lumen-dm: enabled"). Then
  `sudo systemctl reset-failed lumen-dm.service && sudo systemctl restart lumen-dm.service`.
- **Verified after the fix:** service active (running); the greeter logind session
  (class greeter, tty1, seat0) alive >12 s (previously died <1 s); greeter process
  `lumen-dm` running; `ldd` sweep clean — all six C++ binaries resolve `.so.4`, zero
  "not found" (re-confirmed 2026-12-21 post-fix; install mtimes 19:17).
- **Side effect to note (owner-visible):** the reinstall moved the system install from
  the 2026-12-09 snapshot to main `98c003d` — 12 days of landed work (tablet-v2
  advertising, wlr-virtual-pointer revival, gamma-LUT research) is now what the seat
  runs. Flagged to the owner here and in the writer handoff.

**Why:** any Arch soname bump of a Lumen link dependency (libdisplay-info, libdrm,
libxkbcommon, mesa, …) silently bricks the hand-installed `/usr` stack at the next fresh
process spawn — running processes keep their old mappings, so only fresh logins and DM
starts fail, hours after the upgrade that caused it, with no log line from the dying
process.

**How to apply:** a `.so.N` symlink pointing at `.so.N+1` is NOT an acceptable fix (it
is an ABI change). The fix is always: rebuild current main + `sudo cmake --install
build/release --prefix /usr` on this host, then `sudo systemctl reset-failed
lumen-dm.service && sudo systemctl restart lumen-dm.service`. To diagnose a silent
greeter death: `journalctl -b -1 --user -u lumen-compositor` (status=127 loader
failures) plus `ldd /usr/bin/lumen-* /usr/libexec/lumen-* | grep -B2 'not found'`. An
`ldd` sweep is the quick post-upgrade health check for the installed stack.

Related: [[lumen-notebook-hw]] (host), [[lumen-cmake45-drop-std-shim]] (the other
pacman-upgrade incident — build-time, not load-time), [[lumen-compositor-tablet-wire]],
[[lumen-wlr-virtual-pointer-port]], [[lumen-drm-gamma-commit-path]] (the landed work the
reinstall pulled onto the seat).
