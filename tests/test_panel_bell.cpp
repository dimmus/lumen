// The panel's bell over the shell link (:shell_link, ADR-014 §5.2) against the real
// server partition (lx.shell.shared's shell_dbus_server) over a socketpair: the GetState
// fetch at attach (scalars live, the history newest first, the parse's cap of the wire's
// 50 rows), the bell's requests — SetDnd, ClearHistory, Forget, Invoke — reaching the
// host, the Changed signal driving one refetch, and the restart recovery (a fresh shell
// re-discovered on its first signal answers with its own state; the detached link's bell
// is no state at all). The server's own wire pins (the GetState shape, the invoke's
// ActivationToken-before-ActionInvoked order) are test_shell_dbus'.
//
// Harness notes: as test_panel_shell_link's — a direct socketpair has no bus driver, so
// ListNames is stubbed and outgoing signals are stamped with the peer name; the server
// end is pumped on a helper thread while the link's synchronous calls run.
#include "lumen_test.hpp"
#include "render_node.hpp"

#ifdef LUMEN_HAS_LOGIND
#include <poll.h>
#include <sys/socket.h>

#include <systemd/sd-bus.h>
#endif

import std;
import lx.compositor;
import lx.foundation;
import lx.runtime;
import lx.scheduler;
import lx.shell.panel;
import lx.shell.shared;

