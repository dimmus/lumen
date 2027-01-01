// Read-only session and About snapshots over the compositor's same-UID control socket.
// File editing is independent of the socket. About-specific reads run on the existing
// worker only while the page is open.
module;
#include <errno.h>
#include <stdio.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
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

enum class about_state { loading, live, partial, unavailable, stale };

struct about_system {
    std::string os, kernel, architecture, cpu, memory;
    bool operator==(const about_system&) const = default;
};

struct about_output {
    std::string name, mode, refresh, scale, render_scale, transform;
    std::optional<bool> vrr_capable, adaptive_sync;
    bool operator==(const about_output&) const = default;
};

/// Owned data, independent of the borrowed Varlink reply and of the health poll.
struct about_snapshot {
    about_system system;
    about_state state = about_state::loading;
    std::uint64_t visit = 0; ///< Reject a queued reply after the user leaves and reopens About.
    std::string version, backend, acceleration, renderer, graphics_api, api_version;
    std::string userspace_driver, driver_version, kernel_driver;
    std::optional<unsigned long long> config_generation;
    std::optional<bool> animations_enabled, panel_enabled, panel_blur_enabled;
    std::optional<bool> dmabuf_available, explicit_sync_available, capture_available,
        blur_available;
    std::optional<std::vector<about_output>> outputs;
    bool operator==(const about_snapshot&) const = default;
};

/// One worker delivers both snapshots; the caller posts them onto the UI strand.
void start_ipc(const char* socket_path, std::function<void(const health_snapshot&)> deliver,
               std::function<void(const about_snapshot&)> deliver_about);
void set_about_open(bool open);
[[nodiscard]] bool is_about_visit_current(std::uint64_t visit);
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

std::atomic<bool> g_running{false};
std::thread g_thread;
std::mutex g_ipc_mu;
std::condition_variable g_ipc_cv;
bool g_about_open = false; // protected by g_ipc_mu
std::uint64_t g_about_visit = 0;

[[nodiscard]] std::string_view trim(std::string_view s) {
    constexpr std::string_view whitespace = " \t\r\n";
    const auto first = s.find_first_not_of(whitespace);
    if (first == s.npos)
        return {};
    return s.substr(first, s.find_last_not_of(whitespace) - first + 1);
}

[[nodiscard]] std::string display_value(std::string_view s) {
    // Bound text passed to layout without splitting a UTF-8 code point.
    constexpr std::size_t limit = 256;
    s = trim(s);
    if (s.size() > limit) {
        auto end = limit;
        while ((static_cast<unsigned char>(s[end]) & 0xc0u) == 0x80u)
            --end;
        s = s.substr(0, end);
    }
    std::string value(s);
    for (char& c : value)
        if (static_cast<unsigned char>(c) < 0x20u || c == '\x7f')
            c = ' ';
    return value;
}

[[nodiscard]] std::string os_name() {
    // Read assignments as data; never source os-release or expand its contents.
    std::ifstream file("/etc/os-release");
    if (!file)
        file.open("/usr/lib/os-release");
    char line[1024]{};
    std::string name;
    for (unsigned i = 0; i < 128 && file.getline(line, sizeof(line)); ++i) {
        const std::string_view row(line);
        const bool pretty = row.starts_with("PRETTY_NAME=");
        if (!pretty && !row.starts_with("NAME="))
            continue;
        auto text = trim(row.substr(row.find('=') + 1));
        if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') &&
            text.front() == text.back()) {
            const char quote = text.front();
            text = text.substr(1, text.size() - 2);
            if (quote == '"') {
                std::string decoded;
                for (std::size_t j = 0; j < text.size(); ++j) {
                    if (text[j] == '\\' && j + 1 < text.size() &&
                        std::string_view{"\\\"$`"}.contains(text[j + 1]))
                        ++j;
                    decoded += text[j];
                }
                if (pretty)
                    return display_value(decoded);
                name = display_value(decoded);
                continue;
            }
        }
        if (pretty)
            return display_value(text);
        name = display_value(text);
    }
    return name;
}

[[nodiscard]] about_system read_about_system() {
    about_system out;
    out.os = os_name();
    struct utsname u{};
    if (::uname(&u) == 0) {
        out.kernel = display_value(u.release);
        out.architecture = display_value(u.machine);
    }
    std::ifstream cpu("/proc/cpuinfo");
    char line[1024]{};
    for (unsigned i = 0; i < 128 && cpu.getline(line, sizeof(line)); ++i) {
        const std::string_view row(line);
        const auto colon = row.find(':');
        if (colon == row.npos)
            continue;
        const auto key = trim(row.substr(0, colon));
        if (key == "model name" || key == "Hardware" || key == "Processor") {
            out.cpu = display_value(row.substr(colon + 1));
            if (!out.cpu.empty())
                break;
        }
    }
    struct sysinfo info{};
    if (::sysinfo(&info) == 0 && info.totalram && info.mem_unit)
        out.memory =
            std::format("{:.1f} GiB", static_cast<double>(info.totalram) *
                                          static_cast<double>(info.mem_unit) / 1073741824.0);
    return out;
}

