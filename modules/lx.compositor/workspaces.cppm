module;

// Workspaces (design-session-and-wm Part W): per output, ordered, one active per output.
// Dynamic by default — always exactly one empty workspace at the end of each output's list,
// and an empty workspace that is not active goes (GNOME, niri); static as an option — a fixed
// count per output, named from the configuration. Pure and Wayland-free, UI affinity, fixed
// tables: no event allocates.
//
// The model holds workspaces, their groups (one per live output, in slot order) and a count
// of member windows; which window is on which workspace lives in the window manager's
// records (`toplevel_record::workspace`). Whenever the model moves windows between
// workspaces (a merge on hotplug or on a smaller static count) or a workspace between
// outputs (ext-workspace `assign`), it tells the window manager through `workspace_sink`,
// which updates its records and their geometry. The window manager is the model's only
// caller; ext-workspace (wire_workspace.cppm) and the shell bridge read it.
//
// Hotplug (W.6): an output that goes hands its active workspace's windows to the fallback
// output's active workspace (nothing visible vanishes) and appends its other non-empty
// workspaces to the fallback's list (static: merged into the same-index workspace), each
// remembering the gone output's identifier and its place there. When that output returns,
// those workspaces go back in their order, windows that were merged go to a workspace at
// their old index, and the workspace that was active there is active again
// (`output_added` → `home_workspace` per returning window → `settle`). With no output left
// the workspaces wait, stranded, for the next one. The member bodies are at the end of this
// unit.

export module lx.compositor:workspaces;

import lx.foundation;

import std;

import :tiling;

export namespace lx::compositor {

inline constexpr unsigned k_max_workspaces = 64;
inline constexpr unsigned k_workspaces_per_output = 16;
inline constexpr unsigned k_workspace_groups = 16;
inline constexpr unsigned k_workspace_name_bytes = 32;
inline constexpr unsigned k_workspace_identifier_bytes = 208;
/// Outputs that went, remembered for their return (which workspace was active there).
inline constexpr unsigned k_gone_outputs = 8;

/// config.toml [workspaces], as the model needs it.
struct workspace_config {
    /// One empty workspace always last, empty inactive ones go; false: `count` per output.
    bool dynamic = true;
    unsigned count = 4;
    char names[k_workspaces_per_output][k_workspace_name_bytes]{};
    unsigned name_count = 0;
    /// A granted activation of a window on an inactive workspace switches there.
    bool switch_on_activate = true;
    /// Moving the focused window to a workspace switches with it.
    bool move_follows = true;
};

struct workspace_record {
    lx::workspace_id id{};
    /// The output slot of its group; -1 while stranded (no output left).
    int output = -1;
    /// 0-based position in its group.
    unsigned index = 0;
    char name[k_workspace_name_bytes]{};
    /// A static workspace named by the configuration: ext-workspace announces an `id` for it.
    bool named = false;
    /// Moved off an output that went: that output's identifier ("" none) and its 1-based
    /// position there. Cleared when it goes back, or when the user moves it.
    char home[k_workspace_identifier_bytes]{};
    unsigned home_index = 0;
    /// The window that last had the keyboard here (W.1).
    lx::toplevel_id focus_memory{};
    /// Member windows (sticky ones are members of none).
    unsigned windows = 0;
    bool active = false;
    /// A member window demands attention.
    bool urgent = false;
    /// While an output returns (`output_added` … `settle`): the 1-based position the
    /// workspace had there; 0 otherwise.
    unsigned origin_index = 0;
    /// Its layout and the master-stack parameters (ADR 012 T1).
    workspace_layout layout = workspace_layout::floating;
    unsigned master_count = 1;
    double master_ratio = 0.55;
};

struct workspace_group {
    bool live = false;
    /// The output's id: a new output in the same slot is a new group.
    unsigned long long key = 0;
    /// Never reused within a run; what the wire keys its group handles by.
    unsigned serial = 0;
    char identifier[k_workspace_identifier_bytes]{};
    /// The connector name ("Virtual-1"), for ids of named workspaces.
    char output_name[32]{};
    lx::workspace_id order[k_workspaces_per_output]{};
    unsigned count = 0;
    /// `settle` activates the workspace with this origin index (0: none pending).
    unsigned pending_active = 0;
};

/// Told when the model moves windows (the window manager updates its records).
struct workspace_sink {
    /// Every window of `from` belongs to `to` now (`from` is going).
    void (*windows_moved)(void* user, lx::workspace_id from, lx::workspace_id to) = nullptr;
    /// Workspace `ws` moved from output `from_slot` to `to_slot` (its windows follow).
    void (*workspace_moved)(void* user, lx::workspace_id ws, int from_slot, int to_slot) = nullptr;
    void* user = nullptr;
};

class workspace_model {
public:
    // ── configuration ──
    /// Applies a new [workspaces] (mode, count, names): every group follows (static count
    /// smaller: the windows of removed workspaces go to the last one kept).
    void configure(const workspace_config& c, const workspace_sink& sink);
    [[nodiscard]] const workspace_config& config() const { return config_; }

