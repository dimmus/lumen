// The panel's shell link (:shell_link, ADR-014 §5.3) against the real server partition
// (lx.shell.shared's shell_dbus_server) over a socketpair: the ListNames + Introspect
// discovery, the ToggleLauncher request, the LauncherOpen readback at attach and its
// announced changes, the launch-failure notice (the LaunchFailed signal, its fallback
// texts, the LaunchNotice readback for a link that binds while it lives), the
// PointerOutput/SetPointerOutput round trip, and re-discovery after the shell restarts
// — by interface match on the next signal.
//
// Harness notes. A direct socketpair connection has no bus driver, so the harness stubs
// the one member the link's discovery calls (ListNames, answering the connection's peer
// name) and stamps outgoing signals with that peer name as their sender via
// sd_bus_set_sender — on the real user bus the daemon does both. The server end is
// pumped on a helper thread while the link's synchronous calls run (and while a signal's
// accept_sender probe runs — it is a synchronous call too); property emits run with the
// pump stopped, so one thread at a time touches the server connection.
#include "lumen_test.hpp"

#include <errno.h>

#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <stdlib.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

#ifdef LUMEN_HAS_LOGIND
#include <sys/socket.h>

#include <systemd/sd-bus.h>
#endif

import std;
import lx.foundation;
import lx.compositor;
import lx.config;
import lx.runtime;
import lx.shell.panel;
import lx.shell.shared;
import lx.trace;

namespace {

#ifdef LUMEN_HAS_LOGIND

using lx::panel::shell_link_sink;
using lx::shell::shell_dbus_host;
using lx::shell::shell_dbus_server;

constexpr const char* k_peer = ":1.0"; // the server connection's peer name on this pair

/// What the interface told the shell, recorded (the stub host from test_shell_dbus).
struct host_log {
    unsigned toggles = 0;
    bool open = false;
    unsigned sets = 0;
    char output[32] = "";
};

shell_dbus_host stub_host(host_log& log) {
    return {
        .toggle_launcher = [](void* user) { ++static_cast<host_log*>(user)->toggles; },
        .launcher_open = [](void* user) { return static_cast<host_log*>(user)->open; },
        .pointer_output =
            [](char* out, unsigned cap, void* user) {
                *std::format_to_n(out, cap - 1, "{}", static_cast<host_log*>(user)->output).out =
                    '\0';
            },
        .set_pointer_output =
            [](const char* output, void* user) {
                auto& l = *static_cast<host_log*>(user);
                *std::format_to_n(l.output, sizeof(l.output) - 1, "{}", output ? output : "").out =
                    '\0';
                ++l.sets;
            },
        .user = &log};
}

/// What the link told the strip, recorded.
struct sink_log {
    unsigned open_calls = 0;
    bool open_state = false;
    unsigned failed_calls = 0;
    char text[128] = "";
};

shell_link_sink make_sink(sink_log& log) {
    return {.launcher_open =
                [](bool open, void* user) {
                    auto& l = *static_cast<sink_log*>(user);
                    ++l.open_calls;
                    l.open_state = open;
                },
            .launch_failed =
                [](const char* text, void* user) {
                    auto& l = *static_cast<sink_log*>(user);
                    ++l.failed_calls;
                    *std::format_to_n(l.text, sizeof(l.text) - 1, "{}", text ? text : "").out =
                        '\0';
                },
            .user = &log};
}

/// The one driver member the link's discovery calls: ListNames answering this
/// connection's peer name (the real driver's, minimized to the harness).
int list_names(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "as", 1, k_peer);
}

const sd_bus_vtable k_driver_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ListNames", "", "as", list_names, 0),
    SD_BUS_VTABLE_END,
};

/// A foreign interface served at the shell's object path by the same peer (a D-Bus
/// object carries several interfaces): one boolean LauncherOpen property whose getter
/// answers true — a link that skips the body's interface check latches its value.
int foreign_open_get(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
                     sd_bus_error*) {
    return sd_bus_message_append(reply, "b", 1);
}

const sd_bus_vtable k_foreign_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("LauncherOpen", "b", foreign_open_get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_VTABLE_END,
};

/// A socketpair pair of connections: the shell's end (the shell_dbus_server object and
/// the driver stub are attached by the tests) and the panel's end. `pump()` runs the
/// server end on a helper thread — the link's synchronous calls, and the Introspect
/// probe inside a signal's accept_sender, block their caller until the peer answers, so
/// the harness answers from a helper thread while the test drives the panel end.
/// Property emits run with the pump stopped, so one thread at a time touches the server
/// connection.
struct peer {
    sd_bus* server = nullptr;
    sd_bus* client = nullptr;
    sd_bus_slot* driver_slot = nullptr;
    std::atomic<bool> pumping{false};
    std::thread pump_thread{};

    peer() {
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
            throw lumen_test::assertion_error("socketpair");
        sd_id128_t id{};
        (void)sd_id128_randomize(&id);
        sd_bus_new(&server);
        sd_bus_set_fd(server, fds[0], fds[0]);
        sd_bus_set_server(server, 1, id);
        sd_bus_start(server);
        // Outgoing signals carry the peer name as the sender; on a direct connection
        // nothing stamps senders, and the link refuses signals from unknown senders.
        sd_bus_set_sender(server, k_peer);
        sd_bus_add_object_vtable(server, &driver_slot, "/org/freedesktop/DBus",
                                 "org.freedesktop.DBus", k_driver_vtable, nullptr);
        sd_bus_new(&client);
        sd_bus_set_fd(client, fds[1], fds[1]);
        sd_bus_start(client);
    }

