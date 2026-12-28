module;

// The systemd user session around the compositor (design-session-and-wm S.3, S.4, S.9):
// the sd_notify protocol to the service manager (READY, RELOADING, STOPPING, STATUS and the
// watchdog), and the session environment exported to the user manager and to D-Bus
// activation, and unset again at the end. Declarations only; the bodies are in
// user_session.cpp. No sd-bus or sd-event type crosses this interface (`void*`).

import lx.foundation;

#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
#include <systemd/sd-event.h>
#endif

export module lx.session:user_session;

import std;

export namespace lx::session {

/// The sd_notify(3) protocol. Every call is a no-op when the process was not started by a
/// service manager that listens ($NOTIFY_SOCKET unset). One datagram each, non-blocking.
struct service_notifier {
    /// $NOTIFY_SOCKET is set: a manager waits for READY.
    [[nodiscard]] static bool listening();
    /// READY=1 with STATUS=`status` (null: none).
    static void ready(const char* status);
    /// RELOADING=1 with MONOTONIC_USEC (what Type=notify-reload requires), then READY when
    /// the reload is done.
    static void reloading(const char* status);
    /// STOPPING=1: a logout started; the manager shows "deactivating" from here on.
    static void stopping(const char* status);
    static void status(const char* status);
    /// The watchdog interval systemd expects pings within (WatchdogSec=), in µs; 0 off.
    [[nodiscard]] static unsigned long long watchdog_usec();
    /// WATCHDOG=1.
    static void watchdog_ping();
};

/// RLIMIT_NOFILE. A display server holds several descriptors per client (the connection,
/// dma-buf planes, sync files, keymaps, data offers), and the soft limit a systemd user
/// service starts with is 1024 (DefaultLimitNOFILESoft): the server cannot accept the next
/// client long before the hard limit. `raise` lifts the soft limit to the hard one for this
/// process; `restore_in_child` puts back the limit it started with in a child between fork
/// and exec, so a program that still uses select(2) is not handed descriptors >= 1024.
struct fd_limit {
    struct change {
        unsigned long long before = 0; ///< soft limit the process started with
        unsigned long long after = 0;  ///< soft limit now (the hard limit once raised)
    };
    /// Raises the soft limit to the hard limit and remembers the one the process started
    /// with. Call once at start-up, before any thread or child exists; a second call
    /// answers the same `before`.
    [[nodiscard]] static lx::result<change> raise();
    /// The soft limit `raise` started from, back on this process. Between fork and exec
    /// (async-signal-safe: one setrlimit); a no-op when `raise` did not change it.
    static void restore_in_child() noexcept;
};

/// The session environment on the user bus: org.freedesktop.systemd1.Manager.SetEnvironment
/// and UnsetEnvironment, and org.freedesktop.DBus.UpdateActivationEnvironment. UI affinity.
/// The bus is attached to an sd-event loop the caller owns (the control socket's), so its
/// replies are dispatched with that loop's fd and nothing here blocks except `unset_now`.
class user_environment {
public:
    user_environment() = default;
    ~user_environment();
    user_environment(const user_environment&) = delete;
    user_environment& operator=(const user_environment&) = delete;

    /// Connects to the user bus (a local socket; authentication completes asynchronously)
    /// and attaches it to `sd_event` (an `sd_event*`).
    [[nodiscard]] lx::result<void> open(void* sd_event);
    [[nodiscard]] bool is_open() const { return bus_ != nullptr; }

    /// Exports `assignments` ("NAME=value") to the user manager and to D-Bus activation,
    /// asynchronously. `done(user, ok)` runs once both calls answered (ok: the manager
    /// accepted it) or after `timeout_ms` — from inside the event loop's dispatch.
    /// Names are remembered for `unset_now`. One export at a time.
    [[nodiscard]] lx::result<void> export_async(std::span<const std::string_view> assignments,
                                                unsigned timeout_ms,
                                                void (*done)(void* user, bool ok), void* user);
    /// The last export was accepted by the user manager.
    [[nodiscard]] bool exported() const { return exported_; }
    /// An export was sent and has not been answered yet (the manager may still apply it).
    [[nodiscard]] bool export_pending() const { return pending_ > 0; }
    /// UnsetEnvironment of every name exported, synchronously within `timeout_ms` (at
    /// teardown, when nothing else runs). The D-Bus activation environment cannot be unset
    /// (dbus-broker has no such call); the user manager's is what systemd-activated D-Bus
    /// services start with.
    void unset_now(unsigned timeout_ms);

