module;

// lx.shell.panel:shell_link — the panel's D-Bus client of the shell (ADR-014 §5.3, §5.2):
// the launcher and the bell over `io.lumen.Shell` at `/io/lumen/Shell` on the user bus.
// The interface has no well-known name — clients talk to the shell's unique name — so the
// link discovers the shell once per bus owner: ListNames, then Introspect at the object
// path on every unique name (a session has dozens; the probe is one call each, done once).
// With the shell found, the link reads LauncherOpen and LaunchNotice, fetches the bell's
// GetState, subscribes LaunchFailed, Changed and PropertiesChanged, and serves the strip's
// requests: ToggleLauncher (the Apps button), LaunchSettings (the calendar's Settings
// button — the settings application through the shell's launcher), SetPointerOutput
// (the output the pointer was last on — where the launcher opens when no window is
// focused), SetDnd (the bell's middle click, KDE's gesture), ClearHistory, Forget and
// Invoke (a history row's action —
// `token` is the caller's, minted on its own click; §3.4). A Changed signal refetches the
// bell's state; the shell restarting re-discovers on the next signal by interface match
// and refetches. Without sd-bus, the whole link is absent (not_implemented at attach).

import lx.foundation;
import lx.shell.shared;

#ifdef LUMEN_HAS_LOGIND
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <systemd/sd-bus.h>
#endif

export module lx.shell.panel:shell_link;

import std;

import lx.trace;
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

namespace {

#ifdef LUMEN_HAS_LOGIND
constexpr lx::trace::category log_link{"panel.link"};

[[nodiscard]] bool unique_name(const char* n) {
    return n && n[0] == ':';
}

[[nodiscard]] std::int64_t now_mono_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000ll + ts.tv_nsec;
}

template <std::size_t N>
void copy_bounded(char (&dst)[N], const char* src) {
    const auto r = std::format_to_n(dst, N - 1, "{}", src ? src : "");
    *r.out = '\0';
}

constexpr std::int64_t k_discover_cooldown_ns = 5'000'000'000ll;

/// One discovery probe's wait: a local-bus peer answers Introspect in microseconds, and
/// a peer that never answers must not hold the strip's thread for sd-bus's 25 s default
/// (a real session bus can carry several such peers — the dev notebook's carries four,
/// which froze the loop ~125 s on the first scan before the bound).
constexpr std::uint64_t k_probe_timeout_us = 50'000;

/// The interface's method calls wait no longer for a reply than the discovery probes do
/// (the same bound): a local-bus round trip answers in microseconds, and a
/// wedged-but-connected shell must not hold the strip's thread for sd-bus's 25 s default
/// — three of the bell's members run straight from a click, and GetState runs inside
/// process()'s drain.
constexpr std::uint64_t k_call_timeout_us = k_probe_timeout_us;

/// Introspect `sender` at the shell's object path under the probe timeout. Null when the
/// peer does not answer in time or keeps no object there (the error is freed here).
[[nodiscard]] sd_bus_message* introspect_shell(sd_bus* bus, const char* sender) {
    sd_bus_message* m = nullptr;
    if (sd_bus_message_new_method_call(bus, &m, sender, lx::shell::k_shell_path,
                                       "org.freedesktop.DBus.Introspectable", "Introspect") < 0)
        return nullptr;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message* reply = nullptr;
    const int r = sd_bus_call(bus, m, k_probe_timeout_us, &err, &reply);
    sd_bus_message_unref(m);
    sd_bus_error_free(&err);
    if (r < 0) {
        if (reply)
            sd_bus_message_unref(reply);
        return nullptr;
    }
    return reply;
}

