// The panel's window table (:toplevels): the fixed capacity of 256 with its overflow rule,
// the creation order, the wlr and zlm facts, and §2.2's done barrier — the strip draws
// nothing until both managers' initial dumps are whole. Pure: no wire.
#include "lumen_test.hpp"

#include <stdio.h>

#include <string.h>

import std;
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

void* handle(unsigned n) {
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x9000 + n * 8));
}

} // namespace

LUMEN_TEST(toplevels_add_and_order) {
    lx::panel::toplevel_table t;
    CHECKF(!t.synced(), "nothing is synced before any done");
    CHECKF(t.count() == 0, "empty at start");
    CHECKF(t.drain_changes() == 0, "no changes at start");

    // Three handles, in arrival order; the seq decides the listing order.
    void* a = handle(1);
    void* b = handle(2);
    void* c = handle(3);
    CHECKF(t.wlr_add(a) != ~0u, "a took a slot");
    t.wlr_add(b);
    t.wlr_add(c);
    CHECKF(t.count() == 3, "three windows");
    CHECKF(t.drain_changes() & lx::panel::table_list, "list change recorded");
    CHECKF(t.drain_changes() == 0, "drained");
    CHECKF(!t.synced(), "the barrier is still closed");

    // The wlr facts. The initial fill is not a revision (the shell's model is born with
    // its snapshot); a change after it is.
    t.wlr_title(a, "Terminal");
    t.wlr_app_id(a, "foot");
    t.wlr_state(a, lx::panel::wlr_minimized);
    CHECKF(t.by_handle(a) && (t.by_handle(a)->wlr_flags & lx::panel::wlr_minimized) != 0 &&
               (t.by_handle(a)->wlr_flags & lx::panel::wlr_activated) == 0,
           "minimized bit set and distinct from activated");
    t.wlr_state(a, lx::panel::wlr_activated);
    CHECKF(t.by_handle(a) && (t.by_handle(a)->wlr_flags & lx::panel::wlr_activated) != 0 &&
               (t.by_handle(a)->wlr_flags & lx::panel::wlr_minimized) == 0,
           "activated bit is non-zero and replaces minimized");
    t.wlr_output_enter(a, 1);
    CHECKF(t.by_handle(a) && t.by_handle(a)->label_rev == 0, "the initial fill is no revision");
    t.wlr_title(a, "Terminal II");
    CHECKF(t.by_handle(a) && t.by_handle(a)->label_rev == 1, "a change bumps the revision");
    t.wlr_done(a);
    t.wlr_done(b);
    t.wlr_done(c);

    // The zlm facts: creation order, flags, icon, workspace.
    t.zlm_created(c, 1);
    t.zlm_created(a, 2);
    t.zlm_created(b, 3);
    t.zlm_flags(a, lx::panel::tl_demands_attention);
    t.zlm_icon(a, "utilities-terminal");
    void* ws1 = handle(10);
    t.zlm_workspace(a, ws1);
    t.zlm_done();
    CHECKF(t.synced(), "the barrier opened: zlm done and every wlr initial batch done");

    // The order is by seq, not arrival: c (1), a (2), b (3).
    unsigned order[8];
    const unsigned n = t.ordered(order, 8);
    CHECKF(n == 3, "three listed");
    CHECKF(order[0] == t.slot_of(c) && order[1] == t.slot_of(a) && order[2] == t.slot_of(b),
           "creation order by seq");

    // The facts held.
    const lx::panel::toplevel_record* ra = t.by_handle(a);
    CHECKF(ra && std::strcmp(ra->title, "Terminal II") == 0, "title in member storage");
    CHECKF(std::strcmp(ra->app_id, "foot") == 0, "app id in member storage");
    CHECKF(std::strcmp(ra->icon_name, "utilities-terminal") == 0, "icon name in member storage");
    CHECKF(ra->zlm_flags == lx::panel::tl_demands_attention, "flags carried");
    CHECKF(ra->wlr_flags == lx::panel::wlr_activated, "wlr state carried");
    CHECKF(ra->workspace == ws1, "workspace carried");
    CHECKF(ra->outputs == (1u << 1), "output mask carried");
    CHECKF(ra->seq == 2, "seq carried");
}

