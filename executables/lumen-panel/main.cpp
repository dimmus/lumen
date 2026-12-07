#include <stdio.h>

import std;
import lx.shell.panel;

// lumen-panel [--display NAME]
//
// The top panel as its own process (ADR-014 §1.1): an ordinary unprivileged layer-shell
// client — one strip per output (top layer, anchored top/left/right, 32 px, exclusive
// zone 32, keyboard none, namespace lumen-panel), the window table over
// zwlr_foreign_toplevel_management + zlm_panel_v1, the workspaces, the clock and its
// calendar, and the shell link (io.lumen.Shell on the user bus: the launcher toggle and
// the pointer's output). It binds no privileged global; zlm_shell_v1 refuses it like any
// other binary.
//
// The default session's strip (ADR-014 §6, phase 4 — the switchover): the shell draws no
// strip of its own, and lumen-compositor.service pulls this process in with Wants=
// (deploy/systemd/lumen-panel.service.in), so every session shape runs one panel — this
// one. `systemctl --user start lumen-panel` starts it by hand against a running session.
//
// It links lx.shell.panel and never lx.shell (§1.3: the module edge the layer graph
// refuses; tests/test_panel_link.sh pins the built binary's link closure) and exits 1
// when the compositor closes a strip or the connection goes away, so the unit restarts
// it — the zone hold keeps the strip's space meanwhile (§5.4).
int main(int argc, char* argv[]) {
    lx::panel::panel_config cfg{};
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--display") == 0 && i + 1 < argc) {
            cfg.display = argv[++i];
        } else if (std::strncmp(a, "--display=", 10) == 0) {
            cfg.display = a + 10;
        } else if (std::strcmp(a, "-h") == 0 || std::strcmp(a, "--help") == 0) {
            std::fputs("usage: lumen-panel [--display NAME]\n"
                       "  --display NAME  Wayland display (default: $WAYLAND_DISPLAY)\n",
                       stdout);
            return 0;
        } else {
            std::fputs("lumen-panel: bad or unknown argument '", stderr);
            std::fputs(a, stderr);
            std::fputs("' (see --help)\n", stderr);
            return 2;
        }
    }
    lx::panel::panel_app app;
    return app.run(cfg);
}
