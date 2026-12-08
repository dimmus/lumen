module;

// lx.shell.panel:layout — the strip solver and diff (ADR-014 §3.3): the shell's strip
// solver, moved out of the shell (phase 3) and generalised over the item registry's
// enable bits; the phase-4 switchover deleted the shell-side copy, leaving this one.
// Pure: no Wayland, no UI engine types below lx.layout — the UI
// tree is described from one snapshot of the solved layout, and the tests read the same
// geometry the strip draws. On the default item set (every key of [panel] at its default,
// no tray, no bell) it produced the in-shell strip's geometry entry for entry; the parity
// test that pinned that (tests/test_panel_layout_parity.cpp, against lx.shell's
// layout_panel) was retired at the switchover — there is nothing left to compare.

import lx.foundation;
import lx.text;

export module lx.shell.panel:layout;

import std;

export namespace lx::panel {

// ── Strip geometry (as the in-shell strip always had it) ─────────────────────

inline constexpr int k_panel_height = 32;
inline constexpr int k_panel_pad = 4;
inline constexpr int k_panel_gap = 4;
inline constexpr int k_entry_height = 24;
inline constexpr int k_entry_min_width = 48;
inline constexpr int k_entry_max_width = 220;
/// Room for the "+k" label of entries that do not fit.
inline constexpr int k_panel_more_width = 44;
/// The logout icon at the right end.
inline constexpr int k_logout_width = 28;
/// The Apps button (opens the launcher) at the left end.
inline constexpr int k_apps_width = 64;
/// The privacy indicator (design-app-compat-capture CI1): a red dot left of the logout
/// button while some client captures the screen.
inline constexpr int k_capture_width = 16;
inline constexpr int k_capture_dot = 10;
inline constexpr unsigned k_max_panel_cells = 128;
/// The workspace indicator (design-session-and-wm W.7): a cell per workspace.
inline constexpr unsigned k_max_ws_cells = 16;
inline constexpr int k_ws_cell_min = 26;
inline constexpr int k_ws_cell_max = 96;
inline constexpr int k_ws_gap = 2;
/// The tray (design-session-and-wm N.5): a cell per StatusNotifierItem. Its item and the
/// notification indicator are phase 3 (ADR-014 Part 5.1/5.2); the solver carries their
/// geometry so phase 3 plugs the items in without touching it again.
inline constexpr unsigned k_max_tray_cells = 32;
inline constexpr int k_tray_cell = 24;
inline constexpr int k_tray_icon = 16;
inline constexpr int k_tray_gap = 2;
/// The notification indicator (N.4): a bell, the unread count beside it.
inline constexpr int k_bell_width = 28;

enum panel_cell_flag : unsigned {
    cell_focused = 1u << 0,
    cell_hover = 1u << 1,
    cell_pressed = 1u << 2,
    /// The window asked for attention (an activation that was not granted focus).
    cell_attention = 1u << 3,
    /// Its client does not answer pings: the label is drawn dimmed.
    cell_not_responding = 1u << 4,
    /// Minimized: dimmed too; a click brings it back.
    cell_minimized = 1u << 5,
};

/// One workspace cell's look.
enum panel_ws_flag : unsigned {
    ws_cell_active = 1u << 0,
    /// A window is on it (a dot under the name).
    ws_cell_occupied = 1u << 1,
    /// A window on it asks for attention.
    ws_cell_urgent = 1u << 2,
    ws_cell_hover = 1u << 3,
    ws_cell_pressed = 1u << 4,
};

/// The indicator's input: the strip's output's workspaces in order (lx.shell.shared:workspaces
/// fills it).
struct panel_ws_item {
    char name[32]{};
    /// ws_cell_active | ws_cell_occupied | ws_cell_urgent.
    unsigned flags = 0;
    /// Changes with the name or state.
    unsigned rev = 0;
    /// The workspace (the view index), handed back on a click.
    int id = -1;
};
struct panel_ws_input {
    unsigned count = 0;
    panel_ws_item items[k_max_ws_cells]{};
    /// The cell a button went down on (-1: none).
    int pressed = -1;
};
struct panel_ws_cell {
    int x = 0;
    int w = 0;
    unsigned flags = 0;
    unsigned rev = 0;
};

/// One tray item as the strip draws it (phase 3 fills the input).
struct panel_tray_item {
    /// The tray's stable key for the item.
    unsigned key = 0;
    /// Changes with its icon or status.
    unsigned rev = 0;
};
struct panel_tray_input {
    unsigned count = 0;
    panel_tray_item items[k_max_tray_cells]{};
};
struct panel_tray_cell {
    int x = 0;
    int w = 0;
    unsigned key = 0;
    unsigned rev = 0;
    /// cell_hover | cell_pressed.
    unsigned flags = 0;
};
/// The notification indicator's input (phase 3).
struct panel_bell {
    bool shown = false;
    /// Do-not-disturb: drawn crossed out.
    bool dnd = false;
    unsigned unread = 0;
};
/// The clock's input: the panel's "HH:MM" text (as `format_clock` lays it out), its width at
/// the strip's font, and a revision that changes with it.
struct panel_clock {
    char text[96]{};
    int width = 0;
    unsigned rev = 0;
    unsigned flags = 0;
};
enum panel_bell_flag : unsigned {
    bell_flag_hover = 1u << 0,
    bell_flag_pressed = 1u << 1,
    bell_flag_dnd = 1u << 2,
};

struct panel_cell {
    /// The window's slot (toplevels.cppm's table index), ~0u: none.
    unsigned index = ~0u;
    unsigned label_rev = 0;
    /// The window's icon revision.
    unsigned icon_rev = 0;
    int x = 0;
    int w = 0;
    unsigned flags = 0;
};

/// The logout icon's input to a layout.
struct panel_logout {
    bool shown = false; // the compositor takes logout requests (zlm_panel_v1 always does)
    bool pressed = false;
};

enum panel_logout_flag : unsigned {
    logout_hover = 1u << 0,
    logout_pressed = 1u << 1,
};

/// The Apps button's input to a layout: `open` latches it while the launcher is up.
struct panel_apps {
    bool shown = false;
    bool open = false;
    bool pressed = false;
};

enum panel_apps_flag : unsigned {
    apps_hover = 1u << 0,
    apps_pressed = 1u << 1,
    apps_open = 1u << 2,
};

/// A notice (a launch that failed while the launcher was closed, a configuration problem)
/// shown in place of the task entries; `rev` changes with its text.
struct panel_notice {
    bool shown = false;
    unsigned rev = 0;
};

struct panel_layout {
    /// 0 = nothing (nothing drawn yet).
    int width = 0;
    int height = 0;
    int cell_y = 0;
    int cell_h = 0;
    unsigned count = 0;
    panel_cell cells[k_max_panel_cells]{};
    /// Entries that did not fit, shown as "+hidden" at more_x.
    unsigned hidden = 0;
    int more_x = 0;
    /// The logout button; logout_w 0 = not shown.
    int logout_x = 0;
    int logout_w = 0;
    unsigned logout_flags = 0;
    /// The Apps button; apps_w 0 = not shown.
    int apps_x = 0;
    int apps_w = 0;
    unsigned apps_flags = 0;
    /// The notice cell; notice_w 0 = not shown.
    int notice_x = 0;
    int notice_w = 0;
    unsigned notice_rev = 0;
    /// The screen-capture indicator; capture_w 0 = not shown.
    int capture_x = 0;
    int capture_w = 0;
    /// The workspace indicator; ws_count 0 = not shown (one workspace, or none known).
    unsigned ws_count = 0;
    panel_ws_cell ws[k_max_ws_cells]{};
    /// The tray's cells, right to left from the notification indicator (phase 3).
    unsigned tray_count = 0;
    panel_tray_cell tray[k_max_tray_cells]{};
    /// The notification indicator; bell_w 0 = not shown (phase 3).
    int bell_x = 0;
    int bell_w = 0;
    unsigned bell_flags = 0;
    unsigned bell_unread = 0;
    /// The clock, left of the tray; clock_w 0 = not shown.
    int clock_x = 0;
    int clock_w = 0;
    unsigned clock_rev = 0;
    unsigned clock_flags = 0;
};

/// Which items the strip draws ([panel]'s keys, ADR-014 §4.2): the enable bits the solver
/// multiplies into the inputs. The capture indicator and the notice are not user items.
struct strip_items {
    bool apps = true;
    bool workspaces = true;
    bool tasks = true;
    bool clock = true;
    bool logout = true;
    /// Phase 3 keys: the solver carries the geometry, the items arrive with :tray/:bell.
    bool tray = true;
    bool bell = true;
};

/// The logical edge of a task entry's icon, left of its title.
inline constexpr int k_panel_icon = 16;
/// Resolves a window's icon at `px`² pixels (premultiplied ARGB8888; null: none — the strip
/// draws a letter tile). The panel's: the icon-theme name, the window's own pixel buffers,
/// the app's desktop entry icon (lx.shell.shared:icon_theme).
struct panel_icons {
    const std::uint32_t* (*resolve)(unsigned index, int px, void* user) = nullptr;
    void* user = nullptr;
};

/// The windows a strip lists, in creation order (`seq`), as the solver takes them.
/// `:items` fills it from `:toplevels`' table: the output's and workspace's windows, modal
/// dialogs over a listed window left out (their entry would double the parent's — the
/// compositor redirects an activation of the parent to the dialog, as the shell's list
/// does), with the caller's per-slot facts beside them.
struct task_view {
    /// The slots (table indexes) of the windows to list, in creation order.
    const unsigned* order = nullptr;
    /// How many `order` holds.
    unsigned count = 0;
    /// The focused window's slot (~0u: none).
    unsigned focused = ~0u;
    /// Label revision per slot (a table-sized array; slots past `count` never read).
    const unsigned* label_rev = nullptr;
    /// Icon revision per slot.
    const unsigned* icon_rev = nullptr;
    /// Per-slot `panel_cell_flag` facts (attention, not responding, minimized), the layout
    /// carries into the cells' flags; null: none.
    unsigned (*flags)(unsigned index, void* user) = nullptr;
    void* flags_user = nullptr;
    /// The pressed window's slot (~0u: none).
    unsigned pressed = ~0u;
};

/// Lays the strip out on a `width`×`height` panel. The pointer (surface coordinates;
/// negative = not on the strip) marks the entry under it as hovered; `pressed` marks the
/// entry a button went down on. `want` names the enabled items ([panel]); `capturing`: some
/// client captures the screen (zlm_panel_v1.capture): the indicator shows. `ws`: the
/// workspace indicator's cells (null or fewer than two: not shown). `tray`/`bell` (phase 3):
/// the tray's items and the notification indicator. `clock`: the clock (empty text or width
/// 0: not shown). With `want` all true and no tray and no bell this is the in-shell
/// strip's layout_panel geometry, entry for entry — byte-parity was pinned by
/// tests/test_panel_layout_parity.cpp until the phase-4 switchover retired the shell-side
/// solver (and the test with it).
void layout_panel(const task_view& tasks, int width, int height, double pointer_x, double pointer_y,
                  strip_items want, panel_layout& out, panel_logout logout = {},
                  panel_apps apps = {}, panel_notice notice = {}, bool capturing = false,
                  const panel_ws_input* ws = nullptr, const panel_tray_input* tray = nullptr,
                  unsigned tray_pressed = 0, panel_bell bell = {}, bool bell_pressed = false,
                  panel_clock clock = {});

/// The width of `text` in the strip's font at `scale` (the clock is laid out with it),
/// rounded up to whole logical px.
[[nodiscard]] int panel_text_width(const char* text, float scale);
/// Copies the used part of `from` (the cells in use, not all k_max_panel_cells).
///
/// Also a workaround: Clang 23.1 finds no viable copy assignment for this class here and
/// crashes in codegen when one is explicitly defaulted, so layouts are copied field-wise.
void copy_layout(panel_layout& to, const panel_layout& from);
/// Index of the cell under (x, y), or -1.
[[nodiscard]] int panel_hit(const panel_layout& layout, double x, double y);
/// Whether (x, y) is on the logout button.
[[nodiscard]] bool panel_hit_logout(const panel_layout& layout, double x, double y);
/// Whether (x, y) is on the Apps button.
[[nodiscard]] bool panel_hit_apps(const panel_layout& layout, double x, double y);
/// Whether (x, y) is on the notice.
[[nodiscard]] bool panel_hit_notice(const panel_layout& layout, double x, double y);
/// The workspace cell under (x, y), or -1.
[[nodiscard]] int panel_hit_workspace(const panel_layout& layout, double x, double y);
/// The tray cell under (x, y), or -1.
[[nodiscard]] int panel_hit_tray(const panel_layout& layout, double x, double y);
/// Whether (x, y) is on the notification indicator.
[[nodiscard]] bool panel_hit_bell(const panel_layout& layout, double x, double y);
/// Rects of `to` that differ from `from`: the whole strip when the arrangement changed
/// (size, entry count, any position or width, the "+k" label, a button or the notice
/// appearing), else one rect per entry, button or notice whose content or state changed.
/// Returns how many were written (≤ cap; a full-panel rect when they would not fit).
unsigned panel_diff(const panel_layout& from, const panel_layout& to, lx::rect2i* out,
                    unsigned cap);

} // namespace lx::panel

