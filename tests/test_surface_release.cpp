// wl_compositor v7's wl_surface.get_release in-process against a real compositor (one
// libwayland-client connection per case; a protocol error is fatal to its connection), on
// one virtual output (HEADLESS-1 800x600):
//   (a) the global advertised at 7; a v7 client binds it, gets a release callback, and
//       nothing is answered until the commit that attaches a buffer — the done(0) arrives
//       at that buffer's release (the staged shm buffer goes straight back at its commit);
//   (b) two get_release requests before one commit: two objects, both served;
//   (c) a v6-bound surface's get_release is the wire's invalid-version error (fail closed
//       exactly as before the bump);
//   (d) a client disconnecting with live release callbacks — one pending, one committed
//       and unread, one handed off to a dma-buf's buffer object — leaves the compositor
//       healthy: the next client maps a window clean;
//   (e) the tracker leg: a committed dma-buf (a real one — a dumb buffer exported from the
//       test render node, through zwp_linux_dmabuf_v1) holds its callback while it is on
//       screen; when an shm commit supersedes it, the done(0) answers once, in the same
//       dispatch batch as the dma-buf's wl_buffer.release, when the lifecycle tracker
//       retires it (release_wl_buffer_resource);
//   (f) a cached update that re-attaches the dma-buf on screen and is superseded before it
//       can apply (a synchronized subsurface's cached state, merged over by a newer
//       commit): its callback answers at that dma-buf's retirement — with its release —
//       not at the superseding update's straight-back moment;
//   plus the request's own protocol error: a release callback committed without a
//   non-null buffer in the same content update is wl_surface.no_buffer.
#include <stdio.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#ifdef WL_SURFACE_GET_RELEASE_SINCE_VERSION
#define LUMEN_TEST_SURFACE_RELEASE 1
#endif
#if defined(LUMEN_TEST_SURFACE_RELEASE) && defined(LUMEN_PROTOCOL_XDG_SHELL) &&                    \
    defined(LUMEN_PROTOCOL_LINUX_DMABUF_V1) && defined(LUMEN_HAS_EGL)
#define LUMEN_TEST_DMABUF_RELEASE 1
#endif
#include <stdint.h>
#ifdef LUMEN_TEST_DMABUF_RELEASE
#include <gbm.h>

#include "linux-dmabuf-v1-client-protocol.h"
#include "render_node.hpp"
#include "xdg-shell-client-protocol.h"
#endif

import std;
import lx.foundation;
import lx.runtime;
import lx.scheduler;
import lx.compositor;

#ifndef LUMEN_TEST_SURFACE_RELEASE

int main() {
    std::printf("SKIP: needs libwayland with wl_surface.get_release (core v7)\n");
    return 0;
}

#else

namespace {

const char* const k_socket = "lumen-test-surface-release";

int g_failed = 0;
int g_ran = 0;

struct client {
    wl_display* display = nullptr;
    /// Proxies this client created beyond the globals; disconnect destroys them
    /// (libwayland 1.26 frees no remaining proxy at wl_display_disconnect).
    std::vector<wl_proxy*> created;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    struct global {
        std::string iface;
        uint32_t name = 0;
        uint32_t version = 0;
    };
    std::vector<global> globals;
    /// done events received, in order, with their callback_data.
    std::vector<uint32_t> dones;
    /// Every release-path event in arrival order: kind 0 = done (tag = the callback's
    /// index in `dones`), kind 1 = wl_buffer.release (tag = the watched buffer's). What
    /// pins "the done answers at the same moment as the release".
    struct event {
        int kind;
        int tag;
    };
    std::vector<event> events;
};

void on_global(void* data, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    auto* c = static_cast<client*>(data);
    c->globals.push_back({iface, name, version});
    if (std::strcmp(iface, wl_compositor_interface.name) == 0)
        c->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(r, name, &wl_compositor_interface, version));
    else if (std::strcmp(iface, wl_shm_interface.name) == 0 && !c->shm)
        c->shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
}
void on_global_remove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener registry_listener = {on_global, on_global_remove};

const wl_callback_listener cb_listener = {[](void* data, wl_callback*, uint32_t callback_data) {
    auto* c = static_cast<client*>(data);
    c->dones.push_back(callback_data);
    c->events.push_back({0, static_cast<int>(c->dones.size()) - 1});
}};

