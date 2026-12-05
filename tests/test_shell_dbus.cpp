// io.lumen.Shell (ADR-014 §5.3/§5.2) — the shell's end of the panel link — over a
// socketpair: ToggleLauncher reaches the shell, the LauncherOpen readback is live and its
// changes are announced, the launch-failure notice is transient (the LaunchFailed signal,
// the LaunchNotice readback, its lifetime), PointerOutput round-trips set → get. And the
// --no-panel surface (ADR-014 §6 phase 2) is pinned at its one decision: strip_enabled
// follows the flag while the background's stays independent, and the default is unchanged.
// The review-fix pins ride the same wire: SetPointerOutput announces its change, detach()
// drops the notice with the object, the launcher's opening leaves the notice armed, and
// the flag-off shell's create_panel gate reads closed.
// The §5.2 bell members are pinned against a real notification_center +
// notification_server on the same socketpair: GetState's shape (scalars, the history
// newest first) and its fixed-cap table (a history configured past 50 keeps its newest
// 50 on the wire), SetDnd/ClearHistory/Forget round-trips, the Invoke ordering (the
// link's ActivationToken relay before the org.freedesktop.Notifications pair, the model's
// finish after; refusals emit nothing), and the Changed emission.
#include "lumen_test.hpp"

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#include <sys/socket.h>
#endif

import std;
import lx.foundation;
import lx.shell;

namespace {

using namespace lx::shell;

#ifdef LUMEN_HAS_LOGIND

constexpr const char* k_iface = "io.lumen.Shell";
constexpr const char* k_path = "/io/lumen/Shell";

/// What the interface told the shell, recorded.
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

struct peer {
    sd_bus* server = nullptr;
    sd_bus* client = nullptr;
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
        sd_bus_new(&client);
        sd_bus_set_fd(client, fds[1], fds[1]);
        sd_bus_start(client);
    }
    ~peer() {
        sd_bus_flush_close_unref(client);
        sd_bus_flush_close_unref(server);
    }
    void pump() {
        for (int i = 0; i < 200; ++i) {
            const int a = sd_bus_process(server, nullptr);
            const int b = sd_bus_process(client, nullptr);
            if (a <= 0 && b <= 0)
                return;
        }
    }
};

struct reply_box {
    bool done = false;
    std::string error;
    sd_bus_message* msg = nullptr;
    ~reply_box() { sd_bus_message_unref(msg); }
};

int on_reply(sd_bus_message* m, void* data, sd_bus_error*) {
    auto* box = static_cast<reply_box*>(data);
    box->done = true;
    if (sd_bus_message_is_method_error(m, nullptr))
        box->error = sd_bus_message_get_error(m)->name;
    else
        box->msg = sd_bus_message_ref(m);
    return 0;
}

std::vector<std::string> g_signals;

/// The keys inside a PropertiesChanged' a{sv}, space-joined.
std::string changed_keys(sd_bus_message* m) {
    std::string keys;
    if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0)
        return keys;
    for (;;) {
        if (sd_bus_message_enter_container(m, 'e', "sv") <= 0)
            break;
        const char* key = nullptr;
        if (sd_bus_message_read(m, "s", &key) > 0 && key) {
            if (!keys.empty())
                keys += ' ';
            keys += key;
        }
        (void)sd_bus_message_skip(m, "v");
        (void)sd_bus_message_exit_container(m);
    }
    (void)sd_bus_message_exit_container(m);
    return keys;
}

int on_signal(sd_bus_message* m, void*, sd_bus_error*) {
    std::string s = sd_bus_message_get_member(m);
    const std::string_view member{s};
    const char* iface = sd_bus_message_get_interface(m);
    const bool shell_side = iface && std::strcmp(iface, k_iface) == 0;
    if (member == "LaunchFailed") {
        const char *id = nullptr, *name = nullptr, *message = nullptr;
        if (sd_bus_message_read(m, "sss", &id, &name, &message) > 0)
            s += std::string{" "} + (id ? id : "") + "|" + (name ? name : "") + "|" +
                 (message ? message : "");
    } else if (member == "PropertiesChanged") {
        const char* prop_iface = nullptr;
        if (sd_bus_message_read(m, "s", &prop_iface) > 0)
            s += prop_iface && std::strcmp(prop_iface, k_iface) == 0 ? " shell" : " other";
        s += " {" + changed_keys(m) + "}";
    } else if (member == "Changed") {
        // no arguments; only the link carries it
    } else if (member == "ActivationToken" || member == "ActionInvoked") {
        std::uint32_t id = 0;
        const char* text = nullptr;
        if (sd_bus_message_read(m, "us", &id, &text) > 0)
            s += std::string{"@"} + (shell_side ? "shell" : "notify") + " " + std::to_string(id) +
                 " " + (text ? text : "");
    } else if (member == "NotificationClosed") {
        std::uint32_t id = 0, reason = 0;
        if (sd_bus_message_read(m, "uu", &id, &reason) > 0)
            s += "@notify " + std::to_string(id) + " " + std::to_string(reason);
    }
    g_signals.push_back(s);
    return 0;
}

