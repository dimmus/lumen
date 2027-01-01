// ADR-013 Phase B's gate: the settings surface renders every schema key, the search
// reaches each of them, the rail switches panes, and the value controls edit the session's
// snapshot. The catalog totality is the mechanical half of §5.5's section→pane matrix.
#include "lumen_test.hpp"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef LUMEN_HAS_VARLINK
#include <systemd/sd-json.h>
#endif

import std;
import lx.foundation;
import lx.a11y;
import lx.config;
import lx.runtime;
import lx.scene;
import lx.text;
import lx.trace;
import lx.ui;
import lumen.settings_ui;

#include <fcntl.h>
#include <unistd.h>

namespace {

using namespace lx::ui;

struct harness {
    lx::runtime::memory_arena arena{512 * 1024};
    ui_root root{arena};
    std::unique_ptr<lx::scene::draw_list> list = std::make_unique<lx::scene::draw_list>();

    harness() {
        ui_damage().clear();
        root.set_describer(&settings::describe);
        // Tall enough for the Appearance pane's full content: since the [panel] item
        // switches (ADR-014 4.2) the pane scrolls in a 680 px window (it grew past 1100
        // px), and the tests' find + centre clicks reach only what the window shows.
        // Residual coverage gap: at this height nothing clips, so the page's scroll
        // interaction — the scroll_area the real app lays out at 680 px
        // (executables/lumen-settings/settings_ui.cppm) — stays unexercised by these
        // tests; before the item switches the content fit in 680 px, so it was never
        // exercised either.
        root.set_bounds({0, 0, 960, 2000});
        LUMEN_CHECK(root.tick(*list));
    }
    bool tick() { return root.tick(*list); }
};

[[nodiscard]] ui_node* find(ui_node* n, lx::a11y::role role, const char* name) {
    if (!n)
        return nullptr;
    const lx::a11y::node a = n->accessibility_node();
    if (a.role_ == role && (!name || (a.name && std::strcmp(a.name, name) == 0)))
        return n;
    for (unsigned i = 0; i < n->child_count(); ++i)
        if (ui_node* hit = find(n->child_at(i), role, name))
            return hit;
    return nullptr;
}

[[nodiscard]] ui_node* find_key(ui_node* n, element_key key) {
    if (!n)
        return nullptr;
    if (n->key() == key)
        return n;
    for (unsigned i = 0; i < n->child_count(); ++i)
        if (ui_node* hit = find_key(n->child_at(i), key))
            return hit;
    return nullptr;
}

[[maybe_unused]] [[nodiscard]] control_node& ctl(ui_node* n) {
    LUMEN_CHECK(n && n->type() == control_node::static_type());
    return *static_cast<control_node*>(n);
}

[[nodiscard]] lx::point2i centre(const ui_node& n) {
    const lx::rect2i b = n.bounds();
    return {b.x + b.width / 2, b.y + b.height / 2};
}

[[nodiscard]] std::string lower(std::string_view s) {
    std::string out{s};
    for (char& c : out)
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    return out;
}

/// A button of that name inside the page column: the rail's pane entries are buttons
/// too, and its "Appearance" entry shares its name with the [ui] Appearance dropdown.
[[nodiscard]] ui_node* page_button(ui_node* root, const char* name) {
    return find(find_key(root, settings::k_page_key), lx::a11y::role::button, name);
}

/// window.close's index into `actions()`: an action a key can be given.
[[nodiscard]] unsigned close_action() {
    const auto all = lx::config::actions();
    for (unsigned i = 0; i < all.size(); ++i)
        if (std::strcmp(all[i].name, "window.close") == 0)
            return i;
    return settings::session::k_no_row;
}

/// The first row of the Appearance pane of that value kind, `k_no_row` when there is none.
[[nodiscard]] unsigned appearance_row(lx::config::value_kind kind) {
    const std::vector<settings::row_ref>& rows = settings::catalog();
    for (unsigned i = 0; i < rows.size(); ++i)
        if (rows[i].owner == settings::pane_id::appearance && rows[i].desc &&
            rows[i].desc->kind == kind)
            return i;
    return settings::session::k_no_row;
}

void click(harness& h, ui_node* n) {
    LUMEN_CHECK(n);
    if (!n)
        return;
    LUMEN_CHECK(h.root.pointer_move(centre(*n)));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
}

void press_escape(harness& h) {
    key_event esc{};
    esc.key = key::escape;
    esc.keycode = 1;
    esc.pressed = true;
    (void)h.root.key(esc);
    esc.pressed = false;
    (void)h.root.key(esc);
}

struct reset_about_session {
    ~reset_about_session() {
        settings::set_active_session(nullptr);
        settings::set_about_open(false);
    }
};

[[nodiscard]] bool banner_shown(harness& h) {
    (void)h.tick();
    return find_key(h.root.tree(), settings::k_banner_key) != nullptr;
}

} // namespace

LUMEN_TEST(settings_catalog_covers_every_schema_key_and_the_search_reaches_it) {
    const std::vector<settings::row_ref>& rows = settings::catalog();
    LUMEN_CHECK(rows.size() > 60); // the schema's ~70 keys are in

    // Totality over the non-pointer schema: every descriptor appears exactly once.
    for (const lx::config::key_desc& d : lx::config::schema_keys()) {
        unsigned hits = 0;
        for (const settings::row_ref& r : rows) {
            if (r.desc != &d)
                continue;
            ++hits;
            LUMEN_CHECK(r.label && r.label[0]);
            LUMEN_CHECK(r.group && r.group[0]);
            // The search text carries the section, the key and the label; the key alone
            // (lower case) is a subsequence of it.
            LUMEN_CHECK(settings::row_matches(r, lower(d.key)));
        }
        if (hits != 1)
            std::printf("      %s.%s: %u rows\n", d.section, d.key, hits);
        LUMEN_CHECK(hits == 1);
    }
    // The pointer sections: every accepted key appears once per class that takes it.
    for (const lx::config::pointer_key_desc& p : lx::config::pointer_keys()) {
        unsigned hits = 0;
        for (const settings::row_ref& r : rows) {
            if (r.pdesc != &p)
                continue;
            ++hits;
            LUMEN_CHECK(settings::row_matches(r, lower(p.key)));
        }
        if (hits != 1) // exactly one class shows every key except the masked ones
            LUMEN_CHECK(hits > 0);
    }
    // Every owner pane is one of the eight.
    for (const settings::row_ref& r : rows)
        LUMEN_CHECK(static_cast<unsigned>(r.owner) < settings::k_pane_count);

    // Every string key edits its own buffer: a slot each, none shared (a schema past the
    // session's cap gets k_no_row — read-only — not another row's buffer).
    unsigned slot_mask = 0;
    for (unsigned i = 0; i < rows.size(); ++i) {
        if (!rows[i].desc || rows[i].desc->kind != lx::config::value_kind::string)
            continue;
        const unsigned slot = settings::string_slot(i);
        if (slot == settings::session::k_no_row || slot >= settings::session::k_max_string_rows)
            continue;
        const unsigned bit = 1u << slot;
        if (slot_mask & bit)
            std::printf("      row %u reuses slot %u\n", i, slot);
        LUMEN_CHECK(!(slot_mask & bit));
        slot_mask |= bit;
    }
    LUMEN_CHECK(slot_mask != 0); // the schema's string keys all have buffers
}