// ── Layout ───────────────────────────────────────────────────────────────────

namespace {

[[nodiscard]] bool in_box(double px, double py, int x, int w, int y, int h) {
    return w > 0 && px >= x && px < x + w && py >= y && py < y + h;
}

} // namespace

void lx::panel::layout_panel(const task_view& tasks, int width, int height, double px, double py,
                             strip_items want, panel_layout& out, panel_logout logout,
                             panel_apps apps, panel_notice notice, bool capturing,
                             const panel_ws_input* ws, const panel_tray_input* tray,
                             unsigned tray_pressed, panel_bell bell, bool bell_pressed,
                             panel_clock clock) {
    out.width = width;
    out.height = height;
    out.cell_h = height < k_entry_height ? height : k_entry_height;
    out.cell_y = (height - out.cell_h) / 2;
    out.count = 0;
    out.hidden = 0;
    out.more_x = 0;
    out.logout_x = 0;
    out.logout_w = 0;
    out.logout_flags = 0;
    out.apps_x = 0;
    out.apps_w = 0;
    out.apps_flags = 0;
    out.notice_x = 0;
    out.notice_w = 0;
    out.notice_rev = 0;
    out.capture_x = 0;
    out.capture_w = 0;
    out.ws_count = 0;
    out.tray_count = 0;
    out.bell_x = 0;
    out.bell_w = 0;
    out.bell_flags = 0;
    out.bell_unread = 0;
    out.clock_x = 0;
    out.clock_w = 0;
    out.clock_rev = 0;
    out.clock_flags = 0;
    // The logout button takes the right end, the Apps button the left; entries share
    // what is left.
    int reserve = 0;
    if (want.logout && logout.shown &&
        width >= 2 * k_panel_pad + k_logout_width + k_entry_min_width) {
        out.logout_w = k_logout_width;
        out.logout_x = width - k_panel_pad - k_logout_width;
        reserve = k_logout_width + k_panel_gap;
        if (logout.pressed)
            out.logout_flags |= logout_pressed;
        if (in_box(px, py, out.logout_x, out.logout_w, out.cell_y, out.cell_h))
            out.logout_flags |= logout_hover;
    }
    // The capture indicator, left of the logout button (or at the right end).
    if (capturing && width >= 2 * k_panel_pad + reserve + k_capture_width + k_entry_min_width) {
        out.capture_w = k_capture_width;
        out.capture_x =
            (out.logout_w > 0 ? out.logout_x - k_panel_gap : width - k_panel_pad) - k_capture_width;
        reserve += k_capture_width + k_panel_gap;
    }
    // The notification indicator, then the tray, right to left from there (phase 3).
    int right = width - k_panel_pad - reserve;
    if (want.bell && bell.shown) {
        int w = k_bell_width;
        if (bell.unread > 0)
            w += 6 + 7 * (bell.unread > 99 ? 3 : bell.unread > 9 ? 2 : 1);
        if (width >= 2 * k_panel_pad + reserve + w + k_entry_min_width) {
            out.bell_w = w;
            out.bell_x = right - w;
            out.bell_unread = bell.unread;
            out.bell_flags =
                (bell.dnd ? bell_flag_dnd : 0u) | (bell_pressed ? bell_flag_pressed : 0u);
            if (in_box(px, py, out.bell_x, out.bell_w, out.cell_y, out.cell_h))
                out.bell_flags |= bell_flag_hover;
            reserve += w + k_panel_gap;
            right -= w + k_panel_gap;
        }
    }
    if (want.tray && tray) {
        for (unsigned i = 0; i < tray->count && i < k_max_tray_cells; ++i) {
            if (width < 2 * k_panel_pad + reserve + k_tray_cell + k_entry_min_width)
                break;
            panel_tray_cell& c = out.tray[out.tray_count++];
            c.w = k_tray_cell;
            c.x = right - k_tray_cell;
            c.key = tray->items[i].key;
            c.rev = tray->items[i].rev;
            c.flags = 0;
            if (tray_pressed && c.key == tray_pressed)
                c.flags |= cell_pressed;
            if (in_box(px, py, c.x, c.w, out.cell_y, out.cell_h))
                c.flags |= cell_hover;
            reserve += k_tray_cell + k_tray_gap;
            right -= k_tray_cell + k_tray_gap;
        }
        if (out.tray_count > 0)
            reserve += k_panel_gap - k_tray_gap;
    }
    // The clock, left of whatever the right end holds (the tray, the bell, the logout
    // button): status icons keep the corner, as GNOME's and KDE's panels place it.
    if (want.clock && clock.width > 0 && clock.text[0] &&
        width >= 2 * k_panel_pad + reserve + clock.width + k_panel_gap + k_entry_min_width) {
        out.clock_w = clock.width;
        out.clock_x = right - clock.width;
        out.clock_rev = clock.rev;
        out.clock_flags = clock.flags;
        reserve += clock.width + k_panel_gap;
    }
    int start = k_panel_pad;
    if (want.apps && apps.shown &&
        width >= 2 * k_panel_pad + reserve + k_apps_width + k_entry_min_width) {
        out.apps_x = k_panel_pad;
        out.apps_w = k_apps_width;
        start += k_apps_width + k_panel_gap;
        reserve += k_apps_width + k_panel_gap;
        if (apps.open)
            out.apps_flags |= apps_open;
        if (apps.pressed)
            out.apps_flags |= apps_pressed;
        if (in_box(px, py, out.apps_x, out.apps_w, out.cell_y, out.cell_h))
            out.apps_flags |= apps_hover;
    }
    // The workspace indicator, right of the Apps button: one cell per workspace, hidden while
    // there is only one (dynamic mode with no window anywhere yet).
    if (want.workspaces && ws && ws->count >= 2) {
        const unsigned n = ws->count < k_max_ws_cells ? ws->count : k_max_ws_cells;
        int total = 0;
        int widths[k_max_ws_cells];
        for (unsigned i = 0; i < n; ++i) {
            const int len = static_cast<int>(std::strlen(ws->items[i].name));
            int w = 12 + 7 * len;
            w = w < k_ws_cell_min ? k_ws_cell_min : (w > k_ws_cell_max ? k_ws_cell_max : w);
            widths[i] = w;
            total += w + (i ? k_ws_gap : 0);
        }
        if (width >= 2 * k_panel_pad + reserve + total + k_panel_gap + k_entry_min_width) {
            int x = start;
            for (unsigned i = 0; i < n; ++i) {
                panel_ws_cell& c = out.ws[i];
                c.x = x;
                c.w = widths[i];
                c.rev = ws->items[i].rev;
                c.flags = ws->items[i].flags & (ws_cell_active | ws_cell_occupied | ws_cell_urgent);
                if (static_cast<int>(i) == ws->pressed)
                    c.flags |= ws_cell_pressed;
                if (in_box(px, py, c.x, c.w, out.cell_y, out.cell_h))
                    c.flags |= ws_cell_hover;
                x += widths[i] + k_ws_gap;
            }
            out.ws_count = n;
            start += total + k_panel_gap;
            reserve += total + k_panel_gap;
        }
    }
    const int avail = width - 2 * k_panel_pad - reserve;
    if (notice.shown && avail > 0) {
        out.notice_x = start;
        out.notice_w = avail;
        out.notice_rev = notice.rev;
        return;
    }
    // The task entries, in creation order (zlm_panel_v1.created's seq), the output and
    // workspace filters and the modal rule applied by the caller through `tasks.order`.
    unsigned n = tasks.count;
    if (want.tasks && n > 0 && avail > 0) {
        const int ni = static_cast<int>(n);
        unsigned visible = n;
        int w = k_entry_min_width;
        if (ni * k_entry_min_width + (ni - 1) * k_panel_gap <= avail) {
            w = (avail - (ni - 1) * k_panel_gap) / ni;
            w = w < k_entry_min_width ? k_entry_min_width
                                      : (w > k_entry_max_width ? k_entry_max_width : w);
        } else {
            const int m = (avail - k_panel_more_width) / (k_entry_min_width + k_panel_gap);
            visible = m > 0 ? static_cast<unsigned>(m) : 0u;
        }
        if (visible > k_max_panel_cells)
            visible = k_max_panel_cells;
        for (unsigned i = 0; i < visible; ++i) {
            const unsigned slot = tasks.order[i];
            panel_cell& c = out.cells[i];
            c.index = slot;
            c.label_rev = tasks.label_rev ? tasks.label_rev[slot] : 0;
            c.icon_rev = tasks.icon_rev ? tasks.icon_rev[slot] : 0;
            c.x = start + static_cast<int>(i) * (w + k_panel_gap);
            c.w = w;
            c.flags = 0;
            if (slot == tasks.focused)
                c.flags |= cell_focused;
            const unsigned f = tasks.flags ? tasks.flags(slot, tasks.flags_user) : 0u;
            if (f & cell_attention)
                c.flags |= cell_attention;
            if (f & cell_not_responding)
                c.flags |= cell_not_responding;
            if (f & cell_minimized)
                c.flags |= cell_minimized;
            if (tasks.pressed != ~0u && slot == tasks.pressed)
                c.flags |= cell_pressed;
            if (in_box(px, py, c.x, c.w, out.cell_y, out.cell_h))
                c.flags |= cell_hover;
        }
        out.count = visible;
        out.hidden = n - visible;
        if (out.hidden)
            out.more_x = start + static_cast<int>(visible) * (w + k_panel_gap);
    }
}

