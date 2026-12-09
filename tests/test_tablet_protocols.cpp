// tablet-unstable-v2, in-process against a real compositor (one libwayland-client
// connection per case; a protocol error is fatal to its connection): the global advertised
// at v1 and bindable, get_tablet_seat, synthetic devices (inject_tablet_added) delivering
// the tablet/tool/pad descriptor streams, the full tool batch (proximity_in → motion,
// pressure, distance, tilt, rotation, slider, wheel → down → up → button → proximity_out,
// exactly one frame per batch), pad groups/modes/buttons/ring/strip with set_feedback,
// set_cursor (valid serial, stale serial, the role error), removed on device removal,
// every destructor, a client disconnecting mid-flight, and a second client binding getting
// its own tablet_seat objects.
//
// Injection drives the wire and the lx.input event structs — not lx.input's libinput
// parsing (that distinction is what the t3 seat probe exists for). This is also the only
// coverage the wire-only axes get without physical hardware: the tool wheel and slider and
// the pad strip are not producible by the uinput pen+pad rig (its pad has no strip, its
// pen no wheel or slider), so they are exercised here through the inject path alone.
#include <errno.h>
#include <stdio.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#if defined(LUMEN_HAS_PROTOCOL_GLUE) && defined(LUMEN_PROTOCOL_TABLET_UNSTABLE_V2)
#include "xdg-shell-client-protocol.h"
#include "tablet-unstable-v2-client-protocol.h"
#define LUMEN_TEST_TABLET 1
#endif
#include <stdint.h>

import std;
import lx.foundation;
import lx.runtime;
import lx.input;
import lx.compositor;

#ifndef LUMEN_TEST_TABLET

int main() {
    std::printf("SKIP: needs libwayland and the tablet glue\n");
    return 0;
}

#else

namespace {

const char* const k_socket = "lumen-test-tablet-protocols";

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
        std::string name;
        uint32_t version;
    };
    std::vector<global> globals;
};

void on_global(void* data, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    auto* c = static_cast<client*>(data);
    c->globals.push_back({iface, version});
    if (std::strcmp(iface, wl_compositor_interface.name) == 0)
        c->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(r, name, &wl_compositor_interface, version < 6 ? version : 6));
    else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0)
        c->wm_base =
            static_cast<xdg_wm_base*>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
    else if (std::strcmp(iface, wl_shm_interface.name) == 0)
        c->shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
    else if (std::strcmp(iface, wl_seat_interface.name) == 0)
        c->seat = static_cast<wl_seat*>(wl_registry_bind(r, name, &wl_seat_interface, 5));
}
void on_global_remove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener registry_listener = {on_global, on_global_remove};

bool connect(client& c) {
    c.display = wl_display_connect(k_socket);
    if (!c.display)
        return false;
    c.registry = wl_display_get_registry(c.display);
    wl_registry_add_listener(c.registry, &registry_listener, &c);
    return wl_display_roundtrip(c.display) >= 0 && wl_display_roundtrip(c.display) >= 0;
}

/// Takes a proxy off the tracked list after its typed destroy request ran (a second
/// wl_proxy_destroy would be UB).
void untrack(client& c, wl_proxy* p) {
    if (auto it = std::find(c.created.begin(), c.created.end(), p); it != c.created.end())
        c.created.erase(it);
}

/// Full client teardown (test_pointer_protocols.cpp: wl_display_disconnect leaks the
/// registry proxy on libwayland 1.26; destroy it first).
void disconnect(client& c) {
    if (!c.display)
        return; // already torn down (cases that disconnect manually)
    (void)wl_display_dispatch_pending(c.display);
    for (auto it = c.created.rbegin(); it != c.created.rend(); ++it) {
        if (std::find(it + 1, c.created.rend(), *it) != c.created.rend())
            continue;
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
        if (g.name == iface)
            return g.version;
    return 0;
}

void* bind_global(client& c, const wl_interface* iface, uint32_t version) {
    struct found {
        const wl_interface* iface;
        uint32_t name = 0;
        uint32_t version = 0;
    } f{iface};
    static const wl_registry_listener listener = {
        [](void* data, wl_registry*, uint32_t name, const char* i, uint32_t v) {
            auto* fd = static_cast<found*>(data);
            if (std::strcmp(i, fd->iface->name) == 0) {
                fd->name = name;
                fd->version = v;
            }
        },
        [](void*, wl_registry*, uint32_t) {}};
    wl_registry* r = wl_display_get_registry(c.display);
    wl_registry_add_listener(r, &listener, &f);
    (void)wl_display_roundtrip(c.display);
    if (!f.name) {
        wl_registry_destroy(r);
        return nullptr;
    }
    void* bound = wl_registry_bind(r, f.name, iface, version < f.version ? version : f.version);
    c.created.push_back(static_cast<wl_proxy*>(bound));
    wl_registry_destroy(r); // this helper's own registry proxy
    return bound;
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
    c.display = nullptr;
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
const xdg_surface_listener xdg_listener = {[](void* data, xdg_surface*, uint32_t serial) {
    static_cast<configured*>(data)->serial = serial;
}};

struct window {
    wl_surface* surface = nullptr;
    xdg_surface* xdg = nullptr;
    xdg_toplevel* toplevel = nullptr;
    configured cfg{};
};

void map_window(client& c, window& w, const char* app_id, int width = 300, int height = 200) {
    w.surface = wl_compositor_create_surface(c.compositor);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.surface));
    w.xdg = xdg_wm_base_get_xdg_surface(c.wm_base, w.surface);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.xdg));
    xdg_surface_add_listener(w.xdg, &xdg_listener, &w.cfg);
    w.toplevel = xdg_surface_get_toplevel(w.xdg);
    c.created.push_back(reinterpret_cast<wl_proxy*>(w.toplevel));
    xdg_toplevel_set_app_id(w.toplevel, app_id);
    wl_surface_commit(w.surface);
    (void)wl_display_roundtrip(c.display);
    xdg_surface_ack_configure(w.xdg, w.cfg.serial);
    wl_surface_attach(w.surface, make_buffer(c, width, height), 0, 0);
    wl_surface_commit(w.surface);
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