LUMEN_TEST(settings_window_renders_rail_panes_and_switches_between_them) {
    settings::session s{};
    settings::set_active_session(&s);
    harness h{};
    h.root.set_describer(&settings::describe);
    ui_node* root = h.root.tree();
    LUMEN_CHECK(root);

    // The sidebar: a button per pane, the current pane's category the expanded one (Zed's
    // list highlights only the focused group leaf — never the category).
    for (unsigned i = 0; i < settings::k_pane_count; ++i) {
        ui_node* b = find(root, lx::a11y::role::button,
                          std::string(settings::k_pane_names[i]).c_str());
        LUMEN_CHECK(b);
        const bool expanded = (b->accessibility_node().state &
                               static_cast<unsigned>(lx::a11y::state_flag::expanded)) != 0u;
        LUMEN_CHECK(expanded == (i == 0));
    }
    // The search field and the content exist; the content carries rows (Appearance's).
    LUMEN_CHECK(find_key(root, settings::k_search_key));
    LUMEN_CHECK(find_key(root, settings::k_content_key));
    const unsigned rows_before = [&] {
        unsigned n = 0;
        for (const settings::row_ref& r : settings::catalog())
            if (r.owner == s.current())
                ++n;
        return n;
    }();
    LUMEN_CHECK(rows_before > 0);

    // Switch to the Input pane through the rail button (a click activates it).
    ui_node* input_btn = find(root, lx::a11y::role::button, "Input");
    LUMEN_CHECK(input_btn);
    LUMEN_CHECK(h.root.pointer_move(centre(*input_btn)));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
    LUMEN_CHECK(s.current() == settings::pane_id::input);
    LUMEN_CHECK(h.tick());
    // The touchpad rows now render (their value controls carry the section's keys).
    unsigned input_rows = 0;
    for (unsigned i = 0; i < settings::catalog().size(); ++i) {
        const settings::row_ref& r = settings::catalog()[i];
        if (r.owner != settings::pane_id::input)
            continue;
        ++input_rows;
        LUMEN_CHECK(find_key(root, settings::k_row_control_base + i) != nullptr);
    }
    LUMEN_CHECK(input_rows > 6); // the keyboard's eight, at least
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_about_is_read_only_searchable_and_keeps_session_separate) {
    using enum settings::pane_id;
    using enum lx::a11y::role;
    settings::session s{};
    reset_about_session reset;
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    const auto page = [&] { return find_key(h.root.tree(), settings::k_page_key); };
    const auto nav = [&](settings::pane_id p) {
        return find_key(h.root.tree(), settings::k_nav_key_base + static_cast<unsigned>(p));
    };
    LUMEN_CHECK(nav(session) && nav(about));
    LUMEN_CHECK(nav(session)->bounds().y < nav(about)->bounds().y);
    click(h, nav(about));
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(s.about_visible());
    LUMEN_CHECK(find(page(), heading, "About"));
    LUMEN_CHECK(!find(page(), button, nullptr));
    LUMEN_CHECK(!find(page(), text_field, nullptr));

    s.repaint(); // An existing warning must not appear on the read-only page.
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(!find_key(page(), settings::k_banner_key));
    click(h, nav(session));
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(!s.about_visible());
    LUMEN_CHECK(page_button(h.root.tree(), "Edit in config.toml"));
    LUMEN_CHECK(find_key(page(), settings::k_banner_key));
    LUMEN_CHECK(!find(page(), heading, "About"));

    LUMEN_CHECK(s.query_buffer().assign("About"));
    s.refresh();
    LUMEN_CHECK(h.tick());
    click(h, page_button(h.root.tree(), "About"));
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(s.query().empty() && s.about_visible());
    LUMEN_CHECK(find(page(), heading, "About"));
    LUMEN_CHECK(!page_button(h.root.tree(), "Edit in config.toml"));
    LUMEN_CHECK(s.state() == settings::session::save_state::memory_only);
}

LUMEN_TEST(settings_about_owns_live_values_and_distinguishes_unknown_stale_and_empty) {
    using enum lx::a11y::role;
    using enum settings::about_state;
    settings::session s{};
    reset_about_session reset;
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    const auto value = [&](lx::a11y::role role, const char* label) -> std::string_view {
        auto* node = find(find_key(h.root.tree(), settings::k_page_key), role, label);
        LUMEN_CHECK(node);
        return node->accessibility_node().value;
    };
    settings::about_snapshot a{};
    a.system.os = "Lumen test distribution with a long owned name";
    s.set_about(a);
    LUMEN_CHECK(!h.tick()); // A background About snapshot doesn't repaint another pane.
    a.system.os.assign(256, 'x');
    s.open_about();
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(value(list_item, "Operating system") ==
                "Lumen test distribution with a long owned name");
    LUMEN_CHECK(value(status_bar, "Compositor status") == "Loading compositor information…");

    a.state = live;
    a.config_generation = 0;
    a.panel_enabled = false;
    a.outputs = std::vector<settings::about_output>{{.name = "eDP-1", .vrr_capable = false}};
    s.set_about(a);
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(value(list_item, "Config generation") == "0");
    LUMEN_CHECK(value(list_item, "Panel") == "Disabled");
    LUMEN_CHECK(value(list_item, "Animations") == "Unknown");
    LUMEN_CHECK(value(list_item, "VRR capable") == "No");
    LUMEN_CHECK(value(list_item, "Adaptive sync") == "Unknown");
    s.set_about(a);
    LUMEN_CHECK(!h.tick()); // An identical visible snapshot doesn't schedule another frame.

    // Searching covers About without changing the selected pane. Clearing the query
    // reopens it, showing cached data as stale until the worker delivers a new snapshot.
    LUMEN_CHECK(s.query_buffer().assign("system info"));
    s.refresh();
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(!s.about_visible() && s.current() == settings::pane_id::about);
    LUMEN_CHECK(page_button(h.root.tree(), "About"));
    LUMEN_CHECK(s.query_buffer().assign(""));
    s.refresh();
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(s.about_visible());
    LUMEN_CHECK(value(status_bar, "Compositor status") ==
                "Showing last known compositor information.");
    LUMEN_CHECK(value(list_item, "VRR capable") == "No");

    a.state = partial;
    a.outputs = std::vector<settings::about_output>{};
    s.set_about(a);
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(value(status_bar, "Outputs") == "No active outputs.");
    LUMEN_CHECK(value(status_bar, "Compositor status") ==
                "Some compositor information is unavailable.");
    a.state = unavailable;
    a.outputs.reset();
    s.set_about(a);
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(value(status_bar, "Outputs") == "Output information is unavailable.");
    LUMEN_CHECK(value(status_bar, "Compositor status") == "Compositor information is unavailable.");
}

LUMEN_TEST(settings_about_aligns_wraps_and_scrolls_at_minimum_size) {
    using enum lx::a11y::role;
    lx::text::face_cache faces{};
    lx::text::shape_cache shapes{};
    lx::text::itemizer items{};
    struct restore_resources {
        ui_resources previous = active_ui_resources();
        ~restore_resources() { set_ui_resources(previous); }
    } resources;
    ui_resources text_resources{};
    text_resources.text.engine = {&faces, &shapes, &items};
    set_ui_resources(text_resources);

    settings::session s{};
    reset_about_session reset;
    s.open_about();
    settings::about_snapshot a{};
    a.system.cpu = std::string(120, 'W'); // One long word must still wrap inside the cell.
    a.outputs = std::vector<settings::about_output>{{.name = "eDP-1", .mode = "3200 × 1800"}};
    s.set_about(a);
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    h.root.set_bounds({0, 0, 780, 520});
    LUMEN_CHECK(h.tick());
    ui_node* page = find_key(h.root.tree(), settings::k_page_key);
    ui_node* scroll = find(page, scroll_area, nullptr);
    LUMEN_CHECK(scroll && scroll->as_scroll_target());
    auto* target = scroll->as_scroll_target();
    LUMEN_CHECK(target->scroll_metrics_along(1).content > target->scroll_metrics_along(1).viewport);
    ui_node* cpu = find(page, list_item, "Processor");
    ui_node* version = find(page, list_item, "Lumen version");
    ui_node* mode = find(page, list_item, "Mode");
    LUMEN_CHECK(cpu && version && mode);
    const lx::rect2i column = cpu->child_at(1)->bounds();
    LUMEN_CHECK(column.x == version->child_at(1)->bounds().x);
    LUMEN_CHECK(column.x == mode->child_at(1)->bounds().x);
    LUMEN_CHECK(column.x + column.width <= page->bounds().x + page->bounds().width);
    auto* text = cpu->child_at(1)->child_at(0);
    LUMEN_CHECK(text->type() == text_block_node::static_type());
    const auto& layout = static_cast<const text_block_node*>(text)->layout();
    if (layout.has_faces()) { // A build without font shaping reports estimates only.
        LUMEN_CHECK(layout.lines().size() > 1);
        LUMEN_CHECK(column.height > version->child_at(1)->bounds().height);
    }

    click(h, find_key(h.root.tree(),
                      settings::k_nav_key_base + static_cast<unsigned>(settings::pane_id::about)));
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(h.root.key({.key = key::tab, .pressed = true}));
    ui_node* focus = find(page, group, "About information");
    LUMEN_CHECK(focus && h.root.focus().focused() == focus);
    LUMEN_CHECK(h.root.key({.key = key::page_down, .pressed = true}));
    LUMEN_CHECK(target->scroll_metrics_along(1).offset > 0.f);
    LUMEN_CHECK(h.root.key({.key = key::end, .pressed = true}));
    const scroll_metrics end = target->scroll_metrics_along(1);
    LUMEN_CHECK(end.offset == end.content - end.viewport);
    LUMEN_CHECK(h.root.key({.key = key::home, .pressed = true}));
    LUMEN_CHECK(target->scroll_metrics_along(1).offset == 0.f);
    (void)h.root.pointer_move(centre(*scroll));
    LUMEN_CHECK(h.root.pointer_axis(0.f, 40.f));
    LUMEN_CHECK(target->scroll_metrics_along(1).offset > 0.f);
}