#ifdef LUMEN_SETTINGS_HAS_VARLINK

constexpr lx::trace::category log_ipc{"settings.ipc"};

/// The control socket's path (set once by start_ipc; the poll thread reads it).
std::string g_socket; // NOLINT(cppcoreguidelines-avoid-non-const-global-variable)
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

[[nodiscard]] sd_json_variant* about_field(sd_json_variant* object, const char* key) {
    return object && sd_json_variant_is_object(object) ? sd_json_variant_by_key(object, key)
                                                       : nullptr;
}

[[nodiscard]] std::string about_text(sd_json_variant* object, const char* key) {
    auto* field = about_field(object, key);
    return field && sd_json_variant_is_string(field) ? display_value(sd_json_variant_string(field))
                                                     : std::string{};
}

[[nodiscard]] std::optional<bool> about_flag(sd_json_variant* object, const char* key) {
    auto* field = about_field(object, key);
    if (field && sd_json_variant_is_boolean(field))
        return sd_json_variant_boolean(field);
    return std::nullopt;
}

[[nodiscard]] std::optional<unsigned long long> about_uint(sd_json_variant* object,
                                                           const char* key) {
    auto* field = about_field(object, key);
    if (field && sd_json_variant_is_unsigned(field))
        return sd_json_variant_unsigned(field);
    if (field && sd_json_variant_is_integer(field)) {
        const auto value = sd_json_variant_integer(field);
        if (value >= 0)
            return static_cast<unsigned long long>(value);
    }
    return std::nullopt;
}

[[nodiscard]] std::string about_scale(sd_json_variant* object, const char* key) {
    auto* field = about_field(object, key);
    if (!field || !sd_json_variant_is_number(field))
        return {};
    const double value = sd_json_variant_real(field);
    return value > 0.0 && std::isfinite(value) ? std::format("{:g}×", value) : std::string{};
}

void read_render_info(sd_json_variant* reply, about_snapshot& out) {
    if (auto backend = about_text(reply, "backend"); !backend.empty())
        out.backend = std::move(backend);
    out.acceleration = about_text(reply, "acceleration");
    out.renderer = about_text(reply, "renderer");
    out.graphics_api = about_text(reply, "graphics_api");
    out.api_version = about_text(reply, "api_version");
    out.userspace_driver = about_text(reply, "userspace_driver");
    out.driver_version = about_text(reply, "driver_version");
    out.kernel_driver = about_text(reply, "kernel_driver");
    out.config_generation = about_uint(reply, "config_generation");
    out.animations_enabled = about_flag(reply, "animations_enabled");
    out.panel_enabled = about_flag(reply, "panel_enabled");
    out.panel_blur_enabled = about_flag(reply, "panel_blur_enabled");
    out.dmabuf_available = about_flag(reply, "dmabuf_available");
    out.explicit_sync_available = about_flag(reply, "explicit_sync_available");
    out.capture_available = about_flag(reply, "capture_available");
    out.blur_available = about_flag(reply, "blur_available");
}

void read_about_outputs(sd_json_variant* reply, about_snapshot& out) {
    auto* array = about_field(reply, "outputs");
    if (!array || !sd_json_variant_is_array(array))
        return;
    std::vector<about_output> outputs;
    const auto count = sd_json_variant_elements(array);
    if (count > 32)
        return;
    for (std::size_t i = 0; i < count; ++i) {
        auto* row = sd_json_variant_by_index(array, i);
        const auto enabled = about_flag(row, "enabled");
        about_output output;
        output.name = about_text(row, "name");
        if (output.name.empty() || !enabled)
            return;
        if (!*enabled)
            continue;
        const auto width = about_uint(row, "mode_width");
        const auto height = about_uint(row, "mode_height");
        if (width && height && *width && *height)
            output.mode = std::format("{} × {}", *width, *height);
        if (const auto hz = about_uint(row, "refresh_mhz"); hz && *hz)
            output.refresh = std::format("{:.2f} Hz", static_cast<double>(*hz) / 1000.0);
        output.scale = about_scale(row, "scale");
        output.render_scale = about_scale(row, "render_scale");
        output.transform = about_text(row, "transform");
        output.vrr_capable = about_flag(row, "vrr_capable");
        output.adaptive_sync = about_flag(row, "adaptive_sync");
        outputs.push_back(std::move(output));
    }
    out.outputs = std::move(outputs);
}

