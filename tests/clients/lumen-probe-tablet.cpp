// lumen-probe tablet: a deterministic client of zwp_tablet_manager_v2 — what a drawing
// application sees of the seat's tablets, tools and pads. Own connection; main() dispatches
// here (lumen-probe.cpp).
//
//   lumen-probe tablet [--size WxH] [--title T] [--exit-after S]
//       A window (default 360x200). Binds the manager, opens the tablet seat, prints as
//       they arrive:
//         `tablet-added name=N id=V:P path=PATH`     the descriptor burst (done implied)
//         `tool-added type=T serial=S hwid=H caps=C` the descriptor burst (done implied)
//         `pad-added buttons=N path=PATH groups=G`   the descriptor burst (done implied)
//         `group buttons=B rings=R strips=S modes=M`
//         `proximity-in serial=S` / `proximity-out`
//         `motion X,Y` `pressure V` `distance V` `tilt X,Y` `rotation D` `slider V`
//         `wheel D/C` `tool-button N state` `down serial=S` / `up`
//         `pad-enter serial=S` `pad-leave serial=S` `pad-button N state` `mode-switch M`
//         `ring angle D` / `ring stop` / `strip pos P` / `strip stop`
//         `removed tablet|pad` and a summary line on exit.
//
// The tablet events only flow once the pen is over this window (proximity latches the
// pointer focus), so drive it with the pointer first — the seat probe or a real tablet.

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#ifdef LUMEN_PROTOCOL_TABLET_UNSTABLE_V2
#include "tablet-unstable-v2-client-protocol.h"
#define PROBE_TABLET 1
#endif

int tablet_main(int argc, char** argv);

namespace {

volatile std::sig_atomic_t g_stop = 0;

struct globals {
    wl_display* display = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    wl_seat* seat = nullptr;
    xdg_wm_base* wm = nullptr;
#ifdef PROBE_TABLET
    zwp_tablet_manager_v2* manager = nullptr;
    unsigned tablets = 0, tools = 0, pads = 0;
    unsigned events = 0;
#endif
} g;

void on_global(void*, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    if (!std::strcmp(iface, wl_compositor_interface.name))
        g.compositor =
            static_cast<wl_compositor*>(wl_registry_bind(r, name, &wl_compositor_interface, 4));
    else if (!std::strcmp(iface, wl_shm_interface.name))
        g.shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
    else if (!std::strcmp(iface, wl_seat_interface.name))
        g.seat = static_cast<wl_seat*>(
            wl_registry_bind(r, name, &wl_seat_interface, version < 7 ? version : 7));
    else if (!std::strcmp(iface, xdg_wm_base_interface.name))
        g.wm = static_cast<xdg_wm_base*>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
#ifdef PROBE_TABLET
    else if (!std::strcmp(iface, zwp_tablet_manager_v2_interface.name))
        g.manager = static_cast<zwp_tablet_manager_v2*>(
            wl_registry_bind(r, name, &zwp_tablet_manager_v2_interface, 1));
#endif
}
const wl_registry_listener registry_listener = {on_global, [](void*, wl_registry*, uint32_t) {}};
const xdg_wm_base_listener wm_listener = {
    [](void*, xdg_wm_base* wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }};

bool pump(int timeout_ms) {
    while (wl_display_prepare_read(g.display) != 0)
        if (wl_display_dispatch_pending(g.display) < 0)
            return false;
    if (wl_display_flush(g.display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(g.display);
        return false;
    }
    pollfd pfd{wl_display_get_fd(g.display), POLLIN, 0};
    if (poll(&pfd, 1, timeout_ms) > 0) {
        if (wl_display_read_events(g.display) < 0)
            return false;
    } else {
        wl_display_cancel_read(g.display);
    }
    return wl_display_dispatch_pending(g.display) >= 0;
}

double now_s() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

const char* opt(int argc, char** argv, const char* name, const char* fallback = nullptr) {
    for (int i = 2; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], name))
            return argv[i + 1];
    return fallback;
}

wl_buffer* solid_buffer(int w, int h, uint32_t argb) {
    const int stride = w * 4;
    const int size = stride * h;
    const int fd = memfd_create("lumen-probe-tablet", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) != 0)
        return nullptr;
    if (void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); p != MAP_FAILED) {
        auto* px = static_cast<uint32_t*>(p);
        for (int i = 0; i < w * h; ++i)
            px[i] = argb;
        munmap(p, size);
    }
    wl_shm_pool* pool = wl_shm_create_pool(g.shm, fd, size);
    wl_buffer* b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    return b;
}