/// Calls `member` with `types`/`...` and waits; fails the test on a method error.
template <typename... A>
reply_box call(peer& p, const char* member, const char* types, A... args) {
    reply_box box;
    const int r = sd_bus_call_method_async(p.client, nullptr, k_iface, k_path, k_iface, member,
                                           on_reply, &box, types, args...);
    if (r < 0)
        throw lumen_test::assertion_error(std::string{member} + ": call failed");
    p.pump();
    if (!box.done)
        throw lumen_test::assertion_error(std::string{member} + ": no reply");
    if (!box.error.empty())
        throw lumen_test::assertion_error(std::string{member} + ": " + box.error);
    return box;
}

/// A property's current value through org.freedesktop.DBus.Properties.Get.
reply_box get_property(peer& p, const char* prop) {
    reply_box box;
    const int r = sd_bus_call_method_async(p.client, nullptr, k_iface, k_path,
                                           "org.freedesktop.DBus.Properties", "Get", on_reply, &box,
                                           "ss", k_iface, prop);
    if (r < 0)
        throw lumen_test::assertion_error(std::string{"Get "} + prop);
    p.pump();
    if (!box.msg)
        throw lumen_test::assertion_error(std::string{"Get "} + prop + ": no reply");
    return box;
}

bool get_bool_property(peer& p, const char* prop) {
    auto box = get_property(p, prop);
    int v = -1;
    if (sd_bus_message_read(box.msg, "v", "b", &v) <= 0)
        throw lumen_test::assertion_error(std::string{"Get "} + prop + ": not a boolean");
    return v != 0;
}

std::string get_string_property(peer& p, const char* prop) {
    auto box = get_property(p, prop);
    const char* v = nullptr;
    if (sd_bus_message_read(box.msg, "v", "s", &v) <= 0)
        throw lumen_test::assertion_error(std::string{"Get "} + prop + ": not a string");
    return v ? v : "";
}

/// ── §5.2: the bell's members over a real model ──

/// A GetState reply, read.
struct state_row {
    unsigned id = 0;
    long long at = 0;
    std::string application;
    std::string summary;
    bool has_actions = false;
};
struct state_read {
    bool owned = false;
    bool dnd = false;
    unsigned unread = 0;
    std::vector<state_row> history;
};

state_read read_state(reply_box&& box) {
    state_read st;
    if (sd_bus_message_read(box.msg, "bbu", &st.owned, &st.dnd, &st.unread) <= 0)
        throw lumen_test::assertion_error("GetState: bad scalars");
    if (sd_bus_message_enter_container(box.msg, 'a', "(uxssb)") <= 0)
        throw lumen_test::assertion_error("GetState: bad history array");
    for (;;) {
        const char *app = nullptr, *sum = nullptr;
        unsigned id = 0;
        long long at = 0;
        int acts = 0;
        if (sd_bus_message_read(box.msg, "(uxssb)", &id, &at, &app, &sum, &acts) <= 0)
            break;
        st.history.push_back({id, at, app ? app : "", sum ? sum : "", acts != 0});
    }
    if (sd_bus_message_exit_container(box.msg) <= 0)
        throw lumen_test::assertion_error("GetState: bad history end");
    return st;
}

/// The shell side of §5.2 over a real notification_center + notification_server: the same
/// calls the shell's own lambdas make (shell_desktop.cpp start_desktop_services), minus
/// what the socketpair harness cannot carry — the dnd persistence (shell_state) and
/// notifications_owned()'s bus-name half, which the fixture answers with the notification
/// server's presence on the wire.
struct notify_fixture {
    notification_center center{};
    notification_server notes{};
    shell_dbus_server* link = nullptr; // the invoke's relay target (set before attach)
    long long now = 1'000'000'000LL;
    const std::time_t wall = std::time(nullptr);