LUMEN_TEST(settings_about_worker_provides_local_information_without_a_control_socket) {
    std::mutex mutex;
    std::condition_variable delivered;
    std::optional<settings::about_snapshot> snapshot;
    struct stop_worker {
        ~stop_worker() {
            settings::set_about_open(false);
            settings::stop_ipc();
        }
    } stop;
    settings::set_about_open(false);
    settings::start_ipc(
        "", [](const settings::health_snapshot&) {},
        [&](const settings::about_snapshot& a) {
            std::lock_guard lock{mutex};
            snapshot = a;
            delivered.notify_one();
        });
    settings::set_about_open(true);
    std::unique_lock lock{mutex};
    LUMEN_CHECK(
        delivered.wait_for(lock, std::chrono::seconds(5), [&] { return snapshot.has_value(); }));
    LUMEN_CHECK(snapshot->state == settings::about_state::unavailable);
    LUMEN_CHECK(!snapshot->system.kernel.empty() && !snapshot->system.architecture.empty());
    LUMEN_CHECK(snapshot->version.empty() && !snapshot->outputs);
}

LUMEN_TEST(settings_value_controls_edit_the_session_snapshot) {
    settings::session s{};
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    ui_node* root = h.root.tree();

    // Every control of the current pane exists and is the kind its value kind implies.
    const auto& rows = settings::catalog();
    for (unsigned i = 0; i < rows.size(); ++i) {
        const settings::row_ref& r = rows[i];
        if (r.owner != s.current())
            continue;
        ui_node* c = find_key(root, settings::k_row_control_base + i);
        LUMEN_CHECK(c);
        const lx::config::value_kind kind = r.desc ? r.desc->kind : r.pdesc->kind;
        switch (kind) {
        case lx::config::value_kind::boolean:
            LUMEN_CHECK(find(root, lx::a11y::role::switch_control, r.label) != nullptr);
            break;
        case lx::config::value_kind::enumeration:
            LUMEN_CHECK(r.desc->name_count > 0);
            break;
        default:
            break;
        }
    }

    // A boolean edit: find a switch in the tree, click it, the snapshot flips.
    bool flipped = false;
    for (unsigned i = 0; i < rows.size() && !flipped; ++i) {
        const settings::row_ref& r = rows[i];
        if (r.owner != settings::pane_id::appearance && r.owner != settings::pane_id::idle)
            continue;
        if (!r.desc || r.desc->kind != lx::config::value_kind::boolean)
            continue;
        ui_node* sw = find(root, lx::a11y::role::switch_control, r.label);
        if (!sw)
            continue;
        void* f = r.desc->field(s.config());
        const bool before = *static_cast<bool*>(f);
        LUMEN_CHECK(h.root.pointer_move(centre(*sw)));
        LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
        LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
        const bool after = *static_cast<bool*>(f);
        LUMEN_CHECK(after != before);
        // No writable user layer in a test environment: the edit stays in memory.
        LUMEN_CHECK(s.state() == settings::session::save_state::memory_only);
        flipped = true;
    }
    LUMEN_CHECK(flipped);
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_banner_is_raised_only_by_an_edit_that_did_not_reach_the_file) {
    // The banner's gate is the save state alone (`files_header`), and `repaint()` used
    // to turn `untouched` into `memory_only` for every caller of it — opening a
    // dropdown, switching panes, and the keymap that arrives at a fresh launch (main's
    // shortcut_input::on_keymap calls stop_binding_capture). On the seat (2026-11-24,
    // evidence/2026-11-24-settings-no-writable-banner/) the pre-fix build showed
    // "There is no writable config.toml" from +2 s after a launch with no input at all,
    // over a user file that was writable, until the first write succeeded.
    char dir[] = "/tmp/lumen-settings-banner-XXXXXX";
    LUMEN_CHECK(::mkdtemp(dir) != nullptr);
    const std::string file = std::string(dir) + "/config.toml";
    {
        std::ofstream out{file};
        out << "[focus]\nmode = \"click\"\n";
    }

    // Every caller of `repaint()` that is not an edit's failure tail, each one from
    // `untouched` over a writable user layer: none of them is an edit. A caller that
    // raises the banner is named and counted, so one run names them all.
    constexpr auto untouched = settings::session::save_state::untouched;
    unsigned decided = 0;
    unsigned raised = 0;
    const auto decide = [&](const char* what, void (*call)(settings::session&)) {
        settings::session s{};
        s.force_user_file(file.c_str());
        settings::set_active_session(&s);
        harness h{};
        s.root = &h.root;
        try {
            const bool before = !banner_shown(h);
            call(s);
            const bool banner = banner_shown(h);
            LUMEN_CHECK(before);
            LUMEN_CHECK(!banner);
            LUMEN_CHECK(s.state() == untouched);
        } catch (const lumen_test::assertion_error&) {
            ++raised;
            std::printf("      %s: banner=%d state=%d (wanted untouched, banner down)\n", what,
                        find_key(h.root.tree(), settings::k_banner_key) != nullptr,
                        static_cast<int>(s.state()));
        }
        ++decided;
        settings::set_active_session(nullptr);
    };
    decide("set_open_menu(row)", [](settings::session& s) { s.set_open_menu(3); });
    decide("set_open_menu(none)",
           [](settings::session& s) { s.set_open_menu(settings::session::k_no_row); });
    decide("set_current(another pane)",
           [](settings::session& s) { s.set_current(settings::pane_id::input); });
    decide("set_current(the same pane)", [](settings::session& s) { s.set_current(s.current()); });
    decide("toggle_expanded",
           [](settings::session& s) { s.toggle_expanded(settings::pane_id::displays); });
    decide("open_group",
           [](settings::session& s) { s.open_group(settings::pane_id::appearance, "Cursor"); });
    // With no capture in progress: what the keymap handler calls at every launch.
    decide("stop_binding_capture(idle)", [](settings::session& s) { s.stop_binding_capture(); });
    decide("begin_edit_action", [](settings::session& s) { s.begin_edit_action(close_action()); });
    decide("begin_binding_capture", [](settings::session& s) {
        s.begin_edit_action(close_action());
        s.begin_binding_capture();
    });
    decide("stop_binding_capture(recording)", [](settings::session& s) {
        s.begin_edit_action(close_action());
        s.begin_binding_capture();
        s.stop_binding_capture();
    });
    decide("cancel_edit_action", [](settings::session& s) {
        s.begin_edit_action(close_action());
        s.cancel_edit_action();
    });
    decide("capture_binding_key(a key)", [](settings::session& s) {
        s.begin_edit_action(close_action());
        s.begin_binding_capture();
        (void)s.capture_binding_key('y', lx::config::mod_super, true);
        s.stop_binding_capture();
    });
    decide("capture_binding_key(Backspace)", [](settings::session& s) {
        s.begin_edit_action(close_action());
        s.begin_binding_capture();
        (void)s.capture_binding_key(lx::config::keysym::backspace, 0, true);
        s.stop_binding_capture();
    });
    LUMEN_CHECK(decided == 13);
    if (raised)
        std::printf("      %u of the %u non-edit callers raised the banner\n", raised, decided);
    LUMEN_CHECK(raised == 0);
    LUMEN_CHECK(close_action() != settings::session::k_no_row);

    // The seat procedure's (b), (c), (d) through the real controls.
    {
        settings::session s{};
        s.force_user_file(file.c_str());
        settings::set_active_session(&s);
        harness h{};
        s.root = &h.root;
        const unsigned row = appearance_row(lx::config::value_kind::enumeration);
        LUMEN_CHECK(row != settings::session::k_no_row);
        const settings::row_ref& r = settings::catalog()[row];
        // (b) the dropdown's trigger opens it; nothing is edited.
        click(h, page_button(h.root.tree(), r.label));
        LUMEN_CHECK(s.open_menu() == row);
        LUMEN_CHECK(!banner_shown(h));
        LUMEN_CHECK(s.state() == untouched);
        // (c) Escape dismisses it.
        press_escape(h);
        LUMEN_CHECK(s.open_menu() == settings::session::k_no_row);
        LUMEN_CHECK(!banner_shown(h));
        LUMEN_CHECK(s.state() == untouched);
        // (d) a rail entry switches the pane.
        click(h, find(h.root.tree(), lx::a11y::role::button, "Input"));
        LUMEN_CHECK(s.current() == settings::pane_id::input);
        LUMEN_CHECK(!banner_shown(h));
        LUMEN_CHECK(s.state() == untouched);
        settings::set_active_session(nullptr);
    }

    // What the banner is for stays — the seat procedure's (f) and (g), with the app's
    // own session (the located layers): an edit that cannot reach the file raises the
    // banner and stays in the session, as the banner says; the next edit that reaches
    // the file clears it. Its directory is made read-only for it (under root that stops
    // nothing: these checks would then fail, not pass).
    {
        char rdir[] = "/tmp/lumen-settings-unwritable-XXXXXX";
        LUMEN_CHECK(::mkdtemp(rdir) != nullptr);
        const std::string rfile = std::string(rdir) + "/config.toml";
        const std::string original = "[focus]\nmode = \"click\"\n";
        {
            std::ofstream out{rfile};
            out << original;
        }
        LUMEN_CHECK(::setenv("LUMEN_CONFIG", rfile.c_str(), 1) == 0);
        LUMEN_CHECK(::chmod(rdir, 0500) == 0);
        settings::session s{true};
        settings::set_active_session(&s);
        harness h{};
        s.root = &h.root;
        const unsigned row = appearance_row(lx::config::value_kind::boolean);
        LUMEN_CHECK(row != settings::session::k_no_row);
        const settings::row_ref& r = settings::catalog()[row];
        void* f = r.desc->field(s.config());
        const bool value = *static_cast<bool*>(f);
        const auto switch_is_on = [&] {
            ui_node* sw = find(h.root.tree(), lx::a11y::role::switch_control, r.label);
            return sw && (sw->accessibility_node().state &
                          static_cast<unsigned>(lx::a11y::state_flag::checked));
        };
        const auto file_text = [&] {
            std::ifstream in{rfile};
            std::stringstream contents;
            contents << in.rdbuf();
            return contents.str();
        };
        LUMEN_CHECK(switch_is_on() == value);
        // (f) the edit cannot be written: it stays in the session, and the banner says so
        // while the header still names the file.
        click(h, find(h.root.tree(), lx::a11y::role::switch_control, r.label));
        LUMEN_CHECK(*static_cast<bool*>(f) == !value);
        LUMEN_CHECK(s.state() == settings::session::save_state::memory_only);
        LUMEN_CHECK(!s.config_path().empty());
        LUMEN_CHECK(banner_shown(h));
        LUMEN_CHECK(switch_is_on() == !value);
        LUMEN_CHECK(file_text() == original);
        // (g) writable again: the edit is written and the banner goes.
        LUMEN_CHECK(::chmod(rdir, 0700) == 0);
        s.set_bool(row, value);
        LUMEN_CHECK(s.state() == settings::session::save_state::written);
        LUMEN_CHECK(!banner_shown(h));
        LUMEN_CHECK(file_text() != original);
        // (f') the write-then-fail case: one write has succeeded (`written` just above),
        // the directory is read-only again — the next edit that cannot reach the file
        // applies to the session and raises the banner from `written` too, not only
        // from `untouched`.
        const std::string written_text = file_text();
        LUMEN_CHECK(::chmod(rdir, 0500) == 0);
        s.set_bool(row, !value);
        LUMEN_CHECK(*static_cast<bool*>(f) == !value);
        LUMEN_CHECK(s.state() == settings::session::save_state::memory_only);
        LUMEN_CHECK(banner_shown(h));
        LUMEN_CHECK(switch_is_on() == !value);
        LUMEN_CHECK(file_text() == written_text);
        // (g') writable again: the same edit writes and the banner goes.
        LUMEN_CHECK(::chmod(rdir, 0700) == 0);
        s.set_bool(row, !value);
        LUMEN_CHECK(*static_cast<bool*>(f) == !value);
        LUMEN_CHECK(s.state() == settings::session::save_state::written);
        LUMEN_CHECK(!banner_shown(h));
        LUMEN_CHECK(file_text() != written_text);
        ::unsetenv("LUMEN_CONFIG");
        std::filesystem::remove_all(rdir);
    }

    std::filesystem::remove_all(dir);
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_search_filters_rows_across_panes) {
    settings::session s{};
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    ui_node* root = h.root.tree();

    // Type into the search buffer: the pane's rows collapse to the matches, labelled by
    // their pane.
    LUMEN_CHECK(s.query_buffer().assign("tap"));
    s.refresh();
    LUMEN_CHECK(h.tick());
    unsigned visible = 0;
    for (unsigned i = 0; i < settings::catalog().size(); ++i) {
        const settings::row_ref& r = settings::catalog()[i];
        const bool should = settings::row_matches(r, "tap");
        if (find_key(root, settings::k_row_control_base + i))
            ++visible;
        LUMEN_CHECK(should || find_key(root, settings::k_row_control_base + i) == nullptr);
    }
    LUMEN_CHECK(visible > 0); // subsequence rules: the touchpad's rows plus any t-a-p text
    // Nothing matches a query no row's search text carries.
    LUMEN_CHECK(s.query_buffer().assign("zzqq"));
    s.refresh();
    LUMEN_CHECK(h.tick());
    unsigned none = 0;
    for (unsigned i = 0; i < settings::catalog().size(); ++i)
        if (find_key(root, settings::k_row_control_base + i))
            ++none;
    LUMEN_CHECK(none == 0);

    // Zed's clear button is there only while there is a query, and clears it.
    ui_node* clear = find(root, lx::a11y::role::button, "Clear");
    LUMEN_CHECK(clear);
    LUMEN_CHECK(h.root.pointer_move(centre(*clear)));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
    LUMEN_CHECK(s.query_buffer().size == 0);
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(find(h.root.tree(), lx::a11y::role::button, "Clear") == nullptr);
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_bindings_editor_validates_conflicts_and_writes) {
    // A real temp file: the editor's writes land and re-parse.
    char path[] = "/tmp/lumen-settings-bindings-XXXXXX";
    const int fd = ::mkstemp(path);
    LUMEN_CHECK(fd >= 0);
    ::close(fd);
    std::filesystem::remove(path);

    settings::session s{};
    s.force_user_file(path);
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    h.root.set_describer(&settings::describe);

    // The Shortcuts pane lists every action a key can be given — all but `none`, the
    // unbinding sentinel (a row's editor unbinds with an empty field).
    s.set_current(settings::pane_id::shortcuts);
    LUMEN_CHECK(h.tick());
    unsigned listed = 0;
    unsigned bindable = 0;
    for (unsigned i = 0; i < lx::config::actions().size(); ++i) {
        const bool row = find_key(h.root.tree(), settings::k_row_control_base + i) != nullptr;
        const bool sentinel = lx::config::actions()[i].owner == lx::config::action_owner::none;
        LUMEN_CHECK(row != sentinel);
        listed += row ? 1u : 0u;
        bindable += sentinel ? 0u : 1u;
    }
    LUMEN_CHECK(listed == bindable && bindable > 0);

    // Bind window.close to Super+Y: the file gains the line, the snapshot takes it.
    const auto& all = lx::config::actions();
    unsigned close_idx = all.size();
    for (unsigned i = 0; i < all.size(); ++i)
        if (std::strcmp(all[i].name, "window.close") == 0)
            close_idx = i;
    LUMEN_CHECK(close_idx < all.size());
    s.begin_edit_action(close_idx);
    s.begin_binding_capture();
    LUMEN_CHECK(s.capture_binding_key('y', lx::config::mod_super, true));
    s.stop_binding_capture();
    LUMEN_CHECK(s.edit_buffer().view() == "Super+y");
    s.refresh();
    LUMEN_CHECK(h.tick());
    LUMEN_CHECK(s.edit_error().empty());
    LUMEN_CHECK(find(h.root.tree(), lx::a11y::role::button, "Record shortcut"));
    s.apply_edit_action();
    if (!s.edit_error().empty())
        std::printf("      apply said: %s\n", std::string(s.edit_error()).c_str());
    LUMEN_CHECK(s.edit_error().empty());

    {
        std::ifstream f{path};
        std::stringstream buf;
        buf << f.rdbuf();
        const std::string text = buf.str();
        // format_combo's canonical spelling lowercases the key; the editor writes it.
        LUMEN_CHECK(text.find("\"Super+y\" = \"window.close\"") != std::string::npos);
    }
    bool found = false;
    for (const lx::config::binding& b : s.config().bindings)
        if (b.action == all[close_idx].id && b.layer != lx::config::k_no_layer)
            found = true;
    LUMEN_CHECK(found);

    // Reserved keys refuse with an inline error; the file stands.
    s.begin_edit_action(close_idx);
    LUMEN_CHECK(s.edit_buffer().assign("Ctrl+Alt+F1"));
    s.refresh();
    (void)h.tick();
    s.apply_edit_action();
    LUMEN_CHECK(!s.edit_error().empty());
    {
        std::ifstream f{path};
        std::stringstream buf;
        buf << f.rdbuf();
        LUMEN_CHECK(buf.str().find("Ctrl+Alt+F1") == std::string::npos);
    }

    // A conflict: another action on the taken combo is refused.
    unsigned swap_idx = all.size();
    for (unsigned i = 0; i < all.size(); ++i)
        if (std::strcmp(all[i].name, "window.minimize") == 0)
            swap_idx = i;
    LUMEN_CHECK(swap_idx < all.size());
    s.begin_edit_action(swap_idx);
    s.begin_binding_capture();
    LUMEN_CHECK(s.capture_binding_key('y', lx::config::mod_super, true));
    s.stop_binding_capture();
    LUMEN_CHECK(s.edit_buffer().view() == "Super+y");
    s.refresh();
    (void)h.tick();
    s.apply_edit_action();
    LUMEN_CHECK(!s.edit_error().empty());

    // Reset: the user line goes (the binding falls back to the default).
    s.reset_binding(close_idx);
    {
        std::ifstream f{path};
        std::stringstream buf;
        buf << f.rdbuf();
        LUMEN_CHECK(buf.str().find("Super+y") == std::string::npos);
    }
    std::filesystem::remove(path);
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_session_loads_the_located_layers_and_writes_them) {
    // The app's own wiring (main constructs the session with load_files): the located
    // layers seed the snapshot, and an edit splices the user layer, verifies and renames
    // it — the write path ADR-013 Phase C claims, through the session the app really builds.
    char dir[] = "/tmp/lumen-settings-load-XXXXXX";
    LUMEN_CHECK(::mkdtemp(dir) != nullptr);
    const std::string file = std::string(dir) + "/config.toml";
    {
        std::ofstream out{file};
        out << "[focus]\nmode = \"sloppy\"\n";
    }
    LUMEN_CHECK(::setenv("LUMEN_CONFIG", file.c_str(), 1) == 0);
    settings::session s{true};
    LUMEN_CHECK(s.config().focus.mode == lx::config::focus_mode::sloppy); // the file's value
    LUMEN_CHECK(s.config().focus.raise_on_click); // an unset key: the default

    // Flip a boolean: the file gains the line, the snapshot re-reads it.
    const std::vector<settings::row_ref>& rows = settings::catalog();
    unsigned raise = settings::session::k_no_row;
    for (unsigned i = 0; i < rows.size(); ++i)
        if (rows[i].desc && std::strcmp(rows[i].desc->section, "focus") == 0 &&
            std::strcmp(rows[i].desc->key, "raise-on-click") == 0)
            raise = i;
    LUMEN_CHECK(raise != settings::session::k_no_row);
    s.set_bool(raise, false);
    LUMEN_CHECK(s.state() == settings::session::save_state::written);
    LUMEN_CHECK(!s.config().focus.raise_on_click);
    LUMEN_CHECK(s.config().focus.mode == lx::config::focus_mode::sloppy); // still the file's
    {
        std::ifstream f{file};
        std::stringstream buf;
        buf << f.rdbuf();
        LUMEN_CHECK(buf.str().find("raise-on-click = false") != std::string::npos);
        LUMEN_CHECK(buf.str().find("mode = \"sloppy\"") != std::string::npos);
    }

    ::unsetenv("LUMEN_CONFIG");
    std::filesystem::remove_all(dir);
}