    // ── outputs ──
    /// Output `slot` (id `key`, EDID identifier, connector name) is live: its group, made of
    /// the stranded workspaces if any wait, else of the workspaces whose home it is (and,
    /// dynamic, one empty one; static, `count`). Windows that return go to
    /// `home_workspace`; `settle` ends the return. No-op when the group exists for `key`.
    void output_added(unsigned slot, unsigned long long key, const char* identifier,
                      const char* output_name, const workspace_sink& sink);
    /// The workspace at 1-based `index_1based` of the returning output `slot` for a window
    /// that was there: an existing one that came back from that position, else a new one
    /// placed among them by position (static: the one at that index, clamped).
    [[nodiscard]] lx::workspace_id home_workspace(unsigned slot, unsigned index_1based);
    /// The return is over: the workspace that was active there is active again, positions
    /// are forgotten, dynamic invariants restored.
    void settle(unsigned slot);
    /// Output `slot` goes (W.6). `fallback` -1: no output is left; the workspaces strand.
    /// `identifier` non-empty: what is active there is remembered for its return.
    void output_removed(unsigned slot, int fallback, const workspace_sink& sink);
    [[nodiscard]] bool has_group(unsigned slot) const {
        return slot < k_workspace_groups && groups_[slot].live;
    }
    [[nodiscard]] const workspace_group& group(unsigned slot) const;

    // ── queries ──
    [[nodiscard]] const workspace_record* find(lx::workspace_id id) const;
    /// The active workspace of output `slot` (null without a group).
    [[nodiscard]] lx::workspace_id active(unsigned slot) const;
    [[nodiscard]] bool is_active(lx::workspace_id id) const;
    /// The 1-based `index_1based` workspace of `slot`: dynamic, an index past the end is
    /// the last (empty) one, as in niri; static, none.
    [[nodiscard]] lx::workspace_id by_index(unsigned slot, unsigned index_1based) const;
    /// The workspace `dir` (±1) positions away in its group; none at either end (no wrap).
    [[nodiscard]] lx::workspace_id neighbour(lx::workspace_id id, int dir) const;
    /// Every workspace (groups in slot order, each in its order; stranded ones last).
    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (unsigned s = 0; s < k_workspace_groups; ++s)
            if (groups_[s].live)
                for (unsigned i = 0; i < groups_[s].count; ++i)
                    if (const workspace_record* w = find(groups_[s].order[i]))
                        fn(*w);
        for (unsigned i = 0; i < stranded_count_; ++i)
            if (const workspace_record* w = find(stranded_[i]))
                fn(*w);
    }
    [[nodiscard]] unsigned count() const { return used_; }
    /// Bumped by every change a client can see (names, order, state, groups).
    [[nodiscard]] unsigned generation() const { return generation_; }

