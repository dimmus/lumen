// The item contract (:item): the compile-time registry, the [panel] key mapping, the
// registry as a node_observer (mark_referenced remembers, node_destroyed forgets), and the
// key-popup counter behind the keyboard interactivity flip.
#include "alloc_counting.hpp"
#include "lumen_test.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

import std;
import lx.foundation;
import lx.trace;
import lx.runtime;
import lx.gfx;
import lx.scene;
import lx.text;
import lx.ui;
import lx.shell.panel;

namespace {
std::atomic<unsigned long long> g_allocations{0};
} // namespace

#if LUMEN_TEST_ALLOC_COUNTING
void* operator new(std::size_t n) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
#endif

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

/// The smallest reducer the pool can hold (a `type()` and a rebuild that does nothing).
struct dummy_node final : lx::ui::reducer_host {
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    void rebuild(lx::ui::build_context&, lx::ui::reconciler&) override {}
};

} // namespace

LUMEN_TEST(item_registry_rows) {
    // §3.1: name (the [panel] key), zone, switchability.
    using lx::panel::item_id;
    CHECKF(lx::panel::k_item_count == static_cast<unsigned>(item_id::count), "nine rows");
    CHECKF(std::strcmp(lx::panel::item_info(item_id::apps).name, "apps") == 0, "apps row");
    CHECKF(lx::panel::item_info(item_id::tasks).zone == lx::panel::item_zone::fill,
           "the tasks item is the fill zone");
    CHECKF(lx::panel::item_info(item_id::clock).zone == lx::panel::item_zone::end, "clock at end");
    CHECKF(!lx::panel::item_info(item_id::capture).user_switchable,
           "the privacy indicator is not an item the user can switch off");
    CHECKF(!lx::panel::item_info(item_id::notice).user_switchable, "the notice is not either");
    CHECKF(lx::panel::item_info(item_id::clock).key_taking &&
               lx::panel::item_info(item_id::bell).key_taking,
           "the clock's and the bell's popups take the keyboard");
    CHECKF(!lx::panel::item_info(item_id::tasks).key_taking, "tasks' popups do not");
}

LUMEN_TEST(item_registry_observer) {
    // §3.2: an item's build marks its node mark_referenced() and stores the pointer;
    // node_destroyed clears it. lx.ui does not change.
    lx::panel::item_registry r;
    CHECKF(r.marked() == 0, "nothing remembered");
    {
        dummy_node a;
        dummy_node b;
        r.remember(lx::panel::item_id::tasks, a);
        r.remember(lx::panel::item_id::clock, b);
        CHECKF(r.marked() == 2, "two remembered");
        CHECKF(r.node(lx::panel::item_id::tasks) == &a, "the tasks node is the one stored");
        // Re-remember is an overwrite (a rebuild that re-marks): the count is live nodes.
        r.remember(lx::panel::item_id::tasks, b);
        CHECKF(r.marked() == 2 && r.node(lx::panel::item_id::tasks) == &b, "re-remember overwrote");
        // One node dies: its slot clears, the other stays.
        r.remember(lx::panel::item_id::tasks, a);
        {
            dummy_node dying;
            r.remember(lx::panel::item_id::workspaces, dying);
            CHECKF(r.marked() == 3, "three live before the destroy");
        }
        CHECKF(r.marked() == 2, "node_destroyed cleared the dead node's slot");
        CHECKF(r.node(lx::panel::item_id::workspaces) == nullptr, "workspaces slot empty");
        CHECKF(r.node(lx::panel::item_id::tasks) != nullptr, "tasks slot survives");
        // A node the registry never saw costs nothing.
        dummy_node stranger;
        stranger.mark_referenced();
        CHECKF(r.marked() == 2, "the stranger changed nothing");
    }
    // Both remaining nodes died with the scope: every slot is clear.
    CHECKF(r.marked() == 0, "the scope's end cleared the rest");
    CHECKF(r.node(lx::panel::item_id::tasks) == nullptr &&
               r.node(lx::panel::item_id::clock) == nullptr,
           "no dangling reducer pointer anywhere");
    r.clear();
    CHECKF(r.marked() == 0, "clear is a no-op on an empty registry");
}

LUMEN_TEST(item_key_popups) {
    // §3.4: the strip counts open key-taking popups; the role flips while the count is
    // non-zero.
    lx::panel::key_popup_count k;
    CHECKF(!k.any() && k.count() == 0, "none open");
    k.opened();
    CHECKF(k.any() && k.count() == 1, "one open");
    k.opened();
    CHECKF(k.count() == 2, "two open");
    k.closed();
    k.closed();
    CHECKF(!k.any(), "all closed");
    k.closed(); // underflow is a no-op, never a wrap
    CHECKF(!k.any() && k.count() == 0, "no underflow");
}

