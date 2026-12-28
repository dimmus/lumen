module;

// zlm_panel_v1 (ADR 014 phase 1): the panel process's private session global — the window
// facts zwlr_foreign_toplevel_management_v1 does not carry (icons, attention and
// not-responding flags, stickiness, modality, workspace membership, creation order) and the
// session state zlm_shell_v1 reserves for the shell (the capture indicator, the
// configuration in use). Served beside the wlr manager, whose handles its toplevel events
// name: one window is one object across protocols, and the window requests (activate,
// close, minimize, maximize, fullscreen) stay the wlr protocol's.
//
// - Bind: the session state first — capture(active) as tracked (the shell's capture sender
//   keeps this unit in step), then config / config_diagnostic / config_done via
//   protocol_context::panel_config_on_bind (the same sealed memfd bytes and the same
//   shell_config_report the v7 shells get). Then the window dump: every mapped window in
//   creation order (a record per window, its seq assigned), created naming the client's own
//   zwlr_foreign_toplevel_handle_v1 once it exists, followed by that window's flags, icon
//   and workspace — one done after the whole dump. A window whose wlr handle does not exist
//   yet (the client bound this global before its wlr manager, or destroyed the handle) is
//   deferred: its record keeps the seq, and created goes when the handle appears —
//   wire_wlr_foreign_toplevel.cppm's open() calls panel_toplevel_handle_ready then. A new
//   handle for a window already told (the wlr manager destroyed and re-bound, or bound
//   again beside the old one) re-tells the record's whole batch to it, the seq the window
//   keeps.
//   libwayland fails a client whose event names a proxy it lacks, so nothing precedes the
//   proxy.
// - Follow: the shell bridge's fourth observer slot (after observer_, control_observer_ and
//   list_observer_ — the wlr unit's). The panel handler re-diffs each record off the
//   toplevel record (flags, icon, workspace) and sends what changed; the wlr protocol's
//   state does not carry flags or icons, so re-diffing off its state could not serve this
//   protocol's facts. A window that unmaps drops its record — the wlr handle's closed tells
//   the client.
// - Flags: zlm v2's bits (not_responding, demands_attention, sticky) plus modal — the
//   effective modality `effective_modal` names (a modal dialog, or a dialog of one), which
//   the compositor reports as toplevel_state modal to the shell. Sent after created when
//   non-zero, and whenever they change (leaving a non-zero state included).
// - Icons: zlm v6's group (name, then the table's sealed memfds, then icon_done), re-sent
//   when the window's icon id changes; id 0 (the default) is an empty name and no buffers.
// - Workspaces: ADR-011 W3's ordering, as the shell's toplevel_workspace: after the
//   ext-workspace done that introduced the workspace (the window manager flushes the
//   dirty windows after the ext-workspace sync), and for every window again after the
//   first done of an ext-workspace manager this client bound after this object
//   (wire_workspace.cppm's finish_manager calls panel_workspaces_resent). Null for a sticky
//   window and while the client holds no handle.
// - Session state on change: capture rides the shell's sender; the config report rides
//   protocol_context::send_panel_config, which compositor_impl fans the reload out through.
// - Requests: hold_exclusive_zones enters the client's PID in the zone-hold owners
//   (layer_shell::add_zone_hold_owner, ADR 014 §5.4); logout is zlm_shell_v1
//   .request_logout (session_ending first, every window asked to close, a 5 s grace). A
//   client going drops its owner entry (wire_selection.cppm's client-destroyed hook calls
//   panel_client_gone). The object has no error enum and no refusal events: a request the
//   compositor cannot honour is ignored (logged), and repeated holds enter the same PID
//   once.
// - Session-wide, so hidden from sandboxed clients (SC2), as the wlr manager beside it.
// - Nothing here is polled or timed; a change batch allocates nothing (the records live in
//   their object's fixed-capacity table, grown a block at a time), and nothing runs on the
//   frame path: every entry point is a bind, a request, an observer call or a change the
//   window manager already drove.

#include <stdint.h>

#include <wayland-server.h>
#ifdef LUMEN_PROTOCOL_ZLM_PANEL_V1
#include "zlm_panel_v1-server-protocol.h"
#define LUMEN_HAS_ZLM_PANEL 1
#endif

module lx.compositor:wire_panel;

import std;

import lx.foundation;
import lx.wayland.server;
import lx.trace;
import :toplevel;
import :toplevel_icon;
import :shell_bridge;
import :workspaces;
import :wire;
import lx.compositor;

