// zwlr_virtual_pointer_manager_v1 v2 (wlr-virtual-pointer-unstable-v1, ADR-007 Part 6) in-process
// against a real compositor (one libwayland-client connection per case; a protocol error is
// fatal to its connection), on two virtual outputs: HEADLESS-1 2000x1000 at (0, 0) and
// HEADLESS-2 1000x1000 at (2000, 0), so the layout is 3000x1000.
//   (a) the global at v2;
//   (b) motion: 100,0 is one `wl_pointer.motion` and one frame; a motion that does not change
//       the 1/256-px position (0,0, or clipped away at the layout edge, over a window) gives
//       nothing; two requests 1/512 px apart are exactly one motion 1/256 px on (the wire's
//       deltas are `fixed`, so the steps go through `motion_absolute`: an extent of 512 per
//       pixel makes one unit 1/512 px);
//   (c) motion_absolute: an output's box, else the layout's (null, and an output since gone);
//       an extent of 0 drops the request; INT32_MAX extents are exact;
//   (d) button: press and release at once, rising serials from the seat's counter, each with
//       its own frame; any non-zero state is pressed; the evdev code passes unchanged;
//   (e) axis: one frame per `frame` request — one axis_source, notches as axis_value120 (v8+)
//       or axis_discrete (v5–7), axis_stop, an empty frame — and nothing before `frame`;
//   (f) invalid_axis and invalid_axis_source, fatal;
//   (g) destroy, and a client's disconnect, release a held button with a serial; pending
//       axes are dropped;
//   (h) none of it is activity (I2): a fired idle notification is not resumed while the event
//       is delivered — a device's motion resumes it;
//   (h2) the guarantee exhaustively (the idle deadline machinery as main runs it since the
//       branch's base): every request type is delivered while a 0 ms notification stands and
//       resumes nothing — a device's motion and button do (the swallow's display-wake half
//       has no headless observable: see not_activity_case's comment);
//   (i) the device path keeps a frame per axis event; and the batch is behind the same
//       grab gate as the device's (a move started with the virtual press's serial);
//   plus the two routing decisions: a virtual press does not ping the client, and a frame
//       with axis data and no source requested says `wheel`.
#include <errno.h>
#include <stdio.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#if defined(LUMEN_HAS_PROTOCOL_GLUE) && defined(LUMEN_PROTOCOL_WLR_VIRTUAL_POINTER_UNSTABLE_V1) && \
    defined(LUMEN_PROTOCOL_EXT_IDLE_NOTIFY_V1)
#include "xdg-shell-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#define LUMEN_TEST_VIRTUAL_POINTER 1
#endif
#include <stdint.h>

#include "scan_builder.hpp"

import std;
import lx.foundation;
import lx.runtime;
import lx.input;
import lx.drm;
import lx.compositor;

#ifndef LUMEN_TEST_VIRTUAL_POINTER

int main() {
    std::printf("SKIP: needs libwayland, ext-idle-notify and the virtual pointer's glue\n");
    return 0;
}

#else

namespace {

const char* const k_socket = "lumen-test-virtual-pointer";

constexpr unsigned k_btn_left = 0x110; // BTN_LEFT
constexpr unsigned k_btn_side = 0x115; // BTN_SIDE
constexpr uint32_t k_vertical = WL_POINTER_AXIS_VERTICAL_SCROLL;
constexpr uint32_t k_horizontal = WL_POINTER_AXIS_HORIZONTAL_SCROLL;
/// The layout is 3000x1000 at the origin: with an extent of 512 per pixel, one unit of
/// `motion_absolute` is 1/512 px.
constexpr uint32_t k_layout_w = 3000 * 512;
constexpr uint32_t k_layout_h = 1000 * 512;

int g_failed = 0;
int g_ran = 0;
lx::compositor::compositor* g_comp = nullptr;
std::mutex* g_lock = nullptr;

struct client {
    wl_display* display = nullptr;
    /// Proxies this client created beyond the globals; disconnect destroys them
    /// (libwayland 1.26 frees no remaining proxy at wl_display_disconnect).
    std::vector<wl_proxy*> created;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    xdg_wm_base* wm_base = nullptr;
    wl_shm* shm = nullptr;
    wl_seat* seat = nullptr;
    struct global {
        std::string iface;
        uint32_t name = 0;
        uint32_t version = 0;
    };
    std::vector<global> globals;
    /// xdg_wm_base pings received (each answered at once).
    unsigned pings = 0;
};

void on_global(void* data, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    auto* c = static_cast<client*>(data);
    c->globals.push_back({iface, name, version});
    if (std::strcmp(iface, wl_compositor_interface.name) == 0)
        c->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(r, name, &wl_compositor_interface, version < 6 ? version : 6));
    else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0)
        c->wm_base =
            static_cast<xdg_wm_base*>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
    else if (std::strcmp(iface, wl_shm_interface.name) == 0)
        c->shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
    else if (std::strcmp(iface, wl_seat_interface.name) == 0 && !c->seat)
        c->seat = static_cast<wl_seat*>(
            wl_registry_bind(r, name, &wl_seat_interface, version < 9 ? version : 9));
}
void on_global_remove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener registry_listener = {on_global, on_global_remove};

const xdg_wm_base_listener wm_listener = {[](void* data, xdg_wm_base* wm, uint32_t serial) {
    ++static_cast<client*>(data)->pings;
    xdg_wm_base_pong(wm, serial);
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
    if (c.wm_base)
        xdg_wm_base_add_listener(c.wm_base, &wm_listener, &c);
    return true;
}

/// Takes a proxy off the tracked list after its typed destroy request ran (a second
/// wl_proxy_destroy would be UB).
void untrack(client& c, wl_proxy* p) {
    if (auto it = std::find(c.created.begin(), c.created.end(), p); it != c.created.end())
        c.created.erase(it);
}

/// Full client teardown: destroy what the case left tracked (newest first), then the bound
/// globals. `wl_display_disconnect` frees the bound proxies but leaks the registry proxy
/// (libwayland 1.26 leaves the display's own map entry), so the registry goes first.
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
    if (c.seat)
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(c.seat));
    if (c.shm)
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(c.shm));
    if (c.wm_base)
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(c.wm_base));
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

struct outcome {
    const char* interface = "none";
    uint32_t code = 0;
};

outcome finish(client& c) {
    (void)wl_display_roundtrip(c.display);
    outcome o{};
    if (wl_display_get_error(c.display) == EPROTO) {
        const wl_interface* iface = nullptr;
        uint32_t id = 0;
        o.code = wl_display_get_protocol_error(c.display, &iface, &id);
        o.interface = iface ? iface->name : "[destroyed]";
    }
    disconnect(c);
    return o;
}

void expect(const char* name, const char* interface, uint32_t code,
            const std::function<void(client&)>& body) {
    ++g_ran;
    client c{};
    if (!connect(c)) {
        std::printf("  FAIL  %s — could not connect\n", name);
        ++g_failed;
        return;
    }
    body(c);
    const outcome o = finish(c);
    const bool ok = std::strcmp(o.interface, interface) == 0 && o.code == code;
    std::printf("  %s  %s — got %s/%u, want %s/%u\n", ok ? "PASS" : "FAIL", name, o.interface,
                o.code, interface, code);
    if (!ok)
        ++g_failed;
}