#ifdef PROBE_TABLET

const char* tool_type_name(uint32_t t) {
    switch (t) {
    case ZWP_TABLET_TOOL_V2_TYPE_PEN:
        return "pen";
    case ZWP_TABLET_TOOL_V2_TYPE_ERASER:
        return "eraser";
    case ZWP_TABLET_TOOL_V2_TYPE_BRUSH:
        return "brush";
    case ZWP_TABLET_TOOL_V2_TYPE_PENCIL:
        return "pencil";
    case ZWP_TABLET_TOOL_V2_TYPE_AIRBRUSH:
        return "airbrush";
    case ZWP_TABLET_TOOL_V2_TYPE_FINGER:
        return "finger";
    case ZWP_TABLET_TOOL_V2_TYPE_MOUSE:
        return "mouse";
    case ZWP_TABLET_TOOL_V2_TYPE_LENS:
        return "lens";
    }
    return "?";
}

void tablet_name(void*, zwp_tablet_v2*, const char* name) {
    std::printf("tablet-added name=%s", name ? name : "");
}
void tablet_id(void*, zwp_tablet_v2*, uint32_t vid, uint32_t pid) {
    std::printf(" id=%x:%x", vid, pid);
}
void tablet_path(void*, zwp_tablet_v2*, const char* path) {
    std::printf(" path=%s", path ? path : "");
}
void tablet_done(void*, zwp_tablet_v2*) {
    std::printf("\n");
    ++g.tablets;
}
void tablet_removed(void*, zwp_tablet_v2*) {
    std::printf("removed tablet\n");
    ++g.events;
}

const zwp_tablet_v2_listener tablet_listener = {tablet_name, tablet_id, tablet_path, tablet_done,
                                                tablet_removed};

std::string g_tool_line;

void tool_type(void*, zwp_tablet_tool_v2*, uint32_t t) {
    g_tool_line = std::string("tool-added type=") + tool_type_name(t);
}
void tool_serial(void*, zwp_tablet_tool_v2*, uint32_t hi, uint32_t lo) {
    g_tool_line += " serial=" + std::to_string((static_cast<unsigned long long>(hi) << 32) | lo);
}
void tool_hwid(void*, zwp_tablet_tool_v2*, uint32_t hi, uint32_t lo) {
    g_tool_line += " hwid=" + std::to_string((static_cast<unsigned long long>(hi) << 32) | lo);
}
void tool_capability(void*, zwp_tablet_tool_v2*, uint32_t cap) {
    g_tool_line += std::string(" ") + (cap == ZWP_TABLET_TOOL_V2_CAPABILITY_TILT       ? "tilt"
                                       : cap == ZWP_TABLET_TOOL_V2_CAPABILITY_PRESSURE ? "pressure"
                                       : cap == ZWP_TABLET_TOOL_V2_CAPABILITY_DISTANCE ? "distance"
                                       : cap == ZWP_TABLET_TOOL_V2_CAPABILITY_ROTATION ? "rotation"
                                       : cap == ZWP_TABLET_TOOL_V2_CAPABILITY_SLIDER   ? "slider"
                                                                                       : "wheel");
}
void tool_done(void*, zwp_tablet_tool_v2*) {
    std::printf("%s\n", g_tool_line.c_str());
    ++g.tools;
}
void tool_removed(void*, zwp_tablet_tool_v2*) {
    std::printf("removed tool\n");
    ++g.events;
}

const zwp_tablet_tool_v2_listener tool_listener = {
    tool_type,
    tool_serial,
    tool_hwid,
    tool_capability,
    tool_done,
    tool_removed,
    [](void*, zwp_tablet_tool_v2*, uint32_t serial, zwp_tablet_v2*, wl_surface*) {
        std::printf("proximity-in serial=%u\n", serial);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*) {
        std::printf("proximity-out\n");
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, uint32_t serial) {
        std::printf("down serial=%u\n", serial);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*) {
        std::printf("up\n");
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, wl_fixed_t x, wl_fixed_t y) {
        std::printf("motion %.2f,%.2f\n", wl_fixed_to_double(x), wl_fixed_to_double(y));
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, uint32_t v) {
        std::printf("pressure %u\n", v);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, uint32_t v) {
        std::printf("distance %u\n", v);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, wl_fixed_t x, wl_fixed_t y) {
        std::printf("tilt %.2f,%.2f\n", wl_fixed_to_double(x), wl_fixed_to_double(y));
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, wl_fixed_t d) {
        std::printf("rotation %.2f\n", wl_fixed_to_double(d));
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, int32_t v) {
        std::printf("slider %d\n", v);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, wl_fixed_t d, int32_t c) {
        std::printf("wheel %.2f/%d\n", wl_fixed_to_double(d), c);
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, uint32_t, uint32_t button, uint32_t state) {
        std::printf("tool-button %u %s\n", button, state ? "pressed" : "released");
        ++g.events;
    },
    [](void*, zwp_tablet_tool_v2*, uint32_t) {}};

