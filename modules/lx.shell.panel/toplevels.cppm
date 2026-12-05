module;

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>

#include <unistd.h>

#include <wayland-client.h>
#ifdef LUMEN_PROTOCOL_WLR_FOREIGN_TOPLEVEL_MANAGEMENT_UNSTABLE_V1
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#define LUMEN_PANEL_FOREIGN_TOPLEVEL 1
#endif
#ifdef LUMEN_PROTOCOL_ZLM_PANEL_V1
#include "zlm_panel_v1-client-protocol.h"
#define LUMEN_PANEL_ZLM 1
#endif

import lx.foundation;
import lx.trace;
import lx.wayland.client;

export module lx.shell.panel:toplevels;

import std;

export namespace lx::panel {

inline constexpr lx::trace::category log_toplevels{"panel.toplevels"};

/// The window table's fixed capacity (§3.5, as the shell's task model's 256).
inline constexpr unsigned k_max_toplevels = 256;
/// zlm_panel_v1.toplevel_flag bits, the names the table speaks.
enum toplevel_flag : unsigned {
    tl_not_responding = 0x1,
    tl_demands_attention = 0x2,
    tl_sticky = 0x4,
    tl_modal = 0x8,
};
/// zwlr_foreign_toplevel_handle_v1.state bits (v3).
enum wlr_state : unsigned {
    wlr_activated = 1u << 0,
    wlr_minimized = 1u << 1,
    wlr_maximized = 1u << 2,
    wlr_fullscreen = 1u << 3,
};
inline constexpr unsigned k_title_bytes = 128;
inline constexpr unsigned k_app_id_bytes = 96;
inline constexpr unsigned k_icon_name_bytes = 128;
inline constexpr unsigned k_max_outputs = 16;

/// One window of the session (§2.1–§2.2): its wlr handle and its zlm facts. Text lives here
/// — member storage — because a retained text block reads it at the next reconcile (§3.5);
/// a stack buffer would dangle.
struct toplevel_record {
    bool used = false;
    /// The client's zwlr_foreign_toplevel_handle_v1 (the table's key; opaque here).
    void* handle = nullptr;
    /// The window's place in creation order across the manager (zlm_panel_v1.created's seq,
    /// 1 for the first). 0 while the zlm batch has not named it yet.
    unsigned seq = 0;
    char title[k_title_bytes]{};
    char app_id[k_app_id_bytes]{};
    char icon_name[k_icon_name_bytes]{};
    /// zlm toplevel_flag bits (attention, not responding, sticky, modal).
    unsigned zlm_flags = 0;
    /// wlr state bits (activated, minimized, maximized, fullscreen).
    unsigned wlr_flags = 0;
    /// The workspace the window belongs to (the client's ext_workspace_handle_v1; null:
    /// sticky or unknown).
    void* workspace = nullptr;
    /// The wl_outputs the window is on, as a mask over the display's output slots.
    std::uint32_t outputs = 0;
    /// The label/icon revisions a cell compares to redraw one entry.
    unsigned label_rev = 0;
    unsigned icon_rev = 0;
    /// Its wlr initial state batch has closed (the handle's done arrived).
    bool wlr_done = false;
};

/// What happened to the table since the last drain (the strip redraws from it).
enum table_change : unsigned {
    table_none = 0,
    /// A window entered or left: the arrangement changes, the strip repaints whole.
    table_list = 1u << 0,
    /// A listed window's facts changed (title, flags, icon, workspace, states).
    table_facts = 1u << 1,
    /// The initial state became whole (the done barrier opened): the strip may draw.
    table_synced = 1u << 2,
};

/// The window table (§2.1–§2.2, §3.5): fixed capacity 256, overflow_action warn-and-drop
/// (a window past the cap is logged and ignored — never silent growth, never a shrink of
/// the table), creation order by zlm's seq, and the done barrier: `synced()` turns true
/// when the zlm bind dump closed (its done, sent even with zero windows) and every wlr
/// handle known by then reported its initial state done — until then the strip draws
/// nothing. Pure: the wire side (:toplevels' client) feeds it; the tests drive it directly.
class toplevel_table {
public:
    toplevel_table() = default;