namespace {

lx::panel::panel_strip* g_test_strip = nullptr;

/// The request_tick sink's poke counter (the sink is a plain function pointer, so the
/// counter lives here, not in a capture).
unsigned g_pokes = 0;

lx::ui::child describe_test_strip(lx::ui::build_context&) {
    return g_test_strip ? g_test_strip->describe_for_test() : nullptr;
}

/// The headless-strip harness the steady-frame test uses, factored: the UI resources,
/// one ui_root over a draw list, a two-window toplevel table (one focused) and the strip
/// attached at 1280 px. `attach(want)` re-attaches — the same relayout the strip's next
/// frame would run with the new item set (after_dispatch itself is the surface's, not
/// the headless harness's).
struct strip_fixture {
    lx::text::face_cache faces{};
    lx::text::shape_cache shapes{};
    lx::text::itemizer items_text{};
    lx::gfx::atlas atlas{};
    lx::text::glyph_cache glyphs{atlas};
    lx::ui::icon_cache icons{atlas};
    lx::ui::ui_resources res{};
    lx::runtime::memory_arena arena{512 * 1024};
    lx::ui::ui_root root{arena};
    std::unique_ptr<lx::scene::draw_list> list = std::make_unique<lx::scene::draw_list>();
    lx::panel::toplevel_table table{};
    lx::panel::item_registry reg{};
    lx::panel::panel_strip::sources src{};
    lx::panel::panel_strip strip{};

    strip_fixture() {
        res.text = {{&faces, &shapes, &items_text}, &glyphs, nullptr};
        res.icons = &icons;
        lx::ui::set_ui_resources(res);
        void* a = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008));
        void* b = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8010));
        (void)table.wlr_add(a);
        (void)table.wlr_add(b);
        table.wlr_title(a, "Terminal");
        table.wlr_title(b, "Browser");
        table.wlr_state(a, lx::panel::wlr_activated);
        table.wlr_done(a);
        table.wlr_done(b);
        table.zlm_created(a, 1);
        table.zlm_created(b, 2);
        table.zlm_done();
        (void)table.drain_changes();
        src.toplevels = &table;
        src.task_listed = [](unsigned, void*) { return true; };
        src.task_flags = [](unsigned, void*) { return 0u; };
        src.fill_clock = [](lx::panel::panel_clock& out, void*) {
            *std::format_to_n(out.text, sizeof(out.text) - 1, "Mon, 03 Dec  10:30").out = '\0';
            out.width = 96;
            out.rev = 7;
        };
        src.focused_slot = [](void* u) {
            auto& t = *static_cast<lx::panel::toplevel_table*>(u);
            return t.slot_of(reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008)));
        };
        src.user = &table;
    }

    ~strip_fixture() {
        strip.destroy();
        g_test_strip = nullptr;
        lx::ui::set_ui_resources({});
    }

    void attach(const lx::panel::strip_items& want) {
        strip.attach_headless_for_test(root.context(), reg, want, src, 1280);
        g_test_strip = &strip;
        root.set_describer(&describe_test_strip);
        root.set_bounds({0, 0, 1280, lx::panel::k_panel_height});
        // Warm-up: the first build remembers the item reducers, the second settles layout.
        CHECKF(root.tick(*list), "initial strip frame succeeds");
        lx::ui::invalidate_layout(*root.tree());
        CHECKF(root.tick(*list), "warm-up frame succeeds");
    }
};

} // namespace

LUMEN_TEST(panel_strip_build_and_steady_frame) {
    // §3.5: exercise build_ui, the item reducer dispatch flow, and assert that a steady
    // frame allocates nothing (G5).
    lx::text::face_cache faces{};
    lx::text::shape_cache shapes{};
    lx::text::itemizer items_text{};
    lx::gfx::atlas atlas{};
    lx::text::glyph_cache glyphs{atlas};
    lx::ui::icon_cache icons{atlas};
    lx::ui::ui_resources res{};
    res.text = {{&faces, &shapes, &items_text}, &glyphs, nullptr};
    res.icons = &icons;
    lx::ui::set_ui_resources(res);

    lx::runtime::memory_arena arena{512 * 1024};
    lx::ui::ui_root root{arena};
    auto list = std::make_unique<lx::scene::draw_list>();

    lx::panel::toplevel_table table;
    void* a = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008));
    void* b = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8010));
    (void)table.wlr_add(a);
    (void)table.wlr_add(b);
    table.wlr_title(a, "Terminal");
    table.wlr_title(b, "Browser");
    table.wlr_state(a, lx::panel::wlr_activated);
    table.wlr_done(a);
    table.wlr_done(b);
    table.zlm_created(a, 1);
    table.zlm_created(b, 2);
    table.zlm_done();
    (void)table.drain_changes();

    lx::panel::item_registry reg;
    lx::panel::panel_strip::sources src{};
    src.toplevels = &table;
    src.task_listed = [](unsigned, void*) { return true; };
    src.task_flags = [](unsigned, void*) { return 0u; };
    // The bell on the strip, as the link's fetch fills it: shown (owned), unread — so
    // the G5 frame runs the bell's build too (the indicator, the count pill).
    static lx::panel::panel_bell bell_state{};
    bell_state.shown = true;
    bell_state.unread = 2;
    src.fill_bell = [](lx::panel::panel_bell& out, void*) { out = bell_state; };
    src.focused_slot = [](void* u) {
        auto& t = *static_cast<lx::panel::toplevel_table*>(u);
        return t.slot_of(reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008)));
    };
    src.user = &table;

    lx::panel::panel_strip strip;
    strip.attach_headless_for_test(root.context(), reg, lx::panel::strip_items{}, src, 1280);
    g_test_strip = &strip;
    root.set_describer(&describe_test_strip);
    root.set_bounds({0, 0, 1280, lx::panel::k_panel_height});

    // Warm-up frames: first build remembers all 9 item reducers (the tray's lands
    // with the §5.1 wiring); second settles layout.
    CHECKF(root.tick(*list), "initial strip frame succeeds");
    CHECKF(root.tree() != nullptr, "strip root tree built");
    CHECKF(reg.marked() == 9, "all 9 item reducers remembered in registry");
    CHECKF(strip.committed().bell_w > 0, "the bell's cell is laid out");
    lx::ui::invalidate_layout(*root.tree());
    CHECKF(root.tick(*list), "warm-up frame succeeds");

    // G5 steady-frame check: 10 unchanged frames allocate nothing.
    const unsigned long long before = g_allocations.load(std::memory_order_relaxed);
    for (int i = 0; i < 10; ++i) {
        lx::ui::invalidate_layout(*root.tree());
        CHECKF(root.tick(*list), "steady frame succeeds");
    }
