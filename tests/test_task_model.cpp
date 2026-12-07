// lumen-shell's pure parts: the task model fed by zlm_policy_bridge_v1 — order, focus,
// titles, icons and parents, workspaces, the per-output listing rule (task_output). The
// strip's layout and diff pins died with the in-shell strip (ADR-014 phase 4); the
// surviving solver's own pins live in the lx.shell.panel tests.
#include "lumen_test.hpp"

import std;
import lx.foundation;
import lx.shell;

namespace {

using lx::shell::task_handle;
using lx::shell::task_model;

// Opaque proxies: the model never dereferences them.
void* proxy(unsigned n) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1000 + n * 16)); }

unsigned g_dropped = 0;
void count_drop(void*, void*) { ++g_dropped; }

/// A model with `n` entries from a completed snapshot, titled "w0", "w1", ….
task_model& snapshot_of(unsigned n) {
    static task_model m;
    m.clear();
    m.begin_snapshot();
    for (unsigned i = 0; i < n; ++i) {
        char title[16];
        std::snprintf(title, sizeof(title), "w%u", i);
        (void)m.snapshot_add(proxy(i), "app", title, 0, {0, 0, 100, 100}, i);
    }
    m.end_snapshot();
    (void)m.take_changes();
    return m;
}

const char* title_at(const task_model& m, unsigned i) {
    task_handle order[lx::shell::k_max_tasks];
    const unsigned n = m.ordered(order, lx::shell::k_max_tasks);
    if (i >= n)
        return "";
    const auto* e = m.get(order[i]);
    return e ? e->title : "";
}

} // namespace

LUMEN_TEST(snapshot_lands_whole_and_replaces_the_previous_one) {
    static task_model m;
    m.begin_snapshot();
    LUMEN_CHECK(m.in_snapshot() && !m.synced());
    (void)m.snapshot_add(proxy(1), "foot", "one", 0, {1, 2, 3, 4}, 0);
    (void)m.snapshot_add(proxy(2), "foot", "two", 1, {5, 6, 7, 8}, 1);
    LUMEN_CHECK(m.in_snapshot()); // a renderer holds off until snapshot_done
    m.end_snapshot();
    LUMEN_CHECK(!m.in_snapshot() && m.synced());
    LUMEN_CHECK(m.count() == 2);
    LUMEN_CHECK(std::strcmp(title_at(m, 0), "one") == 0);
    LUMEN_CHECK(std::strcmp(title_at(m, 1), "two") == 0);
    LUMEN_CHECK(m.take_changes() & lx::shell::task_change_list);

    // A second snapshot (a re-bound bridge) drops every proxy the first one held.
    g_dropped = 0;
    m.begin_snapshot(count_drop, nullptr);
    LUMEN_CHECK(g_dropped == 2 && m.count() == 0);
    (void)m.snapshot_add(proxy(3), "gtk", "three", 0, {}, 0);
    m.end_snapshot();
    LUMEN_CHECK(m.count() == 1 && std::strcmp(title_at(m, 0), "three") == 0);
}

// end_snapshot orders the mru list by stacking, and entries with EQUAL stacking keep
// their insertion order — the stability the sort must preserve (it is a permutation
// sort with a position tiebreak now, not std::stable_sort, whose temp buffer trips
// ASan inside libstdc++'s tempbuf).
LUMEN_TEST(end_snapshot_keeps_insertion_order_for_equal_stacking) {
    static task_model m;
    m.clear();
    m.begin_snapshot();
    const task_handle a = m.snapshot_add(proxy(1), "a", "A", 0, {}, 0);
    const task_handle b = m.snapshot_add(proxy(2), "b", "B", 0, {}, 0);
    const task_handle c = m.snapshot_add(proxy(3), "c", "C", 0, {}, 0);
    (void)a;
    (void)b;
    (void)c;
    m.end_snapshot();
    task_handle mru[lx::shell::k_max_tasks];
    const unsigned n = m.mru(mru, lx::shell::k_max_tasks);
    LUMEN_CHECK(n == 3);
    LUMEN_CHECK(mru[0] == a && mru[1] == b && mru[2] == c);
}