    ~peer() {
        stop_pump();
        sd_bus_flush_close_unref(client);
        sd_bus_flush_close_unref(server);
    }

    void pump() {
        stop_pump();
        pumping.store(true);
        sd_bus* s = server;
        std::atomic<bool>* flag = &pumping;
        pump_thread = std::thread([s, flag] {
            while (flag->load()) {
                sd_bus_process(s, nullptr);
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });
    }

    void stop_pump() {
        if (!pump_thread.joinable())
            return;
        pumping.store(false);
        pump_thread.join();
    }

    /// Runs `fn` (the link's synchronous call) with the server end being pumped.
    template <typename F>
    auto served(F&& fn) {
        pump();
        if constexpr (std::is_void_v<std::invoke_result_t<F&>>) {
            fn();
            stop_pump();
            return;
        } else {
            auto r = fn();
            stop_pump();
            return r;
        }
    }

    /// Processes the panel's end until `pred` or ~2 s pass. Runs pumped: a first signal
    /// from a shell the link has not met yet sends accept_sender's Introspect probe —
    /// a synchronous call the peer must answer while the loop runs. Emits happen before
    /// settle, with the pump stopped, so one thread at a time touches the server.
    template <typename F>
    bool settle(F&& pred, lx::panel::shell_link& link) {
        pump();
        bool ok = false;
        for (int i = 0; i < 4000 && !ok; ++i) {
            ok = pred();
            link.process();
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        stop_pump();
        return ok;
    }
};

#endif // LUMEN_HAS_LOGIND

} // namespace

#ifdef LUMEN_HAS_LOGIND

LUMEN_TEST(shell_link_discovers_and_reads) {
    // The discovery: ListNames, then the Introspect probe at the object path. With the
    // shell found, attach reads the launcher's open state and any live notice — a fresh
    // client's view — and tells the strip both.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    h.open = true;
    constexpr long long t = 1'000'000'000LL;
    server.launch_failed("org.app.Org", "Org App", "Could not start Org App: gone", t);

    sink_log s;
    lx::panel::shell_link link;
    const bool ok = p.served([&] { return link.attach(p.client, make_sink(s)); });
    LUMEN_CHECK(ok);
    LUMEN_CHECK(link.attached());
    LUMEN_CHECK(link.shell_name() == std::string_view{k_peer});
    // The readbacks: open true, the live notice text.
    LUMEN_CHECK(s.open_calls == 1 && s.open_state);
    LUMEN_CHECK(link.launcher_open());
    LUMEN_CHECK(s.failed_calls == 1);
    LUMEN_CHECK(s.text == std::string_view{"Could not start Org App: gone"});
}

LUMEN_TEST(shell_link_toggle_and_pointer_output) {
    // The strip's two requests reach the shell: ToggleLauncher (the Apps button) and
    // SetPointerOutput (the pointer's last output, "" when it left every panel). The
    // PointerOutput readback answers what is stored for a link that binds late.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));

    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 1);
    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 2);

    // SetPointerOutput is a synchronous call too: served() answers its peer.
    p.served([&] { link.set_pointer_output("DP-1"); });
    LUMEN_CHECK(h.sets == 1 && h.output == std::string_view{"DP-1"});
    p.served([&] { link.set_pointer_output("HDMI-A-1"); });
    LUMEN_CHECK(h.sets == 2 && h.output == std::string_view{"HDMI-A-1"});
    p.served([&] { link.set_pointer_output(""); });
    LUMEN_CHECK(h.sets == 3 && h.output[0] == '\0');
    // The readback answers what is stored (a late-binding panel learns it too).
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message* reply = nullptr;
    const int r = p.served([&] {
        return sd_bus_get_property(p.client, k_peer, lx::shell::k_shell_path,
                                   lx::shell::k_shell_interface, "PointerOutput", &err, &reply,
                                   "s");
    });
    LUMEN_CHECK(r >= 0);
    const char* v = nullptr;
    LUMEN_CHECK(sd_bus_message_read(reply, "s", &v) > 0 && v && v[0] == '\0');
    sd_bus_message_unref(reply);
    sd_bus_error_free(&err);
}

LUMEN_TEST(shell_link_open_state_is_announced) {
    // The launcher's open state changed while the link lives: the PropertiesChanged
    // signal flips the sink and the latch, both ways. The announcement carries the live
    // property value — the stub host's `open`, which the test moves with the announce.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(s.open_calls == 1 && !s.open_state);
    LUMEN_CHECK(!link.launcher_open());

    h.open = true;
    server.launcher_open_changed(true);
    LUMEN_CHECK(p.settle([&] { return s.open_calls == 2; }, link));
    LUMEN_CHECK(s.open_state && link.launcher_open());

    h.open = false;
    server.launcher_open_changed(false);
    LUMEN_CHECK(p.settle([&] { return s.open_calls == 3; }, link));
    LUMEN_CHECK(!s.open_state && !link.launcher_open());
}