#if LUMEN_TEST_ALLOC_COUNTING
    CHECKF(g_allocations.load(std::memory_order_relaxed) == before,
           "steady panel frame must allocate 0 times (got %llu)",
           g_allocations.load(std::memory_order_relaxed) - before);
#else
    (void)before;
#endif

    // Reducer dispatch flow: a table fact change drives table_changed -> rebuild cleanly.
    table.wlr_title(a, "Terminal II");
    strip.table_changed(table.drain_changes());
    lx::ui::invalidate_layout(*root.tree());
    CHECKF(root.tick(*list), "post-change frame succeeds");

    g_test_strip = nullptr;
    strip.destroy();
    lx::ui::set_ui_resources({});
}

LUMEN_TEST(panel_strip_bell_item_and_click) {
    // The bell item (ADR-014 §5.2, N4): laid out while the shell serves notifications,
    // gone when it does not; a press-and-release on its cell fires the strip's bell
    // click with the button, the press's serial and the cell — the anchor §3.4's menu
    // hangs from and the token's press; a release off the cell, or of another button,
    // is no click. The unread count rides the layout (the build draws it).
    lx::text::face_cache faces{};
    lx::text::shape_cache shapes{};
    lx::text::itemizer items_text{};
    lx::gfx::atlas atlas{};
    lx::text::glyph_cache glyphs{atlas};
    lx::ui::icon_cache icons{atlas};
    lx::ui::ui_resources res{};
    res.text = {{&faces, &shapes, &items_text}, &glyphs, nullptr};
    res.icons = &icons;
    lx::ui::set_ui_resources(res);

    lx::runtime::memory_arena arena{512 * 1024};
    lx::ui::ui_root root{arena};
    auto list = std::make_unique<lx::scene::draw_list>();

    lx::panel::toplevel_table table;
    void* a = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008));
    (void)table.wlr_add(a);
    table.wlr_title(a, "Terminal");
    table.wlr_done(a);
    table.zlm_created(a, 1);
    table.zlm_done();
    (void)table.drain_changes();

    lx::panel::item_registry reg;
    static lx::panel::panel_bell bell_state{};
    bell_state.shown = true;
    bell_state.dnd = false;
    bell_state.unread = 7;
    // The click's record (the sources take plain function pointers — file-scope statics).
    static lx::rect2i clicked_cell{};
    static unsigned clicked_button = 0;
    static unsigned clicked_serial = 0;
    static unsigned clicks = 0;
    clicked_cell = {};
    clicked_button = clicked_serial = clicks = 0;

    lx::panel::panel_strip::sources src{};
    src.toplevels = &table;
    src.task_listed = [](unsigned, void*) { return true; };
    src.task_flags = [](unsigned, void*) { return 0u; };
    src.fill_clock = [](lx::panel::panel_clock& out, void*) {
        *std::format_to_n(out.text, sizeof(out.text) - 1, "Mon, 03 Dec  10:30").out = '\0';
        out.width = 96;
        out.rev = 7;
    };
    src.fill_bell = [](lx::panel::panel_bell& out, void*) { out = bell_state; };
    src.bell_click = [](const lx::rect2i& cell, unsigned serial, unsigned button, void*) {
        clicked_cell = cell;
        clicked_button = button;
        clicked_serial = serial;
        ++clicks;
    };
    src.focused_slot = [](void* u) {
        auto& t = *static_cast<lx::panel::toplevel_table*>(u);
        return t.slot_of(reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008)));
    };
    src.user = &table;

    lx::panel::panel_strip strip;
    strip.attach_headless_for_test(root.context(), reg, lx::panel::strip_items{}, src, 1280);
    g_test_strip = &strip;
    root.set_describer(&describe_test_strip);
    root.set_bounds({0, 0, 1280, lx::panel::k_panel_height});
    CHECKF(root.tick(*list), "initial strip frame succeeds");
    lx::ui::invalidate_layout(*root.tree());
    CHECKF(root.tick(*list), "warm-up frame succeeds");

    // The cell: at the layout's place, the count in the input the build draws.
    const lx::panel::panel_layout& l = strip.committed();
    CHECKF(l.bell_w > 0 && l.bell_unread == 7, "the bell shows with its unread count");
    const double cx = static_cast<double>(l.bell_x) + static_cast<double>(l.bell_w) / 2.0;
    const double cy = static_cast<double>(l.cell_y) + static_cast<double>(l.cell_h) / 2.0;

    // Left press and release on the bell: one click, the button, the serial, the cell.
    strip.pointer_motion(cx, cy);
    strip.pointer_button(0x110, true, 42);
    strip.pointer_button(0x110, false, 0);
    CHECKF(clicks == 1, "a left click on the bell fires once");
    CHECKF(clicked_button == 0x110 && clicked_serial == 42, "the button and serial ride");
    CHECKF(clicked_cell.x == l.bell_x && clicked_cell.width == l.bell_w &&
               clicked_cell.y == l.cell_y && clicked_cell.height == l.cell_h,
           "the click names the bell's cell");

    // A middle click too — the do-not-disturb gesture's button, the same shape.
    strip.pointer_motion(cx, cy);
    strip.pointer_button(0x112, true, 43);
    strip.pointer_button(0x112, false, 0);
    CHECKF(clicks == 2 && clicked_button == 0x112 && clicked_serial == 43,
           "a middle click fires the same cell event");

    // A release off the cell: no click (the press was not a press-and-release on the
    // bell); the press is consumed either way.
    strip.pointer_motion(cx, cy);
    strip.pointer_button(0x110, true, 44);
    strip.pointer_motion(10.0, 10.0);
    strip.pointer_button(0x110, false, 0);
    CHECKF(clicks == 2, "a release off the bell is no click");

    // A release of another button than the press's: no click, and the fresh press fires
    // on its own matching release.
    strip.pointer_motion(cx, cy);
    strip.pointer_button(0x110, true, 45);
    strip.pointer_button(0x112, false, 0);
    CHECKF(clicks == 2, "a release of another button is no click");
    strip.pointer_button(0x110, true, 46);
    strip.pointer_button(0x110, false, 0);
    CHECKF(clicks == 3 && clicked_serial == 46, "the matching release fires");

    // Not owned: no bell at all (the strip's notice row carries the report instead).
    // The headless harness applies the state change by re-attaching — the same relayout
    // the live strip's next after_dispatch would run on the bell_changed dirty.
    bell_state.shown = false;
    bell_state.unread = 0;
    strip.attach_headless_for_test(root.context(), reg, lx::panel::strip_items{}, src, 1280);
    g_test_strip = &strip;
    root.set_describer(&describe_test_strip);
    CHECKF(strip.committed().bell_w == 0 && strip.committed().bell_unread == 0,
           "the bell is gone while the shell does not serve notifications");
    CHECKF(root.tick(*list), "the re-describe without the bell succeeds");

    g_test_strip = nullptr;
    strip.destroy();
    lx::ui::set_ui_resources({});
}