namespace {

#ifdef LUMEN_HAS_LOGIND

using lx::panel::shell_link_sink;
using lx::shell::shell_dbus_host;
using lx::shell::shell_dbus_server;
using lx::shell::shell_notify_entry;
using lx::shell::shell_notify_state;

constexpr const char* k_peer = ":1.0"; // the server connection's peer name on this pair

/// The shape check of a menu row's stamp: "HH:MM" at the head (the local zone's values
/// are the host's; only the digits-and-colon shape is pinned, never the wall time).
[[nodiscard]] bool hhmm(std::string_view label) {
    return label.size() >= 5 && std::isdigit(static_cast<unsigned char>(label[0])) &&
           std::isdigit(static_cast<unsigned char>(label[1])) && label[2] == ':' &&
           std::isdigit(static_cast<unsigned char>(label[3])) &&
           std::isdigit(static_cast<unsigned char>(label[4]));
}

/// What the interface told the shell, recorded (the §5.3 stub beside the bell's rows).
struct host_log {
    unsigned toggles = 0;
    unsigned launch_serials = 0;
    unsigned launch_serial = 0;
    bool open = false;
    unsigned sets = 0;
    char output[32] = "";
    // The bell's answers.
    shell_notify_state bell{};
    shell_notify_entry rows[8]{};
    unsigned rows_n = 0;
    unsigned dnd_sets = 0;
    bool dnd_last = false;
    unsigned clears = 0;
    unsigned forgets = 0;
    unsigned invokes = 0;
    unsigned invoke_id = 0;
    char invoke_key[32] = "";
    char invoke_token[64] = "";
};

shell_dbus_host stub_host(host_log& log) {
    return {
        .toggle_launcher = [](void* user) { ++static_cast<host_log*>(user)->toggles; },
        .launch_settings =
            [](unsigned serial, void* user) {
                auto& l = *static_cast<host_log*>(user);
                ++l.launch_serials;
                l.launch_serial = serial;
            },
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
        .notify_state = [](shell_notify_state* out,
                           void* user) { *out = static_cast<host_log*>(user)->bell; },
        .notify_history =
            [](shell_notify_entry* out, void* user) {
                auto& l = *static_cast<host_log*>(user);
                for (unsigned i = 0; i < l.rows_n; ++i)
                    out[i] = l.rows[i];
                return l.rows_n;
            },
        .set_dnd =
            [](bool on, void* user) {
                auto& l = *static_cast<host_log*>(user);
                ++l.dnd_sets;
                l.dnd_last = on;
            },
        .clear_history = [](void* user) { ++static_cast<host_log*>(user)->clears; },
        .forget =
            [](unsigned id, void* user) {
                auto& l = *static_cast<host_log*>(user);
                l.forgets = id; // the last forget's id, and that one happened
            },
        .invoke =
            [](unsigned id, const char* key, const char* token, void* user) {
                auto& l = *static_cast<host_log*>(user);
                ++l.invokes;
                l.invoke_id = id;
                *std::format_to_n(l.invoke_key, sizeof(l.invoke_key) - 1, "{}", key ? key : "")
                     .out = '\0';
                *std::format_to_n(l.invoke_token, sizeof(l.invoke_token) - 1, "{}",
                                  token ? token : "")
                     .out = '\0';
                return true;
            },
        .user = &log};
}

/// What the link told the strip, recorded.
struct sink_log {
    unsigned open_calls = 0;
    bool open_state = false;
    unsigned failed_calls = 0;
    char text[128] = "";
    unsigned bell_calls = 0;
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
            .bell_changed = [](void* user) { ++static_cast<sink_log*>(user)->bell_calls; },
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

/// GetState with sixty history rows on the wire (newest first) — more than the parse
/// keeps, so the client's cap pins against a real reply, not a stub host (whose answer
/// the server partition already clamps at the wire's 50).
int get_state_sixty(sd_bus_message* m, void*, sd_bus_error*) {
    sd_bus_message* r = nullptr;
    if (sd_bus_message_new_method_return(m, &r) < 0)
        return -1;
    int rc = sd_bus_message_append(r, "bbu", 1, 0, 60u);
    if (rc >= 0)
        rc = sd_bus_message_open_container(r, 'a', "(uxssb)");
    for (unsigned i = 0; rc >= 0 && i < 60; ++i)
        rc = sd_bus_message_append(r, "(uxssb)", 60u - i, static_cast<std::int64_t>(1'000 + i),
                                   "App", "Sum", 0);
    if (rc >= 0)
        rc = sd_bus_message_close_container(r);
    if (rc >= 0)
        rc = sd_bus_send(nullptr, r, nullptr);
    sd_bus_message_unref(r);
    return rc;
}

const sd_bus_vtable k_sixty_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD_WITH_ARGS("GetState", SD_BUS_NO_ARGS,
                            SD_BUS_RESULT("b", owned, "b", dnd, "u", unread, "a(uxssb)", history),
                            get_state_sixty, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/// A socketpair pair of connections: the shell's end (the shell_dbus_server object or a
/// custom vtable and the driver stub are attached by the tests) and the panel's end.
/// `pump()` runs the server end on a helper thread — the link's synchronous calls (and
/// the Introspect probe inside a signal's accept_sender) block their caller until the
/// peer answers, so the harness answers from a helper thread while the test drives the
/// panel end. Emits run with the pump stopped, so one thread at a time touches the
/// server connection.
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

    /// Processes the panel's end until `pred` or ~2 s pass (pumped: a first signal from
    /// a shell the link has not met yet sends accept_sender's Introspect probe — a
    /// synchronous call the peer must answer while the loop runs; the refetch it
    /// schedules answers the same way).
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

LUMEN_TEST(bell_state_is_fetched_at_attach) {
    // A fresh client's view: the scalars live, the history newest first with the rows'
    // fields whole, and the strip told once.
    peer p;
    host_log h;
    h.bell = {.owned = true, .dnd = true, .unread = 2};
    // Newest first: b (id 2) leads, a (id 1) follows — a with actions, b without.
    h.rows[1] = {.id = 1,
                 .at = 1'700'000'100,
                 .application = "App One",
                 .summary = "Summary one",
                 .has_actions = true};
    h.rows[0] = {.id = 2,
                 .at = 1'700'000'200,
                 .application = "App Two",
                 .summary = "Summary two",
                 .has_actions = false};
    h.rows_n = 2;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(link.attached());
    LUMEN_CHECK(s.bell_calls == 1);
    LUMEN_CHECK(link.bell().owned && link.bell().dnd && link.bell().unread == 2);

    lx::shell::shell_notify_entry rows[8]{};
    const unsigned n = link.bell_history(rows, 8);
    LUMEN_CHECK(n == 2);
    // Newest first, whole rows.
    LUMEN_CHECK(rows[0].id == 2 && rows[0].application == std::string_view{"App Two"} &&
                rows[0].summary == std::string_view{"Summary two"} && !rows[0].has_actions);
    LUMEN_CHECK(rows[0].at == 1'700'000'200);
    LUMEN_CHECK(rows[1].id == 1 && rows[1].application == std::string_view{"App One"} &&
                rows[1].summary == std::string_view{"Summary one"} && rows[1].has_actions);
    // The copy is bounded by the caller's cap.
    LUMEN_CHECK(link.bell_history(rows, 1) == 1 && rows[0].id == 2);
}

LUMEN_TEST(bell_state_parse_keeps_the_wires_cap) {
    // A server (a bare vtable, beyond the partition's own clamp) answers GetState with
    // sixty rows: the link keeps the wire's 50 newest — the §3.5 table the server's cap
    // names, held on the panel side too — and the scalars arrive whole.
    peer p;
    sd_bus_slot* slot = nullptr;
    LUMEN_CHECK(sd_bus_add_object_vtable(p.server, &slot, lx::shell::k_shell_path,
                                         lx::shell::k_shell_interface, k_sixty_vtable,
                                         nullptr) >= 0);
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(link.bell().owned && !link.bell().dnd && link.bell().unread == 60);

    lx::shell::shell_notify_entry rows[lx::shell::k_notify_history_max + 8]{};
    const unsigned n = link.bell_history(rows, std::size(rows));
    LUMEN_CHECK(n == lx::shell::k_notify_history_max);
    // Newest first: the first kept row is the newest of the sixty; the last kept is the
    // 50th — the oldest ten never arrived.
    LUMEN_CHECK(rows[0].id == 60);
    LUMEN_CHECK(rows[lx::shell::k_notify_history_max - 1].id ==
                60 - (lx::shell::k_notify_history_max - 1));
}

LUMEN_TEST(bell_requests_reach_the_host) {
    // The bell's members are the strip's words: SetDnd (the middle click's switch, both
    // ways), ClearHistory, Forget and Invoke with the caller's token.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));

    LUMEN_CHECK(p.served([&] { return link.set_dnd(true); }));
    LUMEN_CHECK(h.dnd_sets == 1 && h.dnd_last);
    LUMEN_CHECK(p.served([&] { return link.set_dnd(false); }));
    LUMEN_CHECK(h.dnd_sets == 2 && !h.dnd_last);

    p.served([&] { link.clear_history(); });
    LUMEN_CHECK(h.clears == 1);
    p.served([&] { link.forget(7u); });
    LUMEN_CHECK(h.forgets == 7);
    p.served([&] { link.invoke(5u, "ok", "tok-9"); });
    LUMEN_CHECK(h.invokes == 1 && h.invoke_id == 5);
    LUMEN_CHECK(h.invoke_key == std::string_view{"ok"});
    LUMEN_CHECK(h.invoke_token == std::string_view{"tok-9"});
    // An invocation without a token (the mint did not complete in time) sends none.
    p.served([&] { link.invoke(6u, "ok", ""); });
    LUMEN_CHECK(h.invokes == 2 && h.invoke_id == 6 && h.invoke_token[0] == '\0');

    // A dead shell refuses and forgets the name (the restart re-discovers on the next
    // signal); the request's discipline is ToggleLauncher's.
    server.detach();
    LUMEN_CHECK(!p.served([&] { return link.set_dnd(true); }));
    LUMEN_CHECK(h.dnd_sets == 2);
    LUMEN_CHECK(link.shell_name()[0] == '\0');
}

LUMEN_TEST(bell_state_is_refetched_on_changed) {
    // The shell's Changed is the refetch hint: the link answers with one GetState, whose
    // fresh answer reaches the strips through the sink. Nothing moves without one.
    peer p;
    host_log h;
    h.bell = {.owned = true, .dnd = false, .unread = 1};
    h.rows[0] = {.id = 1, .at = 1'700'000'000, .application = "App", .summary = "One"};
    h.rows_n = 1;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(s.bell_calls == 1 && !link.bell().dnd);

    // Quiet stays quiet: one served round trip (the announce queued before it has
    // crossed the pair) and a process pass — no signal, no refetch.
    p.served([&] {});
    link.process();
    LUMEN_CHECK(s.bell_calls == 1);

    // The bell's state moved on the shell: the link refetches and tells the strips.
    h.bell.dnd = true;
    h.bell.unread = 2;
    server.changed();
    LUMEN_CHECK(p.settle([&] { return s.bell_calls == 2; }, link));
    LUMEN_CHECK(link.bell().dnd && link.bell().unread == 2);
    // The rows follow too (the host answers newest first: the new entry leads).
    h.rows[1] = h.rows[0];
    h.rows[0] = {.id = 2, .at = 1'700'000'050, .application = "App", .summary = "Two"};
    h.rows_n = 2;
    server.changed();
    LUMEN_CHECK(p.settle([&] { return s.bell_calls == 3; }, link));
    lx::shell::shell_notify_entry rows[8]{};
    LUMEN_CHECK(link.bell_history(rows, 8) == 2 && rows[0].id == 2 && rows[1].id == 1);
}

LUMEN_TEST(bell_state_recovers_after_a_restart) {
    // The shell went away: its object unexports, the link's next request fails and
    // forgets the name (the restart re-discovers on the next signal); the broken
    // connection's recovery — the link-level detach — clears the bell, so the strips
    // draw nothing while no shell exists. Either way the fresh shell's own state flows:
    // the restart recovery's refetch.
    peer p;
    host_log h;
    h.bell = {.owned = true, .dnd = false, .unread = 1};
    h.rows[0] = {.id = 1, .at = 1'700'000'000, .application = "Old", .summary = "shell"};
    h.rows_n = 1;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::shell_link link;
    LUMEN_CHECK(p.served([&] { return link.attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(s.bell_calls == 1 && link.bell().owned);

    // The object goes: the next bell request fails and forgets the shell.
    server.detach();
    LUMEN_CHECK(!p.served([&] { return link.set_dnd(true); }));
    LUMEN_CHECK(h.dnd_sets == 0);
    LUMEN_CHECK(link.shell_name()[0] == '\0');

    // The fresh shell announces itself: re-discovery by interface match, then the
    // refetch — its own state, not the old shell's.
    h.bell = {.owned = true, .dnd = true, .unread = 0};
    h.rows_n = 0;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    h.open = true; // the announcement carries the live property value
    server.launcher_open_changed(true);
    LUMEN_CHECK(p.settle([&] { return s.bell_calls == 2; }, link));
    LUMEN_CHECK(link.shell_name() == std::string_view{k_peer});
    LUMEN_CHECK(link.bell().dnd && link.bell().unread == 0 && link.bell().owned);
    lx::shell::shell_notify_entry rows[8]{};
    LUMEN_CHECK(link.bell_history(rows, 8) == 0);
    // And the fresh shell answers the bell's requests.
    LUMEN_CHECK(p.served([&] { return link.set_dnd(false); }));
    LUMEN_CHECK(h.dnd_sets == 1 && !h.dnd_last);

    // The broken connection's recovery path (the process restart's real shape): the
    // link-level detach clears the bell — no shell, no indicator.
    link.detach();
    LUMEN_CHECK(!link.bell().owned && !link.bell().dnd && link.bell().unread == 0);
    LUMEN_CHECK(link.bell_history(rows, 8) == 0);
}

LUMEN_TEST(bell_invoke_without_activation_goes_on_without_a_token) {
    // request_history_invoke's no-activation arm (app.cppm): a client with neither the
    // activation global nor a seat — here the unconnected panel_app's display, the state
    // production reaches when the compositor serves none — invokes at once with "" (the
    // shell then sends no ActivationToken, only ActionInvoked), and no slot is consumed.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::panel_app app;
    LUMEN_CHECK(
        p.served([&] { return lx::panel::invoke_seam::link(app).attach(p.client, make_sink(s)); }));
    // The Invoke is a synchronous bus call: it runs served (the peer answers).
    p.served([&] { lx::panel::invoke_seam::request(app, 5u, "ok"); });
    LUMEN_CHECK(h.invokes == 1 && h.invoke_id == 5);
    LUMEN_CHECK(h.invoke_key == std::string_view{"ok"});
    LUMEN_CHECK(h.invoke_token[0] == '\0');
    LUMEN_CHECK(lx::panel::invoke_seam::waiting(app) == 0);
    LUMEN_CHECK(!lx::panel::invoke_seam::gate_pending(app));
}

LUMEN_TEST(bell_invoke_overflow_rejects_without_a_slot) {
    // Four in flight is beyond any click path: with the fixed table full (occupied,
    // none expired — the stuffed slots' state is all the overflow arm reads), the fifth
    // request goes on without a token (§3.5's overflow discipline — reject, the action
    // still runs) and consumes no slot. Stuffed, not minted: a real token needs the
    // wire, and the markers are never destroyed on the paths this drives.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::panel_app app;
    LUMEN_CHECK(
        p.served([&] { return lx::panel::invoke_seam::link(app).attach(p.client, make_sink(s)); }));
    LUMEN_CHECK(lx::panel::invoke_seam::stuff(app, 4));
    LUMEN_CHECK(lx::panel::invoke_seam::waiting(app) == 4);
    LUMEN_CHECK(!lx::panel::invoke_seam::gate_pending(app)); // occupied, none expired
    p.served([&] { lx::panel::invoke_seam::request(app, 7u, "default"); });
    LUMEN_CHECK(h.invokes == 1 && h.invoke_id == 7);
    LUMEN_CHECK(h.invoke_key == std::string_view{"default"});
    LUMEN_CHECK(h.invoke_token[0] == '\0');
    LUMEN_CHECK(lx::panel::invoke_seam::waiting(app) == 4);
}

// ── the tray's menu and tooltip pins (the tray_seam harness) ─────────────────

namespace {

// The world's end of a second socketpair (the test_panel_tray rig, minimized to the one
// item the pins need): the bus driver (Hello, ListNames, the name requests, the matches),
// a StatusNotifierItem whose properties read like a real indicator's (Menu at /MenuBar,
// ItemIsMenu, ToolTip "Tip"), and a com.canonical.dbusmenu vtable whose Event calls are
// recorded — the menu guard's wire assert: a refused reply sends no Event at all, while
// the broken tree's close-over-open sends the replaced menu's "closed" (and the new
// menu's "opened").

std::vector<std::string> g_menu_events;

int menu_event_record(sd_bus_message* m, void*, sd_bus_error*) {
    int id = 0;
    const char* type = nullptr;
    if (sd_bus_message_read(m, "is", &id, &type) >= 0)
        g_menu_events.emplace_back(type ? type : "");
    return 0; // Event has no reply; the tray's call carries the ignore-reply callback
}

const sd_bus_vtable k_pin_menu_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Event", "isvu", "", menu_event_record, 0),
    SD_BUS_VTABLE_END,
};

int pin_hello(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "s", ":1.0");
}

int pin_list_names(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "as", 1, ":1.0");
}

int pin_request_name(sd_bus_message* m, void* userdata, sd_bus_error*) {
    const char* name = nullptr;
    std::uint32_t flags = 0;
    if (sd_bus_message_read(m, "su", &name, &flags) < 0)
        return -1;
    // The panel is alone on this pair: every name request answers primary.
    (void)userdata;
    return sd_bus_reply_method_return(m, "u", 1u);
}

int pin_noop(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "");
}

const sd_bus_vtable k_pin_driver_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Hello", "", "s", pin_hello, 0),
    SD_BUS_METHOD("ListNames", "", "as", pin_list_names, 0),
    SD_BUS_METHOD("RequestName", "su", "u", pin_request_name, 0),
    SD_BUS_METHOD("ReleaseName", "s", "", pin_noop, 0),
    SD_BUS_METHOD("AddMatch", "s", "", pin_noop, 0),
    SD_BUS_METHOD("RemoveMatch", "s", "", pin_noop, 0),
    SD_BUS_VTABLE_END,
};

int pin_item_prop(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply,
                  void*, sd_bus_error*) {
    const std::string p{property};
    if (p == "Id")
        return sd_bus_message_append(reply, "s", "probe-id");
    if (p == "Title")
        return sd_bus_message_append(reply, "s", "Probe title");
    if (p == "Status")
        return sd_bus_message_append(reply, "s", "Active");
    if (p == "IconName")
        return sd_bus_message_append(reply, "s", "probe-icon");
    if (p == "ItemIsMenu")
        return sd_bus_message_append(reply, "b", 0);
    if (p == "Menu")
        return sd_bus_message_append(reply, "o", "/MenuBar");
    if (p == "ToolTip") {
        int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
        if (r >= 0)
            r = sd_bus_message_append(reply, "s", "");
        if (r >= 0)
            r = sd_bus_message_open_container(reply, 'a', "(iiay)");
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        if (r >= 0)
            r = sd_bus_message_append(reply, "ss", "Tip", "<b>tip</b> text");
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        return r;
    }
    if (p == "IconPixmap") {
        int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
        const std::uint8_t px[] = {0xFF, 0x00, 0xFF, 0x00};
        if (r >= 0)
            r = sd_bus_message_append(reply, "(iiay)", 1, 1, 4, px[0], px[1], px[2], px[3]);
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        return r;
    }
    return sd_bus_message_append(reply, "s", "");
}

const sd_bus_vtable k_pin_item_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Id", "s", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("Title", "s", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("Status", "s", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("IconName", "s", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("IconPixmap", "a(iiay)", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("ItemIsMenu", "b", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("Menu", "o", pin_item_prop, 0, 0),
    SD_BUS_PROPERTY("IconThemePath", "s", pin_item_prop, 0, 0),
    SD_BUS_VTABLE_END,
};

/// The app side: the in-process compositor and the panel app, started through the seam
/// (the bell invoke expiry's harness shape, plus the frame ticks test_panel_hover_repro's
/// parent drives — a virtual output's wl_output global materializes at the first tick_ui,
/// so the ticks must run before the panel connects or its registry sees no output). The
/// pump thread dispatches and ticks the compositor while the test drives the app; the
/// pump stops first in the destructor, the app's teardown rides its own connection out.
struct pin_rig {
    static constexpr const char* k_socket = "lumen-test-panel-bell-tray-pin";

    static lx::compositor::config pin_config() {
        lx::compositor::config cfg{};
        cfg.socket_name = k_socket;
        cfg.target_fps = 30.0;
        cfg.virtual_outputs = "1280x720";
        return cfg;
    }

    lx::compositor::config cfg{pin_config()};
    lx::compositor::compositor comp{cfg};
    std::atomic<bool> pump{true};
    std::thread pump_thread;
    lx::panel::panel_app app;

    pin_rig() {
        LUMEN_CHECK(comp.start().ok());
        pump_thread = std::thread([&] {
            lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
            const int loop_fd = comp.wayland().event_fd();
            unsigned long long frame = 0;
            double last_tick = 0.0;
            const auto now_ms = [] {
                return std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            };
            while (pump.load(std::memory_order_acquire)) {
                (void)comp.wayland().dispatch(0);
                comp.wayland().flush();
                pollfd pf{loop_fd, POLLIN, 0};
                (void)poll(&pf, 1, 2);
                const double now = now_ms();
                if (now - last_tick < 16.6)
                    continue;
                last_tick = now;
                lx::scheduler::frame_tick t{};
                t.timestamp_ns =
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               std::chrono::steady_clock::now().time_since_epoch())
                                               .count());
                t.delta_seconds = 1.0 / 60.0;
                t.frame_index = static_cast<unsigned>(++frame);
                comp.tick_ui(t);
                comp.wayland().flush();
                (void)comp.render_and_wait();
                comp.run_posted_ui_tasks();
                comp.wayland().flush();
            }
        });
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        // The virtual output's wl_output global materializes shortly after start (the
        // session probe's async scan adds the head, the wire layer's sync_globals follows)
        // — and the compositor advertises globals per client at registry bind, so a
        // client that connects earlier never sees the output. Give it the time before the
        // panel connects.
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        // The render node pins the client tier (the headless compositor names no main
        // device — test_ui_host's shape); 0 leaves the automatic choice.
        std::uint64_t device = 0;
        if (const int node = lumen_test::open_render_node(); node >= 0) {
            struct stat st{};
            if (::fstat(node, &st) == 0)
                device = static_cast<std::uint64_t>(st.st_rdev);
            ::close(node);
        }
        LUMEN_CHECK(lx::panel::tray_seam::start(app, k_socket, device));
        lx::panel::tray_seam::strips(app);
    }

    ~pin_rig() {
        pump.store(false, std::memory_order_release);
        if (pump_thread.joinable())
            pump_thread.join();
    }
};

/// The world's side: the driver, the item and its dbusmenu object on one socketpair end;
/// the app's tray service joins the bus through the seam. `step()` interleaves the ends
/// (drain the world, process the bus, drain the app's tray) — every panel-side path here
/// is asynchronous, so one thread drives both.
struct tray_rig {
    sd_bus* server = nullptr;
    sd_bus* client = nullptr;
    sd_bus_slot* driver_slot = nullptr;
    sd_bus_slot* item_slot = nullptr;
    sd_bus_slot* menu_slot = nullptr;
    lx::shell::user_bus bus{};

    tray_rig() {
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
            throw lumen_test::assertion_error("socketpair");
        sd_id128_t id{};
        (void)sd_id128_randomize(&id);
        sd_bus_new(&server);
        sd_bus_set_fd(server, fds[0], fds[0]);
        sd_bus_set_server(server, 1, id);
        sd_bus_start(server);
        sd_bus_new(&client);
        sd_bus_set_fd(client, fds[1], fds[1]);
        // A bus client: its name requests and match installs go to the driver.
        LUMEN_CHECK(sd_bus_set_bus_client(client, 1) >= 0);
        sd_bus_start(client);
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &driver_slot, "/org/freedesktop/DBus",
                                             "org.freedesktop.DBus", k_pin_driver_vtable,
                                             nullptr) >= 0);
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &item_slot, "/StatusNotifierItem",
                                             "org.kde.StatusNotifierItem", k_pin_item_vtable,
                                             nullptr) >= 0);
        LUMEN_CHECK(sd_bus_add_object_vtable(server, &menu_slot, "/MenuBar",
                                             "com.canonical.dbusmenu", k_pin_menu_vtable,
                                             nullptr) >= 0);
        bus.adopt(client);
    }

