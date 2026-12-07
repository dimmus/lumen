module;

// lx.shell.panel:shell_link — the panel's D-Bus client of the shell (ADR-014 §5.3, §5.2):
// the launcher and the bell over `io.lumen.Shell` at `/io/lumen/Shell` on the user bus.
// The interface has no well-known name — clients talk to the shell's unique name — so the
// link discovers the shell once per bus owner: ListNames, then Introspect at the object
// path on every unique name (a session has dozens; the probe is one call each, done once).
// With the shell found, the link reads LauncherOpen and LaunchNotice, fetches the bell's
// GetState, subscribes LaunchFailed, Changed and PropertiesChanged, and serves the strip's
// requests: ToggleLauncher (the Apps button), LaunchSettings (the calendar's Settings
// button — the settings application through the shell's launcher), SetPointerOutput (the
// output the pointer was
// last on — where the launcher opens when no window is focused), SetDnd (the bell's
// middle click, KDE's gesture), ClearHistory, Forget and Invoke (a history row's action —
// `token` is the caller's, minted on its own click; §3.4). A Changed signal refetches the
// bell's state; the shell restarting re-discovers on the next signal by interface match
// and refetches. Without sd-bus, the whole link is absent (not_implemented at attach).

import lx.foundation;
import lx.shell.shared;

export module lx.shell.panel:shell_link;

import std;

export namespace lx::panel {

/// What the shell link tells the strip (the launcher's state changes and the bell's state
/// changes while both live in the shell).
struct shell_link_sink {
    /// LauncherOpen changed: the Apps button latches while it is open.
    void (*launcher_open)(bool open, void* user) = nullptr;
    /// A launch failed while the launcher was closed: the notice shows until the strip's
    /// click (or the shell's expiry) clears it. `text` is transient — the sink copies it.
    void (*launch_failed)(const char* text, void* user) = nullptr;
    /// The bell's state was (re)fetched — the attach's GetState, a Changed's refetch, or
    /// the shell re-appearing after a restart. The strips redraw the indicator from
    /// `bell()` and `bell_history()`.
    void (*bell_changed)(void* user) = nullptr;
    void* user = nullptr;
};

/// The client end of io.lumen.Shell (§5.3 launcher, §5.2 bell). One user-bus connection
/// per process (the shell's own connection is its own; the panel opens its own).
class shell_link {
public:
    shell_link() = default;
    ~shell_link();
    shell_link(const shell_link&) = delete;
    shell_link& operator=(const shell_link&) = delete;

    /// Runs the discovery on `bus` (sd_bus*; :user_bus's, or a socketpair's in tests):
    /// finds the shell serving io.lumen.Shell, reads the properties, fetches the bell's
    /// state, subscribes the signals. False (logged) when there is no shell yet — the
    /// link stays closed and `attach` may run again later.
    [[nodiscard]] bool attach(void* bus, shell_link_sink sink);
    /// Drops the matches and the cached name (the bus is going down).
    void detach();
    [[nodiscard]] bool attached() const { return bus_ != nullptr; }
    /// The shell's unique name, or "" (not found yet).
    [[nodiscard]] const char* shell_name() const { return shell_; }
    /// The launcher's open state as last read or told.
    [[nodiscard]] bool launcher_open() const { return launcher_open_; }
    /// The bell at the last GetState (the attach's, a Changed's, a restart's refetch).
    /// All-false/0 before the first answer — the strips draw no indicator then.
    [[nodiscard]] const lx::shell::shell_notify_state& bell() const { return bell_; }
    /// The history as last fetched, newest first: copies at most `cap` rows into `out`
    /// and returns how many.
    [[nodiscard]] unsigned bell_history(lx::shell::shell_notify_entry* out, unsigned cap) const;

    /// ToggleLauncher (the Apps button). False when there is no shell to ask.
    [[nodiscard]] bool toggle_launcher();
    /// LaunchSettings (the calendar's Settings button): the shell opens the settings
    /// application (org.lumen.Settings.desktop) through its launcher's launch path — its
    /// transient notice covers a refusal, as every launch's does. `serial` is the click's
    /// (the popup's press), advisory across the link (the token's triggering input).
    /// False when there is no shell to ask.
    [[nodiscard]] bool launch_settings(unsigned serial);
    /// SetPointerOutput: the strip `output` (a connector name, "" none) was last pointed at.
    void set_pointer_output(const char* output);
    /// SetDnd (§5.2): the bell's switch — the middle click on it, the menu's first entry.
    /// False when there is no shell to ask (a dead shell forgets its name; the restart
    /// re-discovers on the next signal).
    [[nodiscard]] bool set_dnd(bool on);
    /// ClearHistory: the menu's "Clear all". Fire-and-forget; the Changed answers.
    void clear_history();
    /// Forget(id): one history row out (a menu row's remove, a submenu's "Remove").
    void forget(unsigned id);
    /// Invoke(id, key, token): a history row's action. `token` is the caller's activation
    /// token, minted on the click that opened the menu (§3.4); "" runs without one — the
    /// shell then emits no ActivationToken, only ActionInvoked. The shell's refusal (a
    /// closed entry, an unknown key) emits nothing and arrives here as no answer to read.
    void invoke(unsigned id, const char* key, const char* token);

    /// The bus's fd is readable (or a call's deadline is due): read the queued signals,
    /// then refetch the bell when a Changed (or the shell's re-appearance) asked for it.
    void process();

private:
    friend struct link_events;
    [[nodiscard]] bool discover();
    [[nodiscard]] bool accept_sender(const char* sender);
    void subscribe();
    /// GetState: the scalars and the history (newest first, at most the wire's 50 rows
    /// kept — §3.5's cap the server already clamps to), then the sink. False on a dead
    /// shell (its name is forgotten; the restart re-discovers).
    [[nodiscard]] bool refetch_state();
    void handle_launch_failed(const char* id, const char* name, const char* message);
    void handle_properties_changed(const char* member, bool open, bool has_open);

    void* bus_ = nullptr;     // sd_bus*
    void* failed_ = nullptr;  // sd_bus_slot* of the LaunchFailed match
    void* props_ = nullptr;   // sd_bus_slot* of the PropertiesChanged match
    void* changed_ = nullptr; // sd_bus_slot* of the Changed match
    shell_link_sink sink_{};
    char shell_[64]{};
    char notice_[lx::shell::k_launch_notice_max]{};
    bool launcher_open_ = false;
    bool discovering_ = false;
    std::int64_t last_discover_ns_ = 0;
    /// The bell at the last GetState and its history (member storage — the history menu
    /// builds from it at click time, §3.5's fixed table; the server clamps the wire at
    /// k_notify_history_max, the parse keeps the same cap).
    lx::shell::shell_notify_state bell_{};
    lx::shell::shell_notify_entry history_[lx::shell::k_notify_history_max]{};
    unsigned history_n_ = 0;
    /// A Changed (or a freshly discovered shell) asks for a refetch: drained at the end
    /// of process(), outside the signal callbacks, so the synchronous GetState never
    /// re-enters a dispatch.
    bool bell_dirty_ = false;
};

} // namespace lx::panel