LUMEN_TEST(shell_link_launch_failed_signal) {
    // LaunchFailed while the link lives: the notice text reaches the strip — the
    // message, else the app name, else the plain fallback. The LaunchNotice property
    // announcement riding the same emit names no open state: the latch is untouched.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    const unsigned opens_after_attach = s.open_calls;

    constexpr long long t = 1'000'000'000LL;
    server.launch_failed("org.app.Org", "Org App", "Could not start Org App: gone", t);
    LUMEN_CHECK(p.settle([&] { return s.failed_calls == 1; }, link));
    LUMEN_CHECK(s.text == std::string_view{"Could not start Org App: gone"});
    LUMEN_CHECK(s.open_calls == opens_after_attach);

    // A link that binds while the notice lives reads the same text (the LaunchNotice
    // readback of a late-binding client) — asserted while a non-empty notice is live.
    sink_log s2;
    lx::panel::shell_link link2;
    LUMEN_CHECK(p.served([&] { return link2.attach(p.client, make_sink(s2)); }));
    LUMEN_CHECK(s2.failed_calls == 1 &&
                s2.text == std::string_view{"Could not start Org App: gone"});

    // An empty message falls back to the app's name, an empty name to the plain text;
    // the notice the server keeps (its LaunchNotice readback) stays the message's.
    server.launch_failed("other.id", "Other", "", t);
    LUMEN_CHECK(p.settle([&] { return s.failed_calls == 2; }, link));
    LUMEN_CHECK(s.text == std::string_view{"Other"});
    server.launch_failed("third.id", "", "", t);
    LUMEN_CHECK(p.settle([&] { return s.failed_calls == 3; }, link));
    LUMEN_CHECK(s.text == std::string_view{"launch failed"});
}

LUMEN_TEST(shell_link_waits_for_the_shell_then_attaches) {
    // No shell on the bus yet: attach stays closed but the matches catch the shell's
    // first signal — discovery by interface match on the sender.
    peer p;
    host_log h;
    shell_dbus_server server;
    sink_log s;
    lx::panel::shell_link link;
    const bool attached_without_shell =
        p.served([&] { return link.attach(p.client, make_sink(s)); });
    LUMEN_CHECK(!attached_without_shell);
    LUMEN_CHECK(link.shell_name()[0] == '\0');

    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    h.open = true; // the announcement carries the live property value
    server.launcher_open_changed(true);
    LUMEN_CHECK(p.settle([&] { return s.open_calls == 1; }, link));
    LUMEN_CHECK(link.shell_name() == std::string_view{k_peer});
    LUMEN_CHECK(link.launcher_open());
    // And the found shell answers the strip's requests.
    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 1);
}

LUMEN_TEST(shell_link_rediscovery_after_a_restart) {
    // The shell went away: the next request fails and forgets it (its restart is
    // re-discovered on the next signal, by interface match), and the fresh shell's
    // state arrives through the same link.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 1);

    // The shell's object goes (the process restarting): the toggle fails.
    server.detach();
    const bool toggle_after_death = p.served([&] { return link.toggle_launcher(); });
    LUMEN_CHECK(!toggle_after_death);
    LUMEN_CHECK(h.toggles == 1);

    // The fresh shell announces itself: the link re-discovers by interface match and
    // its state flows again.
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    h.open = true; // the announcement carries the live property value
    server.launcher_open_changed(true);
    LUMEN_CHECK(p.settle([&] { return s.open_calls == 2; }, link));
    LUMEN_CHECK(link.shell_name() == std::string_view{k_peer});
    LUMEN_CHECK(link.launcher_open());
    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 2);
}

LUMEN_TEST(shell_link_refuses_a_foreign_interface_announce) {
    // PropertiesChanged from another interface at the shell's path: the announcing
    // interface's name rides in the body, and only io.lumen.Shell's announcement
    // carries the launcher's state — a foreign one's LauncherOpen (its value is true,
    // so a link that skips the check latches open) must leave the latch and the sink
    // alone. The shell interface's own announcement still moves them afterwards.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    const unsigned opens_after_attach = s.open_calls;
    LUMEN_CHECK(!link.launcher_open());

    sd_bus_slot* foreign_slot = nullptr;
    LUMEN_CHECK(sd_bus_add_object_vtable(p.server, &foreign_slot, lx::shell::k_shell_path,
                                         "io.other.Interface", k_foreign_vtable, nullptr) >= 0);
    LUMEN_CHECK(sd_bus_emit_properties_changed(p.server, lx::shell::k_shell_path,
                                               "io.other.Interface", "LauncherOpen", nullptr) >= 0);
    // A deterministic barrier instead of a sleep: one connection carries messages in
    // order, so when the ToggleLauncher round trip comes back, the announce queued before
    // it has crossed the pair too — process the link's end and nothing may fire.
    LUMEN_CHECK(p.served([&] { return link.toggle_launcher(); }));
    LUMEN_CHECK(h.toggles == 1);
    link.process();
    LUMEN_CHECK(s.open_calls == opens_after_attach);
    LUMEN_CHECK(!link.launcher_open());

    h.open = true;
    server.launcher_open_changed(true);
    LUMEN_CHECK(p.settle([&] { return s.open_calls == opens_after_attach + 1; }, link));
    LUMEN_CHECK(s.open_state && link.launcher_open());
    sd_bus_slot_unref(foreign_slot);
}