    ~tray_rig() {
        sd_bus_slot_unref(menu_slot);
        sd_bus_slot_unref(item_slot);
        sd_bus_slot_unref(driver_slot);
        sd_bus_flush_close_unref(client);
        sd_bus_flush_close_unref(server);
    }

    /// The item registers at the app's watcher (the wire's §5.1 entry).
    bool register_item(const char* service) {
        return sd_bus_call_method_async(server, nullptr, "org.kde.StatusNotifierWatcher",
                                        "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
                                        "RegisterStatusNotifierItem", nullptr, nullptr, "s",
                                        service) >= 0;
    }

    /// One interleaved round: drain the world, process the bus, drain the app's tray.
    void step(lx::panel::panel_app& app) {
        for (int i = 0; i < 64; ++i)
            if (sd_bus_process(server, nullptr) <= 0)
                break;
        bus.process();
        lx::panel::tray_seam::tray_after_dispatch(app);
    }

    /// Steps until `pred` holds or the round budget passes (false: a hang would spin
    /// forever, so every wait is bounded).
    template <typename F>
    bool settle(lx::panel::panel_app& app, F&& pred, int rounds = 4000) {
        for (int i = 0; i < rounds; ++i) {
            if (pred())
                return true;
            step(app);
        }
        return pred();
    }
};

} // namespace