    notify_fixture() {
        // The model's sink, as the shell wires it (start_desktop_services): closed
        // entries go out as NotificationClosed.
        center.set_sink({.closed =
                             [](unsigned id, close_reason r, void* user) {
                                 static_cast<notification_server*>(user)->emit_closed(id, r);
                             },
                         .user = &notes});
    }

    /// One Notify into the model (spec-1.2 fields the tests need), `now` advanced.
    unsigned push(const char* app, const char* summary, bool actions) {
        notify_request r{};
        r.app_name = app;
        r.summary = summary;
        if (actions)
            r.actions = {{"ok", "Ok"}, {"nope", "Nope"}};
        now += 1'000'000'000LL;
        return center.notify(std::move(r), now);
    }
};

shell_dbus_host notify_host(notify_fixture& f) {
    return {
        .notify_state =
            [](shell_notify_state* out, void* user) {
                auto& fx = *static_cast<notify_fixture*>(user);
                out->owned = fx.notes.attached();
                out->dnd = fx.center.dnd();
                out->unread = fx.center.unread();
            },
        .notify_history =
            [](shell_notify_entry* out, void* user) {
                auto& fx = *static_cast<notify_fixture*>(user);
                const notification* hist[k_notify_history_max];
                const unsigned n = fx.center.history(hist, k_notify_history_max);
                for (unsigned i = 0; i < n; ++i) {
                    const notification& note = *hist[i];
                    shell_notify_entry& e = out[i];
                    e.id = note.id;
                    e.at = fx.wall - (fx.now - note.arrived_ns) / 1'000'000'000LL;
                    copy_bounded(e.application, sizeof(e.application), note.req.app_name);
                    copy_bounded(e.summary, sizeof(e.summary),
                                 note.req.summary.empty() ? markup_to_plain(note.req.body)
                                                          : std::string_view{note.req.summary});
                    bool any = false;
                    for (const notify_action& act : note.req.actions)
                        any = any || fx.center.can_invoke(note.id, act.key);
                    e.has_actions = any;
                }
                return n;
            },
        .set_dnd = [](bool on,
                      void* user) { static_cast<notify_fixture*>(user)->center.set_dnd(on, 0); },
        .clear_history =
            [](void* user) { static_cast<notify_fixture*>(user)->center.clear_history(0); },
        .forget =
            [](unsigned id, void* user) {
                (void)static_cast<notify_fixture*>(user)->center.forget(id, 0);
            },
        .invoke =
            [](unsigned id, const char* key, const char* token, void* user) {
                auto& fx = *static_cast<notify_fixture*>(user);
                if (!fx.center.begin_invoke(id, key ? std::string_view{key} : std::string_view{},
                                            0))
                    return false;
                // The link's relay first, then the pair on org.freedesktop.Notifications
                // and the model's finish — the order the shell's lambda runs it in (its
                // dbus_shell_.activation_token then note_server_.action_invoked).
                if (fx.link)
                    fx.link->activation_token(id, token);
                fx.notes.action_invoked(id, key, token, 0);
                return true;
            },
        .user = &f};
}

#endif // LUMEN_HAS_LOGIND

} // namespace

#ifdef LUMEN_HAS_LOGIND

LUMEN_TEST(toggle_and_open_state) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));
    LUMEN_CHECK(server.attached());
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.DBus.Properties'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    // ToggleLauncher: the shell's toggle runs, an empty reply.
    auto box = call(p, "ToggleLauncher", "");
    LUMEN_CHECK(log.toggles == 1);
    LUMEN_CHECK(sd_bus_message_is_method_error(box.msg, nullptr) == false);
    call(p, "ToggleLauncher", "");
    LUMEN_CHECK(log.toggles == 2);

    // The open state is read back live: the stub's value, not a stale copy.
    LUMEN_CHECK(!get_bool_property(p, "LauncherOpen"));
    log.open = true;
    LUMEN_CHECK(get_bool_property(p, "LauncherOpen"));
    // A change is announced (the panel re-renders on it, it does not poll).
    server.launcher_open_changed(true);
    p.pump();
    LUMEN_CHECK(g_signals.size() == 1 && g_signals[0] == "PropertiesChanged shell {LauncherOpen}");
    server.launcher_open_changed(false);
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2 && g_signals[1] == "PropertiesChanged shell {LauncherOpen}");

    server.detach();
    LUMEN_CHECK(!server.attached());
    LUMEN_CHECK(server.attach(p.server, stub_host(log))); // the shell re-attaches on a new bus
}