LUMEN_TEST(settings_clock_rows_are_searchable_and_persist_to_user_layer) {
    char dir[] = "/tmp/lumen-settings-clock-XXXXXX";
    LUMEN_CHECK(::mkdtemp(dir) != nullptr);
    const std::string file = std::string(dir) + "/config.toml";
    {
        std::ofstream out{file};
        out << "[clock]\nformat = \"24h\"\nshow-seconds = false\n"
               "show-date = true\nshow-weekday = true\nfirst-day = \"monday\"\n"
               "week-numbers = false\n";
    }
    LUMEN_CHECK(::setenv("LUMEN_CONFIG", file.c_str(), 1) == 0);
    settings::session s{true};
    const auto& rows = settings::catalog();
    const auto row_of = [&](const char* key) {
        for (unsigned i = 0; i < rows.size(); ++i)
            if (rows[i].desc && std::strcmp(rows[i].desc->section, "clock") == 0 &&
                std::strcmp(rows[i].desc->key, key) == 0)
                return i;
        return settings::session::k_no_row;
    };
    const unsigned format = row_of("format");
    const unsigned seconds = row_of("show-seconds");
    const unsigned first_day = row_of("first-day");
    const unsigned weeks = row_of("week-numbers");
    LUMEN_CHECK(format != settings::session::k_no_row && seconds != settings::session::k_no_row &&
                first_day != settings::session::k_no_row && weeks != settings::session::k_no_row);
    const auto search_hits = [&](std::string_view term) {
        unsigned hits = 0;
        for (const settings::row_ref& row : rows)
            if (row.desc && std::strcmp(row.desc->section, "clock") == 0 &&
                settings::row_matches(row, term))
                ++hits;
        return hits;
    };
    for (const char* term : {"clock", "format", "seconds", "weekday", "calendar", "week"})
        LUMEN_CHECK(search_hits(term) > 0);
    for (unsigned i = 0; i < rows.size(); ++i) {
        if (!rows[i].desc || std::strcmp(rows[i].desc->section, "clock") != 0)
            continue;
        LUMEN_CHECK(rows[i].owner == settings::pane_id::appearance);
        LUMEN_CHECK(std::string_view(rows[i].group) == "Clock");
        LUMEN_CHECK(rows[i].label && rows[i].description);
    }
    LUMEN_CHECK(s.config().clock.format == lx::config::clock_format::h24);
    s.set_enum(format, 1);
    s.set_bool(seconds, true);
    s.set_enum(first_day, 1);
    s.set_bool(weeks, true);
    LUMEN_CHECK(s.state() == settings::session::save_state::written);
    LUMEN_CHECK(s.config().clock.format == lx::config::clock_format::h12 &&
                s.config().clock.show_seconds &&
                s.config().clock.first_day == lx::config::clock_first_day::sunday &&
                s.config().clock.week_numbers);
    {
        std::ifstream in{file};
        std::stringstream contents;
        contents << in.rdbuf();
        const std::string text = contents.str();
        LUMEN_CHECK(text.find("format = \"12h\"") != std::string::npos);
        LUMEN_CHECK(text.find("show-seconds = true") != std::string::npos);
        LUMEN_CHECK(text.find("first-day = \"sunday\"") != std::string::npos);
        LUMEN_CHECK(text.find("week-numbers = true") != std::string::npos);
    }
    ::unsetenv("LUMEN_CONFIG");
    std::filesystem::remove_all(dir);
}