LUMEN_TEST(item_live_toggle) {
    // §4.2: a [panel] key applies live — `false` removes the item from every strip at
    // the next frame, and the keys the strip records are the ones the solver multiplies
    // in. The capture indicator and the notice are not user items: no toggle touches
    // them. The headless harness applies the new set by re-attaching (the same relayout
    // the next frame's after_dispatch would run; after_dispatch itself is the surface's,
    // seat-proven wiring).
    strip_fixture fx;
    lx::panel::strip_items want{}; // every key on — the default
    fx.attach(want);
    CHECKF(fx.strip.items().apps && fx.strip.items().workspaces && fx.strip.items().tasks &&
               fx.strip.items().clock && fx.strip.items().logout,
           "the default set is on");
    CHECKF(fx.strip.committed().clock_w > 0, "the clock's cell is laid out");
    CHECKF(fx.strip.committed().count == 2, "both windows listed");
    CHECKF(fx.reg.marked() == 9, "all item reducers remembered");

    // The Apps key flipped off: the want records at once; the next frame drops the
    // button and the tasks entries shift into its place (an arrangement change).
    lx::panel::strip_items off = want;
    off.apps = false;
    fx.strip.set_items(off);
    CHECKF(!fx.strip.items().apps && fx.strip.items().clock, "the want recorded live");
    fx.attach(off);
    CHECKF(fx.strip.committed().apps_w == 0, "the Apps button is gone");
    CHECKF(fx.strip.committed().clock_w > 0 && fx.strip.committed().count == 2,
           "the other items are untouched");
    CHECKF(fx.reg.marked() == 9, "the reducers are remembered even with an item off");

    // The clock key off too: its cell goes, the logout button and the tasks stay.
    off.clock = false;
    fx.strip.set_items(off);
    fx.attach(off);
    CHECKF(fx.strip.committed().clock_w == 0, "the clock's cell is gone");
    CHECKF(fx.strip.committed().logout_w > 0 && fx.strip.committed().count == 2,
           "logout and the task entries stay");

    // The capture indicator is not a user item: capturing survives every toggle.
    fx.strip.set_capturing(true);
    fx.attach(off);
    CHECKF(fx.strip.committed().capture_w > 0, "the privacy indicator shows");
    CHECKF(fx.strip.committed().clock_w == 0, "still without the clock");
    off.clock = true;
    fx.strip.set_items(off);
    fx.attach(off);
    CHECKF(fx.strip.committed().clock_w > 0 && fx.strip.committed().capture_w > 0,
           "the clock returns; the indicator stays");
    fx.strip.set_capturing(false);
    fx.attach(off);
    CHECKF(fx.strip.committed().capture_w == 0, "the indicator clears again");

    // The notice is not a user item either: it shows over a stripped set, and clearing
    // it drops only it.
    fx.strip.set_notice("could not start Org App");
    fx.attach(off);
    CHECKF(fx.strip.committed().notice_w > 0 && fx.strip.committed().count == 0,
           "the notice takes the entries' place");
    fx.strip.set_notice(nullptr);
    fx.attach(off);
    CHECKF(fx.strip.committed().notice_w == 0 && fx.strip.committed().count == 2,
           "cleared, the entries return");

    // Setting the same want again leaves the solver's input identical (a no-op toggle).
    const int clock_x = fx.strip.committed().clock_x;
    const unsigned count = fx.strip.committed().count;
    fx.strip.set_items(off);
    fx.attach(off);
    CHECKF(fx.strip.committed().clock_x == clock_x && fx.strip.committed().count == count,
           "an identical want relayouts the same strip");
}