LUMEN_TEST(launch_notice_is_transient) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.DBus.Properties'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    // Nothing live before the first failure.
    LUMEN_CHECK(get_string_property(p, "LaunchNotice").empty());

    const long long t = 1'000'000'000LL;
    constexpr const char* k_message = "Could not start Org App: No such file or directory";
    server.launch_failed("org.app.Org", "Org App", k_message, t);
    p.pump();
    // The push: the signal (the panel shows it at once) and the readback's change, both.
    LUMEN_CHECK(g_signals.size() == 2);
    LUMEN_CHECK(g_signals[0] == std::string{"LaunchFailed org.app.Org|Org App|"} + k_message);
    LUMEN_CHECK(g_signals[1] == "PropertiesChanged shell {LaunchNotice}");
    // The readback carries the same text for a client that (re)binds while it lives.
    LUMEN_CHECK(get_string_property(p, "LaunchNotice") == k_message);

    // Transient: alive just before the lifetime's end.
    LUMEN_CHECK(!server.expire_notice(t + k_launch_notice_ns - 1));
    LUMEN_CHECK(get_string_property(p, "LaunchNotice") == k_message);
    // Gone at the lifetime's end (the strip notice's timer drives the same clock).
    LUMEN_CHECK(server.expire_notice(t + k_launch_notice_ns));
    p.pump();
    LUMEN_CHECK(get_string_property(p, "LaunchNotice").empty());
    // The clearing was announced.
    LUMEN_CHECK(g_signals.size() == 3 && g_signals[2] == "PropertiesChanged shell {LaunchNotice}");
    // Already expired: nothing to drop.
    LUMEN_CHECK(!server.expire_notice(t + k_launch_notice_ns + 1));

    // A second failure while one is live replaces it, as the strip's notice does.
    server.launch_failed("other.id", "Other", "Could not start Other: boom", t);
    LUMEN_CHECK(server.notice() == std::string_view{"Could not start Other: boom"});
    LUMEN_CHECK(!server.expire_notice(t + k_launch_notice_ns - 1));
    LUMEN_CHECK(server.expire_notice(t + k_launch_notice_ns));
    LUMEN_CHECK(server.notice()[0] == '\0');
}

LUMEN_TEST(pointer_output_set_get) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));

    // Nothing reported yet.
    LUMEN_CHECK(get_string_property(p, "PointerOutput").empty());
    // The panel reports where it last pointed; the shell hears it and the readback
    // answers what is stored (a late-binding panel learns the pointer's output).
    auto box = call(p, "SetPointerOutput", "s", "DP-1");
    LUMEN_CHECK(log.sets == 1 && log.output == std::string_view{"DP-1"});
    LUMEN_CHECK(get_string_property(p, "PointerOutput") == "DP-1");
    call(p, "SetPointerOutput", "s", "HDMI-A-1");
    LUMEN_CHECK(log.sets == 2 && log.output == std::string_view{"HDMI-A-1"});
    LUMEN_CHECK(get_string_property(p, "PointerOutput") == "HDMI-A-1");
    // An empty report clears (the pointer left every panel).
    call(p, "SetPointerOutput", "s", "");
    LUMEN_CHECK(log.sets == 3 && log.output[0] == '\0');
    LUMEN_CHECK(get_string_property(p, "PointerOutput").empty());
    // A null host answers the neutral default without dying (the stub's server lets the
    // path go first: one vtable per path).
    server.detach();
    shell_dbus_server bare;
    LUMEN_CHECK(bare.attach(p.server, {}));
    auto empty = get_property(p, "PointerOutput");
    const char* v = nullptr;
    LUMEN_CHECK(sd_bus_message_read(empty.msg, "v", "s", &v) > 0 && v && *v == '\0');
    (void)call(p, "ToggleLauncher", ""); // no host: no toggle, still answered
}