    /// Detaches from the event loop and closes the bus (before the loop is destroyed).
    void close();

    /// Internal: one of the two export calls answered (the sd-bus reply handlers).
    void reply_arrived(bool manager, bool ok);

private:

    void* bus_ = nullptr;
    void* set_slot_ = nullptr;
    void* activation_slot_ = nullptr;
    unsigned pending_ = 0;
    bool manager_ok_ = false;
    bool exported_ = false;
    void (*done_)(void*, bool) = nullptr;
    void* done_user_ = nullptr;
    static constexpr unsigned k_max_names = 16;
    std::inplace_vector<std::array<char, 64>, k_max_names> names_{};
};

} // namespace lx::session

namespace lx::session {

// ── sd_notify ────────────────────────────────────────────────────────────────

bool service_notifier::listening() {
    const char* s = std::getenv("NOTIFY_SOCKET");
    return s && *s;
}

namespace {
#ifdef LUMEN_HAS_LOGIND
void notify_with_status(const char* head, const char* status) {
    char msg[320];
    if (status && *status)
        *std::format_to_n(msg, sizeof(msg) - 1, "{}\nSTATUS={}", head, status).out = '\0';
    else
        *std::format_to_n(msg, sizeof(msg) - 1, "{}", head).out = '\0';
    (void)sd_notify(0, msg);
}
#endif
} // namespace

void service_notifier::ready(const char* status) {
#ifdef LUMEN_HAS_LOGIND
    notify_with_status("READY=1", status);
#else
    (void)status;
#endif
}

void service_notifier::reloading(const char* status) {
#ifdef LUMEN_HAS_LOGIND
    // Type=notify-reload: RELOADING=1 must carry the CLOCK_MONOTONIC time of the reload,
    // so the manager can tell this reload's READY from an earlier one.
    timespec ts{};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    char head[96];
    *std::format_to_n(head, sizeof(head) - 1, "RELOADING=1\nMONOTONIC_USEC={}",
                      static_cast<unsigned long long>(ts.tv_sec) * 1'000'000ull +
                          static_cast<unsigned long long>(ts.tv_nsec) / 1000ull).out = '\0';
    notify_with_status(head, status);
#else
    (void)status;
#endif
}

void service_notifier::stopping(const char* status) {
#ifdef LUMEN_HAS_LOGIND
    notify_with_status("STOPPING=1", status);
#else
    (void)status;
#endif
}

void service_notifier::status(const char* status) {
#ifdef LUMEN_HAS_LOGIND
    if (!status)
        return;
    char msg[288];
    *std::format_to_n(msg, sizeof(msg) - 1, "STATUS={}", status).out = '\0';
    (void)sd_notify(0, msg);
#else
    (void)status;
#endif
}

unsigned long long service_notifier::watchdog_usec() {
#ifdef LUMEN_HAS_LOGIND
    std::uint64_t usec = 0;
    if (sd_watchdog_enabled(0, &usec) > 0)
        return usec;
#endif
    return 0;
}

void service_notifier::watchdog_ping() {
#ifdef LUMEN_HAS_LOGIND
    (void)sd_notify(0, "WATCHDOG=1");
#endif
}

// ── RLIMIT_NOFILE ────────────────────────────────────────────────────────────

namespace {
// Written once by `raise` before any child exists; read after fork, where only the
// async-signal-safe setrlimit may run.
rlimit g_nofile_start{};
bool g_nofile_raised = false;
} // namespace

lx::result<fd_limit::change> fd_limit::raise() {
    if (g_nofile_raised)
        return change{g_nofile_start.rlim_cur, g_nofile_start.rlim_max};
    rlimit lim{};
    if (::getrlimit(RLIMIT_NOFILE, &lim) != 0)
        return lx::make_error(lx::io_err::permission_denied, "getrlimit(RLIMIT_NOFILE) failed");
    // Linux caps the hard limit at fs.nr_open, so it is never RLIM_INFINITY here.
    if (lim.rlim_cur >= lim.rlim_max)
        return change{lim.rlim_cur, lim.rlim_cur};
    const rlimit start = lim;
    lim.rlim_cur = lim.rlim_max;
    if (::setrlimit(RLIMIT_NOFILE, &lim) != 0)
        return lx::make_error(lx::io_err::permission_denied, "setrlimit(RLIMIT_NOFILE) failed");
    g_nofile_start = start;
    g_nofile_raised = true;
    return change{start.rlim_cur, lim.rlim_cur};
}

void fd_limit::restore_in_child() noexcept {
    if (g_nofile_raised)
        (void)::setrlimit(RLIMIT_NOFILE, &g_nofile_start);
}

// ── The session environment ──────────────────────────────────────────────────

user_environment::~user_environment() { close(); }

#ifdef LUMEN_HAS_LOGIND
namespace {

int on_set_reply(sd_bus_message* m, void* user, sd_bus_error*) {
    static_cast<user_environment*>(user)->reply_arrived(true, !sd_bus_message_is_method_error(m, nullptr));
    return 1;
}

int on_activation_reply(sd_bus_message* m, void* user, sd_bus_error*) {
    static_cast<user_environment*>(user)->reply_arrived(false, !sd_bus_message_is_method_error(m, nullptr));
    return 1;
}

} // namespace
#endif

lx::result<void> user_environment::open(void* event) {
#ifdef LUMEN_HAS_LOGIND
    if (bus_)
        return {};
    sd_bus* bus = nullptr;
    if (sd_bus_open_user_with_description(&bus, "lumen-session") < 0 || !bus)
        return lx::make_error(lx::io_err::not_found, "no user bus (DBUS_SESSION_BUS_ADDRESS)");
    if (event && sd_bus_attach_event(bus, static_cast<sd_event*>(event), 0) < 0) {
        sd_bus_unref(bus);
        return lx::make_error(lx::io_err::broken_pipe, "user bus: cannot attach to the loop");
    }
    bus_ = bus;
    return {};
#else
    (void)event;
    return lx::not_implemented("lx::session::user_environment::open");
#endif
}

lx::result<void> user_environment::export_async(std::span<const std::string_view> assignments,
                                                unsigned timeout_ms,
                                                void (*done)(void* user, bool ok), void* user) {
#ifdef LUMEN_HAS_LOGIND
    auto* bus = static_cast<sd_bus*>(bus_);
    if (!bus)
        return lx::make_error(lx::io_err::not_found, "user bus not open");
    if (pending_ != 0)
        return lx::invalid_argument("an environment export is already in flight");
    if (assignments.empty() || assignments.size() > k_max_names)
        return lx::invalid_argument("bad environment export size");

    // Names accumulate across exports (a configuration reload re-exports XCURSOR_*): every
    // one is unset at the end.
    sd_bus_message* set = nullptr;
    sd_bus_message* act = nullptr;
    int r = sd_bus_message_new_method_call(bus, &set, "org.freedesktop.systemd1",
                                           "/org/freedesktop/systemd1",
                                           "org.freedesktop.systemd1.Manager", "SetEnvironment");
    if (r >= 0)
        r = sd_bus_message_new_method_call(bus, &act, "org.freedesktop.DBus",
                                           "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                           "UpdateActivationEnvironment");
    if (r >= 0)
        r = sd_bus_message_open_container(set, 'a', "s");
    if (r >= 0)
        r = sd_bus_message_open_container(act, 'a', "{ss}");
    char kv[512];
    for (std::size_t i = 0; r >= 0 && i < assignments.size(); ++i) {
        const std::string_view a = assignments[i];
        const auto eq = a.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq >= 63 || a.size() >= sizeof(kv)) {
            r = -EINVAL;
            break;
        }
        std::memcpy(kv, a.data(), a.size());
        kv[a.size()] = '\0';
        std::array<char, 64> name{};
        std::memcpy(name.data(), a.data(), eq);
        if (std::ranges::find(names_, name) == names_.end())
            (void)names_.try_push_back(name);
        r = sd_bus_message_append(set, "s", kv);
        if (r >= 0) {
            kv[eq] = '\0';
            r = sd_bus_message_append(act, "{ss}", kv, kv + eq + 1);
        }
    }
    if (r >= 0)
        r = sd_bus_message_close_container(set);
    if (r >= 0)
        r = sd_bus_message_close_container(act);
    const std::uint64_t usec = static_cast<std::uint64_t>(timeout_ms) * 1000ull;
    sd_bus_slot* s1 = nullptr;
    sd_bus_slot* s2 = nullptr;
    if (r >= 0)
        r = sd_bus_call_async(bus, &s1, set, &on_set_reply, this, usec);
    if (r >= 0 && sd_bus_call_async(bus, &s2, act, &on_activation_reply, this, usec) < 0)
        s2 = nullptr; // the manager's environment is the one that counts; go on without
    sd_bus_message_unref(set);
    sd_bus_message_unref(act);
    if (r < 0) {
        if (s1)
            sd_bus_slot_unref(s1);
        return lx::make_error(lx::io_err::broken_pipe, "SetEnvironment could not be sent");
    }
    set_slot_ = s1;
    activation_slot_ = s2;
    pending_ = s2 ? 2u : 1u;
    manager_ok_ = false;
    exported_ = false;
    done_ = done;
    done_user_ = user;
    return {};
#else
    (void)assignments;
    (void)timeout_ms;
    (void)done;
    (void)user;
    return lx::not_implemented("lx::session::user_environment::export_async");
#endif
}

void user_environment::reply_arrived(bool manager, bool ok) {
#ifdef LUMEN_HAS_LOGIND
    // The slot fired; drop our reference (sd-bus already disconnected it from the call).
    void*& slot = manager ? set_slot_ : activation_slot_;
    if (slot) {
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(slot));
        slot = nullptr;
    }
#endif
    if (manager)
        manager_ok_ = ok;
    if (pending_ > 0 && --pending_ == 0) {
        exported_ = manager_ok_;
        if (auto* done = std::exchange(done_, nullptr))
            done(done_user_, manager_ok_);
    }
}

