# Lumen Protocol IDL Pack

Wayland protocol definitions for the Lumen desktop stack.

## Layout

```
protocols/
├── manifest.toml          # Full protocol registry (upstream + lumen)
├── lumen/                 # Private Lumen DE protocols
│   ├── zlm_shell_v1.xml
│   └── zlm_panel_v1.xml
└── upstream/              # Fetched by scripts/fetch-protocols.sh
    └── wlroots/           # wlroots' protocol/ (input-method-v2, virtual-keyboard-v1)
```

## Lumen private protocols

| Protocol | Interfaces | Access |
|----------|------------|--------|
| `zlm_shell_v1` | shell, toplevel, workspace, policy bridge, window rules | Privileged shell only |
| `zlm_panel_v1` | the panel process's session state and toplevel facts (ADR 014 phase 1) | Session-wide (`deny_sandboxed`); no privilege check, hidden from sandboxed clients |

Interfaces in `protocols/lumen/zlm_panel_v1.xml`:

| Interface | Role |
|-----------|------|
| `zlm_panel_v1` | Root (version 1, no error enum), served by the compositor's `wire_panel.cpp` beside the wlr foreign-toplevel manager. Toplevel events name the client's own `zwlr_foreign_toplevel_handle_v1`: `created(toplevel, seq)` — creation order; `flags` (`not_responding` 0x1, `demands_attention` 0x2, `sticky` 0x4, `modal` 0x8); the icon group as `zlm_policy_bridge_v1` v6 (XDG icon name; sealed memfds of premultiplied ARGB8888); `workspace` — the client's own `ext_workspace_handle_v1`, null for a sticky window, per ADR-011 W3's ordering; `done()` closes each batch (the bind dump, then one atomic change). The session state the shell gets (`capture`, `config` / `config_diagnostic` / `config_done` — the same sealed bytes and report, the diagnostic carrying the key separately). Requests: `hold_exclusive_zones()` (ADR 014 §5.4's zone-hold owners) and `logout()` (zlm_shell's `request_logout` semantics) |

Interfaces in `protocols/lumen/zlm_shell_v1.xml`:

| Interface | Role |
|-----------|------|
| `zlm_shell_v1` | Root (version 7); exposes workspace manager, policy bridge, window rules; logout (v3); key grabs (v4); the session lock's `lock_state` and `lock_requested` (v5); `capture_state` (v6); the configuration (`config` memfd, `config_diagnostic`, `config_done`) and shell actions from the compositor's bindings (`action`), held actions (`held_action`) (v7) |
| `zlm_held_action_v1` | A hold on the keyboard while a held binding's modifier is down (v7, the window switcher): `key(keysym, modifiers, binding, serial, time)`, `released`, `cancelled`; `destroy` ends it |
| `zlm_key_grab_v1` | A key combination held by the shell (v4): `activated(serial, time)`, `refused(reason)`; the `not_inhibitable` flag (v6) |
| `zlm_toplevel_v1` | Compositor-owned handle for mapped xdg toplevels |
| `zlm_workspace_manager_v1` / `zlm_workspace_v1` | Deprecated (v7), never implemented: workspaces are ext-workspace-v1's |
| `zlm_policy_bridge_v1` | Shell intent → compositor execution (focus, geometry, stacking); v6: window icons (sealed memfds), parents, the bell; v7: `toplevel_workspace` (the window's workspace as the shell's `ext_workspace_handle_v1`), the `sticky` flag, `minimized` state |
| `zlm_window_rules_v1` | Session window rules (config-driven) |

Key design points:

- **ext-workspace-v1 is required by zlm** — v7's `toplevel_workspace` names an
  `ext_workspace_handle_v1`, so the zlm glue links ext-workspace's interface tables and
  ext-workspace-v1 is a protocol in `manifest.toml` (fetched by `fetch-protocols.sh` like
  the other staging protocols). The compositor serves it to every unsandboxed client; the
  shell's workspace indicator is one of them.
- **`zlm_toplevel_v1`** — compositor-owned handle (shell never uses client `xdg_toplevel`)
- **State sync** — `snapshot_*` batch on bind, then delta events
- **Stacking** — `set_toplevel_stacking_index` (valid Wayland IDL)
- **Shell chrome** — panels, docks, and server decorations use upstream protocols or compositor internals, not private wire objects

See [../docs/subsystems/shell-state-sync.md](../docs/subsystems/shell-state-sync.md).

## Generate C++26 bindings

```bash
cmake --build build --target wl-scanner-cpp
./build/wl-scanner-cpp \
  --input protocols/lumen/zlm_shell_v1.xml \
  --module lx.wayland.protocols.lumen \
  --output-dir build/generated/protocols
```

Outputs per protocol:

- `*.cppm` — opcodes, enums, interface metadata
- `*.dispatch.cppm` — dispatch tables for `ProtocolDispatcher`
- `*.gen.cpp` — module implementation units

## Upstream protocols

```bash
./scripts/fetch-protocols.sh   # reads manifest.toml via protocol_manifest.py
```