LUMEN_TEST(tray_menu_guard_and_tooltip_hover_out) {
    // Both §5.1 pins against one rig — the wire layer's output globals are process
    // statics, so a second in-process compositor never advertises its output and the
    // pins share the first one's app.
    //
    // The menu's guard (a6ac981): a tray menu fetch left in flight may not answer under
    // the history menu. The reply refuses while any menu is open — menu_.open's
    // close-over-open ran the replaced menu's on_closed with menu_key_ already swapped:
    // the history wiring clobbered (menu_strip_ dropped, the strip's keyboard flip
    // uncounted), the tray menu half-wired (its rows falling into the history handler),
    // and its close never sending the dbusmenu "closed" — the service's set_menu_shown
    // stranded at 1.
    tray_rig w;
    pin_rig h;
    LUMEN_CHECK(lx::panel::tray_seam::tray_attach(h.app, w.bus));
    lx::panel::tray_seam::hold_session_bus_closed(h.app);
    LUMEN_CHECK(w.settle(h.app, [&] { return lx::panel::tray_seam::tray_watcher_owned(h.app); }));
    LUMEN_CHECK(w.register_item("org.kde.StatusNotifierItem-7-1"));
    LUMEN_CHECK(w.settle(h.app, [&] { return lx::panel::tray_seam::tray_item_ready(h.app); }));
    const unsigned key = lx::panel::tray_seam::tray_item_key(h.app);
    LUMEN_CHECK(key != 0);
    auto* rec = lx::panel::tray_seam::output(h.app, 0);
    LUMEN_CHECK(rec != nullptr);
    // The strip mapped (a popup's parent exists).
    LUMEN_CHECK(lx::panel::tray_seam::settle(
        h.app, [&] { return lx::panel::tray_seam::strip_drawn(h.app, 0); }, 8000));

    // The bell's history menu opens (the link carries no rows here: the empty menu).
    const lx::rect2i cell{900, 0, 32, 32};
    lx::panel::tray_seam::open_history(h.app, *rec, cell, 77u);
    LUMEN_CHECK(lx::panel::tray_seam::menu_open(h.app));
    LUMEN_CHECK(lx::panel::tray_seam::menu_key(h.app) == 0);
    LUMEN_CHECK(lx::panel::tray_seam::menu_strip_is(h.app, *rec));
    g_menu_events.clear();

    // The fetch left in flight answers: the click it answers is staged (key, strip, cell,
    // serial) and the reply's items arrive.
    lx::panel::tray_seam::stage_menu(h.app, key, *rec, cell, 91u);
    std::vector<lx::shell::menu_entry> items(2);
    items[0].label = "_Open";
    items[0].id = 1;
    items[1].label = "_Quit";
    items[1].id = 2;
    lx::panel::tray_seam::open_tray_menu(h.app, key, std::move(items));

    // The guard held: the history menu's wiring is intact and the tray menu did not
    // open — after the flush and a pump of both ends, no dbusmenu Event of any kind
    // crossed to the item (an "opened" would mean the tray menu came up; a "closed"
    // would mean the replaced menu's on_closed ran with the swapped key).
    LUMEN_CHECK(lx::panel::tray_seam::menu_open(h.app));
    LUMEN_CHECK(lx::panel::tray_seam::menu_key(h.app) == 0);
    LUMEN_CHECK(lx::panel::tray_seam::menu_strip_is(h.app, *rec));
    LUMEN_CHECK(sd_bus_flush(w.client) >= 0);
    for (int i = 0; i < 16; ++i)
        w.step(h.app);
    LUMEN_CHECK(g_menu_events.empty());

    // The menu closed the way a second bell click closes it, so the hover-out's state is
    // the production one.
    lx::panel::tray_seam::close_menu(h.app);
    LUMEN_CHECK(!lx::panel::tray_seam::menu_open(h.app));

    // The tooltip's hover-out (c6ce8ee): tray_hovered ends the shown tooltip at once —
    // key 0 (the pointer left the tray) unmaps the popup, which previously stayed mapped
    // until a click, the item's removal or teardown. The popup itself is the observable:
    // the hover-out's own assignments reset the key and the strip either way, so only
    // close_tooltip's popup close separates the fix from its absence.
    const lx::rect2i tip_cell{940, 0, 32, 32};
    lx::panel::tray_seam::hover(h.app, key, *rec, tip_cell);
    LUMEN_CHECK(lx::panel::tray_seam::tooltip_key(h.app) == key);
    // The timer's work maps the popup (the rig's item carries ToolTip "Tip").
    lx::panel::tray_seam::show_tooltip(h.app);
    LUMEN_CHECK(lx::panel::tray_seam::tooltip_open(h.app));

    // The pointer leaves the tray: the popup unmaps at once.
    lx::panel::tray_seam::hover(h.app, 0, *rec, {});
    LUMEN_CHECK(!lx::panel::tray_seam::tooltip_open(h.app));
    LUMEN_CHECK(lx::panel::tray_seam::tooltip_key(h.app) == 0);

    // A new hover still shows (the close did not break the next tooltip).
    lx::panel::tray_seam::hover(h.app, key, *rec, tip_cell);
    lx::panel::tray_seam::show_tooltip(h.app);
    LUMEN_CHECK(lx::panel::tray_seam::tooltip_open(h.app));
}