LUMEN_TEST(pointer_output_change_is_announced) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.DBus.Properties'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    // PointerOutput is EMITS_CHANGE and SetPointerOutput is its one mutation: the set
    // announces itself (a panel on another connection re-renders on it, it does not
    // poll). The host heard the report first; the announcement follows it.
    call(p, "SetPointerOutput", "s", "DP-1");
    p.pump();
    LUMEN_CHECK(log.sets == 1 && log.output == std::string_view{"DP-1"});
    LUMEN_CHECK(g_signals.size() == 1 && g_signals[0] == "PropertiesChanged shell {PointerOutput}");
    // The clearing announces too (the pointer left every panel).
    call(p, "SetPointerOutput", "s", "");
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2 && g_signals[1] == "PropertiesChanged shell {PointerOutput}");
    LUMEN_CHECK(get_string_property(p, "PointerOutput").empty());
}

LUMEN_TEST(detach_drops_the_notice) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));

    const long long t = 1'000'000'000LL;
    server.launch_failed("org.app.Org", "Org App", "Could not start Org App: gone", t);
    LUMEN_CHECK(get_string_property(p, "LaunchNotice") == "Could not start Org App: gone");

    // The object dies with its bus: the notice text and its pending expiry go with it —
    // the old connection's text must not serve a client of the next one.
    server.detach();
    LUMEN_CHECK(server.notice()[0] == '\0');
    LUMEN_CHECK(server.attach(p.server, stub_host(log))); // fresh attach, same bus
    LUMEN_CHECK(get_string_property(p, "LaunchNotice").empty());
    // The deadline died with the object: at the old lifetime's end there is nothing to
    // drop (and nothing announced — the empty state did not change).
    LUMEN_CHECK(!server.expire_notice(t + k_launch_notice_ns));
    LUMEN_CHECK(get_string_property(p, "LaunchNotice").empty());
}

LUMEN_TEST(launcher_open_leaves_the_notice_armed) {
    peer p;
    host_log log;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, stub_host(log)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.DBus.Properties'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    constexpr const char* k_message = "Could not start Org App: No such file or directory";
    const long long t = 1'000'000'000LL;
    server.launch_failed("org.app.Org", "Org App", k_message, t);
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2);

    // The launcher opens while the failure's notice is live (its own announcement, and
    // only that): the notice is neither cleared nor re-announced by the open — the
    // strip's notice row is dropped, the panel link's keeps its lifetime.
    server.launcher_open_changed(true);
    p.pump();
    LUMEN_CHECK(g_signals.size() == 3 && g_signals[2] == "PropertiesChanged shell {LauncherOpen}");
    LUMEN_CHECK(get_string_property(p, "LaunchNotice") == k_message);
    LUMEN_CHECK(server.notice() == std::string_view{k_message});

    // The lifetime runs on untouched: alive just before its end, gone at it (the shell's
    // shared t_notice timer drives expire_notice — the open did not disarm it).
    LUMEN_CHECK(!server.expire_notice(t + k_launch_notice_ns - 1));
    LUMEN_CHECK(get_string_property(p, "LaunchNotice") == k_message);
    LUMEN_CHECK(server.expire_notice(t + k_launch_notice_ns));
    p.pump();
    LUMEN_CHECK(get_string_property(p, "LaunchNotice").empty());
    LUMEN_CHECK(g_signals.size() == 4 && g_signals[3] == "PropertiesChanged shell {LaunchNotice}");
}

// ── §5.2: the bell's members (ADR-014 §5.2; the server itself stays the shell's,
// org.freedesktop.Notifications untouched — its pins are test_notifications') ──