void fill_about(about_snapshot& out) {
    out.state = about_state::unavailable;
    if (g_socket.empty())
        return;
    connection_guard conn;
    if (sd_varlink_connect_address(&conn.link, g_socket.c_str()) < 0)
        return;
    (void)sd_varlink_set_description(conn.link, "lumen-settings-about");
    (void)sd_varlink_set_relative_timeout(conn.link, 500'000);
    std::string note;
    sd_json_variant* reply = nullptr;
    if (varlink_call(conn.link, "io.lumen.Compositor.GetVersion", &reply, note)) {
        out.version = about_text(reply, "version");
        out.backend = about_text(reply, "backend");
    }
    if (varlink_call(conn.link, "io.lumen.Compositor.GetRenderInfo", &reply, note))
        read_render_info(reply, out);
    if (varlink_call(conn.link, "io.lumen.Compositor.ListOutputs", &reply, note))
        read_about_outputs(reply, out);
    if (!out.version.empty() || !out.backend.empty() || out.outputs)
        out.state = !out.version.empty() && !out.acceleration.empty() && out.outputs
                        ? about_state::live
                        : about_state::partial;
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

void fill_about(about_snapshot& out) {
    out.state = about_state::unavailable;
}

#endif // LUMEN_SETTINGS_HAS_VARLINK

} // namespace

export namespace settings {

void start_ipc(const char* socket_path, std::function<void(const health_snapshot&)> deliver,
               std::function<void(const about_snapshot&)> deliver_about) {
    bool expected = false;
    if (!g_running.compare_exchange_strong(expected, true))
        return;
#ifdef LUMEN_SETTINGS_HAS_VARLINK
    g_socket = socket_path ? socket_path : "";
    const bool poll_health = !g_socket.empty();
    const char* no_health = "no control socket (the compositor runs without one)";
#else
    (void)socket_path;
    const bool poll_health = false;
    const char* no_health = "this build has no Varlink (no libsystemd >= 257)";
#endif
    if (!poll_health) {
        health_snapshot h{};
        h.attempted = true;
        h.note = no_health;
        deliver(h);
    }
    g_thread = std::thread(
        [deliver = std::move(deliver), deliver_about = std::move(deliver_about), poll_health] {
            using clock = std::chrono::steady_clock;
            constexpr auto interval = std::chrono::seconds(2);
            auto health_due = clock::now();
            auto about_due = clock::now();
            std::uint64_t visit = 0;
            std::optional<about_system> system;
            std::optional<about_snapshot> last_about;
            std::unique_lock lock{g_ipc_mu};
            while (g_running.load(std::memory_order_relaxed)) {
#ifdef LUMEN_SETTINGS_HAS_VARLINK
                if (g_panel_pending >= 0) {
                    const int req = std::exchange(g_panel_pending, -1);
                    lock.unlock();
                    apply_panel_service_now(req != 0);
                    lock.lock();
                    continue;
                }
#endif
                const auto now = clock::now();
                if (g_about_open && (visit != g_about_visit || now >= about_due)) {
                    visit = g_about_visit;
                    lock.unlock();
                    if (!system)
                        system = read_about_system();
                    about_snapshot data;
                    data.system = *system;
                    fill_about(data);
                    lock.lock();
                    if (g_about_open && visit == g_about_visit &&
                        g_running.load(std::memory_order_relaxed)) {
                        if (data.state == about_state::unavailable && last_about) {
                            data = *last_about;
                            data.state = about_state::stale;
                        } else if (data.state != about_state::unavailable) {
                            last_about = data;
                        }
                        data.visit = visit;
                        lock.unlock();
                        deliver_about(data);
                        lock.lock();
                    }
                    about_due = clock::now() + interval;
                    continue;
                }
#ifdef LUMEN_SETTINGS_HAS_VARLINK
                if (poll_health && now >= health_due) {
                    lock.unlock();
                    health_snapshot h;
                    fill_snapshot(h);
                    deliver(h);
                    lock.lock();
                    health_due = clock::now() + interval;
                    continue;
                }
#endif
                auto deadline = poll_health ? health_due : clock::time_point::max();
                if (g_about_open)
                    deadline = std::min(deadline, about_due);
                if (deadline == clock::time_point::max())
                    g_ipc_cv.wait(lock);
                else
                    g_ipc_cv.wait_until(lock, deadline);
            }
#ifdef LUMEN_SETTINGS_HAS_VARLINK
            const int pending = std::exchange(g_panel_pending, -1);
            lock.unlock();
            if (pending >= 0)
                apply_panel_service_now(pending != 0);
#endif
        });
}

void set_about_open(bool open) {
    {
        std::lock_guard lock{g_ipc_mu};
        if (g_about_open == open)
            return;
        g_about_open = open;
        ++g_about_visit;
    }
    g_ipc_cv.notify_all();
}

bool is_about_visit_current(std::uint64_t visit) {
    std::lock_guard lock{g_ipc_mu};
    return g_about_open && g_about_visit == visit;
}

void stop_ipc() {
    {
        std::lock_guard lock{g_ipc_mu};
        g_running.store(false, std::memory_order_relaxed);
    }
    g_ipc_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
}

#ifdef LUMEN_SETTINGS_HAS_VARLINK
void set_panel_service(bool enable) {
    bool queued = false;
    {
        std::lock_guard lock{g_ipc_mu};
        if (g_running.load(std::memory_order_relaxed)) {
            g_panel_pending = enable ? 1 : 0;
            queued = true;
        }
    }
    if (queued)
        g_ipc_cv.notify_all();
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
void set_panel_service(bool) {}
// Nothing drives the service in this build, so there is nothing to replace either.
void set_panel_service_senders_for_test(reload_outcome (*)(std::string&), void (*)(bool)) {}
#endif

} // namespace settings