    /// The change bits since the last drain (draining does not clear `synced()`).
    unsigned drain_changes() {
        const unsigned c = changes_;
        changes_ = table_none;
        return c;
    }
    [[nodiscard]] unsigned pending_changes() const { return changes_; }

    // ── the wlr side ──

    /// A zwlr_foreign_toplevel_handle_v1 was introduced (the manager's `toplevel` event).
    /// The slot it took, or ~0u (the table is full: warn and drop).
    [[nodiscard]] unsigned wlr_add(void* handle) {
        if (!handle || find(handle) != ~0u)
            return find(handle);
        const int slot = take_slot();
        if (slot < 0) {
            ++dropped_;
            log_toplevels.warn("window table full ({}): window dropped", k_max_toplevels);
            return ~0u;
        }
        toplevel_record& r = records_[static_cast<unsigned>(slot)];
        r = toplevel_record{};
        r.used = true;
        r.handle = handle;
        ++count_;
        // Its initial batch is open until the handle's done.
        ++initial_pending_;
        changes_ |= table_list;
        return static_cast<unsigned>(slot);
    }

    /// The handle goes (its `closed` event, or the manager's `finished`).
    void wlr_remove(void* handle) {
        const unsigned slot = find(handle);
        if (slot == ~0u)
            return;
        toplevel_record& r = records_[slot];
        if (!r.wlr_done && initial_pending_ > 0)
            --initial_pending_;
        r = toplevel_record{};
        --count_;
        changes_ |= table_list;
        renumber_seq();
        settle_synced();
    }

    void wlr_title(void* handle, const char* title) {
        const unsigned slot = find(handle);
        toplevel_record* r = slot == ~0u ? nullptr : &records_[slot];
        if (!r || !title)
            return;
        if (std::strcmp(r->title, title) == 0)
            return;
        // The initial fill is not a revision (the shell's model is born with its snapshot
        // title; a change after it is).
        const bool first = r->title[0] == '\0';
        bounded_copy(r->title, sizeof(r->title), title);
        if (!first) {
            ++r->label_rev;
            ++label_revs_[slot];
        }
        changes_ |= table_facts;
    }

    void wlr_app_id(void* handle, const char* app_id) {
        const unsigned slot = find(handle);
        toplevel_record* r = slot == ~0u ? nullptr : &records_[slot];
        if (!r || !app_id)
            return;
        if (std::strcmp(r->app_id, app_id) == 0)
            return;
        const bool first = r->app_id[0] == '\0';
        bounded_copy(r->app_id, sizeof(r->app_id), app_id);
        if (!first) {
            ++r->label_rev;
            ++label_revs_[slot];
        }
        changes_ |= table_facts;
    }

    void wlr_output_enter(void* handle, unsigned output_slot) {
        toplevel_record* r = record_of(handle);
        if (!r || output_slot >= k_max_outputs || (r->outputs & (1u << output_slot)))
            return;
        r->outputs |= 1u << output_slot;
        changes_ |= table_facts;
    }

    void wlr_output_leave(void* handle, unsigned output_slot) {
        toplevel_record* r = record_of(handle);
        if (!r || output_slot >= k_max_outputs || !(r->outputs & (1u << output_slot)))
            return;
        r->outputs &= ~(1u << output_slot);
        changes_ |= table_facts;
    }

    void wlr_state(void* handle, unsigned state) {
        toplevel_record* r = record_of(handle);
        if (!r || r->wlr_flags == state)
            return;
        r->wlr_flags = state;
        changes_ |= table_facts;
    }

    /// The handle's initial batch closed (its `done`): one step of the barrier.
    void wlr_done(void* handle) {
        toplevel_record* r = record_of(handle);
        if (!r || r->wlr_done)
            return;
        r->wlr_done = true;
        if (initial_pending_ > 0)
            --initial_pending_;
        settle_synced();
    }