/// The layout's bounding box — the mapping the absolute-pointer path (and so the tablet
/// position events) run through.
lx::rect2i layout_bounds() {
    std::lock_guard<std::mutex> hold(*g_lock);
    lx::rect2i out{};
    auto& outputs = g_comp->outputs();
    for (unsigned i = 0; i < outputs.count(); ++i) {
        const lx::rect2i r = outputs.logical_rect(outputs.nth(i));
        if (r.width == 0)
            continue;
        if (out.width == 0) {
            out = r;
            continue;
        }
        const int rx = std::min(out.x, r.x), ry = std::min(out.y, r.y);
        const int ex = std::max(out.x + out.width, r.x + r.width);
        const int ey = std::max(out.y + out.height, r.y + r.height);
        out = {rx, ry, ex - rx, ey - ry};
    }
    return out;
}

void inject_move(double x, double y) {
    std::lock_guard<std::mutex> hold(*g_lock);
    lx::input::pointer_motion_event m{};
    m.x = x;
    m.y = y;
    g_comp->inject_pointer_motion(m);
    g_comp->wayland().flush();
}

/// A synthetic tablet (and/or pad) device, as lx.input's `tablet_added` sink delivers it.
/// `tag` keys it (the compositor keeps devices by syspath); unique per call site.
void inject_added(const char* tag, bool tool, bool pad) {
    std::lock_guard<std::mutex> hold(*g_lock);
    const std::string node = std::format("/dev/input/event97-{}", tag);
    const std::string sys = std::format("/sys/devices/lumen-test/{}", tag);
    lx::input::tablet_device_info info{};
    info.name = tag;
    info.vid = 0x6e75;
    info.pid = 0x0fab;
    info.devnode = node.c_str();
    info.syspath = sys.c_str();
    info.tool = tool;
    info.pad = pad;
    if (pad) {
        info.buttons = 6;
        info.rings = 1;
        info.strips = 1;
        lx::input::tablet_pad_group g{};
        g.mode_count = 4;
        g.mode = 0;
        for (unsigned b = 0; b < 6; ++b)
            g.buttons.try_push_back(b);
        g.rings.try_push_back(0);
        g.strips.try_push_back(0);
        info.groups.try_push_back(g);
    }
    g_comp->inject_tablet_added(info);
    g_comp->wayland().flush();
}

void inject_removed(const char* tag) {
    std::lock_guard<std::mutex> hold(*g_lock);
    const std::string sys = std::format("/sys/devices/lumen-test/{}", tag);
    lx::input::tablet_device_info info{};
    info.name = tag;
    info.syspath = sys.c_str();
    g_comp->inject_tablet_removed(info);
    g_comp->wayland().flush();
}

/// A tool event with one identity (a unique serial, the full axis set) and kind — the same
/// identity across a case, so the compositor keeps one physical tool for it.
lx::input::tablet_tool_event tool_event(lx::input::tablet_tool_event::kind kind,
                                        unsigned time_ms = 100) {
    lx::input::tablet_tool_event e{};
    e.type = kind;
    e.tool.serial = 0x1A2B3C4D;
    e.tool.is_unique = true;
    e.tool.tool_id = 0x802;
    e.tool.type = lx::input::tablet_tool_type::pen;
    e.tool.has_pressure = true;
    e.tool.has_distance = true;
    e.tool.has_tilt = true;
    e.tool.has_rotation = true;
    e.tool.has_slider = true;
    e.tool.has_wheel = true;
    e.time_ms = time_ms;
    return e;
}

void inject_tool(const lx::input::tablet_tool_event& e) {
    std::lock_guard<std::mutex> hold(*g_lock);
    g_comp->inject_tablet_tool(e);
    g_comp->wayland().flush();
}

void inject_pad(const lx::input::tablet_pad_event& e) {
    std::lock_guard<std::mutex> hold(*g_lock);
    g_comp->inject_tablet_pad(e);
    g_comp->wayland().flush();
}

void settle(client& c) {
    (void)wl_display_roundtrip(c.display);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    (void)wl_display_roundtrip(c.display);
}

// ── what the client hears ──

std::string fx2s(wl_fixed_t v) {
    char b[32];
    (void)std::snprintf(b, sizeof(b), "%.2f", wl_fixed_to_double(v));
    return b;
}

struct tablet_log {
    std::vector<std::string> seat;
    std::vector<std::string> tablet;
    std::vector<std::string> tool;
    std::vector<std::string> pad;
    std::vector<std::string> group;
    std::vector<std::string> ring;
    std::vector<std::string> strip;
    uint32_t proximity_serial = 0;
    uint32_t pad_enter_serial = 0;
    wl_surface* proximity_surface = nullptr;
    // The objects as they arrived (the teardown cases destroy them).
    zwp_tablet_v2* tablet_obj = nullptr;
    zwp_tablet_tool_v2* tool_obj = nullptr;
    zwp_tablet_pad_v2* pad_obj = nullptr;
    zwp_tablet_pad_group_v2* group_obj = nullptr;
    zwp_tablet_pad_ring_v2* ring_obj = nullptr;
    zwp_tablet_pad_strip_v2* strip_obj = nullptr;
};

const zwp_tablet_v2_listener tablet_listener = {
    [](void* d, zwp_tablet_v2*, const char* name) {
        static_cast<tablet_log*>(d)->tablet.push_back(std::string("name ") + name);
    },
    [](void* d, zwp_tablet_v2*, uint32_t vid, uint32_t pid) {
        static_cast<tablet_log*>(d)->tablet.push_back("id " + std::to_string(vid) + ":" +
                                                      std::to_string(pid));
    },
    [](void* d, zwp_tablet_v2*, const char* path) {
        static_cast<tablet_log*>(d)->tablet.push_back(std::string("path ") + path);
    },
    [](void* d, zwp_tablet_v2*) { static_cast<tablet_log*>(d)->tablet.push_back("done"); },
    [](void* d, zwp_tablet_v2*) { static_cast<tablet_log*>(d)->tablet.push_back("removed"); }};

