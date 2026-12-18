// lumen-settings' Varlink client (ADR-013 Phase G): GetVersion and GetHealth over the
// compositor's control socket, polled on a worker thread and posted to the UI strand —
// the same trust model as lumen-ctl (the session's own UID, socket 0600), used for display.
//
// The reply JSON gets a small recursive-descent reader (varlink replies are JSON; the
// health object is the one schema this reads). No connection: a stale snapshot keeps
// showing with a "compositor unreachable" note — the app's file editing never depends on
// this.
module;
#include <errno.h>
#ifdef LUMEN_SETTINGS_HAS_VARLINK
#include <systemd/sd-bus.h>
#include <systemd/sd-varlink.h>
#endif

export module lumen.settings_ui:ipc;

import std;
import lx.foundation;
import lx.runtime;
import lx.trace;

export namespace settings {

/// One poll's result, as the Session pane shows it.
struct health_snapshot {
    bool ok = false;               ///< the last poll answered
    bool attempted = false;        ///< a poll ran at all
    std::string version_line;      /// "0.3.0 · zlm_shell v7 · vulkan"
    std::string level_line;        /// "health: ok (degraded, critical …)"
    std::string parts_line;        /// "wayland ok · display ok · graphics ok · …"
    std::string memory_line;       /// "memory: normal · rss 19 MiB · staging 1/64 MiB"
    std::string config_line;       /// "config generation 12 · 0 errors · 2 warnings"
    std::string devices_line;      /// the input devices, one per line
    std::string note;              /// empty, or why the last poll failed
};

/// Polls the compositor's control socket every 2 s on `worker`'s thread; each fresh
/// snapshot lands on the UI strand through `deliver`. `stop_ipc` joins. Null socket or a
/// failed start: `deliver` gets one snapshot with `note` set.
void start_ipc(const char* socket_path, std::function<void(const health_snapshot&)> deliver);
void stop_ipc();

/// Drives `lumen-panel.service` on the user systemd manager after `[panel] enable` is
/// written to config.toml (ADR-014 4.2 addendum): reloads the compositor's config over
/// Varlink first so the compositor's accepted bytes match the file (closing the debounce
/// race on re-enable and pushing `enable = false` immediately on disable), then calls
/// `org.freedesktop.systemd1.Manager.StartUnit` / `StopUnit` over sd-bus on the user bus
/// (chosen over spawning `systemctl`: `lumen-settings-ui` already links libsystemd, avoids
/// fork/exec/PATH, and matches `lx.session` and `lx.shell`). Runs on the IPC thread when
/// active so the UI thread never blocks. A re-enable reaches `StartUnit` only when that
/// reload answered `applied` (into stale accepted bytes a new panel reads
/// `enable = false` and exits); a disable always reaches `StopUnit`.
void set_panel_service(bool enable);

/// What the compositor's `Reload` established before a panel-service unit action. Fail
/// closed: only `applied` says the compositor's accepted config carries the file just
/// written.
enum class reload_outcome { no_socket, failed, not_applied, applied };

/// The panel-service action's two side effects, replaceable so a test can drive
/// `set_panel_service` without a compositor or a user bus: `reload` is the compositor's
/// Reload (`note` says why it did not apply), `unit` the `StartUnit` / `StopUnit` call.
/// The production senders are in place until this replaces them; a null restores its
/// production sender.
void set_panel_service_senders_for_test(reload_outcome (*reload)(std::string& note),
                                        void (*unit)(bool enable));

#ifdef LUMEN_SETTINGS_HAS_VARLINK
/// What a compositor `Reload` reply establishes — the read `reload_compositor` decides by,
/// exported for its pin. Fail closed: `applied` only for a boolean `applied` that is true;
/// `false`, a missing key or any other JSON type is `not_applied`, and `note` then says
/// which of the two it was (it is not written for `applied`).
[[nodiscard]] reload_outcome classify_reload_reply(sd_json_variant* reply, std::string& note);
#endif

} // namespace settings

// ── implementation ──────────────────────────────────────────────────────────────