void check(const char* name, bool ok, const std::string& detail) {
    ++g_ran;
    std::printf("  %s  %s — %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    if (!ok)
        ++g_failed;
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

struct configured {
    uint32_t serial = 0;
};

struct window {
    wl_surface* surface = nullptr;
    xdg_surface* xdg = nullptr;
    xdg_toplevel* toplevel = nullptr;
    configured cfg{};
};

const xdg_surface_listener xdg_listener = {[](void* data, xdg_surface*, uint32_t serial) {
    static_cast<configured*>(data)->serial = serial;
}};
const xdg_toplevel_listener toplevel_listener = {
    [](void*, xdg_toplevel*, int32_t, int32_t, wl_array*) {}, [](void*, xdg_toplevel*) {},
    [](void*, xdg_toplevel*, int32_t, int32_t) {}, [](void*, xdg_toplevel*, wl_array*) {}};

void attach(client& c, window& w, int width, int height) {
    wl_surface_attach(w.surface, make_buffer(c, width, height), 0, 0);
    wl_surface_commit(w.surface);
}

void map_window(client& c, window& w, const char* app_id, int width = 300, int height = 200) {
    w.surface = wl_compositor_create_surface(c.compositor);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.surface));
    w.xdg = xdg_wm_base_get_xdg_surface(c.wm_base, w.surface);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.xdg));
    xdg_surface_add_listener(w.xdg, &xdg_listener, &w.cfg);
    w.toplevel = xdg_surface_get_toplevel(w.xdg);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.toplevel));
    xdg_toplevel_add_listener(w.toplevel, &toplevel_listener, &w);
    xdg_toplevel_set_app_id(w.toplevel, app_id);
    wl_surface_commit(w.surface);
    (void)wl_display_roundtrip(c.display);
    xdg_surface_ack_configure(w.xdg, w.cfg.serial);
    attach(c, w, width, height);
    (void)wl_display_roundtrip(c.display);
    (void)wl_display_roundtrip(c.display);
}

lx::toplevel_id window_id(const char* app_id, lx::rect2i* geometry = nullptr) {
    std::lock_guard<std::mutex> hold(*g_lock);
    lx::toplevel_id out{};
    lx::rect2i g{};
    g_comp->toplevels().for_each([&](const lx::compositor::toplevel_record& r) {
        if (r.app_id && std::strcmp(r.app_id, app_id) == 0 && r.id.id() > out.id()) {
            out = r.id;
            g = r.geometry;
        }
    });
    if (geometry)
        *geometry = g;
    return out;
}

void settle(client& c) {
    (void)wl_display_roundtrip(c.display);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    (void)wl_display_roundtrip(c.display);
}

struct pos {
    double x = 0;
    double y = 0;
};

pos seat_pos() {
    std::lock_guard<std::mutex> hold(*g_lock);
    return {g_comp->seats().seat().pointer_x(), g_comp->seats().seat().pointer_y()};
}

std::string text(const pos& p) {
    return "{" + std::format("{:.9}", p.x) + "," + std::format("{:.9}", p.y) + "}";
}

bool near(const pos& p, double x, double y, double eps = 1e-6) {
    return std::fabs(p.x - x) < eps && std::fabs(p.y - y) < eps;
}

// ── what the client hears on its wl_pointer ──

/// Every event as one token, in order. Serials are kept apart in `serials` (one per enter,
/// leave and button, in order): they are compared, not printed.
struct ptr_log {
    std::vector<std::string> trace;
    std::vector<unsigned> serials;
    double sx = -1;
    double sy = -1;

    static std::string fx(wl_fixed_t v) { return std::format("{}", wl_fixed_to_double(v)); }
    std::string since(std::size_t mark) const {
        std::string out;
        for (std::size_t i = mark; i < trace.size(); ++i)
            out += (out.empty() ? "" : ",") + trace[i];
        return out;
    }
    unsigned last_serial() const { return serials.empty() ? 0 : serials.back(); }
};

const wl_pointer_listener ptr_listener = {
    [](void* d, wl_pointer*, uint32_t serial, wl_surface*, wl_fixed_t x, wl_fixed_t y) {
        auto* l = static_cast<ptr_log*>(d);
        l->serials.push_back(serial);
        l->sx = wl_fixed_to_double(x);
        l->sy = wl_fixed_to_double(y);
        l->trace.push_back("enter " + ptr_log::fx(x) + "," + ptr_log::fx(y));
    },
    [](void* d, wl_pointer*, uint32_t serial, wl_surface*) {
        auto* l = static_cast<ptr_log*>(d);
        l->serials.push_back(serial);
        l->trace.push_back("leave");
    },
    [](void* d, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
        auto* l = static_cast<ptr_log*>(d);
        l->sx = wl_fixed_to_double(x);
        l->sy = wl_fixed_to_double(y);
        l->trace.push_back("motion " + ptr_log::fx(x) + "," + ptr_log::fx(y));
    },
    [](void* d, wl_pointer*, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
        auto* l = static_cast<ptr_log*>(d);
        l->serials.push_back(serial);
        l->trace.push_back(std::format("button {} {} t={}", button,
                                       state == WL_POINTER_BUTTON_STATE_PRESSED ? "down" : "up",
                                       time));
    },
    [](void* d, wl_pointer*, uint32_t time, uint32_t axis, wl_fixed_t value) {
        static_cast<ptr_log*>(d)->trace.push_back("axis " + std::to_string(axis) + " " +
                                                  ptr_log::fx(value) +
                                                  " t=" + std::to_string(time));
    },
    [](void* d, wl_pointer*) { static_cast<ptr_log*>(d)->trace.push_back("frame"); },
    [](void* d, wl_pointer*, uint32_t source) {
        static_cast<ptr_log*>(d)->trace.push_back("axis_source " + std::to_string(source));
    },
    [](void* d, wl_pointer*, uint32_t time, uint32_t axis) {
        static_cast<ptr_log*>(d)->trace.push_back("axis_stop " + std::to_string(axis) +
                                                  " t=" + std::to_string(time));
    },
    [](void* d, wl_pointer*, uint32_t axis, int32_t discrete) {
        static_cast<ptr_log*>(d)->trace.push_back("axis_discrete " + std::to_string(axis) + " " +
                                                  std::to_string(discrete));
    },
    [](void* d, wl_pointer*, uint32_t axis, int32_t value120) {
        static_cast<ptr_log*>(d)->trace.push_back("axis_value120 " + std::to_string(axis) + " " +
                                                  std::to_string(value120));
    },
    [](void* d, wl_pointer*, uint32_t axis, uint32_t direction) {
        static_cast<ptr_log*>(d)->trace.push_back(
            "axis_relative_direction " + std::to_string(axis) + " " + std::to_string(direction));
    }};