    /// The manager is finished (the compositor stops serving it): the table empties and the
    /// strip has nothing to list.
    void wlr_finished() {
        if (count_ == 0 && initial_pending_ == 0)
            return;
        for (toplevel_record& r : records_)
            r = toplevel_record{};
        count_ = 0;
        initial_pending_ = 0;
        changes_ |= table_list;
        renumber_seq();
        settle_synced();
    }

    // ── the zlm side ──

    /// zlm_panel_v1.created: the window's zlm facts begin; `seq` is its creation order.
    void zlm_created(void* handle, unsigned seq) {
        toplevel_record* r = record_of(handle);
        if (!r)
            return; // the manager never names a handle it did not introduce
        r->seq = seq;
        changes_ |= table_facts;
    }

    void zlm_flags(void* handle, unsigned flags) {
        toplevel_record* r = record_of(handle);
        if (!r || r->zlm_flags == flags)
            return;
        r->zlm_flags = flags;
        changes_ |= table_facts;
    }

    void zlm_icon(void* handle, const char* name) {
        const unsigned slot = find(handle);
        toplevel_record* r = slot == ~0u ? nullptr : &records_[slot];
        if (!r)
            return;
        const bool first = r->icon_name[0] == '\0';
        bounded_copy(r->icon_name, sizeof(r->icon_name), name ? name : "");
        if (!first) {
            ++r->icon_rev;
            ++icon_revs_[slot];
        }
        changes_ |= table_facts;
    }

    /// zlm_panel_v1.icon_buffer: `fd` is a sealed memfd of one icon pixel buffer. Phase 2
    /// resolves icons by name (the client prefers the name; the fallback to buffers lands
    /// with phase 3's icon work), so the buffer is noted and the fd closed — the compositor
    /// sealed it, closing the fd keeps nothing alive.
    void zlm_icon_buffer(void* handle, int fd, int size, int scale) {
        (void)handle;
        (void)size;
        (void)scale;
        if (fd >= 0)
            ::close(fd);
    }

    void zlm_icon_done(void* handle) {
        toplevel_record* r = record_of(handle);
        if (r)
            changes_ |= table_facts;
    }

    void zlm_workspace(void* handle, void* workspace) {
        toplevel_record* r = record_of(handle);
        if (!r || r->workspace == workspace)
            return;
        r->workspace = workspace;
        changes_ |= table_facts;
    }

    /// zlm_panel_v1.done: the bind dump (or a later batch) closed. With every wlr handle
    /// known by then complete, the barrier opens: the strip may draw.
    void zlm_done() {
        zlm_done_ = true;
        settle_synced();
    }

    /// The zlm object is gone (the compositor stopped): the barrier closes again.
    void zlm_finished() {
        zlm_done_ = false;
        synced_ = false;
        changes_ |= table_synced;
    }

    /// Resets the whole table (records, revisions, barrier) for a fresh bind after global
    /// removal.
    void reset() {
        for (toplevel_record& r : records_)
            r = toplevel_record{};
        for (unsigned& rev : label_revs_)
            rev = 0;
        for (unsigned& rev : icon_revs_)
            rev = 0;
        count_ = 0;
        initial_pending_ = 0;
        zlm_done_ = false;
        synced_ = false;
        changes_ |= table_list | table_synced;
    }

    // ── queries ──

    /// The done barrier (§2.2): both initial dumps are whole — the zlm bind dump's done
    /// arrived and every wlr handle known at that point reported its initial done. Until
    /// this is true the strip draws nothing.
    [[nodiscard]] bool synced() const { return synced_; }
    [[nodiscard]] unsigned count() const { return count_; }
    [[nodiscard]] unsigned dropped() const { return dropped_; }
    [[nodiscard]] const toplevel_record* record(unsigned slot) const {
        return slot < k_max_toplevels && records_[slot].used ? &records_[slot] : nullptr;
    }
    /// Label revisions per slot (a solver's `task_view` reads them as one array; a slot's
    /// entry bumps its own).
    [[nodiscard]] const unsigned* label_revs() const { return label_revs_; }
    /// Icon revisions per slot.
    [[nodiscard]] const unsigned* icon_revs() const { return icon_revs_; }
    [[nodiscard]] const toplevel_record* by_handle(void* handle) const {
        const unsigned slot = find(handle);
        return slot == ~0u ? nullptr : &records_[slot];
    }
    [[nodiscard]] unsigned slot_of(void* handle) const { return find(handle); }