namespace {

using namespace settings;

#ifdef LUMEN_SETTINGS_HAS_VARLINK

constexpr lx::trace::category log_ipc{"settings.ipc"};

/// The control socket's path (set once by start_ipc; the poll thread reads it).
std::string g_socket; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)
std::atomic<bool> g_running{false};
std::thread g_thread;
std::mutex g_panel_mu;
std::condition_variable g_panel_cv;
int g_panel_pending = -1; // -1 none, 0 stop, 1 start

/// The poll thread formats with plain string plumbing (`frame_format` is UI-thread).
template <typename... Args>
[[nodiscard]] std::string frame_line(std::string_view fmt, Args&&... args) {
    return std::vformat(fmt, std::make_format_args(args...));
}

[[nodiscard]] std::string_view level_word(std::string_view l) {
    return l == "degraded" ? "degraded" : l == "critical" ? "critical"
                                 : l == "unknown"        ? "unknown"
                                                         : "ok";
}

/// One connection for a whole poll. The replies and error ids of `sd_varlink_call` are
/// borrowed from the connection — valid until it is unreffed (and until its next call) —
/// so every reply is consumed before the next call, and the link outlives them all.
struct connection_guard {
    sd_varlink* link = nullptr;
    ~connection_guard() {
        if (link)
            sd_varlink_flush_close_unref(link);
    }
};

/// One Varlink call on `link`; the reply in `reply` is borrowed (see `connection_guard`).
/// False with `note` set when the call or the method failed.
[[nodiscard]] bool varlink_call(sd_varlink* link, const char* method,
                                sd_json_variant** reply, std::string& note) {
    const char* error_id = nullptr;
    const int c = sd_varlink_call(link, method, nullptr, reply, &error_id);
    if (c < 0) {
        note = std::string(method) + " failed (" +
               std::generic_category().message(-c) + ")";
        return false;
    }
    if (error_id) {
        // error_id is borrowed from the connection too: copy the text while it stands.
        note = std::string(method) + ": " + error_id;
        return false;
    }
    return true;
}