/// One method call on the shell under the bounded reply wait: builds the message,
/// appends `types`/… and waits k_call_timeout_us for the answer (see above). Null on a
/// failed build or call — `err` (the caller's, freed by its error_guard) carries why;
/// none of the interface's members read a reply body.
[[nodiscard]] sd_bus_message* call_shell(sd_bus* bus, const char* destination, sd_bus_error* err,
                                         const char* member, const char* types, ...) {
    va_list ap;
    va_start(ap, types);
    sd_bus_message* m = nullptr;
    const bool built = sd_bus_message_new_method_call(bus, &m, destination, lx::shell::k_shell_path,
                                                      lx::shell::k_shell_interface, member) >= 0 &&
                       sd_bus_message_appendv(m, types, ap) >= 0;
    va_end(ap);
    if (!built) {
        if (m)
            sd_bus_message_unref(m);
        return nullptr;
    }
    sd_bus_message* reply = nullptr;
    const int r = sd_bus_call(bus, m, k_call_timeout_us, err, &reply);
    sd_bus_message_unref(m);
    if (r < 0) {
        if (reply)
            sd_bus_message_unref(reply);
        return nullptr;
    }
    return reply;
}

/// sd_bus_error_free's cleanup for early returns.
struct error_guard {
    sd_bus_error err{};
    ~error_guard() { sd_bus_error_free(&err); }
};
#endif

} // namespace

#ifdef LUMEN_HAS_LOGIND

namespace lx::panel {

struct link_events {
    /// LaunchFailed(id, name, message): the notice text the strip shows.
    static int on_failed(sd_bus_message* m, void* user, sd_bus_error*) {
        auto& link = *static_cast<shell_link*>(user);
        if (!link.accept_sender(sd_bus_message_get_sender(m)))
            return 0;
        const char *id = nullptr, *name = nullptr, *message = nullptr;
        if (sd_bus_message_read(m, "sss", &id, &name, &message) < 0)
            return 0;
        link.handle_launch_failed(id, name, message);
        return 0;
    }

    /// Changed: the bell's state moved (popups, history, unread, dnd) — a refetch is due.
    /// The GetState runs after the dispatch loop (process()'s drain), not re-entrant.
    static int on_changed(sd_bus_message* m, void* user, sd_bus_error*) {
        auto& link = *static_cast<shell_link*>(user);
        if (!link.accept_sender(sd_bus_message_get_sender(m)))
            return 0;
        link.bell_dirty_ = true;
        return 0;
    }

