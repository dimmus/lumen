// panel_diff's dirty-rect reporting (ADR-014 §3.3): an unchanged strip diffs to nothing,
// a content-or-state change to one entry reports that entry's rect (its width and the
// strip's cell band), a content change to several entries reports one rect each, an
// arrangement change (a size, an entry count, any position or width) is one whole-strip
// rect, and rects that would not fit the caller's cap collapse into the whole strip.
// Pure solver: no strip, no wire. The diff's parity against the shell's solver was
// test_panel_layout_parity's (parity_hit_and_diff — retired with the shell-side solver at
// the phase-4 switchover); this file pins the rect semantics.
#include "lumen_test.hpp"

#include <stdio.h>

#include <string.h>

import std;
import lx.foundation;
import lx.shell.panel;

namespace {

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

/// The cell flags the scenes take (per-slot facts, the layout carries into the cells).
unsigned g_attention_slot = ~0u;

unsigned flags_fn(unsigned slot, void*) {
    return slot == g_attention_slot ? lx::panel::cell_attention : 0u;
}

/// One scene both layouts of a diff pair take. The label revision of one slot is
/// bumpable, so a content-only change can be driven without touching geometry.
struct scene {
    unsigned windows = 4;
    int width = 1024;
    double px = -1.0;
    double py = -1.0;
    bool capturing = false;
    lx::panel::panel_logout logout{};
    lx::panel::panel_apps apps{};
    lx::panel::panel_notice notice{};
    const lx::panel::panel_ws_input* ws = nullptr;
    lx::panel::panel_clock clock{};
    unsigned attention_slot = ~0u;
    unsigned label_bump_slot = ~0u;
    unsigned label_bump_rev = 5;
};

lx::panel::panel_layout lay_out(const scene& s) {
    static unsigned label_rev[lx::panel::k_max_toplevels];
    static unsigned icon_rev[lx::panel::k_max_toplevels];
    static unsigned order[lx::panel::k_max_toplevels];
    g_attention_slot = s.attention_slot;
    for (unsigned i = 0; i < s.windows; ++i) {
        order[i] = i;
        label_rev[i] = i == s.label_bump_slot ? s.label_bump_rev : 1u;
        icon_rev[i] = 1u;
    }
    lx::panel::task_view v{};
    v.order = order;
    v.count = s.windows;
    v.focused = ~0u;
    v.label_rev = label_rev;
    v.icon_rev = icon_rev;
    v.flags = &flags_fn;
    lx::panel::panel_layout out{};
    lx::panel::layout_panel(v, s.width, lx::panel::k_panel_height, s.px, s.py,
                            lx::panel::strip_items{}, out, s.logout, s.apps, s.notice, s.capturing,
                            s.ws, nullptr, 0, lx::panel::panel_bell{}, false, s.clock);
    return out;
}

/// The cell rect panel_diff reports for entry i (its width, the strip's cell band).
lx::rect2i cell_rect(const lx::panel::panel_layout& l, unsigned i) {
    return {l.cells[i].x, l.cell_y, l.cells[i].w, l.cell_h};
}

} // namespace

LUMEN_TEST(diff_identical_and_empty) {
    // Identical scenes: no dirty rects. The empty and zero-cap edges hold.
    scene base{};
    lx::panel::panel_layout a = lay_out(base);
    lx::panel::panel_layout b = lay_out(base);
    lx::rect2i rects[8];
    CHECKF(lx::panel::panel_diff(a, b, rects, 8) == 0, "identical layouts diff to nothing");
    CHECKF(lx::panel::panel_diff(a, a, rects, 8) == 0, "self-diff is empty");
    CHECKF(lx::panel::panel_diff(a, b, rects, 0) == 0, "cap 0 reports nothing");
    lx::panel::panel_layout blank{};
    CHECKF(lx::panel::panel_diff(blank, blank, rects, 8) == 0, "two empty layouts: nothing");
    // An unsized `from` (nothing drawn yet) against the first laid-out frame is the
    // arrangement case: one whole-strip rect. The reverse (`to` unsized) reports nothing.
    CHECKF(lx::panel::panel_diff(blank, a, rects, 8) == 1 && rects[0].width == base.width,
           "the first frame is a whole-strip arrangement rect");
    CHECKF(lx::panel::panel_diff(a, blank, rects, 8) == 0,
           "an unsized `to` has nothing to damage yet");
}