LUMEN_TEST(settings_string_rows_carry_examples_and_refuse_blank_spec) {
    settings::session s{};
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    h.root.set_describer(&settings::describe);
    LUMEN_CHECK(h.tick());

    // Every string row's field is there by name (its placeholder names what belongs in
    // the empty field) — pane by pane, only the current one renders.
    const auto& rows = settings::catalog();
    unsigned strings = 0;
    for (unsigned pane = 0; pane < settings::k_pane_count; ++pane) {
        s.set_current(static_cast<settings::pane_id>(pane));
        invalidate_layout(*h.root.tree());
        LUMEN_CHECK(h.tick());
        for (unsigned i = 0; i < rows.size(); ++i) {
            if (rows[i].owner != s.current() || !rows[i].desc ||
                rows[i].desc->kind != lx::config::value_kind::string)
                continue;
            LUMEN_CHECK(find(h.root.tree(), lx::a11y::role::text_field, rows[i].label) != nullptr);
            ++strings;
        }
    }
    LUMEN_CHECK(strings >= 8);

    // A blank commit where "" is not a value the key takes (the background's spec)
    // refills the field with the running value and writes nothing.
    for (unsigned i = 0; i < rows.size(); ++i) {
        if (!rows[i].desc || std::strcmp(rows[i].desc->section, "background") != 0 ||
            std::strcmp(rows[i].desc->key, "spec") != 0)
            continue;
        const unsigned slot = settings::string_slot(i);
        LUMEN_CHECK(slot != settings::session::k_no_row);
        s.string_buffer(slot).assign("");
        s.commit_string(i);
        LUMEN_CHECK(std::string_view(s.string_buffer(slot).storage.data()) ==
                    std::string_view("lumen"));
        LUMEN_CHECK(s.state() != settings::session::save_state::written);
        break;
    }
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_labels_survive_the_catalog_build) {
    // The derived labels were interned in a growing vector of short strings: each one's
    // characters lived inline (the small-string buffer), so the next push moved them and
    // every earlier label dangled — the Tiling layout row read "ile", the [ui] appearance
    // row a fragment of freed memory. Every label is printable now, capitalised, and these
    // two read what their keys say.
    const auto& rows = settings::catalog();
    unsigned checked = 0;
    for (const settings::row_ref& r : rows) {
        LUMEN_CHECK(r.label && r.label[0] >= 'A' && r.label[0] <= 'Z');
        for (const char* c = r.label; *c; ++c)
            LUMEN_CHECK(*c >= 0x20 && *c < 0x7f);
        if (r.desc && std::strcmp(r.desc->section, "tiling") == 0 &&
            std::strcmp(r.desc->key, "layout") == 0) {
            LUMEN_CHECK(std::string_view(r.label) == "Layout");
            ++checked;
        }
        if (r.desc && std::strcmp(r.desc->section, "ui") == 0 &&
            std::strcmp(r.desc->key, "appearance") == 0) {
            LUMEN_CHECK(std::string_view(r.label) == "Appearance");
            ++checked;
        }
    }
    LUMEN_CHECK(checked == 2);
}

