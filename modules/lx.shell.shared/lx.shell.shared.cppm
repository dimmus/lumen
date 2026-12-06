// ADR-014 §1.3 (phase 2a): what both UI processes share, moved out of lx.shell, which
// re-exports this facade so no importer changes — the user bus, the shell's end of the
// panel link (`:shell_dbus`, §5.3), the shell's canvas-view controls, menus and tooltips,
// icons, SVG, desktop entries, the workspace model, and the notification body markup (§5.1:
// the panel's tray parses the same subset). Same Desktop layer as lx.shell; neither imports
// the other except this facade.
export module lx.shell.shared;

export import :svg;
export import :icon_theme;
export import :body_markup;
export import :desktop_entry;
export import :workspaces;
export import :user_bus;
export import :shell_dbus;
export import :menu_popup;
export import :view_ui;