    /// PropertiesChanged(interface, changed{sv}, invalidated{as}): LauncherOpen.
    static int on_props(sd_bus_message* m, void* user, sd_bus_error*) {
        auto& link = *static_cast<shell_link*>(user);
        if (!link.accept_sender(sd_bus_message_get_sender(m)))
            return 0;
        const char* interface = nullptr;
        if (sd_bus_message_read(m, "s", &interface) < 0)
            return 0;
        // The announcing interface rides in the body, and a peer may serve several at
        // one object path: another interface's "LauncherOpen" is not the launcher's.
        // The match on io.lumen.Shell decides whether the dict is read at all.
        if (!interface || std::strcmp(interface, lx::shell::k_shell_interface) != 0)
            return 0;
        bool has_open = false;
        bool open = false;
        if (sd_bus_message_enter_container(m, SD_BUS_TYPE_ARRAY, "{sv}") >= 0) {
            for (;;) {
                if (sd_bus_message_peek_type(m, nullptr, nullptr) == 0)
                    break;
                if (sd_bus_message_enter_container(m, SD_BUS_TYPE_DICT_ENTRY, "sv") < 0)
                    break;
                const char* member = nullptr;
                if (sd_bus_message_read(m, "s", &member) < 0)
                    break;
                if (std::strcmp(member, "LauncherOpen") == 0) {
                    const char* type = nullptr;
                    sd_bus_message_peek_type(m, nullptr, &type);
                    if (type && type[0] == 'b' &&
                        sd_bus_message_enter_container(m, SD_BUS_TYPE_VARIANT, "b") >= 0) {
                        int v = 0;
                        if (sd_bus_message_read(m, "b", &v) >= 0) {
                            has_open = true;
                            open = v != 0;
                        }
                        sd_bus_message_exit_container(m);
                    }
                } else {
                    sd_bus_message_skip(m, "v");
                }
                sd_bus_message_exit_container(m);
            }
            sd_bus_message_exit_container(m);
        }
        link.handle_properties_changed("LauncherOpen", open, has_open);
        return 0;
    }
};

bool shell_link::accept_sender(const char* sender) {
    if (!unique_name(sender))
        return false;
    if (shell_[0])
        return std::strcmp(sender, shell_) == 0;
    if (!bus_)
        return false;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    sd_bus_message* intro = introspect_shell(bus, sender);
    bool ok = false;
    if (intro) {
        const char* xml = nullptr;
        if (sd_bus_message_read(intro, "s", &xml) >= 0 && xml &&
            std::strstr(xml, "interface name=\"io.lumen.Shell\"")) {
            copy_bounded(shell_, sender);
            ok = true;
            // A shell met on a signal (the link's first, or a restart's): its bell state
            // is a fresh client's unknown — one refetch, drained outside this dispatch.
            bell_dirty_ = true;
        }
        sd_bus_message_unref(intro);
    }
    return ok;
}

bool shell_link::discover() {
    if (discovering_)
        return false;
    last_discover_ns_ = now_mono_ns();
    discovering_ = true;
    struct clear {
        shell_link* l;
        ~clear() { l->discovering_ = false; }
    } guard{this};
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = nullptr;
    if (sd_bus_call_method(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                           "org.freedesktop.DBus", "ListNames", &e.err, &reply, "") < 0)
        return false;
    const char* name = nullptr;
    bool found = false;
    sd_bus_message_enter_container(reply, SD_BUS_TYPE_ARRAY, "s");
    while (sd_bus_message_read(reply, "s", &name) > 0) {
        if (!unique_name(name))
            continue;
        // One probe per unique name: the interface serves io.lumen.Shell at the path.
        sd_bus_message* intro = introspect_shell(bus, name);
        if (intro) {
            const char* xml = nullptr;
            if (sd_bus_message_read(intro, "s", &xml) >= 0 && xml &&
                std::strstr(xml, "interface name=\"io.lumen.Shell\"")) {
                copy_bounded(shell_, name);
                found = true;
            }
            sd_bus_message_unref(intro);
        }
        if (found)
            break;
    }
    sd_bus_message_exit_container(reply);
    sd_bus_message_unref(reply);
    return found;
}

void shell_link::subscribe() {
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    if (!failed_)
        sd_bus_match_signal(bus, reinterpret_cast<sd_bus_slot**>(&failed_), nullptr,
                            lx::shell::k_shell_path, lx::shell::k_shell_interface, "LaunchFailed",
                            &link_events::on_failed, this);
    if (!changed_)
        // The bell's refetch hint (§5.2): the shell emits it when the notification
        // model's revision moved; the link answers with one GetState per signal.
        sd_bus_match_signal(bus, reinterpret_cast<sd_bus_slot**>(&changed_), nullptr,
                            lx::shell::k_shell_path, lx::shell::k_shell_interface, "Changed",
                            &link_events::on_changed, this);
    if (!props_)
        // PropertiesChanged is announced on the D-Bus Properties interface — the header's
        // interface is org.freedesktop.DBus.Properties; the interface whose property
        // changed rides in the body (on_props reads it there). A match on io.lumen.Shell
        // never fires, and the launcher's open latch would go stale.
        sd_bus_match_signal(bus, reinterpret_cast<sd_bus_slot**>(&props_), nullptr,
                            lx::shell::k_shell_path, "org.freedesktop.DBus.Properties",
                            "PropertiesChanged", &link_events::on_props, this);
}

bool shell_link::attach(void* bus, shell_link_sink sink) {
    if (!bus)
        return false;
    if (bus_ && bus_ == bus)
        return true;
    detach();
    bus_ = bus;
    sink_ = sink;
    if (!discover()) {
        log_link.info("no shell on the user bus yet; the launcher link stays closed");
        bus_ = bus; // the matches may still catch the shell's first signal
        subscribe();
        return false;
    }
    subscribe();
    // The launcher's state and a live notice, as a fresh client would read them.
    sd_bus* b = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = nullptr;
    int v = 0;
    if (sd_bus_get_property(b, shell_, lx::shell::k_shell_path, lx::shell::k_shell_interface,
                            "LauncherOpen", &e.err, &reply, "b") >= 0 &&
        sd_bus_message_read(reply, "b", &v) >= 0) {
        launcher_open_ = v != 0;
        if (sink_.launcher_open)
            sink_.launcher_open(launcher_open_, sink_.user);
    }
    if (reply)
        sd_bus_message_unref(reply);
    reply = nullptr;
    sd_bus_error_free(&e.err);
    const char* notice = nullptr;
    if (sd_bus_get_property(b, shell_, lx::shell::k_shell_path, lx::shell::k_shell_interface,
                            "LaunchNotice", &e.err, &reply, "s") >= 0 &&
        sd_bus_message_read(reply, "s", &notice) >= 0 && notice && notice[0]) {
        copy_bounded(notice_, notice);
        if (sink_.launch_failed)
            sink_.launch_failed(notice_, sink_.user);
    }
    if (reply)
        sd_bus_message_unref(reply);
    // The bell's state: one GetState, as a fresh client's view (§5.2).
    refetch_state();
    log_link.info("launcher link open on {} launcher_open={}", shell_, launcher_open_ ? 1 : 0);
    return true;
}

void shell_link::detach() {
#ifdef LUMEN_HAS_LOGIND
    if (failed_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(failed_));
    if (props_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(props_));
    if (changed_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(changed_));
    failed_ = props_ = changed_ = nullptr;
#endif
    bus_ = nullptr;
    shell_[0] = '\0';
    notice_[0] = '\0';
    launcher_open_ = false;
    last_discover_ns_ = 0;
    bell_ = {};
    history_n_ = 0;
    bell_dirty_ = false;
}

shell_link::~shell_link() {
    detach();
}

bool shell_link::toggle_launcher() {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_)
        return false;
    if (!shell_[0]) {
        if (now_mono_ns() - last_discover_ns_ < k_discover_cooldown_ns || !discover())
            return false;
    }
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = nullptr;
    const int r =
        sd_bus_call_method(bus, shell_, lx::shell::k_shell_path, lx::shell::k_shell_interface,
                           "ToggleLauncher", &e.err, &reply, "");
    if (reply)
        sd_bus_message_unref(reply);
    if (r < 0) {
        // The shell is gone (its restart re-discovers on the next signal): forget it.
        log_link.warn("ToggleLauncher failed: {}", e.err.message ? e.err.message : "bus error");
        shell_[0] = '\0';
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool shell_link::launch_settings(unsigned serial) {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_)
        return false;
    if (!shell_[0]) {
        if (now_mono_ns() - last_discover_ns_ < k_discover_cooldown_ns || !discover())
            return false;
    }
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = nullptr;
    const int r =
        sd_bus_call_method(bus, shell_, lx::shell::k_shell_path, lx::shell::k_shell_interface,
                           "LaunchSettings", &e.err, &reply, "u", serial);
    if (reply)
        sd_bus_message_unref(reply);
    if (r < 0) {
        // The shell is gone (its restart re-discovers on the next signal): forget it —
        // the calendar's next Settings click re-discovers. The refusal itself (no
        // settings entry, the launch failed) is the shell's notice, not a wire error.
        log_link.warn("LaunchSettings failed: {}", e.err.message ? e.err.message : "bus error");
        shell_[0] = '\0';
        return false;
    }
    return true;
#else
    static_cast<void>(serial);
    return false;
#endif
}

void shell_link::set_pointer_output(const char* output) {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_ || !shell_[0])
        return;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = nullptr;
    if (sd_bus_call_method(bus, shell_, lx::shell::k_shell_path, lx::shell::k_shell_interface,
                           "SetPointerOutput", &e.err, &reply, "s", output ? output : "") < 0) {
        // Silent: the launcher opens on the focused window's output when this never
        // lands; a dead shell reports through the next ToggleLauncher instead.
    }
    if (reply)
        sd_bus_message_unref(reply);
#else
    static_cast<void>(output);
#endif
}