/// A `wl_pointer` at `version` (the seat is bound at 9; an older pointer binds a second seat).
wl_pointer* add_pointer(client& c, ptr_log& log, uint32_t version) {
    wl_seat* seat = c.seat;
    if (version < 9) {
        seat = static_cast<wl_seat*>(bind_global(c, &wl_seat_interface, version));
        if (!seat)
            return nullptr;
    }
    wl_pointer* p = wl_seat_get_pointer(seat);
    c.created.push_back(reinterpret_cast<wl_proxy*>(p));
    wl_pointer_add_listener(p, &ptr_listener, &log);
    (void)wl_display_roundtrip(c.display);
    return p && wl_proxy_get_version(reinterpret_cast<wl_proxy*>(p)) == version ? p : nullptr;
}

zwlr_virtual_pointer_manager_v1* manager(client& c) {
    auto* m = static_cast<zwlr_virtual_pointer_manager_v1*>(
        bind_global(c, &zwlr_virtual_pointer_manager_v1_interface, 2));
    (void)wl_display_roundtrip(c.display);
    return m && zwlr_virtual_pointer_manager_v1_get_version(m) == 2 ? m : nullptr;
}

zwlr_virtual_pointer_v1* make_vp(client& c, zwlr_virtual_pointer_manager_v1* m,
                                 wl_output* output = nullptr) {
    auto* vp =
        output
            ? zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(m, nullptr, output)
            : zwlr_virtual_pointer_manager_v1_create_virtual_pointer(m, nullptr);
    c.created.push_back(reinterpret_cast<wl_proxy*>(vp));
    (void)wl_display_roundtrip(c.display);
    return vp;
}

/// `motion_absolute` to the global pixel (x, y), over the layout's box.
void abs_to(zwlr_virtual_pointer_v1* vp, int x, int y, uint32_t time = 1000) {
    zwlr_virtual_pointer_v1_motion_absolute(vp, time, static_cast<uint32_t>(x) * 512,
                                            static_cast<uint32_t>(y) * 512, k_layout_w, k_layout_h);
}

/// (x / x_extent, y / y_extent) of whichever box the pointer maps onto.
void rel_to(zwlr_virtual_pointer_v1* vp, uint32_t x, uint32_t y, uint32_t x_extent,
            uint32_t y_extent) {
    zwlr_virtual_pointer_v1_motion_absolute(vp, 1000, x, y, x_extent, y_extent);
}

// ── outputs ──

struct output_info {
    wl_output* output = nullptr;
    int32_t x = -1;
    int32_t y = 0;
    unsigned dones = 0;
};

const wl_output_listener output_listener = {
    [](void* d, wl_output*, int32_t x, int32_t y, int32_t, int32_t, int32_t, const char*,
       const char*, int32_t) {
        auto* o = static_cast<output_info*>(d);
        o->x = x;
        o->y = y;
    },
    [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
    [](void* d, wl_output*) { ++static_cast<output_info*>(d)->dones; },
    [](void*, wl_output*, int32_t) {},
    [](void*, wl_output*, const char*) {},
    [](void*, wl_output*, const char*) {}};

/// Binds every wl_output global there is (at v3); they are returned in registry order.
unsigned bind_outputs(client& c, std::vector<output_info>& outs) {
    size_t outputs = 0;
    for (const auto& g : c.globals)
        outputs += g.iface == wl_output_interface.name;
    outs.clear();
    outs.resize(outputs); // fixed from here: each listener's data is an element's address
    size_t next = 0;
    for (const auto& g : c.globals) {
        if (g.iface != wl_output_interface.name)
            continue;
        wl_output* output =
            static_cast<wl_output*>(wl_registry_bind(c.registry, g.name, &wl_output_interface, 3));
        c.created.push_back(reinterpret_cast<wl_proxy*>(output));
        outs[next].output = output;
        wl_output_add_listener(output, &output_listener, &outs[next]);
        ++next;
    }
    (void)wl_display_roundtrip(c.display);
    (void)wl_display_roundtrip(c.display);
    return static_cast<unsigned>(outs.size());
}

/// The bound output whose logical position is x (null: none).
wl_output* output_at_x(const std::vector<output_info>& outs, int32_t x) {
    for (const auto& o : outs)
        if (o.x == x)
            return o.output;
    return nullptr;
}

// ── cases ──

void globals_case() {
    client c{};
    if (!connect(c)) {
        check("globals", false, "connect");
        return;
    }
    const uint32_t v = global_version(c, "zwlr_virtual_pointer_manager_v1");
    const uint32_t seat = global_version(c, "wl_seat");
    auto* m = manager(c);
    check("globals: zwlr_virtual_pointer_manager_v1 v2 (and wl_seat ≥ 8, for axis_value120)",
          v == 2 && seat >= 8 && m,
          "manager v" + std::to_string(v) + " seat v" + std::to_string(seat));
    disconnect(c);
}

void motion_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("motion: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    window w{};
    map_window(c, w, "vp-motion");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-motion", &g) || g.width < 300 || g.height < 200 || !m) {
        check("motion: setup", false, "map / manager");
        disconnect(c);
        return;
    }
    // A point inside the window, on whole pixels.
    const int x0 = g.x + 150;
    const int y0 = g.y + 100;
    auto* vp = make_vp(c, m);
    abs_to(vp, x0, y0);
    settle(c);
    check("motion: an absolute move onto the window is an `enter` carrying the position",
          log.trace.size() == 2 && log.trace[0] == "enter 150,100" && log.trace[1] == "frame" &&
              near(seat_pos(), x0, y0),
          log.since(0) + " seat " + text(seat_pos()));

    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_motion(vp, 1000, wl_fixed_from_int(100), 0);
    settle(c);
    check("motion: 100,0 is one `wl_pointer.motion` and one frame",
          log.since(mark) == "motion 250,100,frame" && near(seat_pos(), x0 + 100, y0),
          "\"" + log.since(mark) + "\" seat " + text(seat_pos()));

    mark = log.trace.size();
    zwlr_virtual_pointer_v1_motion(vp, 1001, 0, 0);
    settle(c);
    check("motion: 0,0 gives nothing (no motion, no frame)", log.since(mark).empty(),
          "\"" + log.since(mark) + "\"");

    mark = log.trace.size();
    abs_to(vp, x0 + 100, y0, 1002); // back to the whole pixel
    settle(c);
    check("motion: an absolute move that does not change the 1/256-px position gives nothing",
          log.since(mark).empty(), "\"" + log.since(mark) + "\"");

    // The wire's `motion` deltas are `fixed` (1/256 px is its smallest step), so the 1/512
    // steps are absolute: one unit is 1/512 px. Whichever of the two lands on the next
    // 1/256 px is the one motion.
    mark = log.trace.size();
    abs_to(vp, x0 + 100, y0, 1003);
    zwlr_virtual_pointer_v1_motion_absolute(vp, 1004, static_cast<uint32_t>(x0 + 100) * 512 + 1,
                                            static_cast<uint32_t>(y0) * 512, k_layout_w,
                                            k_layout_h);
    zwlr_virtual_pointer_v1_motion_absolute(vp, 1005, static_cast<uint32_t>(x0 + 100) * 512 + 2,
                                            static_cast<uint32_t>(y0) * 512, k_layout_w,
                                            k_layout_h);
    settle(c);
    check("motion: two requests 1/512 px apart are exactly one motion, 1/256 px from the "
          "previous position",
          log.since(mark) == "motion 250.00390625,100,frame", "\"" + log.since(mark) + "\"");

    // Fullscreen on the second output: its right edge is the layout's, and a window is under
    // the pointer there.
    std::vector<output_info> outs;
    bind_outputs(c, outs);
    xdg_toplevel_set_fullscreen(w.toplevel, output_at_x(outs, 2000));
    (void)wl_display_roundtrip(c.display);
    xdg_surface_ack_configure(w.xdg, w.cfg.serial);
    attach(c, w, 1000, 1000);
    (void)wl_display_roundtrip(c.display);
    (void)wl_display_roundtrip(c.display);
    settle(c);
    (void)window_id("vp-motion", &g);
    mark = log.trace.size();
    abs_to(vp, 2999, 500, 1006);
    settle(c);
    // (The window kept pointer focus while it moved: this is a `motion`, not an `enter`.)
    const bool on_edge = near(seat_pos(), 2999, 500) && log.trace.size() == mark + 2 &&
                         log.trace[mark] == "motion 999,500" && log.trace[mark + 1] == "frame";
    check("motion: a window fullscreen on the last output reaches the layout's edge — the "
          "pointer is on it, with pointer focus",
          g.x == 2000 && g.y == 0 && g.width == 1000 && g.height == 1000 && on_edge,
          "window {" + std::to_string(g.x) + "," + std::to_string(g.y) + " " +
              std::to_string(g.width) + "x" + std::to_string(g.height) + "} seat " +
              text(seat_pos()) + " \"" + log.since(mark) + "\"");
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_motion(vp, 1007, wl_fixed_from_int(50), 0);
    settle(c);
    check("motion: clipped away at the layout edge gives nothing",
          log.since(mark).empty() && near(seat_pos(), 2999, 500),
          "\"" + log.since(mark) + "\" seat " + text(seat_pos()));
    disconnect(c);
}

