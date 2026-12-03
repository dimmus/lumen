// ADR-014 §3.3's parity rule: the panel's layout solver, generalised over the item
// registry's enable bits, must yield today's geometry on the default item set. This test
// drives lx.shell's layout_panel and lx.panel's side by side on identical scenarios —
// entry geometry, the buttons, the notice, the indicator, the clock, the diff — and fails
// on the first divergence.
#include "lumen_test.hpp"

#include <stdio.h>

#include <string.h>

import std;
import lx.foundation;
import lx.shell;
import lx.shell.panel;

namespace {

using lx::shell::k_max_panel_cells;
using lx::shell::k_max_ws_cells;
using lx::shell::panel_apps;
using lx::shell::panel_bell;
using lx::shell::panel_clock;
using lx::shell::panel_logout;
using lx::shell::panel_notice;
using lx::shell::panel_ws_input;
using lx::shell::task_handle;
using lx::shell::task_model;

#define CHECKF(cond, ...)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            char buf__[512];                                                                       \
            const int n__ = std::snprintf(buf__, sizeof(buf__), "%s:%d: ", __FILE__, __LINE__);    \
            std::snprintf(buf__ + n__, sizeof(buf__) - static_cast<std::size_t>(n__),              \
                          __VA_ARGS__);                                                            \
            std::fputs(buf__, stderr);                                                             \
            std::fputc('\n', stderr);                                                              \
            throw lumen_test::assertion_error(buf__);                                              \
        }                                                                                          \
    } while (0)

void* proxy(unsigned n) {
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x5000 + n * 16));
}

/// A model with `n` entries ("w0", "w1", …), one asking attention, one not responding.
task_model& model_of(unsigned n) {
    static task_model m;
    m.clear();
    m.begin_snapshot();
    task_handle handles[lx::shell::k_max_tasks];
    for (unsigned i = 0; i < n; ++i) {
        char title[16];
        std::snprintf(title, sizeof(title), "w%u", i);
        handles[i] = m.snapshot_add(proxy(i), "app", title, 0, {0, 0, 100, 100}, i);
    }
    m.end_snapshot();
    // The flags ride their own call (snapshot_add's fourth argument is the state).
    for (unsigned i = 0; i < n; ++i) {
        unsigned flags = 0;
        if (i == 1)
            flags |= lx::shell::task_flag_demands_attention;
        if (i == 2)
            flags |= lx::shell::task_flag_not_responding;
        if (flags)
            (void)m.set_flags(handles[i], flags);
    }
    (void)m.take_changes();
    return m;
}

/// The scenario both solvers take, in the shell's spellings.
struct scenario {
    unsigned windows = 3;
    int width = 1024;
    double px = -1.0;
    double py = -1.0;
    int pressed = -1; // the entry index a button went down on
    bool capturing = false;
    panel_logout logout{};
    panel_apps apps{};
    panel_notice notice{};
    const panel_ws_input* ws = nullptr;
    panel_clock clock{};
};

unsigned flags_at(unsigned slot, void* user) {
    (void)user;
    // The panel's per-slot cell facts, mirroring the model's entries.
    unsigned f = 0;
    if (slot == 1)
        f |= lx::panel::cell_attention;
    if (slot == 2)
        f |= lx::panel::cell_not_responding;
    return f;
}