// ── §5.2: the bell's members ─────────────────────────────────────────────────

bool shell_link::set_dnd(bool on) {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_)
        return false;
    if (!shell_[0]) {
        if (now_mono_ns() - last_discover_ns_ < k_discover_cooldown_ns || !discover())
            return false;
    }
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = call_shell(bus, shell_, &e.err, "SetDnd", "b", on ? 1 : 0);
    if (!reply) {
        // The shell is gone (its restart re-discovers on the next signal): forget it.
        log_link.warn("SetDnd failed: {}", e.err.message ? e.err.message : "bus error");
        shell_[0] = '\0';
        return false;
    }
    sd_bus_message_unref(reply);
    return true;
#else
    static_cast<void>(on);
    return false;
#endif
}

void shell_link::clear_history() {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_ || !shell_[0])
        return;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    if (sd_bus_message* reply = call_shell(bus, shell_, &e.err, "ClearHistory", ""))
        sd_bus_message_unref(reply);
    // Silent: the menu's entry is best-effort; a dead shell shows through the next
    // Changed-less idle (the state stays what the last fetch brought).
#endif
}

void shell_link::forget(unsigned id) {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_ || !shell_[0])
        return;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    if (sd_bus_message* reply = call_shell(bus, shell_, &e.err, "Forget", "u", id))
        sd_bus_message_unref(reply);
    // Silent, as the clear: the row leaves at the next refetch or stays with a dead
    // shell's last state.