LUMEN_TEST(toplevels_done_barrier) {
    lx::panel::toplevel_table t;
    void* a = handle(20);
    t.wlr_add(a);
    CHECKF(!t.synced(), "a handle's initial batch is open");
    t.zlm_done();
    // Not yet: the handle's initial batch is still open.
    CHECKF(!t.synced(), "the barrier waits for the wlr batch even after zlm's done");
    t.wlr_done(a);
    CHECKF(t.synced(), "the barrier opens when both are whole");

    // A window born after the barrier lists without closing it again.
    void* b = handle(21);
    t.wlr_add(b);
    t.wlr_done(b);
    t.zlm_created(b, 2);
    t.zlm_done();
    CHECKF(t.synced(), "late windows do not close the barrier");

    // The barrier closes again when the zlm object goes.
    t.zlm_finished();
    CHECKF(!t.synced(), "zlm gone: the barrier closes");
    CHECKF(t.drain_changes() & lx::panel::table_synced, "the re-sync change was recorded");

    // The bind dump's done with zero windows opens the barrier alone (the compositor
    // closes it even with no windows).
    lx::panel::toplevel_table e;
    e.zlm_done();
    CHECKF(e.synced(), "empty session: the barrier opens at the zlm bind dump's done");
}

LUMEN_TEST(toplevels_capacity) {
    lx::panel::toplevel_table t;
    for (unsigned i = 0; i < lx::panel::k_max_toplevels; ++i) {
        const unsigned slot = t.wlr_add(handle(i));
        if (slot == ~0u) {
            CHECKF(false, "slot %u refused before the cap", i);
            break;
        }
        t.wlr_done(handle(i));
        t.zlm_created(handle(i), i + 1);
    }
    CHECKF(t.count() == lx::panel::k_max_toplevels, "the table filled to its cap");
    CHECKF(t.dropped() == 0, "nothing dropped at the cap");
    // The 257th window is dropped, loudly — never silent growth, never a shrink.
    t.zlm_done();
    const unsigned extra = t.wlr_add(handle(lx::panel::k_max_toplevels + 1));
    CHECKF(extra == ~0u, "over-cap bind refused");
    CHECKF(t.dropped() == 1, "the drop was counted");
    CHECKF(t.count() == lx::panel::k_max_toplevels, "the table did not grow");

    // A removal frees its slot for the next window.
    t.wlr_remove(handle(7));
    CHECKF(t.count() == lx::panel::k_max_toplevels - 1, "the removal shrank the table");
    const unsigned slot = t.wlr_add(handle(99'999));
    CHECKF(slot != ~0u && t.dropped() == 1, "the freed slot was reused");
    CHECKF(t.ordered(nullptr, 0) == 0, "(ordered with no array lists nothing)");
}

LUMEN_TEST(toplevels_removal_and_finish) {
    lx::panel::toplevel_table t;
    void* a = handle(30);
    void* b = handle(31);
    t.wlr_add(a);
    t.wlr_add(b);
    t.wlr_done(a);
    t.wlr_done(b);
    t.zlm_created(a, 1);
    t.zlm_created(b, 2);
    t.zlm_done();
    CHECKF(t.synced(), "synced");
    CHECKF(t.drain_changes() != 0, "the setup's changes are pending");
    CHECKF(t.drain_changes() == 0, "drained");
    // The facts change, the change bits say so.
    t.wlr_title(a, "Renamed");
    t.zlm_flags(b, lx::panel::tl_not_responding | lx::panel::tl_modal);
    CHECKF(t.drain_changes() == lx::panel::table_facts, "facts only");

    // b leaves: the arrangement changes, the seqs of the rest keep their order.
    t.wlr_remove(b);
    CHECKF(t.count() == 1, "one window left");
    CHECKF(t.drain_changes() & lx::panel::table_list, "list change recorded");
    unsigned order[4];
    const unsigned n = t.ordered(order, 4);
    CHECKF(n == 1 && t.record(order[0])->seq == 1, "the survivor keeps its seq");

    // The manager's finished empties the table. The barrier stays as it is: the zlm dump
    // it answers is still whole (only zlm going closes it).
    t.wlr_finished();
    CHECKF(t.count() == 0, "empty after finished");
    CHECKF(t.synced(), "the zlm barrier survives the wlr manager's finish");
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