Every protocol in `manifest.toml` is generated; code that serves or speaks one tests its
`LUMEN_PROTOCOL_<XML_STEM>` definition, so a protocol whose XML was not fetched builds out.
The protocols of the app-compatibility and capture work (ADR 009): the commit-path ones (fifo, commit-timing, tearing-control,
content-type, single-pixel-buffer, alpha-modifier — served since Part 1), the window and
session ones (xdg-dialog, xdg-toplevel-icon, xdg-system-bell, xdg-foreign v1 and v2,
keyboard-shortcuts-inhibit, ext-data-control and wlr-data-control v2, security-context —
served since Part 2), the pointer ones (pointer-constraints, relative-pointer,
pointer-gestures v3 — served since Part 3), and the capture ones
(ext-foreign-toplevel-list, ext-image-capture-source, ext-image-copy-capture and
wlr-screencopy v3 — served since Part 4). ext-background-effect-v1 (blur regions,
rendering-performance.md "Backdrop blur") is served with the blur capability where the
composite backend draws it (GL ES 3, Vulkan) and none on the CPU path. color-management-v1
(wp_color_manager_v1 version 3, rendering-performance.md "Colour management") offers
parametric image descriptions where the backend draws them (Vulkan, GL with highp, CPU) and
the outputs' SDR sRGB description always; ICC and Windows-scRGB are not offered.
xdg-toplevel-drag-v1 (staging) is served like xdg-dialog — a per-window feature, an
unprivileged global every client may bind: a `wl_data_source`'s drag moves the toplevel
attached to its `xdg_toplevel_drag_v1` with the pointer (KWin and Hyprland semantics — a
plain move, no snap zones), the attached window is no drag target, and the move ends with
the drag.

zwlr_foreign_toplevel_management_v1 (wlr-foreign-toplevel-management-unstable-v1, from
wlr-protocols, served at version 3 — ADR 009 Part 4's amendment) is the window list and the
window requests of taskbars and switchers: for clients that are not the shell, what
`zlm_policy_bridge_v1` is to lumen-shell. Every mapped window with its title, app id, state,
outputs and parent; `activate`, `close`, minimize, maximize and fullscreen on it
(`wire_wlr_foreign_toplevel.cpp`). Like ext-foreign-toplevel-list beside it, it is offered to
every unsandboxed client and hidden from sandboxed ones; `zlm_shell_v1` is unchanged.

Sources: `[upstream]` (wayland, wayland-protocols at `wayland_protocols_tag`), `[wlr]`
(wlr-protocols), and `[wlroots]` — wlroots' own `protocol/` directory at a release tag
(0.20.2), fetched with a sparse checkout into `upstream/wlroots/`. It provides
`input-method-unstable-v2` and `virtual-keyboard-unstable-v1`, the pair fcitx5 and ibus
speak. wayland-protocols' experimental `xx-input-method` (`xx_input_method_v1`) is not
generated: no shipping input method speaks it, and an interface nothing uses would only cost
build time. The newer `zwp_virtual_keyboard_v1.invalid_keymap_format` error (value 1) is in
wlroots main but not in the 0.20.2 XML; the compositor posts its wire value.

zwlr_virtual_pointer_manager_v1 (wlr-virtual-pointer-unstable-v1, from wlr-protocols,
served at version 2 — ADR-007 Part 6) is the pointer sibling of that virtual keyboard: a
client-created pointer device — what `wlrctl` and wayvnc's input path speak — whose
requests ride the seat's own pointer path and are never user activity (no idle resume, no
display wake, the waking-press swallow is a device-only gate). Like the virtual keyboard
it is a session-wide global hidden from sandboxed clients, served by
`wire_virtual_pointer.cpp` behind the `LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1` →
`LUMEN_HAS_VIRTUAL_POINTER` guard chain (`wire_install.cpp`).

### Building with a protocol, or without it

Every manifest protocol whose XML is present gets C glue and a compile definition,
`LUMEN_PROTOCOL_<XML_STEM>=1` (`ext-idle-notify-v1.xml` gives
`LUMEN_PROTOCOL_EXT_IDLE_NOTIFY_V1`), on `lumen-protocol-glue` and so on every target that
links it. Code that needs a protocol's generated header tests that definition, never
`__has_include` on the header: a header that appears after a first build changes no compile
command, so ninja would not recompile and ccache would hand back the object built without it.

A missing XML is a configure warning that lists every missing file. `fetch-protocols.sh`
touches `upstream/.fetch-stamp`, which the build lists as a configure dependency together with
`manifest.toml`, so the next `cmake --build` after a fetch re-configures by itself.

## Privileged client model

The compositor advertises `zlm_shell_v1` only to clients that pass:

1. Same session UID (`SO_PEERCRED`)
2. Shell binary path match (configurable)

Beside it, the session-wide globals — hidden from sandboxed clients (a security-context
client), open to every other client of the session UID: `zwlr_foreign_toplevel_manager_v1`,
`ext_foreign_toplevel_list_v1`, `ext_workspace_manager_v1`, the capture pair, the data-control
pair and — ADR 014 phase 1 — **`zlm_panel_v1`** (`protocols/lumen/zlm_panel_v1.xml`,
`wire_panel.cpp`). It carries no privilege check at bind: what protects it is the deny-sandboxed
advertisement, the same rule the wlr foreign-toplevel manager beside it follows, since its
toplevel events name the client's own wlr handles and its session state is the shell's own
(`capture`, the configuration's sealed memfd).