void absolute_case() {
    client c{};
    if (!connect(c)) {
        check("motion_absolute: setup", false, "connect");
        return;
    }
    auto* m = manager(c);
    std::vector<output_info> outs;
    bind_outputs(c, outs);
    wl_output* out1 = output_at_x(outs, 0);
    wl_output* out2 = output_at_x(outs, 2000);
    std::string where;
    for (const auto& o : outs)
        where += " x=" + std::to_string(o.x) + ",y=" + std::to_string(o.y) +
                 ",done=" + std::to_string(o.dones);
    if (!m || !out1 || !out2 || outs.size() != 2) {
        check("motion_absolute: setup", false,
              "manager / two outputs: " + std::to_string(outs.size()) + where);
        disconnect(c);
        return;
    }
    // (0.5, 0.5) of whichever box the pointer maps onto.
    const auto centre = [&](zwlr_virtual_pointer_v1* vp) {
        rel_to(vp, 500000, 512000, 1000000, 1024000);
        settle(c);
        return seat_pos();
    };
    const pos on_output = centre(make_vp(c, m, out2));
    check("motion_absolute: with an output it maps onto that output's box",
          near(on_output, 2500, 500), text(on_output));
    zwlr_virtual_pointer_v1* layout_vp = make_vp(c, m);
    const pos on_layout = centre(layout_vp);
    check("motion_absolute: without an output it maps onto the whole layout",
          near(on_layout, 1500, 500), text(on_layout));

    // Extents of 0: the request is dropped, whichever is 0.
    rel_to(layout_vp, 123, 456, 0, 10);
    settle(c);
    const bool dropped_x = near(seat_pos(), 1500, 500);
    rel_to(layout_vp, 123, 456, 10, 0);
    settle(c);
    check("motion_absolute: an extent of 0 drops the request",
          dropped_x && near(seat_pos(), 1500, 500), text(seat_pos()));

    // wayvnc's shape: x * INT32_MAX over INT32_MAX — no 32-bit product on the way.
    rel_to(make_vp(c, m, out1), INT32_MAX / 2, INT32_MAX / 4, INT32_MAX, INT32_MAX);
    settle(c);
    const double ex =
        (static_cast<double>(INT32_MAX / 2) / static_cast<double>(INT32_MAX)) * 2000.0;
    const double ey =
        (static_cast<double>(INT32_MAX / 4) / static_cast<double>(INT32_MAX)) * 1000.0;
    const pos exact = seat_pos();
    check("motion_absolute: INT32_MAX extents are exact", exact.x == ex && exact.y == ey,
          text(exact) + " want {" + std::format("{:.9}", ex) + "," + std::format("{:.9}", ey) +
              "}");
    disconnect(c);
}

void button_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("button: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    window w{};
    map_window(c, w, "vp-button");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-button", &g) || g.width < 300 || g.height < 200 || !m) {
        check("button: setup", false, "map / manager");
        disconnect(c);
        return;
    }
    auto* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);

    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1000, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
    settle(c);
    const unsigned s_press = log.last_serial();
    check("button: a press is delivered at once, with its own frame",
          log.since(mark) == "button 272 down t=1000,frame" && s_press != 0,
          "\"" + log.since(mark) + "\" serial " + std::to_string(s_press));
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1010, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
    settle(c);
    const unsigned s_release = log.last_serial();
    bool noted = false;
    {
        // The router notes serials per client: the one with pointer focus is this client's.
        std::lock_guard<std::mutex> hold(*g_lock);
        void* focus = g_comp->input().pointer_focus_client();
        noted = focus && g_comp->input().serials().delivered(focus, s_press) &&
                g_comp->input().serials().delivered(focus, s_release) &&
                g_comp->input().serials().last_button_press(focus) == s_press;
    }
    check("button: the release follows at once with a rising serial from the seat's counter "
          "(nothing else took one in between: no ping), in its own frame",
          log.since(mark) == "button 272 up t=1010,frame" && s_release == s_press + 1 && noted,
          "\"" + log.since(mark) + "\" serials " + std::to_string(s_press) + "," +
              std::to_string(s_release));
    // Any non-zero state is a press (wlroots); the evdev code passes through unchanged.
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1020, k_btn_left, 7);
    settle(c);
    zwlr_virtual_pointer_v1_button(vp, 1030, k_btn_left, 0);
    settle(c);
    check("button: any non-zero state is a press",
          log.since(mark) == "button 272 down t=1020,frame,button 272 up t=1030,frame",
          "\"" + log.since(mark) + "\"");
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1040, k_btn_side, 1);
    settle(c);
    zwlr_virtual_pointer_v1_button(vp, 1050, k_btn_side, 0);
    settle(c);
    check("button: the evdev code is passed through unchanged",
          log.since(mark) == "button 277 down t=1040,frame,button 277 up t=1050,frame",
          "\"" + log.since(mark) + "\"");
    disconnect(c);
}