LUMEN_TEST(settings_number_keys_step_on_their_grid_and_clamp) {
    settings::session s{};
    settings::set_active_session(&s);
    const auto& rows = settings::catalog();
    const auto row_of = [&](const char* section, const char* key) {
        for (unsigned i = 0; i < rows.size(); ++i)
            if (rows[i].desc && std::strcmp(rows[i].desc->section, section) == 0 &&
                std::strcmp(rows[i].desc->key, key) == 0)
                return i;
        return settings::session::k_no_row;
    };

    // The master ratio (0.1..0.9) steps by 0.05 on a spinner. The slider it replaced had
    // `min(hi − lo, 120)` steps — one step here — so any touch wrote 0.1 or 0.9.
    const unsigned ratio = row_of("tiling", "master-ratio");
    LUMEN_CHECK(ratio != settings::session::k_no_row);
    const unsigned slot = settings::string_slot(ratio);
    LUMEN_CHECK(slot != settings::session::k_no_row);
    double& v = *static_cast<double*>(rows[ratio].desc->field(s.config()));
    s.set_number(ratio, 0.55);
    s.step_number(ratio, +1);
    LUMEN_CHECK(std::abs(v - 0.60) < 1e-9);
    LUMEN_CHECK(std::string_view(s.string_buffer(slot).storage.data()) == "0.60");
    s.step_number(ratio, -1);
    s.step_number(ratio, -1);
    LUMEN_CHECK(std::abs(v - 0.50) < 1e-9);
    for (int k = 0; k < 40; ++k)
        s.step_number(ratio, +1);
    LUMEN_CHECK(std::abs(v - 0.9) < 1e-9);

    // Typed text commits (rounded onto the step's grid); junk puts the value back.
    s.string_buffer(slot).assign("0.31");
    s.commit_number(ratio);
    LUMEN_CHECK(std::abs(v - 0.30) < 1e-9);
    s.string_buffer(slot).assign("abc");
    s.commit_number(ratio);
    LUMEN_CHECK(std::abs(v - 0.30) < 1e-9);
    LUMEN_CHECK(std::string_view(s.string_buffer(slot).storage.data()) == "0.30");

    // A large number prints whole, never as an exponent (`%.2g` showed 800 as "8e+02").
    const unsigned stiffness = row_of("animations", "stiffness");
    LUMEN_CHECK(stiffness != settings::session::k_no_row);
    s.set_number(stiffness, 800.0);
    LUMEN_CHECK(std::string_view(
                    s.string_buffer(settings::string_slot(stiffness)).storage.data()) == "800");

    // An integer typed past `int` clamps to the key's range instead of wrapping
    // (4294967336 cast to int is 40).
    const unsigned history = row_of("notifications", "history");
    LUMEN_CHECK(history != settings::session::k_no_row);
    s.string_buffer(settings::string_slot(history)).assign("4294967336");
    s.commit_int(history);
    LUMEN_CHECK(*static_cast<int*>(rows[history].desc->field(s.config())) ==
                static_cast<int>(rows[history].desc->hi));
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_shortcuts_show_the_bindings_lumen_runs) {
    // Without a config file the session holds Lumen's defaults, and a default binding is
    // what the Shortcuts row shows: the launcher on Super. An unbound action reads as
    // unbound — the old test took a `combo{}` (kind `key`) for a binding and printed
    // keysym 0's name, "NoSymbol", on every row.
    settings::session s{};
    const auto all = lx::config::actions();
    const lx::config::action_info* launcher = lx::config::find_action("shell.launcher");
    LUMEN_CHECK(launcher != nullptr);
    const lx::config::combo c =
        s.binding_of_action(static_cast<unsigned>(launcher - all.data()));
    LUMEN_CHECK(!settings::combo_empty(c));
    char text[64]{};
    lx::config::format_combo(c, text, sizeof text);
    LUMEN_CHECK(std::string_view(text) == "Super");

    unsigned unbound = 0;
    for (unsigned i = 0; i < all.size(); ++i) {
        bool has_default = false;
        for (const lx::config::default_binding& d : lx::config::default_bindings())
            has_default = has_default || d.action == all[i].id;
        if (has_default || all[i].owner == lx::config::action_owner::none)
            continue;
        LUMEN_CHECK(settings::combo_empty(s.binding_of_action(i)));
        ++unbound;
    }
    LUMEN_CHECK(unbound > 0);
}

LUMEN_TEST(settings_ctrl_shift_e_moves_the_focus_between_nav_and_page) {
    // Zed's `ToggleFocusNav`, the shortcut the sidebar's footer names.
    settings::session s{};
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;
    key_event e{};
    e.keycode = 18; // KEY_E
    e.codepoint = U'E';
    e.pressed = true;
    e.modifiers = k_mod_ctrl | k_mod_shift;
    const auto inside = [](const ui_node* n, element_key k) {
        for (; n; n = n->parent())
            if (n->key() == k)
                return true;
        return false;
    };

    // Nothing focused: to the open page's entry in the navigation.
    LUMEN_CHECK(h.root.key(e));
    const ui_node* f = h.root.focus().focused();
    LUMEN_CHECK(f && f->key() ==
                         settings::k_nav_key_base + static_cast<unsigned>(s.current()));
    LUMEN_CHECK(h.tick());

    // From the navigation: to the page's first control.
    LUMEN_CHECK(h.root.key(e));
    f = h.root.focus().focused();
    LUMEN_CHECK(f && inside(f, settings::k_page_key) && !inside(f, settings::k_rail_key));
    LUMEN_CHECK(h.tick());

    // And back.
    LUMEN_CHECK(h.root.key(e));
    f = h.root.focus().focused();
    LUMEN_CHECK(f && inside(f, settings::k_rail_key));

    // Ctrl+E alone is not the shortcut.
    key_event plain = e;
    plain.modifiers = k_mod_ctrl;
    const ui_node* before = h.root.focus().focused();
    (void)h.root.key(plain);
    LUMEN_CHECK(h.root.focus().focused() == before);
    settings::set_active_session(nullptr);
}

LUMEN_TEST(settings_shortcut_capture_records_keys_and_modifier_taps) {
    settings::session s{};
    const auto actions = lx::config::actions();
    const auto* action = lx::config::find_action("window.close");
    LUMEN_CHECK(action);
    const unsigned index = static_cast<unsigned>(action - actions.data());
    LUMEN_CHECK(!s.capture_binding_key('a', 0, true));
    s.begin_edit_action(index);
    LUMEN_CHECK(!s.capture_binding_key('a', 0, true)); // explicit opt-in
    s.begin_binding_capture();
    const auto check = [&](std::string_view expected) {
        LUMEN_CHECK(s.edit_buffer().view() == expected);
    };
    // Modifiers are config bits, independent from lock state and text/UTF-8.
    LUMEN_CHECK(s.capture_binding_key('1', lx::config::mod_shift, true));
    check("Shift+1");
    LUMEN_CHECK(s.capture_binding_key('1', 0, false));
    check("Shift+1");
    LUMEN_CHECK(s.capture_binding_key('2', 0, true, true));
    check("Shift+1"); // repeat does not overwrite
    LUMEN_CHECK(s.capture_binding_key(0xffe5, 0, true)); // Caps Lock
    LUMEN_CHECK(s.capture_binding_key(0, 0, true)); // no keymap
    check("Shift+1");
    LUMEN_CHECK(s.capture_binding_key(0xffeb, lx::config::mod_super, true));
    check("Shift+1"); // modifier press waits for a tap or a chord
    // Wayland modifiers commonly follow the release: Super can still be set.
    LUMEN_CHECK(s.capture_binding_key(0xffeb, lx::config::mod_super, false));
    check("Super");
    LUMEN_CHECK(s.capture_binding_key(0xffeb, lx::config::mod_super, true));
    LUMEN_CHECK(s.capture_binding_key('y', lx::config::mod_super | lx::config::mod_shift, true));
    LUMEN_CHECK(s.capture_binding_key(0xffeb, 0, false));
    check("Super+Shift+y"); // release cannot replace the chord with a tap
    s.stop_binding_capture();
    LUMEN_CHECK(!s.capture_binding_key('z', 0, true));
    check("Super+Shift+y");
    s.begin_binding_capture();
    s.set_current(settings::pane_id::appearance);
    LUMEN_CHECK(!s.capturing_binding());
}

