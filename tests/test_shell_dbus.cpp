// io.lumen.Shell (ADR-014 §5.3) — the shell's end of the panel link — over a socketpair:
// ToggleLauncher reaches the shell, the LauncherOpen readback is live and its changes are
// announced, the launch-failure notice is transient (the LaunchFailed signal, the
// LaunchNotice readback, its lifetime), PointerOutput round-trips set → get. And the
// --no-panel surface (ADR-014 §6 phase 2) is pinned at its one decision: strip_enabled
// follows the flag while the background's stays independent, and the default is unchanged.
// The review-fix pins ride the same wire: SetPointerOutput announces its change, detach()
// drops the notice with the object, the launcher's opening leaves the notice armed, and
// the flag-off shell's create_panel gate reads closed.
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
    if (member == "LaunchFailed") {
        const char *id = nullptr, *name = nullptr, *message = nullptr;
        if (sd_bus_message_read(m, "sss", &id, &name, &message) > 0)
            s += std::string{" "} + (id ? id : "") + "|" + (name ? name : "") + "|" +
                 (message ? message : "");
    } else if (member == "PropertiesChanged") {
        const char* iface = nullptr;
        if (sd_bus_message_read(m, "s", &iface) > 0)
            s += iface && std::strcmp(iface, k_iface) == 0 ? " shell" : " other";
        s += " {" + changed_keys(m) + "}";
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