void axis_case() {
    client c{};
    ptr_log log9{};
    ptr_log log5{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log9, 9) || !add_pointer(c, log5, 5)) {
        check("axis: setup", false, "connect / globals / pointers");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    window w{};
    map_window(c, w, "vp-axis");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-axis", &g) || g.width < 300 || g.height < 200 || !m) {
        check("axis: setup", false, "map / manager");
        disconnect(c);
        return;
    }
    auto* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);

    // What both pointers heard since their marks: v9 (notches as axis_value120) and v5
    // (axis_discrete; axis_source and axis_stop are since 5, frame's own version).
    std::size_t m9 = log9.trace.size();
    std::size_t m5 = log5.trace.size();
    const auto heard = [&](const char* name, const char* want9, const char* want5) {
        settle(c);
        check(name, log9.since(m9) == want9 && log5.since(m5) == want5,
              "v9 \"" + log9.since(m9) + "\" v5 \"" + log5.since(m5) + "\"");
        m9 = log9.trace.size();
        m5 = log5.trace.size();
    };

    // wlrctl's scroll: axis_source(FINGER) + axis, then axis_source + axis_stop.
    zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_FINGER);
    zwlr_virtual_pointer_v1_axis(vp, 1000, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: axis_source + axis + frame is one frame holding axis_source, axis, frame",
          "axis_source 1,axis 0 15 t=1000,frame", "axis_source 1,axis 0 15 t=1000,frame");

    zwlr_virtual_pointer_v1_axis_discrete(vp, 1010, k_vertical, wl_fixed_from_double(15.0), 1);
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: axis_discrete + frame is axis_value120 120 and axis 15 inside that frame "
          "(axis_discrete 1 on v5), with no source asked for: wheel",
          "axis_source 0,axis_value120 0 120,axis 0 15 t=1010,frame",
          "axis_source 0,axis_discrete 0 1,axis 0 15 t=1010,frame");

    zwlr_virtual_pointer_v1_axis_discrete(vp, 1020, k_vertical, wl_fixed_from_double(15.0), 1);
    zwlr_virtual_pointer_v1_axis_discrete(vp, 1021, k_vertical, wl_fixed_from_double(15.0), 1);
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: two axis_discrete on one axis give one (the later one)",
          "axis_source 0,axis_value120 0 120,axis 0 15 t=1021,frame",
          "axis_source 0,axis_discrete 0 1,axis 0 15 t=1021,frame");

    zwlr_virtual_pointer_v1_axis_stop(vp, 1030, k_vertical);
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: axis_stop is wl_pointer.axis_stop inside its frame",
          "axis_source 0,axis_stop 0 t=1030,frame", "axis_source 0,axis_stop 0 t=1030,frame");

    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: a frame with nothing pending is one empty frame", "frame", "frame");

    zwlr_virtual_pointer_v1_axis(vp, 1040, k_vertical, wl_fixed_from_double(15.0));
    heard("axis: nothing is sent before the frame request", "", "");
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: ... and the frame delivers what was pending",
          "axis_source 0,axis 0 15 t=1040,frame", "axis_source 0,axis 0 15 t=1040,frame");

    zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    zwlr_virtual_pointer_v1_axis(vp, 1050, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_axis(vp, 1050, k_horizontal, wl_fixed_from_double(3.0));
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: both axes in one frame share one axis_source and one frame",
          "axis_source 2,axis 0 15 t=1050,axis 1 3 t=1050,frame",
          "axis_source 2,axis 0 15 t=1050,axis 1 3 t=1050,frame");

    // A later request on an axis replaces the earlier: a stop clears a value, a value a stop.
    zwlr_virtual_pointer_v1_axis(vp, 1060, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_axis_stop(vp, 1061, k_vertical);
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: a stop after a value on an axis is the stop",
          "axis_source 0,axis_stop 0 t=1061,frame", "axis_source 0,axis_stop 0 t=1061,frame");
    zwlr_virtual_pointer_v1_axis_stop(vp, 1070, k_vertical);
    zwlr_virtual_pointer_v1_axis(vp, 1071, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: a value after a stop on an axis is the value",
          "axis_source 0,axis 0 15 t=1071,frame", "axis_source 0,axis 0 15 t=1071,frame");

    zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_WHEEL_TILT);
    zwlr_virtual_pointer_v1_axis(vp, 1080, k_horizontal, wl_fixed_from_double(2.0));
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: wheel_tilt (3) is a valid source — the bound of axis_source",
          "axis_source 3,axis 1 2 t=1080,frame", "axis_source 3,axis 1 2 t=1080,frame");

    zwlr_virtual_pointer_v1_axis(vp, 1090, k_vertical, 0);
    zwlr_virtual_pointer_v1_frame(vp);
    heard("axis: a value of 0 is the axis's stop", "axis_source 0,axis_stop 0 t=1090,frame",
          "axis_source 0,axis_stop 0 t=1090,frame");
    disconnect(c);
}

void error_cases() {
    const auto vp_of = [](client& c) -> zwlr_virtual_pointer_v1* {
        auto* m = manager(c);
        return m ? make_vp(c, m) : nullptr;
    };
    expect("errors: axis = 2 is invalid_axis, and fatal", "zwlr_virtual_pointer_v1",
           ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS, [&](client& c) {
               zwlr_virtual_pointer_v1_axis(vp_of(c), 1000, 2, wl_fixed_from_double(15.0));
           });
    expect("errors: axis_stop = 2 is invalid_axis", "zwlr_virtual_pointer_v1",
           ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS,
           [&](client& c) { zwlr_virtual_pointer_v1_axis_stop(vp_of(c), 1000, 2); });
    expect("errors: axis_discrete = 2 is invalid_axis", "zwlr_virtual_pointer_v1",
           ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS, [&](client& c) {
               zwlr_virtual_pointer_v1_axis_discrete(vp_of(c), 1000, 2, wl_fixed_from_double(15.0),
                                                     1);
           });
    expect("errors: axis_source = 4 is invalid_axis_source", "zwlr_virtual_pointer_v1",
           ZWLR_VIRTUAL_POINTER_V1_ERROR_INVALID_AXIS_SOURCE,
           [&](client& c) { zwlr_virtual_pointer_v1_axis_source(vp_of(c), 4); });
}