bool connect(client& c) {
    c.display = wl_display_connect(k_socket);
    if (!c.display)
        return false;
    c.registry = wl_display_get_registry(c.display);
    wl_registry_add_listener(c.registry, &registry_listener, &c);
    // The globals are bound by the registry events of these round trips.
    if (wl_display_roundtrip(c.display) < 0 || wl_display_roundtrip(c.display) < 0)
        return false;
    return c.compositor != nullptr && c.shm != nullptr;
}

/// Full client teardown (the libwayland 1.26 discipline of the other wire tests).
void disconnect(client& c) {
    if (!c.display)
        return;
    (void)wl_display_dispatch_pending(c.display);
    for (auto it = c.created.rbegin(); it != c.created.rend(); ++it) {
        if (std::find(it + 1, c.created.rend(), *it) != c.created.rend())
            continue; // tracked twice: destroy once, at its oldest position
        wl_proxy_destroy(*it);
    }
    c.created.clear();
    if (c.shm)
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(c.shm));
    if (c.compositor)
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(c.compositor));
    if (c.registry)
        wl_registry_destroy(c.registry);
    wl_display_disconnect(c.display);
    c.display = nullptr;
}

uint32_t global_version(const client& c, const char* iface) {
    for (const auto& g : c.globals)
        if (g.iface == iface)
            return g.version;
    return 0;
}

/// Binds the first global named `iface` at `version` (capped at what is advertised): null
/// when it is not advertised.
void* bind_global(client& c, const wl_interface* iface, uint32_t version) {
    for (const auto& g : c.globals) {
        if (g.iface != iface->name)
            continue;
        void* bound =
            wl_registry_bind(c.registry, g.name, iface, version < g.version ? version : g.version);
        c.created.push_back(static_cast<wl_proxy*>(bound));
        return bound;
    }
    return nullptr;
}

wl_buffer* make_buffer(client& c, int w, int h) {
    const int stride = w * 4;
    const int size = stride * h;
    const int fd = memfd_create("lumen-test", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) != 0)
        return nullptr;
    if (void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); p != MAP_FAILED) {
        auto* px = static_cast<uint32_t*>(p);
        for (int i = 0; i < w * h; ++i)
            px[i] = 0xFF336699u;
        munmap(p, size);
    }
    wl_shm_pool* pool = wl_shm_create_pool(c.shm, fd, size);
    wl_buffer* b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    c.created.push_back(reinterpret_cast<wl_proxy*>(b));
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

wl_surface* make_surface(client& c) {
    wl_surface* s = wl_compositor_create_surface(c.compositor);
    c.created.push_back(reinterpret_cast<wl_proxy*>(s));
    return s;
}

wl_callback* get_release(client& c, wl_surface* s) {
    wl_callback* cb = wl_surface_get_release(s);
    if (cb) {
        wl_callback_add_listener(cb, &cb_listener, &c);
        c.created.push_back(reinterpret_cast<wl_proxy*>(cb));
    }
    return cb;
}

struct outcome {
    const char* interface = "none";
    uint32_t code = 0;
};

outcome finish(client& c) {
    const int r1 = wl_display_roundtrip(c.display);
    outcome o{};
    const wl_interface* iface = nullptr;
    uint32_t id = 0;
    o.code = wl_display_get_protocol_error(c.display, &iface, &id);
    if (o.code) {
        o.interface = iface ? iface->name : "[destroyed]";
    } else {
        // A wire rejection kills the client; the queued teardown needs one more read to
        // be seen before its error state answers.
        (void)wl_display_dispatch_pending(c.display);
        o.code = wl_display_get_protocol_error(c.display, &iface, &id);
        o.interface = o.code ? (iface ? iface->name : "[destroyed]") : "none";
    }
    (void)r1;
    (void)id;
    disconnect(c);
    return o;
}