    // ── operations ──
    /// Makes `id` the active workspace of its output; the one left goes when it is empty
    /// (dynamic). False when it already was, or is unknown or stranded.
    bool activate(lx::workspace_id id);
    void window_added(lx::workspace_id id);
    /// A member left (closed, made sticky, moved): an empty, inactive workspace goes
    /// (dynamic).
    void window_removed(lx::workspace_id id);
    /// ext-workspace `assign`: `id` moves to the end of output `slot`'s list (before the
    /// trailing empty one), its windows with it. Its old output activates a neighbour if it
    /// was active there. False when nothing changed (same output, unknown, full).
    bool assign(lx::workspace_id id, unsigned slot, const workspace_sink& sink);
    void set_focus_memory(lx::workspace_id id, lx::toplevel_id window);
    [[nodiscard]] lx::toplevel_id focus_memory(lx::workspace_id id) const;
    /// A window went: no workspace remembers it.
    void forget_window(lx::toplevel_id window);
    void set_urgent(lx::workspace_id id, bool on);
    /// The user placed `id` (it no longer goes back to an output it was moved off).
    void clear_home(lx::workspace_id id);
    /// [tiling] (T8): the layout and parameters new workspaces start with; with `all`, every
    /// workspace takes them now.
    void set_layout_defaults(const tiling_config& c, bool all);
    /// `id`'s layout and parameters (clamped). False when unknown.
    bool set_layout(lx::workspace_id id, workspace_layout layout, unsigned master_count,
                    double master_ratio);

private:
    [[nodiscard]] workspace_record* find_mut(lx::workspace_id id);
    [[nodiscard]] workspace_record* create(int slot);
    void destroy(lx::workspace_id id);
    /// Takes `id` out of its group's order (or the stranded list).
    void unlink(lx::workspace_id id);
    void insert(unsigned slot, unsigned pos, lx::workspace_id id);
    /// Dynamic: empty inactive workspaces go, except the last; the last is empty. Every
    /// group: positions, names, exactly one active.
    void normalize(unsigned slot);
    void rename(unsigned slot);
    /// Moves every window of `from` into `to` (counts, the sink) and destroys `from`.
    void merge(lx::workspace_id from, lx::workspace_id to, const workspace_sink& sink);
    void changed() { ++generation_; }

    workspace_config config_{};
    workspace_record records_[k_max_workspaces]{};
    bool used_slots_[k_max_workspaces]{};
    unsigned used_ = 0;
    unsigned long long next_id_ = 1;
    workspace_group groups_[k_workspace_groups]{};
    unsigned next_serial_ = 1;
    lx::workspace_id stranded_[k_max_workspaces]{};
    unsigned stranded_count_ = 0;
    /// The stranded workspace that was active (adopted as active by the next output).
    lx::workspace_id stranded_active_{};
    struct gone_output {
        char identifier[k_workspace_identifier_bytes]{};
        /// 1-based position of the workspace that was active there.
        unsigned active_index = 0;
    };
    gone_output gone_[k_gone_outputs]{};
    unsigned gone_next_ = 0;
    tiling_config layout_defaults_{};
    unsigned generation_ = 1;
};

} // namespace lx::compositor