const zwp_tablet_tool_v2_listener tool_listener = {
    [](void* d, zwp_tablet_tool_v2*, uint32_t tool_type) {
        static_cast<tablet_log*>(d)->tool.push_back("type " + std::to_string(tool_type));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t hi, uint32_t lo) {
        static_cast<tablet_log*>(d)->tool.push_back("serial " + std::to_string(hi) + "/" +
                                                    std::to_string(lo));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t hi, uint32_t lo) {
        static_cast<tablet_log*>(d)->tool.push_back("hwid " + std::to_string(hi) + "/" +
                                                    std::to_string(lo));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t cap) {
        static_cast<tablet_log*>(d)->tool.push_back("cap " + std::to_string(cap));
    },
    [](void* d, zwp_tablet_tool_v2*) { static_cast<tablet_log*>(d)->tool.push_back("done"); },
    [](void* d, zwp_tablet_tool_v2*) { static_cast<tablet_log*>(d)->tool.push_back("removed"); },
    [](void* d, zwp_tablet_tool_v2*, uint32_t serial, zwp_tablet_v2*, wl_surface* surface) {
        auto* l = static_cast<tablet_log*>(d);
        l->proximity_serial = serial;
        l->proximity_surface = surface;
        l->tool.push_back("proximity_in " + std::to_string(serial));
    },
    [](void* d, zwp_tablet_tool_v2*) {
        static_cast<tablet_log*>(d)->tool.push_back("proximity_out");
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t serial) {
        static_cast<tablet_log*>(d)->tool.push_back("down " + std::to_string(serial));
    },
    [](void* d, zwp_tablet_tool_v2*) { static_cast<tablet_log*>(d)->tool.push_back("up"); },
    [](void* d, zwp_tablet_tool_v2*, wl_fixed_t x, wl_fixed_t y) {
        static_cast<tablet_log*>(d)->tool.push_back("motion " + fx2s(x) + "," + fx2s(y));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t pressure) {
        static_cast<tablet_log*>(d)->tool.push_back("pressure " + std::to_string(pressure));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t distance) {
        static_cast<tablet_log*>(d)->tool.push_back("distance " + std::to_string(distance));
    },
    [](void* d, zwp_tablet_tool_v2*, wl_fixed_t tx, wl_fixed_t ty) {
        static_cast<tablet_log*>(d)->tool.push_back("tilt " + fx2s(tx) + "," + fx2s(ty));
    },
    [](void* d, zwp_tablet_tool_v2*, wl_fixed_t deg) {
        static_cast<tablet_log*>(d)->tool.push_back("rotation " + fx2s(deg));
    },
    [](void* d, zwp_tablet_tool_v2*, int32_t position) {
        static_cast<tablet_log*>(d)->tool.push_back("slider " + std::to_string(position));
    },
    [](void* d, zwp_tablet_tool_v2*, wl_fixed_t degrees, int32_t clicks) {
        static_cast<tablet_log*>(d)->tool.push_back("wheel " + fx2s(degrees) + "/" +
                                                    std::to_string(clicks));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t serial, uint32_t button, uint32_t state) {
        static_cast<tablet_log*>(d)->tool.push_back("button " + std::to_string(button) + "=" +
                                                    std::to_string(state) + " s" +
                                                    std::to_string(serial));
    },
    [](void* d, zwp_tablet_tool_v2*, uint32_t time) {
        static_cast<tablet_log*>(d)->tool.push_back("frame " + std::to_string(time));
    }};

const zwp_tablet_pad_ring_v2_listener ring_listener = {
    [](void* d, zwp_tablet_pad_ring_v2*, uint32_t source) {
        static_cast<tablet_log*>(d)->ring.push_back("source " + std::to_string(source));
    },
    [](void* d, zwp_tablet_pad_ring_v2*, wl_fixed_t degrees) {
        static_cast<tablet_log*>(d)->ring.push_back("angle " + fx2s(degrees));
    },
    [](void* d, zwp_tablet_pad_ring_v2*) { static_cast<tablet_log*>(d)->ring.push_back("stop"); },
    [](void* d, zwp_tablet_pad_ring_v2*, uint32_t time) {
        static_cast<tablet_log*>(d)->ring.push_back("frame " + std::to_string(time));
    }};

const zwp_tablet_pad_strip_v2_listener strip_listener = {
    [](void* d, zwp_tablet_pad_strip_v2*, uint32_t source) {
        static_cast<tablet_log*>(d)->strip.push_back("source " + std::to_string(source));
    },
    [](void* d, zwp_tablet_pad_strip_v2*, uint32_t position) {
        static_cast<tablet_log*>(d)->strip.push_back("position " + std::to_string(position));
    },
    [](void* d, zwp_tablet_pad_strip_v2*) { static_cast<tablet_log*>(d)->strip.push_back("stop"); },
    [](void* d, zwp_tablet_pad_strip_v2*, uint32_t time) {
        static_cast<tablet_log*>(d)->strip.push_back("frame " + std::to_string(time));
    }};

const zwp_tablet_pad_group_v2_listener group_listener = {
    [](void* d, zwp_tablet_pad_group_v2*, wl_array* buttons) {
        static_cast<tablet_log*>(d)->group.push_back(
            "buttons " + std::to_string(buttons->size / sizeof(uint32_t)));
    },
    [](void* d, zwp_tablet_pad_group_v2*, zwp_tablet_pad_ring_v2* ring) {
        auto* l = static_cast<tablet_log*>(d);
        l->ring_obj = ring;
        l->group.push_back("ring");
        zwp_tablet_pad_ring_v2_add_listener(ring, &ring_listener, l);
    },
    [](void* d, zwp_tablet_pad_group_v2*, zwp_tablet_pad_strip_v2* strip) {
        auto* l = static_cast<tablet_log*>(d);
        l->strip_obj = strip;
        l->group.push_back("strip");
        zwp_tablet_pad_strip_v2_add_listener(strip, &strip_listener, l);
    },
    [](void* d, zwp_tablet_pad_group_v2*, uint32_t modes) {
        static_cast<tablet_log*>(d)->group.push_back("modes " + std::to_string(modes));
    },
    [](void* d, zwp_tablet_pad_group_v2*) { static_cast<tablet_log*>(d)->group.push_back("done"); },
    [](void* d, zwp_tablet_pad_group_v2*, uint32_t time, uint32_t serial, uint32_t mode) {
        static_cast<tablet_log*>(d)->group.push_back("mode_switch " + std::to_string(mode) + " t" +
                                                     std::to_string(time) + " s" +
                                                     std::to_string(serial));
    }};