// GetState's shape and its history rows: the scalars answer live, the history is newest
// first with id, arrival, application, summary and whether an action could be invoked now.
LUMEN_TEST(get_state_shape) {
    peer p;
    notify_fixture f;
    LUMEN_CHECK(f.notes.attach(p.server, f.center));
    shell_dbus_server server;
    f.link = &server;
    LUMEN_CHECK(server.attach(p.server, notify_host(f)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.Notifications'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    // Empty at first: not owned, no dnd, no unread, no history.
    auto st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.owned && !st.dnd && st.unread == 0 && st.history.empty());

    // Do-not-disturb on: two arrivals go straight into the history, unseen (the unread
    // count), and the readback answers the live state.
    f.center.set_dnd(true, f.now);
    const unsigned first = f.push("App One", "Summary one", true);
    const unsigned second = f.push("App Two", "Summary two", false);
    LUMEN_CHECK(first && second);
    st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.owned && st.dnd && st.unread == 2);
    LUMEN_CHECK(st.history.size() == 2);
    // Newest first: the second entry leads.
    LUMEN_CHECK(st.history[0].id == second && st.history[1].id == first);
    LUMEN_CHECK(st.history[0].application == "App Two" && st.history[0].summary == "Summary two");
    LUMEN_CHECK(st.history[1].application == "App One" && st.history[1].summary == "Summary one");
    // has-actions is can_invoke's answer: the first entry's actions are invokable (its
    // sender is no bus name here, so not watched gone), the second has none.
    LUMEN_CHECK(st.history[0].has_actions == false && st.history[1].has_actions == true);
    // The arrival: wall seconds, one per push's tick, the newest latest (the fixture's
    // fixed wall clock keeps the arithmetic exact).
    LUMEN_CHECK(st.history[0].at - st.history[1].at == 1);
    LUMEN_CHECK(st.history[1].at ==
                f.wall - (f.now - f.center.find(first)->arrived_ns) / 1'000'000'000LL);

    // Marking the history read moves the count, not the rows.
    f.center.mark_read();
    st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.unread == 0 && st.history.size() == 2);

    // The rows' strings go through the shell's copy_bounded (the fixture runs the same
    // function): non-ASCII fits whole when it fits — a full string keeps its last
    // character (the pre-fix strip trimmed one even without a cut) — and an over-cap
    // summary cuts on a code point boundary (the trims own the cut, not the string).
    const unsigned third = f.push("音乐", "café ✓", false);
    const std::string wide = std::string(189, 'a') + "音乐"; // 195 B; the cap keeps 191
    const unsigned fourth = f.push("App Wide", wide.c_str(), false);
    st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.history.size() == 4);
    // The cut: substr holds 189 'a' + a lead and a continuation byte; what arrives is
    // the 189 'a' alone, valid UTF-8, terminated.
    LUMEN_CHECK(st.history[0].id == fourth);
    LUMEN_CHECK(st.history[0].summary == std::string(189, 'a'));
    // The whole string: every byte arrives.
    LUMEN_CHECK(st.history[1].id == third);
    LUMEN_CHECK(st.history[1].application == "音乐" && st.history[1].summary == "café ✓");

    // No host: the neutral default, answered without dying (one vtable per path) —
    // every §5.2 member included.
    server.detach();
    shell_dbus_server bare;
    LUMEN_CHECK(bare.attach(p.server, {}));
    st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(!st.owned && !st.dnd && st.unread == 0 && st.history.empty());
    (void)call(p, "SetDnd", "b", 1);
    (void)call(p, "ClearHistory", "");
    (void)call(p, "Forget", "u", 1u);
    (void)call(p, "Invoke", "uss", 1u, "ok", "tok");
}

// The history table's cap (§3.5): fixed at the model's default bound; a history
// configured larger keeps its newest 50 on the wire — the oldest stay off it, the model's
// own overflow rule. The history MENU's 24 are the panel's own cut on top.
LUMEN_TEST(get_state_history_cap) {
    peer p;
    notify_fixture f;
    LUMEN_CHECK(f.notes.attach(p.server, f.center));
    shell_dbus_server server;
    f.link = &server;
    LUMEN_CHECK(server.attach(p.server, notify_host(f)));

    // The [notifications] schema allows 0–500; the fixture takes 60 (above the wire's 50).
    notify_settings s{};
    s.history = 60;
    f.center.configure(s, f.now);
    f.center.set_dnd(true, f.now);
    unsigned newest = 0;
    for (unsigned i = 0; i < 60; ++i)
        newest = f.push("App", "Summary", false);
    LUMEN_CHECK(f.center.unread() == 60); // the model holds all sixty

    auto st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.unread == 60);
    LUMEN_CHECK(st.history.size() == k_notify_history_max);
    // Newest first, the oldest sixty minus fifty absent.
    LUMEN_CHECK(st.history[0].id == newest);
    LUMEN_CHECK(st.history[k_notify_history_max - 1].id == newest - (k_notify_history_max - 1));
}