    /// The windows in creation order (seq), their slots into `out` (at most `cap`); returns
    /// how many. Windows the zlm dump has not named yet sort last, by slot.
    unsigned ordered(unsigned* out, unsigned cap) const {
        unsigned n = 0;
        unsigned pending[k_max_toplevels];
        unsigned np = 0;
        for (unsigned i = 0; i < k_max_toplevels && n < cap; ++i) {
            const toplevel_record& r = records_[i];
            if (!r.used)
                continue;
            if (r.seq != 0) {
                out[n++] = i;
                continue;
            }
            pending[np++] = i;
        }
        if (n < cap)
            for (unsigned i = 0; i < np && n < cap; ++i)
                out[n++] = pending[i];
        // Insertion sort by seq (a window's slot is stable while it lives; a change
        // re-sorts at most a run of moved rows).
        for (unsigned i = 1; i < n; ++i) {
            const unsigned s = out[i];
            unsigned j = i;
            while (j > 0 && records_[out[j - 1]].seq != 0 &&
                   (records_[s].seq == 0 || records_[out[j - 1]].seq > records_[s].seq)) {
                out[j] = out[j - 1];
                --j;
            }
            out[j] = s;
        }
        return n;
    }

private:
    [[nodiscard]] int take_slot() {
        for (unsigned i = 0; i < k_max_toplevels; ++i)
            if (!records_[i].used)
                return static_cast<int>(i);
        return -1;
    }
    [[nodiscard]] unsigned find(void* handle) const {
        if (!handle)
            return ~0u;
        for (unsigned i = 0; i < k_max_toplevels; ++i)
            if (records_[i].used && records_[i].handle == handle)
                return i;
        return ~0u;
    }
    [[nodiscard]] toplevel_record* record_of(void* handle) {
        const unsigned slot = find(handle);
        return slot == ~0u ? nullptr : &records_[slot];
    }
    void settle_synced() {
        const bool now = zlm_done_ && initial_pending_ == 0;
        if (now != synced_) {
            synced_ = now;
            if (now)
                changes_ |= table_synced;
        }
    }
    /// After a removal the seqs keep their order (1-based across the manager); the rows
    /// stay as they are — order is by seq value, not by row.
    void renumber_seq() {}

    static void bounded_copy(char* dst, std::size_t cap, const char* src) {
        const std::size_t len = std::strlen(src);
        const std::size_t n = len < cap - 1 ? len : cap - 1;
        std::memcpy(dst, src, n);
        dst[n] = '\0';
    }

    toplevel_record records_[k_max_toplevels]{};
    /// The revisions per slot, as one array (the solver's `task_view` reads them flat).
    unsigned label_revs_[k_max_toplevels]{};
    unsigned icon_revs_[k_max_toplevels]{};
    unsigned count_ = 0;
    unsigned dropped_ = 0;
    /// Handles whose wlr initial batch is still open.
    unsigned initial_pending_ = 0;
    bool zlm_done_ = false;
    bool synced_ = false;
    unsigned changes_ = table_none;
};

/// The session facts that ride the same zlm_panel_v1 object (§2.2), handed to the owner:
/// capture state, the configuration (the fd is the caller's to read and close), and the
/// configuration report.
struct panel_session_sink {
    void (*capture)(bool active, void* user) = nullptr;
    /// The effective configuration bytes of a generation (a sealed memfd; the caller reads
    /// and closes it).
    void (*config)(int fd, unsigned size, unsigned generation, void* user) = nullptr;
    void (*config_diagnostic)(unsigned generation, unsigned severity, const char* file,
                              unsigned line, const char* key, const char* text,
                              void* user) = nullptr;
    void (*config_done)(unsigned generation, bool applied, unsigned errors, unsigned warnings,
                        void* user) = nullptr;
    /// The done barrier opened: the initial state is whole, the strips may draw.
    void (*synced)(void* user) = nullptr;
    void* user = nullptr;
};

/// The wire side (§2.1–§2.2): binds zwlr_foreign_toplevel_manager_v1 (v3) and zlm_panel_v1
/// (v1) on one connection, feeds the table, and hands the session events to the sink.
/// Requests (activate, close) go through the window's handle; hold_exclusive_zones and
/// logout are the owner's (:app sends them over the same object — `zlm()`).
class toplevel_client {
public:
    toplevel_client() = default;
    ~toplevel_client();
    toplevel_client(const toplevel_client&) = delete;
    toplevel_client& operator=(const toplevel_client&) = delete;