void fill_snapshot(health_snapshot& h) {
    h.attempted = true;
    connection_guard conn;
    const int r = sd_varlink_connect_address(&conn.link, g_socket.c_str());
    if (r < 0) {
        h.ok = false;
        h.note = std::string("cannot connect (") + std::generic_category().message(-r) + ")";
        return;
    }
    (void)sd_varlink_set_description(conn.link, "lumen-settings");
    (void)sd_varlink_set_relative_timeout(conn.link, 5'000'000);
    sd_varlink* link = conn.link;
    sd_json_variant* version_reply = nullptr;
    std::string note;
    if (!varlink_call(link, "io.lumen.Compositor.GetVersion", &version_reply, note)) {
        h.ok = false;
        h.note = note;
        return;
    }
    const auto field = [](sd_json_variant* v, const char* key) -> sd_json_variant* {
        return v ? sd_json_variant_by_key(v, key) : nullptr;
    };
    const auto str = [field](sd_json_variant* v, const char* key) {
        sd_json_variant* f = field(v, key);
        return f && sd_json_variant_is_string(f) ? std::string_view(sd_json_variant_string(f))
                                                 : std::string_view{};
    };
    const auto num = [field](sd_json_variant* v, const char* key) -> long long {
        sd_json_variant* f = field(v, key);
        if (f && sd_json_variant_is_integer(f))
            return sd_json_variant_integer(f);
        return f && sd_json_variant_is_unsigned(f)
                   ? static_cast<long long>(sd_json_variant_unsigned(f))
                   : 0ll;
    };
    h.version_line = frame_line("{} · zlm_shell v{} · {}", str(version_reply, "version"),
                                num(version_reply, "zlm_version"), str(version_reply, "backend"));

    sd_json_variant* health = nullptr;
    if (!varlink_call(link, "io.lumen.Compositor.GetHealth", &health, note)) {
        h.ok = true; // the version answered; health is the optional extra
        h.note = note;
        return;
    }
    if (sd_json_variant* l = sd_json_variant_by_key(health, "level"))
        h.level_line = std::string(
            "health: ") +
            std::string(level_word(sd_json_variant_is_string(l) ? sd_json_variant_string(l)
                                                               : "?"));
    static constexpr const char* k_parts[] = {"wayland",     "display", "graphics",
                                              "render",      "input",   "session",
                                              "presentation", "systemd"};
    std::string parts;
    const auto part_level = [&](const char* part) {
        sd_json_variant* p = sd_json_variant_by_key(health, part);
        sd_json_variant* l = p ? sd_json_variant_by_key(p, "level") : nullptr;
        return std::string(level_word(l && sd_json_variant_is_string(l)
                                          ? sd_json_variant_string(l)
                                          : "?"));
    };
    for (const char* part : k_parts) {
        if (!parts.empty())
            parts += " · ";
        parts += std::string(part) + " " + part_level(part);
    }
    h.parts_line = parts;
    if (sd_json_variant* mem = sd_json_variant_by_key(health, "memory")) {
        const auto mem_num = [&](const char* key) -> long long {
            sd_json_variant* f = sd_json_variant_by_key(mem, key);
            if (f && sd_json_variant_is_integer(f))
                return sd_json_variant_integer(f);
            return f && sd_json_variant_is_unsigned(f)
                       ? static_cast<long long>(sd_json_variant_unsigned(f))
                       : 0ll;
        };
        sd_json_variant* pressure = sd_json_variant_by_key(mem, "pressure");
        char buf[160];
        std::snprintf(buf, sizeof(buf), "memory: %s · rss %.0f MiB · staging %.0f/%.0f MiB",
                      pressure && sd_json_variant_is_string(pressure)
                          ? sd_json_variant_string(pressure)
                          : "?",
                      static_cast<double>(mem_num("rss_kib")) / 1024.0,
                      static_cast<double>(mem_num("staging_bytes")) / 1048576.0,
                      static_cast<double>(mem_num("staging_budget")) / 1048576.0);
        h.memory_line = buf;
    }
    char cfg[128];
    std::snprintf(cfg, sizeof(cfg), "config generation %lld · %lld errors · %lld warnings",
                  num(health, "config_generation"), num(health, "config_errors"),
                  num(health, "config_warnings"));
    h.config_line = cfg;

    // The input devices (the Input pane's device list; the compositor is the only one who
    // knows libinput's names). The last call on the connection: its reply is read before
    // the guard unrefs the link.
    sd_json_variant* dev_reply = nullptr;
    std::string dev_note;
    if (varlink_call(link, "io.lumen.Compositor.ListInputDevices", &dev_reply, dev_note)) {
        if (sd_json_variant* arr =
                dev_reply ? sd_json_variant_by_key(dev_reply, "devices") : nullptr;
            arr && sd_json_variant_is_array(arr)) {
            std::string list;
            const std::size_t n = sd_json_variant_elements(arr);
            for (std::size_t i = 0; i < n && i < 32; ++i) {
                sd_json_variant* e = sd_json_variant_by_index(arr, i);
                auto* name_f = sd_json_variant_by_key(e, "name");
                auto* kind_f = sd_json_variant_by_key(e, "kind");
                auto* kb = sd_json_variant_by_key(e, "keyboard");
                list += "· ";
                list += name_f && sd_json_variant_is_string(name_f)
                            ? sd_json_variant_string(name_f)
                            : "?";
                list += " (";
                list += kind_f && sd_json_variant_is_string(kind_f)
                            ? sd_json_variant_string(kind_f)
                            : "?";
                if (kb && sd_json_variant_boolean(kb))
                    list += " +keyboard";
                list += ")\n";
            }
            h.devices_line = std::move(list);
        }
    }
    h.ok = true;
    h.note.clear();
}