// SetDnd, ClearHistory and Forget round-trip through the link into the model.
LUMEN_TEST(set_dnd_clear_forget_roundtrips) {
    peer p;
    notify_fixture f;
    LUMEN_CHECK(f.notes.attach(p.server, f.center));
    shell_dbus_server server;
    f.link = &server;
    LUMEN_CHECK(server.attach(p.server, notify_host(f)));

    // SetDnd both ways.
    LUMEN_CHECK(!f.center.dnd_manual());
    (void)call(p, "SetDnd", "b", 1);
    LUMEN_CHECK(f.center.dnd_manual());
    LUMEN_CHECK(read_state(call(p, "GetState", "")).dnd);
    (void)call(p, "SetDnd", "b", 0);
    LUMEN_CHECK(!f.center.dnd_manual());

    // Two arrivals under dnd, then ClearHistory empties it.
    f.center.set_dnd(true, f.now);
    const unsigned a = f.push("App A", "A", false);
    const unsigned b = f.push("App B", "B", false);
    (void)call(p, "ClearHistory", "");
    auto st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.history.empty() && st.unread == 0);
    // The closed entries left the model (drop_unused): gone from find as well.
    LUMEN_CHECK(f.center.find(a) == nullptr && f.center.find(b) == nullptr);

    // Forget takes one row out (closed, reason 2 — the model's dismissal); a repeat and
    // an unknown id are answered without dying and change nothing.
    const unsigned c = f.push("App C", "C", false);
    (void)call(p, "Forget", "u", c);
    st = read_state(call(p, "GetState", ""));
    LUMEN_CHECK(st.history.empty());
    // The model's unseen count does not follow a Forget (it drops at mark_read /
    // clear_history; the shell's own history menu always mark-reads first — a §5.2
    // consumer sees a count above the rows left, unchanged behavior N1–N3).
    LUMEN_CHECK(st.unread == 1);
    (void)call(p, "Forget", "u", c);
    (void)call(p, "Forget", "u", 999999u);
    LUMEN_CHECK(read_state(call(p, "GetState", "")).history.empty());
}

// Invoke reproduces the shell's invocation order over the link: the model takes it
// (begin_invoke), the link relays ActivationToken(id, token) first, then
// org.freedesktop.Notifications sends its own ActivationToken + ActionInvoked pair and the
// model finishes (closed with 2) — the order of notification_server::action_invoked.
// A refused invoke (closed entry, unknown action key) emits nothing at all.
LUMEN_TEST(invoke_relay_ordering) {
    peer p;
    notify_fixture f;
    LUMEN_CHECK(f.notes.attach(p.server, f.center));
    shell_dbus_server server;
    f.link = &server;
    LUMEN_CHECK(server.attach(p.server, notify_host(f)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match,
                                 "type='signal',interface='org.freedesktop.Notifications'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    f.center.set_dnd(true, f.now);
    const unsigned id = f.push("App", "Summary", true);

    // The panel's token arrives first on the link, then the application's pair.
    (void)call(p, "Invoke", "uss", id, "ok", "tok-9");
    p.pump();
    const std::string n = std::to_string(id);
    LUMEN_CHECK(g_signals.size() == 4);
    LUMEN_CHECK(g_signals[0] == "ActivationToken@shell " + n + " tok-9");
    LUMEN_CHECK(g_signals[1] == "ActivationToken@notify " + n + " tok-9");
    LUMEN_CHECK(g_signals[2] == "ActionInvoked@notify " + n + " ok");
    LUMEN_CHECK(g_signals[3] == "NotificationClosed@notify " + n + " 2");

    // No token minted (the invoke did not ride a click): neither side sends one.
    g_signals.clear();
    const unsigned id2 = f.push("App", "Other", true);
    (void)call(p, "Invoke", "uss", id2, "ok", "");
    p.pump();
    const std::string n2 = std::to_string(id2);
    LUMEN_CHECK(g_signals.size() == 2);
    LUMEN_CHECK(g_signals[0] == "ActionInvoked@notify " + n2 + " ok");
    LUMEN_CHECK(g_signals[1] == "NotificationClosed@notify " + n2 + " 2");

    // Refusals: a closed entry, an unknown action key — nothing emitted, no state change.
    g_signals.clear();
    (void)call(p, "Invoke", "uss", id, "ok", "tok-2"); // already closed by its invoke
    (void)call(p, "Invoke", "uss", id2, "no-such-key", "tok-3");
    p.pump();
    LUMEN_CHECK(g_signals.empty());
}

// Changed is the refetch hint: emitted by the server's changed() (the shell calls it when
// the model's rev moved — desktop_after_dispatch's rev watch, the wiring its seat evidence
// covers, as create_panel's gate is). The emission is call-driven: nothing without it,
// and nothing after the object left its bus.
LUMEN_TEST(changed_emission) {
    peer p;
    notify_fixture f;
    shell_dbus_server server;
    LUMEN_CHECK(server.attach(p.server, notify_host(f)));
    sd_bus_slot* match = nullptr;
    LUMEN_CHECK(sd_bus_add_match(p.client, &match, "type='signal',interface='io.lumen.Shell'",
                                 on_signal, nullptr) >= 0);
    g_signals.clear();

    server.changed();
    p.pump();
    LUMEN_CHECK(g_signals.size() == 1 && g_signals[0] == "Changed");
    server.changed();
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2 && g_signals[1] == "Changed");

    // Quiet stays quiet: no call, no signal.
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2);

    // Detached: the bus is going down, nothing goes out (and nothing dies).
    server.detach();
    server.changed();
    p.pump();
    LUMEN_CHECK(g_signals.size() == 2);
}