    /// Binds both globals (wl_registry*, their registry names and versions) on `display`'s
    /// connection — its output table names the outputs the handles enter. The zlm dump
    /// arrives with the next dispatch. Without the protocols' glue: false, logged.
    [[nodiscard]] bool bind(lx::wayland::display& display, void* registry, unsigned zlm_name,
                            unsigned zlm_version, unsigned wlr_name, unsigned wlr_version,
                            panel_session_sink sink);

    void destroy();
    /// Detaches without protocol calls: the connection is already gone (a
    /// client_.connect() that failed after on_global bound these), the proxies went with
    /// the freed display and destroying them again is the recorded lumen-panel-blur-fix
    /// UAF. The destructor's destroy() then finds them null.
    void forget();
    [[nodiscard]] bool bound() const { return manager_ != nullptr; }
    [[nodiscard]] toplevel_table& table() { return table_; }
    [[nodiscard]] const toplevel_table& table() const { return table_; }

    /// zlm_panel_v1* (hold_exclusive_zones and logout go through it), null unbound.
    [[nodiscard]] void* zlm() const { return zlm_ ? static_cast<void*>(zlm_) : nullptr; }

    /// Asks the compositor to activate the window (raise, unminimize, switch workspace —
    /// the wlr `activate` path, §2.1's first property).
    void activate(unsigned slot, void* seat);
    /// Asks the compositor to close the window.
    void close(unsigned slot);

    /// The manager's `finished` ran: the object is gone (the listener destroys it).
    void manager_gone() { manager_ = nullptr; }
    /// The zlm object's reply to destroy ran.
    void zlm_gone() { zlm_ = nullptr; }

    /// The display's output slot of a wl_output* the handle entered (the owner maps it;
    /// ~0u unknown).
    [[nodiscard]] unsigned output_slot(void* output) const {
        return display_ ? display_->output_slot(output) : ~0u;
    }

    /// The client a listener's data word carries.
    static toplevel_client& self(void* data) { return *static_cast<toplevel_client*>(data); }

    /// The session sink, as the wire thunks reach it (private members, one friend).
    struct dispatch {
        static void capture(toplevel_client& c, bool active) {
            if (c.sink_.capture)
                c.sink_.capture(active, c.sink_.user);
        }
        static void config(toplevel_client& c, int fd, unsigned size, unsigned generation) {
            if (c.sink_.config)
                c.sink_.config(fd, size, generation, c.sink_.user);
            else
                ::close(fd);
        }
        static void diagnostic(toplevel_client& c, unsigned generation, unsigned severity,
                               const char* file, unsigned line, const char* key, const char* text) {
            if (c.sink_.config_diagnostic)
                c.sink_.config_diagnostic(generation, severity, file, line, key, text,
                                          c.sink_.user);
        }
        static void done_report(toplevel_client& c, unsigned generation, bool applied,
                                unsigned errors, unsigned warnings) {
            if (c.sink_.config_done)
                c.sink_.config_done(generation, applied, errors, warnings, c.sink_.user);
        }
        static void synced(toplevel_client& c) { c.sink_synced(); }
    };
    friend struct dispatch;

private:
    void sink_synced();

    lx::wayland::display* display_ = nullptr;

