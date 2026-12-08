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

export module lx.shell.shared:shell_dbus;

import std;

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
