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

lx::ui::child describe_test_strip(lx::ui::build_context&) {
    return g_test_strip ? g_test_strip->describe_for_test() : nullptr;
}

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

    // Warm-up frames: first build remembers all 7 item reducers; second settles layout.
    CHECKF(root.tick(*list), "initial strip frame succeeds");
    CHECKF(root.tree() != nullptr, "strip root tree built");
    CHECKF(reg.marked() == 7, "all 7 item reducers remembered in registry");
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

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