LUMEN_TEST(bell_invoke_token_expiry_drains_without_a_token) {
    // The expiry drain (after_tick's expire_invokes): a token that never completed
    // within its bound goes on without one — Invoke with "" and the slot's own id/key —
    // and every slot frees. Real tokens: the in-process compositor advertises
    // xdg_activation_v1 (binds at announce) and wl_seat, so the connected app mints
    // four (finish destroys the proxy — nothing stuffed here); their commits sit in the
    // never-flushed outqueue, so no done event races the drain.
    lx::compositor::config cfg{};
    cfg.socket_name = "lumen-test-panel-bell-invoke";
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
    // A failed CHECK unwinds past the app (its teardown runs on the still-pumped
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
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::panel_app app;
    // The connected client binds xdg_activation_v1 (announced) and wl_seat — the
    // production state the mint needs (the startup pin's drive; run()'s own member).
    LUMEN_CHECK(lx::panel::globals::connect(app, cfg.socket_name, true));
    LUMEN_CHECK(
        p.served([&] { return lx::panel::invoke_seam::link(app).attach(p.client, make_sink(s)); }));
    for (unsigned i = 0; i < 4; ++i)
        p.served([&] {
            lx::panel::invoke_seam::request(app, 20u + i, i % 2 ? "secondary" : "default");
        });
    LUMEN_CHECK(lx::panel::invoke_seam::waiting(app) == 4);
    // A waiting (unexpired) token sends nothing and costs no wake — the tick gate's
    // invokes_pending discipline.
    LUMEN_CHECK(h.invokes == 0);
    LUMEN_CHECK(!lx::panel::invoke_seam::gate_pending(app));
    // The deadlines pass: the drain invokes all four without a token and frees the
    // table (the slots drain oldest first, the host's last record the newest slot).
    lx::panel::invoke_seam::expire_all(app);
    LUMEN_CHECK(lx::panel::invoke_seam::gate_pending(app));
    p.served([&] { lx::panel::invoke_seam::drain_expired(app); });
    LUMEN_CHECK(h.invokes == 4 && h.invoke_id == 23);
    LUMEN_CHECK(h.invoke_token[0] == '\0');
    LUMEN_CHECK(lx::panel::invoke_seam::waiting(app) == 0);
    LUMEN_CHECK(!lx::panel::invoke_seam::gate_pending(app));
}