LUMEN_TEST(deltas_during_and_after_the_snapshot_apply_in_order) {
    static task_model m;
    m.clear();
    m.begin_snapshot();
    const task_handle a = m.snapshot_add(proxy(1), "a", "A", 0, {}, 0);
    // A delta inside the batch names an entry the batch introduced.
    LUMEN_CHECK(m.set_state(a, "a", "A2", 0) & lx::shell::task_change_label);
    m.end_snapshot();
    // focus_changed right after snapshot_done (the compositor sends it there).
    m.set_focus(a);
    LUMEN_CHECK(m.focused() == a);
    const task_handle b = m.add(proxy(2));
    LUMEN_CHECK(b && m.count() == 2);
    LUMEN_CHECK(m.set_state(b, "b", "B", 0) != 0);
    LUMEN_CHECK(m.set_geometry(b, {10, 20, 30, 40}));
    LUMEN_CHECK(m.get(b)->geometry.width == 30);
    LUMEN_CHECK(std::strcmp(title_at(m, 0), "A2") == 0);
    LUMEN_CHECK(std::strcmp(title_at(m, 1), "B") == 0);
    // Same state again: no change bits, label revision unchanged.
    const unsigned rev = m.get(b)->label_rev;
    (void)m.take_changes();
    LUMEN_CHECK(m.set_state(b, "b", "B", 0) == 0);
    LUMEN_CHECK(m.get(b)->label_rev == rev && m.take_changes() == 0);
}

LUMEN_TEST(remove_of_an_unknown_or_stale_handle_is_refused) {
    task_model& m = snapshot_of(2);
    LUMEN_CHECK(!m.remove(task_handle{}));
    LUMEN_CHECK(!m.remove(task_handle{999, 1}));
    task_handle order[4];
    (void)m.ordered(order, 4);
    LUMEN_CHECK(m.remove(order[0]));
    LUMEN_CHECK(!m.remove(order[0])); // twice: stale now
    LUMEN_CHECK(m.count() == 1);
}

LUMEN_TEST(order_is_stable_across_remove_and_add) {
    task_model& m = snapshot_of(4); // w0 w1 w2 w3
    task_handle order[8];
    (void)m.ordered(order, 8);
    LUMEN_CHECK(m.remove(order[1])); // w0 w2 w3
    const task_handle n = m.add(proxy(9));
    (void)m.set_state(n, "x", "new", 0); // reuses w1's slot, but goes last
    LUMEN_CHECK(n.index == order[1].index);
    LUMEN_CHECK(std::strcmp(title_at(m, 0), "w0") == 0);
    LUMEN_CHECK(std::strcmp(title_at(m, 1), "w2") == 0);
    LUMEN_CHECK(std::strcmp(title_at(m, 2), "w3") == 0);
    LUMEN_CHECK(std::strcmp(title_at(m, 3), "new") == 0);
}

LUMEN_TEST(generation_rejects_a_handle_whose_slot_was_reused) {
    task_model& m = snapshot_of(1);
    task_handle order[2];
    (void)m.ordered(order, 2);
    const task_handle old = order[0];
    LUMEN_CHECK(m.remove(old));
    const task_handle fresh = m.add(proxy(5));
    LUMEN_CHECK(fresh.index == old.index && fresh.gen != old.gen);
    LUMEN_CHECK(m.get(old) == nullptr);
    LUMEN_CHECK(m.set_state(old, "x", "y", 0) == 0);
    LUMEN_CHECK(!m.set_geometry(old, {}));
    m.set_focus(old);
    LUMEN_CHECK(!m.focused());
    // Proxy lookup finds the new entry, with or without the right hint.
    LUMEN_CHECK(m.find_proxy(fresh.index, proxy(5)) == fresh);
    LUMEN_CHECK(m.find_proxy(200, proxy(5)) == fresh);
    LUMEN_CHECK(!m.find_proxy(fresh.index, proxy(6)));
}

LUMEN_TEST(focus_to_a_removed_handle_is_none) {
    task_model& m = snapshot_of(2);
    task_handle order[2];
    (void)m.ordered(order, 2);
    m.set_focus(order[1]);
    LUMEN_CHECK(m.focused() == order[1]);
    (void)m.take_changes();
    LUMEN_CHECK(m.remove(order[1]));
    LUMEN_CHECK(!m.focused());
    LUMEN_CHECK(m.take_changes() & lx::shell::task_change_focus);
    m.set_focus(order[1]);
    LUMEN_CHECK(!m.focused());
}