    toplevel_table table_{};
    panel_session_sink sink_{};
    void* registry_ = nullptr;
#ifdef LUMEN_PANEL_ZLM
    zlm_panel_v1* zlm_ = nullptr;
#else
    void* zlm_ = nullptr;
#endif
#ifdef LUMEN_PANEL_FOREIGN_TOPLEVEL
    zwlr_foreign_toplevel_manager_v1* manager_ = nullptr;
#else
    void* manager_ = nullptr;
#endif
    bool sink_synced_ = false;
};

} // namespace lx::panel

// ── the wire side (listeners and requests) ──────────────────────────────────

#ifdef LUMEN_PANEL_FOREIGN_TOPLEVEL
namespace {

namespace panel = lx::panel;

// The thunks first (the listener tables name them), the tables after (the thunks install
// the handle table on every new handle).
void toplevel_manager_handle(void* data, zwlr_foreign_toplevel_manager_v1*,
                             zwlr_foreign_toplevel_handle_v1* h);
void toplevel_manager_finished(void* data, zwlr_foreign_toplevel_manager_v1* m);
void toplevel_title(void* data, zwlr_foreign_toplevel_handle_v1* h, const char* title);
void toplevel_app_id(void* data, zwlr_foreign_toplevel_handle_v1* h, const char* app_id);
void toplevel_output_enter(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_output* output);
void toplevel_output_leave(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_output* output);
void toplevel_state(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_array* states);
void toplevel_handle_done(void* data, zwlr_foreign_toplevel_handle_v1* h);
void toplevel_closed(void* data, zwlr_foreign_toplevel_handle_v1* h);
void toplevel_parent(void* data, zwlr_foreign_toplevel_handle_v1* h,
                     zwlr_foreign_toplevel_handle_v1* parent);

const zwlr_foreign_toplevel_handle_v1_listener k_handle_listener = {
    .title = toplevel_title,
    .app_id = toplevel_app_id,
    .output_enter = toplevel_output_enter,
    .output_leave = toplevel_output_leave,
    .state = toplevel_state,
    .done = toplevel_handle_done,
    .closed = toplevel_closed,
    .parent = toplevel_parent,
};

const zwlr_foreign_toplevel_manager_v1_listener k_manager_listener = {
    .toplevel = toplevel_manager_handle,
    .finished = toplevel_manager_finished,
};

void toplevel_manager_handle(void* data, zwlr_foreign_toplevel_manager_v1*,
                             zwlr_foreign_toplevel_handle_v1* h) {
    auto& c = lx::panel::toplevel_client::self(data);
    // The slot is not needed here — the listener callbacks find their record by
    // handle, and wlr_add warns (and counts) on a full table itself.
    (void)c.table().wlr_add(h);
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &k_handle_listener, data);
}

void toplevel_manager_finished(void* data, zwlr_foreign_toplevel_manager_v1* m) {
    auto& c = lx::panel::toplevel_client::self(data);
    c.table().wlr_finished();
    zwlr_foreign_toplevel_manager_v1_destroy(m);
    c.manager_gone();
}

void toplevel_title(void* data, zwlr_foreign_toplevel_handle_v1* h, const char* title) {
    lx::panel::toplevel_client::self(data).table().wlr_title(h, title);
}

void toplevel_app_id(void* data, zwlr_foreign_toplevel_handle_v1* h, const char* app_id) {
    lx::panel::toplevel_client::self(data).table().wlr_app_id(h, app_id);
}

void toplevel_output_enter(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_output* output) {
    auto& c = lx::panel::toplevel_client::self(data);
    c.table().wlr_output_enter(h, c.output_slot(output));
}

void toplevel_output_leave(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_output* output) {
    auto& c = lx::panel::toplevel_client::self(data);
    c.table().wlr_output_leave(h, c.output_slot(output));
}

