# Lumen

A fast, modern Wayland desktop — compositor, shell and UI library — written from scratch in
C++26.

![Lumen: fastfetch and btop snapped to quarters, a notification, the panel](docs/images/desktop.png)

## Why Lumen

- **Fast where you feel it.** On the same real machine as weston and sway (a Broadwell
  notebook, hardware Vulkan): the socket is up in 370 ms (weston 9 s, sway 10.4 s), a
  client's commit reaches the screen in 9.5 ms at the median (weston 22, sway 33), and a
  vsync'd client rides 60.00 fps with a 0.00 ms frame-interval spread. An idle desktop
  costs no measurable CPU: the frame clock stops.
  [Measurements](docs/subsystems/rendering-performance.md#62-start-up)
- **Zero copy.** dma-buf clients are composited where they live (~0.2 ms of render thread
  per frame; a moving 64×64 cursor frame costs 0.09 ms of GPU), with explicit sync, a
  per-surface commit queue (FIFO, commit timing) and presentation feedback that carries
  the real flip time.
- **Never does work twice.** Damage-limited compositing, occlusion culling, covered windows
  throttled to one frame callback a second, screen capture copied from the composite it
  already drew, so an idle screencast is free.
- **Runs on what you have.** Vulkan first, GLES where Mesa has no Vulkan driver (VMs, older
  GPUs), a CPU compositor where the only GPU is a software one — picked automatically. The
  display card is found from sysfs, not assumed.
- **Hard to break.** Compositor and shell are separate processes: window management, key
  bindings and workspaces keep working while the shell restarts, and a hung compositor is
  caught by the systemd watchdog.
- **Secure by default.** The privileged shell protocol binds only from the configured shell
  binary; Flatpak apps see no capture, clipboard-control, layer-shell or output-management
  globals.
- **A UI engine of its own.** The panel, launcher, Alt+Tab switcher, notifications, tray
  menus, tooltips and the portal's dialogs are drawn by Lumen's own declarative,
  retained-mode UI engine — descriptors reconciled onto a node tree, damage-scoped GPU
  primitives, text shaped off-thread, themes compiled at load, client-side key repeat —
  no widget toolkit, no shared-memory canvases. An idle shell makes zero context switches;
  a panel redraw costs ~250 µs of CPU. [The engine, measured](docs/subsystems/ui-engine.md)
- **A complete desktop.** Panel, launcher, Alt+Tab, dynamic workspaces, edge snapping and
  optional master-stack tiling per workspace, notifications, system tray, idle and lock,
  input methods (fcitx5, ibus) and portals for screenshots, screencasts and colour picking.
- **Real monitors.** Hotplug, pixel-exact fractional scaling, adaptive sync, VT switching,
  wlr-randr and kanshi, setups remembered per set of monitors.
- **About 50 Wayland protocols**, from xdg-shell to linux-drm-syncobj, ext-image-copy-capture
  and ext-session-lock.
- **Easy to operate.** One `config.toml`, applied as you save it and validated with
  suggestions; `lumen-ctl` for health, outputs, windows and every action.

## Quick start

```bash
./scripts/install-deps.sh            # Arch, Debian testing, Ubuntu 26.04+, Fedora 44+, openSUSE Tumbleweed
cmake --preset release && cmake --build --preset release
./scripts/run-desktop.sh             # from a text console; over SSH add --join-seat-session
```

Log out with the panel's **Log out** or Ctrl+Alt+Backspace. Super opens the launcher,
Super+Return a terminal.

Open **Lumen UI Demo** from the launcher, or run `./build/release/lumen-ui-demo`
from a Wayland session. The searchable catalog pairs live widget and layout examples
with a list of what `lx.ui` supports natively, what it can compose, and what is still missing.
Pass `--theme one-light` or `--theme one-dark` to preview a built-in theme.

For a media file, run `./build/release/lumen-video FILE` — a minimal player on the
same UI stack (play/pause, seek, time, volume, fullscreen) with libmpv's render API
drawing the video onto a subsurface under the controls. Needs `libmpv` at build
time; the build skips it when it is absent (`-DLUMEN_BUILD_VIDEO=OFF` forces that).
One log line a second carries the player stats (`hwdec=`, `drop=`, `fps=`) under
`LUMEN_LOG=info`.

### Graphical login at boot

`lumen-dm` is Lumen's display manager. The login screen is drawn directly through
Lumen's DRM/KMS and input stack — no Wayland compositor runs before login. It
authenticates through greetd's PAM stack (`pam_systemd`, `pam_umask`; `json-c` at
build and run time), starts `lumen-session` as the authenticated user, and returns
on logout. It does not configure automatic login. Keep the distro's PAM policy; do
not use a shared or interactive account for the greeter.

