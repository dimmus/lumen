module;

// lx.shell.panel:item — the item contract (ADR-014 §3.1–§3.2). An item is a row in the
// compile-time registry below: its name (also its [panel] key), its zone, whether the user
// may switch it off, and whether its popups take the keyboard. Nothing is loaded at run
// time. An item's subtree is a reducer_node<State, Action> in the strip's tree — lx.ui's
// existing primitive: dispatch(action) re-describes that subtree alone on the next frame and
// the reconciler reuses every unchanged node; State and Action are trivially copyable and
// fixed-size; reducer functions are plain function pointers, so nothing is captured. The
// registry is a node_observer (lx.ui:node): an item's build marks its node mark_referenced()
// and stores the pointer, and node_destroyed clears it. lx.ui does not change.

import lx.foundation;
import lx.ui;

export module lx.shell.panel:item;

import std;

import :layout;

export namespace lx::panel {

/// Where in the strip an item sits (§3.3): the left end, the right end, or the fill — what
/// remains between them (the task list's zone, today's "centre").
enum class item_zone : unsigned char { start, fill, end };

/// The registry's rows, in draw order within their zones. `capture` and `notice` are the
/// strip's own indicators (the privacy indicator is not an item the user can switch off,
/// §4.2); `tray` and `bell` are phase 3 — their rows and keys exist now, their items land
/// with :tray and :bell.
enum class item_id : unsigned char {
    apps,
    workspaces,
    tasks,
    clock,
    logout,
    capture,
    notice,
    tray,
    bell,
    count,
};

inline constexpr unsigned k_item_count = static_cast<unsigned>(item_id::count);

struct item_def {
    item_id id;
    /// The row's name and its [panel] key.
    const char* name;
    item_zone zone;
    /// false: always drawn (the privacy indicator, the notice).
    bool user_switchable;
    /// Its popups take the keyboard while open (the calendar; phase 3's menus): the strip
    /// flips its layer role to on_demand for them (§3.4, ADR-011 N6).
    bool key_taking;
};

/// The compile-time registry (§3.1).
inline constexpr item_def k_items[k_item_count]{
    {item_id::apps, "apps", item_zone::start, true, false},
    {item_id::workspaces, "workspaces", item_zone::start, true, false},
    {item_id::tasks, "tasks", item_zone::fill, true, false},
    {item_id::clock, "clock", item_zone::end, true, true},
    {item_id::logout, "logout", item_zone::end, true, false},
    {item_id::capture, "capture", item_zone::end, false, false},
    {item_id::notice, "notice", item_zone::fill, false, false},
    {item_id::tray, "tray", item_zone::end, true, false},
    {item_id::bell, "bell", item_zone::end, true, true},
};

[[nodiscard]] inline const item_def& item_info(item_id id) {
    return k_items[static_cast<unsigned>(id)];
}

/// Applies one [panel] item key's live value to the strip's enable bits (§4.2). Unknown
/// names: false, nothing applied (the caller logs it as the schema's unknown-key warning —
/// the schema has every key, so this only guards a future rename).
[[nodiscard]] bool apply_item_key(std::string_view name, bool on, strip_items& want) {
    if (name == "apps")
        want.apps = on;
    else if (name == "workspaces")
        want.workspaces = on;
    else if (name == "tasks")
        want.tasks = on;
    else if (name == "clock")
        want.clock = on;
    else if (name == "logout")
        want.logout = on;
    else if (name == "tray")
        want.tray = on;
    else if (name == "bell")
        want.bell = on;
    else
        return false;
    return true;
}

/// The registry as a node observer (§3.2): an item's build calls `remember(host)`; the
/// stored pointers survive until the node is destroyed (a re-describe that drops the item,
/// the strip going down), whereupon `node_destroyed` clears them — no dangling reducer
/// pointer anywhere. Fixed table, no allocation, UI affinity.
class item_registry final : public lx::ui::node_observer {
public:
    item_registry() = default;
    ~item_registry() override = default;
    item_registry(const item_registry&) = delete;
    item_registry& operator=(const item_registry&) = delete;

    /// An item's build marked its reducer node: the registry keeps it until it dies.
    void remember(item_id id, lx::ui::reducer_host& node) {
        node.mark_referenced();
        nodes_[static_cast<unsigned>(id)] = &node;
    }

    /// The item's reducer node, or null (not built, or its tree was rebuilt away).
    [[nodiscard]] lx::ui::reducer_host* node(item_id id) const {
        return nodes_[static_cast<unsigned>(id)];
    }

    /// How many slots hold a live node (tests: one per built item, cleared on teardown).
    [[nodiscard]] unsigned marked() const {
        unsigned n = 0;
        for (const lx::ui::reducer_host* h : nodes_)
            if (h)
                ++n;
        return n;
    }

    void node_destroyed(lx::ui::ui_node& node) override {
        for (lx::ui::reducer_host*& n : nodes_)
            if (n == &node)
                n = nullptr;
    }

    void clear() {
        for (lx::ui::reducer_host*& n : nodes_)
            n = nullptr;
    }

private:
    lx::ui::reducer_host* nodes_[k_item_count]{};
};

/// Counts a strip's open key-taking popups and answers whether the layer role should take
/// the keyboard (§3.4: on_demand while the count is non-zero, none otherwise). Plain
/// counter; the strip commits the role.
class key_popup_count {
public:
    void opened() { ++open_; }
    void closed() {
        if (open_ > 0)
            --open_;
    }
    [[nodiscard]] bool any() const { return open_ != 0; }
    [[nodiscard]] unsigned count() const { return open_; }

private:
    unsigned open_ = 0;
};

} // namespace lx::panel