void user_environment::unset_now(unsigned timeout_ms) {
#ifdef LUMEN_HAS_LOGIND
    auto* bus = static_cast<sd_bus*>(bus_);
    if (!bus || names_.empty())
        return;
    sd_bus_message* m = nullptr;
    int r = sd_bus_message_new_method_call(bus, &m, "org.freedesktop.systemd1",
                                           "/org/freedesktop/systemd1",
                                           "org.freedesktop.systemd1.Manager", "UnsetEnvironment");
    if (r >= 0)
        r = sd_bus_message_open_container(m, 'a', "s");
    for (const auto& n : names_)
        if (r >= 0)
            r = sd_bus_message_append(m, "s", n.data());
    if (r >= 0)
        r = sd_bus_message_close_container(m);
    if (r >= 0) {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        (void)sd_bus_call(bus, m, static_cast<std::uint64_t>(timeout_ms) * 1000ull, &err, nullptr);
        sd_bus_error_free(&err);
    }
    sd_bus_message_unref(m);
    names_.clear();
    exported_ = false;
#else
    (void)timeout_ms;
#endif
}

void user_environment::close() {
#ifdef LUMEN_HAS_LOGIND
    for (void** s : {&set_slot_, &activation_slot_}) {
        if (*s)
            sd_bus_slot_unref(static_cast<sd_bus_slot*>(*s));
        *s = nullptr;
    }
    if (auto* bus = static_cast<sd_bus*>(bus_)) {
        (void)sd_bus_flush(bus);
        (void)sd_bus_detach_event(bus);
        sd_bus_flush_close_unref(bus);
    }
#endif
    bus_ = nullptr;
    pending_ = 0;
    done_ = nullptr;
}

} // namespace lx::session