/// Fills the shell's layout (`shell`) and the panel's (`panel`) from one scenario.
void lay_out(const scenario& s, lx::shell::panel_layout& shell, lx::panel::panel_layout& panel) {
    // The shell's: its task model, handle-typed cells.
    task_model& m = model_of(s.windows);
    task_handle order[lx::shell::k_max_tasks];
    const unsigned n = m.ordered(order, lx::shell::k_max_tasks);
    task_handle pressed{};
    if (s.pressed >= 0 && static_cast<unsigned>(s.pressed) < n)
        pressed = order[s.pressed];
    lx::shell::layout_panel(m, s.width, lx::shell::k_panel_height, s.px, s.py, pressed, shell,
                            s.logout, s.apps, s.notice, {}, s.capturing, s.ws, nullptr, 0,
                            panel_bell{}, false, s.clock);

    // The panel's: the same entries as a toplevel table, a task_view over them.
    lx::panel::toplevel_table t;
    for (unsigned i = 0; i < s.windows; ++i) {
        void* h = proxy(i);
        t.wlr_add(h);
        t.wlr_done(h);
        t.zlm_created(h, i + 1);
        char title[16];
        std::snprintf(title, sizeof(title), "w%u", i);
        t.wlr_title(h, title);
    }
    t.zlm_done();
    lx::panel::task_view view{};
    unsigned order2[lx::panel::k_max_toplevels];
    const unsigned n2 = t.ordered(order2, lx::panel::k_max_toplevels);
    view.order = order2;
    view.count = n2;
    view.focused = ~0u;
    view.label_rev = t.label_revs();
    view.icon_rev = t.icon_revs();
    view.flags = &flags_at;
    view.pressed = s.pressed >= 0 ? static_cast<unsigned>(s.pressed) : ~0u;
    // The same inputs, in the panel's spellings.
    lx::panel::panel_logout logout{s.logout.shown, s.logout.pressed};
    lx::panel::panel_apps apps{s.apps.shown, s.apps.open, s.apps.pressed};
    lx::panel::panel_notice notice{s.notice.shown, s.notice.rev};
    lx::panel::panel_clock clock{};
    std::memcpy(clock.text, s.clock.text, sizeof(clock.text));
    clock.width = s.clock.width;
    clock.rev = s.clock.rev;
    clock.flags = s.clock.flags;
    // The indicator's cells, in the panel's spellings (the flag bits are the same numbers).
    lx::panel::panel_ws_input ws_p{};
    if (s.ws) {
        ws_p.count = s.ws->count;
        ws_p.pressed = s.ws->pressed;
        for (unsigned i = 0; i < s.ws->count && i < k_max_ws_cells; ++i) {
            std::memcpy(ws_p.items[i].name, s.ws->items[i].name, sizeof(ws_p.items[i].name));
            ws_p.items[i].flags = s.ws->items[i].flags;
            ws_p.items[i].rev = s.ws->items[i].rev;
            ws_p.items[i].id = s.ws->items[i].id;
        }
    }
    lx::panel::layout_panel(view, s.width, lx::panel::k_panel_height, s.px, s.py,
                            lx::panel::strip_items{}, panel, logout, apps, notice, s.capturing,
                            s.ws ? &ws_p : nullptr, nullptr, 0, lx::panel::panel_bell{}, false,
                            clock);
}