LUMEN_TEST(diff_per_entry_rects) {
    // One entry's content changed: exactly one rect, that entry's cell.
    scene base{};
    lx::panel::panel_layout a = lay_out(base);
    scene relabel = base;
    relabel.label_bump_slot = 1;
    lx::panel::panel_layout b = lay_out(relabel);
    lx::rect2i rects[8];
    CHECKF(lx::panel::panel_diff(a, b, rects, 8) == 1, "one relabel: one rect");
    CHECKF(rects[0].x == cell_rect(b, 1).x && rects[0].width == cell_rect(b, 1).width &&
               rects[0].y == cell_rect(b, 1).y && rects[0].height == cell_rect(b, 1).height,
           "the rect is entry 1's cell (%d,%d,%d,%d)", rects[0].x, rects[0].y, rects[0].width,
           rects[0].height);
    // The rect is the cell band, not the whole strip.
    CHECKF(rects[0].width < b.width, "a content rect is not the whole strip");

    // One entry's state changed (attention): the same shape.
    scene attention = base;
    attention.attention_slot = 3;
    lx::panel::panel_layout c = lay_out(attention);
    CHECKF(lx::panel::panel_diff(a, c, rects, 8) == 1, "one flag change: one rect");
    CHECKF(rects[0].x == cell_rect(c, 3).x && rects[0].width == cell_rect(c, 3).width,
           "the rect is entry 3's cell");

    // Two entries changed: one rect each, in entry order.
    scene both = base;
    both.label_bump_slot = 1;
    both.attention_slot = 2;
    lx::panel::panel_layout d = lay_out(both);
    const unsigned n = lx::panel::panel_diff(a, d, rects, 8);
    CHECKF(n == 2, "two changed entries: two rects (got %u)", n);
    CHECKF(rects[0].x == cell_rect(d, 1).x && rects[0].width == cell_rect(d, 1).width,
           "the first rect is entry 1's");
    CHECKF(rects[1].x == cell_rect(d, 2).x && rects[1].width == cell_rect(d, 2).width,
           "the second rect is entry 2's");

    // A hover move is a state change to the hovered entry alone.
    scene hover = base;
    hover.px = 100.0;
    hover.py = 16.0;
    lx::panel::panel_layout h = lay_out(hover);
    const int hit = lx::panel::panel_hit(h, 100.0, 16.0);
    CHECKF(hit >= 0, "the hover landed on an entry");
    CHECKF(lx::panel::panel_diff(a, h, rects, 8) == 1, "a hover move: one rect");
    CHECKF(rects[0].x == cell_rect(h, hit).x && rects[0].width == cell_rect(h, hit).width,
           "the rect is the hovered entry's cell");
}

LUMEN_TEST(diff_arrangement_and_cap) {
    // An entry count change rearranges: one whole-strip rect.
    scene base{};
    lx::panel::panel_layout a = lay_out(base);
    scene grown = base;
    grown.windows = 5;
    lx::panel::panel_layout b = lay_out(grown);
    lx::rect2i rects[8];
    CHECKF(lx::panel::panel_diff(a, b, rects, 8) == 1, "an arrangement change: one rect");
    CHECKF(rects[0].x == 0 && rects[0].y == 0 && rects[0].width == b.width &&
               rects[0].height == b.height,
           "it covers the whole strip");
    // A width change is an arrangement too (a configure).
    scene wider = base;
    wider.width = 1280;
    lx::panel::panel_layout w = lay_out(wider);
    CHECKF(lx::panel::panel_diff(a, w, rects, 8) == 1 && rects[0].width == 1280,
           "a configure is one whole-strip rect");

    // Over the cap the rects collapse into the whole strip (never a partial answer).
    scene both = base;
    both.label_bump_slot = 1;
    both.attention_slot = 2;
    lx::panel::panel_layout d = lay_out(both);
    CHECKF(lx::panel::panel_diff(a, d, rects, 1) == 1 && rects[0].width == d.width,
           "two changes with cap 1: the whole strip");
    CHECKF(lx::panel::panel_diff(a, d, rects, 2) == 2, "two changes with cap 2: both rects");
    scene three = base;
    three.label_bump_slot = 1;
    three.attention_slot = 2;
    three.px = 100.0;
    three.py = 16.0;
    lx::panel::panel_layout t = lay_out(three);
    const unsigned uncapped = lx::panel::panel_diff(a, t, rects, 8);
    CHECKF(uncapped == 3, "three changed entries: three rects (got %u)", uncapped);
    CHECKF(lx::panel::panel_diff(a, t, rects, 2) == 1 && rects[0].width == t.width,
           "over the cap: the whole strip, once");
}