const zwp_tablet_pad_v2_listener pad_listener = {
    [](void* d, zwp_tablet_pad_v2*, zwp_tablet_pad_group_v2* group) {
        auto* l = static_cast<tablet_log*>(d);
        l->group_obj = group;
        l->pad.push_back("group");
        zwp_tablet_pad_group_v2_add_listener(group, &group_listener, l);
    },
    [](void* d, zwp_tablet_pad_v2*, const char* path) {
        static_cast<tablet_log*>(d)->pad.push_back(std::string("path ") + path);
    },
    [](void* d, zwp_tablet_pad_v2*, uint32_t buttons) {
        static_cast<tablet_log*>(d)->pad.push_back("buttons " + std::to_string(buttons));
    },
    [](void* d, zwp_tablet_pad_v2*) { static_cast<tablet_log*>(d)->pad.push_back("done"); },
    [](void* d, zwp_tablet_pad_v2*, uint32_t time, uint32_t button, uint32_t state) {
        static_cast<tablet_log*>(d)->pad.push_back("button " + std::to_string(button) + "=" +
                                                   std::to_string(state) + " t" +
                                                   std::to_string(time));
    },
    [](void* d, zwp_tablet_pad_v2*, uint32_t serial, zwp_tablet_v2*, wl_surface*) {
        auto* l = static_cast<tablet_log*>(d);
        l->pad_enter_serial = serial;
        l->pad.push_back("enter " + std::to_string(serial));
    },
    [](void* d, zwp_tablet_pad_v2*, uint32_t serial, wl_surface*) {
        static_cast<tablet_log*>(d)->pad.push_back("leave " + std::to_string(serial));
    },
    [](void* d, zwp_tablet_pad_v2*) { static_cast<tablet_log*>(d)->pad.push_back("removed"); }};

const zwp_tablet_seat_v2_listener seat_listener = {
    [](void* d, zwp_tablet_seat_v2*, zwp_tablet_v2* tablet) {
        auto* l = static_cast<tablet_log*>(d);
        l->tablet_obj = tablet;
        l->seat.push_back("tablet_added");
        zwp_tablet_v2_add_listener(tablet, &tablet_listener, l);
    },
    [](void* d, zwp_tablet_seat_v2*, zwp_tablet_tool_v2* tool) {
        auto* l = static_cast<tablet_log*>(d);
        l->tool_obj = tool;
        l->seat.push_back("tool_added");
        zwp_tablet_tool_v2_add_listener(tool, &tool_listener, l);
    },
    [](void* d, zwp_tablet_seat_v2*, zwp_tablet_pad_v2* pad) {
        auto* l = static_cast<tablet_log*>(d);
        l->pad_obj = pad;
        l->seat.push_back("pad_added");
        zwp_tablet_pad_v2_add_listener(pad, &pad_listener, l);
    }};

/// The number of `frame` events in a log (one per event batch is the contract).
[[nodiscard]] unsigned frames_of(const std::vector<std::string>& log) {
    return static_cast<unsigned>(std::count_if(
        log.begin(), log.end(), [](const std::string& s) { return s.rfind("frame ", 0) == 0; }));
}

std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& s : v)
        out += (out.empty() ? "" : "; ") + s;
    return out;
}

/// Client with the manager bound and a seat open (no window yet).
bool open_tablet_client(client& c, tablet_log& log) {
    if (!connect(c) || !c.seat)
        return false;
    auto* manager =
        static_cast<zwp_tablet_manager_v2*>(bind_global(c, &zwp_tablet_manager_v2_interface, 1));
    if (!manager)
        return false;
    auto* tseat = zwp_tablet_manager_v2_get_tablet_seat(manager, c.seat);
    c.created.push_back(reinterpret_cast<wl_proxy*>(tseat));
    zwp_tablet_seat_v2_add_listener(tseat, &seat_listener, &log);
    return true;
}

/// Proximity at the centre of the client's mapped window (the pointer moved there first).
/// `tool_tag` names the device injected for it.
bool open_proximity(client& c, tablet_log& log, window& w, const char* app_id,
                    const char* tool_tag) {
    inject_added(tool_tag, true, false);
    if (!open_tablet_client(c, log))
        return false;
    map_window(c, w, app_id);
    settle(c);
    lx::rect2i g{};
    if (!(window_id(app_id, &g).id() > 0))
        return false;
    inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
    settle(c);
    const lx::rect2i bounds = layout_bounds();
    if (bounds.width == 0)
        return false;
    auto e = tool_event(lx::input::tablet_tool_event::kind::proximity, 100);
    e.proximity = lx::input::tablet_tool_event::proximity_state::in;
    e.x = (g.x + g.width * 0.5 - bounds.x) / static_cast<double>(bounds.width);
    e.y = (g.y + g.height * 0.5 - bounds.y) / static_cast<double>(bounds.height);
    e.x_changed = true;
    e.y_changed = true;
    inject_tool(e);
    settle(c);
    return !log.tool.empty() && log.proximity_serial != 0 && log.proximity_surface == w.surface;
}

// ── cases ──

void globals_case() {
    client c{};
    if (!connect(c)) {
        check("globals", false, "connect");
        return;
    }
    const uint32_t tm = global_version(c, "zwp_tablet_manager_v2");
    check("globals: tablet manager v1 advertised", tm == 1, "version " + std::to_string(tm));
    disconnect(c);
}

void descriptors_case() {
    inject_added("desc-pen-pad", true, true);
    client c{};
    tablet_log log{};
    if (!open_tablet_client(c, log)) {
        check("descriptors: bind", false, "connect / bind");
        inject_removed("desc-pen-pad");
        return;
    }
    settle(c);
    const bool tablet_ok =
        joined(log.tablet) ==
            "name desc-pen-pad; id 28277:4011; path /dev/input/event97-desc-pen-pad; done" &&
        log.tablet_obj != nullptr;
    const bool pad_ok =
        joined(log.pad) == "group; path /dev/input/event97-desc-pen-pad; buttons 6; done" &&
        log.pad_obj != nullptr;
    const bool group_ok = joined(log.group) == "buttons 6; ring; strip; modes 4; done" &&
                          log.group_obj != nullptr && log.ring_obj != nullptr &&
                          log.strip_obj != nullptr;
    check("descriptors: tablet name/id/path/done", tablet_ok, joined(log.tablet));
    check("descriptors: pad group/path/buttons/done", pad_ok, joined(log.pad));
    check("descriptors: group buttons/ring/strip/modes/done", group_ok, joined(log.group));
    // No tool yet: tools are discovered in use.
    check("descriptors: no tool before first use",
          log.seat.size() == 2 && log.seat[0] == "tablet_added" && log.seat[1] == "pad_added" &&
              log.tool.empty(),
          joined(log.seat));
    inject_removed("desc-pen-pad");
    disconnect(c);
}