void destroy_case() {
    // The pointer's owner is also the window's: destroy releases the button to itself.
    {
        client c{};
        ptr_log log{};
        if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
            check("destroy: setup", false, "connect / globals / pointer");
            disconnect(c);
            return;
        }
        auto* m = manager(c);
        window w{};
        map_window(c, w, "vp-destroy");
        settle(c);
        lx::rect2i g{};
        if (!window_id("vp-destroy", &g) || g.width < 300 || g.height < 200 || !m) {
            check("destroy: setup", false, "map / manager");
            disconnect(c);
            return;
        }
        zwlr_virtual_pointer_v1* vp = make_vp(c, m);
        abs_to(vp, g.x + 150, g.y + 100);
        settle(c);
        zwlr_virtual_pointer_v1_button(vp, 1000, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
        settle(c);
        const unsigned s_press = log.last_serial();
        std::size_t mark = log.trace.size();
        zwlr_virtual_pointer_v1_destroy(vp);
        untrack(c, reinterpret_cast<wl_proxy*>(vp));
        settle(c);
        const unsigned s_release = log.last_serial();
        // The release is stamped with the compositor's clock (no request carries its time).
        check("destroy: a held button is released in its own frame",
              log.trace.size() == mark + 2 && log.trace[mark].starts_with("button 272 up t=") &&
                  log.trace[mark + 1] == "frame",
              "\"" + log.since(mark) + "\"");
        check("destroy: ... with a rising serial", s_release > s_press,
              std::to_string(s_press) + " → " + std::to_string(s_release));
        // The seat is clean: the button presses and releases again.
        zwlr_virtual_pointer_v1* again = make_vp(c, m);
        mark = log.trace.size();
        zwlr_virtual_pointer_v1_button(again, 1010, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
        zwlr_virtual_pointer_v1_button(again, 1020, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
        settle(c);
        check("destroy: after it the button presses and releases again",
              log.since(mark) == "button 272 down t=1010,frame,button 272 up t=1020,frame",
              "\"" + log.since(mark) + "\"");
        disconnect(c);
    }
    // A client that disconnects with a button held: the focus (another client's window) gets
    // the release; the axes it left pending are dropped.
    {
        client owner{};
        ptr_log log{};
        if (!connect(owner) || !owner.wm_base || !add_pointer(owner, log, 9)) {
            check("disconnect: setup", false, "connect / globals / pointer");
            disconnect(owner);
            return;
        }
        window w{};
        map_window(owner, w, "vp-owner");
        settle(owner);
        lx::rect2i g{};
        client ctrl{};
        if (!window_id("vp-owner", &g) || g.width < 300 || g.height < 200 || !connect(ctrl) ||
            !manager(ctrl)) {
            check("disconnect: setup", false, "map / controller connect");
            disconnect(ctrl);
            disconnect(owner);
            return;
        }
        zwlr_virtual_pointer_v1* vp = make_vp(ctrl, manager(ctrl));
        abs_to(vp, g.x + 150, g.y + 100);
        zwlr_virtual_pointer_v1_button(vp, 1000, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
        (void)wl_display_roundtrip(ctrl.display); // its requests go out
        settle(owner);
        std::size_t mark = log.trace.size();
        check("disconnect: the controller's press reached the window's owner",
              log.trace.size() >= 2 &&
                  log.trace[log.trace.size() - 2] == "button 272 down t=1000" &&
                  log.trace.back() == "frame",
              "\"" + log.since(0) + "\"");
        const unsigned s_press = log.last_serial();
        mark = log.trace.size();
        zwlr_virtual_pointer_v1_axis(vp, 1010, k_vertical, wl_fixed_from_double(15.0));
        disconnect(ctrl); // no frame came: the axis is still pending, the button still held
        settle(owner);
        settle(owner);
        check("disconnect: a client that leaves with a button held releases it to the focus, "
              "with a rising serial and its frame; its pending axes are dropped",
              log.trace.size() == mark + 2 && log.trace[mark].starts_with("button 272 up t=") &&
                  log.trace[mark + 1] == "frame" && log.last_serial() > s_press,
              "\"" + log.since(mark) + "\"");
        disconnect(owner);
    }
}

void idle_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("idle: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    struct idle_log {
        std::string events;
    } idle;
    const ext_idle_notification_v1_listener idle_listener = {
        [](void* d, ext_idle_notification_v1*) { static_cast<idle_log*>(d)->events += "idled,"; },
        [](void* d, ext_idle_notification_v1*) {
            static_cast<idle_log*>(d)->events += "resumed,";
        }};
    auto* m = manager(c);
    auto* notifier =
        static_cast<ext_idle_notifier_v1*>(bind_global(c, &ext_idle_notifier_v1_interface, 2));
    window w{};
    map_window(c, w, "vp-idle");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-idle", &g) || g.width < 300 || g.height < 200 || !m || !notifier ||
        !c.seat) {
        check("idle: setup", false, "map / manager / notifier");
        disconnect(c);
        return;
    }
    // A 0 ms notification is idled at once — and again right after each resume.
    auto* n = ext_idle_notifier_v1_get_idle_notification(notifier, 0, c.seat);
    c.created.push_back(reinterpret_cast<wl_proxy*>(n));
    ext_idle_notification_v1_add_listener(n, &idle_listener, &idle);
    (void)wl_display_roundtrip(c.display);
    check("idle: a 0 ms notification is idled at once", idle.events == "idled,", idle.events);

    zwlr_virtual_pointer_v1* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);
    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_motion(vp, 1000, wl_fixed_from_int(10), 0);
    settle(c);
    check("idle: virtual motion is delivered and does not resume it",
          log.since(mark) == "motion 160,100,frame" && idle.events == "idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1010, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
    zwlr_virtual_pointer_v1_button(vp, 1020, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
    settle(c);
    check("idle: a virtual press and release are delivered and do not resume it",
          log.since(mark) == "button 272 down t=1010,frame,button 272 up t=1020,frame" &&
              idle.events == "idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_axis(vp, 1030, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_frame(vp);
    settle(c);
    check("idle: a virtual scroll is delivered and does not resume it",
          log.since(mark) == "axis_source 0,axis 0 15 t=1030,frame" && idle.events == "idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    // A device's motion is activity (I2): it resumes the notification.
    mark = log.trace.size();
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_motion_event e{};
        e.x = g.x + 170;
        e.y = g.y + 100;
        g_comp->inject_pointer_motion(e);
        g_comp->wayland().flush();
    }
    settle(c);
    check("idle: a device's motion resumes it (and a 0 ms notification is idled again)",
          log.since(mark) == "motion 170,100,frame" && idle.events == "idled,resumed,idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    disconnect(c);
}

/// The never-user-activity guarantee (I2), exhaustively, against the idle deadline
/// machinery as main runs it since the branch's base: the idle timer is armed at the
/// tracker's next deadline and only an activity resume re-arms it, and every input path
/// funnels its activity through `on_user_activity` — whose waking-press swallow calls it
/// before it can swallow. So every request type below is delivered while a 0 ms
/// notification stands, and none of them resumes it; a device's motion and button do.
/// (The swallow's display-wake half needs an output the compositor powered off, which this
/// virtual-outputs compositor cannot have: a seat-less start opens no card, and without
/// DRM master the zwlr_output_power objects are failed at once. The notification is the
/// wake machinery's only headless observable — a removed origin gate shows up here as a
/// resume, and fails these rows.)
void not_activity_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("not activity: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    struct idle_log {
        std::string events;
    } idle;
    const ext_idle_notification_v1_listener idle_listener = {
        [](void* d, ext_idle_notification_v1*) { static_cast<idle_log*>(d)->events += "idled,"; },
        [](void* d, ext_idle_notification_v1*) {
            static_cast<idle_log*>(d)->events += "resumed,";
        }};
    auto* m = manager(c);
    auto* notifier =
        static_cast<ext_idle_notifier_v1*>(bind_global(c, &ext_idle_notifier_v1_interface, 2));
    window w{};
    map_window(c, w, "vp-not-activity");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-not-activity", &g) || g.width < 300 || g.height < 200 || !m || !notifier ||
        !c.seat) {
        check("not activity: setup", false, "map / manager / notifier");
        disconnect(c);
        return;
    }
    auto* n = ext_idle_notifier_v1_get_idle_notification(notifier, 0, c.seat);
    c.created.push_back(reinterpret_cast<wl_proxy*>(n));
    ext_idle_notification_v1_add_listener(n, &idle_listener, &idle);
    (void)wl_display_roundtrip(c.display);
    check("not activity: a 0 ms notification is idled at once", idle.events == "idled,",
          idle.events);

    auto* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);

    // One row per request type: what the client hears, and that the notification stands.
    const auto row = [&](const char* name, const auto& request, const char* want) {
        std::size_t mark = log.trace.size();
        request();
        settle(c);
        check(name, log.since(mark) == want && idle.events == "idled,",
              "\"" + log.since(mark) + "\" idle " + idle.events);
    };
    row(
        "not activity: a relative motion is delivered and resumes nothing",
        [&] { zwlr_virtual_pointer_v1_motion(vp, 1000, wl_fixed_from_int(10), 0); },
        "motion 160,100,frame");
    row(
        "not activity: an absolute motion is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_motion_absolute(
                vp, 1001, static_cast<uint32_t>(g.x + 165) * 512,
                static_cast<uint32_t>(g.y + 105) * 512, k_layout_w, k_layout_h);
        },
        "motion 165,105,frame");
    row(
        "not activity: a press is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_button(vp, 1002, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
        },
        "button 272 down t=1002,frame");
    row(
        "not activity: a release is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_button(vp, 1003, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
        },
        "button 272 up t=1003,frame");
    row(
        "not activity: a scroll with its source is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_axis_source(vp, WL_POINTER_AXIS_SOURCE_FINGER);
            zwlr_virtual_pointer_v1_axis(vp, 1004, k_vertical, wl_fixed_from_double(15.0));
            zwlr_virtual_pointer_v1_frame(vp);
        },
        "axis_source 1,axis 0 15 t=1004,frame");
    row(
        "not activity: a wheel notch is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_axis_discrete(vp, 1005, k_vertical, wl_fixed_from_double(15.0),
                                                  1);
            zwlr_virtual_pointer_v1_frame(vp);
        },
        "axis_source 0,axis_value120 0 120,axis 0 15 t=1005,frame");
    row(
        "not activity: a scroll stop is delivered and resumes nothing",
        [&] {
            zwlr_virtual_pointer_v1_axis_stop(vp, 1006, k_vertical);
            zwlr_virtual_pointer_v1_frame(vp);
        },
        "axis_source 0,axis_stop 0 t=1006,frame");
    row(
        "not activity: an empty frame is delivered and resumes nothing",
        [&] { zwlr_virtual_pointer_v1_frame(vp); }, "frame");

    // The synthetic release of a held button (its owner destroyed the pointer) is the wire's
    // own event, not the user's either.
    zwlr_virtual_pointer_v1_button(vp, 1007, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
    settle(c);
    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_destroy(vp);
    untrack(c, reinterpret_cast<wl_proxy*>(vp));
    settle(c);
    check("not activity: the destroy's release is delivered and resumes nothing",
          log.trace.size() == mark + 2 && log.trace[mark].starts_with("button 272 up t=") &&
              log.trace[mark + 1] == "frame" && idle.events == "idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    vp = nullptr;

    // The controls: a device's motion and button ARE the user — each resumes the
    // notification, which a 0 ms one re-arms at once.
    mark = log.trace.size();
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_motion_event e{};
        e.x = g.x + 170;
        e.y = g.y + 100;
        g_comp->inject_pointer_motion(e);
        g_comp->wayland().flush();
    }
    settle(c);
    check("not activity: a device's motion resumes it (delivered all the same)",
          log.since(mark) == "motion 170,100,frame" && idle.events == "idled,resumed,idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    mark = log.trace.size();
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_button_event b{};
        b.evdev_code = k_btn_left;
        b.pressed = true;
        b.time_ms = 2000;
        g_comp->inject_pointer_button(b);
        g_comp->wayland().flush();
    }
    settle(c);
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_button_event b{};
        b.evdev_code = k_btn_left;
        b.pressed = false;
        b.time_ms = 2010;
        g_comp->inject_pointer_button(b);
        g_comp->wayland().flush();
    }
    settle(c);
    check("not activity: a device's press and release resume it (delivered all the same)",
          log.since(mark) == "button 272 down t=2000,frame,button 272 up t=2010,frame" &&
              idle.events == "idled,resumed,idled,resumed,idled,resumed,idled,",
          "\"" + log.since(mark) + "\" idle " + idle.events);
    disconnect(c);
}