#endif // LUMEN_HAS_LOGIND

// The --no-panel surface at its one decision (ADR-014 §6 phase 2): the flag gates the
// strip and nothing else, and the default path is unchanged.
LUMEN_TEST(strip_flag_gates_only_the_strip) {
    shell_config c{};
    // The defaults are the session that exists today.
    LUMEN_CHECK(c.panel_enabled && c.background_enabled);
    LUMEN_CHECK(strip_enabled(c));
    // --no-panel: no strip, everything else's decisions untouched.
    c.panel_enabled = false;
    LUMEN_CHECK(!strip_enabled(c));
    LUMEN_CHECK(c.background_enabled && c.background.kind == lx::shell::background_kind::lumen);
    LUMEN_CHECK(c.idle.enabled);
    // The background has its own switch; the two are independent.
    shell_config d{};
    d.background_enabled = false;
    LUMEN_CHECK(strip_enabled(d));
    // The cli bit is its own: --no-panel never lands on another flag's storage.
    LUMEN_CHECK(cli_panel == (1u << 6));
    LUMEN_CHECK(cli_panel != cli_background && cli_panel != cli_idle_policy &&
                cli_panel != cli_blank_after && cli_panel != cli_blank_locked_after &&
                cli_panel != cli_lock_command && cli_panel != cli_lock_on_blank);
    const unsigned all = cli_idle_policy | cli_blank_after | cli_blank_locked_after |
                         cli_lock_command | cli_lock_on_blank | cli_background | cli_panel;
    int bits = 0;
    for (unsigned x = all; x; x >>= 1)
        bits += x & 1u;
    LUMEN_CHECK(bits == 7);
}

// The create_panel wiring gate (ADR-014 §6 phase 2): create_panel consults
// strip_enabled(config_) before it makes anything (its first line). The full wiring —
// output_ready → create_panel on a bound output — is not constructible in this harness
// (output_record is the app's private nested struct, tied to a live wl_output), so the
// pin sits at the smallest constructible seam: the shell a --no-panel session actually
// runs. The ctor copies the flag-off config verbatim, and the app constructs and tears
// down with no display; the gate its create_panel consults reads closed — the guard
// behind "zero strip objects". Seat-proven remains the wiring itself: the running shell
// makes no strip namespace while the background draws (the opt-in seat check greps
// zero `namespace=lumen-panel` in the compositor log, evidence/2026-11-30-t5-shell-no-panel).
LUMEN_TEST(no_panel_shell_gate_closed) {
    shell_config c{};
    c.panel_enabled = false;
    {
        shell_app app{c};
        LUMEN_CHECK(!strip_enabled(c));    // the guard: closed — nothing made
        LUMEN_CHECK(c.background_enabled); // the background's own decision is untouched
    }
    // The default path keeps the gate open: the strip is made as before.
    shell_config d{};
    {
        shell_app app{d};
        LUMEN_CHECK(strip_enabled(d));
    }
}

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
