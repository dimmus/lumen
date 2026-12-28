// zlm_panel_v1 (ADR 014 phase 1) in-process against a real compositor with two virtual
// outputs, as test_foreign_toplevel_management: the bind (capture and the configuration's
// report first, then the window dump, one done for it), that created names the client's OWN
// wlr handle, the deferral rule (bound before the wlr manager, a window's created waits for
// its handle and goes as one atomic change when the wlr manager introduces it; bound after,
// the dump names every handle at once), the wlr manager destroyed and re-bound (the kept
// panel object re-tells the window's batch to the new handle, created first), the flags
// (the modal bit, its change out again),
// the icon group (zlm v6's: name, sealed readable memfds, icon_done; the change back to the
// default), the workspace (the client's own ext_workspace_handle_v1, null without one,
// re-sent after a late ext-workspace bind's done), hold_exclusive_zones (ADR 014 §5.4: an
// owner's destroyed strip holds its zone, a non-owner's does not, a new exclusive-zone
// surface ends the hold early), the shell's bind entering no zone-hold owner (the
// switchover: the shell's own strip holds nothing at its destroy, and a shell exit and
// restart leave the panel's hold alone), logout, that sandboxed clients are not
// advertised the global, and the inert over-cap bind (no error enum: the object just
// never speaks).
//
// The configuration in use is the test's own file (LUMEN_CONFIG set here, never the user's):
// absent at start (generation 1 is the defaults), written by the config_diagnostic case —
// the compositor's watch reloads, and the diagnostic goes out on the wire with its key.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <wayland-client.h>
#if defined(LUMEN_HAS_PROTOCOL_GLUE) && defined(LUMEN_PROTOCOL_ZLM_PANEL_V1) &&                    \
    defined(LUMEN_PROTOCOL_WLR_FOREIGN_TOPLEVEL_MANAGEMENT_UNSTABLE_V1) &&                         \
    defined(LUMEN_PROTOCOL_EXT_WORKSPACE_V1) && defined(LUMEN_PROTOCOL_SECURITY_CONTEXT_V1) &&     \
    defined(LUMEN_PROTOCOL_XDG_DIALOG_V1) && defined(LUMEN_PROTOCOL_XDG_TOPLEVEL_ICON_V1)
#include "xdg-dialog-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "xdg-toplevel-icon-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "security-context-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "zlm_panel_v1-client-protocol.h"
#include "zlm_shell_v1-client-protocol.h"
// The layer shell's surface request names an argument `namespace`, a C++ keyword; renamed
// for this header only (Wayfire and wire_install.cppm do the same).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#define namespace name_space
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#pragma clang diagnostic pop
#define LUMEN_TEST_ZLM_PANEL 1
#endif
#include <stdint.h>

import std;
import lx.foundation;
import lx.runtime;
import lx.scheduler;
import lx.compositor;

#ifndef LUMEN_TEST_ZLM_PANEL

int main() {
    std::printf("SKIP: needs libwayland and zlm_panel_v1's glue\n");
    return 0;
}

#else

namespace {

const char* const k_socket = "lumen-test-zlm-panel";
/// The panel flag bit the cases exercise (zlm_panel_v1.toplevel_flag.modal).
constexpr unsigned f_modal = 0x8;

int g_failed = 0;
int g_ran = 0;
lx::compositor::compositor* g_comp = nullptr;
std::mutex* g_lock = nullptr;

void check(const char* name, bool ok, const std::string& detail = {}) {
    ++g_ran;
    std::printf("  %s  %s%s%s\n", ok ? "PASS" : "FAIL", name, detail.empty() ? "" : " — ",
                detail.c_str());
    std::fflush(stdout);
    if (!ok)
        ++g_failed;
}

// ── a client's view of the protocols, and a log of what arrived in order ──

/// One event: `name`, which window proxy it named (index into `wins`, ~0u: none), and the
/// payload where a check needs it.
struct pevent {
    std::string name;
    unsigned win = ~0u;
    std::string detail;
};

/// A window both lists follow: the wlr handle and the panel record of it.
struct win {
    zwlr_foreign_toplevel_handle_v1* wlr = nullptr;
    std::string title;
    unsigned panel_seq = 0;
    unsigned flags = 0;
    ext_workspace_handle_v1* ws = nullptr;
    std::string icon_name;
    unsigned icon_buffers = 0;
};

struct client {
    wl_display* display = nullptr;
    std::vector<wl_proxy*> created;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    xdg_wm_base* wm_base = nullptr;
    wl_shm* shm = nullptr;
    uint32_t ftl_name = 0;
    uint32_t panel_name = 0;
    uint32_t ws_name = 0;
    uint32_t icon_name = 0;
    uint32_t dialog_name = 0;
    uint32_t layer_name = 0;
    uint32_t security_name = 0;
    uint32_t shell_name = 0;
    zwlr_foreign_toplevel_manager_v1* ftl = nullptr;
    zlm_panel_v1* panel = nullptr;
    zlm_shell_v1* shell = nullptr;
    zlm_policy_bridge_v1* shell_bridge = nullptr;
    ext_workspace_manager_v1* wsm = nullptr;
    xdg_toplevel_icon_manager_v1* icons = nullptr;
    xdg_wm_dialog_v1* dialogs = nullptr;
    zwlr_layer_shell_v1* layers = nullptr;
    std::vector<std::unique_ptr<win>> wins;
    std::vector<pevent> log;
    /// The bind batch: capture and the configuration's report.
    bool capture = false;
    bool capture_seen = false;
    int config_fd = -1;
    unsigned config_size = 0;
    unsigned config_generation = 0;
    bool config_done = false;
    bool config_applied = false;
    unsigned config_errors = 0;
    unsigned config_warnings = 0;
    /// The config_diagnostic rows, as they arrived.
    struct config_diag {
        unsigned generation = 0;
        unsigned severity = 0;
        unsigned line = 0;
        std::string file;
        std::string key;
        std::string text;
    };
    std::vector<config_diag> config_diags;
    unsigned dones = 0;
    unsigned ext_ws_dones = 0;