void toplevel_state(void* data, zwlr_foreign_toplevel_handle_v1* h, wl_array* states) {
    unsigned bits = 0;
    for (const auto* s = static_cast<const std::uint32_t*>(states->data);
         s < static_cast<const std::uint32_t*>(states->data) + states->size / sizeof(std::uint32_t);
         ++s) {
        switch (*s) {
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
            bits |= lx::panel::wlr_activated;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED:
            bits |= lx::panel::wlr_minimized;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
            bits |= lx::panel::wlr_maximized;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN:
            bits |= lx::panel::wlr_fullscreen;
            break;
        default:
            break;
        }
    }
    lx::panel::toplevel_client::self(data).table().wlr_state(h, bits);
}

void toplevel_handle_done(void* data, zwlr_foreign_toplevel_handle_v1* h) {
    lx::panel::toplevel_client::self(data).table().wlr_done(h);
}

void toplevel_closed(void* data, zwlr_foreign_toplevel_handle_v1* h) {
    auto& c = lx::panel::toplevel_client::self(data);
    c.table().wlr_remove(h);
    zwlr_foreign_toplevel_handle_v1_destroy(h);
}

// wlr v3's parent (the compositor sends it in every dump, null without a mapped
// parent): consumed but not tracked — the table's dialog rule runs on zlm's modal
// flag (M13), not on wlr parent facts. Leaving the slot null aborted the whole
// panel ("listener function for opcode 7 … is NULL") on any desktop with a window.
void toplevel_parent(void*, zwlr_foreign_toplevel_handle_v1*, zwlr_foreign_toplevel_handle_v1*) {}

} // namespace
#endif // LUMEN_PANEL_FOREIGN_TOPLEVEL

#ifdef LUMEN_PANEL_ZLM
namespace {

void panel_created(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h, uint32_t seq) {
    lx::panel::toplevel_client::self(data).table().zlm_created(h, seq);
}

void panel_flags(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h, uint32_t flags) {
    lx::panel::toplevel_client::self(data).table().zlm_flags(h, flags);
}

void panel_icon(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h, const char* name) {
    lx::panel::toplevel_client::self(data).table().zlm_icon(h, name);
}

void panel_icon_buffer(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h, int32_t fd,
                       int32_t size, int32_t scale) {
    lx::panel::toplevel_client::self(data).table().zlm_icon_buffer(h, fd, size, scale);
}

void panel_icon_done(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h) {
    lx::panel::toplevel_client::self(data).table().zlm_icon_done(h);
}

void panel_workspace(void* data, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* h,
                     ext_workspace_handle_v1* ws) {
    lx::panel::toplevel_client::self(data).table().zlm_workspace(h, ws);
}

void panel_capture(void* data, zlm_panel_v1*, uint32_t active) {
    lx::panel::toplevel_client::dispatch::capture(lx::panel::toplevel_client::self(data),
                                                  active != 0);
}

void panel_config(void* data, zlm_panel_v1*, int32_t fd, uint32_t size, uint32_t generation) {
    lx::panel::toplevel_client::dispatch::config(lx::panel::toplevel_client::self(data), fd, size,
                                                 generation);
}

void panel_config_diagnostic(void* data, zlm_panel_v1*, uint32_t generation, uint32_t severity,
                             const char* file, uint32_t line, const char* key, const char* text) {
    lx::panel::toplevel_client::dispatch::diagnostic(lx::panel::toplevel_client::self(data),
                                                     generation, severity, file, line, key, text);
}

void panel_config_done(void* data, zlm_panel_v1*, uint32_t generation, uint32_t applied,
                       uint32_t errors, uint32_t warnings) {
    lx::panel::toplevel_client::dispatch::done_report(lx::panel::toplevel_client::self(data),
                                                      generation, applied != 0, errors, warnings);
}

void panel_done(void* data, zlm_panel_v1*) {
    auto& c = lx::panel::toplevel_client::self(data);
    c.table().zlm_done();
    lx::panel::toplevel_client::dispatch::synced(c);
}

const zlm_panel_v1_listener k_panel_listener = {
    .created = panel_created,
    .flags = panel_flags,
    .icon = panel_icon,
    .icon_buffer = panel_icon_buffer,
    .icon_done = panel_icon_done,
    .workspace = panel_workspace,
    .capture = panel_capture,
    .config = panel_config,
    .config_diagnostic = panel_config_diagnostic,
    .config_done = panel_config_done,
    .done = panel_done,
};

} // namespace
#endif // LUMEN_PANEL_ZLM

