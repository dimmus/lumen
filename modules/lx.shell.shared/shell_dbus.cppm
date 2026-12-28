module;

// io.lumen.Shell at /io/lumen/Shell (ADR-014 §5.2/§5.3): the private D-Bus interface the
// shell serves to lumen-panel on its existing user-bus connection (no second connection,
// ADR-011 N1 as amended — the object comes up with the bus, once the shell's first own
// surface has drawn). The members this partition carries are §5.3's launcher link:
//   ToggleLauncher          — like the strip's Apps button and the Super tap;
//   LaunchSettings (u)      — open the settings application (org.lumen.Settings.desktop,
//                             through the launcher's launch path; ADR-013): the calendar's
//                             Settings button; the argument is the caller's click serial
//                             (the token's triggering input, advisory across the link);
//   LauncherOpen (b)        — the launcher's open state, live readback + PropertiesChanged;
//   LaunchFailed (sss)      — a launch failed while the launcher was closed: the panel
//                             shows it transiently; LaunchNotice (s) carries the same
//                             text for a client that (re)binds while the notice is live
//                             (its lifetime is the strip notice's, k_launch_notice_ns);
//   PointerOutput (s),      — the output the panel last pointed at (the connector name),
//   SetPointerOutput(s)       where the launcher opens when no window is focused.
// §5.2's notification members (the bell — the server itself stays in the shell, its
// org.freedesktop.Notifications behavior untouched):
//   GetState                — (b owned, b dnd, u unread, a(uxssb) history): whether the
//                             shell owns org.freedesktop.Notifications, do-not-disturb
//                             (effective: manual, or the screen is captured), the unread
//                             count, and the history newest first (id, arrival in unix
//                             seconds, application, summary, whether an action could be
//                             invoked now);
//   SetDnd(b), ClearHistory(), Forget(u id) — the bell's switches, the model's own;
//   Invoke(u id, s key, s token)            — a history entry's action; `token` is the
//                             caller's (an activation token must be minted by the process
//                             that received the click, so the panel mints it): refused
//                             (no reply difference, nothing emitted) unless the model
//                             takes it; on success the link relays ActivationToken(id,
//                             token) here, before org.freedesktop.Notifications sends its
//                             own ActivationToken + ActionInvoked pair (the existing
//                             order, notification_server::action_invoked) and the model
//                             finishes the invoke;
//   Changed                 — the bell's state moved (popups, history, unread, dnd): the
//                             panel refetches with GetState; emitted by changed().
//
// The interface has no well-known name: clients talk to the shell's unique name
// (":1.42"), so there is nothing to queue and no owner to wait for. Any same-UID session
// client may call it — the session-UID boundary (architecture §9), like the notification
// server's.
//
// What a member does is the shell's: this partition carries only the wire, behind a
// `shell_dbus_host` table, in plain types (the control_host pattern; no sd-bus type
// crosses, `void*` for the connection, like :user_bus). Every handler runs on the shell's
// thread, inside user_bus::process(). Declarations only; the bodies (and every sd-* type)
// are in shell_dbus.cpp.

import lx.foundation;

// io.lumen.Shell on sd-bus (`:shell_dbus`): the object, its methods, properties and
// signals, and the transient notice's lifetime. Nothing here runs when idle; the
// emissions are fire-and-forget (the bus flushes with the connection).

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#endif

export module lx.shell.shared:shell_dbus;

import std;

import lx.trace;
export namespace lx::shell {

/// The interface name and object path. Provisional, like io.lumen.Compositor.
inline constexpr const char* k_shell_interface = "io.lumen.Shell";
inline constexpr const char* k_shell_path = "/io/lumen/Shell";

/// How long a launch-failure notice stays on the interface (the strip notice's lifetime;
/// lx.shell's k_notice_ns arms its timer with the same 6 s).
inline constexpr long long k_launch_notice_ns = 6'000'000'000LL;

/// The largest notice text kept (lx.shell builds it into 320 bytes) and output name
/// (an output_record's connector).
inline constexpr unsigned k_launch_notice_max = 320;
inline constexpr unsigned k_pointer_output_max = 32;

/// GetState's history table (§3.5): fixed capacity, newest first. The cap is the model's
/// own history bound (notify_settings.history, 50 by default); entries beyond it are the
/// oldest and stay off the wire — the model's own overflow rule (oldest out). The
/// [notifications] schema allows up to 500, so a history configured above this cap shows
/// its newest 50 here. The history MENU's 24 rows are the panel's own cut on top of this.
inline constexpr unsigned k_notify_history_max = 50;
/// One row's strings' caps (app_name ≤ 256 and summary ≤ 1024 on the notification wire
/// itself); copy_bounded writes them into the row's fixed arrays.
inline constexpr unsigned k_notify_application_max = 64;
inline constexpr unsigned k_notify_summary_max = 192;

/// Bounded, UTF-8-safe copy of `s` into `out` (`cap` bytes, terminated) — a GetState
/// history row's string (the notification server's `bounded`). Only a cut can land
/// inside a UTF-8 sequence, so the boundary trims run on a cut alone; a whole string
/// keeps its last character.
inline void copy_bounded(char* out, unsigned cap, std::string_view s) {
    const bool cut = s.size() > cap - 1;
    if (cut)
        s = s.substr(0, cap - 1);
    if (cut) {
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0u) == 0x80u)
            s.remove_suffix(1);
        if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0u)
            s.remove_suffix(1);
    }
    *std::format_to_n(out, cap - 1, "{}", s).out = '\0';
}