LUMEN_TEST(titles_are_cut_at_255_bytes_on_a_code_point_boundary) {
    char longest[600];
    // 254 ASCII bytes, then "é" (2 bytes) would end at byte 256: it must go entirely.
    std::memset(longest, 'a', 254);
    std::memcpy(longest + 254, "\xC3\xA9tail", 6);
    longest[260] = '\0';
    task_model& m = snapshot_of(0);
    const task_handle h = m.add(proxy(1));
    (void)m.set_state(h, "app", longest, 0);
    const char* t = m.get(h)->title;
    LUMEN_CHECK(std::strlen(t) == 254);
    // 253 ASCII + "é" = 255 bytes fits exactly.
    std::memset(longest, 'a', 253);
    std::memcpy(longest + 253, "\xC3\xA9", 3);
    (void)m.set_state(h, "app", longest, 0);
    LUMEN_CHECK(std::strlen(m.get(h)->title) == 255);
    // A 4-byte sequence straddling the limit.
    std::memset(longest, 'b', 253);
    std::memcpy(longest + 253, "\xF0\x9F\x98\x80!", 6);
    (void)m.set_state(h, "app", longest, 0);
    LUMEN_CHECK(std::strlen(m.get(h)->title) == 253);
    char small[4];
    LUMEN_CHECK(lx::shell::copy_utf8(small, sizeof(small), "\xE2\x80\xA6x")); // "…x"
    LUMEN_CHECK(std::strcmp(small, "\xE2\x80\xA6") == 0);
    LUMEN_CHECK(lx::shell::copy_utf8(small, sizeof(small), "\xF0\x9F\x98\x80"));
    LUMEN_CHECK(small[0] == '\0');
    LUMEN_CHECK(!lx::shell::copy_utf8(small, sizeof(small), nullptr) && small[0] == '\0');
}

LUMEN_TEST(full_table_refuses_without_corrupting) {
    static task_model m;
    m.clear();
    for (unsigned i = 0; i < lx::shell::k_max_tasks; ++i)
        LUMEN_CHECK(static_cast<bool>(m.add(proxy(i))));
    LUMEN_CHECK(!m.add(proxy(999)));
    LUMEN_CHECK(m.count() == lx::shell::k_max_tasks);
}


LUMEN_TEST(task_output_is_the_output_with_most_of_the_window) {
    const lx::rect2i outs[2] = {{0, 0, 1000, 800}, {1000, 0, 800, 600}};
    LUMEN_CHECK(lx::shell::task_output({100, 100, 300, 200}, outs, 2) == 0);
    LUMEN_CHECK(lx::shell::task_output({1100, 100, 300, 200}, outs, 2) == 1);
    // Straddling: the larger share wins (700 px on the right, 100 on the left).
    LUMEN_CHECK(lx::shell::task_output({900, 100, 800, 200}, outs, 2) == 1);
    // On no output (moved off, or minimized to nowhere): none.
    LUMEN_CHECK(lx::shell::task_output({5000, 5000, 10, 10}, outs, 2) == -1);
    LUMEN_CHECK(lx::shell::task_output({0, 0, 10, 10}, nullptr, 0) == -1);
}

namespace {
struct on_output {
    lx::rect2i outs[2];
    int mine;
};
bool keep_on_output(const lx::shell::task_entry& e, void* user) {
    const auto* o = static_cast<const on_output*>(user);
    return lx::shell::task_output(e.geometry, o->outs, 2) == o->mine;
}
} // namespace


// ── zlm v6: icons, parents, modal dialogs; the icon resampler ──

LUMEN_TEST(icon_and_parent_change_bits_and_revisions) {
    task_model& m = snapshot_of(2);
    task_handle h[2];
    (void)m.ordered(h, 2);
    const unsigned rev0 = m.get(h[0])->icon_rev;
    LUMEN_CHECK(m.set_icon(h[0], "foot"));
    LUMEN_CHECK(std::strcmp(m.get(h[0])->icon_name, "foot") == 0 && m.get(h[0])->icon_rev == rev0 + 1);
    // The same name again is still a new revision: the pixels may have changed with it.
    LUMEN_CHECK(m.set_icon(h[0], "foot") && m.get(h[0])->icon_rev == rev0 + 2);
    LUMEN_CHECK((m.take_changes() & lx::shell::task_change_icon) != 0);
    LUMEN_CHECK(m.set_parent(h[1], h[0]) && m.get(h[1])->parent == h[0]);
    LUMEN_CHECK((m.take_changes() & lx::shell::task_change_parent) != 0);
    // A stale parent handle means none.
    LUMEN_CHECK(m.set_parent(h[1], task_handle{h[0].index, h[0].gen + 100}) && !m.get(h[1])->parent);
    LUMEN_CHECK(!m.set_icon(task_handle{}, "x"));
}

