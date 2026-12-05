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

#ifdef LUMEN_HAS_LOGIND
#include <sys/socket.h>

#include <systemd/sd-bus.h>
#endif

import std;
import lx.foundation;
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

/// What the interface told the shell, recorded (the §5.3 stub beside the bell's rows).
struct host_log {
    unsigned toggles = 0;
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

#endif // LUMEN_HAS_LOGIND

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