    win* at(unsigned h) const { return h < wins.size() ? wins[h].get() : nullptr; }
    unsigned index_of_proxy(void* p) const {
        for (unsigned i = 0; i < wins.size(); ++i)
            if (wins[i]->wlr == p)
                return i;
        return ~0u;
    }
    unsigned index_of(const win* t) const {
        for (unsigned i = 0; i < wins.size(); ++i)
            if (wins[i].get() == t)
                return i;
        return ~0u;
    }
    win* titled(const char* title) {
        for (auto& w : wins)
            if (w->wlr && w->title == title)
                return w.get();
        return nullptr;
    }
};

// ── the wlr side ──

const zwlr_foreign_toplevel_handle_v1_listener wlr_listener = {
    [](void* d, zwlr_foreign_toplevel_handle_v1* p, const char* title) {
        auto* c = static_cast<client*>(d);
        if (win* w = c->at(c->index_of_proxy(p)))
            w->title = title ? title : "";
    },
    [](void*, zwlr_foreign_toplevel_handle_v1*, const char*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*, wl_output*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*, wl_output*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*, wl_array*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*) {},
    [](void*, zwlr_foreign_toplevel_handle_v1*, zwlr_foreign_toplevel_handle_v1*) {},
};

const zwlr_foreign_toplevel_manager_v1_listener wlr_manager_listener = {
    [](void* d, zwlr_foreign_toplevel_manager_v1*, zwlr_foreign_toplevel_handle_v1* h) {
        auto* c = static_cast<client*>(d);
        auto w = std::make_unique<win>();
        w->wlr = h;
        c->wins.push_back(std::move(w));
        c->created.push_back(reinterpret_cast<wl_proxy*>(h));
        zwlr_foreign_toplevel_handle_v1_add_listener(h, &wlr_listener, c);
        c->log.push_back({"toplevel", c->index_of_proxy(h), ""});
    },
    [](void* d, zwlr_foreign_toplevel_manager_v1*) { static_cast<client*>(d)->ftl = nullptr; }};

// ── the panel side ──

const zlm_panel_v1_listener panel_listener = {
    // created
    [](void* d, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* toplevel, uint32_t seq) {
        auto* c = static_cast<client*>(d);
        const unsigned idx = c->index_of_proxy(toplevel);
        if (win* w = c->at(idx))
            w->panel_seq = seq;
        c->log.push_back({"created", idx, "seq=" + std::to_string(seq)});
    },
    // flags
    [](void* d, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* toplevel, uint32_t flags) {
        auto* c = static_cast<client*>(d);
        if (win* w = c->at(c->index_of_proxy(toplevel)))
            w->flags = flags;
        c->log.push_back({"flags", c->index_of_proxy(toplevel), "0x" + std::to_string(flags)});
    },
    // icon
    [](void* d, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* toplevel, const char* name) {
        auto* c = static_cast<client*>(d);
        if (win* w = c->at(c->index_of_proxy(toplevel)))
            w->icon_name = name ? name : "";
        c->log.push_back({"icon", c->index_of_proxy(toplevel), name ? name : ""});
    },
    // icon_buffer: the fd is a sealed memfd — check it here (the fd is libwayland's copy,
    // ours to close).
    [](void* d, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* toplevel, int32_t fd, int32_t size,
       int32_t scale) {
        auto* c = static_cast<client*>(d);
        if (win* w = c->at(c->index_of_proxy(toplevel)))
            ++w->icon_buffers;
        const int seals = fcntl(fd, F_GET_SEALS);
        const bool sealed = seals >= 0 && (seals & F_SEAL_WRITE) && (seals & F_SEAL_SHRINK) &&
                            (seals & F_SEAL_GROW) && (seals & F_SEAL_SEAL);
        const std::size_t bytes = static_cast<std::size_t>(size) * size * 4;
        const auto* p =
            static_cast<const std::uint32_t*>(mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0));
        const bool readable = p != MAP_FAILED;
        const unsigned first = readable ? p[0] : 0;
        if (readable)
            munmap(const_cast<std::uint32_t*>(p), bytes);
        char px[16];
        *std::format_to_n(px, sizeof(px) - 1, "{:x}", first).out = '\0';
        c->log.push_back({"icon_buffer", c->index_of_proxy(toplevel),
                          std::to_string(size) + "@" + std::to_string(scale) + " px=" + px +
                              (sealed ? " sealed" : " UNSEALED") +
                              (readable ? "" : " UNREADABLE")});
        close(fd);
    },
    // icon_done
    [](void*, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1*) {},
    // workspace
    [](void* d, zlm_panel_v1*, zwlr_foreign_toplevel_handle_v1* toplevel,
       ext_workspace_handle_v1* ws) {
        auto* c = static_cast<client*>(d);
        if (win* w = c->at(c->index_of_proxy(toplevel)))
            w->ws = ws;
        c->log.push_back({"workspace", c->index_of_proxy(toplevel), ws ? "handle" : "null"});
    },
    // capture
    [](void* d, zlm_panel_v1*, uint32_t active) {
        auto* c = static_cast<client*>(d);
        c->capture = active != 0;
        c->capture_seen = true;
        c->log.push_back({"capture", ~0u, std::to_string(active)});
    },
    // config
    [](void* d, zlm_panel_v1*, int32_t fd, uint32_t size, uint32_t generation) {
        auto* c = static_cast<client*>(d);
        c->config_fd = fd;
        c->config_size = size;
        c->config_generation = generation;
        c->log.push_back({"config", ~0u, "size=" + std::to_string(size)});
    },
    // config_diagnostic: the row, kept whole (the key argument is what the checks want).
    [](void* d, zlm_panel_v1*, uint32_t generation, uint32_t severity, const char* file,
       uint32_t line, const char* key, const char* text) {
        auto* c = static_cast<client*>(d);
        c->config_diags.push_back(
            {generation, severity, line, file ? file : "", key ? key : "", text ? text : ""});
        c->log.push_back({"config_diagnostic", ~0u, key ? key : ""});
    },
    // config_done
    [](void* d, zlm_panel_v1*, uint32_t generation, uint32_t applied, uint32_t errors,
       uint32_t warnings) {
        auto* c = static_cast<client*>(d);
        c->config_done = true;
        c->config_generation = generation;
        c->config_applied = applied != 0;
        c->config_errors = errors;
        c->config_warnings = warnings;
        c->log.push_back({"config_done", ~0u, "applied=" + std::to_string(applied)});
    },
    // done
    [](void* d, zlm_panel_v1*) {
        auto* c = static_cast<client*>(d);
        ++c->dones;
        c->log.push_back({"done", ~0u, ""});
    },
};

// ── ext-workspace ──

const ext_workspace_handle_v1_listener ws_listener = {
    [](void*, ext_workspace_handle_v1*, const char*) {},
    [](void*, ext_workspace_handle_v1*, const char*) {},
    [](void*, ext_workspace_handle_v1*, wl_array*) {},
    [](void*, ext_workspace_handle_v1*, uint32_t) {},
    [](void*, ext_workspace_handle_v1*, uint32_t) {},
    [](void*, ext_workspace_handle_v1*) {},
};

const ext_workspace_manager_v1_listener wsm_listener = {
    [](void*, ext_workspace_manager_v1*, ext_workspace_group_handle_v1*) {},
    [](void* d, ext_workspace_manager_v1*, ext_workspace_handle_v1* w) {
        auto* c = static_cast<client*>(d);
        c->created.push_back(reinterpret_cast<wl_proxy*>(w));
        ext_workspace_handle_v1_add_listener(w, &ws_listener, c);
    },
    [](void* d, ext_workspace_manager_v1*) { ++static_cast<client*>(d)->ext_ws_dones; },
    [](void*, ext_workspace_manager_v1*) {},
};

// ── the shell side ──
// The zone-hold cases bind zlm_shell_v1 and its policy bridge (the bind the switchover
// removed the owner entry from, ADR 014 §5.4). The bridge's events are the shell's
// business; the cases only need the bind to complete, so every event lands in a noop —
// except the snapshot's and deltas' handle introductions, whose new_id proxies join
// `created` so the disconnect destroys them.

const zlm_shell_v1_listener shell_listener = {
    [](void*, zlm_shell_v1*, uint32_t, uint32_t) {}, // capabilities
};

const zlm_policy_bridge_v1_listener shell_bridge_listener = {
    [](void*, zlm_policy_bridge_v1*) {}, // snapshot_begin
    [](void*, zlm_policy_bridge_v1*, zlm_workspace_v1*, uint32_t, const char*, uint32_t) {},
    [](void* d, zlm_policy_bridge_v1*, zlm_toplevel_v1* t, zlm_workspace_v1*, const char*,
       const char*, uint32_t, int32_t, int32_t, int32_t, int32_t,
       uint32_t) { static_cast<client*>(d)->created.push_back(reinterpret_cast<wl_proxy*>(t)); },
    [](void*, zlm_policy_bridge_v1*, wl_output*, const char*, int32_t, int32_t, int32_t) {},
    [](void*, zlm_policy_bridge_v1*) {}, // snapshot_done
    [](void* d, zlm_policy_bridge_v1*, zlm_toplevel_v1* t, zlm_workspace_v1*) {
        static_cast<client*>(d)->created.push_back(reinterpret_cast<wl_proxy*>(t));
    },
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, const char*, const char*, uint32_t) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, int32_t, int32_t, int32_t, int32_t) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, uint32_t, uint32_t) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, uint32_t) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, const char*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, int32_t, int32_t, int32_t) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, zlm_toplevel_v1*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*) {},
    [](void*, zlm_policy_bridge_v1*, zlm_toplevel_v1*, ext_workspace_handle_v1*) {},
};