namespace lx::compositor::wire {

#ifdef LUMEN_HAS_ZLM_PANEL

namespace {

constexpr lx::trace::category log_panel{"compositor.panel"};

/// Panels per client and in all: a client binding in a loop gets inert objects at once.
constexpr unsigned k_max_panels_per_client = 4;
constexpr unsigned k_max_panels = 32;
/// One record per toplevel record the compositor has (`toplevel_manager::k_max`): the
/// deferred ones too — a window is deferred only while its handle is missing.
constexpr unsigned k_max_records = toplevel_manager::k_max;

struct panel_obj;

/// zlm_panel_v1's facts for one window of one panel object: what was told, and the seq.
struct panel_record {
    lx::toplevel_id toplevel{};
    /// created's seq (creation order across this object), assigned when the window is
    /// recorded (the bind dump or its map) — a deferred window keeps its place.
    unsigned seq = 0;
    /// created went out, naming the client's own wlr handle. Until then nothing else is
    /// sent: the client has no proxy to name.
    bool created = false;
    /// The flags as last told: sent when they differ (leaving a non-zero state included).
    unsigned flags = 0;
    bool flags_told = false;
    /// The icon id as last told; 0 (the default) is an empty name and no buffers.
    unsigned icon = 0;
    bool icon_told = false;
    /// The workspace as last told (the client's handle for it, or none while sticky).
    lx::workspace_id ws{};
    bool ws_told = false;
};

struct panel_obj {
    wl_resource* resource = nullptr;
    wl_client* client = nullptr;
    /// The next seq (creation order): the Nth window recorded gets seq N.
    unsigned next_seq = 1;
    /// Set once a record was skipped for a full table, to log that once per object.
    bool overflow_logged = false;
    /// One per mapped window the object follows, the deferred ones too.
    lx::sparse_slots<panel_record, k_max_records> records{};
    panel_obj* prev = nullptr;
    panel_obj* next = nullptr;
};

panel_obj* g_panels = nullptr;
unsigned g_panel_count = 0;
/// zlm_panel_v1.capture as last sent: the shell's sender (wire_shell.cppm) keeps this in
/// step — it calls panel_capture_state on every indicator flip, shells bound or not.
bool g_capture_active = false;

/// `p` is an object still (not destroyed, its client not being torn down).
[[nodiscard]] bool tellable(panel_obj& p) {
    return p.resource && !client_dying(p.client);
}

/// The flags event's bits: zlm v2's (not_responding, demands_attention, sticky) plus modal
/// — the effective modality `effective_modal` names (a modal dialog, or a dialog of one),
/// which the compositor reports as toplevel_state modal to the shell.
[[nodiscard]] unsigned panel_flags_of(const toplevel_record& rec) {
    unsigned bits = toplevel_flags_of(rec);
    if (g_ctx && g_ctx->toplevels && rec.state == lx::toplevel_state::normal &&
        effective_modal(*g_ctx->toplevels, rec))
        bits |= ZLM_PANEL_V1_TOPLEVEL_FLAG_MODAL;
    return bits;
}

// ── object lifetimes ──

void panel_free(panel_obj* p) {
    if (p->prev)
        p->prev->next = p->next;
    else if (g_panels == p)
        g_panels = p->next;
    if (p->next)
        p->next->prev = p->prev;
    delete p;
}

void panel_destroy_resource(wl_resource* r) {
    auto* p = static_cast<panel_obj*>(wl_resource_get_user_data(r));
    if (!p)
        return;
    p->resource = nullptr;
    --g_panel_count;
    panel_free(p);
}

// ── the follow: what a record is told of its window ──

/// The workspace event for `r`'s window as `rec` has it now: the client's own
/// ext_workspace_handle_v1 (the shell bridge's lookup), null for a sticky window and while
/// the client holds no handle. True when it went out.
[[nodiscard]] bool send_workspace(panel_obj& p, panel_record& r, const toplevel_record& rec) {
    auto* handle = static_cast<wl_resource*>(wlr_toplevel_handle_for(p.client, rec.id));
    if (!handle)
        return false;
    void* ws = !rec.sticky && rec.workspace && g_ctx && g_ctx->shell
                   ? g_ctx->shell->workspace_handle_for(p.client, rec.workspace)
                   : nullptr;
    zlm_panel_v1_send_workspace(p.resource, handle, static_cast<wl_resource*>(ws));
    r.ws = rec.workspace;
    r.ws_told = true;
    return true;
}

/// A record's window as it is now: its opening batch (created, then flags, icon, workspace)
/// when the client's handle for it exists, else deferred (the record keeps the seq). A
/// batch closed by one done when `close_batch` — the bind dump passes false and closes
/// itself with one done after everything.
[[nodiscard]] bool follow_record(panel_obj& p, panel_record& r, const toplevel_record& rec,
                                 bool close_batch) {
    if (!tellable(p))
        return false;
    // The client's own wlr handle for the window (the lookup the wlr unit registered):
    // nothing precedes it — libwayland fails a client whose event names a proxy it lacks.
    auto* handle = static_cast<wl_resource*>(wlr_toplevel_handle_for(p.client, rec.id));
    if (!handle)
        return false;
    bool sent = false;
    if (!r.created) {
        zlm_panel_v1_send_created(p.resource, handle, r.seq);
        r.created = true;
        sent = true;
    }
    const unsigned bits = panel_flags_of(rec);
    if (!r.flags_told ? bits != 0 : bits != r.flags) {
        zlm_panel_v1_send_flags(p.resource, handle, bits);
        r.flags = bits;
        r.flags_told = true;
        sent = true;
    }
    if (!r.icon_told ? rec.icon != 0 : (rec.icon != 0 || r.icon != 0)) {
        // zlm v6's rule: sent when the window has an icon, and whenever it changes — a
        // window that never had one is not sent an empty group, but a change back to the
        // default (id 0) is ("an empty name and no buffers means the default icon").
        const icon_entry* e = g_ctx->icons && rec.icon ? g_ctx->icons->get(rec.icon) : nullptr;
        zlm_panel_v1_send_icon(p.resource, handle, e ? e->name : "");
        if (e) {
            // libwayland dups each fd into the message: the table keeps its own.
            for (unsigned i = 0; i < e->count; ++i)
                if (e->images[i].fd >= 0)
                    zlm_panel_v1_send_icon_buffer(p.resource, handle, e->images[i].fd,
                                                  e->images[i].size, e->images[i].scale);
        }
        zlm_panel_v1_send_icon_done(p.resource, handle);
        r.icon = rec.icon;
        r.icon_told = true;
        sent = true;
    }
    if (!r.ws_told || r.ws != rec.workspace)
        sent = send_workspace(p, r, rec) || sent;
    if (sent && close_batch)
        zlm_panel_v1_send_done(p.resource);
    return sent;
}

/// The record of `rec.id` on `p` — found, or made with its seq (null with a full table,
/// logged once). The free-slot scan is `operator[]`: it grows the table a block at a time,
/// as the wlr unit's handle tables do.
[[nodiscard]] panel_record* record_of(panel_obj& p, const toplevel_record& rec) {
    for (panel_record& r : p.records)
        if (r.toplevel == rec.id)
            return &r;
    for (unsigned i = 0; i < k_max_records; ++i)
        if (!p.records[i].toplevel) {
            p.records[i] = {};
            p.records[i].toplevel = rec.id;
            p.records[i].seq = p.next_seq++;
            return &p.records[i];
        }
    if (!p.overflow_logged) {
        p.overflow_logged = true;
        if (log_panel.enabled(lx::trace::level::debug))
            log_panel.debug("panel: a client follows {} windows on one object; no new one is "
                            "recorded on it until some go",
                            k_max_records);
    }
    return nullptr;
}

/// Every live panel object follows `rec`: the record found or made, then the diff.
void follow_all(const toplevel_record& rec) {
    if (!g_panels || !g_ctx || !g_ctx->toplevels)
        return;
    for (panel_obj* p = g_panels; p; p = p->next) {
        if (!tellable(*p))
            continue;
        panel_record* r = record_of(*p, rec);
        if (r)
            (void)follow_record(*p, *r, rec, true);
    }
}

// ── the shell bridge's panel observer ──

void observe_mapped(void*, toplevel_record& rec) {
    if (rec.mapped)
        follow_all(rec);
}

void observe_unmapped(void*, toplevel_record& rec) {
    if (!g_panels)
        return;
    // The records go: the wlr handle's closed tells the client the window is gone, and
    // toplevel ids never repeat (a re-map is a new id, a new record, a new created).
    for (panel_obj* p = g_panels; p; p = p->next)
        for (panel_record& r : p->records)
            if (r.toplevel == rec.id)
                r = {};
}

void observe_changed(void*, const toplevel_record& rec) {
    if (rec.mapped)
        follow_all(rec);
}

void observe_updated(void*, const toplevel_record& rec) {
    if (rec.mapped)
        follow_all(rec);
}

} // namespace

void install_panel_observer(protocol_context& ctx) {
    if (!ctx.shell)
        return;
    toplevel_observer o{};
    o.mapped = &observe_mapped;
    o.unmapped = &observe_unmapped;
    o.changed = &observe_changed;
    o.updated = &observe_updated;
    ctx.shell->set_panel_observer(o);
}

void panel_capture_state(bool active) {
    if (g_capture_active == active)
        return;
    g_capture_active = active;
    for (panel_obj* p = g_panels; p; p = p->next)
        if (p->resource)
            zlm_panel_v1_send_capture(p->resource, active ? 1u : 0u);
}

void panel_send_config(void* panel_resource, const lx::compositor::shell_config_report& r) {
    const auto send = [&](wl_resource* target) {
        if (!target)
            return;
        if (r.fd >= 0)
            zlm_panel_v1_send_config(target, r.fd, r.size, r.generation);
        for (unsigned i = 0; i < r.line_count; ++i)
            zlm_panel_v1_send_config_diagnostic(
                target, r.generation, r.lines[i].severity, r.lines[i].file ? r.lines[i].file : "",
                r.lines[i].line, r.lines[i].key ? r.lines[i].key : "",
                r.lines[i].text ? r.lines[i].text : "");
        zlm_panel_v1_send_config_done(target, r.generation, r.applied ? 1u : 0u, r.errors,
                                      r.warnings);
    };
    if (panel_resource) {
        send(static_cast<wl_resource*>(panel_resource));
        return;
    }
    for (panel_obj* p = g_panels; p; p = p->next)
        send(p->resource);
}

void panel_toplevel_handle_ready(wl_client* client, lx::toplevel_id toplevel) {
    if (!client || !toplevel || !g_panels || !g_ctx || !g_ctx->toplevels)
        return;
    const toplevel_record* rec = g_ctx->toplevels->find(toplevel);
    if (!rec)
        return;
    // The client bound this global before its wlr manager (or the handle was destroyed and
    // a new one made): the deferred created and its batch go now, as one atomic change. A
    // record already told: the handle open() just made is a new proxy — the one created
    // named is gone or no longer the client's handle for the window (the wlr manager was
    // destroyed and re-bound, or bound again beside the old one; the lookup resolves the
    // newest) — so its told-state resets and the whole batch is re-told to the new handle,
    // the seq the window keeps.
    for (panel_obj* p = g_panels; p; p = p->next) {
        if (p->client != client || !tellable(*p))
            continue;
        for (panel_record& r : p->records)
            if (r.toplevel == toplevel) {
                r.created = false;
                r.flags_told = false;
                r.icon_told = false;
                r.ws_told = false;
                (void)follow_record(*p, r, *rec, true);
            }
    }
}

void panel_workspaces_resent(wl_client* client) {
    if (!client || !g_panels || !g_ctx || !g_ctx->toplevels)
        return;
    // The client bound its first ext-workspace manager: the workspace of every window
    // again — the manager's done that introduced the handles went out just before this.
    // One done closes the batch, whether one window's workspace went out or every one's.
    for (panel_obj* p = g_panels; p; p = p->next) {
        if (p->client != client || !tellable(*p))
            continue;
        bool sent = false;
        for (panel_record& r : p->records)
            if (r.toplevel && r.created)
                if (const toplevel_record* rec = g_ctx->toplevels->find(r.toplevel))
                    sent = send_workspace(*p, r, *rec) || sent;
        if (sent)
            zlm_panel_v1_send_done(p->resource);
    }
}

void panel_client_gone(wl_client* client) {
    // The object resources' destructors freed the tables; the zone-hold owner entry
    // (hold_exclusive_zones) leaves with the client. A hold its surfaces armed keeps
    // running — it ends on its own terms.
    if (!client || !g_ctx || !g_ctx->layers)
        return;
    pid_t pid = 0;
    uid_t uid = 0;
    gid_t gid = 0;
    wl_client_get_credentials(client, &pid, &uid, &gid);
    g_ctx->layers->remove_zone_hold_owner(static_cast<int>(pid));
}

// ── requests ──

const struct zlm_panel_v1_interface panel_impl = {
    .destroy = [](struct wl_client*, struct wl_resource* r) { wl_resource_destroy(r); },
    .hold_exclusive_zones =
        [](struct wl_client*, struct wl_resource* r) {
            if (!g_ctx || !g_ctx->layers)
                return;
            pid_t pid = 0;
            uid_t uid = 0;
            gid_t gid = 0;
            wl_client_get_credentials(wl_resource_get_client(r), &pid, &uid, &gid);
            g_ctx->layers->add_zone_hold_owner(static_cast<int>(pid));
            if (log_panel.enabled(lx::trace::level::debug))
                log_panel.debug("hold_exclusive_zones pid={}", pid);
        },
    .logout =
        [](struct wl_client*, struct wl_resource*) {
            if (g_ctx && g_ctx->request_logout)
                g_ctx->request_logout(g_ctx->logout_user, "panel");
        },
};

void bind_zlm_panel(wayland::client_connection& client, unsigned id, int version) {
    auto res = wayland::resource::create(client, &zlm_panel_v1_interface, version, id);
    if (!res)
        return;
    auto* native = static_cast<wl_resource*>(res.native());
    if (!native)
        return;
    if (!g_ctx || !g_ctx->toplevels) {
        // As the over-cap refusal below: such an object is done before it starts (the
        // global is registered only beside a toplevel manager — wire_install's guard — so
        // this is its belt). It just never speaks, and the client destroys it; the id is
        // spent the same way a refused bind's is.
        if (log_panel.enabled(lx::trace::level::debug))
            log_panel.debug("panel bind refused client={}: no toplevel manager beside it",
                            client.id());
        wl_resource_destroy(native);
        return;
    }
    wl_client* c = wl_resource_get_client(native);
    unsigned mine = 0;
    for (panel_obj* p = g_panels; p; p = p->next)
        if (p->resource && p->client == c)
            ++mine;
    if (mine >= k_max_panels_per_client || g_panel_count >= k_max_panels) {
        // Bounded: such an object is done before it starts. No error enum, no refusal
        // event: it just never speaks, and the client destroys it.
        if (log_panel.enabled(lx::trace::level::debug))
            log_panel.debug("panel bind refused client={}: panels of this client {}/{}, in all "
                            "{}/{}",
                            client.id(), mine, k_max_panels_per_client, g_panel_count,
                            k_max_panels);
        wl_resource_destroy(native);
        return;
    }
    auto* p = new (std::nothrow) panel_obj{};
    if (!p) {
        wl_resource_destroy(native);
        wl_client_post_no_memory(c);
        return;
    }
    p->resource = native;
    p->client = c;
    p->next = g_panels;
    if (g_panels)
        g_panels->prev = p;
    g_panels = p;
    ++g_panel_count;
    wl_resource_set_implementation(native, &panel_impl, p, &panel_destroy_resource);

    // The session state (zlm_shell_v1's, byte for byte): the capture indicator, then the
    // configuration in use (a sealed memfd of the accepted bytes, its diagnostics, the
    // done).
    zlm_panel_v1_send_capture(native, g_capture_active ? 1u : 0u);
    if (g_ctx->panel_config_on_bind)
        g_ctx->panel_config_on_bind(g_ctx->panel_config_user, native);

    // The window dump: every mapped window in creation order (toplevel ids only grow),
    // each record's seq assigned now; created names the client's own wlr handle, which
    // exists here when the client bound its wlr manager before this global. One done
    // closes the dump.
    lx::toplevel_id ids[toplevel_manager::k_max];
    unsigned index = 0;
    g_ctx->toplevels->for_each_bottom_up([&](const toplevel_record& rec) {
        if (rec.mapped && index < toplevel_manager::k_max)
            ids[index++] = rec.id;
    });
    for (unsigned i = 1; i < index; ++i)
        for (unsigned j = i; j > 0 && ids[j].id() < ids[j - 1].id(); --j) {
            const lx::toplevel_id t = ids[j];
            ids[j] = ids[j - 1];
            ids[j - 1] = t;
        }
    bool dumped = false;
    for (unsigned i = 0; i < index; ++i)
        if (const toplevel_record* rec = g_ctx->toplevels->find(ids[i])) {
            panel_record* r = record_of(*p, *rec);
            if (r)
                dumped = follow_record(*p, *r, *rec, false) || dumped;
        }
    // The dump's batch closes even with no windows: a client that waits for done knows the
    // initial state is whole.
    zlm_panel_v1_send_done(native);
    if (log_panel.enabled(lx::trace::level::debug))
        log_panel.debug("panel bind client={} version={} windows={}", client.id(), version, index);
}

#else // !LUMEN_HAS_ZLM_PANEL

void bind_zlm_panel(wayland::client_connection&, unsigned, int) {}
void install_panel_observer(protocol_context&) {}
void panel_capture_state(bool) {}
void panel_send_config(void*, const lx::compositor::shell_config_report&) {}
void panel_toplevel_handle_ready(wl_client*, lx::toplevel_id) {}
void panel_workspaces_resent(wl_client*) {}
void panel_client_gone(wl_client*) {}

#endif // LUMEN_HAS_ZLM_PANEL

} // namespace lx::compositor::wire