LUMEN_TEST(calendar_settings_launch_reaches_the_shell_over_the_link) {
    // The calendar's Settings button (ADR-013): the handler open_calendar hands the
    // popup forwards the click's serial as io.lumen.Shell's LaunchSettings — the launch
    // the shell's (its launcher, its launch-failure notice). Driven headless: the
    // production handler against the real server partition over the socketpair.
    peer p;
    host_log h;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(h)));
    sink_log s;
    lx::panel::panel_app app;
    LUMEN_CHECK(p.served(
        [&] { return lx::panel::settings_seam::link(app).attach(p.client, make_sink(s)); }));
    constexpr unsigned k_serial = 4242u;
    p.served([&] { lx::panel::settings_seam::fire(app, k_serial); });
    LUMEN_CHECK(h.launch_serials == 1 && h.launch_serial == k_serial);
    // The no-shell path reports through the handler's log and answers nothing on the
    // wire: the link detached, the next click re-discovers.
    lx::panel::settings_seam::link(app).detach();
    p.served([&] { lx::panel::settings_seam::fire(app, 7u); });
    LUMEN_CHECK(h.launch_serials == 1);
}

#endif // LUMEN_HAS_LOGIND

// ── the history menu's build over the §5.2 state (no bus; the pure builder) ──

LUMEN_TEST(history_menu_builds_and_caps_the_rows) {
    // Empty: the two switches, a separator, the "No notifications" header — and nothing
    // else. "Clear all" is disabled while there is nothing to clear.
    lx::panel::history_menu_actions actions;
    const lx::shell::shell_notify_state none{};
    auto items = lx::panel::build_history_menu(none, nullptr, 0, actions);
    LUMEN_CHECK(items.size() == 4);
    LUMEN_CHECK(items[0].label == std::string_view{"_Do not disturb"} &&
                items[0].id == lx::panel::k_menu_id_dnd &&
                items[0].toggle_kind == lx::shell::menu_entry::toggle::check);
    LUMEN_CHECK(items[1].label == std::string_view{"_Clear all"} &&
                items[1].id == lx::panel::k_menu_id_clear && !items[1].enabled);
    LUMEN_CHECK(items[2].separator);
    LUMEN_CHECK(items[3].label == std::string_view{"No notifications"} && items[3].header);
    LUMEN_CHECK(actions.count() == 0);

    // The dnd check reads the wire's effective bit.
    const lx::shell::shell_notify_state quiet{.owned = true, .dnd = true, .unread = 0};
    items = lx::panel::build_history_menu(quiet, nullptr, 0, actions);
    LUMEN_CHECK(items[0].toggled);

    // Forty rows arrive (newest first, the wire's order): the menu caps at §3.5's fixed
    // 24, the newest leading — the oldest sixteen are the overflow the cap drops. The
    // header is gone; "Clear all" is enabled.
    lx::shell::shell_notify_entry rows[40];
    for (unsigned i = 0; i < 40; ++i) {
        lx::shell::shell_notify_entry e{};
        e.id = 40u - i;
        e.at = 1'700'000'000 + static_cast<long long>(40 - i);
        *std::format_to_n(e.application, sizeof(e.application) - 1, "{}",
                          i == 0 ? "Newest App" : "App")
             .out = '\0';
        *std::format_to_n(e.summary, sizeof(e.summary) - 1, "{}", i == 0 ? "the newest" : "row")
             .out = '\0';
        rows[i] = e;
    }
    const lx::shell::shell_notify_state live{.owned = true, .dnd = false, .unread = 40};
    items = lx::panel::build_history_menu(live, rows, 40, actions);
    LUMEN_CHECK(items.size() == 3 + lx::panel::k_history_menu_rows);
    LUMEN_CHECK(items[1].enabled);
    // Newest first; the last row kept is the 24th of the forty.
    LUMEN_CHECK(actions.get(items[3].id)->note_id == 40);
    LUMEN_CHECK(actions.get(items[items.size() - 1].id)->note_id ==
                40 - (lx::panel::k_history_menu_rows - 1));
    // The stamps: "HH:MM" (the local zone's values are the host's, the shape is ours).
    for (unsigned i = 3; i < items.size(); ++i)
        LUMEN_CHECK(hhmm(items[i].label));
    // "App: row" — the application names the summary; the newest's whole tail matches.
    LUMEN_CHECK(items[3].label.ends_with("Newest App: the newest"));
    // A row without actions removes itself on a click (Forget): the ids index the
    // action table, every row's action a remove.
    for (unsigned i = 3; i < items.size(); ++i) {
        const lx::panel::history_menu_action* act = actions.get(items[i].id);
        LUMEN_CHECK(act && !act->open);
    }
    LUMEN_CHECK(actions.count() == lx::panel::k_history_menu_rows);
}