LUMEN_TEST(modal_child_is_hidden_from_the_panel) {
    task_model& m = snapshot_of(3);
    task_handle h[3];
    (void)m.ordered(h, 3);
    (void)m.set_parent(h[2], h[0]);
    (void)m.set_state(h[2], "app", "w2", lx::shell::k_task_state_modal);
    LUMEN_CHECK(lx::shell::task_is_modal_child(m, *m.get(h[2])));
    // A modal state without a listed parent (its parent gone) is shown.
    (void)m.remove(h[0]);
    LUMEN_CHECK(!lx::shell::task_is_modal_child(m, *m.get(h[2])));
}

LUMEN_TEST(resample_icon_down_and_up) {
    // 4x4 → 2x2: each output pixel averages a 2x2 block.
    std::uint32_t src[16];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            src[y * 4 + x] = (x < 2 && y < 2) ? 0xFFFFFFFFu : 0x00000000u;
    src[1] = 0x00000000u; // the top-left block is 3/4 white
    std::uint32_t dst[4];
    lx::shell::resample_icon(src, 4, dst, 2);
    LUMEN_CHECK((dst[0] >> 24) == 191 && (dst[0] & 0xFF) == 191 && dst[1] == 0 && dst[3] == 0);
    // 2x2 → 4x4 bilinear keeps the corners.
    std::uint32_t small[4] = {0xFF000000u, 0xFF0000FFu, 0xFF000000u, 0xFF0000FFu};
    std::uint32_t big[16];
    lx::shell::resample_icon(small, 2, big, 4);
    LUMEN_CHECK(big[0] == 0xFF000000u && big[3] == 0xFF0000FFu && (big[1] & 0xFF) > 0 &&
                (big[1] & 0xFF) < 0xFF);
    // Same size: a copy.
    std::uint32_t same[4];
    lx::shell::resample_icon(small, 2, same, 2);
    LUMEN_CHECK(std::memcmp(same, small, sizeof(small)) == 0);
}

// ── Workspaces (zlm v7 toplevel_workspace + ext-workspace; design-session-and-wm W.7) ──

LUMEN_TEST(workspace_membership_and_the_current_workspace_filter) {
    task_model& m = snapshot_of(4);
    task_handle order[8];
    (void)m.ordered(order, 8);
    (void)m.take_changes();
    void* const ws1 = proxy(100);
    void* const ws2 = proxy(101);
    LUMEN_CHECK(m.set_workspace(order[0], ws1) && m.set_workspace(order[1], ws2));
    LUMEN_CHECK(m.take_changes() & lx::shell::task_change_workspace);
    // Unchanged: no change bit.
    (void)m.set_workspace(order[0], ws1);
    LUMEN_CHECK(!(m.take_changes() & lx::shell::task_change_workspace));
    // w2: sticky (no workspace); w3: never told (a compositor before v7).
    (void)m.set_flags(order[2], lx::shell::task_flag_sticky);
    (void)m.set_workspace(order[2], nullptr);
    // The panel lists windows of the active workspace (ws1 here), sticky and unknown ones.
    const auto active = [](const void* ws, void*) { return ws == proxy(100); };
    const auto listed = [&](unsigned i) {
        return lx::shell::task_on_shown_workspace(*m.get(order[i]), active, nullptr);
    };
    LUMEN_CHECK(listed(0) && !listed(1) && listed(2) && listed(3));
    // ws2's handle is removed: nobody names it; its window counts as unknown (listed) until
    // the compositor names its new workspace.
    m.forget_workspace(ws2);
    LUMEN_CHECK(!m.get(order[1])->workspace && !m.get(order[1])->workspace_known && listed(1));
    LUMEN_CHECK(m.take_changes() & lx::shell::task_change_workspace);
}


int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
