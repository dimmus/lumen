module;

// io.lumen.Shell at /io/lumen/Shell (ADR-014 §5.2/§5.3): the private D-Bus interface the
// shell serves to lumen-panel on its existing user-bus connection (no second connection,
// ADR-011 N1 as amended — the object comes up with the bus, once the shell's first own
// surface has drawn). The members this partition carries are §5.3's launcher link:
//   ToggleLauncher          — like the strip's Apps button and the Super tap;
//   LauncherOpen (b)        — the launcher's open state, live readback + PropertiesChanged;
//   LaunchFailed (sss)      — a launch failed while the launcher was closed: the panel
//                             shows it transiently; LaunchNotice (s) carries the same
//                             text for a client that (re)binds while the notice is live
//                             (its lifetime is the strip notice's, k_launch_notice_ns);
//   PointerOutput (s),      — the output the panel last pointed at (the connector name),
//   SetPointerOutput(s)       where the launcher opens when no window is focused.
// §5.2's notification members (GetState, SetDnd, ClearHistory, Forget, Invoke, Changed)
// and its ActivationToken(id, token) are not part of this partition yet.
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

/// What the members do, filled by the shell (lx.shell). Every function runs on the shell's
/// thread, from inside the bus's process(). A null function answers the interface's
/// neutral default (no toggle, not open, "" reported, the set dropped).
struct shell_dbus_host {
    /// ToggleLauncher: like the strip's Apps button.
    void (*toggle_launcher)(void* user) = nullptr;
    /// The LauncherOpen readback (live, no staleness).
    bool (*launcher_open)(void* user) = nullptr;
    /// The PointerOutput readback: writes the output last reported ("" none) into `out`
    /// (at most `cap` bytes, always terminated).
    void (*pointer_output)(char* out, unsigned cap, void* user) = nullptr;
    /// SetPointerOutput: the panel last pointed at `output` (a connector name, "" none).
    void (*set_pointer_output)(const char* output, void* user) = nullptr;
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