// ── registry / connection ──

void on_global(void* data, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    auto* c = static_cast<client*>(data);
    if (std::strcmp(iface, wl_compositor_interface.name) == 0)
        c->compositor =
            static_cast<wl_compositor*>(wl_registry_bind(r, name, &wl_compositor_interface, 4));
    else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0)
        c->wm_base =
            static_cast<xdg_wm_base*>(wl_registry_bind(r, name, &xdg_wm_base_interface, 6));
    else if (std::strcmp(iface, wl_shm_interface.name) == 0)
        c->shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
    else if (std::strcmp(iface, wl_output_interface.name) == 0 && version >= 4) {
        wl_output* o = static_cast<wl_output*>(wl_registry_bind(r, name, &wl_output_interface, 4));
        c->created.push_back(reinterpret_cast<wl_proxy*>(o));
    } else if (std::strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0)
        c->ftl_name = name;
    else if (std::strcmp(iface, zlm_panel_v1_interface.name) == 0)
        c->panel_name = name;
    else if (std::strcmp(iface, ext_workspace_manager_v1_interface.name) == 0)
        c->ws_name = name;
    else if (std::strcmp(iface, xdg_toplevel_icon_manager_v1_interface.name) == 0)
        c->icon_name = name;
    else if (std::strcmp(iface, xdg_wm_dialog_v1_interface.name) == 0)
        c->dialog_name = name;
    else if (std::strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0)
        c->layer_name = name;
    else if (std::strcmp(iface, wp_security_context_manager_v1_interface.name) == 0)
        c->security_name = name;
    else if (std::strcmp(iface, zlm_shell_v1_interface.name) == 0)
        c->shell_name = name;
}
const wl_registry_listener registry_listener = {on_global, [](void*, wl_registry*, uint32_t) {}};

bool connect(client& c) {
    c.display = wl_display_connect(k_socket);
    if (!c.display)
        return false;
    c.registry = wl_display_get_registry(c.display);
    wl_registry_add_listener(c.registry, &registry_listener, &c);
    return wl_display_roundtrip(c.display) >= 0 && wl_display_roundtrip(c.display) >= 0;
}

void disconnect(client& c) {
    if (!c.display)
        return; // already disconnected (the hold case's owner, mid-case)
    (void)wl_display_dispatch_pending(c.display);
    for (auto it = c.created.rbegin(); it != c.created.rend(); ++it)
        if (std::find(it + 1, c.created.rend(), *it) == c.created.rend())
            wl_proxy_destroy(*it);
    c.created.clear();
    if (c.registry)
        wl_registry_destroy(c.registry);
    wl_display_disconnect(c.display);
    c.display = nullptr;
}

void settle(client& c) {
    if (!c.display)
        return;
    (void)wl_display_roundtrip(c.display);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    (void)wl_display_roundtrip(c.display);
}

void untrack(client& c, wl_proxy* p) {
    if (auto it = std::find(c.created.begin(), c.created.end(), p); it != c.created.end())
        c.created.erase(it);
}

bool protocol_ok(client& c) {
    // A client disconnected mid-case (the hold case's owner) has nothing to check.
    return c.display && wl_display_get_error(c.display) == 0;
}

/// A fresh connection's registry names `iface` (no state kept).
bool registry_has(const char* iface) {
    wl_display* d = wl_display_connect(k_socket);
    if (!d)
        return false;
    wl_registry* r = wl_display_get_registry(d);
    struct want {
        const char* name;
        bool found = false;
    } w{iface, false};
    const wl_registry_listener l = {
        [](void* data, wl_registry*, uint32_t, const char* i, uint32_t) {
            auto* wp = static_cast<want*>(data);
            if (std::strcmp(i, wp->name) == 0)
                wp->found = true;
        },
        [](void*, wl_registry*, uint32_t) {}};
    wl_registry_add_listener(r, &l, &w);
    (void)wl_display_roundtrip(d);
    wl_registry_destroy(r);
    wl_display_disconnect(d);
    return w.found;
}

// ── windows ──

struct window {
    wl_surface* surface = nullptr;
    xdg_surface* xdg = nullptr;
    xdg_toplevel* toplevel = nullptr;
    uint32_t serial = 0;
    int width = 200;
    int height = 150;
    int want_w = 0;
    int want_h = 0;
    unsigned configures = 0;
    unsigned closes = 0;
};

const xdg_surface_listener xdg_listener = {
    [](void* d, xdg_surface*, uint32_t serial) { static_cast<window*>(d)->serial = serial; }};
const xdg_toplevel_listener toplevel_listener = {
    [](void* d, xdg_toplevel*, int32_t width, int32_t height, wl_array*) {
        auto* w = static_cast<window*>(d);
        w->want_w = width;
        w->want_h = height;
        ++w->configures;
    },
    [](void* d, xdg_toplevel*) { ++static_cast<window*>(d)->closes; },
    [](void*, xdg_toplevel*, int32_t, int32_t) {}, [](void*, xdg_toplevel*, wl_array*) {}};

wl_buffer* make_buffer(client& c, int w, int h, std::uint32_t px = 0xFF223344u) {
    const int stride = w * 4;
    const int size = stride * h;
    const int fd = memfd_create("lumen-test-panel", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) != 0) {
        if (fd >= 0)
            close(fd);
        return nullptr;
    }
    auto* data = static_cast<std::uint32_t*>(
        mmap(nullptr, static_cast<std::size_t>(size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    if (data != MAP_FAILED) {
        std::fill_n(data, static_cast<std::size_t>(w) * h, px);
        munmap(data, static_cast<std::size_t>(size));
    }
    wl_shm_pool* pool = wl_shm_create_pool(c.shm, fd, size);
    wl_buffer* b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    c.created.push_back(reinterpret_cast<wl_proxy*>(b));
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

void create_window(client& c, window& w, const char* app_id, const char* title) {
    w = {};
    w.surface = wl_compositor_create_surface(c.compositor);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.surface));
    w.xdg = xdg_wm_base_get_xdg_surface(c.wm_base, w.surface);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.xdg));
    xdg_surface_add_listener(w.xdg, &xdg_listener, &w);
    w.toplevel = xdg_surface_get_toplevel(w.xdg);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.toplevel));
    xdg_toplevel_add_listener(w.toplevel, &toplevel_listener, &w);
    xdg_toplevel_set_app_id(w.toplevel, app_id);
    xdg_toplevel_set_title(w.toplevel, title);
    wl_surface_commit(w.surface);
    (void)wl_display_roundtrip(c.display);
}

void map_window(client& c, window& w) {
    xdg_surface_ack_configure(w.xdg, w.serial);
    wl_surface_attach(w.surface, make_buffer(c, 200, 150), 0, 0);
    wl_surface_commit(w.surface);
    settle(c);
}