/// A GetState history row (a(uxssb)).
struct shell_notify_entry {
    unsigned id = 0;
    /// The arrival as unix seconds: the wall clock less the entry's monotonic age (the
    /// history menu's clock).
    long long at = 0;
    char application[k_notify_application_max]{};
    char summary[k_notify_summary_max]{};
    /// An action the shell could invoke now (can_invoke: open, its sender on the bus).
    bool has_actions = false;
};

/// GetState's scalars: the bell at a glance.
struct shell_notify_state {
    /// The shell owns org.freedesktop.Notifications (the bell's push state).
    bool owned = false;
    /// Do-not-disturb, effective (manual, or capturing and configured to).
    bool dnd = false;
    /// History entries not looked at.
    unsigned unread = 0;
};

/// What the members do, filled by the shell (lx.shell). Every function runs on the shell's
/// thread, from inside the bus's process(). A null function answers the interface's
/// neutral default (no toggle, not open, "" reported, the set dropped).
struct shell_dbus_host {
    /// ToggleLauncher: like the strip's Apps button.
    void (*toggle_launcher)(void* user) = nullptr;
    /// LaunchSettings(serial): the settings application, the launcher's launch path (the
    /// calendar's Settings button; `serial` the caller's click, advisory for the token).
    void (*launch_settings)(unsigned serial, void* user) = nullptr;
    /// The LauncherOpen readback (live, no staleness).
    bool (*launcher_open)(void* user) = nullptr;
    /// The PointerOutput readback: writes the output last reported ("" none) into `out`
    /// (at most `cap` bytes, always terminated).
    void (*pointer_output)(char* out, unsigned cap, void* user) = nullptr;
    /// SetPointerOutput: the panel last pointed at `output` (a connector name, "" none).
    void (*set_pointer_output)(const char* output, void* user) = nullptr;
    /// GetState's scalars.
    void (*notify_state)(shell_notify_state* out, void* user) = nullptr;
    /// GetState's history: writes the rows newest first (at most k_notify_history_max;
    /// the table is the model's own bound) and returns how many.
    unsigned (*notify_history)(shell_notify_entry* out, void* user) = nullptr;
    /// SetDnd: the bell's switch (the shell persists it as its own).
    void (*set_dnd)(bool on, void* user) = nullptr;
    /// ClearHistory: the model clears it (open entries there close as dismissed).
    void (*clear_history)(void* user) = nullptr;
    /// Forget(id): one entry out of the history. Unknown id: nothing.
    void (*forget)(unsigned id, void* user) = nullptr;
    /// Invoke(id, key, token): a history entry's action. False when the model refuses it
    /// (nothing is emitted, no state change); true after begin_invoke took it and the
    /// notification server sent its pair (the model's finish included).
    bool (*invoke)(unsigned id, const char* key, const char* token, void* user) = nullptr;
    void* user = nullptr;
};

/// The io.lumen.Shell object on the shell's user bus (or a socketpair's in tests).
class shell_dbus_server {
public:
    shell_dbus_server() = default;
    ~shell_dbus_server();
    shell_dbus_server(const shell_dbus_server&) = delete;
    shell_dbus_server& operator=(const shell_dbus_server&) = delete;

    /// Exports the object on `bus` (sd_bus*; :user_bus's, or a socketpair's in tests).
    /// False (logged) when the export fails; the shell runs without the link.
    [[nodiscard]] bool attach(void* bus, shell_dbus_host host);
    /// Drops the object (the bus is going down or the shell stops its services).
    void detach();
    [[nodiscard]] bool attached() const { return slot_ != nullptr; }

    /// A launch failed while the launcher was closed: LaunchFailed(id, name, message) and
    /// the transient LaunchNotice property, alive until `now_ns` + k_launch_notice_ns
    /// (a second call replaces the notice, as the strip's does).
    void launch_failed(const char* id, const char* name, const char* message, long long now_ns);
    /// Drops the notice once its lifetime is over (the strip's notice timer drives this).
    /// True when a live notice was dropped.
    bool expire_notice(long long now_ns);
    /// The launcher's open state changed: PropertiesChanged(LauncherOpen).
    void launcher_open_changed(bool open);
    /// The bell's state moved (the model's rev: popups, history, unread, dnd):
    /// Changed — the panel refetches with GetState.
    void changed();
    /// The link's ActivationToken(id, token) relay: sent by the invoke path before the
    /// notification server's own pair (the caller's token, minted on its click). An empty
    /// token sends nothing.
    void activation_token(unsigned id, const char* token);

    /// The live notice ("" none) — what a freshly bound client would read.
    [[nodiscard]] const char* notice() const { return notice_; }

    /// Internal (the sd-bus callbacks in shell_dbus.cpp).
    struct events;

private:
    friend struct events;
    void* bus_ = nullptr;  // sd_bus*
    void* slot_ = nullptr; // sd_bus_slot* of the vtable
    shell_dbus_host host_{};
    /// The transient notice: the readback text and when it ends. The wire's id and name
    /// go out exactly as the caller gave them (LaunchFailed's arguments).
    char notice_[k_launch_notice_max]{};
    long long notice_deadline_ns_ = 0;
};

} // namespace lx::shell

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