void check(const char* name, bool ok, const std::string& detail) {
    ++g_ran;
    std::printf("  %s  %s — %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    if (!ok)
        ++g_failed;
}

/// Pumps round trips until the client has `n` done events, or the display errors, or the
/// budget runs out. Returns the count seen.
unsigned pump_for_dones(client& c, unsigned n) {
    for (int i = 0; i < 50 && c.dones.size() < n; ++i)
        if (wl_display_roundtrip(c.display) < 0)
            break;
    return static_cast<unsigned>(c.dones.size());
}

/// Pumps `n` plain round trips (giving the compositor's ticks time to run), stopping early
/// when the display errors.
void pump_roundtrips(client& c, int n) {
    for (int i = 0; i < n; ++i)
        if (wl_display_roundtrip(c.display) < 0)
            break;
}

/// How many events of a kind arrived for a tag.
unsigned count_events(const client& c, int kind, int tag) {
    unsigned n = 0;
    for (const auto& e : c.events)
        if (e.kind == kind && e.tag == tag)
            ++n;
    return n;
}

/// The first arrival index of an event, or SIZE_MAX when it never came.
size_t event_index(const client& c, int kind, int tag) {
    for (size_t i = 0; i < c.events.size(); ++i)
        if (c.events[i].kind == kind && c.events[i].tag == tag)
            return i;
    return std::string::npos;
}

#ifdef LUMEN_TEST_DMABUF_RELEASE

// ── the dma-buf legs' shared machinery ──────────────────────────────────────

/// A watched wl_buffer: release events land in the client's event log under `tag`.
struct buffer_watch {
    client* c;
    int tag;
};

void on_buffer_release(void* data, wl_buffer*) {
    auto* w = static_cast<buffer_watch*>(data);
    w->c->events.push_back({1, w->tag});
}
const wl_buffer_listener buffer_listener = {on_buffer_release};

/// A release callback with its own event-log tag (the shared listener tags by dones
/// index, which does not tell one callback from another when several answer).
struct cb_watch {
    client* c;
    int tag;
};

void on_tagged_done(void* data, wl_callback*, uint32_t callback_data) {
    auto* w = static_cast<cb_watch*>(data);
    w->c->dones.push_back(callback_data);
    w->c->events.push_back({0, w->tag});
}
const wl_callback_listener tagged_cb_listener = {on_tagged_done};

wl_callback* get_release_tagged(client& c, wl_surface* s, cb_watch& w) {
    wl_callback* cb = wl_surface_get_release(s);
    if (cb) {
        wl_callback_add_listener(cb, &tagged_cb_listener, &w);
        c.created.push_back(reinterpret_cast<wl_proxy*>(cb));
    }
    return cb;
}

void on_wm_ping(void*, xdg_wm_base* b, uint32_t serial) {
    xdg_wm_base_pong(b, serial);
}
const xdg_wm_base_listener wm_base_listener = {on_wm_ping};

struct configure_seen {
    uint32_t serial = 0;
};
void on_xdg_configure(void* data, xdg_surface*, uint32_t serial) {
    static_cast<configure_seen*>(data)->serial = serial;
}
const xdg_surface_listener xdg_configure_listener = {on_xdg_configure};

/// Maps `w`×`h` toplevel on the virtual output (the configure/ack dance the protocol
/// requires): its commits are what damage the output, so the frame clock publishes and
/// the lifecycle tracker's records reach in-flight. Null when it did not map.
wl_surface* map_window(client& c, int w, int h) {
    auto* wm = static_cast<xdg_wm_base*>(bind_global(c, &xdg_wm_base_interface, 1));
    if (!wm)
        return nullptr;
    xdg_wm_base_add_listener(wm, &wm_base_listener, nullptr);
    wl_surface* s = make_surface(c);
    xdg_surface* xs = xdg_wm_base_get_xdg_surface(wm, s);
    c.created.push_back(reinterpret_cast<wl_proxy*>(xs));
    configure_seen cfg{};
    xdg_surface_add_listener(xs, &xdg_configure_listener, &cfg);
    xdg_toplevel* tl = xdg_surface_get_toplevel(xs);
    c.created.push_back(reinterpret_cast<wl_proxy*>(tl));
    wl_surface_commit(s);
    if (wl_display_roundtrip(c.display) < 0 || !cfg.serial)
        return nullptr;
    xdg_surface_ack_configure(xs, cfg.serial);
    wl_surface_attach(s, make_buffer(c, w, h), 0, 0);
    wl_surface_commit(s);
    if (wl_display_roundtrip(c.display) < 0)
        return nullptr;
    return s;
}

/// A real linear ARGB8888 dma-buf as a wl_buffer: a GBM rendering buffer on the test
/// render node exported as a fd and wired through zwp_linux_dmabuf_v1 (GBM is the
/// allocation path the compositor's GL present path itself uses; modifier 0 is
/// DRM_FORMAT_MOD_LINEAR, the pair the compositor advertises). Null when the host has no
/// render node, GBM refuses the allocation, or the global is missing — the caller skips.
wl_buffer* make_dmabuf_buffer(client& c, zwp_linux_dmabuf_v1* dmabuf, int w, int h) {
    const int node = lumen_test::open_render_node();
    if (node < 0)
        return nullptr;
    wl_buffer* b = nullptr;
    if (gbm_device* dev = gbm_create_device(node)) {
        const uint64_t linear = 0; // DRM_FORMAT_MOD_LINEAR
        gbm_bo* bo =
            gbm_bo_create_with_modifiers2(dev, static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                                          GBM_FORMAT_ARGB8888, &linear, 1, GBM_BO_USE_RENDERING);
        if (!bo)
            bo = gbm_bo_create(dev, static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                               GBM_FORMAT_ARGB8888, GBM_BO_USE_LINEAR | GBM_BO_USE_RENDERING);
        if (bo) {
            const uint64_t modifier = gbm_bo_get_modifier(bo);
            if (const int fd = gbm_bo_get_fd(bo); fd >= 0) {
                // Colour the content (best effort): a garbage frame is legal, a fault is not.
                const unsigned size = gbm_bo_get_stride(bo) * static_cast<unsigned>(h);
                if (void* p = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                    p != MAP_FAILED) {
                    auto* px = static_cast<uint32_t*>(p);
                    for (unsigned i = 0; i < size / 4; ++i)
                        px[i] = 0xFF336699u;
                    ::munmap(p, size);
                }
                zwp_linux_buffer_params_v1* params = zwp_linux_dmabuf_v1_create_params(dmabuf);
                if (params) {
                    zwp_linux_buffer_params_v1_add(params, fd, 0, 0,
                                                   static_cast<int32_t>(gbm_bo_get_stride(bo)),
                                                   static_cast<uint32_t>(modifier >> 32),
                                                   static_cast<uint32_t>(modifier & 0xFFFFFFFFu));
                    b = zwp_linux_buffer_params_v1_create_immed(params, w, h, GBM_FORMAT_ARGB8888,
                                                                0);
                    if (b)
                        c.created.push_back(reinterpret_cast<wl_proxy*>(b));
                    zwp_linux_buffer_params_v1_destroy(params);
                }
                // The fd rides the connection buffer until the flush — put it on the wire
                // (the compositor's buffer object owns its received copy) before this copy
                // closes.
                (void)wl_display_flush(c.display);
                ::close(fd);
            }
            gbm_bo_destroy(bo);
        }
        gbm_device_destroy(dev);
    }
    // The render node's fd stays open: open_render_node caches it for the process.
    return b;
}

/// (e) The tracker leg: a committed dma-buf does not release at its commit — its callback
/// sits while the buffer is on screen — and when an shm commit supersedes it, the done(0)
/// answers once, in the same dispatch batch as the dma-buf's wl_buffer.release, when the
/// lifecycle tracker retires it. This is the applied state's hand-off onto the buffer
/// (apply_core) answered by release_wl_buffer_resource — the chain no staged-shm path
/// executes, because an shm buffer is released at its own commit.
void dmabuf_released_at_tracker_retire_case() {
    client c{};
    if (!connect(c)) {
        check("dmabuf-released-at-tracker-retire", false, "could not connect");
        return;
    }
    auto* dmabuf =
        static_cast<zwp_linux_dmabuf_v1*>(bind_global(c, &zwp_linux_dmabuf_v1_interface, 5));
    if (!dmabuf || global_version(c, zwp_linux_dmabuf_v1_interface.name) < 2) {
        std::printf("  SKIP dmabuf-released-at-tracker-retire — no zwp_linux_dmabuf_v1\n");
        disconnect(c);
        return;
    }
    wl_surface* s = map_window(c, 320, 200);
    wl_buffer* d = s ? make_dmabuf_buffer(c, dmabuf, 128, 128) : nullptr;
    if (!s || !d) {
        check("dmabuf-released-at-tracker-retire", false,
              !s ? "the window did not map" : "no dma-buf on this host");
        disconnect(c);
        return;
    }
    buffer_watch wd{&c, 1};
    wl_buffer_add_listener(d, &buffer_listener, &wd);

    (void)get_release(c, s);
    wl_surface_attach(s, d, 0, 0);
    wl_surface_damage(s, 0, 0, 128, 128);
    wl_surface_commit(s);
    pump_roundtrips(c, 8);
    check("dmabuf-held-until-supersede", c.dones.empty(),
          std::format("done events while the dma-buf is current: {}", c.dones.size()));

    // Supersede with an shm update: the applied release callback moves onto the dma-buf,
    // whose tracker record retires at the next completed frame.
    (void)get_release(c, s);
    wl_surface_attach(s, make_buffer(c, 64, 64), 0, 0);
    wl_surface_damage(s, 0, 0, 64, 64);
    wl_surface_commit(s);
    const unsigned seen = pump_for_dones(c, 2);
    pump_roundtrips(c, 3); // a late repeat or second release would show here
    const unsigned d_releases = count_events(c, 1, 1);
    const size_t done_a = event_index(c, 0, 1);
    const size_t rel_d = event_index(c, 1, 1);
    // The done for the dma-buf's callback (dones[1], after the shm's own straight-back)
    // comes first, the release follows it — one batch, the same moment.
    const bool same_moment = done_a != std::string::npos && rel_d == done_a + 1 &&
                             c.events.back().kind == 1 && c.events.back().tag == 1;
    check("done-at-tracker-release",
          seen == 2 && c.dones.size() == 2 && c.dones[0] == 0 && c.dones[1] == 0 &&
              d_releases == 1 && same_moment,
          std::format("done events {}, dma-buf releases {}, done-then-release {}", c.dones.size(),
                      d_releases, same_moment ? 1 : 0));
    const outcome o = finish(c);
    check("dmabuf-tracker-no-error", std::strcmp(o.interface, "none") == 0,
          std::format("final error {}/{}", o.interface, o.code));
}

/// (f) A cached update that re-attaches the dma-buf on screen, superseded before it can
/// apply: on a synchronized subsurface the update stays cached (surface_commit's sync
/// branch) until the parent's next commit, so a newer commit of the same surface merges
/// over a non-empty cached through merge_state. The re-attach's release callback must
/// answer at that dma-buf's retirement — with its release — not at the superseding
/// update's straight-back moment (which carries only its own callback).
void dmabuf_cached_reattach_superseded_case() {
    client c{};
    if (!connect(c)) {
        check("cached-reattach-superseded", false, "could not connect");
        return;
    }
    auto* subco = static_cast<wl_subcompositor*>(bind_global(c, &wl_subcompositor_interface, 1));
    auto* dmabuf =
        static_cast<zwp_linux_dmabuf_v1*>(bind_global(c, &zwp_linux_dmabuf_v1_interface, 5));
    if (!subco || !dmabuf || global_version(c, zwp_linux_dmabuf_v1_interface.name) < 2) {
        std::printf("  SKIP cached-reattach-superseded — no wl_subcompositor or dmabuf\n");
        disconnect(c);
        return;
    }
    wl_surface* parent = map_window(c, 320, 200);
    wl_buffer* d1 = parent ? make_dmabuf_buffer(c, dmabuf, 96, 96) : nullptr;
    if (!parent || !d1) {
        std::printf("  SKIP cached-reattach-superseded — %s\n",
                    !parent ? "the window did not map" : "no dma-buf on this host");
        disconnect(c);
        return;
    }
    buffer_watch wd{&c, 1};
    wl_buffer_add_listener(d1, &buffer_listener, &wd);
    wl_surface* child = make_surface(c);
    wl_subsurface* sub = wl_subcompositor_get_subsurface(subco, child, parent);
    c.created.push_back(reinterpret_cast<wl_proxy*>(sub));
    wl_subsurface_set_sync(sub);
    wl_surface_commit(child); // no content yet: cached, applied with the parent

    cb_watch cw1{&c, 1};
    cb_watch cw2{&c, 2};
    cb_watch cw3{&c, 3};
    // (1) The child commits the dma-buf; it applies with the parent's next update —
    // d1 on screen, cb1 in the applied state.
    (void)get_release_tagged(c, child, cw1);
    wl_surface_attach(child, d1, 0, 0);
    wl_surface_damage(child, 0, 0, 96, 96);
    wl_surface_commit(child);
    wl_surface_attach(parent, make_buffer(c, 320, 200), 0, 0);
    wl_surface_damage(parent, 0, 0, 320, 200);
    wl_surface_commit(parent);
    pump_roundtrips(c, 8);
    // (2) The child re-attaches the dma-buf on screen; sync keeps the update cached.
    // (3) A newer update supersedes it before any apply: merge_state moves the
    // re-attach's callback onto the dma-buf — not into the superseding update.
    (void)get_release_tagged(c, child, cw2);
    wl_surface_attach(child, d1, 0, 0);
    wl_surface_commit(child);
    (void)get_release_tagged(c, child, cw3);
    wl_surface_attach(child, make_buffer(c, 64, 64), 0, 0);
    wl_surface_damage(child, 0, 0, 64, 64);
    wl_surface_commit(child);
    // The parent's next update applies the superseding cached state (cb3 straight-back
    // at that apply) and retires d1 afterwards (cb2, then cb1, then d1's release).
    wl_surface_attach(parent, make_buffer(c, 320, 200), 0, 0);
    wl_surface_damage(parent, 0, 0, 320, 200);
    wl_surface_commit(parent);
    const unsigned seen = pump_for_dones(c, 3);
    pump_roundtrips(c, 3); // late repeats or second releases would show here
    const unsigned d1_releases = count_events(c, 1, 1);
    // cb3 (the superseding shm's own callback) first; the re-attach's cb2 answered at
    // d1's retirement, after it — not at the shm's apply; cb1 with it, d1's release last.
    const size_t done3 = event_index(c, 0, 3);
    const size_t done2 = event_index(c, 0, 2);
    const size_t done1 = event_index(c, 0, 1);
    const size_t rel1 = event_index(c, 1, 1);
    const bool at_its_retire = done3 != std::string::npos && done2 != std::string::npos &&
                               done1 != std::string::npos && rel1 != std::string::npos &&
                               done3 < done2 && done2 < done1 && done2 < rel1 &&
                               c.events.back().kind == 1 && c.events.back().tag == 1;
    check("cached-reattach-answered-at-its-buffer",
          seen == 3 && c.dones.size() == 3 && d1_releases == 1 && at_its_retire,
          std::format("done events {}, d1 releases {}, supersede-then-reattach-then-release {}",
                      c.dones.size(), d1_releases, at_its_retire ? 1 : 0));
    const outcome o = finish(c);
    check("cached-reattach-no-error", std::strcmp(o.interface, "none") == 0,
          std::format("final error {}/{}", o.interface, o.code));
}

#endif // LUMEN_TEST_DMABUF_RELEASE

// ── the cases ────────────────────────────────────────────────────────────────

/// (a) The global at v7, and the callback's answer tied to the buffer's release: nothing
/// before the commit (the old stub answered at once), done(0) once the committed shm
/// buffer goes back — which, staged, is at its own commit.
void advertised_and_released_case() {
    client c{};
    if (!connect(c)) {
        check("advertised-at-7", false, "could not connect");
        return;
    }
    const uint32_t advertised = global_version(c, wl_compositor_interface.name);
    check("advertised-at-7", advertised >= 7,
          std::format("wl_compositor advertised at {}", advertised));
    if (advertised < 7) {
        disconnect(c);
        return;
    }

    wl_surface* s = make_surface(c);
    (void)get_release(c, s);
    // Nothing is committed yet: a callback that answered here would tell the client its
    // buffer is free while it has not even been attached.
    (void)wl_display_roundtrip(c.display);
    (void)wl_display_roundtrip(c.display);
    check("no-done-before-commit", c.dones.empty(),
          std::format("done events before any commit: {}", c.dones.size()));

    wl_surface_attach(s, make_buffer(c, 64, 64), 0, 0);
    wl_surface_damage(s, 0, 0, 64, 64);
    wl_surface_commit(s);
    const unsigned seen = pump_for_dones(c, 1);
    check("done-at-buffer-release", seen == 1 && c.dones[0] == 0,
          std::format("done events after commit: {}, payload {}", seen, seen ? c.dones[0] : 0));
    const outcome o = finish(c);
    check("v7-client-no-error", std::strcmp(o.interface, "none") == 0,
          std::format("final error {}/{}", o.interface, o.code));
}

/// (b) Two get_release requests before one commit: two objects, both served, each once.
void double_get_release_case() {
    client c{};
    if (!connect(c)) {
        check("double-get-release", false, "could not connect");
        return;
    }
    wl_surface* s = make_surface(c);
    (void)get_release(c, s);
    (void)get_release(c, s);
    wl_surface_attach(s, make_buffer(c, 32, 32), 0, 0);
    wl_surface_commit(s);
    const unsigned seen = pump_for_dones(c, 2);
    check("double-get-release", seen == 2 && c.dones[0] == 0 && c.dones[1] == 0,
          std::format("done events: {}, payloads {} {}", seen, seen > 0 ? c.dones[0] : 0,
                      seen > 1 ? c.dones[1] : 0));
    const outcome o = finish(c);
    check("double-get-release-no-error", std::strcmp(o.interface, "none") == 0,
          std::format("final error {}/{}", o.interface, o.code));
}

/// (c) The version gate stays fail closed: a client that binds wl_compositor at 6 gets a
/// v6 wl_surface, and its get_release is the display's invalid-version error — the exact
/// row weston-simple-timing trips over a compositor that serves less than 7.
void v6_get_release_errors_case() {
    client c{};
    if (!connect(c)) {
        check("v6-get-release-errors", false, "could not connect");
        return;
    }
    auto* compositor6 = static_cast<wl_compositor*>(bind_global(c, &wl_compositor_interface, 6));
    if (!compositor6) {
        check("v6-get-release-errors", false, "no wl_compositor global to bind at 6");
        disconnect(c);
        return;
    }
    wl_surface* s = wl_compositor_create_surface(compositor6);
    c.created.push_back(reinterpret_cast<wl_proxy*>(s));
    (void)get_release(c, s);
    const outcome o = finish(c);
    check("v6-get-release-errors",
          std::strcmp(o.interface, "wl_display") == 0 && o.code == WL_DISPLAY_ERROR_INVALID_METHOD,
          std::format("error {}/{} (want wl_display/{} invalid-version)", o.interface, o.code,
                      static_cast<unsigned>(WL_DISPLAY_ERROR_INVALID_METHOD)));
}

/// The request's own error: a release callback committed without a non-null buffer in the
/// same content update is wl_surface.no_buffer.
void no_buffer_error_case() {
    client c{};
    if (!connect(c)) {
        check("no-buffer-error", false, "could not connect");
        return;
    }
    wl_surface* s = make_surface(c);
    (void)get_release(c, s);
    wl_surface_commit(s);
    const outcome o = finish(c);
    check("no-buffer-error",
          std::strcmp(o.interface, "wl_surface") == 0 && o.code == WL_SURFACE_ERROR_NO_BUFFER,
          std::format("error {}/{} (want wl_surface/{} no_buffer)", o.interface, o.code,
                      static_cast<unsigned>(WL_SURFACE_ERROR_NO_BUFFER)));
}

/// (d) A client disconnecting with live release callbacks — one pending, one committed and
/// never read back, and one handed off to a dma-buf's buffer object — must leave the
/// compositor healthy: the next client maps a window and leaves without a protocol error.
void disconnect_with_live_release_case() {
    {
        client c{};
        if (!connect(c)) {
            check("disconnect-live-release", false, "could not connect");
            return;
        }
        wl_surface* s = make_surface(c);
        wl_surface_attach(s, make_buffer(c, 48, 48), 0, 0);
        wl_surface_commit(s);
        (void)get_release(c, s); // pending: no commit will carry it
        wl_surface_attach(s, make_buffer(c, 48, 48), 0, 0);
        wl_surface_commit(s);
        (void)get_release(c, s); // answered server-side, never read
        // No round trips, no dispatch: the client goes mid-flight.
        disconnect(c);
    }
#ifdef LUMEN_TEST_DMABUF_RELEASE
    // The hand-off leg: a committed dma-buf holds its callback while on screen; the next
    // commit moves it onto the dma-buf's buffer object (apply_core's hand-off — no staged
    // shm path executes that: an shm buffer is released at its own commit). One flush
    // delivers both commits — queued requests without a flush point never leave the
    // client, so this is what makes the disconnect real — and the close right after
    // hands the compositor a mid-flight teardown with that hand-off in place. Whatever
    // answers the callback first, the tracker's retire or destroy_buffer inside
    // wl_client_destroy's map iteration, runs with a live handed-off list, and the
    // case's tail check holds the compositor healthy afterwards.
    {
        client c{};
        if (!connect(c)) {
            check("disconnect-live-release", false, "could not connect (hand-off leg)");
            return;
        }
        auto* dmabuf =
            static_cast<zwp_linux_dmabuf_v1*>(bind_global(c, &zwp_linux_dmabuf_v1_interface, 5));
        wl_surface* s = (dmabuf && global_version(c, zwp_linux_dmabuf_v1_interface.name) >= 2)
                            ? map_window(c, 320, 200)
                            : nullptr;
        wl_buffer* d = s ? make_dmabuf_buffer(c, dmabuf, 128, 128) : nullptr;
        if (!s || !d) {
            std::printf("  SKIP disconnect-handoff — %s\n",
                        !s ? "no zwp_linux_dmabuf_v1 or the window did not map"
                           : "no dma-buf on this host");
            disconnect(c);
        } else {
            (void)get_release(c, s);
            wl_surface_attach(s, d, 0, 0);
            wl_surface_commit(s);
            wl_surface_attach(s, make_buffer(c, 64, 64), 0, 0);
            wl_surface_commit(s);
            (void)wl_display_flush(c.display);
            // No round trips, no dispatch: the client goes mid-flight.
            disconnect(c);
        }
    }
#endif
    // The compositor took the teardown (destructor hooks dropped every reference); a
    // second client still works whole.
    client b{};
    if (!connect(b)) {
        check("disconnect-live-release", false, "compositor unhealthy after the disconnect");
        return;
    }
    wl_surface* s = make_surface(b);
    wl_surface_attach(s, make_buffer(b, 64, 64), 0, 0);
    wl_surface_commit(s);
    (void)wl_display_roundtrip(b.display);
    const outcome o = finish(b);
    check("disconnect-live-release", std::strcmp(o.interface, "none") == 0,
          std::format("next client's final error {}/{}", o.interface, o.code));
}

} // namespace