LUMEN_TEST(settings_shortcut_capture_cancel_clear_and_reserved) {
    settings::session s{};
    const auto* action = lx::config::find_action("window.close");
    LUMEN_CHECK(action);
    const unsigned index = static_cast<unsigned>(action - lx::config::actions().data());
    s.begin_edit_action(index);
    s.begin_binding_capture();
    LUMEN_CHECK(s.capture_binding_key(lx::config::keysym::f1,
                                     lx::config::mod_ctrl | lx::config::mod_alt, true));
    LUMEN_CHECK(s.edit_buffer().view() == "Ctrl+Alt+F1");
    LUMEN_CHECK(!s.edit_error().empty());
    LUMEN_CHECK(s.state() != settings::session::save_state::written);
    s.apply_edit_action(); // capture uses the existing reserved-key validation on save
    LUMEN_CHECK(!s.edit_error().empty());
    LUMEN_CHECK(s.editing_action() == index);
    LUMEN_CHECK(!s.capturing_binding());
    s.begin_binding_capture();
    LUMEN_CHECK(s.capture_binding_key(lx::config::keysym::backspace, 0, true));
    LUMEN_CHECK(s.edit_buffer().view().empty());
    LUMEN_CHECK(s.edit_error().empty());
    LUMEN_CHECK(s.capture_binding_key(lx::config::keysym::backspace,
                                     lx::config::mod_ctrl, true));
    LUMEN_CHECK(s.edit_buffer().view() == "Ctrl+BackSpace");
    LUMEN_CHECK(s.capture_binding_key(lx::config::keysym::escape,
                                     lx::config::mod_super, true));
    LUMEN_CHECK(!s.edit_error().empty()); // modified Escape is reserved, not cancel
    LUMEN_CHECK(s.editing_action() == index);
    LUMEN_CHECK(s.capture_binding_key(lx::config::keysym::escape, 0, true));
    LUMEN_CHECK(s.editing_action() == settings::session::k_no_row);
    LUMEN_CHECK(!s.capturing_binding());
    LUMEN_CHECK(s.state() != settings::session::save_state::written);
}

LUMEN_TEST(settings_startup_apply_renders_the_config_ui_section) {
    // Main's one startup call (after the session loaded the layers, before the window
    // opens): the [ui] section themes this app over whatever the context inherited — a
    // stale LUMEN_THEME, none at all — and an unchanged config makes the second apply the
    // live_theme_ no-op. An explicit --theme keeps the context it themed at app.start()
    // (main passes theme_too=false); the config's density still applies.
    char dir[] = "/tmp/lumen-settings-ui-XXXXXX";
    LUMEN_CHECK(::mkdtemp(dir) != nullptr);
    const std::string file = std::string(dir) + "/config.toml";
    {
        std::ofstream out{file};
        out << "[ui]\nappearance = \"light\"\ndensity = \"compact\"\n";
    }
    LUMEN_CHECK(::setenv("LUMEN_CONFIG", file.c_str(), 1) == 0);
    settings::session s{true};
    LUMEN_CHECK(s.config().ui.appearance == lx::config::ui_appearance::light);
    LUMEN_CHECK(s.config().ui.density == lx::config::ui_density_kind::compact);

    // A stale inherited environment had themed the context dark at app.start().
    set_active_builtin_theme(appearance::dark);
    set_ui_density(density::standard);
    const std::uint64_t stale = theme_generation();

    s.apply_ui_live(); // no --theme: the config applies in full
    LUMEN_CHECK(active_theme().appearance_mode() == appearance::light);
    LUMEN_CHECK(ui_density() == density::compact);
    LUMEN_CHECK(theme_generation() > stale);

    // Unchanged config: the live_theme_ guard makes the second apply a no-op.
    const std::uint64_t applied = theme_generation();
    s.apply_ui_live();
    LUMEN_CHECK(theme_generation() == applied);

    // The --theme case is a fresh startup (live_theme_ still seeded): the flag's theme
    // stays, the config's density lands.
    settings::session flagged{true};
    set_active_builtin_theme(appearance::dark); // --theme one-dark while the file says light
    set_ui_density(density::standard);
    flagged.apply_ui_live(false);
    LUMEN_CHECK(active_theme().appearance_mode() == appearance::dark);
    LUMEN_CHECK(ui_density() == density::compact);

    ::unsetenv("LUMEN_CONFIG");
    std::filesystem::remove_all(dir);
    set_active_builtin_theme(appearance::dark);
    set_ui_density(density::standard);
}

LUMEN_TEST(settings_panel_enable_renders_writes_and_triggers_service_action) {
    // ADR-014 4.2 addendum: `[panel] enable` renders automatically from the schema under
    // Appearance -> Panel, writes through lx.config:edit on toggle, and invokes the live
    // panel-service action only after a successful write (and never on unrelated booleans).
    const auto& rows = settings::catalog();
    const auto row_of = [&](const char* section, const char* key) {
        for (unsigned i = 0; i < rows.size(); ++i)
            if (rows[i].desc && std::strcmp(rows[i].desc->section, section) == 0 &&
                std::strcmp(rows[i].desc->key, key) == 0)
                return i;
        return settings::session::k_no_row;
    };
    const unsigned enable_row = row_of("panel", "enable");
    const unsigned blur_row = row_of("panel", "blur");
    LUMEN_CHECK(enable_row != settings::session::k_no_row);
    LUMEN_CHECK(blur_row != settings::session::k_no_row);
    LUMEN_CHECK(rows[enable_row].owner == settings::pane_id::appearance);
    LUMEN_CHECK(std::string_view(rows[enable_row].group) == "Panel");
    LUMEN_CHECK(std::string_view(rows[enable_row].label) == "Enable");
    LUMEN_CHECK(rows[enable_row].description && rows[enable_row].description[0]);

    char dir[] = "/tmp/lumen-settings-panel-enable-XXXXXX";
    LUMEN_CHECK(::mkdtemp(dir) != nullptr);
    const std::string file = std::string(dir) + "/config.toml";
    {
        std::ofstream out{file};
        out << "[panel]\nenable = true\n";
    }

    std::vector<bool> service_calls;
    settings::session s{};
    s.force_user_file(file.c_str());
    s.set_panel_service_handler(
        [](bool enable, void* user) { static_cast<std::vector<bool>*>(user)->push_back(enable); },
        &service_calls);
    settings::set_active_session(&s);
    harness h{};
    s.root = &h.root;

    // The toggle renders in the Appearance pane and starts checked (default true).
    LUMEN_CHECK(find_key(h.root.tree(), settings::k_row_control_base + enable_row) != nullptr);
    const ui_node* enable_switch = find(h.root.tree(), lx::a11y::role::switch_control, "Enable");
    LUMEN_CHECK(enable_switch != nullptr);
    LUMEN_CHECK(s.config().panel.enable);

    // Click OFF: writes `enable = false` through lx.config:edit and drives the service OFF.
    // (pointer_move's return is hover-change, not hit success — the press asserts the hit.)
    (void)h.root.pointer_move({enable_switch->bounds().x + 2, enable_switch->bounds().y + 2});
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
    LUMEN_CHECK(s.state() == settings::session::save_state::written);
    LUMEN_CHECK(!s.config().panel.enable);
    LUMEN_CHECK(service_calls.size() == 1 && service_calls[0] == false);
    {
        std::ifstream in{file};
        std::stringstream buf;
        buf << in.rdbuf();
        LUMEN_CHECK(buf.str().find("enable = false") != std::string::npos);
    }

    // Re-describe and click ON: writes `enable = true` and drives the service ON.
    LUMEN_CHECK(h.tick());
    enable_switch = find(h.root.tree(), lx::a11y::role::switch_control, "Enable");
    LUMEN_CHECK(enable_switch != nullptr);
    (void)h.root.pointer_move({enable_switch->bounds().x + 2, enable_switch->bounds().y + 2});
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, true));
    LUMEN_CHECK(h.root.pointer_button(mouse_button::left, false));
    LUMEN_CHECK(s.state() == settings::session::save_state::written);
    LUMEN_CHECK(s.config().panel.enable);
    LUMEN_CHECK(service_calls.size() == 2 && service_calls[1] == true);
    {
        std::ifstream in{file};
        std::stringstream buf;
        buf << in.rdbuf();
        LUMEN_CHECK(buf.str().find("enable = true") != std::string::npos);
    }

    // Unrelated boolean ([panel] blur): writes config, must NOT drive the panel service.
    s.set_bool(blur_row, true);
    LUMEN_CHECK(s.state() == settings::session::save_state::written);
    LUMEN_CHECK(service_calls.size() == 2);

    // Unwritable file: config write fails, service action must NOT fire.
    LUMEN_CHECK(::chmod(dir, 0500) == 0);
    s.set_bool(enable_row, false);
    LUMEN_CHECK(s.state() == settings::session::save_state::memory_only);
    LUMEN_CHECK(service_calls.size() == 2);
    LUMEN_CHECK(::chmod(dir, 0700) == 0);

    settings::set_active_session(nullptr);
    std::filesystem::remove_all(dir);
}