LUMEN_TEST(diff_buttons_clock_notice) {
    // The buttons' state rects, the notice's, the clock's.
    lx::rect2i rects[8];
    scene base{};
    base.logout = {true, false};
    base.apps = {true, false, false};
    lx::panel::panel_layout a = lay_out(base);
    CHECKF(a.logout_w > 0 && a.apps_w > 0, "the buttons are on");

    // The logout button armed: its rect alone.
    scene armed = base;
    armed.logout.pressed = true;
    lx::panel::panel_layout l = lay_out(armed);
    CHECKF(lx::panel::panel_diff(a, l, rects, 8) == 1, "a button state: one rect");
    CHECKF(rects[0].x == l.logout_x && rects[0].width == l.logout_w && rects[0].y == l.cell_y &&
               rects[0].height == l.cell_h,
           "it is the logout button's rect");

    // The Apps button latched open: its rect alone.
    scene open = base;
    open.apps.open = true;
    lx::panel::panel_layout o = lay_out(open);
    CHECKF(lx::panel::panel_diff(a, o, rects, 8) == 1, "the apps latch: one rect");
    CHECKF(rects[0].x == o.apps_x && rects[0].width == o.apps_w, "it is the Apps button's rect");

    // The notice appearing is an arrangement change (it takes the entries' place).
    scene notice_on = base;
    notice_on.notice = {true, 1u};
    lx::panel::panel_layout n = lay_out(notice_on);
    CHECKF(lx::panel::panel_diff(a, n, rects, 8) == 1 && rects[0].width == n.width,
           "the notice appearing rearranges: the whole strip");
    // Its text changing in place is its rect.
    scene notice_new = notice_on;
    notice_new.notice.rev = 2u;
    lx::panel::panel_layout n2 = lay_out(notice_new);
    CHECKF(lx::panel::panel_diff(n, n2, rects, 8) == 1, "a notice text change: one rect");
    CHECKF(rects[0].x == n2.notice_x && rects[0].width == n2.notice_w, "it is the notice's rect");

    // The clock's minute passed: the rect(s) cover the clock cell and nothing else (the
    // solver reports the old and the new cell; a stationary clock's are the same rect).
    scene clock_on = base;
    std::snprintf(clock_on.clock.text, sizeof(clock_on.clock.text), "Mon, 03 Dec  10:30");
    clock_on.clock.width = 120;
    clock_on.clock.rev = 4;
    lx::panel::panel_layout k = lay_out(clock_on);
    CHECKF(k.clock_w > 0, "the clock is on");
    scene clock_tick = clock_on;
    clock_tick.clock.rev = 5;
    lx::panel::panel_layout k2 = lay_out(clock_tick);
    const unsigned nc = lx::panel::panel_diff(k, k2, rects, 8);
    CHECKF(nc >= 1 && nc <= 2, "a clock tick: the clock's rect(s) (got %u)", nc);
    for (unsigned i = 0; i < nc; ++i)
        CHECKF(rects[i].x == k2.clock_x && rects[i].width == k2.clock_w &&
                   rects[i].y == k2.cell_y && rects[i].height == k2.cell_h,
               "rect %u is the clock cell", i);
}

LUMEN_TEST(diff_workspace_cells) {
    // The indicator's state rides its cells: the active cell moving is one rect.
    lx::rect2i rects[8];
    lx::panel::panel_ws_input ws{};
    ws.count = 3;
    std::snprintf(ws.items[0].name, sizeof(ws.items[0].name), "1");
    ws.items[0].flags = lx::panel::ws_cell_active | lx::panel::ws_cell_occupied;
    ws.items[0].rev = 1;
    ws.items[0].id = 0;
    std::snprintf(ws.items[1].name, sizeof(ws.items[1].name), "2");
    ws.items[1].rev = 1;
    ws.items[1].id = 1;
    std::snprintf(ws.items[2].name, sizeof(ws.items[2].name), "3");
    ws.items[2].rev = 1;
    ws.items[2].id = 2;
    scene base{};
    base.ws = &ws;
    base.apps = {true, false, false};
    lx::panel::panel_layout a = lay_out(base);
    CHECKF(a.ws_count == 3, "three cells shown");
    lx::panel::panel_ws_input ws2 = ws;
    ws2.items[0].flags = lx::panel::ws_cell_occupied;
    ws2.items[1].flags = lx::panel::ws_cell_active | lx::panel::ws_cell_occupied;
    scene switched = base;
    switched.ws = &ws2;
    lx::panel::panel_layout b = lay_out(switched);
    // The active cell moved from cell 0 to cell 1: both cells' rects (a state change to
    // two cells), no arrangement.
    const unsigned n = lx::panel::panel_diff(a, b, rects, 8);
    CHECKF(n == 2, "two ws cells changed state: two rects (got %u)", n);
    CHECKF(rects[0].x == b.ws[0].x && rects[0].width == b.ws[0].w, "the first is cell 0's");
    CHECKF(rects[1].x == b.ws[1].x && rects[1].width == b.ws[1].w, "the second is cell 1's");

    // A name change (a rev bump) on one cell is that cell's rect.
    lx::panel::panel_ws_input ws3 = ws;
    ws3.items[2].rev = 2;
    scene renamed = base;
    renamed.ws = &ws3;
    lx::panel::panel_layout c = lay_out(renamed);
    CHECKF(lx::panel::panel_diff(a, c, rects, 8) == 1, "one ws rev: one rect");
    CHECKF(rects[0].x == c.ws[2].x && rects[0].width == c.ws[2].w, "it is cell 2's");
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