namespace lx::panel {

bool toplevel_client::bind(lx::wayland::display& display, void* registry, unsigned zlm_name,
                           unsigned zlm_version, unsigned wlr_name, unsigned wlr_version,
                           panel_session_sink sink) {
    if (!registry || (zlm_name && !zlm_version) || (wlr_name && !wlr_version))
        return false;
    if (!zlm_name || !wlr_name) {
        log_toplevels.error("the compositor offers no zlm_panel_v1 or no "
                            "zwlr_foreign_toplevel_management_v1");
        return false;
    }
    sink_ = sink;
    display_ = &display;
#if defined(LUMEN_PANEL_ZLM) && defined(LUMEN_PANEL_FOREIGN_TOPLEVEL)
    auto* reg = static_cast<wl_registry*>(registry);
    manager_ = static_cast<zwlr_foreign_toplevel_manager_v1*>(
        wl_registry_bind(reg, wlr_name, &zwlr_foreign_toplevel_manager_v1_interface,
                         wlr_version < 3 ? wlr_version : 3));
    if (!manager_) {
        log_toplevels.error("cannot bind zwlr_foreign_toplevel_manager_v1");
        return false;
    }
    zwlr_foreign_toplevel_manager_v1_add_listener(manager_, &k_manager_listener, this);
    zlm_ = static_cast<zlm_panel_v1*>(wl_registry_bind(reg, zlm_name, &zlm_panel_v1_interface,
                                                       zlm_version < 1 ? zlm_version : 1));
    if (!zlm_) {
        log_toplevels.error("cannot bind zlm_panel_v1");
        zwlr_foreign_toplevel_manager_v1_destroy(manager_);
        manager_ = nullptr;
        return false;
    }
    zlm_panel_v1_add_listener(zlm_, &k_panel_listener, this);
    return true;
#else
    static_cast<void>(registry);
    log_toplevels.error("built without the panel protocols' glue");
    return false;
#endif
}

void toplevel_client::destroy() {
#ifdef LUMEN_PANEL_ZLM
    if (zlm_)
        zlm_panel_v1_destroy(zlm_);
    zlm_ = nullptr;
#endif
#ifdef LUMEN_PANEL_FOREIGN_TOPLEVEL
    if (manager_)
        zwlr_foreign_toplevel_manager_v1_destroy(manager_);
    manager_ = nullptr;
#endif
    display_ = nullptr;
    table_.reset();
    sink_synced_ = false;
}

toplevel_client::~toplevel_client() {
    destroy();
}

void toplevel_client::forget() {
    zlm_ = nullptr;
    manager_ = nullptr;
    display_ = nullptr;
    table_.reset();
    sink_synced_ = false;
}

void toplevel_client::sink_synced() {
    if (sink_synced_ || !table_.synced())
        return;
    sink_synced_ = true;
    if (sink_.synced)
        sink_.synced(sink_.user);
}

void toplevel_client::activate(unsigned slot, void* seat) {
#ifdef LUMEN_PANEL_FOREIGN_TOPLEVEL
    const toplevel_record* r = table_.record(slot);
    if (!r || !r->handle || !seat)
        return;
    zwlr_foreign_toplevel_handle_v1_activate(
        static_cast<zwlr_foreign_toplevel_handle_v1*>(r->handle), static_cast<wl_seat*>(seat));
#else
    (void)slot;
    (void)seat;
#endif
}

void toplevel_client::close(unsigned slot) {
#ifdef LUMEN_PANEL_FOREIGN_TOPLEVEL
    const toplevel_record* r = table_.record(slot);
    if (!r || !r->handle)
        return;
    zwlr_foreign_toplevel_handle_v1_close(static_cast<zwlr_foreign_toplevel_handle_v1*>(r->handle));
#else
    (void)slot;
#endif
}

} // namespace lx::panel