void answer(client& c, window& w) {
    (void)wl_display_roundtrip(c.display);
    xdg_surface_ack_configure(w.xdg, w.serial);
    w.width = w.want_w > 0 ? w.want_w : w.width;
    w.height = w.want_h > 0 ? w.want_h : w.height;
    wl_surface_attach(w.surface, make_buffer(c, w.width, w.height), 0, 0);
    wl_surface_commit(w.surface);
    settle(c);
}

// ── a wlr-layer-shell strip (the zone hold's subject) ──

struct strip {
    wl_surface* surface = nullptr;
    zwlr_layer_surface_v1* layer = nullptr;
    uint32_t serial = 0;
    int zone = 0;
    /// The configure's size (the compositor assigns width 0 → the output's, and the strip
    /// is anchored to one vertical edge with height 0 → its exclusive zone).
    int want_w = 0;
    int want_h = 0;
};

const zwlr_layer_surface_v1_listener strip_listener = {
    [](void* d, zwlr_layer_surface_v1*, uint32_t serial, uint32_t w, uint32_t h) {
        auto* s = static_cast<strip*>(d);
        s->serial = serial;
        s->want_w = static_cast<int>(w);
        s->want_h = static_cast<int>(h);
    },
    [](void*, zwlr_layer_surface_v1*) {}};

/// Maps a top-layer strip anchored top, the output's width, with `zone`.
void map_strip(client& c, strip& s, int zone) {
    s = {};
    s.zone = zone;
    s.surface = wl_compositor_create_surface(c.compositor);
    c.created.push_back(reinterpret_cast<wl_proxy*>(s.surface));
    s.layer = zwlr_layer_shell_v1_get_layer_surface(
        c.layers, s.surface, nullptr, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "lumen-test-strip");
    c.created.push_back(reinterpret_cast<wl_proxy*>(s.layer));
    zwlr_layer_surface_v1_add_listener(s.layer, &strip_listener, &s);
    zwlr_layer_surface_v1_set_anchor(s.layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                                  ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                  ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(s.layer, zone);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        s.layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_size(s.layer, 0, zone);
    wl_surface_commit(s.surface);
    (void)wl_display_roundtrip(c.display);
    zwlr_layer_surface_v1_ack_configure(s.layer, s.serial);
    wl_surface_attach(
        s.surface, make_buffer(c, s.want_w > 0 ? s.want_w : 1280, s.want_h > 0 ? s.want_h : zone),
        0, 0);
    wl_surface_commit(s.surface);
    settle(c);
}

void unmap_strip(client& c, strip& s) {
    untrack(c, reinterpret_cast<wl_proxy*>(s.layer));
    zwlr_layer_surface_v1_destroy(s.layer);
    untrack(c, reinterpret_cast<wl_proxy*>(s.surface));
    wl_surface_destroy(s.surface);
    s.layer = nullptr;
    s.surface = nullptr;
    settle(c);
}

// ── binds ──

void bind_wlr(client& c, int version = 3) {
    c.ftl = static_cast<zwlr_foreign_toplevel_manager_v1*>(
        wl_registry_bind(c.registry, c.ftl_name, &zwlr_foreign_toplevel_manager_v1_interface,
                         static_cast<uint32_t>(version)));
    zwlr_foreign_toplevel_manager_v1_add_listener(c.ftl, &wlr_manager_listener, &c);
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.ftl));
}

void bind_panel(client& c, int version = 1) {
    c.panel = static_cast<zlm_panel_v1*>(wl_registry_bind(
        c.registry, c.panel_name, &zlm_panel_v1_interface, static_cast<uint32_t>(version)));
    zlm_panel_v1_add_listener(c.panel, &panel_listener, &c);
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.panel));
}

void bind_workspaces(client& c) {
    c.wsm = static_cast<ext_workspace_manager_v1*>(
        wl_registry_bind(c.registry, c.ws_name, &ext_workspace_manager_v1_interface, 1));
    ext_workspace_manager_v1_add_listener(c.wsm, &wsm_listener, &c);
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.wsm));
}

void bind_layers(client& c) {
    c.layers = static_cast<zwlr_layer_shell_v1*>(
        wl_registry_bind(c.registry, c.layer_name, &zwlr_layer_shell_v1_interface, 5));
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.layers));
}

/// The privileged shell bind (zlm_shell_v1, then its policy bridge): the compositor's
/// configured shell binary is this test, so a client of the test may play the shell
/// (test_peer_pidfd's idiom). The zone-hold cases need the bind itself — before the
/// switchover the compositor entered the shell's PID as a zone-hold owner right here
/// (ADR 014 §5.4's phase-4 flip moved the owner to the panel's hold_exclusive_zones).
void bind_shell(client& c) {
    c.shell = static_cast<zlm_shell_v1*>(
        wl_registry_bind(c.registry, c.shell_name, &zlm_shell_v1_interface, 1));
    zlm_shell_v1_add_listener(c.shell, &shell_listener, &c);
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.shell));
    c.shell_bridge = zlm_shell_v1_get_policy_bridge(c.shell);
    zlm_policy_bridge_v1_add_listener(c.shell_bridge, &shell_bridge_listener, &c);
    c.created.push_back(reinterpret_cast<wl_proxy*>(c.shell_bridge));
}

// ── reading the log ──

/// Window `w`'s panel event names since `m`, "created,workspace,done".
std::string names_of(const client& c, const win* w, std::size_t m) {
    const unsigned h = c.index_of(w);
    std::string s;
    bool first = true;
    for (std::size_t i = m; i < c.log.size(); ++i)
        if (c.log[i].win == h) {
            if (!first)
                s += ",";
            s += c.log[i].name;
            first = false;
        }
    return s;
}

/// True when, since `m`, every batch the object opened closed: the first panel event of
/// each window it told is created, and one done closed what created opened (one done
/// closes the object's whole batch; done events name no window). The wlr side's events
/// ("toplevel", "title") share the log and are not the panel's batches.
bool batches_closed(const client& c, std::size_t m) {
    bool open = false;
    std::vector<unsigned> seen;
    for (std::size_t i = m; i < c.log.size(); ++i) {
        const pevent& e = c.log[i];
        if (e.name == "toplevel" || e.name == "title")
            continue; // the wlr side's events are not the panel's batches
        if (e.name == "done") {
            open = false;
            continue;
        }
        if (e.win == ~0u)
            continue; // the session state (capture, config, …)
        if (!open)
            open = true; // a batch opened (a created, or a change of a window already told)
        if (std::find(seen.begin(), seen.end(), e.win) == seen.end())
            seen.push_back(e.win);
    }
    // (A window's first event being its created is checked where a case sees a window's
    // whole life — the seq/order checks of the dump and deferral cases.)
    return !open;
}

/// The panel objects' dones (all objects share one listener state per client).
unsigned dones_since(const client& c, std::size_t m) {
    unsigned n = 0;
    for (std::size_t i = m; i < c.log.size(); ++i)
        if (c.log[i].name == "done")
            ++n;
    return n;
}

} // namespace

