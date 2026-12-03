module;

// lx.shell.panel:shell_link — the panel's D-Bus client of the shell (ADR-014 §5.3): the
// launcher link over `io.lumen.Shell` at `/io/lumen/Shell` on the user bus (§5.2's
// notification members are phase 3). The interface has no well-known name — clients talk
// to the shell's unique name — so the link discovers the shell once per bus owner:
// ListNames, then Introspect at the object path on every unique name (a session has
// dozens; the probe is one call each, done once). With the shell found, the link reads
// LauncherOpen and LaunchNotice, subscribes LaunchFailed and PropertiesChanged, and serves
// the strip's requests: ToggleLauncher (the Apps button) and SetPointerOutput (the output
// the pointer was last on — where the launcher opens when no window is focused). The shell
// restarting re-discovers on the next signal by interface match. Without sd-bus, the whole
// link is absent (not_implemented at attach).

import lx.foundation;
import lx.shell.shared;

export module lx.shell.panel:shell_link;

import std;

export namespace lx::panel {

/// What the shell link tells the strip (the launcher's state changes while the launcher
/// itself lives in the shell).
struct shell_link_sink {
    /// LauncherOpen changed: the Apps button latches while it is open.
    void (*launcher_open)(bool open, void* user) = nullptr;
    /// A launch failed while the launcher was closed: the notice shows until the strip's
    /// click (or the shell's expiry) clears it. `text` is transient — the sink copies it.
    void (*launch_failed)(const char* text, void* user) = nullptr;
    void* user = nullptr;
};

/// The client end of io.lumen.Shell (§5.3). One user-bus connection per process (the
/// shell's own connection is its own; the panel opens its own).
class shell_link {
public:
    shell_link() = default;
    ~shell_link();
    shell_link(const shell_link&) = delete;
    shell_link& operator=(const shell_link&) = delete;

    /// Runs the discovery on `bus` (sd_bus*; :user_bus's, or a socketpair's in tests):
    /// finds the shell serving io.lumen.Shell, reads the properties, subscribes the
    /// signals. False (logged) when there is no shell yet — the link stays closed and
    /// `attach` may run again later.
    [[nodiscard]] bool attach(void* bus, shell_link_sink sink);
    /// Drops the matches and the cached name (the bus is going down).
    void detach();
    [[nodiscard]] bool attached() const { return bus_ != nullptr; }
    /// The shell's unique name, or "" (not found yet).
    [[nodiscard]] const char* shell_name() const { return shell_; }
    /// The launcher's open state as last read or told.
    [[nodiscard]] bool launcher_open() const { return launcher_open_; }

    /// ToggleLauncher (the Apps button). False when there is no shell to ask.
    [[nodiscard]] bool toggle_launcher();
    /// SetPointerOutput: the strip `output` (a connector name, "" none) was last pointed at.
    void set_pointer_output(const char* output);

    /// The bus's fd is readable (or a call's deadline is due): read the queued signals.
    void process();

private:
    friend struct link_events;
    [[nodiscard]] bool discover();
    [[nodiscard]] bool accept_sender(const char* sender);
    void subscribe();
    void handle_launch_failed(const char* id, const char* name, const char* message);
    void handle_properties_changed(const char* member, bool open, bool has_open);

    void* bus_ = nullptr;    // sd_bus*
    void* failed_ = nullptr; // sd_bus_slot* of the LaunchFailed match
    void* props_ = nullptr;  // sd_bus_slot* of the PropertiesChanged match
    shell_link_sink sink_{};
    char shell_[64]{};
    char notice_[lx::shell::k_launch_notice_max]{};
    bool launcher_open_ = false;
    bool discovering_ = false;
    std::int64_t last_discover_ns_ = 0;
};

} // namespace lx::panel