void liveness_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("liveness: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    window w{};
    map_window(c, w, "vp-ping");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-ping", &g) || g.width < 300 || g.height < 200 || !m) {
        check("liveness: setup", false, "map / manager");
        disconnect(c);
        return;
    }
    zwlr_virtual_pointer_v1* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);
    // The tracker pings a client at most once per 2 s (mapping pinged it): let that pass, so
    // a press from here on could ping.
    std::this_thread::sleep_for(std::chrono::milliseconds(2200));
    (void)wl_display_roundtrip(c.display);
    const unsigned p0 = c.pings;
    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_button(vp, 1000, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
    zwlr_virtual_pointer_v1_button(vp, 1010, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
    settle(c);
    settle(c);
    check("liveness: a virtual press reaches the client and does not ping it",
          log.since(mark) == "button 272 down t=1000,frame,button 272 up t=1010,frame" &&
              c.pings == p0,
          "\"" + log.since(mark) + "\" pings " + std::to_string(p0) + " → " +
              std::to_string(c.pings));
    mark = log.trace.size();
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_button_event b{};
        b.evdev_code = k_btn_left;
        b.pressed = true;
        b.time_ms = 2000;
        g_comp->inject_pointer_button(b);
        g_comp->wayland().flush();
    }
    settle(c);
    settle(c);
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_button_event b{};
        b.evdev_code = k_btn_left;
        b.pressed = false;
        b.time_ms = 2010;
        g_comp->inject_pointer_button(b);
        g_comp->wayland().flush();
    }
    settle(c);
    check("liveness: a device's press pings it (Mutter pings on click)",
          log.since(mark) == "button 272 down t=2000,frame,button 272 up t=2010,frame" &&
              c.pings == p0 + 1,
          "\"" + log.since(mark) + "\" pings " + std::to_string(c.pings));
    disconnect(c);
}