int lx::panel::panel_text_width(const char* text, float scale) {
    if (!text || !text[0])
        return 0;
    static constexpr lx::text::font_desc k_strip_font{"Sans", 10.f, lx::text::weight::normal,
                                                      lx::text::style::normal};
    lx::text::font_desc f = k_strip_font;
    f.size_pt = static_cast<float>(f.size_pt * scale);
    lx::text::shaped_line line{};
    if (!lx::text::shape_line(text, f, line))
        return 0;
    return static_cast<int>(std::ceil(line.width_px / scale));
}

void lx::panel::copy_layout(panel_layout& to, const panel_layout& from) {
    to.width = from.width;
    to.height = from.height;
    to.cell_y = from.cell_y;
    to.cell_h = from.cell_h;
    to.count = from.count;
    to.hidden = from.hidden;
    to.more_x = from.more_x;
    to.logout_x = from.logout_x;
    to.logout_w = from.logout_w;
    to.logout_flags = from.logout_flags;
    to.apps_x = from.apps_x;
    to.apps_w = from.apps_w;
    to.apps_flags = from.apps_flags;
    to.notice_x = from.notice_x;
    to.notice_w = from.notice_w;
    to.notice_rev = from.notice_rev;
    to.capture_x = from.capture_x;
    to.capture_w = from.capture_w;
    to.tray_count = from.tray_count;
    for (unsigned i = 0; i < from.tray_count && i < k_max_tray_cells; ++i)
        to.tray[i] = from.tray[i];
    to.bell_x = from.bell_x;
    to.bell_w = from.bell_w;
    to.bell_flags = from.bell_flags;
    to.bell_unread = from.bell_unread;
    to.clock_x = from.clock_x;
    to.clock_w = from.clock_w;
    to.clock_rev = from.clock_rev;
    to.clock_flags = from.clock_flags;
    to.ws_count = from.ws_count;
    for (unsigned i = 0; i < from.ws_count && i < k_max_ws_cells; ++i) {
        to.ws[i].x = from.ws[i].x;
        to.ws[i].w = from.ws[i].w;
        to.ws[i].flags = from.ws[i].flags;
        to.ws[i].rev = from.ws[i].rev;
    }
    for (unsigned i = 0; i < from.count && i < k_max_panel_cells; ++i)
        to.cells[i] = from.cells[i];
}