void tool_batch_case() {
    client c{};
    tablet_log log{};
    window w{};
    if (!open_proximity(c, log, w, "tablet-app", "tool-pen")) {
        check("tool: setup", false, "connect / map / proximity");
        inject_removed("tool-pen");
        disconnect(c);
        return;
    }
    // The first burst: descriptors (type, serial, hwid, caps, done), then proximity_in with
    // the surface, motion, and the batch's frame — all inside one frame.
    const std::string burst = joined(log.tool);
    const std::string descriptors = "type 320; serial 0/" + std::to_string(0x1A2B3C4Dull) +
                                    "; hwid 0/2050; cap 1; cap 2; cap 3; cap 4; cap 5; cap 6; done";
    check("tool: descriptor burst then proximity_in/motion, one frame",
          burst == descriptors + "; proximity_in " + std::to_string(log.proximity_serial) +
                       "; motion 150.00,100.00; frame 100",
          burst);
    check("tool: seat saw tool_added", joined(log.seat) == "tablet_added; tool_added",
          joined(log.seat));

    // The full axis set in one event: one batch, one frame, the values normalised per the
    // XML (pressure/distance from [0,1], slider from [-1,1], tilt/rotation degrees, wheel
    // degrees + clicks).
    auto axes = tool_event(lx::input::tablet_tool_event::kind::axis, 110);
    axes.x_changed = axes.y_changed = true;
    {
        lx::rect2i gg{};
        window_id("tablet-app", &gg);
        const lx::rect2i b = layout_bounds();
        axes.x = (gg.x + gg.width * 0.5 - b.x) / static_cast<double>(b.width);
        axes.y = (gg.y + gg.height * 0.5 - b.y) / static_cast<double>(b.height);
    }
    axes.pressure_changed = axes.distance_changed = axes.tilt_x_changed = axes.tilt_y_changed =
        axes.rotation_changed = axes.slider_changed = axes.wheel_changed = true;
    axes.pressure = 0.5;
    axes.distance = 0.25;
    axes.tilt_x = 12.0;
    axes.tilt_y = 30.0;
    axes.rotation = 45.5;
    axes.slider = 0.25;
    axes.wheel = 10.5;
    axes.wheel_discrete = 1;
    inject_tool(axes);
    settle(c);
    const std::string axis_log = joined(log.tool);
    check("tool: the axis batch (motion, pressure, distance, tilt, rotation, slider, wheel)",
          axis_log ==
              descriptors + "; proximity_in " + std::to_string(log.proximity_serial) +
                  "; motion 150.00,100.00; frame 100; motion 150.00,100.00; pressure 32767; "
                  "distance 16383; tilt 12.00,30.00; rotation 45.50; slider 16383; "
                  "wheel 10.50/1; frame 110",
          axis_log);

    // Down, a stylus button and its release (BTN_STYLUS = 0x14b), up, then proximity out:
    // one batch each, exactly one frame each.
    const char* names[5] = {"tool: down carries a serial, one frame",
                            "tool: button press (BTN_STYLUS), one frame",
                            "tool: button release, one frame", "tool: up ends the tip, one frame",
                            "tool: proximity_out ends it, one frame"};
    for (int step = 0; step < 5; ++step) {
        const unsigned frames_before = frames_of(log.tool);
        if (step == 0) {
            auto down = tool_event(lx::input::tablet_tool_event::kind::tip, 120);
            down.tip = lx::input::tablet_tool_event::tip_state::down;
            inject_tool(down);
        } else if (step == 1) {
            auto btn = tool_event(lx::input::tablet_tool_event::kind::button, 130);
            btn.evdev_code = 0x14b;
            btn.pressed = true;
            inject_tool(btn);
        } else if (step == 2) {
            auto btn = tool_event(lx::input::tablet_tool_event::kind::button, 140);
            btn.evdev_code = 0x14b;
            btn.pressed = false;
            inject_tool(btn);
        } else if (step == 3) {
            auto up = tool_event(lx::input::tablet_tool_event::kind::tip, 150);
            up.tip = lx::input::tablet_tool_event::tip_state::up;
            inject_tool(up);
        } else {
            auto out = tool_event(lx::input::tablet_tool_event::kind::proximity, 160);
            out.proximity = lx::input::tablet_tool_event::proximity_state::out;
            inject_tool(out);
        }
        settle(c);
        check(names[step], frames_of(log.tool) == frames_before + 1, joined(log.tool));
    }
    const std::string tail = joined(log.tool);
    check("tool: down/up/button order before proximity_out",
          tail.find("; down ") != std::string::npos &&
              tail.find("button 331=1") != std::string::npos &&
              tail.find("button 331=0") != std::string::npos &&
              tail.find("up; frame 150; proximity_out; frame 160") != std::string::npos,
          tail);
    inject_removed("tool-pen");
    disconnect(c);
}