void device_axis_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9)) {
        check("device axis: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    window w{};
    map_window(c, w, "vp-device");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-device", &g) || g.width < 300 || g.height < 200) {
        check("device axis: setup", false, "map");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    if (!m) {
        check("device axis: setup", false, "manager");
        disconnect(c);
        return;
    }
    abs_to(make_vp(c, m), g.x + 150, g.y + 100);
    settle(c);
    // A libinput-shaped axis event, through the window manager as a device's reaches it.
    const auto device_axis = [&](lx::input::axis_source source, double value, double discrete) {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::input::pointer_axis_event e{};
        e.vertical = value;
        e.vertical_discrete = discrete;
        e.source = source;
        e.time_ms = 1234;
        g_comp->windows().on_pointer_axis(e);
        g_comp->wayland().flush();
    };
    std::size_t mark = log.trace.size();
    device_axis(lx::input::axis_source::wheel, 15.0, 1.0);
    device_axis(lx::input::axis_source::wheel, 15.0, 1.0);
    settle(c);
    check("device axis: a libinput-shaped notch keeps its own frame per event",
          log.since(mark) == "axis_source 0,axis_value120 0 120,axis 0 15 t=1234,frame,"
                             "axis_source 0,axis_value120 0 120,axis 0 15 t=1234,frame",
          "\"" + log.since(mark) + "\"");
    mark = log.trace.size();
    device_axis(lx::input::axis_source::finger, 5.0, 0.0);
    settle(c);
    check("device axis: a continuous scroll keeps axis_source, axis and frame",
          log.since(mark) == "axis_source 1,axis 0 5 t=1234,frame", "\"" + log.since(mark) + "\"");
    disconnect(c);
}

/// The axis requests of one frame reach a client only outside a grab or a drag — the gate
/// `on_pointer_axis` keeps. A move started with the virtual press's own serial is the grab.
void grab_axis_case() {
    client c{};
    ptr_log log{};
    if (!connect(c) || !c.wm_base || !add_pointer(c, log, 9) || !c.seat) {
        check("grab axis: setup", false, "connect / globals / pointer");
        disconnect(c);
        return;
    }
    auto* m = manager(c);
    window w{};
    map_window(c, w, "vp-grab");
    settle(c);
    lx::rect2i g{};
    if (!window_id("vp-grab", &g) || g.width < 300 || g.height < 200 || !m) {
        check("grab axis: setup", false, "map / manager");
        disconnect(c);
        return;
    }
    auto* vp = make_vp(c, m);
    abs_to(vp, g.x + 150, g.y + 100);
    settle(c);
    zwlr_virtual_pointer_v1_button(vp, 1000, k_btn_left, WL_POINTER_BUTTON_STATE_PRESSED);
    settle(c);
    const unsigned s_press = log.last_serial();
    // The press serial is what xdg_toplevel.move must quote: the window manager's grab,
    // which takes the pointer from the client (it gets `leave`).
    xdg_toplevel_move(w.toplevel, c.seat, s_press);
    settle(c);
    bool grabbed = false;
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        grabbed = g_comp->windows().grab_active();
    }
    std::size_t mark = log.trace.size();
    zwlr_virtual_pointer_v1_axis(vp, 1010, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_frame(vp);
    settle(c);
    const std::string during = log.since(mark);
    zwlr_virtual_pointer_v1_button(vp, 1020, k_btn_left, WL_POINTER_BUTTON_STATE_RELEASED);
    settle(c);
    bool released = false;
    {
        std::lock_guard<std::mutex> hold(*g_lock);
        released = !g_comp->windows().grab_active();
    }
    mark = log.trace.size();
    zwlr_virtual_pointer_v1_axis(vp, 1030, k_vertical, wl_fixed_from_double(15.0));
    zwlr_virtual_pointer_v1_frame(vp);
    settle(c);
    check("grab axis: the frame's axes reach nobody during the grab the press started; the "
          "next one is delivered",
          grabbed && during.empty() && released &&
              log.since(mark) == "axis_source 0,axis 0 15 t=1030,frame",
          std::string(grabbed ? "grab" : "no grab") + ", during: \"" + during + "\", " +
              (released ? "released" : "still grabbed") + ", after: \"" + log.since(mark) + "\"");
    disconnect(c);
}

/// An output the pointer was created for, since unplugged: the layout's box.
void vanished_output_case() {
    using namespace scan_builder;
    const auto ui = [&](auto fn) {
        std::lock_guard<std::mutex> hold(*g_lock);
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        fn();
    };
    const auto settle_comp = [&](auto done) {
        for (int i = 0; i < 300; ++i) {
            bool ok = false;
            ui([&] {
                g_comp->run_posted_ui_tasks();
                ok = done();
            });
            if (ok)
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    lx::drm::connector_scan scan{};
    connector(scan, 99, "Virtual-9", true, {mode(600, 400)});
    ui([&] { g_comp->simulate_connector_scan(scan); });
    const bool added = settle_comp([&] { return g_comp->outputs().count() == 3; });
    client c{};
    if (!connect(c)) {
        check("vanished output: setup", false, "connect");
        return;
    }
    auto* m = manager(c);
    std::vector<output_info> outs;
    bind_outputs(c, outs);
    // Laid out after the two there were: at x = 3000.
    wl_output* out9 = output_at_x(outs, 3000);
    if (!added || !m || !out9 || outs.size() != 3) {
        check("vanished output: setup", false, "a third output plugged");
        disconnect(c);
        return;
    }
    zwlr_virtual_pointer_v1* vp = make_vp(c, m, out9);
    rel_to(vp, 300000, 200000, 600000, 400000); // (0.5, 0.5) of Virtual-9's 600x400
    settle(c);
    check("vanished output: while it lives the pointer maps onto it", near(seat_pos(), 3300, 200),
          text(seat_pos()));
    connector(scan, 99, "Virtual-9", false);
    ui([&] { g_comp->simulate_connector_scan(scan); });
    const bool removed = settle_comp([&] { return g_comp->outputs().count() == 2; });
    (void)wl_display_roundtrip(c.display);
    (void)wl_display_roundtrip(c.display);
    rel_to(vp, 300000, 200000, 600000, 400000); // the same request
    settle(c);
    check("vanished output: once it is gone the pointer maps onto the whole layout",
          removed && near(seat_pos(), 1500, 500),
          (removed ? "removed" : "still there") + std::string(" seat ") + text(seat_pos()));
    disconnect(c);
}

} // namespace

int main() {
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 30.0;
    cfg.virtual_outputs = "2000x1000,1000x1000";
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
        while (pump.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> hold(dispatch_lock);
                (void)comp.wayland().dispatch(0);
                comp.wayland().flush();
            }
            pollfd pf{loop_fd, POLLIN, 0};
            (void)poll(&pf, 1, 10);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    globals_case();
    motion_case();
    absolute_case();
    button_case();
    axis_case();
    error_cases();
    destroy_case();
    idle_case();
    not_activity_case();
    liveness_case();
    device_axis_case();
    grab_axis_case();
    vanished_output_case();

    pump.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%d cases, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