namespace lx::compositor {

namespace {

void copy_text(char* dst, unsigned cap, const char* src) {
    *std::format_to_n(dst, cap - 1, "{}", src ? src : "").out = '\0';
}

} // namespace

const workspace_group& workspace_model::group(unsigned slot) const {
    static const workspace_group k_none{};
    return slot < k_workspace_groups ? groups_[slot] : k_none;
}

workspace_record* workspace_model::find_mut(lx::workspace_id id) {
    if (!id)
        return nullptr;
    for (unsigned i = 0; i < k_max_workspaces; ++i)
        if (used_slots_[i] && records_[i].id == id)
            return &records_[i];
    return nullptr;
}

const workspace_record* workspace_model::find(lx::workspace_id id) const {
    return const_cast<workspace_model*>(this)->find_mut(id);
}

workspace_record* workspace_model::create(int slot) {
    for (unsigned i = 0; i < k_max_workspaces; ++i) {
        if (used_slots_[i])
            continue;
        used_slots_[i] = true;
        ++used_;
        workspace_record& w = records_[i];
        w = {};
        w.id = lx::workspace_id{next_id_++};
        w.output = slot;
        w.layout = layout_defaults_.layout;
        w.master_count = layout_defaults_.master_count;
        w.master_ratio = layout_defaults_.master_ratio;
        changed();
        return &w;
    }
    return nullptr;
}

void workspace_model::destroy(lx::workspace_id id) {
    unlink(id);
    for (unsigned i = 0; i < k_max_workspaces; ++i) {
        if (used_slots_[i] && records_[i].id == id) {
            records_[i] = {};
            used_slots_[i] = false;
            --used_;
            changed();
            return;
        }
    }
}

void workspace_model::unlink(lx::workspace_id id) {
    for (auto& g : groups_) {
        if (!g.live)
            continue;
        for (unsigned i = 0; i < g.count; ++i) {
            if (g.order[i] != id)
                continue;
            for (unsigned j = i + 1; j < g.count; ++j)
                g.order[j - 1] = g.order[j];
            g.order[--g.count] = {};
            changed();
            return;
        }
    }
    for (unsigned i = 0; i < stranded_count_; ++i) {
        if (stranded_[i] != id)
            continue;
        for (unsigned j = i + 1; j < stranded_count_; ++j)
            stranded_[j - 1] = stranded_[j];
        stranded_[--stranded_count_] = {};
        if (stranded_active_ == id)
            stranded_active_ = {};
        return;
    }
}

void workspace_model::insert(unsigned slot, unsigned pos, lx::workspace_id id) {
    workspace_group& g = groups_[slot];
    if (g.count >= k_workspaces_per_output)
        return;
    if (pos > g.count)
        pos = g.count;
    for (unsigned j = g.count; j > pos; --j)
        g.order[j] = g.order[j - 1];
    g.order[pos] = id;
    ++g.count;
    if (workspace_record* w = find_mut(id))
        w->output = static_cast<int>(slot);
    changed();
}

void workspace_model::rename(unsigned slot) {
    workspace_group& g = groups_[slot];
    for (unsigned i = 0; i < g.count; ++i) {
        workspace_record* w = find_mut(g.order[i]);
        if (!w)
            continue;
        char name[k_workspace_name_bytes];
        bool named = false;
        if (!config_.dynamic && i < config_.name_count && config_.names[i][0]) {
            copy_text(name, sizeof(name), config_.names[i]);
            named = true;
        } else {
            *std::format_to_n(name, sizeof(name) - 1, "{}", i + 1).out = '\0';
        }
        if (w->index != i || std::strcmp(w->name, name) != 0 || w->named != named) {
            w->index = i;
            std::memcpy(w->name, name, sizeof(name));
            w->named = named;
            changed();
        }
        w->output = static_cast<int>(slot);
    }
}

void workspace_model::normalize(unsigned slot) {
    if (slot >= k_workspace_groups || !groups_[slot].live)
        return;
    workspace_group& g = groups_[slot];
    if (config_.dynamic) {
        // Empty, inactive and not last: gone (the last one is the trailing empty workspace).
        for (unsigned i = 0; i + 1 < g.count;) {
            const workspace_record* w = find(g.order[i]);
            if (w && w->windows == 0 && !w->active && w->origin_index == 0) {
                destroy(g.order[i]);
                continue;
            }
            ++i;
        }
        // The last is empty: one more when it is not.
        const workspace_record* last = g.count ? find(g.order[g.count - 1]) : nullptr;
        if ((!last || last->windows > 0) && g.count < k_workspaces_per_output) {
            if (workspace_record* w = create(static_cast<int>(slot)))
                insert(slot, g.count, w->id);
        }
    } else {
        // Static: exactly `count` (never fewer; a merge makes more impossible).
        while (g.count < config_.count && g.count < k_workspaces_per_output) {
            workspace_record* w = create(static_cast<int>(slot));
            if (!w)
                break;
            insert(slot, g.count, w->id);
        }
    }
    // Exactly one active: the first when none is.
    bool any = false;
    for (unsigned i = 0; i < g.count; ++i)
        if (const workspace_record* w = find(g.order[i]); w && w->active) {
            if (any) {
                find_mut(g.order[i])->active = false;
                changed();
            }
            any = true;
        }
    if (!any && g.count > 0)
        if (workspace_record* w = find_mut(g.order[0])) {
            w->active = true;
            changed();
        }
    rename(slot);
}

void workspace_model::merge(lx::workspace_id from, lx::workspace_id to,
                            const workspace_sink& sink) {
    workspace_record* f = find_mut(from);
    workspace_record* t = find_mut(to);
    if (!f || !t || from == to)
        return;
    t->windows += f->windows;
    if (f->urgent)
        t->urgent = true;
    if (f->windows > 0 && sink.windows_moved)
        sink.windows_moved(sink.user, from, to);
    destroy(from);
}

void workspace_model::configure(const workspace_config& c, const workspace_sink& sink) {
    config_ = c;
    if (config_.count < 1)
        config_.count = 1;
    if (config_.count > k_workspaces_per_output)
        config_.count = k_workspaces_per_output;
    if (config_.name_count > k_workspaces_per_output)
        config_.name_count = k_workspaces_per_output;
    for (unsigned s = 0; s < k_workspace_groups; ++s) {
        workspace_group& g = groups_[s];
        if (!g.live)
            continue;
        if (!config_.dynamic) {
            // A smaller count: the windows of the workspaces past it go to the last one kept,
            // and the active one with them when it was among those.
            while (g.count > config_.count) {
                const lx::workspace_id gone = g.order[g.count - 1];
                const lx::workspace_id keep = g.order[config_.count - 1];
                const workspace_record* w = find(gone);
                const bool was_active = w && w->active;
                merge(gone, keep, sink);
                if (was_active)
                    if (workspace_record* k = find_mut(keep)) {
                        k->active = true;
                        changed();
                    }
            }
        }
        normalize(s);
    }
    changed();
}

void workspace_model::output_added(unsigned slot, unsigned long long key, const char* identifier,
                                   const char* output_name, const workspace_sink& sink) {
    if (slot >= k_workspace_groups)
        return;
    workspace_group& g = groups_[slot];
    if (g.live && g.key == key)
        return;
    if (g.live) // a different output reused the slot without the old one going: drop it
        output_removed(slot, -1, sink);
    g = {};
    g.live = true;
    g.key = key;
    g.serial = next_serial_++;
    copy_text(g.identifier, sizeof(g.identifier), identifier);
    copy_text(g.output_name, sizeof(g.output_name), output_name);
    changed();

    if (stranded_count_ > 0) {
        // Taken off the stranded list first: merge() → destroy() → unlink() edits that list,
        // and walking it by index while it shifts would skip every other overflow entry.
        lx::workspace_id waiting[k_max_workspaces];
        const unsigned n = stranded_count_;
        const lx::workspace_id was_active = stranded_active_;
        for (unsigned i = 0; i < n; ++i) {
            waiting[i] = stranded_[i];
            stranded_[i] = {};
        }
        stranded_count_ = 0;
        stranded_active_ = {};
        // The workspaces that waited for an output, in their order, the active one active.
        unsigned i = 0;
        for (; i < n && g.count < k_workspaces_per_output; ++i) {
            g.order[g.count++] = waiting[i];
            if (workspace_record* w = find_mut(waiting[i])) {
                w->output = static_cast<int>(slot);
                w->active = waiting[i] == was_active;
            }
        }
        // More than fit: merged into the last, which is shown when one of them was.
        const lx::workspace_id last = g.order[g.count - 1];
        for (; i < n; ++i) {
            if (waiting[i] == was_active) {
                for (unsigned j = 0; j < g.count; ++j)
                    if (workspace_record* w = find_mut(g.order[j]))
                        w->active = g.order[j] == last;
            }
            merge(waiting[i], last, sink);
        }
        changed();
        normalize(slot);
        return;
    }

    // Its own workspaces come back (dynamic: they were appended to another output), ordered
    // by the position they had here.
    if (g.identifier[0]) {
        lx::workspace_id back[k_workspaces_per_output];
        unsigned n = 0;
        for (unsigned i = 0; i < k_max_workspaces && n < k_workspaces_per_output; ++i) {
            if (!used_slots_[i] || std::strcmp(records_[i].home, g.identifier) != 0)
                continue;
            back[n++] = records_[i].id;
        }
        std::sort(back, back + n, [&](lx::workspace_id a, lx::workspace_id b) {
            return find(a)->home_index < find(b)->home_index;
        });
        for (unsigned i = 0; i < n; ++i) {
            workspace_record* w = find_mut(back[i]);
            const int from = w->output;
            const bool was_active = w->active;
            const unsigned origin = w->home_index;
            unlink(back[i]);
            w->active = false;
            w->home[0] = '\0';
            w->home_index = 0;
            w->origin_index = origin > 0 ? origin : 1;
            g.order[g.count++] = back[i];
            w->output = static_cast<int>(slot);
            if (from >= 0 && static_cast<unsigned>(from) < k_workspace_groups &&
                groups_[from].live) {
                if (was_active && groups_[from].count > 0)
                    if (workspace_record* a = find_mut(groups_[from].order[0]))
                        a->active = true;
                normalize(static_cast<unsigned>(from));
            }
            if (sink.workspace_moved)
                sink.workspace_moved(sink.user, back[i], from, static_cast<int>(slot));
        }
        for (unsigned i = 0; i < k_gone_outputs; ++i) {
            if (gone_[i].identifier[0] && std::strcmp(gone_[i].identifier, g.identifier) == 0) {
                g.pending_active = gone_[i].active_index;
                gone_[i] = {};
            }
        }
    }
    if (g.count == 0 && config_.dynamic) {
        if (workspace_record* w = create(static_cast<int>(slot)))
            g.order[g.count++] = w->id;
    }
    // Static: `count` of them, by position (normalize fills up).
    normalize(slot);
}

lx::workspace_id workspace_model::home_workspace(unsigned slot, unsigned index_1based) {
    if (slot >= k_workspace_groups || !groups_[slot].live)
        return {};
    workspace_group& g = groups_[slot];
    if (index_1based == 0)
        index_1based = 1;
    if (!config_.dynamic) {
        const unsigned i = index_1based <= g.count ? index_1based - 1 : g.count - 1;
        if (workspace_record* w = g.count ? find_mut(g.order[i]) : nullptr) {
            if (w->origin_index == 0)
                w->origin_index = i + 1;
            return w->id;
        }
        return {};
    }
    unsigned pos = g.count;
    for (unsigned i = 0; i < g.count; ++i) {
        const workspace_record* w = find(g.order[i]);
        if (!w || w->origin_index == 0)
            continue;
        if (w->origin_index == index_1based)
            return w->id;
        if (w->origin_index > index_1based && pos == g.count)
            pos = i;
    }
    // Before the trailing empty one (which has no origin) when it comes last.
    if (pos == g.count && g.count > 0) {
        const workspace_record* last = find(g.order[g.count - 1]);
        if (last && last->origin_index == 0 && last->windows == 0)
            pos = g.count - 1;
    }
    if (g.count >= k_workspaces_per_output) {
        const workspace_record* w = find(g.order[g.count - 1]);
        return w ? w->id : lx::workspace_id{};
    }
    workspace_record* w = create(static_cast<int>(slot));
    if (!w)
        return {};
    w->origin_index = index_1based;
    insert(slot, pos, w->id);
    rename(slot);
    return w->id;
}

void workspace_model::settle(unsigned slot) {
    if (slot >= k_workspace_groups || !groups_[slot].live)
        return;
    workspace_group& g = groups_[slot];
    if (g.pending_active) {
        lx::workspace_id want{};
        for (unsigned i = 0; i < g.count; ++i)
            if (const workspace_record* w = find(g.order[i]); w && w->origin_index == g.pending_active)
                want = w->id;
        if (want) {
            for (unsigned i = 0; i < g.count; ++i)
                if (workspace_record* w = find_mut(g.order[i]))
                    w->active = w->id == want;
            changed();
        }
        g.pending_active = 0;
    }
    for (unsigned i = 0; i < g.count; ++i)
        if (workspace_record* w = find_mut(g.order[i]))
            w->origin_index = 0;
    normalize(slot);
}

void workspace_model::output_removed(unsigned slot, int fallback, const workspace_sink& sink) {
    if (slot >= k_workspace_groups || !groups_[slot].live)
        return;
    workspace_group& g = groups_[slot];
    if (fallback >= 0 && (static_cast<unsigned>(fallback) >= k_workspace_groups ||
                          !groups_[fallback].live || static_cast<unsigned>(fallback) == slot))
        fallback = -1;
    unsigned active_pos = 0;
    for (unsigned i = 0; i < g.count; ++i)
        if (const workspace_record* w = find(g.order[i]); w && w->active)
            active_pos = i + 1;
    if (g.identifier[0]) {
        // Remembered for its return (the oldest entry gives way).
        unsigned at = k_gone_outputs;
        for (unsigned i = 0; i < k_gone_outputs; ++i)
            if (std::strcmp(gone_[i].identifier, g.identifier) == 0)
                at = i;
        if (at == k_gone_outputs)
            at = gone_next_++ % k_gone_outputs;
        copy_text(gone_[at].identifier, sizeof(gone_[at].identifier), g.identifier);
        gone_[at].active_index = active_pos;
    }
    lx::workspace_id order[k_workspaces_per_output];
    const unsigned n = g.count;
    for (unsigned i = 0; i < n; ++i)
        order[i] = g.order[i];
    char identifier[k_workspace_identifier_bytes];
    copy_text(identifier, sizeof(identifier), g.identifier);
    g = {};
    changed();

    if (fallback < 0) {
        // Nowhere to go: they wait for the next output, as the windows do.
        for (unsigned i = 0; i < n && stranded_count_ < k_max_workspaces; ++i) {
            stranded_[stranded_count_++] = order[i];
            if (workspace_record* w = find_mut(order[i])) {
                if (w->active)
                    stranded_active_ = w->id;
                w->output = -1;
            }
        }
        return;
    }
    const unsigned fb = static_cast<unsigned>(fallback);
    for (unsigned i = 0; i < n; ++i) {
        workspace_record* w = find_mut(order[i]);
        if (!w)
            continue;
        w->output = -1;
        if (w->windows == 0) {
            destroy(w->id);
            continue;
        }
        if (w->active) {
            // Visible windows stay visible: they join what the fallback shows.
            merge(w->id, active(fb), sink);
            continue;
        }
        if (!config_.dynamic) {
            // Static: into the fallback's workspace at the same position.
            workspace_group& f = groups_[fb];
            const unsigned at = i < f.count ? i : f.count - 1;
            merge(w->id, f.order[at], sink);
            continue;
        }
        workspace_group& f = groups_[fb];
        if (f.count >= k_workspaces_per_output) {
            merge(w->id, active(fb), sink);
            continue;
        }
        if (!w->home[0]) {
            copy_text(w->home, sizeof(w->home), identifier);
            w->home_index = i + 1;
        }
        // Before the trailing empty one.
        unsigned pos = f.count;
        if (pos > 0) {
            const workspace_record* last = find(f.order[pos - 1]);
            if (last && last->windows == 0 && !last->active)
                --pos;
        }
        insert(fb, pos, w->id);
    }
    normalize(fb);
}

lx::workspace_id workspace_model::active(unsigned slot) const {
    if (slot >= k_workspace_groups || !groups_[slot].live)
        return {};
    const workspace_group& g = groups_[slot];
    for (unsigned i = 0; i < g.count; ++i)
        if (const workspace_record* w = find(g.order[i]); w && w->active)
            return w->id;
    return g.count ? g.order[0] : lx::workspace_id{};
}

bool workspace_model::is_active(lx::workspace_id id) const {
    // A stranded workspace keeps its flag: what was shown stays shown while an output
    // configuration replaces the last output.
    const workspace_record* w = find(id);
    return w && w->active;
}

lx::workspace_id workspace_model::by_index(unsigned slot, unsigned index_1based) const {
    if (slot >= k_workspace_groups || !groups_[slot].live || index_1based == 0)
        return {};
    const workspace_group& g = groups_[slot];
    if (index_1based <= g.count)
        return g.order[index_1based - 1];
    return config_.dynamic && g.count ? g.order[g.count - 1] : lx::workspace_id{};
}

lx::workspace_id workspace_model::neighbour(lx::workspace_id id, int dir) const {
    const workspace_record* w = find(id);
    if (!w || w->output < 0 || dir == 0)
        return {};
    const workspace_group& g = groups_[static_cast<unsigned>(w->output)];
    const long long at = static_cast<long long>(w->index) + (dir > 0 ? 1 : -1);
    if (at < 0 || at >= static_cast<long long>(g.count))
        return {};
    return g.order[static_cast<unsigned>(at)];
}

bool workspace_model::activate(lx::workspace_id id) {
    workspace_record* w = find_mut(id);
    if (!w || w->output < 0 || w->active)
        return false;
    const unsigned slot = static_cast<unsigned>(w->output);
    workspace_group& g = groups_[slot];
    for (unsigned i = 0; i < g.count; ++i)
        if (workspace_record* o = find_mut(g.order[i]))
            o->active = o->id == id;
    changed();
    normalize(slot);
    return true;
}

void workspace_model::window_added(lx::workspace_id id) {
    workspace_record* w = find_mut(id);
    if (!w)
        return;
    ++w->windows;
    changed();
    if (w->output >= 0)
        normalize(static_cast<unsigned>(w->output));
}

void workspace_model::window_removed(lx::workspace_id id) {
    workspace_record* w = find_mut(id);
    if (!w || w->windows == 0)
        return;
    --w->windows;
    changed();
    if (w->output >= 0)
        normalize(static_cast<unsigned>(w->output));
}

bool workspace_model::assign(lx::workspace_id id, unsigned slot, const workspace_sink& sink) {
    workspace_record* w = find_mut(id);
    if (!w || w->output < 0 || slot >= k_workspace_groups || !groups_[slot].live ||
        static_cast<unsigned>(w->output) == slot ||
        groups_[slot].count >= k_workspaces_per_output)
        return false;
    const unsigned from = static_cast<unsigned>(w->output);
    // Its old output shows a neighbour now (the previous one, else the next).
    if (w->active) {
        lx::workspace_id next = neighbour(id, -1);
        if (!next)
            next = neighbour(id, 1);
        w->active = false;
        if (workspace_record* n = find_mut(next))
            n->active = true;
    }
    unlink(id);
    w->home[0] = '\0';
    w->home_index = 0;
    workspace_group& g = groups_[slot];
    unsigned pos = g.count;
    if (pos > 0) {
        const workspace_record* last = find(g.order[pos - 1]);
        if (last && last->windows == 0 && !last->active && config_.dynamic)
            --pos;
    }
    insert(slot, pos, id);
    if (sink.workspace_moved)
        sink.workspace_moved(sink.user, id, static_cast<int>(from), static_cast<int>(slot));
    normalize(from);
    normalize(slot);
    return true;
}

void workspace_model::set_focus_memory(lx::workspace_id id, lx::toplevel_id window) {
    if (workspace_record* w = find_mut(id))
        w->focus_memory = window;
}

lx::toplevel_id workspace_model::focus_memory(lx::workspace_id id) const {
    const workspace_record* w = find(id);
    return w ? w->focus_memory : lx::toplevel_id{};
}

void workspace_model::forget_window(lx::toplevel_id window) {
    for (unsigned i = 0; i < k_max_workspaces; ++i)
        if (used_slots_[i] && records_[i].focus_memory == window)
            records_[i].focus_memory = {};
}

void workspace_model::set_urgent(lx::workspace_id id, bool on) {
    workspace_record* w = find_mut(id);
    if (!w || w->urgent == on)
        return;
    w->urgent = on;
    changed();
}

void workspace_model::clear_home(lx::workspace_id id) {
    if (workspace_record* w = find_mut(id)) {
        w->home[0] = '\0';
        w->home_index = 0;
    }
}

void workspace_model::set_layout_defaults(const tiling_config& c, bool all) {
    layout_defaults_ = c;
    layout_defaults_.master_count = std::min(c.master_count, k_master_count_max);
    layout_defaults_.master_ratio = std::clamp(c.master_ratio, k_master_ratio_min,
                                               k_master_ratio_max);
    if (!all)
        return;
    for (unsigned i = 0; i < k_max_workspaces; ++i) {
        if (!used_slots_[i])
            continue;
        records_[i].layout = layout_defaults_.layout;
        records_[i].master_count = layout_defaults_.master_count;
        records_[i].master_ratio = layout_defaults_.master_ratio;
    }
}

bool workspace_model::set_layout(lx::workspace_id id, workspace_layout layout,
                                 unsigned master_count, double master_ratio) {
    workspace_record* w = find_mut(id);
    if (!w)
        return false;
    w->layout = layout;
    w->master_count = std::min(master_count, k_master_count_max);
    w->master_ratio = std::clamp(master_ratio, k_master_ratio_min, k_master_ratio_max);
    return true;
}

} // namespace lx::compositor