void pad_case() {
    // A pad device (with its tablet, which the pad's enter must name).
    inject_added("pad-tablet", true, false);
    inject_added("pad-pad", false, true);
    client c{};
    tablet_log log{};
    window w{};
    if (!connect(c) || !open_tablet_client(c, log)) {
        check("pad: bind", false, "connect / bind");
        inject_removed("pad-tablet");
        inject_removed("pad-pad");
        disconnect(c);
        return;
    }
    map_window(c, w, "tablet-pad-app");
    settle(c);
    const lx::rect2i g = [&] {
        lx::rect2i out{};
        window_id("tablet-pad-app", &out);
        return out;
    }();
    inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
    settle(c);
    check("pad: descriptors replayed at bind",
          joined(log.pad) == "group; path /dev/input/event97-pad-pad; buttons 6; done",
          joined(log.pad));
    // First pad event: the pad enters the focused surface, one mode_switch per group, then
    // the button itself.
    lx::input::tablet_pad_event b{};
    b.type = lx::input::tablet_pad_event::kind::button;
    b.number = 3;
    b.pressed = true;
    b.time_ms = 200;
    inject_pad(b);
    settle(c);
    check("pad: first event enters, mode_switches the group, then the button",
          joined(log.pad).ends_with("enter " + std::to_string(log.pad_enter_serial) +
                                    "; button 3=1 t200") &&
              joined(log.group).find("mode_switch 0 t200 s") != std::string::npos,
          joined(log.pad) + " | " + joined(log.group));
    // The group's newest mode_switch serial (what set_feedback must quote).
    const std::string group_line = joined(log.group);
    const unsigned mode_serial = static_cast<unsigned>(
        std::strtoul(group_line.c_str() + group_line.rfind(' ') + 1, nullptr, 10));
    // Ring: a finger-sourced angle, then the lift (stop), each its own frame.
    lx::input::tablet_pad_event ring{};
    ring.type = lx::input::tablet_pad_event::kind::ring;
    ring.number = 0;
    ring.position = 45.0;
    ring.source = lx::input::pad_axis_source::finger;
    ring.time_ms = 210;
    inject_pad(ring);
    ring.position = -1.0;
    ring.time_ms = 211;
    inject_pad(ring);
    settle(c);
    // The XML's canonical finger sequence — source before each frame: "on termination of
    // a finger interaction the compositor will send source, stop and frame".
    check("pad: ring source/angle then stop, a frame each",
          joined(log.ring) == "source 1; angle 45.00; frame 210; source 1; stop; frame 211",
          joined(log.ring));
    // Strip: an unknown-source position, then a finger lift (the only strip coverage
    // without hardware — the rig's pad has none).
    lx::input::tablet_pad_event strip{};
    strip.type = lx::input::tablet_pad_event::kind::strip;
    strip.number = 0;
    strip.position = 0.5;
    strip.time_ms = 215;
    inject_pad(strip);
    strip.position = -1.0;
    strip.source = lx::input::pad_axis_source::finger;
    strip.time_ms = 216;
    inject_pad(strip);
    settle(c);
    check("pad: strip position then finger stop, a frame each",
          joined(log.strip) == "position 32767; frame 215; source 1; stop; frame 216",
          joined(log.strip));
    // set_feedback quoting the group's newest mode serial; accepted (and the compositor
    // keeps no feedback state, so the stale variant is wire-identical — exercised, not
    // observable).
    zwp_tablet_pad_ring_v2_set_feedback(log.ring_obj, "lumen ring", mode_serial);
    zwp_tablet_pad_strip_v2_set_feedback(log.strip_obj, "lumen strip", mode_serial);
    zwp_tablet_pad_v2_set_feedback(log.pad_obj, 3, "lumen button", mode_serial);
    zwp_tablet_pad_ring_v2_set_feedback(log.ring_obj, "lumen ring", mode_serial + 999);
    settle(c);
    check("pad: set_feedback on ring/strip/button accepted", wl_display_get_error(c.display) == 0,
          "");
    // Pad key and dial events have no tablet-v2 representation: nothing reaches the client.
    const size_t pad_len = log.pad.size();
    lx::input::tablet_pad_event key{};
    key.type = lx::input::tablet_pad_event::kind::key;
    key.number = 0x100;
    key.pressed = true;
    key.time_ms = 220;
    inject_pad(key);
    lx::input::tablet_pad_event dial{};
    dial.type = lx::input::tablet_pad_event::kind::dial;
    dial.number = 0;
    dial.dial_delta = 120;
    dial.time_ms = 221;
    inject_pad(dial);
    settle(c);
    check("pad: key and dial events are dropped (no tablet-v2 representation)",
          log.pad.size() == pad_len && wl_display_get_error(c.display) == 0, joined(log.pad));
    inject_removed("pad-tablet");
    inject_removed("pad-pad");
    disconnect(c);
}

void set_cursor_cases() {
    // The valid request: the proximity serial, a role-less surface. Then a stale serial:
    // ignored, not an error.
    {
        client c{};
        tablet_log log{};
        window w{};
        if (!open_proximity(c, log, w, "tablet-cursor-app", "cursor-pen")) {
            check("set_cursor: setup", false, "connect / map / proximity");
            inject_removed("cursor-pen");
            disconnect(c);
            return;
        }
        wl_surface* cursor_surface = wl_compositor_create_surface(c.compositor);
        c.created.push_back(reinterpret_cast<wl_proxy*>(cursor_surface));
        zwp_tablet_tool_v2_set_cursor(log.tool_obj, log.proximity_serial, cursor_surface, 5, 7);
        settle(c);
        check("set_cursor: valid serial on a role-less surface",
              wl_display_get_error(c.display) == 0, "");
        zwp_tablet_tool_v2_set_cursor(log.tool_obj, log.proximity_serial + 77, cursor_surface, 0,
                                      0);
        settle(c);
        check("set_cursor: a stale serial is ignored, not an error",
              wl_display_get_error(c.display) == 0, "");
        inject_removed("cursor-pen");
        disconnect(c);
    }
    // A surface with another role is the spec's role error.
    expect("set_cursor: a toplevel surface is the role error", "zwp_tablet_tool_v2",
           ZWP_TABLET_TOOL_V2_ERROR_ROLE, [](client& c) {
               tablet_log log{};
               auto* manager = static_cast<zwp_tablet_manager_v2*>(
                   bind_global(c, &zwp_tablet_manager_v2_interface, 1));
               if (!manager)
                   return;
               auto* tseat = zwp_tablet_manager_v2_get_tablet_seat(manager, c.seat);
               c.created.push_back(reinterpret_cast<wl_proxy*>(tseat));
               zwp_tablet_seat_v2_add_listener(tseat, &seat_listener, &log);
               window w{};
               map_window(c, w, "tablet-cursor-role");
               settle(c);
               lx::rect2i g{};
               window_id("tablet-cursor-role", &g);
               inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
               inject_added("cursor-role-pen", true, false);
               settle(c);
               const lx::rect2i bounds = layout_bounds();
               auto e = tool_event(lx::input::tablet_tool_event::kind::proximity, 100);
               e.proximity = lx::input::tablet_tool_event::proximity_state::in;
               e.x = (g.x + g.width * 0.5 - bounds.x) / static_cast<double>(bounds.width);
               e.y = (g.y + g.height * 0.5 - bounds.y) / static_cast<double>(bounds.height);
               e.x_changed = e.y_changed = true;
               inject_tool(e);
               settle(c);
               if (log.tool_obj && log.proximity_serial != 0)
                   zwp_tablet_tool_v2_set_cursor(log.tool_obj, log.proximity_serial, w.surface, 0,
                                                 0);
               settle(c);
               inject_removed("cursor-role-pen");
           });
}

