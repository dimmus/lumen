module;

// io.lumen.Shell on sd-bus (`:shell_dbus`): the object, its methods, properties and
// signals, and the transient notice's lifetime. Nothing here runs when idle; the
// emissions are fire-and-forget (the bus flushes with the connection).

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#endif

module lx.shell.shared;

import std;
import lx.trace;
import :shell_dbus;

namespace {

constexpr lx::trace::category log_link{"shell.dbus"};

/// Bounded copy of a wire string (the notification server's hints idiom).
void bounded_copy(char* out, unsigned cap, const char* s) {
    if (!s)
        s = "";
    *std::format_to_n(out, cap - 1, "{}", s).out = '\0';
}

} // namespace

#ifdef LUMEN_HAS_LOGIND

struct lx::shell::shell_dbus_server::events {
    static shell_dbus_server& self(void* data) { return *static_cast<shell_dbus_server*>(data); }

    // ── methods ──
    static int toggle_launcher(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        if (s.host_.toggle_launcher)
            s.host_.toggle_launcher(s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: ToggleLauncher");
        return sd_bus_reply_method_return(m, "");
    }

    static int launch_settings(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        std::uint32_t serial = 0;
        int r = sd_bus_message_read(m, "u", &serial);
        if (r < 0)
            return r;
        if (s.host_.launch_settings)
            s.host_.launch_settings(serial, s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: LaunchSettings serial={}", serial);
        return sd_bus_reply_method_return(m, "");
    }

    static int set_pointer_output(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        const char* output = nullptr;
        int r = sd_bus_message_read(m, "s", &output);
        if (r < 0)
            return r;
        if (s.host_.set_pointer_output) {
            s.host_.set_pointer_output(output ? output : "", s.host_.user);
            // The property is EMITS_CHANGE and the method is its one mutation: announce
            // it, as LauncherOpen's and LaunchNotice's changes are announced.
            (void)sd_bus_emit_properties_changed(static_cast<sd_bus*>(s.bus_), k_shell_path,
                                                 k_shell_interface, "PointerOutput", nullptr);
        }
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: SetPointerOutput {}", output ? output : "");
        return sd_bus_reply_method_return(m, "");
    }

    // ── §5.2: the bell's members ──

    /// GetState: the live state answers (no staleness), the scalars then the history
    /// newest first. A null host answers the neutral default (not owned, no dnd, no
    /// unread, no history) without dying.
    static int get_state(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        shell_notify_state st{};
        shell_notify_entry rows[k_notify_history_max];
        unsigned n = 0;
        if (s.host_.notify_state) {
            s.host_.notify_state(&st, s.host_.user);
            if (s.host_.notify_history) {
                n = s.host_.notify_history(rows, s.host_.user);
                if (n > k_notify_history_max)
                    n = k_notify_history_max;
            }
        }
        sd_bus_message* reply = nullptr;
        int r = sd_bus_message_new_method_return(m, &reply);
        if (r < 0)
            return r;
        r = sd_bus_message_append(reply, "bbu", st.owned, st.dnd, st.unread);
        if (r >= 0)
            r = sd_bus_message_open_container(reply, 'a', "(uxssb)");
        for (unsigned i = 0; r >= 0 && i < n; ++i)
            r = sd_bus_message_append(reply, "(uxssb)", rows[i].id, rows[i].at, rows[i].application,
                                      rows[i].summary, rows[i].has_actions);
        if (r >= 0)
            r = sd_bus_message_close_container(reply);
        if (r >= 0)
            r = sd_bus_send(nullptr, reply, nullptr);
        sd_bus_message_unref(reply);
        return r;
    }

    static int set_dnd(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        int on = 0;
        int r = sd_bus_message_read(m, "b", &on);
        if (r < 0)
            return r;
        if (s.host_.set_dnd)
            s.host_.set_dnd(on != 0, s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: SetDnd {}", on ? "on" : "off");
        return sd_bus_reply_method_return(m, "");
    }

    static int clear_history(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        if (s.host_.clear_history)
            s.host_.clear_history(s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: ClearHistory");
        return sd_bus_reply_method_return(m, "");
    }

    static int forget(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        std::uint32_t id = 0;
        int r = sd_bus_message_read(m, "u", &id);
        if (r < 0)
            return r;
        if (s.host_.forget)
            s.host_.forget(id, s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: Forget {}", id);
        return sd_bus_reply_method_return(m, "");
    }

    static int invoke(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& s = self(data);
        std::uint32_t id = 0;
        const char *key = nullptr, *token = nullptr;
        int r = sd_bus_message_read(m, "uss", &id, &key, &token);
        if (r < 0)
            return r;
        const char* key_s = key ? key : "";
        const char* token_s = token ? token : "";
        // The host's invoke sends the relay (activation_token) and the org.freedesktop
        // .Notifications pair in its own order; a refusal (or no host) emits nothing.
        if (s.host_.invoke)
            (void)s.host_.invoke(id, key_s, token_s, s.host_.user);
        if (log_link.enabled(lx::trace::level::debug))
            log_link.debug("io.lumen.Shell: Invoke {} key=\"{}\" token={}", id, key_s,
                           *token_s ? "yes" : "no");
        return sd_bus_reply_method_return(m, "");
    }

    // ── property readbacks: the live state answers, no staleness ──
    static int get_launcher_open(sd_bus*, const char*, const char*, const char*,
                                 sd_bus_message* reply, void* data, sd_bus_error*) {
        auto& s = self(data);
        const bool open = s.host_.launcher_open && s.host_.launcher_open(s.host_.user);
        return sd_bus_message_append(reply, "b", open);
    }

    static int get_pointer_output(sd_bus*, const char*, const char*, const char*,
                                  sd_bus_message* reply, void* data, sd_bus_error*) {
        auto& s = self(data);
        char buf[k_pointer_output_max];
        buf[0] = '\0';
        if (s.host_.pointer_output)
            s.host_.pointer_output(buf, sizeof(buf), s.host_.user);
        return sd_bus_message_append(reply, "s", buf);
    }

    static int get_launch_notice(sd_bus*, const char*, const char*, const char*,
                                 sd_bus_message* reply, void* data, sd_bus_error*) {
        auto& s = self(data);
        return sd_bus_message_append(reply, "s", s.notice_);
    }
};

namespace {

const sd_bus_vtable k_shell_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD_WITH_ARGS("ToggleLauncher", SD_BUS_NO_ARGS, SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::toggle_launcher,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("LaunchSettings", SD_BUS_ARGS("u", serial), SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::launch_settings,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("SetPointerOutput", SD_BUS_ARGS("s", output), SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::set_pointer_output,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("GetState", SD_BUS_NO_ARGS,
                            SD_BUS_RESULT("b", owned, "b", dnd, "u", unread, "a(uxssb)", history),
                            lx::shell::shell_dbus_server::events::get_state,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("SetDnd", SD_BUS_ARGS("b", on), SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::set_dnd,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("ClearHistory", SD_BUS_NO_ARGS, SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::clear_history,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("Forget", SD_BUS_ARGS("u", id), SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::forget,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD_WITH_ARGS("Invoke", SD_BUS_ARGS("u", id, "s", key, "s", token), SD_BUS_NO_RESULT,
                            lx::shell::shell_dbus_server::events::invoke,
                            SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("LauncherOpen", "b", lx::shell::shell_dbus_server::events::get_launcher_open, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("PointerOutput", "s", lx::shell::shell_dbus_server::events::get_pointer_output,
                    0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("LaunchNotice", "s", lx::shell::shell_dbus_server::events::get_launch_notice, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_SIGNAL_WITH_ARGS("LaunchFailed", SD_BUS_ARGS("s", id, "s", name, "s", message), 0),
    SD_BUS_SIGNAL_WITH_ARGS("Changed", SD_BUS_NO_ARGS, 0),
    SD_BUS_SIGNAL_WITH_ARGS("ActivationToken", SD_BUS_ARGS("u", id, "s", token), 0),
    SD_BUS_VTABLE_END,
};

} // namespace

lx::shell::shell_dbus_server::~shell_dbus_server() {
    detach();
}

bool lx::shell::shell_dbus_server::attach(void* b, shell_dbus_host host) {
    detach();
    sd_bus_slot* slot = nullptr;
    const int r = sd_bus_add_object_vtable(static_cast<sd_bus*>(b), &slot, k_shell_path,
                                           k_shell_interface, k_shell_vtable, this);
    if (r < 0) {
        log_link.warn("cannot export {} on the user bus: {}", k_shell_path, std::strerror(-r));
        return false;
    }
    bus_ = b;
    slot_ = slot;
    host_ = host;
    return true;
}

void lx::shell::shell_dbus_server::detach() {
    slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(slot_));
    bus_ = nullptr;
    host_ = {};
    // The notice dies with the object: on a new bus no expiry is pending, so the text of
    // the old connection must not serve another client (bus lost / services stopped).
    notice_[0] = '\0';
    notice_deadline_ns_ = 0;
}

void lx::shell::shell_dbus_server::launch_failed(const char* id, const char* name,
                                                 const char* message, long long now_ns) {
    bounded_copy(notice_, sizeof(notice_), message);
    notice_deadline_ns_ = now_ns + k_launch_notice_ns;
    if (bus_) {
        // The wire carries the caller's id and name as given (a panel shows them at once);
        // the server keeps only the readback text, capped at k_launch_notice_max.
        (void)sd_bus_emit_signal(static_cast<sd_bus*>(bus_), k_shell_path, k_shell_interface,
                                 "LaunchFailed", "sss", id ? id : "", name ? name : "", notice_);
        (void)sd_bus_emit_properties_changed(static_cast<sd_bus*>(bus_), k_shell_path,
                                             k_shell_interface, "LaunchNotice", nullptr);
    }
    // Debug, not info: the failure itself is log_apps.warn's on the shell side, and the
    // default path's output must stay what it was before the panel link existed.
    if (log_link.enabled(lx::trace::level::debug))
        log_link.debug("io.lumen.Shell: launch failed id=\"{}\" name=\"{}\" (notice {} ms)",
                       id ? id : "", name ? name : "", k_launch_notice_ns / 1'000'000);
}

bool lx::shell::shell_dbus_server::expire_notice(long long now_ns) {
    if (!notice_deadline_ns_ || notice_deadline_ns_ > now_ns)
        return false;
    notice_[0] = '\0';
    notice_deadline_ns_ = 0;
    if (bus_)
        (void)sd_bus_emit_properties_changed(static_cast<sd_bus*>(bus_), k_shell_path,
                                             k_shell_interface, "LaunchNotice", nullptr);
    return true;
}

void lx::shell::shell_dbus_server::launcher_open_changed(bool open) {
    if (!bus_)
        return;
    (void)sd_bus_emit_properties_changed(static_cast<sd_bus*>(bus_), k_shell_path,
                                         k_shell_interface, "LauncherOpen", nullptr);
    if (log_link.enabled(lx::trace::level::debug))
        log_link.debug("io.lumen.Shell: launcher {}", open ? "open" : "closed");
}

void lx::shell::shell_dbus_server::changed() {
    if (!bus_)
        return;
    (void)sd_bus_emit_signal(static_cast<sd_bus*>(bus_), k_shell_path, k_shell_interface, "Changed",
                             "");
    if (log_link.enabled(lx::trace::level::debug))
        log_link.debug("io.lumen.Shell: changed");
}

void lx::shell::shell_dbus_server::activation_token(unsigned id, const char* token) {
    if (!bus_ || !token || !*token)
        return;
    (void)sd_bus_emit_signal(static_cast<sd_bus*>(bus_), k_shell_path, k_shell_interface,
                             "ActivationToken", "us", id, token);
    if (log_link.enabled(lx::trace::level::debug))
        log_link.debug("io.lumen.Shell: ActivationToken {} token={}", id, "yes");
}

#else // !LUMEN_HAS_LOGIND

struct lx::shell::shell_dbus_server::events {};
lx::shell::shell_dbus_server::~shell_dbus_server() = default;
bool lx::shell::shell_dbus_server::attach(void*, shell_dbus_host) {
    return false;
}
void lx::shell::shell_dbus_server::detach() {}
void lx::shell::shell_dbus_server::launch_failed(const char*, const char*, const char*, long long) {
}
bool lx::shell::shell_dbus_server::expire_notice(long long) {
    return false;
}
void lx::shell::shell_dbus_server::launcher_open_changed(bool) {}
void lx::shell::shell_dbus_server::changed() {}
void lx::shell::shell_dbus_server::activation_token(unsigned, const char*) {}

#endif