#else
    static_cast<void>(id);
#endif
}

void shell_link::invoke(unsigned id, const char* key, const char* token) {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_ || !shell_[0])
        return;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    // The refusal (closed entry, unknown key, gone sender) is the shell's silent
    // nothing — no reply difference, nothing emitted; the panel reads none of it.
    if (sd_bus_message* reply = call_shell(bus, shell_, &e.err, "Invoke", "uss", id, key ? key : "",
                                           token ? token : ""))
        sd_bus_message_unref(reply);
    // Silent, as the other fire-and-forget members: a dead shell's action dies with
    // the click's context (the entry it pointed at stays for the next fetch).
#else
    static_cast<void>(id);
    static_cast<void>(key);
    static_cast<void>(token);
#endif
}

unsigned shell_link::bell_history(lx::shell::shell_notify_entry* out, unsigned cap) const {
    const unsigned n = history_n_ < cap ? history_n_ : cap;
    for (unsigned i = 0; i < n; ++i)
        out[i] = history_[i];
    return n;
}

bool shell_link::refetch_state() {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_ || !shell_[0])
        return false;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    error_guard e;
    sd_bus_message* reply = call_shell(bus, shell_, &e.err, "GetState", "");
    if (!reply) {
        // The shell is gone (its restart re-discovers on the next signal): forget it.
        log_link.warn("GetState failed: {}", e.err.message ? e.err.message : "bus error");
        shell_[0] = '\0';
        return false;
    }
    int owned = 0, dnd = 0;
    unsigned unread = 0;
    bool ok = sd_bus_message_read(reply, "bbu", &owned, &dnd, &unread) >= 0;
    // The history, newest first, parsed into locals. The table keeps the wire's cap
    // (§3.5): the server clamps at k_notify_history_max and the parse drops anything
    // beyond — rows the menu's 24 (the panel's own cut) never miss, the oldest are its
    // overflow's. Nothing touches the cache until the whole reply parsed clean: the
    // cache is all-or-nothing (scalars and rows committed together) — a malformed reply
    // keeps its previous state entire, so the menu's rows can never disagree with the
    // indicator, and no row is written past a count that hides it.
    lx::shell::shell_notify_entry rows[lx::shell::k_notify_history_max]{};
    unsigned n = 0;
    if (ok) {
        if (sd_bus_message_enter_container(reply, SD_BUS_TYPE_ARRAY, "(uxssb)") >= 0) {
            while (n < lx::shell::k_notify_history_max &&
                   sd_bus_message_peek_type(reply, nullptr, nullptr) != 0) {
                std::uint32_t id = 0;
                std::int64_t at = 0;
                const char *app = nullptr, *summary = nullptr;
                int actions = 0;
                if (sd_bus_message_read(reply, "(uxssb)", &id, &at, &app, &summary, &actions) < 0) {
                    ok = false;
                    break;
                }
                lx::shell::shell_notify_entry& row = rows[n++];
                row.id = id;
                row.at = at;
                copy_bounded(row.application, app);
                copy_bounded(row.summary, summary);
                row.has_actions = actions != 0;
            }
            sd_bus_message_exit_container(reply);
        } else {
            ok = false; // not GetState's shape at all: the previous state stays
        }
    }
    sd_bus_message_unref(reply);
    if (!ok) {
        log_link.warn("GetState: malformed reply; the bell keeps its previous state");
        return false;
    }
    bell_ = {owned != 0, dnd != 0, unread};
    for (unsigned i = 0; i < n; ++i)
        history_[i] = rows[i];
    history_n_ = n;
    // The fetch's line (debug, as the shell's own Changed emission): the smokes' and the
    // opt-in probe's parseable bell state — one per fetch, never per frame.
    log_link.debug("bell state: owned={} dnd={} unread={} rows={}", bell_.owned ? 1 : 0,
                   bell_.dnd ? 1 : 0, bell_.unread, history_n_);
    if (sink_.bell_changed)
        sink_.bell_changed(sink_.user);
    return true;