int lx::panel::panel_hit(const panel_layout& l, double x, double y) {
    if (y < l.cell_y || y >= l.cell_y + l.cell_h)
        return -1;
    for (unsigned i = 0; i < l.count; ++i)
        if (x >= l.cells[i].x && x < l.cells[i].x + l.cells[i].w)
            return static_cast<int>(i);
    return -1;
}

bool lx::panel::panel_hit_logout(const panel_layout& l, double x, double y) {
    return in_box(x, y, l.logout_x, l.logout_w, l.cell_y, l.cell_h);
}

bool lx::panel::panel_hit_apps(const panel_layout& l, double x, double y) {
    return in_box(x, y, l.apps_x, l.apps_w, l.cell_y, l.cell_h);
}

bool lx::panel::panel_hit_notice(const panel_layout& l, double x, double y) {
    return in_box(x, y, l.notice_x, l.notice_w, l.cell_y, l.cell_h);
}

int lx::panel::panel_hit_workspace(const panel_layout& l, double x, double y) {
    for (unsigned i = 0; i < l.ws_count; ++i)
        if (in_box(x, y, l.ws[i].x, l.ws[i].w, l.cell_y, l.cell_h))
            return static_cast<int>(i);
    return -1;
}

int lx::panel::panel_hit_tray(const panel_layout& l, double x, double y) {
    for (unsigned i = 0; i < l.tray_count; ++i)
        if (in_box(x, y, l.tray[i].x, l.tray[i].w, l.cell_y, l.cell_h))
            return static_cast<int>(i);
    return -1;
}

