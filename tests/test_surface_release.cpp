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
//       and unread — leaves the compositor healthy: the next client maps a window clean;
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
#include <stdint.h>

import std;
import lx.foundation;
import lx.runtime;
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
    static_cast<client*>(data)->dones.push_back(callback_data);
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
/// never read back — must leave the compositor healthy: the next client maps a window and
/// leaves without a protocol error.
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
        while (pump.load(std::memory_order_acquire)) {
            (void)comp.wayland().dispatch(0);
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

    pump.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%d cases, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