The login is **flicker-free by design**. The greeter stays visible on **VT1** while
the authenticated session starts invisibly on **VT7** — the compositor initializes
as a paused session and takes the display only after logind reports it PREPARED
with a graphics VT, and the greeter exits only after the kernel confirms the
session's first presented flip. The plain same-VT greetd path this replaces showed
~0.9 s of console text at every login (measured 2026-12-07: greeter PAM close
.006 s → logind resets VT1 to text → compositor KMS-open .136 s → Vulkan .707 s →
ready .801 s); the split-VT handoff never shows it. VT2 stays free as the recovery
console.

The `release` preset includes `lumen-dm`; use `-DLUMEN_BUILD_DM=OFF` for a
console-only build. Installing Lumen does not require Weston.

Install (Arch) — build and install the broker package first (the display
manager's daemon: greetd patched with the split-VT handoff — stock greetd is not
sufficient; as its dependency it pulls in `greetd`, whose PAM stack login runs
through and configure checks for), then build and install Lumen; the install
provisions when the broker is present:

```bash
(cd deploy/lumen-dm/broker && makepkg -si)  # patched greetd + lumen-dm.service + greetd.toml
cmake --preset release && cmake --build --preset release
sudo cmake --install build/release --prefix /usr
```

If an older, unowned `/etc/lumen-dm/greetd.toml` was already on the machine,
`makepkg` cannot replace it and leaves the broker's config beside it as
`greetd.toml.pacnew` — merge it before rebooting, or the manager runs the old
same-VT config and the login handoff is not the flicker-free one (the install
warning names the exact file when this happens):

```bash
[ -f /etc/lumen-dm/greetd.toml.pacnew ] && sudo mv /etc/lumen-dm/greetd.toml.pacnew /etc/lumen-dm/greetd.toml
```

The install provisions the display manager itself — no manual systemd steps: it
creates the `lumen-dm` greeter account (`systemd-sysusers`), reloads systemd,
enables `lumen-dm.service` as `display-manager.service`, and switches the default
target to `graphical.target` when the machine would otherwise stay on console
logins. Three cases stay out of the way on purpose: packaging installs (`DESTDIR`)
provision nothing — apply the sysusers fragment and enable the unit on the target
machine; a machine without a booted systemd system manager gets the manual steps
printed; and if `display-manager.service` already belongs to another manager, the
install refuses to take the alias and prints the exact switch commands instead of
forcing it over an active manager. The broker package needs a matching Lumen
install under `/usr`, Linux 6.5 or later, logind, and POSIX ACL support under
`/run`; keep VT7 free.

Before rebooting into the greeter, verify that a text login on **VT2** works
(Ctrl+Alt+F2) — that is the recovery path. On the next boot the greeter takes
**VT1** and your session runs on **VT7**. If recovery is needed, use the VT2 login
(or boot with `systemd.unit=multi-user.target`), inspect
`journalctl -b -u lumen-dm.service`, and run
`sudo systemctl disable --now lumen-dm.service`. The installed files and all parent
directories must be trusted, root-owned, and not writable by ordinary users.
Supervised real-seat login/logout verification is still owed (ADR 015): the boot
workaround (`fbcon=vc:2-63` — fbcon bound to VTs 2–63, kept off VT1, the greeter's
VT) stands until it passes.

## Documentation

- [User guide](docs/user-guide.md) — building and testing, key bindings, the shell, monitors,
  protocols, login session, configuration, `lumen-ctl`
- [Architecture](docs/architecture.md) — processes, module layers, frame pipeline
- [The UI engine](docs/subsystems/ui-engine.md) — `lx.ui` and `lx.ui.host` as built, measured,
  and compared
- [API reference](docs/api/README.md) · [ADRs](docs/adr) · [Agent rules](AGENTS.md)

## License

MIT