void removed_case() {
    inject_added("removal-rig", true, true);
    client c{};
    tablet_log log{};
    if (!open_tablet_client(c, log)) {
        check("removed: bind", false, "connect / bind");
        inject_removed("removal-rig");
        return;
    }
    settle(c);
    check("removed: descriptors arrived first", log.tablet.size() == 4 && log.pad.size() == 4,
          "tablet " + std::to_string(log.tablet.size()) + " pad " + std::to_string(log.pad.size()));
    inject_removed("removal-rig");
    settle(c);
    // removed on the device's objects (tablet and pad; the tool is kept — the XML lets the
    // compositor keep tools until shutdown, and none was in use).
    check("removed: tablet and pad told",
          joined(log.tablet).ends_with("done; removed") &&
              joined(log.pad).ends_with("done; removed"),
          joined(log.tablet) + " | " + joined(log.pad));
    // The objects are inert: destroying them from the client is still clean (and is what
    // the XML asks of the client).
    zwp_tablet_v2_destroy(log.tablet_obj);
    untrack(c, reinterpret_cast<wl_proxy*>(log.tablet_obj));
    zwp_tablet_pad_v2_destroy(log.pad_obj);
    untrack(c, reinterpret_cast<wl_proxy*>(log.pad_obj));
    zwp_tablet_pad_group_v2_destroy(log.group_obj);
    untrack(c, reinterpret_cast<wl_proxy*>(log.group_obj));
    zwp_tablet_pad_ring_v2_destroy(log.ring_obj);
    untrack(c, reinterpret_cast<wl_proxy*>(log.ring_obj));
    zwp_tablet_pad_strip_v2_destroy(log.strip_obj);
    untrack(c, reinterpret_cast<wl_proxy*>(log.strip_obj));
    settle(c);
    check("removed: the inert objects destroy cleanly", wl_display_get_error(c.display) == 0, "");
    // The device can come back: a fresh descriptor round with fresh objects.
    inject_added("removal-rig", true, true);
    settle(c);
    check("removed: a replug re-announces the device",
          std::count(log.seat.begin(), log.seat.end(), "tablet_added") == 2 &&
              std::count(log.seat.begin(), log.seat.end(), "pad_added") == 2,
          joined(log.seat));
    inject_removed("removal-rig");
    disconnect(c);
}

void destructor_case() {
    inject_added("dtor-rig", true, true);
    expect("destructors: manager, seat, tablet, tool, pad, group, ring, strip", "none", 0,
           [](client& c) {
               tablet_log log{};
               auto* manager = static_cast<zwp_tablet_manager_v2*>(
                   bind_global(c, &zwp_tablet_manager_v2_interface, 1));
               if (!manager)
                   return;
               auto* tseat = zwp_tablet_manager_v2_get_tablet_seat(manager, c.seat);
               c.created.push_back(reinterpret_cast<wl_proxy*>(tseat));
               zwp_tablet_seat_v2_add_listener(tseat, &seat_listener, &log);
               settle(c);
               if (!log.tablet_obj || !log.pad_obj || !log.group_obj || !log.ring_obj ||
                   !log.strip_obj)
                   return;
               // The tool must exist to be destroyed: one proximity creates it.
               window w{};
               map_window(c, w, "tablet-dtor-app");
               lx::rect2i g{};
               window_id("tablet-dtor-app", &g);
               inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
               settle(c);
               const lx::rect2i bounds = layout_bounds();
               auto e = tool_event(lx::input::tablet_tool_event::kind::proximity, 100);
               e.proximity = lx::input::tablet_tool_event::proximity_state::in;
               e.x = (g.x + g.width * 0.5 - bounds.x) / static_cast<double>(bounds.width);
               e.y = (g.y + g.height * 0.5 - bounds.y) / static_cast<double>(bounds.height);
               e.x_changed = e.y_changed = true;
               inject_tool(e);
               settle(c);
               if (!log.tool_obj)
                   return;
               // In proximity: the tool's destroy request while latched must be safe, and a
               // later batch with the object gone must send nowhere.
               zwp_tablet_tool_v2_destroy(log.tool_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.tool_obj));
               auto axes = tool_event(lx::input::tablet_tool_event::kind::axis, 110);
               axes.pressure_changed = true;
               axes.pressure = 0.4;
               {
                   const lx::rect2i b = layout_bounds();
                   axes.x = (g.x + g.width * 0.5 - b.x) / static_cast<double>(b.width);
                   axes.y = (g.y + g.height * 0.5 - b.y) / static_cast<double>(b.height);
               }
               inject_tool(axes);
               settle(c);
               zwp_tablet_pad_ring_v2_destroy(log.ring_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.ring_obj));
               zwp_tablet_pad_strip_v2_destroy(log.strip_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.strip_obj));
               zwp_tablet_pad_group_v2_destroy(log.group_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.group_obj));
               zwp_tablet_pad_v2_destroy(log.pad_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.pad_obj));
               zwp_tablet_v2_destroy(log.tablet_obj);
               untrack(c, reinterpret_cast<wl_proxy*>(log.tablet_obj));
               zwp_tablet_seat_v2_destroy(tseat);
               untrack(c, reinterpret_cast<wl_proxy*>(tseat));
               zwp_tablet_manager_v2_destroy(manager);
               untrack(c, reinterpret_cast<wl_proxy*>(manager));
               settle(c);
           });
    inject_removed("dtor-rig");
}