bool lx::panel::panel_hit_bell(const panel_layout& l, double x, double y) {
    return in_box(x, y, l.bell_x, l.bell_w, l.cell_y, l.cell_h);
}

unsigned lx::panel::panel_diff(const panel_layout& a, const panel_layout& b, lx::rect2i* out,
                               unsigned cap) {
    if (cap == 0 || b.width <= 0 || b.height <= 0)
        return 0;
    const lx::rect2i whole{0, 0, b.width, b.height};
    bool arrangement =
        a.width != b.width || a.height != b.height || a.count != b.count || a.hidden != b.hidden ||
        a.more_x != b.more_x || a.cell_y != b.cell_y || a.cell_h != b.cell_h ||
        a.logout_x != b.logout_x || a.logout_w != b.logout_w || a.apps_x != b.apps_x ||
        a.apps_w != b.apps_w || a.notice_x != b.notice_x || a.notice_w != b.notice_w ||
        a.capture_x != b.capture_x || a.capture_w != b.capture_w || a.ws_count != b.ws_count ||
        a.tray_count != b.tray_count || a.bell_x != b.bell_x || a.bell_w != b.bell_w;
    for (unsigned i = 0; !arrangement && i < b.count; ++i)
        arrangement = a.cells[i].x != b.cells[i].x || a.cells[i].w != b.cells[i].w;
    for (unsigned i = 0; !arrangement && i < b.ws_count; ++i)
        arrangement = a.ws[i].x != b.ws[i].x || a.ws[i].w != b.ws[i].w;
    for (unsigned i = 0; !arrangement && i < b.tray_count; ++i)
        arrangement = a.tray[i].x != b.tray[i].x || a.tray[i].w != b.tray[i].w;
    if (arrangement) {
        out[0] = whole;
        return 1;
    }
    unsigned n = 0;
    auto add = [&](lx::rect2i r) {
        if (n == cap) {
            out[0] = whole;
            n = 1;
            return false;
        }
        out[n++] = r;
        return true;
    };
    // The flags compared here carry the engine-painted hover/press states, and
    // layout_panel stamps those from the live pointer at each layout's relayout (the
    // in_box sites above: cells, ws cells, tray, bell, logout, apps). A dirty pass that
    // answers something else — a clock tick, a bell flip — while the pointer rests over
    // a cell therefore also diffs that cell's hover bit and adds its rect: on the seat
    // the tick's ledger can hold the clock cell AND the hovered cell, where the headless
    // pin (no pointer) sees the clock cell alone. Harmless — the engine repaints the
    // cell it hovers anyway, and the item dispatch's described slices never read these
    // flags — but read it in seat traces before calling a rect unexplained.
    for (unsigned i = 0; i < b.count; ++i) {
        const panel_cell& x = a.cells[i];
        const panel_cell& y = b.cells[i];
        if (x.index == y.index && x.label_rev == y.label_rev && x.icon_rev == y.icon_rev &&
            x.flags == y.flags)
            continue;
        if (!add({y.x, b.cell_y, y.w, b.cell_h}))
            return 1;
    }
    if (b.logout_w > 0 && a.logout_flags != b.logout_flags &&
        !add({b.logout_x, b.cell_y, b.logout_w, b.cell_h}))
        return 1;
    if (b.apps_w > 0 && a.apps_flags != b.apps_flags &&
        !add({b.apps_x, b.cell_y, b.apps_w, b.cell_h}))
        return 1;
    if (b.notice_w > 0 && a.notice_rev != b.notice_rev &&
        !add({b.notice_x, b.cell_y, b.notice_w, b.cell_h}))
        return 1;
    for (unsigned i = 0; i < b.ws_count; ++i)
        if ((a.ws[i].flags != b.ws[i].flags || a.ws[i].rev != b.ws[i].rev) &&
            !add({b.ws[i].x, b.cell_y, b.ws[i].w, b.cell_h}))
            return 1;
    for (unsigned i = 0; i < b.tray_count; ++i)
        if ((a.tray[i].key != b.tray[i].key || a.tray[i].rev != b.tray[i].rev ||
             a.tray[i].flags != b.tray[i].flags) &&
            !add({b.tray[i].x, b.cell_y, b.tray[i].w, b.cell_h}))
            return 1;
    if (b.bell_w > 0 && (a.bell_flags != b.bell_flags || a.bell_unread != b.bell_unread) &&
        !add({b.bell_x, b.cell_y, b.bell_w, b.cell_h}))
        return 1;
    if (a.clock_w != b.clock_w || a.clock_x != b.clock_x || a.clock_rev != b.clock_rev ||
        a.clock_flags != b.clock_flags) {
        if (a.clock_w > 0 && !add({a.clock_x, a.cell_y, a.clock_w, a.cell_h}))
            return 1;
        if (b.clock_w > 0 && !add({b.clock_x, b.cell_y, b.clock_w, b.cell_h}))
            return 1;
    }
    return n;
}
