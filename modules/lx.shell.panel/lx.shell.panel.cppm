// lx.shell.panel — the panel process's module (ADR-014 §1.3): the item contract, the strip
// solver and diff, the window table, the built-in items on one strip per output, the clock
// and its calendar, the shell's D-Bus client, and the process driver. Desktop layer, the
// shell's own: it imports lx.shell.shared (what both UI processes share) and never lx.shell
// — lumen-panel must not link the privileged shell (a ctest pins that at phase 4).
//
//   :item            the contract: the registry's rows, the reducer/node_observer pattern
//   :layout          the strip solver and diff (today's layout_panel, generalised)
//   :toplevels       the window table (zwlr_foreign_toplevel_management + zlm_panel_v1)
//   :items           the strip: apps, workspaces, tasks, logout, capture indicator, notice,
//                    the bell (§5.2's indicator and its history menu)
//   :clock           the clock text and the calendar's civil-date model
//   :calendar_popup  the clock item's calendar (a popup_role of the strip's layer role)
//   :shell_link      io.lumen.Shell's client end (§5.3's launcher link, §5.2's bell)
//   :tray            the tray service (§5.1): the StatusNotifierWatcher and host, the
//                    items, their dbusmenu menus and tooltips — the strip's tray cells'
//                    source once their item lands
//   :app             panel_app: the process (one lx.ui.host context, the loop, the wires)

export module lx.shell.panel;

export import :item;
export import :layout;
export import :toplevels;
export import :items;
export import :clock;
export import :calendar_popup;
export import :shell_link;
export import :tray;
export import :app;