int main() {
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 30.0;
    cfg.virtual_outputs = "800x600";
    lx::compositor::compositor comp{cfg};
    if (auto started = comp.start(); !started) {
        std::fprintf(stderr, "compositor start failed\n");
        return 1;
    }
    std::atomic<bool> pump{true};
    std::thread pump_thread([&] {
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        const int loop_fd = comp.wayland().event_fd();
        unsigned frame = 0;
        while (pump.load(std::memory_order_acquire)) {
            (void)comp.wayland().dispatch(0);
            comp.wayland().flush();
            // One frame per loop: on a virtual output this pump is the frame clock (the
            // harness of test_client_swapchain) — without ticks nothing publishes, and the
            // lifecycle tracker's records never reach in-flight to be retired against the
            // render low-water mark.
            lx::scheduler::frame_tick t{};
            t.timestamp_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
            t.delta_seconds = 1.0 / 30.0;
            t.frame_index = ++frame;
            comp.tick_ui(t);
            comp.wayland().flush();
            (void)comp.render_and_wait();
            comp.run_posted_ui_tasks();
            comp.wayland().flush();
            pollfd pf{loop_fd, POLLIN, 0};
            (void)poll(&pf, 1, 10);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    advertised_and_released_case();
    double_get_release_case();
    v6_get_release_errors_case();
    no_buffer_error_case();
    disconnect_with_live_release_case();
#ifdef LUMEN_TEST_DMABUF_RELEASE
    dmabuf_released_at_tracker_retire_case();
    dmabuf_cached_reattach_superseded_case();
#endif

    pump.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%d cases, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