std::string g_pad_line;
unsigned g_pad_buttons = 0, g_pad_groups = 0;

void pad_group(void*, zwp_tablet_pad_v2*, zwp_tablet_pad_group_v2*) {
    ++g_pad_groups;
    g_pad_line += " groups";
}
void pad_path(void*, zwp_tablet_pad_v2*, const char* path) {
    g_pad_line += std::string(" path=") + (path ? path : "");
}
void pad_buttons(void*, zwp_tablet_pad_v2*, uint32_t buttons) {
    g_pad_buttons = buttons;
}
void pad_done(void*, zwp_tablet_pad_v2*) {
    std::printf("%s\n", g_pad_line.c_str());
    ++g.pads;
}
void pad_removed(void*, zwp_tablet_pad_v2*) {
    std::printf("removed pad\n");
    ++g.events;
}

const zwp_tablet_pad_v2_listener pad_listener = {
    pad_group,
    pad_path,
    pad_buttons,
    pad_done,
    [](void*, zwp_tablet_pad_v2*, uint32_t, uint32_t button, uint32_t state) {
        std::printf("pad-button %u %s\n", button, state ? "pressed" : "released");
        ++g.events;
    },
    [](void*, zwp_tablet_pad_v2*, uint32_t serial, zwp_tablet_v2*, wl_surface*) {
        std::printf("pad-enter serial=%u\n", serial);
        ++g.events;
    },
    [](void*, zwp_tablet_pad_v2*, uint32_t serial, wl_surface*) {
        std::printf("pad-leave serial=%u\n", serial);
        ++g.events;
    },
    pad_removed};

const zwp_tablet_pad_group_v2_listener group_listener = {
    [](void*, zwp_tablet_pad_group_v2*, wl_array* buttons) {
        std::printf("group buttons=%zu", buttons->size / sizeof(uint32_t));
    },
    [](void*, zwp_tablet_pad_group_v2*, zwp_tablet_pad_ring_v2*) { std::printf(" rings+"); },
    [](void*, zwp_tablet_pad_group_v2*, zwp_tablet_pad_strip_v2*) { std::printf(" strips+"); },
    [](void*, zwp_tablet_pad_group_v2*, uint32_t modes) { std::printf(" modes=%u\n", modes); },
    [](void*, zwp_tablet_pad_group_v2*) {},
    [](void*, zwp_tablet_pad_group_v2*, uint32_t, uint32_t, uint32_t mode) {
        std::printf("mode-switch %u\n", mode);
        ++g.events;
    }};

const zwp_tablet_pad_ring_v2_listener ring_listener = {
    [](void*, zwp_tablet_pad_ring_v2*, uint32_t source) {
        std::printf("ring source=%u\n", source);
    },
    [](void*, zwp_tablet_pad_ring_v2*, wl_fixed_t d) {
        std::printf("ring angle %.2f\n", wl_fixed_to_double(d));
        ++g.events;
    },
    [](void*, zwp_tablet_pad_ring_v2*) {
        std::printf("ring stop\n");
        ++g.events;
    },
    [](void*, zwp_tablet_pad_ring_v2*, uint32_t) {}};

const zwp_tablet_pad_strip_v2_listener strip_listener = {
    [](void*, zwp_tablet_pad_strip_v2*, uint32_t source) {
        std::printf("strip source=%u\n", source);
    },
    [](void*, zwp_tablet_pad_strip_v2*, uint32_t p) {
        std::printf("strip pos %u\n", p);
        ++g.events;
    },
    [](void*, zwp_tablet_pad_strip_v2*) {
        std::printf("strip stop\n");
        ++g.events;
    },
    [](void*, zwp_tablet_pad_strip_v2*, uint32_t) {}};