void compare(const char* what, const lx::shell::panel_layout& s, const lx::panel::panel_layout& p) {
    CHECKF(s.width == p.width && s.height == p.height, "%s: %dx%d vs %dx%d", what, s.width,
           s.height, p.width, p.height);
    CHECKF(s.cell_y == p.cell_y && s.cell_h == p.cell_h, "%s: cell_y/h differ", what);
    CHECKF(s.count == p.count, "%s: count %u vs %u", what, s.count, p.count);
    CHECKF(s.hidden == p.hidden && s.more_x == p.more_x, "%s: hidden/more differ", what);
    CHECKF(s.logout_x == p.logout_x && s.logout_w == p.logout_w && s.logout_flags == p.logout_flags,
           "%s: logout differs", what);
    CHECKF(s.apps_x == p.apps_x && s.apps_w == p.apps_w && s.apps_flags == p.apps_flags,
           "%s: apps differ", what);
    CHECKF(s.notice_x == p.notice_x && s.notice_w == p.notice_w && s.notice_rev == p.notice_rev,
           "%s: notice differs", what);
    CHECKF(s.capture_x == p.capture_x && s.capture_w == p.capture_w, "%s: capture differs", what);
    CHECKF(s.clock_x == p.clock_x && s.clock_w == p.clock_w && s.clock_rev == p.clock_rev &&
               s.clock_flags == p.clock_flags,
           "%s: clock differs", what);
    CHECKF(s.ws_count == p.ws_count, "%s: ws_count %u vs %u", what, s.ws_count, p.ws_count);
    for (unsigned i = 0; i < s.ws_count && i < k_max_ws_cells; ++i)
        CHECKF(s.ws[i].x == p.ws[i].x && s.ws[i].w == p.ws[i].w && s.ws[i].flags == p.ws[i].flags &&
                   s.ws[i].rev == p.ws[i].rev,
               "%s: ws cell %u differs", what, i);
    CHECKF(s.tray_count == p.tray_count, "%s: tray_count differs", what);
    CHECKF(s.bell_w == p.bell_w && s.bell_x == p.bell_x, "%s: bell differs", what);
    for (unsigned i = 0; i < s.count && i < k_max_panel_cells; ++i) {
        // The panel's cell carries a table slot where the shell's carries a handle: the
        // identity is the entry's position in creation order.
        CHECKF(static_cast<unsigned>(s.cells[i].task.index) == p.cells[i].index,
               "%s: cell %u lists different entries", what, i);
        if (!(s.cells[i].x == p.cells[i].x && s.cells[i].w == p.cells[i].w &&
              s.cells[i].flags == p.cells[i].flags)) {
            std::fprintf(stderr,
                         "%s: cell %u geometry/flags differ: shell (%d,%d,%x) panel (%d,%d,%x)\n",
                         what, i, s.cells[i].x, s.cells[i].w, s.cells[i].flags, p.cells[i].x,
                         p.cells[i].w, p.cells[i].flags);
            LUMEN_CHECK(false);
        }
        // The revisions mean the same thing only relatively: the shell's entries are born
        // with rev 0 (their snapshot title came with them), the panel's table counts its
        // first title/app_id as one fill. Both nonzero, and the diff's decisions equal.
        CHECKF((s.cells[i].label_rev != 0) == (p.cells[i].label_rev != 0),
               "%s: cell %u rev differs", what, i);
    }
}

void run_scenario(const char* what, const scenario& s) {
    lx::shell::panel_layout shell{};
    lx::panel::panel_layout panel{};
    lay_out(s, shell, panel);
    compare(what, shell, panel);
}

} // namespace

LUMEN_TEST(parity_default_set) {
    // The default item set at typical widths.
    run_scenario("empty", {});
    run_scenario("one window", {.windows = 1});
    run_scenario("three windows", {.windows = 3});
    run_scenario("hover", {.windows = 3, .px = 100.0, .py = 16.0});
    run_scenario("pressed", {.windows = 3, .px = 100.0, .py = 16.0, .pressed = 1});
    run_scenario("capturing", {.windows = 3, .capturing = true});
    run_scenario("narrow", {.windows = 3, .width = 320});
    run_scenario("many windows", {.windows = 40});
    run_scenario("overflow", {.windows = 200, .width = 640});

    // The buttons.
    scenario logout_on{};
    logout_on.logout = {true, false};
    run_scenario("logout", logout_on);
    scenario apps_on{};
    apps_on.apps = {true, true, false};
    run_scenario("apps open", apps_on);

    // The notice in the entries' place.
    scenario notice_on{};
    notice_on.notice = {true, 1u};
    run_scenario("notice", notice_on);

    // The workspace indicator (two cells, the first active and occupied).
    panel_ws_input ws{};
    ws.count = 2;
    std::snprintf(ws.items[0].name, sizeof(ws.items[0].name), "1");
    ws.items[0].flags = lx::shell::ws_cell_active | lx::shell::ws_cell_occupied;
    ws.items[0].rev = 3;
    ws.items[0].id = 0;
    std::snprintf(ws.items[1].name, sizeof(ws.items[1].name), "2");
    ws.items[1].flags = lx::shell::ws_cell_urgent;
    ws.items[1].rev = 7;
    ws.items[1].id = 1;
    scenario ws_on{};
    ws_on.ws = &ws;
    ws_on.apps = {true, false, false};
    run_scenario("workspaces", ws_on);

    // The clock (the width the shell measured for its font).
    scenario clock_on{};
    std::snprintf(clock_on.clock.text, sizeof(clock_on.clock.text), "Mon, 03 Dec  10:30");
    clock_on.clock.width = 120;
    clock_on.clock.rev = 4;
    run_scenario("clock", clock_on);
}