LUMEN_TEST(history_menu_submenu_of_an_invokable_row) {
    // A row with an invokable action gets the "Open"/"Remove" submenu: the parent row is
    // never activated (the reserved id), Open invokes the entry's "default" key and
    // Remove forgets it — the action table carries which is which.
    lx::shell::shell_notify_entry rows[2]{
        {.id = 12,
         .at = 1'700'000'002,
         .application = "B",
         .summary = "with actions",
         .has_actions = true},
        {.id = 11, .at = 1'700'000'001, .application = "A", .summary = "without"},
    };
    const lx::shell::shell_notify_state live{.owned = true, .dnd = false, .unread = 2};
    lx::panel::history_menu_actions actions;
    auto items = lx::panel::build_history_menu(live, rows, 2, actions);
    LUMEN_CHECK(items.size() == 5); // dnd, clear, sep, the submenu's row, the plain row
    const lx::shell::menu_entry& parent = items[3];
    LUMEN_CHECK(parent.submenu && parent.id == lx::panel::k_menu_id_submenu);
    LUMEN_CHECK(parent.children.size() == 2);
    LUMEN_CHECK(parent.children[0].label == std::string_view{"Open"});
    LUMEN_CHECK(parent.children[1].label == std::string_view{"Remove"});
    const lx::panel::history_menu_action* open = actions.get(parent.children[0].id);
    const lx::panel::history_menu_action* remove = actions.get(parent.children[1].id);
    LUMEN_CHECK(open && open->open && open->note_id == 12);
    LUMEN_CHECK(remove && !remove->open && remove->note_id == 12);
    // The plain row after it: its own remove, its own entry.
    const lx::panel::history_menu_action* plain = actions.get(items[4].id);
    LUMEN_CHECK(plain && !plain->open && plain->note_id == 11);
    LUMEN_CHECK(actions.count() == 3);
    // The reserved ids name no action; neither does anything past the table.
    LUMEN_CHECK(actions.get(lx::panel::k_menu_id_dnd) == nullptr &&
                actions.get(lx::panel::k_menu_id_clear) == nullptr &&
                actions.get(lx::panel::k_menu_id_submenu) == nullptr && actions.get(99) == nullptr);
    // The table's reset is the fresh menu's: same builder object, next open, no rows.
    actions.reset();
    LUMEN_CHECK(actions.count() == 0 && actions.get(0) == nullptr);
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