void seat_tablet(void*, zwp_tablet_seat_v2*, zwp_tablet_v2* tablet) {
    zwp_tablet_v2_add_listener(tablet, &tablet_listener, nullptr);
}
void seat_tool(void*, zwp_tablet_seat_v2*, zwp_tablet_tool_v2* tool) {
    zwp_tablet_tool_v2_add_listener(tool, &tool_listener, nullptr);
}
void seat_pad(void*, zwp_tablet_seat_v2*, zwp_tablet_pad_v2* pad) {
    g_pad_line = "pad-added buttons";
    g_pad_groups = 0;
    zwp_tablet_pad_v2_add_listener(pad, &pad_listener, nullptr);
}

const zwp_tablet_seat_v2_listener seat_listener = {seat_tablet, seat_tool, seat_pad};

#endif

struct window {
    wl_surface* surface = nullptr;
    xdg_surface* xdg = nullptr;
    xdg_toplevel* top = nullptr;
    uint32_t serial = 0;
    bool configured = false;
} w;

} // namespace

int tablet_main(int argc, char** argv) {
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    std::signal(SIGINT, [](int) { g_stop = 1; });
    int width = 360, height = 200;
    if (const char* s = opt(argc, argv, "--size"))
        (void)std::sscanf(s, "%dx%d", &width, &height);
    const double exit_after = std::atof(opt(argc, argv, "--exit-after", "0"));
    g.display = wl_display_connect(nullptr);
    if (!g.display) {
        std::fprintf(stderr, "lumen-probe: cannot connect\n");
        return 2;
    }
    wl_registry* reg = wl_display_get_registry(g.display);
    wl_registry_add_listener(reg, &registry_listener, nullptr);
    (void)wl_display_roundtrip(g.display);
    if (!g.compositor || !g.shm || !g.wm || !g.seat) {
        std::fprintf(stderr, "lumen-probe: missing globals\n");
        return 2;
    }
#ifdef PROBE_TABLET
    if (!g.manager) {
        std::fprintf(stderr, "lumen-probe: zwp_tablet_manager_v2 not advertised\n");
        return 2;
    }
    xdg_wm_base_add_listener(g.wm, &wm_listener, nullptr);
    zwp_tablet_seat_v2* tseat = zwp_tablet_manager_v2_get_tablet_seat(g.manager, g.seat);
    zwp_tablet_seat_v2_add_listener(tseat, &seat_listener, nullptr);
#else
    std::fprintf(stderr, "lumen-probe: built without the tablet glue\n");
    return 2;
#endif
    static const xdg_surface_listener xl = {[](void*, xdg_surface*, uint32_t serial) {
        w.serial = serial;
        w.configured = true;
    }};
    static const xdg_toplevel_listener tl = {
        [](void*, xdg_toplevel*, int32_t, int32_t, wl_array*) {},
        [](void*, xdg_toplevel*) {
            std::printf("close requested\n");
            g_stop = 1;
        },
        [](void*, xdg_toplevel*, int32_t, int32_t) {}, [](void*, xdg_toplevel*, wl_array*) {}};
    w.surface = wl_compositor_create_surface(g.compositor);
    w.xdg = xdg_wm_base_get_xdg_surface(g.wm, w.surface);
    xdg_surface_add_listener(w.xdg, &xl, nullptr);
    w.top = xdg_surface_get_toplevel(w.xdg);
    xdg_toplevel_add_listener(w.top, &tl, nullptr);
    xdg_toplevel_set_title(w.top, opt(argc, argv, "--title", "lumen-probe tablet"));
    xdg_toplevel_set_app_id(w.top, "lumen-probe");
    wl_surface_commit(w.surface);
    while (!w.configured && !g_stop)
        if (!pump(1000))
            return 1;
    xdg_surface_ack_configure(w.xdg, w.serial);
    wl_surface_attach(w.surface, solid_buffer(width, height, 0xFF305080u), 0, 0);
    wl_surface_damage_buffer(w.surface, 0, 0, width, height);
    wl_surface_commit(w.surface);
    std::printf("tablet mapped %dx%d\n", width, height);
    const double start = now_s();
    while (!g_stop) {
        if (!pump(50)) {
            std::fprintf(stderr, "lumen-probe: connection error\n");
            return 1;
        }
        if (exit_after > 0 && now_s() - start >= exit_after)
            break;
    }
#ifdef PROBE_TABLET
    std::printf("exit tablets=%u tools=%u pads=%u events=%u\n", g.tablets, g.tools, g.pads,
                g.events);
#endif
    wl_display_disconnect(g.display);
    return 0;
}