LUMEN_TEST(parity_item_gates) {
    // Disabling an item (a live [panel] key) removes it from the panel's layout; the shell
    // has no gate, so its parity inputs are the off state already.
    lx::panel::strip_items off{};
    off.apps = off.workspaces = off.tasks = off.clock = off.logout = false;
    lx::panel::task_view none{};
    const unsigned slots[1] = {0};
    none.order = slots;
    none.count = 1;
    lx::panel::panel_layout p{};
    lx::panel::layout_panel(none, 1024, lx::panel::k_panel_height, -1.0, -1.0, off, p,
                            lx::panel::panel_logout{true, false},
                            lx::panel::panel_apps{true, false, false},
                            lx::panel::panel_notice{false, 0}, false, nullptr, nullptr, 0,
                            lx::panel::panel_bell{}, false, lx::panel::panel_clock{});
    CHECKF(p.count == 0 && p.apps_w == 0 && p.logout_w == 0 && p.clock_w == 0 && p.ws_count == 0,
           "disabled items leave nothing behind");
    // Every key applies by name.
    lx::panel::strip_items want{};
    CHECKF(lx::panel::apply_item_key("apps", false, want) && !want.apps, "apps key");
    CHECKF(lx::panel::apply_item_key("workspaces", false, want) && !want.workspaces,
           "workspaces key");
    CHECKF(lx::panel::apply_item_key("tasks", false, want) && !want.tasks, "tasks key");
    CHECKF(lx::panel::apply_item_key("clock", false, want) && !want.clock, "clock key");
    CHECKF(lx::panel::apply_item_key("logout", false, want) && !want.logout, "logout key");
    CHECKF(lx::panel::apply_item_key("tray", false, want) && !want.tray, "tray key");
    CHECKF(lx::panel::apply_item_key("bell", false, want) && !want.bell, "bell key");
    CHECKF(!lx::panel::apply_item_key("nope", false, want), "unknown key refused");
}

LUMEN_TEST(parity_hit_and_diff) {
    lx::shell::panel_layout shell2{};
    lx::panel::panel_layout panel2{};
    lay_out(scenario{.windows = 5, .width = 800, .logout = {true, false}}, shell2, panel2);
    for (double x = 0; x < 800; x += 7.5) {
        CHECKF(lx::shell::panel_hit(shell2, x, 16.0) == lx::panel::panel_hit(panel2, x, 16.0),
               "panel_hit at %.1f", x);
        CHECKF(lx::shell::panel_hit_logout(shell2, x, 16.0) ==
                   lx::panel::panel_hit_logout(panel2, x, 16.0),
               "panel_hit_logout at %.1f", x);
        CHECKF(lx::shell::panel_hit_apps(shell2, x, 16.0) ==
                   lx::panel::panel_hit_apps(panel2, x, 16.0),
               "panel_hit_apps at %.1f", x);
        CHECKF(lx::shell::panel_hit_notice(shell2, x, 16.0) ==
                   lx::panel::panel_hit_notice(panel2, x, 16.0),
               "panel_hit_notice at %.1f", x);
        CHECKF(lx::shell::panel_hit_workspace(shell2, x, 16.0) ==
                   lx::panel::panel_hit_workspace(panel2, x, 16.0),
               "panel_hit_workspace at %.1f", x);
    }
    // The diff of two identical layouts is empty on both sides.
    lx::rect2i rects[8];
    CHECKF(lx::shell::panel_diff(shell2, shell2, rects, 8) == 0, "shell self-diff empty");
    CHECKF(lx::panel::panel_diff(panel2, panel2, rects, 8) == 0, "panel self-diff empty");
    // And an arrangement change is one whole-panel rect on both sides.
    lx::shell::panel_layout shell3{};
    lx::panel::panel_layout panel3{};
    lay_out(scenario{.windows = 6, .width = 800}, shell3, panel3);
    CHECKF(lx::shell::panel_diff(shell2, shell3, rects, 8) == 1, "shell arrangement diff");
    CHECKF(lx::panel::panel_diff(panel2, panel3, rects, 8) == 1, "panel arrangement diff");
    CHECKF(rects[0].width == 800, "arrangement diff covers the width");
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