/// The compositor's `Reload`: its accepted config bytes then carry the `[panel] enable`
/// just written. `note` says why it did not for `failed` / `not_applied`; `no_socket` when
/// there is no control socket to ask. Fail closed: only a boolean `applied` counts.
[[nodiscard]] reload_outcome reload_compositor(std::string& note) {
    note.clear();
    if (g_socket.empty())
        return reload_outcome::no_socket;
    connection_guard conn;
    if (const int r = sd_varlink_connect_address(&conn.link, g_socket.c_str()); r < 0) {
        note = "cannot connect to the control socket: " + std::generic_category().message(-r);
        return reload_outcome::failed;
    }
    (void)sd_varlink_set_description(conn.link, "lumen-settings");
    (void)sd_varlink_set_relative_timeout(conn.link, 2'000'000);
    // The reply is borrowed from the connection (`connection_guard`): read it while it stands.
    sd_json_variant* reply = nullptr;
    if (!varlink_call(conn.link, "io.lumen.Compositor.Reload", &reply, note))
        return reload_outcome::failed;
    return classify_reload_reply(reply, note);
}

/// A re-enable starts the unit only once the compositor confirmed the reload: into its
/// stale accepted bytes (`enable = false`) a new panel exits cleanly and nothing restarts
/// it. A disable stops unconditionally — the file says `enable = false`, so a stopped
/// panel is the wanted end state whatever the reload did. With no control socket there is
/// nothing to confirm and the unit action runs directly.
[[nodiscard]] constexpr bool unit_action_allowed(bool enable, reload_outcome reload) {
    return !enable || reload == reload_outcome::no_socket || reload == reload_outcome::applied;
}

/// Drives `lumen-panel.service` directly through org.freedesktop.systemd1.Manager over
/// sd-bus on the user bus (chosen over spawning `systemctl`: libsystemd is already
/// linked, no fork/exec or PATH lookup, same convention as lx.session and lx.shell).
void drive_unit(bool enable) {
    sd_bus* bus = nullptr;
    if (const int r = sd_bus_open_user(&bus); r < 0 || !bus) {
        log_ipc.warn("panel service: cannot open user bus: {}",
                     std::generic_category().message(r < 0 ? -r : ENOENT));
        return;
    }
    struct bus_guard {
        sd_bus* b;
        ~bus_guard() { sd_bus_flush_close_unref(b); }
    } guard{bus};
    (void)sd_bus_set_method_call_timeout(bus, 2'000'000);

    const char* method = enable ? "StartUnit" : "StopUnit";
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message* reply = nullptr;
    const int r = sd_bus_call_method(bus, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                                     "org.freedesktop.systemd1.Manager", method, &err, &reply, "ss",
                                     "lumen-panel.service", "replace");
    if (r < 0) {
        log_ipc.warn("panel service: {} lumen-panel.service failed: {}", method,
                     err.message ? err.message : std::generic_category().message(-r).c_str());
    } else {
        log_ipc.info("panel service: {} lumen-panel.service queued", method);
    }
    if (reply)
        sd_bus_message_unref(reply);
    sd_bus_error_free(&err);
}

/// The panel-service action's side effects (`set_panel_service_senders_for_test`).
reload_outcome (*g_reload)(std::string& note) = &reload_compositor;
void (*g_unit)(bool enable) = &drive_unit;

void apply_panel_service_now(bool enable) {
    // Reload the compositor synchronously first so its accepted config bytes carry the
    // newly written `[panel] enable`: before StartUnit it closes the inotify debounce
    // race (a panel spawned into stale `enable = false` bytes exits 0 and is not
    // restarted), and on disable a non-systemd panel receives `enable = false` over
    // zlm_panel_v1 without waiting.
    std::string note;
    const reload_outcome reload = g_reload(note);
    if (!unit_action_allowed(enable, reload)) {
        // The compositor still serves the previous config, so a panel started now would
        // read `enable = false` and exit. The file is written: the compositor's inotify
        // debounce reload follows, but nothing restarts the panel after it.
        log_ipc.warn("panel service: StartUnit lumen-panel.service skipped — the compositor "
                     "reload before start did not apply ({}); it still serves the previous "
                     "config: the file is written and its inotify reload follows, but nothing "
                     "restarts the panel — toggle again or run `systemctl --user start "
                     "lumen-panel`",
                     note);
        return;
    }
    if (reload == reload_outcome::failed || reload == reload_outcome::not_applied)
        log_ipc.warn("panel service: compositor reload before stop did not apply ({}); StopUnit "
                     "runs anyway: the file says enable = false",
                     note);
    g_unit(enable);
}