LUMEN_TEST(panel_strip_hover_pokes_tick) {
    // t1 strip damage-scoping: the CELLS' hover and press painting is the engine's — the
    // cells are interactive control nodes, so their state changes damage their ink bounds
    // and answer on the surface's own frame; the strip's builds read none of it. A
    // transition that changes nothing the builds read wakes nothing; the clock's hover and
    // press do (its build renders the text colour from them) and poke the tick sink
    // exactly there — the original pin's intent (ADR-014 phase 2's M2 fix: dirty_ alone
    // never wakes the process; the poke is the wake). A motion that transitions nothing
    // pokes nothing, a null sink (the headless fixtures' default) stays a no-op, and the
    // poke allocates nothing.
    strip_fixture fx;
    fx.src.request_tick = [](void*) { ++g_pokes; };
    fx.src.clock_popup = [](const lx::rect2i&, unsigned, void*) {};
    fx.src.fill_workspaces = [](lx::panel::panel_ws_input& out, void*) {
        // Two cells: the indicator hides below two (the layout's own rule).
        out.count = 2;
        *std::format_to_n(out.items[0].name, sizeof(out.items[0].name) - 1, "1").out = '\0';
        *std::format_to_n(out.items[1].name, sizeof(out.items[1].name) - 1, "2").out = '\0';
        out.items[0].flags = lx::panel::ws_cell_active;
        out.items[0].id = 0;
        out.items[1].id = 1;
    };
    g_pokes = 0;
    // The Apps button needs the shell link's LauncherOpen fact to be laid out.
    fx.strip.set_apps(true, false);
    fx.attach(lx::panel::strip_items{}); // every item on

    const lx::panel::panel_layout& l = fx.strip.committed();
    CHECKF(l.count == 2, "two task entries laid out");
    CHECKF(l.ws_count == 2, "both workspace cells laid out");
    CHECKF(l.apps_w > 0 && l.clock_w > 0 && l.logout_w > 0, "apps, clock and logout present");
    const double cy = (l.cell_y + l.cell_h) / 2.0;
    const double c0x = l.cells[0].x + l.cells[0].w / 2.0;
    const double c1x = l.cells[1].x + l.cells[1].w / 2.0;
    const double ws0x = l.ws[0].x + l.ws[0].w / 2.0;
    const double appsx = l.apps_x + l.apps_w / 2.0;
    const double logoutx = l.logout_x + l.logout_w / 2.0;
    const double clockx = l.clock_x + l.clock_w / 2.0;
    // The gap between the workspace block and the entries (k_panel_gap wide): in the
    // cell band, on no cell at all.
    const double gapx = (l.ws[1].x + l.ws[1].w + l.cells[0].x) / 2.0;
    CHECKF(g_pokes == 0, "attaching pokes nothing");

    fx.strip.pointer_motion(c0x, cy);
    CHECKF(g_pokes == 0, "hover onto an entry wakes nothing: the engine paints the cell");
    fx.strip.pointer_motion(c0x + 1.0, cy);
    CHECKF(g_pokes == 0, "motion within a cell transitions nothing: no poke");

    // Entry→entry, entry→gap and the ws/apps/logout transitions cost no poke and no
    // allocation: the strip's state records them, its builds read none of them.
    const unsigned long long before = g_allocations.load(std::memory_order_relaxed);
    fx.strip.pointer_motion(c1x, cy);
    fx.strip.pointer_motion(gapx, cy);
    fx.strip.pointer_motion(ws0x, cy);
    fx.strip.pointer_motion(appsx, cy);
    fx.strip.pointer_motion(logoutx, cy);
    CHECKF(g_pokes == 0, "entry, gap, workspace, Apps and logout hover transitions wake nothing");
#if LUMEN_TEST_ALLOC_COUNTING
    CHECKF(g_allocations.load(std::memory_order_relaxed) == before,
           "engine-painted hover transitions must allocate 0 times (got %llu)",
           g_allocations.load(std::memory_order_relaxed) - before);
#else
    (void)before;
#endif

    fx.strip.pointer_motion(clockx, cy);
    CHECKF(g_pokes == 1, "entering the clock: its build reads the hover — one poke");
    fx.strip.pointer_motion(clockx + 1.0, cy);
    CHECKF(g_pokes == 1, "motion within the clock transitions nothing: no poke");
    fx.strip.pointer_button(0x110, true, 9);
    CHECKF(g_pokes == 2, "a clock press: the build reads the pressed flag — one poke");
    fx.strip.pointer_button(0x110, false, 0);
    CHECKF(g_pokes == 3, "the clock's release: the pressed flag clears — one poke");
    fx.strip.pointer_leave();
    CHECKF(g_pokes == 4, "leave with the clock hovered: the clock's hover loss pokes");

    fx.strip.pointer_motion(c0x, cy);
    CHECKF(g_pokes == 4, "hover onto an entry again wakes nothing");
    fx.strip.pointer_button(0x110, true, 10);
    CHECKF(g_pokes == 5,
           "a press wakes the click's frame (its async consequences time against it)");
    fx.strip.pointer_leave();
    CHECKF(g_pokes == 5,
           "leave with a press held: the reset is engine-painted, no poke of its own");

    // The null sink (the headless fixtures' default): a transition stays a plain no-op
    // and the strip works unchanged.
    fx.src.request_tick = nullptr;
    fx.attach(lx::panel::strip_items{});
    fx.strip.pointer_motion(c1x, cy);
    CHECKF(g_pokes == 5, "a null sink pokes nothing; attach_headless_for_test works unchanged");
}