int main() {
    // The test's own configuration file, never the user's (bench_ui_client's host sets
    // LUMEN_CONFIG the same way): absent at start, so generation 1 is the defaults and the
    // bind batch is clean; the config_diagnostic case writes it and the compositor's watch
    // reloads.
    const std::string config_path =
        "/tmp/lumen-test-zlm-panel-config-" + std::to_string(getpid()) + ".toml";
    ::setenv("LUMEN_CONFIG", config_path.c_str(), 1);
    ::unlink(config_path.c_str());
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 30.0;
    cfg.virtual_outputs = "1280x720,1280x720";
    // The shell-bind cases play the shell from this same process: the privilege check
    // matches the configured shell binary against the peer's /proc/<pid>/exe, and the
    // peer here is this test.
    char self_exe[4096]{};
    if (const ssize_t n = ::readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1); n > 0)
        cfg.shell_binary_path = self_exe;
    lx::compositor::compositor comp{cfg};
    if (auto started = comp.start(); !started) {
        std::fprintf(stderr, "compositor start failed\n");
        return 1;
    }
    std::atomic<bool> pump{true};
    std::mutex dispatch_lock;
    g_comp = &comp;
    g_lock = &dispatch_lock;
    std::thread pump_thread([&] {
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        const int loop_fd = comp.wayland().event_fd();
        unsigned long long now_ns = 1'000'000'000;
        unsigned frame = 0;
        while (pump.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> hold(dispatch_lock);
                (void)comp.wayland().dispatch(0);
                comp.wayland().flush();
                // The compositor's UI tick: deferred work (a usable-area change's refit
                // configures) flushes there, as it would in a running session.
                lx::scheduler::frame_tick t{};
                t.timestamp_ns = now_ns;
                t.delta_seconds = 1.0 / 60.0;
                t.frame_index = ++frame;
                comp.tick_ui(t);
                comp.wayland().flush();
            }
            now_ns += 16'666'666;
            pollfd pf{loop_fd, POLLIN, 0};
            (void)poll(&pf, 1, 10);
        }
    });
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // ── 1. The bind: capture then the configuration's report, then the dump, one done. ──
    {
        client c{};
        if (!connect(c)) {
            check("bind: connect", false, "connect");
        } else {
            check("bind: the global is advertised to an unsandboxed client", c.panel_name != 0, "");
            bind_wlr(c);
            bind_panel(c);
            settle(c);
            check("bind: capture(0) on bind, then the configuration's report, one done for "
                  "the empty dump",
                  c.capture_seen && !c.capture && c.config_done && c.config_applied &&
                      c.config_generation >= 1 && c.dones == 1,
                  std::to_string(c.dones));
            bool config_readable = false;
            bool config_sealed = false;
            if (c.config_fd >= 0) {
                const int seals = fcntl(c.config_fd, F_GET_SEALS);
                config_sealed = seals >= 0 && (seals & F_SEAL_WRITE) && (seals & F_SEAL_SHRINK);
                if (c.config_size == 0)
                    config_readable = true; // size 0: no file (every default)
                else {
                    const auto* p = static_cast<const char*>(
                        mmap(nullptr, c.config_size, PROT_READ, MAP_PRIVATE, c.config_fd, 0));
                    config_readable = p != MAP_FAILED;
                    if (config_readable)
                        munmap(const_cast<char*>(p), c.config_size);
                }
            }
            check("bind: the config memfd is sealed and its size readable",
                  config_sealed && config_readable,
                  std::string("fd=") + std::to_string(c.config_fd) + " size=" +
                      std::to_string(c.config_size) + " sealed=" + std::to_string(config_sealed));
            close(c.config_fd);
            check("bind: no windows, no created", c.wins.empty(), "");
            check("bind: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 2. A sandboxed client is not advertised the global. ──
    {
        client c{};
        if (!connect(c)) {
            check("sandbox: connect", false, "connect");
        } else {
            const auto listening = [] {
                const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
                sockaddr_un a{};
                a.sun_family = AF_UNIX;
                std::snprintf(
                    a.sun_path, sizeof(a.sun_path), "/tmp/lumen-test-panel-sc-%d-%ld", getpid(),
                    static_cast<long>(std::chrono::steady_clock::now().time_since_epoch().count() %
                                      1000000));
                unlink(a.sun_path);
                (void)bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
                (void)listen(fd, 8);
                return std::pair<int, std::string>{fd, a.sun_path};
            };
            auto* m = static_cast<wp_security_context_manager_v1*>(wl_registry_bind(
                c.registry, c.security_name, &wp_security_context_manager_v1_interface, 1));
            c.created.push_back(reinterpret_cast<wl_proxy*>(m));
            auto [fd, path] = listening();
            int p[2];
            (void)!pipe(p);
            auto* ctx = wp_security_context_manager_v1_create_listener(m, fd, p[0]);
            c.created.push_back(reinterpret_cast<wl_proxy*>(ctx));
            close(fd);
            close(p[0]);
            wp_security_context_v1_set_sandbox_engine(ctx, "org.flatpak");
            wp_security_context_v1_set_app_id(ctx, "org.example.SandboxedPanel");
            wp_security_context_v1_commit(ctx);
            settle(c);
            disconnect(c);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            // A client on the engine's socket: sandboxed. The panel global is hidden from
            // it, beside the session-wide ones; a plain global still shows (sanity).
            wl_display* d = wl_display_connect(path.c_str());
            bool connected = false;
            bool panel_visible = true;
            bool compositor_visible = false;
            if (d) {
                connected = true;
                wl_registry* r = wl_display_get_registry(d);
                struct seen {
                    bool panel = false;
                    bool compositor = false;
                } s;
                const wl_registry_listener l = {
                    [](void* data, wl_registry*, uint32_t, const char* i, uint32_t) {
                        auto* sp = static_cast<seen*>(data);
                        if (std::strcmp(i, "zlm_panel_v1") == 0)
                            sp->panel = true;
                        if (std::strcmp(i, "wl_compositor") == 0)
                            sp->compositor = true;
                    },
                    [](void*, wl_registry*, uint32_t) {}};
                wl_registry_add_listener(r, &l, &s);
                (void)wl_display_roundtrip(d);
                panel_visible = s.panel;
                compositor_visible = s.compositor;
                wl_registry_destroy(r);
                wl_display_disconnect(d);
            }
            unlink(path.c_str());
            check("sandbox: a client on a security-context socket is not advertised "
                  "zlm_panel_v1, while plain globals still show",
                  connected && !panel_visible && compositor_visible,
                  std::string("connected=") + std::to_string(connected) +
                      " panel=" + std::to_string(panel_visible));
        }
        check("sandbox: the global stays advertised to unsandboxed clients",
              registry_has("zlm_panel_v1"), "");
    }

    // ── 3. Bound after the wlr manager: the dump names every handle, creation order. ──
    {
        client c{};
        if (!connect(c)) {
            check("bind-after: connect", false, "connect");
        } else {
            window a{};
            create_window(c, a, "alpha", "Alpha");
            map_window(c, a);
            window b{};
            create_window(c, b, "beta", "Beta");
            map_window(c, b);
            bind_wlr(c);
            bind_panel(c);
            settle(c);
            win* wa = c.titled("Alpha");
            win* wb = c.titled("Beta");
            check("bind-after: created for every mapped window in creation order, seq 1, 2",
                  wa && wb && wa->panel_seq == 1 && wb->panel_seq == 2, "");
            check("bind-after: one done closes the whole dump", dones_since(c, 0) == 1,
                  std::to_string(dones_since(c, 0)));
            bool ws_null = true;
            for (const auto& e : c.log)
                if (e.name == "workspace" && e.detail != "null")
                    ws_null = false;
            check("bind-after: workspace events say null while the client has bound no "
                  "ext-workspace manager",
                  ws_null, "");
            bind_workspaces(c);
            settle(c);
            const unsigned ws_handles =
                static_cast<unsigned>(wa->ws != nullptr) + static_cast<unsigned>(wb->ws != nullptr);
            check("bind-after: after the late ext-workspace bind's done, every window's "
                  "workspace names the client's own handle",
                  ws_handles == 2 && c.ext_ws_dones >= 1, "handles " + std::to_string(ws_handles));
            check("bind-after: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 4. Bound before the wlr manager: created is deferred until the handle exists. ──
    {
        client c{};
        if (!connect(c)) {
            check("bind-before: connect", false, "connect");
        } else {
            bind_panel(c);
            settle(c);
            window a{};
            create_window(c, a, "alpha", "Alpha");
            map_window(c, a);
            bool none_yet = true;
            for (const auto& e : c.log)
                if (e.name == "created")
                    none_yet = false;
            check("bind-before: a window mapped with no wlr handle gets no created yet",
                  none_yet && protocol_ok(c), "");
            const std::size_t m0 = c.log.size();
            bind_wlr(c);
            settle(c);
            win* wa = c.titled("Alpha");
            const std::string seq_names = wa ? names_of(c, wa, m0) : "";
            bool done_after = false;
            for (std::size_t i = m0; i < c.log.size(); ++i)
                if (c.log[i].name == "created")
                    done_after = false;
                else if (c.log[i].name == "done")
                    done_after = true;
            check("bind-before: the wlr manager's bind flushes created, its batch closed by "
                  "one done",
                  wa && wa->panel_seq == 1 && done_after && batches_closed(c, m0), seq_names);
            window b{};
            create_window(c, b, "beta", "Beta");
            map_window(c, b);
            settle(c);
            win* wb = c.titled("Beta");
            check("bind-before: a window mapped after both binds gets created at once, seq "
                  "continues",
                  wb && wb->panel_seq == 2 && batches_closed(c, m0), "");
            check("bind-before: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 5. The wlr manager gone and re-bound: the new handle gets the window's batch. ──
    {
        client c{};
        if (!connect(c)) {
            check("rebind: connect", false, "connect");
        } else {
            bind_wlr(c);
            bind_panel(c);
            window w{};
            create_window(c, w, "alpha", "Alpha");
            map_window(c, w);
            settle(c);
            win* first = c.titled("Alpha");
            check("rebind: created went for the first handle, seq 1",
                  first && first->panel_seq == 1, "");
            const unsigned first_seq = first ? first->panel_seq : 0;
            // The manager goes (finished is its destructor event) and its handle with it;
            // the panel object stays. A re-bound manager's dump opens a new handle for the
            // window — the batch the XML's model gives it (created first, then its facts)
            // has to go to it too, or its later events name a proxy that never got created.
            const std::size_t m0 = c.log.size();
            if (first) {
                untrack(c, reinterpret_cast<wl_proxy*>(first->wlr));
                zwlr_foreign_toplevel_handle_v1_destroy(first->wlr);
                first->wlr = nullptr;
            }
            if (c.ftl) {
                auto* old_ftl = c.ftl;
                c.ftl = nullptr;
                zwlr_foreign_toplevel_manager_v1_stop(old_ftl);
                settle(c); // the finished arrives; the manager object is gone on both ends
                untrack(c, reinterpret_cast<wl_proxy*>(old_ftl));
                wl_proxy_destroy(reinterpret_cast<wl_proxy*>(old_ftl));
            }
            bind_wlr(c);
            settle(c);
            win* second = c.wins.back().get();
            // The new handle's first PANEL event (the wlr side's toplevel/title share the
            // log, as batches_closed skips them): the batch has to open with created.
            const auto first_panel_event = [&](const win* w) {
                const unsigned h = c.index_of(w);
                for (std::size_t i = m0; i < c.log.size(); ++i)
                    if (c.log[i].win == h && c.log[i].name != "toplevel" &&
                        c.log[i].name != "title")
                        return c.log[i].name;
                return std::string{};
            };
            const std::string names = names_of(c, second, m0);
            check("rebind: the kept panel object re-tells the window's batch to the new "
                  "handle — created first, the same seq, its workspace",
                  second && second->title == "Alpha" && second->panel_seq == first_seq &&
                      first_panel_event(second) == "created" && batches_closed(c, m0),
                  "seq " + std::to_string(second ? second->panel_seq : 0u) + " names " + names);
            bind_workspaces(c);
            settle(c);
            const std::string after_ws = names_of(c, second, m0);
            check("rebind: a follow-up workspace event names the new handle too, the batches "
                  "stay closed",
                  second && second->ws != nullptr && first_panel_event(second) == "created" &&
                      batches_closed(c, m0),
                  after_ws);
            check("rebind: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 6. config_diagnostic: a reload that read a problem names its key on the wire. ──
    {
        client c{};
        if (!connect(c)) {
            check("diagnostic: connect", false, "connect");
        } else {
            bind_panel(c);
            settle(c);
            // Generation 1: the file does not exist — the defaults, the report clean.
            check("diagnostic: the clean start's report carries no diagnostics",
                  c.config_diags.empty() && c.config_done && c.config_applied &&
                      c.config_generation >= 1,
                  "");
            const std::size_t m0 = c.log.size();
            // A problem the compositor reports as a warning: an unknown key in a known
            // section, in the test's own file. The compositor's report goes to every bound
            // panel once the generation is applied: config (the accepted bytes, a sealed
            // memfd), then the diagnostic, then the done. The in-process test runs no
            // runtime loop — the watch's debounce and the after-dispatch step never do —
            // so the case drives the reload the way that step does, with the compositor's
            // request_reload and run_posted_ui_tasks (the worker's theme result is drained
            // on the next round; two rounds at most).
            {
                std::ofstream f{config_path};
                f << "[windows]\nsnappity = true\n";
            }
            const auto has_key = [&](const char* key) {
                return std::any_of(
                    c.config_diags.begin(), c.config_diags.end(),
                    [&](const client::config_diag& d) { return d.key == key && d.generation > 1; });
            };
            bool diag = false;
            for (unsigned i = 0; i < 30 && !diag; ++i) {
                {
                    std::lock_guard<std::mutex> hold(*g_lock);
                    comp.request_reload();
                    comp.run_posted_ui_tasks();
                }
                settle(c);
                diag = has_key("windows.snappity");
            }
            const unsigned diag_gen =
                diag && !c.config_diags.empty() ? c.config_diags.back().generation : 0;
            const client::config_diag* d = diag ? &c.config_diags.back() : nullptr;
            check("diagnostic: the reload's diagnostic names its key, a warning at its line",
                  d && d->severity == 1 && d->key == "windows.snappity" && d->line == 2 &&
                      d->file == config_path && c.config_generation >= 2,
                  d ? "gen " + std::to_string(d->generation) + " sev " +
                          std::to_string(d->severity) + " line " + std::to_string(d->line)
                    : "no diagnostic");
            check("diagnostic: the done closes the generation, applied, the warning counted",
                  c.config_done && c.config_applied && c.config_generation == diag_gen &&
                      c.config_errors == 0 && c.config_warnings >= 1,
                  "gen " + std::to_string(c.config_generation) + " applied " +
                      std::to_string(c.config_applied ? 1u : 0u) + " errors " +
                      std::to_string(c.config_errors) + " warnings " +
                      std::to_string(c.config_warnings));
            // The generation's accepted bytes went out between the diagnostic and the done:
            // a sealed, readable memfd of the layers, the file's content included.
            bool bytes_ok = false;
            if (c.config_fd >= 0 && c.config_size > 0) {
                const int seals = fcntl(c.config_fd, F_GET_SEALS);
                const bool sealed = seals >= 0 && (seals & F_SEAL_WRITE) && (seals & F_SEAL_SHRINK);
                const auto* p = static_cast<const char*>(
                    mmap(nullptr, c.config_size, PROT_READ, MAP_PRIVATE, c.config_fd, 0));
                bytes_ok = sealed && p != MAP_FAILED;
                if (p != MAP_FAILED)
                    munmap(const_cast<char*>(p), c.config_size);
            }
            check("diagnostic: the reload's accepted bytes went out, a sealed readable memfd",
                  bytes_ok,
                  std::string("fd=") + std::to_string(c.config_fd) +
                      " size=" + std::to_string(c.config_size));
            close(c.config_fd);
            ::unlink(config_path.c_str());
            check("diagnostic: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 7. The flags: a modal dialog carries the modal bit; its unset goes out too. ──
    {
        client c{};
        if (!connect(c)) {
            check("flags: connect", false, "connect");
        } else {
            bind_wlr(c);
            bind_panel(c);
            c.dialogs = static_cast<xdg_wm_dialog_v1*>(
                wl_registry_bind(c.registry, c.dialog_name, &xdg_wm_dialog_v1_interface, 1));
            c.created.push_back(reinterpret_cast<wl_proxy*>(c.dialogs));
            window p{};
            create_window(c, p, "papa", "Papa");
            map_window(c, p);
            window d{};
            create_window(c, d, "dialog", "Dialog");
            xdg_toplevel_set_parent(d.toplevel, p.toplevel);
            wl_surface_commit(d.surface);
            map_window(c, d);
            auto* dd = xdg_wm_dialog_v1_get_xdg_dialog(c.dialogs, d.toplevel);
            c.created.push_back(reinterpret_cast<wl_proxy*>(dd));
            xdg_dialog_v1_set_modal(dd);
            settle(c);
            win* wp = c.titled("Papa");
            win* wd = c.titled("Dialog");
            check("flags: the modal dialog's flags event carries modal; the parent's do not",
                  wp && wd && wd->flags == f_modal && (wp->flags & f_modal) == 0 &&
                      batches_closed(c, 0),
                  std::string("dialog 0x") + std::to_string(wd ? wd->flags : 0u) + " papa 0x" +
                      std::to_string(wp ? wp->flags : 0u));
            xdg_dialog_v1_unset_modal(dd);
            settle(c);
            check("flags: unset_modal sends the change (leaving a non-zero state)",
                  wd && wd->flags == 0 && batches_closed(c, 0), "");
            check("flags: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 8. The icon: zlm v6's group, the memfds sealed and readable. ──
    {
        client c{};
        if (!connect(c)) {
            check("icon: connect", false, "connect");
        } else {
            bind_wlr(c);
            bind_panel(c);
            c.icons = static_cast<xdg_toplevel_icon_manager_v1*>(wl_registry_bind(
                c.registry, c.icon_name, &xdg_toplevel_icon_manager_v1_interface, 1));
            c.created.push_back(reinterpret_cast<wl_proxy*>(c.icons));
            window w{};
            create_window(c, w, "icon-app", "Iconned");
            map_window(c, w);
            settle(c);
            win* ww = c.titled("Iconned");
            const std::size_t m0 = c.log.size();
            auto* icon = xdg_toplevel_icon_manager_v1_create_icon(c.icons);
            c.created.push_back(reinterpret_cast<wl_proxy*>(icon));
            xdg_toplevel_icon_v1_set_name(icon, "utilities-terminal");
            xdg_toplevel_icon_v1_add_buffer(icon, make_buffer(c, 32, 32, 0xFF112233u), 1);
            xdg_toplevel_icon_v1_add_buffer(icon, make_buffer(c, 16, 16, 0xFF445566u), 1);
            xdg_toplevel_icon_manager_v1_set_icon(c.icons, w.toplevel, icon);
            wl_surface_commit(w.surface);
            settle(c);
            bool ok = ww && ww->icon_name == "utilities-terminal" && ww->icon_buffers == 2;
            unsigned sealed_count = 0;
            unsigned px_ok = 0;
            std::string px_detail;
            for (const auto& e : c.log) {
                if (e.name != "icon_buffer")
                    continue;
                const bool sealed = e.detail.find("sealed") != std::string::npos;
                sealed_count += sealed ? 1u : 0u;
                if (e.detail.find("px=ff112233") != std::string::npos ||
                    e.detail.find("px=ff445566") != std::string::npos)
                    ++px_ok;
                if (!px_detail.empty())
                    px_detail += "; ";
                px_detail += e.detail;
            }
            ok = ok && sealed_count == 2 && px_ok == 2 && batches_closed(c, m0);
            check("icon: name, two buffers (sealed, readable, content intact), icon_done, "
                  "one done",
                  ok, px_detail);
            // The change back to the default: an empty name and no buffers.
            xdg_toplevel_icon_manager_v1_set_icon(c.icons, w.toplevel, nullptr);
            wl_surface_commit(w.surface);
            settle(c);
            check("icon: a change back to the default is an empty name and no buffers",
                  ww && ww->icon_name.empty() && ww->icon_buffers == 2, "");
            check("icon: connection is protocol-clean", protocol_ok(c), "");
            disconnect(c);
        }
    }

    // ── 9. hold_exclusive_zones (ADR 014 §5.4) ──
    {
        client owner{};
        client app{};
        client stranger{};
        const bool up = connect(owner) && connect(app) && connect(stranger);
        if (!up) {
            check("hold: connect", false, "connect");
            disconnect(owner);
            disconnect(app);
            disconnect(stranger);
        } else {
            bind_layers(owner);
            bind_panel(owner);
            zlm_panel_v1_hold_exclusive_zones(owner.panel);
            bind_layers(stranger);
            settle(owner);
            settle(stranger);
            // The maximized window's content height with no strip: the baseline.
            window mw{};
            create_window(app, mw, "maxi", "Maxi");
            map_window(app, mw);
            xdg_toplevel_set_maximized(mw.toplevel);
            settle(app);
            answer(app, mw);
            const int base_h = mw.height;
            check("hold: the maximized baseline", base_h > 400, std::to_string(base_h));
            // The owner's strip: maximized shrinks by the zone.
            strip s{};
            map_strip(owner, s, 32);
            answer(app, mw);
            const int with_strip = mw.height;
            check("hold: a mapped strip shrinks the maximized window by the zone",
                  with_strip <= base_h - 32,
                  std::to_string(with_strip) + " vs base " + std::to_string(base_h));
            // The owner's strip goes without a logout: the hold keeps its zone — no
            // grow-back, no reconfigure.
            const unsigned configures_before = mw.configures;
            unmap_strip(owner, s);
            settle(app);
            answer(app, mw);
            check("hold: an owner's destroyed strip holds its zone (no grow-back)",
                  mw.height == with_strip && mw.configures == configures_before,
                  std::to_string(mw.height) + " configures +" +
                      std::to_string(mw.configures - configures_before));
            // A new zone on the output ends the hold early: the arrangement counts the new
            // strip's zone (16), not the held one (32).
            strip s2{};
            map_strip(owner, s2, 16);
            answer(app, mw);
            const int with_new = mw.height;
            check("hold: a new exclusive-zone surface ends the hold early (the new zone "
                  "rules)",
                  with_new > with_strip && with_new <= base_h - 16, std::to_string(with_new));
            unmap_strip(owner, s2); // its zone is held too (the owner went again)
            settle(app);
            // A NON-owner's strip destroyed holds nothing: the maximized window grows back
            // at once. Every client of this test is one process, so the owner entry has to
            // go first (its disconnect removes it — the removal path exercised too); the
            // hold its strips armed keeps running until the new strip's zone replaces it.
            strip s3{};
            map_strip(stranger, s3, 24);
            settle(app);
            disconnect(owner);
            answer(app, mw);
            const int with_s3 = mw.height;
            unmap_strip(stranger, s3);
            settle(app);
            answer(app, mw);
            check("hold: a non-owner's destroyed strip holds nothing (grow-back at once)",
                  mw.height == base_h && mw.height > with_s3,
                  std::to_string(mw.height) + " vs " + std::to_string(with_s3));
            check("hold: the surviving connections are protocol-clean",
                  protocol_ok(app) && protocol_ok(stranger),
                  "(the owner went mid-case: its disconnect is the owner-entry removal the "
                  "case exercises)");
            disconnect(stranger);
            disconnect(owner);
            disconnect(app);
        }
    }

    // ── 9b. The shell is not a zone-hold owner (ADR 014 §5.4, the switchover) ──
    // The panel's hold_exclusive_zones is the owner; the shell's bind enters nothing, so
    // the shell's exit and its restart leave the panel's hold alone (the E5 shape). One
    // process plays every role, and §9's remark applies here too: the shell's strip is
    // destroyed before anything entered this process, and the owner disconnects at the
    // end, clearing its entry. The exit half keeps E5's order here — before the hold
    // arms (one PID: a disconnect under the armed hold would remove the owner entry
    // itself) — so the literal exit-under-the-hold row stays E5's seat row.
    {
        client shellc{};
        client app{};
        client owner{};
        const bool up = connect(shellc) && connect(app) && connect(owner);
        if (!up) {
            check("shell hold: connect", false, "connect");
            disconnect(shellc);
            disconnect(app);
            disconnect(owner);
        } else {
            bind_layers(shellc);
            bind_shell(shellc);
            bind_panel(owner);
            bind_layers(owner);
            settle(shellc);
            // The maximized window's content height with no strip: the baseline.
            window mw{};
            create_window(app, mw, "maxi", "Maxi");
            map_window(app, mw);
            xdg_toplevel_set_maximized(mw.toplevel);
            settle(app);
            answer(app, mw);
            const int base_h = mw.height;
            check("shell hold: the maximized baseline", base_h > 400, std::to_string(base_h));
            // The shell's strip maps and shrinks the window like any strip.
            strip s{};
            map_strip(shellc, s, 32);
            answer(app, mw);
            const int with_strip = mw.height;
            check("shell hold: the shell's strip shrinks the maximized window",
                  with_strip <= base_h - 32,
                  std::to_string(with_strip) + " vs base " + std::to_string(base_h));
            // Its destroy holds nothing: the bind entered no owner (the switchover's
            // shape). Before it, the bind made the shell an owner and this armed a hold —
            // the window stayed shrunk until a new zone mapped.
            unmap_strip(shellc, s);
            settle(app);
            answer(app, mw);
            check("shell hold: the shell's destroyed strip holds nothing (the bind "
                  "entered no owner)",
                  mw.height == base_h,
                  std::to_string(mw.height) + " vs base " + std::to_string(base_h));
            check("shell hold: the shell connection is protocol-clean", protocol_ok(shellc), "");
            disconnect(shellc); // its exit leaves nothing behind

            // The panel's own hold, armed after the shell's exit and before the shell's
            // restart: neither may disturb the owner entry (E5's rows).
            zlm_panel_v1_hold_exclusive_zones(owner.panel);
            settle(owner);
            strip s1{};
            map_strip(owner, s1, 32);
            answer(app, mw);
            const int with_owner = mw.height;
            check("shell hold: the owner's strip shrinks the maximized window",
                  with_owner <= base_h - 32,
                  std::to_string(with_owner) + " vs base " + std::to_string(base_h));
            unmap_strip(owner, s1);
            settle(app);
            answer(app, mw);
            const unsigned configures_before = mw.configures;
            check("shell hold: the owner's destroyed strip holds its zone",
                  mw.height == with_owner && mw.configures == configures_before,
                  std::to_string(mw.height) + " configures +" +
                      std::to_string(mw.configures - configures_before));
            // The exit itself ran before the hold armed (E5's order, above); what a row
            // here can claim: with the shell gone, the armed hold persists across another
            // round trip — no grow-back, no reconfigure.
            answer(app, mw);
            check("shell hold: the armed hold persists across another round trip with "
                  "the shell gone (nothing moves)",
                  mw.height == with_owner && mw.configures == configures_before,
                  std::to_string(mw.height) + " configures +" +
                      std::to_string(mw.configures - configures_before));
            // A restarted shell binds.
            client shell2{};
            const bool up2 = connect(shell2);
            if (up2) {
                bind_layers(shell2);
                bind_shell(shell2);
                settle(shell2);
            }
            check("shell hold: the restarted shell bound", up2 && shell2.shell != nullptr, "");
            // The restart-dependent rows need the restart: on a failed bind they are
            // skipped (their premise — a restarted shell — would be false) and the case
            // falls through to the disconnects, the later cases and the summary, like
            // every other check-first shape in this file.
            if (shell2.layers) {
                // The owner's next strip ends the armed hold with its own (16) zone; ITS
                // destroy holds again — proof the restart left the owner entry in place.
                // A bind that cleared the set would let the window grow back here.
                strip s2{};
                map_strip(owner, s2, 16);
                answer(app, mw);
                const int with_new = mw.height;
                check("shell hold: the restarted shell's bind left the hold to the new zone",
                      with_new > with_owner && with_new <= base_h - 16, std::to_string(with_new));
                unmap_strip(owner, s2);
                settle(app);
                answer(app, mw);
                check("shell hold: the restart did not disturb the owner's hold (the "
                      "owner's next destroy holds again)",
                      mw.height == with_new,
                      std::to_string(mw.height) + " vs " + std::to_string(with_new));
                check("shell hold: the surviving connections are protocol-clean",
                      protocol_ok(app) && protocol_ok(owner) && protocol_ok(shell2), "");
            }
            disconnect(shell2);
            disconnect(owner);
            disconnect(app);
        }
    }

    // ── 10. The inert over-cap bind (no error enum): the object just never speaks. ──
    {
        client c{};
        if (!connect(c)) {
            check("inert: connect", false, "connect");
        } else {
            zlm_panel_v1* panels[5] = {};
            for (auto*& p : panels) {
                p = static_cast<zlm_panel_v1*>(
                    wl_registry_bind(c.registry, c.panel_name, &zlm_panel_v1_interface, 1));
                zlm_panel_v1_add_listener(p, &panel_listener, &c);
                c.created.push_back(reinterpret_cast<wl_proxy*>(p));
            }
            settle(c);
            // Four objects each got their bind batch (one done each); the fifth never
            // speaks, and no protocol error killed the connection.
            check("inert: five binds give four speaking objects, the fifth silent, no "
                  "protocol error",
                  protocol_ok(c) && c.dones == 4, std::to_string(c.dones));
            disconnect(c);
        }
    }

    // ── 11. logout (last: it asks every window to close) ──
    {
        client c{};
        if (!connect(c)) {
            check("logout: connect", false, "connect");
        } else {
            bind_wlr(c);
            bind_panel(c);
            window w1{};
            create_window(c, w1, "alpha", "Alpha");
            map_window(c, w1);
            window w2{};
            create_window(c, w2, "beta", "Beta");
            map_window(c, w2);
            settle(c);
            zlm_panel_v1_logout(c.panel);
            settle(c);
            check("logout: every window is asked to close", w1.closes == 1 && w2.closes == 1,
                  std::to_string(w1.closes) + "/" + std::to_string(w2.closes));
            zlm_panel_v1_logout(c.panel);
            settle(c);
            check("logout: a repeated request while the logout is in progress is ignored",
                  w1.closes == 1 && w2.closes == 1 && protocol_ok(c), "");
            disconnect(c);
        }
    }

    pump.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%d checks, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