#else // !LUMEN_SETTINGS_HAS_VARLINK

void fill_snapshot(health_snapshot& h) {
    h.attempted = true;
    h.note = "this build has no Varlink (no libsystemd >= 257)";
}

#endif // LUMEN_SETTINGS_HAS_VARLINK

} // namespace

export namespace settings {

#ifdef LUMEN_SETTINGS_HAS_VARLINK
void start_ipc(const char* socket_path, std::function<void(const health_snapshot&)> deliver) {
    if (!socket_path || !socket_path[0]) {
        health_snapshot h{};
        h.attempted = true;
        h.note = "no control socket (the compositor runs without one)";
        deliver(h);
        return;
    }
    g_socket = socket_path;
    bool expected = false;
    if (!g_running.compare_exchange_strong(expected, true))
        return;
    g_thread = std::thread([deliver = std::move(deliver)] {
        const auto drain_panel = [] {
            for (;;) {
                int req = -1;
                {
                    std::lock_guard lock{g_panel_mu};
                    req = std::exchange(g_panel_pending, -1);
                }
                if (req < 0)
                    break;
                apply_panel_service_now(req != 0);
            }
        };
        while (g_running.load(std::memory_order_relaxed)) {
            drain_panel();
            health_snapshot h;
            fill_snapshot(h);
            deliver(h);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            std::unique_lock lock{g_panel_mu};
            for (;;) {
                if (g_panel_pending >= 0) {
                    lock.unlock();
                    drain_panel();
                    lock.lock();
                    continue;
                }
                if (!g_running.load(std::memory_order_relaxed))
                    break;
                if (g_panel_cv.wait_until(lock, deadline) == std::cv_status::timeout)
                    break;
            }
        }
        drain_panel();
    });
}

void stop_ipc() {
    {
        std::lock_guard lock{g_panel_mu};
        g_running.store(false, std::memory_order_relaxed);
    }
    g_panel_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
}

void set_panel_service(bool enable) {
    bool queued = false;
    {
        std::lock_guard lock{g_panel_mu};
        if (g_running.load(std::memory_order_relaxed)) {
            g_panel_pending = enable ? 1 : 0;
            queued = true;
        }
    }
    if (queued)
        g_panel_cv.notify_all();
    else
        apply_panel_service_now(enable);
}

void set_panel_service_senders_for_test(reload_outcome (*reload)(std::string& note),
                                        void (*unit)(bool enable)) {
    g_reload = reload ? reload : &reload_compositor;
    g_unit = unit ? unit : &drive_unit;
}

reload_outcome classify_reload_reply(sd_json_variant* reply, std::string& note) {
    sd_json_variant* f = reply ? sd_json_variant_by_key(reply, "applied") : nullptr;
    const bool has_flag = f && sd_json_variant_is_boolean(f);
    if (has_flag && sd_json_variant_boolean(f))
        return reload_outcome::applied;
    note = has_flag ? "io.lumen.Compositor.Reload replied applied = false (the configuration in "
                      "use stays)"
                    : "io.lumen.Compositor.Reload replied no boolean applied flag";
    return reload_outcome::not_applied;
}
#else
void start_ipc(const char*, std::function<void(const health_snapshot&)> deliver) {
    health_snapshot h{};
    h.attempted = true;
    h.note = "this build has no Varlink (no libsystemd >= 257)";
    deliver(h);
}
void stop_ipc() {}
void set_panel_service(bool) {}
// Nothing drives the service in this build, so there is nothing to replace either.
void set_panel_service_senders_for_test(reload_outcome (*)(std::string&), void (*)(bool)) {}
#endif

} // namespace settings