LUMEN_TEST(clock_tick_scopes_dispatch_and_repaint) {
    // t1 strip damage-scoping, the minute tick (ADR-014 §4.1): the clock's minute passed —
    // exactly the clock reducer dispatches (its subtree re-describes; the reconciler
    // reuses every other node) and the frame damages only the clock's cell. The strip this
    // replaces dispatched all nine reducers (the snapshot revision moved for every item)
    // and asked the ledger for the whole strip.
    strip_fixture fx;
    static unsigned clock_minute = 30;
    static unsigned clock_rev = 7;
    fx.src.fill_clock = [](lx::panel::panel_clock& out, void*) {
        *std::format_to_n(out.text, sizeof(out.text) - 1, "Mon, 03 Dec  10:{:02}", clock_minute)
             .out = '\0';
        out.width = 96;
        out.rev = clock_rev;
    };
    fx.attach(lx::panel::strip_items{}); // every item on

    // Every item's reducer is live; the warm-up frames left them all caught up.
    lx::panel::item_id ids[lx::panel::k_item_count] = {
        lx::panel::item_id::apps,   lx::panel::item_id::workspaces, lx::panel::item_id::tasks,
        lx::panel::item_id::clock,  lx::panel::item_id::logout,     lx::panel::item_id::capture,
        lx::panel::item_id::notice, lx::panel::item_id::tray,       lx::panel::item_id::bell,
    };
    unsigned rebuilds0[lx::panel::k_item_count];
    for (unsigned i = 0; i < lx::panel::k_item_count; ++i) {
        CHECKF(fx.reg.node(ids[i]) != nullptr, "every item's reducer remembered");
        rebuilds0[i] = fx.reg.node(ids[i])->rebuilds();
    }
    const lx::panel::panel_layout& l = fx.strip.committed();
    CHECKF(l.clock_w > 0, "the clock's cell is laid out");
    const lx::rect2i cell{l.clock_x, l.cell_y, l.clock_w, l.cell_h};

    // The seat's first after_dispatch answers the first layout with a whole-strip frame
    // (`frame_` starts empty); the fixture plays that once so the tick below is measured
    // the way the seat measures it — against the layout the last frame showed.
    fx.strip.clock_changed(); // the same content: the baseline refresh
    fx.strip.after_dispatch();

    // The minute tick: the clock's text and revision move, the strip is told, and
    // after_dispatch lays the strip out and asks the ledger for the clock's cell alone
    // (the headless run stops at the plan; the surface steps are the seat's).
    ++clock_minute;
    ++clock_rev;
    fx.strip.clock_changed();
    fx.strip.after_dispatch();
    const std::span<const lx::rect2i> ledger = fx.strip.paint_ledger();
    CHECKF(ledger.size() >= 1, "the tick asked for a repaint");
    for (unsigned i = 0; i < ledger.size(); ++i)
        CHECKF(ledger[i].x == cell.x && ledger[i].y == cell.y && ledger[i].width == cell.width &&
                   ledger[i].height == cell.height,
               "the tick's ledger rect %u is the clock's cell %i,%i %ux%u (got %i,%i %ux%u)", i,
               cell.x, cell.y, static_cast<unsigned>(cell.width),
               static_cast<unsigned>(cell.height), ledger[i].x, ledger[i].y,
               static_cast<unsigned>(ledger[i].width), static_cast<unsigned>(ledger[i].height));

    // The frame: the describe dispatches the stale reducers, the reconciler reuses the
    // rest, the engine damages the re-rendered clock's text.
    g_test_strip = &fx.strip;
    fx.root.set_describer(&describe_test_strip);
    CHECKF(fx.root.tick(*fx.list), "the minute-tick frame succeeds");

    // Exactly the clock reducer dispatched: one more rebuild for the clock, none for the
    // other eight (the idle items' subtrees were reused untouched).
    for (unsigned i = 0; i < lx::panel::k_item_count; ++i) {
        const unsigned now = fx.reg.node(ids[i])->rebuilds();
        if (ids[i] == lx::panel::item_id::clock)
            CHECKF(now == rebuilds0[i] + 1, "the clock dispatched once (got %u → %u)", rebuilds0[i],
                   now);
        else
            CHECKF(now == rebuilds0[i], "item %u stayed idle on a clock tick (got %u → %u)", i,
                   rebuilds0[i], now);
    }

    // The tick's damage is the clock's cell alone: non-empty (the text re-rendered), and
    // every rect inside the cell — never the whole strip.
    const lx::ui::damage_ledger& damage = fx.root.frame_damage();
    CHECKF(damage.count() > 0, "the tick damaged the clock's cell");
    for (unsigned i = 0; i < damage.count(); ++i) {
        const lx::rect2i& r = damage.rects()[i];
        CHECKF(r.x >= cell.x && r.y >= cell.y && r.x + r.width <= cell.x + cell.width &&
                   r.y + r.height <= cell.y + cell.height,
               "damage rect %i,%i %ux%u leaves the clock's cell %i,%i %ux%u", r.x, r.y,
               static_cast<unsigned>(r.width), static_cast<unsigned>(r.height), cell.x, cell.y,
               static_cast<unsigned>(cell.width), static_cast<unsigned>(cell.height));
    }

    // A describe with nothing changed dispatches nothing: an idle frame costs no rebuild.
    const unsigned clock_rebuilds = fx.reg.node(lx::panel::item_id::clock)->rebuilds();
    lx::ui::invalidate_layout(*fx.root.tree());
    CHECKF(fx.root.tick(*fx.list), "a describe with nothing changed succeeds");
    CHECKF(fx.reg.node(lx::panel::item_id::clock)->rebuilds() == clock_rebuilds,
           "an idle describe dispatches nothing");

    g_test_strip = nullptr;
}