#else
    return false;
#endif
}

void shell_link::process() {
#ifdef LUMEN_HAS_LOGIND
    if (!bus_)
        return;
    sd_bus* bus = static_cast<sd_bus*>(bus_);
    for (;;) {
        const int r = sd_bus_process(bus, nullptr);
        if (r <= 0)
            break;
    }
    if (sd_bus_get_events(bus) < 0) {
        // The connection broke: every slot of it is gone (the app re-attaches later).
        log_link.warn("the user bus connection broke; the launcher link closes");
        detach();
        return;
    }
    // The refetch a Changed (or a freshly discovered shell) asked for, outside the
    // signal callbacks — the synchronous GetState must not re-enter a dispatch.
    if (bell_dirty_) {
        bell_dirty_ = false;
        refetch_state();
    }
#endif
}

void shell_link::handle_launch_failed(const char* id, const char* name, const char* message) {
    // The launcher's opening drops only the strip's notice row; the text is the shell's
    // report ("LaunchFailed: message" when it did not send one).
    (void)id;
    copy_bounded(notice_,
                 message && message[0] ? message : (name && name[0] ? name : "launch failed"));
    if (sink_.launch_failed)
        sink_.launch_failed(notice_, sink_.user);
}

void shell_link::handle_properties_changed(const char*, bool open, bool has_open) {
    if (!has_open)
        return;
    launcher_open_ = open;
    if (sink_.launcher_open)
        sink_.launcher_open(open, sink_.user);
}

} // namespace lx::panel

#else // !LUMEN_HAS_LOGIND

namespace lx::panel {

bool shell_link::attach(void* bus, shell_link_sink sink) {
    static_cast<void>(bus);
    static_cast<void>(sink);
    return false;
}
void shell_link::detach() {}
shell_link::~shell_link() = default;
bool shell_link::toggle_launcher() {
    return false;
}
void shell_link::set_pointer_output(const char*) {}
bool shell_link::set_dnd(bool) {
    return false;
}
void shell_link::clear_history() {}
void shell_link::forget(unsigned) {}
void shell_link::invoke(unsigned, const char*, const char*) {}
unsigned shell_link::bell_history(lx::shell::shell_notify_entry*, unsigned) const {
    return 0;
}
bool shell_link::refetch_state() {
    return false;
}
void shell_link::process() {}
bool shell_link::discover() {
    return false;
}
bool shell_link::accept_sender(const char*) {
    return false;
}
void shell_link::subscribe() {}
void shell_link::handle_launch_failed(const char*, const char*, const char*) {}
void shell_link::handle_properties_changed(const char*, bool, bool) {}

} // namespace lx::panel

#endif // LUMEN_HAS_LOGIND