#ifdef LUMEN_HAS_VARLINK
// The panel-service action's re-enable guard (ADR-014 4.2 addendum). `lumen_link_platform`
// defines this exactly when `lumen.settings_ui:ipc` drives the service at all (the library's
// LUMEN_SETTINGS_HAS_VARLINK hangs off the same CMake switch), so a build without sd-varlink
// has nothing to guard. The action runs through its production path — no IPC thread is
// running here, so `settings::set_panel_service` applies at once on the caller's thread — with
// both of its side effects replaced: nothing below reaches a compositor's control socket or
// the host user's systemd (the production unit sender is the real StopUnit/StartUnit on
// lumen-panel.service).

namespace {

/// What the replaced reload answers, and what the action then did.
struct panel_service_probe {
    settings::reload_outcome reload_answer = settings::reload_outcome::applied;
    std::string events;      ///< 'r' when the reload was asked, then 'u' if the unit call ran
    std::vector<bool> units; ///< `enable` as each unit call received it
};
panel_service_probe* g_panel_probe = nullptr;

settings::reload_outcome fake_reload(std::string& note) {
    g_panel_probe->events += 'r';
    note = "probe";
    return g_panel_probe->reload_answer;
}

void fake_unit(bool enable) {
    g_panel_probe->events += 'u';
    g_panel_probe->units.push_back(enable);
}

/// The `settings.ipc` lines logged while it lives. The sink is process-wide, so it is
/// installed for the shortest scope and restored after.
struct ipc_log {
    std::vector<std::string> lines;
    lx::trace::level saved_min = lx::trace::level::trace;

    static void on_line(lx::trace::level, const char* category, const char* message, void* user) {
        if (std::string_view(category) == "settings.ipc")
            static_cast<ipc_log*>(user)->lines.emplace_back(message);
    }
    ipc_log() {
        auto& log = lx::trace::logger::global();
        saved_min = log.min_level();
        log.set_min_level(lx::trace::level::warn);
        log.set_sink(&on_line, this);
    }
    ~ipc_log() {
        auto& log = lx::trace::logger::global();
        log.set_sink(nullptr);
        log.set_min_level(saved_min);
    }
    ipc_log(const ipc_log&) = delete;
    ipc_log& operator=(const ipc_log&) = delete;
};

} // namespace

LUMEN_TEST(settings_panel_service_start_needs_an_applied_reload) {
    panel_service_probe probe;
    g_panel_probe = &probe;
    // The fakes go in before anything can run the action, and the guard puts the production
    // senders back however this test ends.
    settings::set_panel_service_senders_for_test(&fake_reload, &fake_unit);
    struct restore_production {
        ~restore_production() {
            settings::set_panel_service_senders_for_test(nullptr, nullptr);
            g_panel_probe = nullptr;
        }
    } restore_guard;
    ipc_log log{};

    struct row {
        bool enable;
        settings::reload_outcome reload;
        const char* events; ///< 'r' the reload, then 'u' the unit call
        const char* warn;   ///< what the row's one warn says, or null for no warn
    };
    // A re-enable reaches StartUnit only after an `applied` reload (or with no control
    // socket to ask) — the compositor's stale bytes still say `enable = false`; every
    // disable reaches StopUnit, whatever the reload did. A reload that did not apply is
    // warned about once: as the skipped StartUnit on a re-enable, ahead of StopUnit on a
    // disable.
    constexpr row rows[] = {
        {true, settings::reload_outcome::no_socket, "ru", nullptr},
        {true, settings::reload_outcome::failed, "r", "StartUnit lumen-panel.service skipped"},
        {true, settings::reload_outcome::not_applied, "r", "StartUnit lumen-panel.service skipped"},
        {true, settings::reload_outcome::applied, "ru", nullptr},
        {false, settings::reload_outcome::no_socket, "ru", nullptr},
        {false, settings::reload_outcome::failed, "ru",
         "compositor reload before stop did not apply"},
        {false, settings::reload_outcome::not_applied, "ru",
         "compositor reload before stop did not apply"},
        {false, settings::reload_outcome::applied, "ru", nullptr},
    };
    for (unsigned i = 0; i < std::size(rows); ++i) {
        const row& r = rows[i];
        probe.reload_answer = r.reload;
        probe.events.clear();
        probe.units.clear();
        log.lines.clear();
        settings::set_panel_service(r.enable);
        if (probe.events != r.events)
            std::printf("      row %u (enable=%d): expected events \"%s\", got \"%s\"\n", i,
                        static_cast<int>(r.enable), r.events, probe.events.c_str());
        LUMEN_CHECK(probe.events == r.events);
        LUMEN_CHECK(probe.units.empty() || probe.units[0] == r.enable);
        if (log.lines.size() != (r.warn ? 1u : 0u))
            std::printf("      row %u (enable=%d): expected %s warn, logged %zu\n", i,
                        static_cast<int>(r.enable), r.warn ? "one" : "no", log.lines.size());
        LUMEN_CHECK(log.lines.size() == (r.warn ? 1u : 0u));
        if (r.warn) {
            LUMEN_CHECK(log.lines[0].find(r.warn) != std::string::npos);
            LUMEN_CHECK(log.lines[0].find("probe") != std::string::npos); // the reload's why
        }
    }
}

// The reply read that guard decides by. The rows above script the reload's outcome, so none
// of them reaches the reader behind `reload_compositor`: a compositor `Reload` reply —
// `generation`, `applied`, `diagnostics` (lx.compositor's control socket) — is `applied`
// only for a boolean `applied` that is true; `false`, a missing key or any other JSON type
// fails closed as `not_applied`, and `note` says which of the two it was.
LUMEN_TEST(settings_reload_reply_is_applied_only_for_a_true_boolean) {
    struct reply {
        const char* json; ///< as it comes off the control socket; null: no reply at all
        settings::reload_outcome outcome;
        const char* note; ///< what `note` must say; null: it must stay empty
    };
    const reply replies[] = {
        {R"({"generation":13,"applied":true,"diagnostics":[]})", settings::reload_outcome::applied,
         nullptr},
        {R"({"generation":13,"applied":false,"diagnostics":[]})",
         settings::reload_outcome::not_applied, "applied = false"},
        {R"({"generation":13,"diagnostics":[]})", settings::reload_outcome::not_applied,
         "no boolean applied flag"},
        {R"({"generation":13,"applied":"true","diagnostics":[]})",
         settings::reload_outcome::not_applied, "no boolean applied flag"},
        {R"({"generation":13,"applied":1,"diagnostics":[]})", settings::reload_outcome::not_applied,
         "no boolean applied flag"},
        {R"({"generation":13,"applied":null,"diagnostics":[]})",
         settings::reload_outcome::not_applied, "no boolean applied flag"},
        {nullptr, settings::reload_outcome::not_applied, "no boolean applied flag"},
    };
    for (const reply& r : replies) {
        sd_json_variant* v = nullptr;
        if (r.json) {
            const int rc =
                sd_json_parse(r.json, static_cast<sd_json_parse_flags_t>(0), &v, nullptr, nullptr);
            if (rc < 0)
                std::printf("      %s: sd_json_parse failed: %s\n", r.json,
                            std::generic_category().message(-rc).c_str());
            LUMEN_CHECK(rc >= 0);
        }
        std::string note;
        const settings::reload_outcome got = settings::classify_reload_reply(v, note);
        if (v)
            sd_json_variant_unref(v);
        const bool note_ok = note.empty() == (r.note == nullptr) &&
                             (!r.note || note.find(r.note) != std::string::npos);
        if (got != r.outcome || !note_ok)
            std::printf("      %s: expected outcome %d, note \"%s\"; got outcome %d, note \"%s\"\n",
                        r.json ? r.json : "(no reply)", static_cast<int>(r.outcome),
                        r.note ? r.note : "", static_cast<int>(got), note.c_str());
        LUMEN_CHECK(got == r.outcome);
        LUMEN_CHECK(note_ok);
    }
}
#endif // LUMEN_HAS_VARLINK

int main(int argc, char** argv) {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    const int status = lumen_test::run_all(argc, argv);
    settings::set_active_session(nullptr);
    return status;
}