namespace {

/// Captures `panel.strip` debug `draw entries=…` lines while it lives. The sink is
/// process-wide, so it is scoped to one test and restored on exit.
struct strip_draw_log_capture {
    std::vector<std::string> draws;
    lx::trace::level saved_min = lx::trace::level::info;

    strip_draw_log_capture() {
        auto& log = lx::trace::logger::global();
        saved_min = log.min_level();
        log.set_min_level(lx::trace::level::debug);
        log.set_sink(&on_line, this);
    }
    ~strip_draw_log_capture() {
        auto& log = lx::trace::logger::global();
        log.set_sink(nullptr);
        log.set_min_level(saved_min);
    }
    strip_draw_log_capture(const strip_draw_log_capture&) = delete;
    strip_draw_log_capture& operator=(const strip_draw_log_capture&) = delete;

    static void on_line(lx::trace::level lvl, const char* category, const char* message,
                        void* user) {
        if (lvl != lx::trace::level::debug || !category || !message)
            return;
        if (std::strcmp(category, "panel.strip") != 0)
            return;
        const std::string_view msg{message};
        if (msg.starts_with("draw entries="))
            static_cast<strip_draw_log_capture*>(user)->draws.emplace_back(msg);
    }
};

} // namespace

LUMEN_TEST(line_owed_survives_callback_throttle) {
    // Pin be240ae (`line_owed_` latch in `panel_strip::after_dispatch()`):
    // (a) A content change while the frame callback is pending (`frame_due=false`) arms
    //     `line_owed_` without logging; when the surface's own loop advances `frames`
    //     outside `after_dispatch`, the next idle `after_dispatch` retroactively emits
    //     `draw entries=… focused=<new>` once and clears the latch (second idle pass: 0).
    // (b) A throttled content change followed by `frame_due` flipping true falls through
    //     via `owed_due`, runs the frame, emits `draw entries=…`, and clears the latch.
    // (c) Engine-painted task hover while throttled never arms `line_owed_` and emits 0
    //     draw lines.
    lx::panel::panel_strip::test_frame_state tf{};
    strip_fixture fx;
    static void* active_handle = nullptr;
    void* const a = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008));
    void* const b = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8010));
    active_handle = a;
    fx.src.focused_slot = [](void* u) {
        return static_cast<lx::panel::toplevel_table*>(u)->slot_of(active_handle);
    };
    fx.attach(lx::panel::strip_items{});

    tf.frame_due = true;
    tf.frames = 0;
    tf.last_damage_rects = 1;
    tf.damage_full = false;
    tf.ran = 0;
    fx.strip.set_test_frame_state(&tf);

    strip_draw_log_capture cap;

    // Baseline frame: populates `frame_` with focused=0 and commits frame 1.
    fx.strip.table_changed(lx::panel::table_facts);
    fx.strip.after_dispatch();
    CHECKF(tf.ran == 1 && tf.frames == 1, "baseline frame ran once (ran=%u frames=%llu)", tf.ran,
           static_cast<unsigned long long>(tf.frames));
    CHECKF(cap.draws.size() == 1 &&
               cap.draws[0].find("draw entries=2 hidden=0 focused=0 ") != std::string::npos,
           "baseline frame emitted focused=0 draw line (got %zu)", cap.draws.size());
    CHECKF(!fx.strip.line_owed_for_test(), "baseline frame leaves line_owed_ clear");

    // (a) Content change while frame callback is pending (app-smoke E2 silent-window shape).
    cap.draws.clear();
    tf.ran = 0;
    tf.frame_due = false;
    active_handle = b;
    fx.strip.table_changed(lx::panel::table_facts);
    fx.strip.after_dispatch();
    const bool armed_a = fx.strip.line_owed_for_test();
    CHECKF(tf.ran == 0 && tf.frames == 1,
           "throttled after_dispatch does not run a frame (ran=%u frames=%llu)", tf.ran,
           static_cast<unsigned long long>(tf.frames));
    CHECKF(cap.draws.empty(), "throttled after_dispatch emits no draw line while pending");

    // Surface's own frame loop answers the pending callback outside after_dispatch.
    ++tf.frames;
    fx.strip.after_dispatch();
    CHECKF(cap.draws.size() == 1 &&
               cap.draws[0].find("draw entries=2 hidden=0 focused=1 ") != std::string::npos,
           "idle after_dispatch retroactively emits 'draw entries=2 hidden=0 focused=1 ' after "
           "throttled frame commits (got %zu lines, armed=%d)",
           cap.draws.size(), armed_a ? 1 : 0);
    CHECKF(armed_a, "throttled content change armed line_owed_");
    CHECKF(!fx.strip.line_owed_for_test(), "retroactive emit clears line_owed_");
    CHECKF(tf.ran == 0, "retroactive emit does not run a second frame");

    // Second idle pass emits nothing.
    fx.strip.after_dispatch();
    CHECKF(cap.draws.size() == 1, "second idle after_dispatch emits 0 draw lines (got %zu)",
           cap.draws.size());
    CHECKF(!fx.strip.line_owed_for_test(), "line_owed_ stays clear on second idle pass");

    // (b) Throttled content change followed by frame_due flipping true falls through via owed_due.
    cap.draws.clear();
    tf.ran = 0;
    tf.frame_due = false;
    active_handle = a;
    fx.strip.table_changed(lx::panel::table_facts);
    fx.strip.after_dispatch();
    CHECKF(tf.ran == 0 && cap.draws.empty(),
           "second throttled change holds frame and emits 0 lines");
    CHECKF(fx.strip.line_owed_for_test(), "second throttled change arms line_owed_");

    tf.frame_due = true;
    fx.strip.after_dispatch();
    CHECKF(tf.ran == 1 && tf.frames == 3,
           "frame_due flip falls through via owed_due and runs frame (ran=%u frames=%llu)", tf.ran,
           static_cast<unsigned long long>(tf.frames));
    CHECKF(cap.draws.size() == 1 &&
               cap.draws[0].find("draw entries=2 hidden=0 focused=0 ") != std::string::npos,
           "owed_due fall-through emits 'draw entries=2 hidden=0 focused=0 ' (got %zu)",
           cap.draws.size());
    CHECKF(!fx.strip.line_owed_for_test(), "owed_due frame clears line_owed_");

    fx.strip.after_dispatch();
    CHECKF(cap.draws.size() == 1 && tf.ran == 1,
           "idle pass after owed_due emits nothing and runs nothing");

    // (c) Engine-painted task hover while throttled never arms line_owed_ and emits 0 draw lines.
    cap.draws.clear();
    tf.ran = 0;
    tf.frame_due = false;
    const lx::panel::panel_layout& l = fx.strip.committed();
    CHECKF(l.count == 2, "two task cells laid out");
    const double cy = l.cell_y + l.cell_h * 0.5;
    const double c0x = l.cells[0].x + l.cells[0].w * 0.5;
    const double c1x = l.cells[1].x + l.cells[1].w * 0.5;
    const double gapx = l.cells[0].x + l.cells[0].w + 1.0;

    fx.strip.pointer_motion(c0x, cy);
    fx.strip.after_dispatch();
    fx.strip.pointer_motion(c1x, cy);
    fx.strip.after_dispatch();
    fx.strip.pointer_motion(gapx, cy);
    fx.strip.after_dispatch();
    fx.strip.pointer_leave();
    fx.strip.after_dispatch();
    CHECKF(!fx.strip.line_owed_for_test(), "engine-painted task hover never arms line_owed_");
    CHECKF(cap.draws.empty() && tf.ran == 0,
           "engine-painted task hover emits 0 draw lines (got %zu, ran=%u)", cap.draws.size(),
           tf.ran);

    // Even if the engine paints the hover on the surface's own frame or frame_due flips true,
    // an un-armed strip stays silent.
    ++tf.frames;
    fx.strip.after_dispatch();
    tf.frame_due = true;
    fx.strip.after_dispatch();
    CHECKF(!fx.strip.line_owed_for_test(), "line_owed_ stays clear after engine hover frames");
    CHECKF(cap.draws.empty() && tf.ran == 0,
           "un-armed idle passes after hover emit 0 draw lines (got %zu, ran=%u)", cap.draws.size(),
           tf.ran);

    fx.strip.set_test_frame_state(nullptr);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