void disconnect_case() {
    inject_added("dc-rig", true, true);
    // A client with everything live, cut off mid-flight: the wire must not touch its
    // objects again, and the compositor must keep serving the next client.
    {
        client c{};
        tablet_log log{};
        window w{};
        if (!open_tablet_client(c, log)) {
            check("disconnect: bind", false, "connect / bind");
            inject_removed("dc-rig");
            return;
        }
        map_window(c, w, "tablet-dc-app");
        lx::rect2i g{};
        window_id("tablet-dc-app", &g);
        inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
        settle(c);
        const lx::rect2i bounds = layout_bounds();
        auto e = tool_event(lx::input::tablet_tool_event::kind::proximity, 100);
        e.proximity = lx::input::tablet_tool_event::proximity_state::in;
        e.x = (g.x + g.width * 0.5 - bounds.x) / static_cast<double>(bounds.width);
        e.y = (g.y + g.height * 0.5 - bounds.y) / static_cast<double>(bounds.height);
        e.x_changed = e.y_changed = true;
        inject_tool(e);
        auto down = tool_event(lx::input::tablet_tool_event::kind::tip, 110);
        down.tip = lx::input::tablet_tool_event::tip_state::down;
        inject_tool(down);
        lx::input::tablet_pad_event b{};
        b.type = lx::input::tablet_pad_event::kind::button;
        b.number = 2;
        b.pressed = true;
        b.time_ms = 120;
        inject_pad(b);
        settle(c);
        // Mid-flight: the display connection is dropped without destroying any proxy.
        wl_display_disconnect(c.display);
        c.display = nullptr;
        // Events keep coming for a client that no longer exists (its latch is cleared by
        // the client-destroyed hook; its objects die with libwayland's client cleanup).
        inject_move(5, 5);
        auto out = tool_event(lx::input::tablet_tool_event::kind::proximity, 130);
        out.proximity = lx::input::tablet_tool_event::proximity_state::out;
        inject_tool(out);
        auto axes = tool_event(lx::input::tablet_tool_event::kind::axis, 140);
        axes.pressure_changed = true;
        inject_tool(axes);
        lx::input::tablet_pad_event b2{};
        b2.type = lx::input::tablet_pad_event::kind::button;
        b2.number = 2;
        b2.pressed = false;
        b2.time_ms = 150;
        inject_pad(b2);
        inject_removed("dc-rig");
        inject_added("dc-rig", true, true);
    }
    // The compositor lives, and a new client gets the full service again.
    client c2{};
    tablet_log log2{};
    if (!open_tablet_client(c2, log2)) {
        check("disconnect: compositor alive after mid-flight disconnect", false, "reconnect");
        inject_removed("dc-rig");
        return;
    }
    settle(c2);
    const bool ok = joined(log2.tablet).find("done") != std::string::npos &&
                    wl_display_get_error(c2.display) == 0;
    check("disconnect: compositor alive after mid-flight disconnect, descriptors re-sent", ok,
          joined(log2.tablet) + " | " + joined(log2.pad));
    inject_removed("dc-rig");
    disconnect(c2);
}

void second_client_case() {
    inject_added("second-rig", true, true);
    // A: binds, uses the tool over its window.
    client a{};
    tablet_log alog{};
    window wa{};
    if (!open_tablet_client(a, alog)) {
        check("second client: setup", false, "connect / bind");
        inject_removed("second-rig");
        return;
    }
    map_window(a, wa, "tablet-second-a");
    settle(a);
    lx::rect2i g{};
    window_id("tablet-second-a", &g);
    inject_move(g.x + g.width * 0.5, g.y + g.height * 0.5);
    settle(a);
    const lx::rect2i bounds = layout_bounds();
    auto first = tool_event(lx::input::tablet_tool_event::kind::proximity, 100);
    first.proximity = lx::input::tablet_tool_event::proximity_state::in;
    first.x = (g.x + g.width * 0.5 - bounds.x) / static_cast<double>(bounds.width);
    first.y = (g.y + g.height * 0.5 - bounds.y) / static_cast<double>(bounds.height);
    first.x_changed = first.y_changed = true;
    inject_tool(first);
    settle(a);
    if (alog.proximity_serial == 0) {
        check("second client: setup", false, "no proximity");
        inject_removed("second-rig");
        disconnect(a);
        return;
    }
    // B: binds afterwards — its own seat objects, descriptors replayed, the known tool
    // introduced with its burst, and none of A's proximity events.
    client b{};
    tablet_log blog{};
    if (!open_tablet_client(b, blog)) {
        check("second client: bind", false, "connect / bind");
        inject_removed("second-rig");
        disconnect(a);
        return;
    }
    settle(b);
    check("second client: its own tablet and pad objects, descriptors replayed",
          std::count(blog.seat.begin(), blog.seat.end(), "tablet_added") == 1 &&
              std::count(blog.seat.begin(), blog.seat.end(), "pad_added") == 1 &&
              joined(blog.tablet).find("name second-rig") != std::string::npos,
          joined(blog.seat) + " | " + joined(blog.tablet));
    check("second client: the tool in use is introduced with its descriptor burst",
          joined(blog.seat) == "tablet_added; pad_added; tool_added" && blog.tool.size() == 10 &&
              blog.tool.front() == "type 320" && blog.tool.back() == "done",
          joined(blog.seat) + " | " + joined(blog.tool));
    // A draws a stroke: B hears nothing of it.
    const unsigned b_frames = frames_of(blog.tool);
    auto axes = tool_event(lx::input::tablet_tool_event::kind::axis, 170);
    axes.x_changed = axes.pressure_changed = true;
    axes.pressure = 0.7;
    {
        const lx::rect2i b = layout_bounds();
        axes.x = (g.x + g.width * 0.5 - b.x) / static_cast<double>(b.width);
        axes.y = (g.y + g.height * 0.5 - b.y) / static_cast<double>(b.height);
    }
    inject_tool(axes);
    auto up = tool_event(lx::input::tablet_tool_event::kind::tip, 175);
    up.tip = lx::input::tablet_tool_event::tip_state::up;
    inject_tool(up);
    settle(a);
    settle(b);
    check("second client: none of another client's tool events",
          frames_of(blog.tool) == b_frames && wl_display_get_error(b.display) == 0 &&
              frames_of(alog.tool) >= 3,
          "b frames +" + std::to_string(frames_of(blog.tool) - b_frames) + " a " +
              joined(alog.tool));
    inject_removed("second-rig");
    disconnect(b);
    disconnect(a);
}

} // namespace

int main() {
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 30.0;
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
    descriptors_case();
    tool_batch_case();
    pad_case();
    set_cursor_cases();
    removed_case();
    destructor_case();
    disconnect_case();
    second_client_case();

    pump.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%d cases, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}

#endif