LUMEN_TEST(shell_link_probe_is_bounded_when_a_peer_never_answers) {
    // 25d5633 bounded the discovery probes to 50 ms: a bus peer that never answers must
    // not hold the strip's thread for sd-bus's 25 s default (the first-scan freeze the
    // dev notebook's four deaf peers produced). accept_sender's Introspect probe is the
    // synchronous path a signal walks — here the server end is never pumped, so the
    // probe can only end at its timeout; it must come back promptly and refuse the
    // sender rather than latch anything.
    peer p;
    sink_log s;
    lx::panel::shell_link link;
    // No shell object on the peer: attach stays closed but arms the matches.
    LUMEN_CHECK(!p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(link.shell_name()[0] == '\0');
    // A peer that announces without answering probes: the interface's vtable goes on
    // after attach (sd-bus refuses emits for unregistered interfaces), the announce
    // crosses with the pump stopped (one thread at a time touches the server), and the
    // probe it triggers finds only silence.
    sd_bus_slot* announce_slot = nullptr;
    LUMEN_CHECK(sd_bus_add_object_vtable(p.server, &announce_slot, lx::shell::k_shell_path,
                                         "io.other.Interface", k_foreign_vtable, nullptr) >= 0);
    LUMEN_CHECK(sd_bus_emit_properties_changed(p.server, lx::shell::k_shell_path,
                                               "io.other.Interface", "LauncherOpen", nullptr) >= 0);
    LUMEN_CHECK(sd_bus_flush(p.server) >= 0);
    const auto t0 = std::chrono::steady_clock::now();
    link.process(); // dispatches the announce: accept_sender probes, the peer never answers
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    // The wait happened (the bound held it, not an instant refusal) and stayed near it —
    // far under the 25 s default the bound replaces.
    LUMEN_CHECK(ms >= 40);
    LUMEN_CHECK(ms < 2'000);
    // The probe failed: the sender is not the shell, nothing latched.
    LUMEN_CHECK(link.shell_name()[0] == '\0');
    LUMEN_CHECK(s.open_calls == 0);
    LUMEN_CHECK(!link.launcher_open());
    sd_bus_slot_unref(announce_slot);
}

#endif // LUMEN_HAS_LOGIND

/// A real xdg toplevel on the compositor, driven from a plain wayland-client
/// connection: mapped with a shm buffer (the compositor announces mapped windows),
/// so the wlr manager's dump to a v3-bound panel carries the parent event — both
/// wire shapes of it: null (a bare toplevel) and the mapped parent (a second
/// toplevel set as the first's parent; the compositor reuses the client's existing
/// listened handle for it, no new object). Opcode 7's NULL listener slot aborted
/// the whole panel on any desktop with a window.
struct xdg_client_globals {
    wl_compositor* comp = nullptr;
    xdg_wm_base* base = nullptr;
    wl_shm* shm = nullptr;
    xdg_surface* xs = nullptr;
    uint32_t serial = 0;
    bool configured = false;
};

void xdg_client_global(void* data, wl_registry* r, uint32_t name, const char* iface,
                       uint32_t version) {
    auto& g = *static_cast<xdg_client_globals*>(data);
    if (std::strcmp(iface, "wl_compositor") == 0)
        g.comp = static_cast<wl_compositor*>(
            wl_registry_bind(r, name, &wl_compositor_interface, version < 5 ? version : 5));
    if (std::strcmp(iface, "xdg_wm_base") == 0)
        g.base = static_cast<xdg_wm_base*>(
            wl_registry_bind(r, name, &xdg_wm_base_interface, version < 1 ? version : 1));
    if (std::strcmp(iface, "wl_shm") == 0)
        g.shm = static_cast<wl_shm*>(
            wl_registry_bind(r, name, &wl_shm_interface, version < 1 ? version : 1));
}

void xdg_client_configure(void* data, xdg_surface* xs, uint32_t serial) {
    auto& g = *static_cast<xdg_client_globals*>(data);
    g.serial = serial;
    g.configured = true;
    (void)xs;
}

void run_xdg_toplevel_client(const char* socket) {
    setenv("WAYLAND_DISPLAY", socket, 1);
    wl_display* d = wl_display_connect(nullptr);
    if (!d)
        return;
    xdg_client_globals g;
    wl_registry* registry = wl_display_get_registry(d);
    const wl_registry_listener reg_listener = {xdg_client_global,
                                               [](void*, wl_registry*, uint32_t) {}};
    wl_registry_add_listener(registry, &reg_listener, &g);
    wl_display_roundtrip(d);
    wl_display_roundtrip(d);
    if (g.comp && g.base && g.shm) {
        // Mapped with a shm buffer: the compositor announces mapped windows to the
        // wlr manager's clients. The buffer proxy lives until wl_display_disconnect,
        // like every proxy the client leaks here.
        const auto map_with_shm = [&](wl_surface* s) {
            const int mem = ::memfd_create("lumen-panel-pin-client", 0);
            const int stride = 64 * 4;
            if (mem >= 0 && ::ftruncate(mem, stride * 64) == 0) {
                wl_shm_pool* pool = wl_shm_create_pool(g.shm, mem, stride * 64);
                wl_buffer* buf =
                    wl_shm_pool_create_buffer(pool, 0, 64, 64, stride, WL_SHM_FORMAT_ARGB8888);
                wl_surface_attach(s, buf, 0, 0);
                wl_surface_damage(s, 0, 0, 64, 64);
                wl_surface_commit(s);
                wl_shm_pool_destroy(pool);
                ::close(mem);
            }
        };
        wl_surface* s = wl_compositor_create_surface(g.comp);
        g.xs = xdg_wm_base_get_xdg_surface(g.base, s);
        xdg_toplevel* tl = xdg_surface_get_toplevel(g.xs);
        const xdg_surface_listener surface_listener = {xdg_client_configure};
        xdg_surface_add_listener(g.xs, &surface_listener, &g);
        wl_surface_commit(s);
        for (int i = 0; i < 100 && !g.configured; ++i)
            wl_display_roundtrip(d);
        if (g.configured) {
            xdg_surface_ack_configure(g.xs, g.serial);
            map_with_shm(s); // mapped: the wlr manager announces it (parent: null)
        }
        // A second toplevel as the first's child: the dump's parent event for it
        // carries the base's real handle — the mapped-parent wire shape (a bare
        // toplevel only ever drives opcode 7 with null).
        xdg_client_globals child;
        wl_surface* cs = wl_compositor_create_surface(g.comp);
        xdg_surface* cxs = xdg_wm_base_get_xdg_surface(g.base, cs);
        xdg_toplevel* ctl = xdg_surface_get_toplevel(cxs);
        xdg_toplevel_set_parent(ctl, tl);
        xdg_surface_add_listener(cxs, &surface_listener, &child);
        wl_surface_commit(cs);
        for (int i = 0; i < 100 && !child.configured; ++i)
            wl_display_roundtrip(d);
        if (child.configured) {
            xdg_surface_ack_configure(cxs, child.serial);
            map_with_shm(cs); // mapped: announced with the base as its parent
        }
        // Long enough for the compositor's wlr dump to reach the panel's listener.
        for (int i = 0; i < 120; ++i) {
            wl_display_roundtrip(d);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    wl_display_disconnect(d);
}

LUMEN_TEST(panel_startup_registers_the_global_handler_before_connect) {
    // The startup ordering, executed on the wire instead of pinned on source text:
    // run() registers the display's global handler BEFORE client_.connect(), so the
    // connect's two roundtrips dispatch the registry's globals into panel_app::on_global
    // — the name match (zwlr_foreign_toplevel_manager_v1, 0fc4384) binds the toplevels'
    // pair and ext-workspace's manager right there. A handler registered after the
    // connect misses those announcements and binds nothing: the failure the ordering
    // exists to prevent. Driven in-process against the real compositor (a private
    // socket, one virtual output) through panel_app's pre-declared friend seam.
    lx::compositor::config cfg{};
    cfg.socket_name = "lumen-test-panel-startup";
    cfg.target_fps = 30.0;
    cfg.virtual_outputs = "1280x720";
    lx::compositor::compositor comp{cfg};
    LUMEN_CHECK(comp.start().ok());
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
    // A failed CHECK unwinds past the apps (their teardown runs on the still-pumped
    // connection) and must still stop the joinable thread.
    struct pump_stop {
        std::atomic<bool>& pump;
        std::thread& t;
        ~pump_stop() {
            pump.store(false, std::memory_order_release);
            if (t.joinable())
                t.join();
        }
    } stop{pump, pump_thread};
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        // Handler first (run()'s order): both session views bind during the connect.
        // globals::connect's production arm drives panel_app::connect_to_display — the
        // member run() itself connects through — so the pin holds only while run()'s
        // own path keeps the ordering.
        lx::panel::panel_app app;
        LUMEN_CHECK(lx::panel::globals::connect(app, cfg.socket_name, true));
        LUMEN_CHECK(lx::panel::globals::toplevels_bound(app));
        LUMEN_CHECK(lx::panel::globals::workspaces_bound(app));
        // The bound globals keep their registry names after the bind (zeroing them
        // after bind made on_global_remove's teardown guard dead code): removing the
        // wlr global matches the guard and tears the toplevels down; the workspaces
        // manager's global did not go and stays bound.
        const std::uint32_t zlm = lx::panel::globals::zlm_name(app);
        const std::uint32_t wlr = lx::panel::globals::wlr_name(app);
        LUMEN_CHECK(zlm != 0 && wlr != 0);
        // Real xdg toplevels land on the compositor: their wlr dump reaches the
        // panel's v3 handle listener — including the parent event in both wire
        // shapes, null (the bare toplevel) and the mapped parent (the child), the
        // event whose NULL slot aborted the panel on any desktop with a window.
        // The bound table takes both rows and stays whole.
        std::thread xdg{run_xdg_toplevel_client, cfg.socket_name};
        unsigned rows = 0;
        for (int i = 0; i < 300 && rows < 2; ++i) {
            lx::panel::globals::pump(app); // run()'s loop does this in production
            rows = lx::panel::globals::toplevels_count(app);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        xdg.join();
        LUMEN_CHECK(rows >= 2); // the child's announce is the mapped-parent event
        lx::panel::globals::global_removed(app, wlr);
        LUMEN_CHECK(!lx::panel::globals::toplevels_bound(app));
        LUMEN_CHECK(lx::panel::globals::zlm_name(app) == 0 &&
                    lx::panel::globals::wlr_name(app) == 0);
        LUMEN_CHECK(lx::panel::globals::workspaces_bound(app));
    }
    {
        // Handler after the connect: the announcements are already dispatched and gone
        // — neither bind ever runs (the strips' window facts never arrive).
        lx::panel::panel_app late;
        LUMEN_CHECK(lx::panel::globals::connect(late, cfg.socket_name, false));
        LUMEN_CHECK(!lx::panel::globals::toplevels_bound(late));
        LUMEN_CHECK(!lx::panel::globals::workspaces_bound(late));
    }
}

LUMEN_TEST(panel_config_read_reads_an_eof_offset_memfd) {
    // The compositor writes the config memfd with a ::write loop, which leaves the
    // open file description's offset at EOF — and the fd the panel receives shares
    // that description, so an offset-ful ::read starts at EOF and returns 0 bytes (the
    // synthetic EIO/errno=5 every non-empty zlm_panel_v1.config hit on the seat before
    // the fix, while the shell read the same generation fine: bridge.cppm reads with
    // ::pread). read_config_fd reads by offset and must hand back the full report.
    constexpr std::string_view report =
        "# lumen\n[panel]\napps = true\nclock = true\n[clock]\nshow_seconds = false\n";
    const int fd = ::memfd_create("lumen-panel-config-pin", 0);
    LUMEN_CHECK(fd >= 0);
    if (fd < 0)
        return;
    std::size_t written = 0;
    while (written < report.size()) {
        const ssize_t n = ::write(fd, report.data() + written, report.size() - written);
        if (n <= 0)
            break;
        written += static_cast<std::size_t>(n);
    }
    LUMEN_CHECK(written == report.size());
    // As the compositor's ::write loop leaves it: the offset sits at EOF.
    const off_t at = ::lseek(fd, 0, SEEK_CUR);
    LUMEN_CHECK(static_cast<std::size_t>(at) == report.size());
    // The full report comes back (0 = success), reading from offset 0 despite the fd's
    // own offset.
    std::string bytes;
    LUMEN_CHECK(lx::panel::config_reader::read(fd, bytes, report.size()) == 0);
    LUMEN_CHECK(bytes == report);
    // A size beyond the content still names the failure (EOF short) instead of looping.
    std::string beyond;
    LUMEN_CHECK(lx::panel::config_reader::read(fd, beyond, report.size() + 8) == EIO);
    ::close(fd);
}

LUMEN_TEST(panel_config_read_refuses_an_oversize_size) {
    // zlm_panel_v1.config carries the size as the peer's integer, and on_config handed it
    // straight to read_config_fd's out.resize(size) — where lx.shell's bridge.cppm bounds
    // its zlm_shell_v1.config listener too, both by lx.config's k_max_config_report_bytes
    // (panel_config_accepts_the_largest_legitimate_report ties it to the assembly).
    // read_config_fd bounds it itself now, so neither caller can skip the check: one past
    // the bound is refused before anything is allocated (E2BIG — not EIO, which names a
    // short read), the bound itself is not refused (inclusive, as the bridge's is), and an
    // over-size generation reaches no apply.
    constexpr std::size_t cap = lx::config::k_max_config_report_bytes; // the readers' bound
    const auto make_memfd = [](std::string_view bytes) {
        const int fd = ::memfd_create("lumen-panel-oversize-pin", 0);
        LUMEN_CHECK(fd >= 0);
        if (fd < 0)
            return -1;
        std::size_t written = 0;
        while (written < bytes.size()) {
            const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
            if (n <= 0)
                break;
            written += static_cast<std::size_t>(n);
        }
        LUMEN_CHECK(written == bytes.size());
        return fd;
    };

    // (a) One past the bound, against a small memfd: refused as over-size — not the EIO
    // a short read gives — and the string was never grown for the request.
    constexpr std::string_view report = "[panel]\nenable = true\n";
    const int fd = make_memfd(report);
    LUMEN_CHECK(fd >= 0);
    if (fd < 0)
        return;
    std::string over;
    const std::size_t before = over.capacity();
    const int verdict = lx::panel::config_reader::read(fd, over, cap + 1);
    LUMEN_CHECK(verdict == E2BIG);
    LUMEN_CHECK(over.capacity() == before);
    LUMEN_CHECK(over.empty());
    // (b) Exactly the bound is not refused (inclusive, as the bridge's `<=`): the read
    // proceeds, and on the small memfd it fails the way any short read does.
    std::string edge;
    LUMEN_CHECK(lx::panel::config_reader::read(fd, edge, cap) == EIO);
    ::close(fd);

    // (c) The on_config leg: an over-size generation whose bytes WOULD apply (a real
    // cap + 1 bytes of valid configuration, disabling the panel) leaves the app's
    // configuration untouched — and its fd is closed, as on every on_config path.
    std::string oversize = "[panel]\nenable = false\n";
    oversize.append(cap + 1 - oversize.size(), '\n'); // blank lines: valid TOML still
    const int big = make_memfd(oversize);
    LUMEN_CHECK(big >= 0);
    if (big < 0)
        return;
    lx::panel::panel_app app; // never configured: [panel] enable is the default (true)
    LUMEN_CHECK(lx::panel::config_reader::enabled(app));
    lx::panel::config_reader::deliver(app, big, static_cast<unsigned>(cap + 1), 7u);
    LUMEN_CHECK(lx::panel::config_reader::enabled(app)); // untouched: no apply
    LUMEN_CHECK(::fcntl(big, F_GETFD) == -1 && errno == EBADF);
}

LUMEN_TEST(panel_config_accepts_the_largest_legitimate_report) {
    // The readers' bound is lx.config's k_max_config_report_bytes, derived from what add_layer
    // lays down per layer — the marker, the path, a newline, the content (at most
    // k_max_layer_bytes: locate.cppm refuses only a larger file) and the newline closing a
    // content that lacks one — times k_max_layers. The largest report the compositor can
    // legitimately build is assembled through that production path here, and the panel must
    // take it: the bound the readers used to carry on their own (8 * 256 KiB + 4 KiB =
    // 2101248) sat 128 bytes under it, and refused it.
    std::string content = "[panel]\nenable = false\n";
    content.append(lx::config::k_max_layer_bytes - content.size() - 1, '\n'); // blank lines
    content.push_back('#'); // a comment cut by the file's end: no final newline to keep
    const std::string path(sizeof(lx::config::layer_info::path) - 1, 'p'); // all add_layer keeps
    lx::config::config_text report{};
    for (unsigned layer = 0; layer < lx::config::k_max_layers; ++layer)
        LUMEN_CHECK(report.add_layer(path, content));
    LUMEN_CHECK(!report.add_layer(path, content)); // a ninth: too many, as for read_config

    // (a) The tie: the assembly's largest is the number worked out by hand, and the bound is
    // exactly it — the path counted as all add_layer keeps of layer_info::path, its terminator
    // excluded — so a bound under the largest, or one loosened past it, fails here.
    constexpr std::size_t k_largest = 8u * (256u * 1024u + 15u + 511u + 2u); // = 2101376
    LUMEN_CHECK(content.size() == lx::config::k_max_layer_bytes);
    LUMEN_CHECK(report.layers.size() == lx::config::k_max_layers);
    LUMEN_CHECK(report.bytes.size() == k_largest);
    LUMEN_CHECK(k_largest == lx::config::k_max_config_report_bytes);
    const auto make_memfd = [](std::string_view bytes) {
        const int fd = ::memfd_create("lumen-panel-largest-config-pin", 0);
        LUMEN_CHECK(fd >= 0);
        if (fd < 0)
            return -1;
        std::size_t written = 0;
        while (written < bytes.size()) {
            const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
            if (n <= 0)
                break;
            written += static_cast<std::size_t>(n);
        }
        LUMEN_CHECK(written == bytes.size());
        return fd;
    };

    // (b) The panel's reader takes exactly that many bytes off a memfd carrying it, whole.
    const int fd = make_memfd(report.bytes);
    LUMEN_CHECK(fd >= 0);
    if (fd < 0)
        return;
    std::string bytes;
    LUMEN_CHECK(lx::panel::config_reader::read(fd, bytes, k_largest) == 0);
    LUMEN_CHECK(bytes == report.bytes);

    // (c) One byte more than the largest legitimate report is refused as over-size, nothing
    // read: the memfd really holds it, so a short read could not stand in for the refusal.
    std::string oversize = report.bytes;
    oversize.push_back('\n');
    const int big = make_memfd(oversize);
    LUMEN_CHECK(big >= 0);
    if (big >= 0) {
        std::string over;
        const std::size_t before = over.capacity();
        LUMEN_CHECK(lx::panel::config_reader::read(big, over, oversize.size()) == E2BIG);
        LUMEN_CHECK(over.capacity() == before);
        LUMEN_CHECK(over.empty());
        ::close(big);
    }

    // (d) And through on_config the generation applies: eight layers saying `[panel] enable =
    // false` disable the panel, where the read's refusal used to keep the previous
    // configuration.
    lx::panel::panel_app app; // never configured: [panel] enable is the default (true)
    LUMEN_CHECK(lx::panel::config_reader::enabled(app));
    lx::panel::config_reader::deliver(app, fd, static_cast<unsigned>(k_largest), 7u);
    LUMEN_CHECK(!lx::panel::config_reader::enabled(app));
    LUMEN_CHECK(::fcntl(fd, F_GETFD) == -1 && errno == EBADF);
}

LUMEN_TEST(panel_config_enable_false_exits_cleanly_from_report) {
    // Pin (b): `[panel] enable = false` delivered in a compositor config memfd (offset left
    // at EOF, matching build_config_report) flows through on_config -> read_config_fd ->
    // parse_config -> apply_config and schedules a clean exit 0 on the event loop with zero
    // strips created; `enable = true` leaves the loop running until the bounded deadline.
    const auto make_memfd = [](std::string_view report) {
        const int fd = ::memfd_create("lumen-panel-enable-pin", 0);
        LUMEN_CHECK(fd >= 0);
        if (fd < 0)
            return -1;
        std::size_t written = 0;
        while (written < report.size()) {
            const ssize_t n = ::write(fd, report.data() + written, report.size() - written);
            if (n <= 0)
                break;
            written += static_cast<std::size_t>(n);
        }
        LUMEN_CHECK(written == report.size());
        return fd;
    };

    {
        constexpr std::string_view off = "[panel]\nenable = false\n";
        const int fd = make_memfd(off);
        LUMEN_CHECK(fd >= 0);
        lx::panel::panel_app app;
        lx::panel::config_reader::deliver(app, fd, static_cast<unsigned>(off.size()), 1);
        LUMEN_CHECK(!lx::panel::config_reader::enabled(app));
        LUMEN_CHECK(lx::panel::config_reader::strip_count(app) == 0);
        const int code = lx::panel::config_reader::run_bounded(app, 200, -1, [] {});
        LUMEN_CHECK(code == 0);
    }
    {
        constexpr std::string_view on = "[panel]\nenable = true\n";
        const int fd = make_memfd(on);
        LUMEN_CHECK(fd >= 0);
        lx::panel::panel_app app;
        lx::panel::config_reader::deliver(app, fd, static_cast<unsigned>(on.size()), 1);
        LUMEN_CHECK(lx::panel::config_reader::enabled(app));
        // No clean exit queued: the bounded deadline (code 2) terminates the test run.
        const int code = lx::panel::config_reader::run_bounded(app, 30, -1, [] {});
        LUMEN_CHECK(code == 2);
    }
}

LUMEN_TEST(panel_live_enable_transition_exits_cleanly_on_false) {
    // Pin (c): on an actively running event loop, apply_config(enable=true) does not exit
    // the loop, while a live transition to apply_config(enable=false) triggers clean exit 0
    // through loop_.quit(0) promptly (well before the safety deadline).
    lx::panel::panel_app app;
    lx::config::config_snapshot enabled_cfg = lx::config::default_config();
    enabled_cfg.panel.enable = true;
    enabled_cfg.panel.clock = false;

    bool applied_true = false;
    const int stay_code = lx::panel::config_reader::run_bounded(app, 40, 5, [&] {
        lx::panel::config_reader::apply(app, enabled_cfg);
        applied_true = true;
    });
    LUMEN_CHECK(applied_true);
    LUMEN_CHECK(lx::panel::config_reader::enabled(app));
    LUMEN_CHECK(stay_code == 2); // loop kept running until the 40 ms deadline

    lx::config::config_snapshot disabled_cfg = lx::config::default_config();
    disabled_cfg.panel.enable = false;
    bool applied_false = false;
    const auto t0 = std::chrono::steady_clock::now();
    const int exit_code = lx::panel::config_reader::run_bounded(app, 500, 5, [&] {
        lx::panel::config_reader::apply(app, disabled_cfg);
        applied_false = true;
    });
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    LUMEN_CHECK(applied_false);
    LUMEN_CHECK(!lx::panel::config_reader::enabled(app));
    LUMEN_CHECK(lx::panel::config_reader::strip_count(app) == 0);
    LUMEN_CHECK(exit_code == 0);
    LUMEN_CHECK(elapsed_ms < 250);
}

namespace {

/// The logger's lines while a pin runs (test_logf.cpp's capture), each with its level and
/// category: the pin reads the warn a refused arm leaves. The sink and the minimum level
/// come back when it goes — on a failed CHECK's unwind too.
struct log_capture {
    explicit log_capture(lx::trace::level min)
        : previous_{lx::trace::logger::global().min_level()} {
        lx::trace::logger::global().set_sink(&sink, this);
        lx::trace::logger::global().set_min_level(min);
    }
    ~log_capture() {
        lx::trace::logger::global().set_sink(nullptr);
        lx::trace::logger::global().set_min_level(previous_);
    }
    log_capture(const log_capture&) = delete;
    log_capture& operator=(const log_capture&) = delete;
    static void sink(lx::trace::level lvl, const char* category, const char* message, void* user) {
        auto& c = *static_cast<log_capture*>(user);
        c.levels.push_back(lvl);
        c.categories.emplace_back(category);
        c.lines.emplace_back(message);
    }
    std::vector<lx::trace::level> levels;
    std::vector<std::string> categories;
    std::vector<std::string> lines;
    lx::trace::level previous_;
};

} // namespace

LUMEN_TEST(panel_timer_arm_reports_a_refused_settime) {
    // The clock's and the tooltip's arm sites go through arm_fd_timer, and its verdict is
    // timerfd_settime's own return: a refused call reports failure and leaves one warn on
    // the file's category. Both sites used to drop the return on the floor — a tooltip
    // whose arm failed simply never showed. -1 is the members' "no timer" sentinel (EBADF);
    // a memfd is a valid descriptor that is no timer (EINVAL).
    itimerspec its{};
    its.it_value.tv_nsec = 500'000'000; // the tooltip's delay
    const int not_a_timer = ::memfd_create("lumen-panel-timer-arm-pin", 0);
    LUMEN_CHECK(not_a_timer >= 0);
    if (not_a_timer < 0)
        return;
    log_capture log{lx::trace::level::trace}; // every level: the count is exact
    LUMEN_CHECK(!lx::panel::timer_arm_seam::arm(-1, its, "pin"));
    LUMEN_CHECK(!lx::panel::timer_arm_seam::arm(not_a_timer, its, "pin"));
    LUMEN_CHECK(log.levels.size() == 2); // one line per refused call, nothing more
    LUMEN_CHECK(log.levels[0] == lx::trace::level::warn && log.categories[0] == "panel");
    LUMEN_CHECK(log.levels[1] == lx::trace::level::warn && log.categories[1] == "panel");
    LUMEN_CHECK(log.lines[0] == "cannot set the pin timer: errno=9");
    LUMEN_CHECK(log.lines[1] == "cannot set the pin timer: errno=22");
    ::close(not_a_timer);
}

LUMEN_TEST(panel_timer_arm_reports_success_on_a_timerfd) {
    // The way every arm takes: the call succeeds, nothing is logged, and the timer holds
    // the setting it was given — created as lumen-panel creates its two (CLOCK_REALTIME,
    // TFD_CLOEXEC | TFD_NONBLOCK), read back from the kernel.
    const int fd = ::timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    LUMEN_CHECK(fd >= 0);
    if (fd < 0)
        return;
    itimerspec its{};
    its.it_value.tv_sec = 3600;  // far off: nothing fires while the pin runs
    its.it_interval.tv_sec = 60; // the clock's period
    log_capture log{lx::trace::level::trace};
    LUMEN_CHECK(lx::panel::timer_arm_seam::arm(fd, its, "pin"));
    LUMEN_CHECK(log.lines.empty());
    itimerspec armed{};
    LUMEN_CHECK(::timerfd_gettime(fd, &armed) == 0);
    // The hour that was asked for, less whatever passed since the arm.
    const long long left = armed.it_value.tv_sec * 1'000'000'000LL + armed.it_value.tv_nsec;
    LUMEN_CHECK(left > 3599LL * 1'000'000'000LL && left < 3601LL * 1'000'000'000LL);
    LUMEN_CHECK(armed.it_interval.tv_sec == 60 && armed.it_interval.tv_nsec == 0);
    ::close(fd);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
