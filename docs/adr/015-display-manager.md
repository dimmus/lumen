# ADR 015 — Lumen display manager

**Status:** Accepted — amended 2026-12-08: the split-VT broker is the display manager
under the canonical `lumen-dm.service`; the plain same-VT path is removed. Real-seat
login/logout verification still owed (boot-workaround note stands until it passes).
**Date:** 2026-11-26
**Scope:** `executables/lumen-dm/`, system display-manager deployment, and the login handoff.
**Deciders:** project owner
**Related:** [ADR 011](011-session-and-window-management.md), [ADR 010](010-gpu-ui-engine.md)

## Context

`lumen-session` starts the desktop after authentication. It already works from a console
login or as an external display manager's Wayland session. Lumen needs its own graphical
login at boot, without duplicating PAM or making the desktop compositor accept a greeter
session or a new privileged client.

**Amendment force (2026-12-07/08).** The plain same-VT service was measured showing
~0.9 s of console text at every login (journal: greeter PAM close .006 s → logind
resets VT1 to text → compositor KMS-open .136 s → Vulkan .707 s → ready .801 s). On
2026-12-08 the owner chose to remove the plain path rather than mask it — the
separately considered early-solid-frame compositor work was dropped — and to promote
the split-VT broker handoff, which never shows that gap by construction, to the
display manager of record.

## Decision

- `lumen-dm.service` is a system unit enabled through `display-manager.service`, not a
  user unit. It runs a greetd daemon on seat0 and leaves other gettys alone. Amended
  2026-12-08: that daemon is the patched split-VT broker (`lumen-greetd-split-vt`;
  stock greetd is insufficient), the greeter owns VT1 and the authenticated session
  VT7, and the install provisions and enables the unit when the broker package is
  present — never clobbering a genuine foreign display manager's alias. The separate
  plain same-VT service and its greetd config were removed.
- greetd and the distro PAM stack own authentication, account policy, credentials and
  logind sessions. The greeter connects only to greetd under its dedicated, non-login
  UID. The service's `UMask=0077` restricts greetd's socket when it is bound, before
  greetd assigns it to that UID. The authenticated session's file mask remains a PAM
  policy and is part of the deployment check.
- `lumen-dm` is the only display process before login. It opens its own local
  `greeter` logind session on `seat0` with non-forced control, takes input and DRM
  devices through logind only, and renders one form to an atomic KMS output. The
  ordinary desktop still rejects greeter sessions. The form reuses `lx.ui` and
  the existing CPU primitive renderer, with bounded cached pixels and two KMS
  buffers on the active output. No Wayland display, desktop shell, clipboard,
  IME service, or GPU context runs before login. Prompt secrets never enter UI
  text; only the masked representation does.
- Only a successful PAM conversation may schedule a session. The only command sent is
  the installed `lumen-session`, shell-quoted because greetd launches it via `/bin/sh`.
  `XDG_SESSION_TYPE=wayland` is supplied before PAM opens that session. The greeter
  stops input and presents, clears its conversation, and releases DRM and logind
  control before exiting. greetd starts the user session only after the greeter
  exits and reopens the greeter when the user session ends (amended 2026-12-08:
  under the split-VT handoff — now the only shape — the broker starts the user
  session while the greeter is still visible; the greeter exits after the
  kernel-confirmed presented flip, as the split-VT section below specifies). No
  greeter environment or device descriptors cross the handoff. The existing
  launcher still owns the user's login-shell setup and user-manager environment.

### Split-VT handoff — the display manager (amended 2026-12-08)

The 2026-12-08 owner decision promotes what this section called an opt-in preview
to THE Lumen display manager, under the canonical names. The broker package
(`deploy/lumen-dm/broker/`, `lumen-greetd-split-vt`) installs the canonical
`lumen-dm.service` (alias `display-manager.service`; `Conflicts` on the tty1 and
tty7 gettys and `greetd.service`) and the canonical `/etc/lumen-dm/greetd.toml`
(`vt = 1`, `switch = true`, `user_vt = 7`); the plain same-VT service and its
greetd config are deleted. The deployment rationale is measured, not aesthetic:
the plain path showed ~0.9 s of console text at every login (Context, above),
while the broker handoff is flicker-free by design.

The broker reserves VT1 for the greeter, VT7 for the authenticated desktop,
and leaves VT2 available for recovery. The broker keeps the greeter visible while
PAM opens the user session and Lumen prepares its inactive KMS path. It asks
logind to activate the desktop after verifying `KD_GRAPHICS` and readiness on a
private Unix socket. The greeter exits after the broker receives a fresh response
from a physical content flip with working input.

On orderly logout the compositor keeps its display until the broker confirms
that the replacement greeter owns the foreground graphics VT. Startup and return
have bounded failure paths. The broker checks the foreground before each switch
and abandons recovery after observing a third VT. Logind offers no atomic
foreground check and switch, so concurrent manual VT changes remain a race to
test. The authenticated desktop and the greeter retain separate UIDs and logind
controllers, and no DRM or input descriptors cross that boundary.

At startup or after broker death, the broker starts the greeter without activating
VT1. If VT1 is already foreground at boot, no switch is needed. Otherwise the
operator returns to VT1 manually once the greeter has started. If a previous
session still occupies a reserved VT, startup can fail rather than taking it over.

Keep the installed boot workaround until real-seat login and logout tests pass
with `fbcon=vc:2-63` omitted. Display a recovery login on VT2 and check the
physical screen alongside KMS and VT traces. With the plain path removed, rollback
is `sudo systemctl disable --now lumen-dm.service` and a return to console logins
(`systemctl set-default multi-user.target`) or to the previous display manager —
there is no plain-shape service to fall back to.

## Consequences

The desktop stays Vulkan-first. The login screen is a single local UI with no
client composition; it uses the existing CPU renderer into cached form-sized
memory and writes the changed pixels to KMS without reading the scanout mapping.
Two buffers avoid drawing into the active scanout, and idle does not schedule
frames. There is no fallback to another compositor. The earlier Weston-backed
candidate is retained as the performance and functional reference; savings must
be measured with matching display settings on the same host.

As amended 2026-12-08, the greetd dependency is the patched broker: the distro
package is insufficient (its daemon has no split-VT handoff), so the
`lumen-greetd-split-vt` package built from `deploy/lumen-dm/broker/` is the daemon
of record and ships the canonical unit and config; the Lumen install keeps staging
only the greeter binary, the sysusers fragment and the provision. A capability is
lost with the plain path, recorded honestly: the broker's `user_vt` mode forbids
greetd's `initial_session`, so automatic login is not available under the
split-VT shape.

Acceptance requires native boot, failed-login recovery, repeated login/logout without
stale processes or sockets, VT recovery, and bounded crash recovery on the real seat.
Compare time to interactive greeter and idle greeter-stack PSS/wakeups on the same host;
compare login-to-first-frame against the existing console startup. `READY=1` without
visible scanout and working input is not a successful handoff.
