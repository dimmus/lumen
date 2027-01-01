module;

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

#ifdef LUMEN_HAS_LOGIND
#include <systemd/sd-bus.h>
#include <systemd/sd-journal.h>
#endif

import lx.foundation;
import lx.trace;

export module lx.shell:app_launch;

import std;

import lx.shell.shared;
import :app_catalog;

export namespace lx::shell {

// ── Launching applications, detached from the shell ──────────────────────────
//
// Primary path: each launch is its own systemd user service,
// app-lumen-<escaped id>@<random>.service in app.slice, started with
// org.freedesktop.systemd1.Manager.StartTransientUnit (systemd.io/DESKTOP_ENVIRONMENTS,
// as KDE's KIO does). systemd spawns the process, so it inherits nothing from the shell —
// no fds, no signal mask, no cgroup — and it is resource-tracked and outlives the shell.
// Type=exec turns a failed execve into a failed start job, reported through JobRemoved.
//
// A service needs ExitType=cgroup (systemd 250): without it the unit ends — and its
// cgroup is killed — when the first process exits, which an app that forks and exits does.
// Against an older manager — its Manager.Version, read without waiting when the bus is
// opened, or a start refused with PropertyReadOnly — each launch is instead the double fork below, held before execve until the process has been moved
// into its own transient scope, app-lumen-<escaped id>-<random>.scope (as KIO does below
// 250, and GNOME Shell always — but without their window in which the app runs, and can
// fork, outside its scope; the hold ends after at most `k_scope_hold_us` regardless).
//
// Fallback when there is no systemd --user (or LUMEN_SHELL_LAUNCH=fork): double fork +
// setsid, an empty signal mask, default dispositions, stdin from /dev/null, stdout and
// stderr to the journal, every other fd closed on exec. The app then stays in the shell's
// cgroup, which is why it is only the fallback.

enum class launch_failure : unsigned char {
    none,
    /// argv[0] (or the terminal) is not an executable in PATH.
    not_installed,
    /// Terminal=true and no terminal was found.
    no_terminal,
    /// The Exec line cannot be expanded.
    invalid_exec,
    /// The systemd start job did not end in "done" (see the journal).
    start_failed,
    /// The fallback's execve failed (`error_number`).
    exec_error,
    /// StartTransientUnit itself failed (`detail` = the D-Bus error name).
    systemd_error,
    /// fork or pipe failed.
    spawn_error,
};
/// The reason in a notice: "not installed", "no terminal found", ….
[[nodiscard]] const char* launch_failure_text(launch_failure f);

/// The original loader environment, owned only when the shell changed it. An empty
/// optional with `changed` set means the variable was unset, not set to an empty string.
struct launch_vulkan_restore {
    bool changed = false;
    std::optional<std::string> original_disable;
};

/// Apply the opt-in LUMEN_SHELL_VULKAN_DISABLE glob list, deferring to explicit loader
/// and GPU choices. Only call once from shell startup, before any helper thread starts.
const launch_vulkan_restore& configure_shell_vulkan_filter();

/// The environment a launched app gets (§B.5): the shell's, minus DISPLAY, LUMEN_*,
/// inherited activation tokens and per-service systemd variables; plus WAYLAND_DISPLAY,
/// XDG_SESSION_TYPE=wayland, XDG_CURRENT_DESKTOP (kept, or Lumen), and the token as
/// XDG_ACTIVATION_TOKEN and DESKTOP_STARTUP_ID. Undo the shell-only Vulkan filter before
/// applying `extra` (NAME=VALUE, replacing inherited values: the GPU offload variables).
struct launch_env {
    std::vector<std::string> vars;
    std::vector<const char*> envp;

    /// The value of `name`, or null.
    [[nodiscard]] const char* get(std::string_view name) const;
};
struct launch_env_context {
    std::string_view wayland_display;
    std::string_view token;
    std::span<const std::string> extra = {};
};
void build_launch_env(const char* const* environ, const launch_env_context& ctx,
                      launch_env& out);
/// Builds the launch environment with an injected snapshot. True when systemd must also
/// unset the disable variable in its manager environment to preserve the original absence.
[[nodiscard]] bool build_launch_env_with_vulkan_restore(const char* const* environ,
                                                        const launch_env_context& ctx,
                                                        launch_env& out,
                                                        const launch_vulkan_restore* restore);

// ── Starting an app on another GPU ───────────────────────────────────────────
//
// An entry with PrefersNonDefaultGPU=true, or one the user starts with "Launch using
// Discrete Graphics Card", gets the variables that select a GPU other than the default
// (the boot VGA device, which drives the display and runs the compositor; only the app
// moves). As GNOME Shell and KDE do: switcheroo-control's GPUs property, when the service
// is on the system bus, names each GPU's variables (DRI_PRIME=pci-…, or the NVIDIA
// driver's PRIME render offload variables); without it, DRI_PRIME=1, which Mesa's GL
// drivers and its Vulkan device-select layer both honour. With one GPU nothing is set.

/// One GPU as switcheroo-control describes it (an element of its GPUs property).
struct switcheroo_gpu {
    std::string name;
    /// NAME, VALUE, NAME, VALUE, … (the Environment key's flat list).
    std::vector<std::string> environment;
    bool is_default = false;
    bool discrete = false;
};
/// Reads a GPUs value (aa{sv}) at the current position of `msg` (sd_bus_message*): Name,
/// Environment, Default and Discrete of each; other keys skipped. False when malformed.
[[nodiscard]] bool read_switcheroo_gpus(void* msg, std::vector<switcheroo_gpu>& out);
/// The render nodes (renderD*) in `dir` (/dev/dri): how many GPUs can render.
[[nodiscard]] unsigned count_render_nodes(const char* dir);
/// The NAME=VALUE variables that start an app on a non-default GPU, into `out`; false (and
/// `out` empty) when there is none. `gpus` is switcheroo-control's answer, null without
/// one: then more than one render node means DRI_PRIME=1. With an answer, it decides: two
/// or more GPUs, the first non-default discrete one's Environment, else the first
/// non-default one's (GNOME Shell's choice); DRI_PRIME=1 when none has an Environment.
[[nodiscard]] bool choose_offload_env(const std::vector<switcheroo_gpu>* gpus,
                                      unsigned render_nodes, std::vector<std::string>& out);

/// `id` escaped for a unit name: every byte outside [A-Za-z0-9:_.] becomes \xNN ('-'
/// included: it separates the name's parts). Returns the length written (NUL-terminated,
/// cut at a whole escape so it fits `cap`).
[[nodiscard]] std::size_t escape_unit_id(std::string_view id, char* out, std::size_t cap);
/// app-lumen-<escaped id>@<32 lowercase hex>.service, at most 255 bytes.
[[nodiscard]] std::size_t make_unit_name(std::string_view id, const unsigned char (&rnd)[16],
                                         char (&out)[256]);
/// app-lumen-<escaped id>-<32 lowercase hex>.scope, at most 255 bytes.
[[nodiscard]] std::size_t make_scope_name(std::string_view id, const unsigned char (&rnd)[16],
                                          char (&out)[256]);

/// How a launch is handed to systemd --user.
enum class systemd_launch_mode : unsigned char {
    /// A transient service: Type=exec, ExitType=cgroup (systemd ≥ 250).
    service,
    /// A double fork moved into a transient scope (any systemd).
    scope,
};
/// The mode for a Manager.Version string ("262-1-arch", "249.11-0ubuntu3"): a service
/// from 250 on, a scope below it or when the version cannot be read.
[[nodiscard]] systemd_launch_mode launch_mode_for_version(std::string_view version);

/// What a StartTransientUnit error reply means for the launch.
enum class start_error_class : unsigned char {
    /// There is no systemd --user: this launch and every later one by double fork.
    no_systemd,
    /// NoReply: the call timed out, but systemd may still start the unit. Not retried
    /// (the app would run twice); JobRemoved may yet say how it ended.
    unknown_outcome,
    /// PropertyReadOnly ("Cannot set property …, or unknown property"): a manager older
    /// than its Version said. Nothing was created; retried as a scope.
    too_old,
    /// A real failure, reported.
    failed,
};
[[nodiscard]] start_error_class classify_start_error(std::string_view dbus_error_name);

/// Everything one launch needs, resolved before any D-Bus or fork work.
struct prepared_launch {
    exec_argv argv{};
    /// Absolute path of argv[0] (ExecStart's path; execve's).
    char program[PATH_MAX]{};
    /// Unit and log id: the desktop ID without ".desktop", or basename(argv[0]).
    char id[128]{};
    /// Shown in notices and the unit's Description.
    char name[128]{};
    /// The desktop file ("" for a raw command): the unit's SourcePath.
    char source_path[PATH_MAX]{};
    char workdir[PATH_MAX]{};
    /// Start it on a non-default GPU (when there is one): the entry's PrefersNonDefaultGPU,
    /// or the launcher's GPU menu item.
    bool non_default_gpu = false;
};

/// Pre-launch checks and composition for an entry: Exec expanded, argv[0] resolved in
/// `path_env`, Terminal=true wrapped in the catalog's terminal, Path checked (else
/// `home`). `none` when it can be started.
[[nodiscard]] launch_failure prepare_entry_launch(const desktop_entry& e, const app_catalog& cat,
                                                  std::string_view home, prepared_launch& out);
/// The catalog's terminal on its own (Super+Return).
[[nodiscard]] launch_failure prepare_terminal_launch(const app_catalog& cat, std::string_view home,
                                                     prepared_launch& out);
/// terminal argv + [flag] + app argv. False when it does not fit.
[[nodiscard]] bool compose_terminal_argv(const exec_argv& terminal, std::string_view flag,
                                         const exec_argv& app, exec_argv& out);

struct launch_outcome {
    launch_failure failure = launch_failure::none;
    int error_number = 0;
    char id[128]{};
    char name[128]{};
    /// The unit, for the systemd path.
    char unit[256]{};
    /// The job result or D-Bus error name.
    char detail[128]{};
    /// The process, for the fallback path (0 unknown).
    int pid = 0;
    bool forked = false;
};

/// `automatic`: by systemd --user's version (service or scope), double fork without it.
/// `scope` / `fork` force one path (LUMEN_SHELL_LAUNCH=scope|fork).
enum class launch_method : unsigned char { automatic, scope, fork };

/// Starts prepared launches; outcomes arrive through the handler, from `dispatch` (or
/// from `start` itself for a synchronous failure). Single-threaded (the shell's thread).
class app_launcher {
public:
    using outcome_fn = void (*)(const launch_outcome& outcome, void* user);
    static constexpr unsigned k_max_pending = 16;
    /// The user bus (unless shared), the system bus (GPU offload), the pending pipes.
    static constexpr unsigned k_max_poll = 2 + k_max_pending;
    /// Scope path: the longest a launched process waits before execve for systemd to move
    /// it into its scope. Past it the app starts anyway (moved whenever systemd gets to it).
    static constexpr std::uint64_t k_scope_hold_us = 1'000'000;
    /// After a NoReply, how much longer JobRemoved is waited for before the launch is
    /// reported as failed.
    static constexpr std::uint64_t k_no_reply_grace_us = 30'000'000;

    app_launcher() = default;
    ~app_launcher();
    app_launcher(const app_launcher&) = delete;
    app_launcher& operator=(const app_launcher&) = delete;

    void set_outcome_handler(outcome_fn fn, void* user) {
        fn_ = fn;
        user_ = user;
    }
    void set_method(launch_method m) { method_ = m; }
    /// From LUMEN_SHELL_LAUNCH ("fork" forces the fallback, "scope" the scope path).
    void configure_from_env();
    /// The shell's user-bus connection (`:user_bus`, sd_bus*): launches use it instead of
    /// opening their own, and its owner polls and processes it. Ignored once a launch has
    /// opened a connection of its own (that one stays theirs).
    void set_shared_bus(void* bus) {
        if (!bus_)
            shared_bus_ = bus;
    }
    /// The shared connection broke: its slots go, launches waiting for systemd are reported
    /// as failed (their outcome is unknown), the next launch connects again.
    void bus_lost();

    void start(const prepared_launch& p, std::string_view token, std::string_view wayland_display);

    /// The fds to poll: the user bus (once opened) and pending fallback pipes. `timeout_ms`
    /// is lowered to the next deadline — the bus's, a scope hold's, a NoReply grace's (it
    /// is left alone otherwise).
    [[nodiscard]] unsigned poll_fds(pollfd* out, unsigned cap, int& timeout_ms) const;
    /// After poll: processes the bus and the pipes with events.
    void dispatch(std::span<const pollfd> fds);
    [[nodiscard]] bool systemd_available() const { return !no_systemd_; }
    /// The path systemd launches take (known once the bus has been opened).
    [[nodiscard]] systemd_launch_mode systemd_mode() const { return mode_; }
    /// Launches whose outcome is not known yet.
    [[nodiscard]] unsigned pending() const;

    /// Counts the GPUs (render nodes in /dev/dri) and, with more than one, asks
    /// switcheroo-control on the system bus for their variables — without waiting:
    /// DRI_PRIME=1 until it answers, and for good when it is not there. Its GPUs are
    /// followed while the shell runs (PropertiesChanged, the service starting or going).
    /// One GPU: nothing is opened. Called once, after the first panel frame.
    void probe_gpus();
    /// Tests: `render_nodes` as given, and `system_bus` (sd_bus*, referenced; null: none)
    /// in place of the system bus.
    void probe_gpus(unsigned render_nodes, void* system_bus);
    /// Whether a launch can go to a non-default GPU (the launcher's menu item).
    [[nodiscard]] bool offload_available() const { return !offload_env_.empty(); }
    /// The variables a `non_default_gpu` launch gets (empty: none).
    [[nodiscard]] const std::vector<std::string>& offload_env() const { return offload_env_; }
    /// Whether switcheroo-control's answer is the one in use.
    [[nodiscard]] bool offload_from_switcheroo() const { return have_switcheroo_; }

    struct events;

private:
    friend struct events;
    struct pending_pipe;
    struct pending_unit {
        app_launcher* owner = nullptr;
        bool used = false;
        bool replied = false;
        char unit[256]{};
        /// A service launch: what to fork if systemd turns out to be absent or too old.
        std::unique_ptr<prepared_launch> launch;
        std::string token;
        std::string display;
        void* slot = nullptr; // sd_bus_slot* of the call
        /// A scope registration: the held process's pipe (its outcome is reported there).
        pending_pipe* scope_for = nullptr;
        /// CLOCK_MONOTONIC µs after which a NoReply'd start is given up (0: none).
        std::uint64_t deadline_us = 0;
    };
    struct pending_pipe {
        int fd = -1;
        unsigned got = 0;
        /// Two 8-byte records {tag, value}, each one atomic write: the middle child's
        /// {1, pid} (or {3, errno} when its fork failed), and the grandchild's {2, errno}
        /// if execve failed. Either may come first.
        unsigned char buf[16]{};
        launch_outcome outcome{};
        /// Scope path: the write end the grandchild waits on before execve; closing it
        /// releases the process. -1 when not held.
        int hold_fd = -1;
        bool scope_sent = false;
        /// CLOCK_MONOTONIC µs at which the hold ends even without systemd's answer.
        std::uint64_t release_at_us = 0;
    };

    [[nodiscard]] bool open_bus();
    [[nodiscard]] bool start_unit(const prepared_launch& p, std::string_view token,
                                  std::string_view display);
    /// `hold`: the scope path (the process waits before execve; see `register_scope`).
    void start_fork(const prepared_launch& p, std::string_view token, std::string_view display,
                    bool hold);
    /// Scope path, once the pipe has the pid: StartTransientUnit of its scope.
    void register_scope(pending_pipe& pp, int pid);
    static void release_hold(pending_pipe& pp);
    /// Ends scope holds and NoReply graces that are due.
    void run_deadlines();
    /// The extra launch variables of `p`: the offload ones when it asks for them.
    [[nodiscard]] std::span<const std::string> gpu_env(const prepared_launch& p) const {
        return p.non_default_gpu ? std::span<const std::string>{offload_env_}
                                 : std::span<const std::string>{};
    }
    /// Asks switcheroo-control for its GPUs (a reply replaces the offload variables).
    void query_switcheroo();
    /// switcheroo-control's GPUs, or null without it: the offload variables follow.
    void set_switcheroo(const std::vector<switcheroo_gpu>* gpus);
    void close_system_bus();
    void systemd_gone(const char* why);
    void report(const launch_outcome& o);
    void finish_pipe(pending_pipe& pp);

    outcome_fn fn_ = nullptr;
    void* user_ = nullptr;
    launch_method method_ = launch_method::automatic;
    void* bus_ = nullptr;       // sd_bus*
    /// The shell's connection, when shared (then `bus_` is a reference to it).
    void* shared_bus_ = nullptr;
    void* match_slot_ = nullptr; // sd_bus_slot*
    void* sub_slot_ = nullptr;
    void* version_slot_ = nullptr;
    bool no_systemd_ = false;
    bool told_fallback_ = false;
    systemd_launch_mode mode_ = systemd_launch_mode::service;
    /// GPU offload: the render nodes counted, the system bus (only with two or more) and
    /// its slots, the variables a non-default-GPU launch gets.
    unsigned render_nodes_ = 0;
    void* system_bus_ = nullptr; // sd_bus*
    void* gpus_slot_ = nullptr;  // sd_bus_slot*: the Get call in flight
    void* gpus_changed_slot_ = nullptr;
    void* switcheroo_owner_slot_ = nullptr;
    bool have_switcheroo_ = false;
    std::vector<std::string> offload_env_{};
    pending_unit units_[k_max_pending]{};
    pending_pipe pipes_[k_max_pending]{};
};

} // namespace lx::shell

// ── Implementation ───────────────────────────────────────────────────────────

extern "C" char** environ;

namespace {

constexpr lx::trace::category log_apps{"shell.apps"};
constexpr char k_shell_vulkan_disable[] = "LUMEN_SHELL_VULKAN_DISABLE";
constexpr char k_vulkan_disable[] = "VK_LOADER_DRIVERS_DISABLE";
// Published once by main, before the shell or its workers start. It is never rewritten.
constinit const lx::shell::launch_vulkan_restore* shell_vulkan_restore = nullptr;

[[nodiscard]] std::string_view name_of(std::string_view kv) {
    const std::size_t eq = kv.find('=');
    return eq == std::string_view::npos ? kv : kv.substr(0, eq);
}

/// Variables a launched app must not inherit from the shell.
[[nodiscard]] bool dropped(std::string_view name) {
    static constexpr std::string_view k_exact[] = {
        "DISPLAY",
        "XDG_ACTIVATION_TOKEN",
        "DESKTOP_STARTUP_ID",
        // Per-service: they describe the shell's own unit, not the app's.
        "INVOCATION_ID",
        "JOURNAL_STREAM",
        "NOTIFY_SOCKET",
        "LISTEN_PID",
        "LISTEN_FDS",
        "LISTEN_FDNAMES",
        "WATCHDOG_PID",
        "WATCHDOG_USEC",
        "SYSTEMD_EXEC_PID",
        "MANAGERPID",
        "MEMORY_PRESSURE_WATCH",
        "MEMORY_PRESSURE_WRITE",
        // The shell process's own shell state.
        "PWD",
        "OLDPWD",
        "SHLVL",
        "_",
        // Set below.
        "WAYLAND_DISPLAY",
        "XDG_SESSION_TYPE",
    };
    for (std::string_view e : k_exact)
        if (name == e)
            return true;
    return name.starts_with("LUMEN_") || name.starts_with("TRIGGER_");
}

void copy_str(char* out, std::size_t cap, std::string_view s) {
    const std::size_t n = s.size() < cap - 1 ? s.size() : cap - 1;
    std::memcpy(out, s.data(), n);
    out[n] = '\0';
}

[[nodiscard]] bool is_dir(const char* p) {
    struct stat st{};
    return p && *p && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

void set_workdir(std::string_view path, std::string_view home, char (&out)[PATH_MAX]) {
    if (!path.empty() && path.size() < PATH_MAX) {
        copy_str(out, PATH_MAX, path);
        if (is_dir(out))
            return;
        if (log_apps.enabled(lx::trace::level::debug)) {
            log_apps.debug("apps: Path {} is not a directory: using $HOME", out);
        }
    }
    copy_str(out, PATH_MAX, home.empty() ? std::string_view{"/"} : home);
}

void id_of(std::string_view desktop_id, char (&out)[128]) {
    if (desktop_id.ends_with(".desktop"))
        desktop_id.remove_suffix(8);
    copy_str(out, sizeof(out), desktop_id);
}

} // namespace

const char* lx::shell::launch_failure_text(launch_failure f) {
    switch (f) {
    case launch_failure::none: return "started";
    case launch_failure::not_installed: return "not installed";
    case launch_failure::no_terminal: return "no terminal found";
    case launch_failure::invalid_exec: return "invalid Exec line";
    case launch_failure::start_failed: return "failed to start (see journal)";
    case launch_failure::exec_error: return "cannot execute";
    case launch_failure::systemd_error: return "systemd error";
    case launch_failure::spawn_error: return "cannot start a process";
    }
    return "?";
}

// ── Environment ──

namespace {

[[nodiscard]] lx::shell::launch_vulkan_restore apply_shell_vulkan_filter() {
    const char* filter = std::getenv(k_shell_vulkan_disable);
    if (!filter || !*filter)
        return {};
    // As in the compositor's startup filter, the presence of a loader selector wins.
    for (const char* selector :
         {"VK_LOADER_DRIVERS_SELECT", "VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES"})
        if (std::getenv(selector))
            return {};
    // A forced UI tier or explicit PRIME/device selection owns the shell's GPU choice.
    for (const char* selector :
         {"LUMEN_UI_BACKEND", "DRI_PRIME", "MESA_VK_DEVICE_SELECT",
          "MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE", "__NV_PRIME_RENDER_OFFLOAD",
          "__VK_LAYER_NV_optimus", "VK_LOADER_DEVICE_SELECT", "VK_LOADER_VENDOR_ID_FILTER",
          "VK_LOADER_DEVICE_ID_FILTER", "VK_LOADER_DRIVER_ID_FILTER"})
        if (const char* value = std::getenv(selector); value && *value)
            return {};

    lx::shell::launch_vulkan_restore restore;
    if (const char* previous = std::getenv(k_vulkan_disable)) {
        if (std::string_view{previous} == filter)
            return {};
        restore.original_disable.emplace(previous);
    }
    std::string combined = restore.original_disable.value_or("");
    if (!combined.empty())
        combined += ',';
    combined += filter;
    if (::setenv(k_vulkan_disable, combined.c_str(), 1) != 0) {
        log_apps.warn("could not apply {}: {}", k_shell_vulkan_disable, std::strerror(errno));
        return {};
    }
    restore.changed = true;
    return restore;
}

} // namespace

const lx::shell::launch_vulkan_restore& lx::shell::configure_shell_vulkan_filter() {
    static const launch_vulkan_restore restore = apply_shell_vulkan_filter();
    if (!shell_vulkan_restore)
        shell_vulkan_restore = &restore;
    return restore;
}

const char* lx::shell::launch_env::get(std::string_view name) const {
    for (const std::string& v : vars)
        if (name_of(v) == name)
            return v.c_str() + name.size() + 1;
    return nullptr;
}

void lx::shell::build_launch_env(const char* const* env, const launch_env_context& ctx,
                                 launch_env& out) {
    (void)build_launch_env_with_vulkan_restore(env, ctx, out, nullptr);
}

bool lx::shell::build_launch_env_with_vulkan_restore(const char* const* env,
                                                     const launch_env_context& ctx, launch_env& out,
                                                     const launch_vulkan_restore* restore) {
    out.vars.clear();
    out.envp.clear();
    bool unset_vulkan_disable = false;
    const bool restore_vulkan = restore && restore->changed;
    auto overridden = [&](std::string_view name) {
        for (const std::string& x : ctx.extra)
            if (name_of(x) == name && x.size() > name.size())
                return true;
        return false;
    };
    bool have_desktop = false;
    for (const char* const* e = env; e && *e; ++e) {
        const std::string_view kv{*e};
        const std::string_view name = name_of(kv);
        if (name.size() == kv.size() || name.empty() || dropped(name) || overridden(name) ||
            (restore_vulkan && name == k_vulkan_disable))
            continue;
        if (name == "XDG_CURRENT_DESKTOP")
            have_desktop = kv.size() > name.size() + 1;
        if (name == "XDG_CURRENT_DESKTOP" && !have_desktop)
            continue;
        out.vars.emplace_back(kv);
    }
    const std::string_view display =
        ctx.wayland_display.empty() ? std::string_view{"wayland-0"} : ctx.wayland_display;
    out.vars.emplace_back(std::string("WAYLAND_DISPLAY=").append(display));
    out.vars.emplace_back("XDG_SESSION_TYPE=wayland");
    if (!have_desktop)
        out.vars.emplace_back("XDG_CURRENT_DESKTOP=Lumen");
    if (!ctx.token.empty()) {
        out.vars.emplace_back(std::string("XDG_ACTIVATION_TOKEN=").append(ctx.token));
        out.vars.emplace_back(std::string("DESKTOP_STARTUP_ID=").append(ctx.token));
    }
    if (restore_vulkan && !overridden(k_vulkan_disable)) {
        const auto& original = restore->original_disable;
        if (original)
            out.vars.emplace_back(std::string(k_vulkan_disable).append("=").append(*original));
        else
            unset_vulkan_disable = true;
    }
    // The GPU variables last; a name the shell set is replaced, the session's own are not.
    for (std::size_t i = 0; i < ctx.extra.size(); ++i) {
        const std::string_view name = name_of(ctx.extra[i]);
        if (name.empty() || name.size() == ctx.extra[i].size() || dropped(name))
            continue;
        bool repeated = false;
        for (std::size_t j = 0; j < i; ++j)
            repeated =
                repeated || (name_of(ctx.extra[j]) == name && ctx.extra[j].size() > name.size());
        if (!repeated)
            out.vars.push_back(ctx.extra[i]);
    }
    out.envp.reserve(out.vars.size() + 1);
    for (const std::string& v : out.vars)
        out.envp.push_back(v.c_str());
    out.envp.push_back(nullptr);
    return unset_vulkan_disable;
}

// ── GPU offload ──

unsigned lx::shell::count_render_nodes(const char* dir) {
    DIR* d = opendir(dir);
    if (!d)
        return 0;
    unsigned n = 0;
    while (const dirent* e = readdir(d))
        n += std::string_view{e->d_name}.starts_with("renderD") ? 1u : 0u;
    closedir(d);
    return n;
}

bool lx::shell::choose_offload_env(const std::vector<switcheroo_gpu>* gpus, unsigned render_nodes,
                                   std::vector<std::string>& out) {
    out.clear();
    if (gpus) {
        if (gpus->size() < 2)
            return false;
        const switcheroo_gpu* pick = nullptr;
        for (const switcheroo_gpu& g : *gpus)
            if (!g.is_default && g.environment.size() >= 2 &&
                (!pick || (g.discrete && !pick->discrete)))
                pick = &g;
        if (pick) {
            for (std::size_t i = 0; i + 1 < pick->environment.size(); i += 2)
                if (!pick->environment[i].empty() &&
                    pick->environment[i].find('=') == std::string::npos)
                    out.push_back(pick->environment[i] + '=' + pick->environment[i + 1]);
            if (!out.empty())
                return true;
        }
    } else if (render_nodes < 2) {
        return false;
    }
    out.emplace_back("DRI_PRIME=1");
    return true;
}

// ── Unit names ──

std::size_t lx::shell::escape_unit_id(std::string_view id, char* out, std::size_t cap) {
    static constexpr char k_hex[] = "0123456789abcdef";
    std::size_t n = 0;
    for (char ch : id) {
        const auto c = static_cast<unsigned char>(ch);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == ':' || c == '_' || c == '.';
        const std::size_t need = plain ? 1 : 4;
        if (n + need + 1 > cap)
            break;
        if (plain) {
            out[n++] = static_cast<char>(c);
        } else {
            out[n++] = '\\';
            out[n++] = 'x';
            out[n++] = k_hex[c >> 4];
            out[n++] = k_hex[c & 0xF];
        }
    }
    if (cap)
        out[n] = '\0';
    return n;
}

namespace {
std::size_t compose_unit_name(std::string_view id, const unsigned char (&rnd)[16], char sep,
                              std::string_view suffix, char (&out)[256]) {
    static constexpr std::string_view k_prefix = "app-lumen-";
    static constexpr char k_hex[] = "0123456789abcdef";
    // prefix + id + sep + 32 hex + suffix ≤ 255.
    const std::size_t room = 255 - k_prefix.size() - 1 - 32 - suffix.size();
    std::size_t n = 0;
    std::memcpy(out, k_prefix.data(), k_prefix.size());
    n += k_prefix.size();
    n += lx::shell::escape_unit_id(id.empty() ? std::string_view{"app"} : id, out + n, room + 1);
    out[n++] = sep;
    for (unsigned char b : rnd) {
        out[n++] = k_hex[b >> 4];
        out[n++] = k_hex[b & 0xF];
    }
    std::memcpy(out + n, suffix.data(), suffix.size());
    n += suffix.size();
    out[n] = '\0';
    return n;
}
} // namespace

std::size_t lx::shell::make_unit_name(std::string_view id, const unsigned char (&rnd)[16],
                                      char (&out)[256]) {
    return compose_unit_name(id, rnd, '@', ".service", out);
}

std::size_t lx::shell::make_scope_name(std::string_view id, const unsigned char (&rnd)[16],
                                       char (&out)[256]) {
    // systemd.io/DESKTOP_ENVIRONMENTS: app-<launcher>-<ApplicationID>-<RANDOM>.scope (the
    // escaped ID holds no '-').
    return compose_unit_name(id, rnd, '-', ".scope", out);
}

lx::shell::systemd_launch_mode lx::shell::launch_mode_for_version(std::string_view version) {
    // The leading decimal number: "262-1-arch", "249.11-0ubuntu3", "255.4-1ubuntu8".
    unsigned major = 0;
    std::size_t i = 0;
    while (i < version.size() && i < 6 && version[i] >= '0' && version[i] <= '9')
        major = major * 10 + static_cast<unsigned>(version[i++] - '0');
    if (i == 0)
        return systemd_launch_mode::scope;
    return major >= 250 ? systemd_launch_mode::service : systemd_launch_mode::scope;
}

lx::shell::start_error_class lx::shell::classify_start_error(std::string_view name) {
    static constexpr std::string_view k_absent[] = {
        "org.freedesktop.DBus.Error.ServiceUnknown",
        "org.freedesktop.DBus.Error.NameHasNoOwner",
        "org.freedesktop.DBus.Error.Spawn.ChildExited",
    };
    for (std::string_view a : k_absent)
        if (name == a)
            return start_error_class::no_systemd;
    if (name == "org.freedesktop.DBus.Error.NoReply" ||
        name == "org.freedesktop.DBus.Error.Timeout")
        return start_error_class::unknown_outcome;
    if (name == "org.freedesktop.DBus.Error.PropertyReadOnly")
        return start_error_class::too_old;
    return start_error_class::failed;
}

// ── Preparation ──

bool lx::shell::compose_terminal_argv(const exec_argv& terminal, std::string_view flag,
                                      const exec_argv& app, exec_argv& out) {
    out.clear();
    for (unsigned i = 0; i < terminal.argc; ++i)
        if (!out.push(terminal.argv[i]))
            return false;
    if (!flag.empty() && !out.push(flag))
        return false;
    for (unsigned i = 0; i < app.argc; ++i)
        if (!out.push(app.argv[i]))
            return false;
    return true;
}

lx::shell::launch_failure lx::shell::prepare_terminal_launch(const app_catalog& cat,
                                                             std::string_view home,
                                                             prepared_launch& out) {
    const terminal_choice& t = cat.terminal();
    if (!t.found)
        return launch_failure::no_terminal;
    if (t.entry >= 0) {
        const desktop_entry* e = cat.entry(static_cast<unsigned>(t.entry));
        if (!e)
            return launch_failure::no_terminal;
        return prepare_entry_launch(*e, cat, home, out);
    }
    out.argv.clear();
    if (!out.argv.push(t.argv0))
        return launch_failure::invalid_exec;
    copy_str(out.program, sizeof(out.program), t.program);
    const std::string_view a0{t.argv0};
    const std::size_t slash = a0.rfind('/');
    copy_str(out.id, sizeof(out.id), slash == std::string_view::npos ? a0 : a0.substr(slash + 1));
    copy_str(out.name, sizeof(out.name), out.id);
    out.source_path[0] = '\0';
    set_workdir({}, home, out.workdir);
    out.non_default_gpu = false;
    return launch_failure::none;
}

lx::shell::launch_failure lx::shell::prepare_entry_launch(const desktop_entry& e,
                                                          const app_catalog& cat,
                                                          std::string_view home,
                                                          prepared_launch& out) {
    static exec_argv app; // one thread; kept off the stack
    if (auto ok = expand_exec(e, app); !ok)
        return launch_failure::invalid_exec;
    id_of(e.id, out.id);
    copy_str(out.name, sizeof(out.name), e.name);
    copy_str(out.source_path, sizeof(out.source_path), e.file);
    set_workdir(e.path, home, out.workdir);
    out.non_default_gpu = e.prefers_non_default_gpu;
    const std::string_view path_env = cat.config().path_env;
    if (!e.terminal) {
        if (!resolve_program(app.argv[0], path_env, out.program))
            return launch_failure::not_installed;
        out.argv = app;
        // `argv` points into `app.buf`: re-point it into the copy.
        for (unsigned i = 0; i < out.argv.argc; ++i)
            out.argv.argv[i] = out.argv.buf + (app.argv[i] - app.buf);
        return launch_failure::none;
    }
    // Terminal=true: the program must exist too, or the terminal opens and closes at once.
    char program[PATH_MAX];
    if (!resolve_program(app.argv[0], path_env, program))
        return launch_failure::not_installed;
    const terminal_choice& t = cat.terminal();
    if (!t.found)
        return launch_failure::no_terminal;
    static exec_argv term;
    term.clear();
    if (t.entry >= 0) {
        const desktop_entry* te = cat.entry(static_cast<unsigned>(t.entry));
        if (!te || !expand_exec(*te, term))
            return launch_failure::no_terminal;
    } else if (!term.push(t.argv0)) {
        return launch_failure::no_terminal;
    }
    if (!resolve_program(term.argv[0], path_env, out.program))
        return launch_failure::no_terminal;
    if (!compose_terminal_argv(term, t.exec_flag, app, out.argv))
        return launch_failure::invalid_exec;
    return launch_failure::none;
}

// ── Launcher ──

void lx::shell::app_launcher::set_switcheroo(const std::vector<switcheroo_gpu>* gpus) {
    const bool had = have_switcheroo_;
    std::vector<std::string> before = std::move(offload_env_);
    have_switcheroo_ = gpus != nullptr;
    (void)choose_offload_env(gpus, render_nodes_, offload_env_);
    if (offload_env_ == before && had == have_switcheroo_)
        return;
    const unsigned count = gpus ? static_cast<unsigned>(gpus->size()) : render_nodes_;
    if (offload_env_.empty()) {
        if (count > 1 || !before.empty())
            log_apps.info("apps: {} GPU(s): no other GPU to start apps on", count);
        return;
    }
    std::string vars;
    for (const std::string& v : offload_env_)
        vars.append(vars.empty() ? "" : " ").append(v);
    log_apps.info("apps: {} GPUs: apps that prefer the non-default one get {} ({})", count, vars,
                  have_switcheroo_ ? "switcheroo-control" : "no switcheroo-control");
}

void lx::shell::app_launcher::configure_from_env() {
    const char* m = std::getenv("LUMEN_SHELL_LAUNCH");
    if (m && std::strcmp(m, "fork") == 0) {
        method_ = launch_method::fork;
        log_apps.info("apps: LUMEN_SHELL_LAUNCH=fork: launching with double fork (not "
                      "resource-tracked)");
    } else if (m && std::strcmp(m, "scope") == 0) {
        method_ = launch_method::scope;
        log_apps.info("apps: LUMEN_SHELL_LAUNCH=scope: launching into transient scopes");
    }
}

namespace {
std::uint64_t monotonic_us() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000000u +
           static_cast<std::uint64_t>(now.tv_nsec) / 1000u;
}

/// The pid of the middle child's {1, pid} record, or 0.
int pipe_pid(const unsigned char* buf, unsigned got) {
    for (unsigned off = 0; off + 8 <= got; off += 8) {
        int rec[2];
        std::memcpy(rec, buf + off, 8);
        if (rec[0] == 1)
            return rec[1];
    }
    return 0;
}

/// The middle child's {3, errno}: its fork failed, nothing waits on the hold.
bool pipe_spawn_failed(const unsigned char* buf, unsigned got) {
    for (unsigned off = 0; off + 8 <= got; off += 8) {
        int rec[2];
        std::memcpy(rec, buf + off, 8);
        if (rec[0] == 3)
            return true;
    }
    return false;
}
} // namespace

void lx::shell::app_launcher::release_hold(pending_pipe& pp) {
    // EOF on the grandchild's read end: it goes on to execve.
    if (pp.hold_fd >= 0)
        close(pp.hold_fd);
    pp.hold_fd = -1;
    pp.release_at_us = 0;
}

void lx::shell::app_launcher::report(const launch_outcome& o) {
    if (fn_)
        fn_(o, user_);
}

unsigned lx::shell::app_launcher::pending() const {
    unsigned n = 0;
    for (const auto& u : units_)
        n += u.used ? 1u : 0u;
    for (const auto& p : pipes_)
        n += p.fd >= 0 ? 1u : 0u;
    return n;
}

void lx::shell::app_launcher::start(const prepared_launch& p, std::string_view token,
                                    std::string_view display) {
    if (p.non_default_gpu && !offload_env_.empty())
        log_apps.info("apps: {} on the non-default GPU ({}{})", p.id, offload_env_.front(),
                      offload_env_.size() > 1 ? ", …" : "");
    if (method_ != launch_method::fork && !no_systemd_ && open_bus()) {
        const systemd_launch_mode mode =
            method_ == launch_method::scope ? systemd_launch_mode::scope : mode_;
        if (mode == systemd_launch_mode::scope) {
            start_fork(p, token, display, true);
            return;
        }
        if (start_unit(p, token, display))
            return;
    }
    start_fork(p, token, display, false);
}

void lx::shell::app_launcher::systemd_gone(const char* why) {
    no_systemd_ = true;
    if (told_fallback_)
        return;
    told_fallback_ = true;
    log_apps.info("apps: systemd --user unavailable ({}) — launching with double fork (not "
                  "resource-tracked)",
                  why);
}

void lx::shell::app_launcher::finish_pipe(pending_pipe& pp) {
    close(pp.fd);
    pp.fd = -1;
    release_hold(pp);
    // A scope registration still in flight no longer has a process to release.
    for (auto& u : units_)
        if (u.used && u.scope_for == &pp)
            u.scope_for = nullptr;
    launch_outcome o = pp.outcome;
    for (unsigned off = 0; off + 8 <= pp.got; off += 8) {
        int rec[2];
        std::memcpy(rec, pp.buf + off, 8);
        if (rec[0] == 1) {
            o.pid = rec[1];
        } else if (rec[0] == 2) {
            o.error_number = rec[1];
            o.failure = launch_failure::exec_error;
        } else if (rec[0] == 3) {
            o.error_number = rec[1];
            o.failure = launch_failure::spawn_error;
        }
    }
    report(o);
}

void lx::shell::app_launcher::start_fork(const prepared_launch& p, std::string_view token,
                                         std::string_view display, bool hold) {
    launch_outcome o{};
    copy_str(o.id, sizeof(o.id), p.id);
    copy_str(o.name, sizeof(o.name), p.name);
    o.forked = true;
    pending_pipe* slot = nullptr;
    for (auto& pp : pipes_)
        if (pp.fd < 0) {
            slot = &pp;
            break;
        }
    // Everything the children use is prepared here: after fork they only make syscalls.
    launch_env env;
    (void)build_launch_env_with_vulkan_restore(environ, {display, token, gpu_env(p)}, env,
                                               shell_vulkan_restore);
    int fds[2];
    if (!slot || pipe2(fds, O_CLOEXEC) != 0) {
        o.failure = launch_failure::spawn_error;
        o.error_number = slot ? errno : EAGAIN;
        report(o);
        return;
    }
    // Scope path: the grandchild reads `go[0]` before execve and goes on at EOF — when the
    // shell closes `go[1]` (scope ready, or the hold timed out), or exits.
    int go[2] = {-1, -1};
    if (hold && pipe2(go, O_CLOEXEC) != 0)
        go[0] = go[1] = -1; // not held: launched like the plain fallback
    const int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    int out_fd = -1;
#ifdef LUMEN_HAS_LOGIND
    out_fd = sd_journal_stream_fd(p.id, LOG_INFO, 0);
    if (out_fd >= 0)
        (void)fcntl(out_fd, F_SETFD, FD_CLOEXEC);
#endif
    if (out_fd < 0)
        out_fd = devnull;
    const pid_t middle = fork();
    if (middle == 0) {
        // Middle child: a new session (no controlling terminal to SIGHUP it), clean signal
        // state, the standard fds, everything else closed on exec. Only the shell keeps the
        // hold's write end, so its EOF is the shell's to give.
        if (go[1] >= 0)
            close(go[1]);
        (void)setsid();
        sigset_t none;
        sigemptyset(&none);
        (void)sigprocmask(SIG_SETMASK, &none, nullptr);
        for (int s = 1; s < NSIG; ++s)
            (void)signal(s, SIG_DFL);
        if (devnull >= 0)
            (void)dup2(devnull, 0);
        if (out_fd >= 0) {
            (void)dup2(out_fd, 1);
            (void)dup2(out_fd, 2);
        }
        (void)syscall(SYS_close_range, 3u, ~0u, 4u /* CLOSE_RANGE_CLOEXEC */);
        if (chdir(p.workdir) != 0)
            (void)chdir("/");
        const pid_t child = fork();
        if (child == 0) {
            if (go[0] >= 0) {
                char b;
                while (read(go[0], &b, 1) < 0 && errno == EINTR) {
                }
            }
            execve(p.program, const_cast<char* const*>(p.argv.argv),
                   const_cast<char* const*>(env.envp.data()));
            const int rec[2] = {2, errno};
            (void)!write(fds[1], rec, sizeof(rec));
            _exit(127);
        }
        const int rec[2] = {child > 0 ? 1 : 3, child > 0 ? static_cast<int>(child) : errno};
        (void)!write(fds[1], rec, sizeof(rec));
        _exit(0);
    }
    const int fork_errno = errno;
    close(fds[1]);
    if (go[0] >= 0)
        close(go[0]);
    if (devnull >= 0)
        close(devnull);
    if (out_fd >= 0 && out_fd != devnull)
        close(out_fd);
    if (middle < 0) {
        close(fds[0]);
        if (go[1] >= 0)
            close(go[1]);
        o.failure = launch_failure::spawn_error;
        o.error_number = fork_errno;
        report(o);
        return;
    }
    // The middle child exits at once: reaped here, no zombie.
    int status = 0;
    while (waitpid(middle, &status, 0) < 0 && errno == EINTR) {
    }
    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);
    slot->fd = fds[0];
    slot->got = 0;
    slot->outcome = o;
    slot->hold_fd = go[1];
    slot->scope_sent = false;
    // Bounded from the start: a pid record that never comes does not hold the app forever.
    slot->release_at_us = go[1] >= 0 ? monotonic_us() + k_scope_hold_us : 0;
}

void lx::shell::app_launcher::run_deadlines() {
    std::uint64_t now = 0;
    for (auto& pp : pipes_) {
        if (pp.fd < 0 || pp.hold_fd < 0)
            continue;
        if (!now)
            now = monotonic_us();
        if (now >= pp.release_at_us) {
            if (log_apps.enabled(lx::trace::level::debug)) {
                log_apps.debug("apps: {}: scope not ready in time — started outside it for now",
                               pp.outcome.id);
            }
            release_hold(pp);
        }
    }
    for (auto& u : units_) {
        if (!u.used || !u.deadline_us)
            continue;
        if (!now)
            now = monotonic_us();
        if (now < u.deadline_us)
            continue;
        // The call was answered (NoReply), so there is no slot left to cancel.
        if (u.scope_for) {
            release_hold(*u.scope_for);
            u = {};
            continue;
        }
        launch_outcome o{};
        copy_str(o.id, sizeof(o.id), u.launch ? u.launch->id : "");
        copy_str(o.name, sizeof(o.name), u.launch ? u.launch->name : "");
        copy_str(o.unit, sizeof(o.unit), u.unit);
        copy_str(o.detail, sizeof(o.detail), "no reply from systemd");
        o.failure = launch_failure::systemd_error;
        u = {};
        report(o);
    }
}

unsigned lx::shell::app_launcher::poll_fds(pollfd* out, unsigned cap, int& timeout_ms) const {
    unsigned n = 0;
#ifdef LUMEN_HAS_LOGIND
    auto add_bus = [&](void* b) {
        if (!b || n >= cap)
            return;
        auto* bus = static_cast<sd_bus*>(b);
        const int fd = sd_bus_get_fd(bus);
        const int ev = sd_bus_get_events(bus);
        if (fd >= 0 && ev >= 0) {
            out[n++] = {fd, static_cast<short>(ev), 0};
            std::uint64_t until = 0;
            if (sd_bus_get_timeout(bus, &until) >= 0 && until != UINT64_MAX) {
                timespec now{};
                clock_gettime(CLOCK_MONOTONIC, &now);
                const std::uint64_t now_us = static_cast<std::uint64_t>(now.tv_sec) * 1000000u +
                                             static_cast<std::uint64_t>(now.tv_nsec) / 1000u;
                const std::uint64_t ms = until > now_us ? (until - now_us + 999u) / 1000u : 0u;
                const int t = ms > 600000u ? 600000 : static_cast<int>(ms);
                if (timeout_ms < 0 || t < timeout_ms)
                    timeout_ms = t;
            }
        }
    };
    if (!shared_bus_)
        add_bus(bus_);
    add_bus(system_bus_);
#endif
    std::uint64_t next = UINT64_MAX;
    for (const auto& pp : pipes_)
        if (pp.fd >= 0 && pp.hold_fd >= 0 && pp.release_at_us < next)
            next = pp.release_at_us;
    for (const auto& u : units_)
        if (u.used && u.deadline_us && u.deadline_us < next)
            next = u.deadline_us;
    if (next != UINT64_MAX) {
        const std::uint64_t now = monotonic_us();
        const std::uint64_t ms = next > now ? (next - now + 999u) / 1000u : 0u;
        const int t = ms > 600000u ? 600000 : static_cast<int>(ms);
        if (timeout_ms < 0 || t < timeout_ms)
            timeout_ms = t;
    }
    for (const auto& pp : pipes_)
        if (pp.fd >= 0 && n < cap)
            out[n++] = {pp.fd, POLLIN, 0};
    return n;
}

void lx::shell::app_launcher::dispatch(std::span<const pollfd> fds) {
#ifdef LUMEN_HAS_LOGIND
    if (bus_ && !shared_bus_) {
        // The bus is processed every time: its timeouts (a call's reply deadline) are due
        // even without fd activity. (A shared bus is its owner's to process.)
        auto* bus = static_cast<sd_bus*>(bus_);
        for (int guard = 0; guard < 64; ++guard) {
            const int r = sd_bus_process(bus, nullptr);
            if (r <= 0) {
                if (r < 0) {
                    log_apps.warn("apps: user bus failed: {}", std::strerror(-r));
                    bus_lost();
                }
                break;
            }
        }
    }
    if (system_bus_) {
        auto* bus = static_cast<sd_bus*>(system_bus_);
        for (int guard = 0; guard < 64; ++guard) {
            const int r = sd_bus_process(bus, nullptr);
            if (r <= 0) {
                if (r < 0) {
                    // Without the system bus switcheroo-control's answer cannot be followed:
                    // what it said last stays, as GNOME's cached proxy property would.
                    log_apps.warn("apps: system bus failed: {}", std::strerror(-r));
                    close_system_bus();
                }
                break;
            }
        }
    }
#endif
    for (const pollfd& fd : fds) {
        if (!fd.revents)
            continue;
        for (auto& pp : pipes_) {
            if (pp.fd != fd.fd || pp.fd < 0)
                continue;
            for (;;) {
                const ssize_t r = read(pp.fd, pp.buf + pp.got, sizeof(pp.buf) - pp.got);
                if (r > 0) {
                    pp.got += static_cast<unsigned>(r);
                    if (pp.got < sizeof(pp.buf))
                        continue;
                    finish_pipe(pp);
                    break;
                }
                if (r < 0 && errno == EINTR)
                    continue;
                if (r < 0 && errno == EAGAIN)
                    break;
                finish_pipe(pp); // EOF: execve closed the last write end
                break;
            }
            // Scope path: the pid is known, the grandchild waits — move it into its scope.
            if (pp.fd >= 0 && pp.hold_fd >= 0 && !pp.scope_sent) {
                if (pipe_spawn_failed(pp.buf, pp.got))
                    release_hold(pp);
                else if (const int pid = pipe_pid(pp.buf, pp.got); pid > 0)
                    register_scope(pp, pid);
            }
        }
    }
    run_deadlines();
}

#ifdef LUMEN_HAS_LOGIND

struct lx::shell::app_launcher::events {
    static int job_removed(sd_bus_message* m, void* data, sd_bus_error*) {
        auto& l = *static_cast<app_launcher*>(data);
        std::uint32_t job_id = 0;
        const char* job = nullptr;
        const char* unit = nullptr;
        const char* result = nullptr;
        if (sd_bus_message_read(m, "uoss", &job_id, &job, &unit, &result) < 0 || !unit)
            return 0;
        for (auto& u : l.units_) {
            if (!u.used || std::strcmp(u.unit, unit) != 0)
                continue;
            if (u.scope_for || !u.launch) {
                // A scope: its process may go on (it is in the scope now, or never will
                // be); the pipe reports the launch.
                if (u.scope_for) {
                    release_hold(*u.scope_for);
                    if (!result || std::strcmp(result, "done") != 0)
                        u.scope_for->outcome.unit[0] = '\0'; // not in it
                }
                if (log_apps.enabled(lx::trace::level::debug) && result &&
                    std::strcmp(result, "done") != 0) {
                    log_apps.debug("apps: scope {}: {}", unit, result);
                }
                if (u.slot)
                    sd_bus_slot_unref(static_cast<sd_bus_slot*>(u.slot));
                u = {};
                return 0;
            }
            launch_outcome o{};
            copy_str(o.id, sizeof(o.id), u.launch ? u.launch->id : "");
            copy_str(o.name, sizeof(o.name), u.launch ? u.launch->name : "");
            copy_str(o.unit, sizeof(o.unit), u.unit);
            copy_str(o.detail, sizeof(o.detail), result ? result : "");
            o.failure = result && std::strcmp(result, "done") == 0 ? launch_failure::none
                                                                   : launch_failure::start_failed;
            if (u.slot)
                sd_bus_slot_unref(static_cast<sd_bus_slot*>(u.slot));
            u = {};
            l.report(o);
            return 0;
        }
        return 0;
    }

    static int started(sd_bus_message* m, void* data, sd_bus_error*) {
        auto* u = static_cast<pending_unit*>(data);
        app_launcher* l = u->owner;
        if (!l || !u->used)
            return 0;
        if (u->slot) {
            sd_bus_slot_unref(static_cast<sd_bus_slot*>(u->slot));
            u->slot = nullptr;
        }
        if (!sd_bus_message_is_method_error(m, nullptr)) {
            u->replied = true; // JobRemoved says how it ended
            return 0;
        }
        const sd_bus_error* err = sd_bus_message_get_error(m);
        const char* name = err && err->name ? err->name : "unknown";
        const start_error_class kind = classify_start_error(name);
        if (err && err->message && log_apps.enabled(lx::trace::level::debug)) {
            log_apps.debug("apps: StartTransientUnit {}: {}: {}", u->unit, name, err->message);
        }
        if (kind == start_error_class::unknown_outcome) {
            // The call timed out, but systemd may still run it: never launched a second
            // time. JobRemoved can still report it; past the grace it counts as failed (a
            // scope's process is released at its hold deadline anyway).
            u->replied = true;
            u->deadline_us = monotonic_us() + k_no_reply_grace_us;
            return 0;
        }
        if (u->scope_for || !u->launch) {
            // A scope: the process goes on without it; its pipe reports the launch.
            if (u->scope_for) {
                release_hold(*u->scope_for);
                u->scope_for->outcome.unit[0] = '\0';
            }
            if (kind == start_error_class::no_systemd)
                l->systemd_gone(name);
            *u = {};
            u->owner = l;
            return 0;
        }
        if (kind == start_error_class::no_systemd || kind == start_error_class::too_old) {
            // Nothing was created. No systemd --user: this launch, and every later one, by
            // double fork. A manager without ExitType/Type=exec (older than its Version
            // claimed): as a scope from now on.
            std::unique_ptr<prepared_launch> launch = std::move(u->launch);
            const std::string token = u->token;
            const std::string display = u->display;
            *u = {};
            u->owner = l;
            if (kind == start_error_class::no_systemd) {
                l->systemd_gone(name);
            } else if (l->mode_ != systemd_launch_mode::scope) {
                l->mode_ = systemd_launch_mode::scope;
                log_apps.info("apps: systemd --user refused the service properties — launching "
                              "into transient scopes");
            }
            if (launch)
                l->start_fork(*launch, token, display, kind == start_error_class::too_old);
            return 0;
        }
        launch_outcome o{};
        copy_str(o.id, sizeof(o.id), u->launch ? u->launch->id : "");
        copy_str(o.name, sizeof(o.name), u->launch ? u->launch->name : "");
        copy_str(o.unit, sizeof(o.unit), u->unit);
        copy_str(o.detail, sizeof(o.detail), name);
        o.failure = launch_failure::systemd_error;
        *u = {};
        u->owner = l;
        l->report(o);
        return 0;
    }

    /// Manager.Version, asked for when the bus was opened: launches already started as
    /// services meanwhile fall back on their own if the manager is older (PropertyReadOnly).
    static int version_read(sd_bus_message* m, void* user, sd_bus_error*) {
        auto* l = static_cast<app_launcher*>(user);
        l->version_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(l->version_slot_));
        const char* version = nullptr;
        const sd_bus_error* err = sd_bus_message_get_error(m);
        if (err) {
            if (err->name && classify_start_error(err->name) == start_error_class::no_systemd)
                l->systemd_gone(err->name);
        } else if (sd_bus_message_read(m, "v", "s", &version) < 0) {
            version = nullptr;
        }
        if (version && l->mode_ == systemd_launch_mode::service)
            l->mode_ = launch_mode_for_version(version);
        if (!l->no_systemd_)
            log_apps.log(l->mode_ == systemd_launch_mode::service ? lx::trace::level::debug
                                                                  : lx::trace::level::info,
                         "apps: systemd --user {}: {}",
                         version ? version : (err && err->name ? err->name : "version unknown"),
                         l->mode_ == systemd_launch_mode::service
                             ? "one transient service per launch"
                             : "one transient scope per launch (no ExitType=cgroup before 250)");
        return 0;
    }

    static int subscribed(sd_bus_message* m, void*, sd_bus_error*) {
        if (sd_bus_message_is_method_error(m, nullptr)) {
            const sd_bus_error* err = sd_bus_message_get_error(m);
            log_apps.debug("apps: systemd Subscribe failed: {}",
                           err && err->name ? err->name : "?");
        }
        return 0;
    }

    // ── switcheroo-control (system bus) ──

    static int gpus_read(sd_bus_message* m, void* user, sd_bus_error*) {
        auto* l = static_cast<app_launcher*>(user);
        l->gpus_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(l->gpus_slot_));
        if (const sd_bus_error* err = sd_bus_message_get_error(m)) {
            // Not installed or not running (ServiceUnknown, NameHasNoOwner): DRI_PRIME.
            if (!l->have_switcheroo_ && !l->offload_env_.empty())
                log_apps.info("apps: {} GPUs, no switcheroo-control ({}): apps that prefer the "
                              "non-default one get {}",
                              l->render_nodes_, err->name ? err->name : "?",
                              l->offload_env_.front());
            l->set_switcheroo(nullptr);
            return 0;
        }
        std::vector<switcheroo_gpu> gpus;
        if (sd_bus_message_enter_container(m, 'v', "aa{sv}") <= 0 ||
            !read_switcheroo_gpus(m, gpus)) {
            log_apps.warn("apps: switcheroo-control's GPUs are not aa{{sv}}: using DRI_PRIME");
            l->set_switcheroo(nullptr);
            return 0;
        }
        l->set_switcheroo(&gpus);
        return 0;
    }

    static int gpus_changed(sd_bus_message* m, void* user, sd_bus_error*) {
        // PropertiesChanged(s interface, a{sv} changed, as invalidated): asked again when
        // GPUs is among either (a GPU came or went).
        const char* iface = nullptr;
        if (sd_bus_message_read(m, "s", &iface) < 0)
            return 0;
        bool gpus = false;
        if (sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
            while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
                const char* key = nullptr;
                if (sd_bus_message_read(m, "s", &key) < 0 || sd_bus_message_skip(m, "v") < 0)
                    return 0;
                gpus = gpus || std::strcmp(key, "GPUs") == 0;
                (void)sd_bus_message_exit_container(m);
            }
            (void)sd_bus_message_exit_container(m);
        }
        const char* name = nullptr;
        if (sd_bus_message_enter_container(m, 'a', "s") > 0) {
            while (sd_bus_message_read(m, "s", &name) > 0)
                gpus = gpus || std::strcmp(name, "GPUs") == 0;
            (void)sd_bus_message_exit_container(m);
        }
        if (gpus)
            static_cast<app_launcher*>(user)->query_switcheroo();
        return 0;
    }

    static int switcheroo_owner(sd_bus_message* m, void* user, sd_bus_error*) {
        // NameOwnerChanged(name, old, new) for net.hadess.SwitcherooControl only (arg0).
        const char *name = nullptr, *before = nullptr, *after = nullptr;
        if (sd_bus_message_read(m, "sss", &name, &before, &after) < 0)
            return 0;
        auto* l = static_cast<app_launcher*>(user);
        if (after && *after)
            l->query_switcheroo();
        else
            l->set_switcheroo(nullptr);
        return 0;
    }
};

bool lx::shell::read_switcheroo_gpus(void* msg, std::vector<switcheroo_gpu>& out) {
    static constexpr std::size_t k_max_gpus = 16;
    auto* m = static_cast<sd_bus_message*>(msg);
    out.clear();
    if (sd_bus_message_enter_container(m, 'a', "a{sv}") <= 0)
        return false;
    for (;;) {
        int r = sd_bus_message_enter_container(m, 'a', "{sv}");
        if (r < 0)
            return false;
        if (r == 0)
            break;
        switcheroo_gpu g;
        while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
            const char* key = nullptr;
            if (sd_bus_message_read(m, "s", &key) < 0)
                return false;
            const std::string_view k{key};
            const char* type = nullptr;
            if (sd_bus_message_peek_type(m, nullptr, &type) < 0 || !type)
                return false;
            const std::string_view t{type};
            if (k == "Name" && t == "s") {
                const char* v = nullptr;
                if (sd_bus_message_read(m, "v", "s", &v) < 0)
                    return false;
                g.name = v;
            } else if ((k == "Default" || k == "Discrete") && t == "b") {
                int v = 0;
                if (sd_bus_message_read(m, "v", "b", &v) < 0)
                    return false;
                (k == "Default" ? g.is_default : g.discrete) = v != 0;
            } else if (k == "Environment" && t == "as") {
                if (sd_bus_message_enter_container(m, 'v', "as") <= 0 ||
                    sd_bus_message_enter_container(m, 'a', "s") <= 0)
                    return false;
                const char* v = nullptr;
                while ((r = sd_bus_message_read(m, "s", &v)) > 0)
                    if (g.environment.size() < 64)
                        g.environment.emplace_back(v);
                if (r < 0 || sd_bus_message_exit_container(m) < 0 ||
                    sd_bus_message_exit_container(m) < 0)
                    return false;
            } else if (sd_bus_message_skip(m, "v") < 0) {
                return false;
            }
            if (sd_bus_message_exit_container(m) < 0)
                return false;
        }
        if (r < 0 || sd_bus_message_exit_container(m) < 0)
            return false;
        if (out.size() < k_max_gpus)
            out.push_back(std::move(g));
    }
    return sd_bus_message_exit_container(m) >= 0;
}

void lx::shell::app_launcher::probe_gpus() {
    const unsigned nodes = count_render_nodes("/dev/dri");
    if (nodes < 2) {
        probe_gpus(nodes, nullptr);
        log_apps.debug("apps: {} render node(s): no GPU to offload to", nodes);
        return;
    }
    sd_bus* bus = nullptr;
    if (const int r = sd_bus_open_system_with_description(&bus, "lumen-shell-gpu"); r < 0) {
        log_apps.info("apps: {} GPUs, no system bus ({}): DRI_PRIME=1 for the non-default one",
                      nodes, std::strerror(-r));
        probe_gpus(nodes, nullptr);
        return;
    }
    probe_gpus(nodes, bus);
    sd_bus_unref(bus); // probe_gpus took its own reference
}

void lx::shell::app_launcher::probe_gpus(unsigned render_nodes, void* system_bus) {
    close_system_bus();
    render_nodes_ = render_nodes;
    if (!system_bus || render_nodes < 2) {
        set_switcheroo(nullptr);
        return;
    }
    // Until switcheroo-control answers (or when it turns out not to be there): DRI_PRIME=1.
    have_switcheroo_ = false;
    (void)choose_offload_env(nullptr, render_nodes, offload_env_);
    auto* bus = sd_bus_ref(static_cast<sd_bus*>(system_bus));
    system_bus_ = bus;
    // Matched before asking, so a change between the answer and the match is not missed.
    // The rules name switcheroo alone: the shell wakes for nothing else on the system bus.
    sd_bus_slot* slot = nullptr;
    if (sd_bus_add_match_async(bus, &slot,
                               "type='signal',sender='net.hadess.SwitcherooControl',"
                               "path='/net/hadess/SwitcherooControl',"
                               "interface='org.freedesktop.DBus.Properties',"
                               "member='PropertiesChanged',arg0='net.hadess.SwitcherooControl'",
                               events::gpus_changed, nullptr, this) >= 0)
        gpus_changed_slot_ = slot;
    slot = nullptr;
    if (sd_bus_add_match_async(bus, &slot,
                               "type='signal',sender='org.freedesktop.DBus',"
                               "path='/org/freedesktop/DBus',interface='org.freedesktop.DBus',"
                               "member='NameOwnerChanged',arg0='net.hadess.SwitcherooControl'",
                               events::switcheroo_owner, nullptr, this) >= 0)
        switcheroo_owner_slot_ = slot;
    query_switcheroo();
}

void lx::shell::app_launcher::query_switcheroo() {
    if (!system_bus_)
        return;
    gpus_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(gpus_slot_));
    sd_bus_slot* slot = nullptr;
    if (sd_bus_call_method_async(static_cast<sd_bus*>(system_bus_), &slot,
                                 "net.hadess.SwitcherooControl", "/net/hadess/SwitcherooControl",
                                 "org.freedesktop.DBus.Properties", "Get", events::gpus_read, this,
                                 "ss", "net.hadess.SwitcherooControl", "GPUs") >= 0)
        gpus_slot_ = slot;
}

void lx::shell::app_launcher::close_system_bus() {
    gpus_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(gpus_slot_));
    gpus_changed_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(gpus_changed_slot_));
    switcheroo_owner_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(switcheroo_owner_slot_));
    if (system_bus_)
        sd_bus_flush_close_unref(static_cast<sd_bus*>(system_bus_));
    system_bus_ = nullptr;
}

bool lx::shell::app_launcher::open_bus() {
    if (bus_)
        return true;
    sd_bus* bus = nullptr;
    int r = 0;
    if (shared_bus_) {
        bus = sd_bus_ref(static_cast<sd_bus*>(shared_bus_));
    } else {
        r = sd_bus_open_user_with_description(&bus, "lumen-shell-launch");
        if (r < 0) {
            systemd_gone(std::strerror(-r));
            return false;
        }
    }
    // Manager.Version decides service or scope (ExitType=cgroup is 250's), asked for without
    // waiting: until it answers launches are services, and a manager too old for one refuses
    // the start with PropertyReadOnly, which retries it as a scope (`events::started`).
    // No systemd --user at all shows the same way, as the first start's error.
    sd_bus_slot* version = nullptr;
    if (sd_bus_call_method_async(bus, &version, "org.freedesktop.systemd1",
                                 "/org/freedesktop/systemd1", "org.freedesktop.DBus.Properties",
                                 "Get", events::version_read, this, "ss",
                                 "org.freedesktop.systemd1.Manager", "Version") >= 0)
        version_slot_ = version;
    bus_ = bus;
    sd_bus_slot* match = nullptr;
    if (sd_bus_match_signal_async(bus, &match, "org.freedesktop.systemd1",
                                  "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager",
                                  "JobRemoved", events::job_removed, nullptr, this) >= 0)
        match_slot_ = match;
    sd_bus_slot* sub = nullptr;
    // JobRemoved is only emitted while someone is subscribed.
    if (sd_bus_call_method_async(bus, &sub, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                                 "org.freedesktop.systemd1.Manager", "Subscribe",
                                 events::subscribed, this, "") >= 0)
        sub_slot_ = sub;
    return true;
}

bool lx::shell::app_launcher::start_unit(const prepared_launch& p, std::string_view token,
                                         std::string_view display) {
    if (!bus_)
        return false;
    pending_unit* u = nullptr;
    for (auto& cand : units_)
        if (!cand.used) {
            u = &cand;
            break;
        }
    if (!u)
        return false; // sixteen starts in flight: this one by fork
    unsigned char rnd[16];
    if (getrandom(rnd, sizeof(rnd), 0) != static_cast<ssize_t>(sizeof(rnd)))
        return false;
    char unit[256];
    (void)make_unit_name(p.id, rnd, unit);

    launch_env env;
    const bool unset_vulkan_disable = build_launch_env_with_vulkan_restore(
        environ, {display, token, gpu_env(p)}, env, shell_vulkan_restore);
    auto* bus = static_cast<sd_bus*>(bus_);
    sd_bus_message* m = nullptr;
    int r = sd_bus_message_new_method_call(bus, &m, "org.freedesktop.systemd1",
                                           "/org/freedesktop/systemd1",
                                           "org.freedesktop.systemd1.Manager", "StartTransientUnit");
    // A failure in the middle of building leaves r < 0; checked once at the end.
    auto chk = [&](int v) {
        if (r >= 0 && v < 0)
            r = v;
    };
    if (r >= 0) {
        chk(sd_bus_message_append(m, "ss", unit, "fail"));
        chk(sd_bus_message_open_container(m, 'a', "(sv)"));
        chk(sd_bus_message_append(m, "(sv)", "Description", "s", p.name));
        if (p.source_path[0])
            chk(sd_bus_message_append(m, "(sv)", "SourcePath", "s", p.source_path));
        chk(sd_bus_message_append(m, "(sv)", "Type", "s", "exec"));
        chk(sd_bus_message_append(m, "(sv)", "ExitType", "s", "cgroup"));
        chk(sd_bus_message_append(m, "(sv)", "Slice", "s", "app.slice"));
        chk(sd_bus_message_append(m, "(sv)", "CollectMode", "s", "inactive-or-failed"));
        chk(sd_bus_message_append(m, "(sv)", "WorkingDirectory", "s", p.workdir));
        // Environment: the full launch environment (KDE does the same).
        chk(sd_bus_message_open_container(m, 'r', "sv"));
        chk(sd_bus_message_append(m, "s", "Environment"));
        chk(sd_bus_message_open_container(m, 'v', "as"));
        chk(sd_bus_message_open_container(m, 'a', "s"));
        for (const std::string& v : env.vars)
            chk(sd_bus_message_append(m, "s", v.c_str()));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        // The manager's own environment is merged under ours: strip what must not reach
        // the app from there too (DISPLAY: Lumen has no XWayland).
        chk(sd_bus_message_open_container(m, 'r', "sv"));
        chk(sd_bus_message_append(m, "s", "UnsetEnvironment"));
        chk(sd_bus_message_open_container(m, 'v', "as"));
        chk(sd_bus_message_open_container(m, 'a', "s"));
        chk(sd_bus_message_append(m, "s", "DISPLAY"));
        chk(sd_bus_message_append(m, "s", k_shell_vulkan_disable));
        if (unset_vulkan_disable)
            chk(sd_bus_message_append(m, "s", k_vulkan_disable));
        if (token.empty()) {
            chk(sd_bus_message_append(m, "s", "XDG_ACTIVATION_TOKEN"));
            chk(sd_bus_message_append(m, "s", "DESKTOP_STARTUP_ID"));
        }
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        // ExecStart: [(path, argv, ignore-failure=false)].
        chk(sd_bus_message_open_container(m, 'r', "sv"));
        chk(sd_bus_message_append(m, "s", "ExecStart"));
        chk(sd_bus_message_open_container(m, 'v', "a(sasb)"));
        chk(sd_bus_message_open_container(m, 'a', "(sasb)"));
        chk(sd_bus_message_open_container(m, 'r', "sasb"));
        chk(sd_bus_message_append(m, "s", p.program));
        chk(sd_bus_message_append_strv(m, const_cast<char**>(p.argv.argv)));
        chk(sd_bus_message_append(m, "b", 0));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_close_container(m)); // properties
        chk(sd_bus_message_append(m, "a(sa(sv))", 0));
    }
    sd_bus_slot* slot = nullptr;
    if (r >= 0)
        r = sd_bus_call_async(bus, &slot, m, events::started, u, 0);
    sd_bus_message_unref(m);
    if (r < 0) {
        log_apps.warn("apps: StartTransientUnit not sent: {}", std::strerror(-r));
        return false;
    }
    u->owner = this;
    u->used = true;
    u->replied = false;
    copy_str(u->unit, sizeof(u->unit), unit);
    u->launch = std::make_unique<prepared_launch>(p);
    // argv points into the original's buffer: re-point it into the copy.
    for (unsigned i = 0; i < u->launch->argv.argc; ++i)
        u->launch->argv.argv[i] = u->launch->argv.buf + (p.argv.argv[i] - p.argv.buf);
    u->token.assign(token);
    u->display.assign(display);
    u->slot = slot;
    return true;
}

void lx::shell::app_launcher::register_scope(pending_pipe& pp, int pid) {
    pp.scope_sent = true;
    pending_unit* u = nullptr;
    for (auto& cand : units_)
        if (!cand.used) {
            u = &cand;
            break;
        }
    unsigned char rnd[16];
    if (!bus_ || !u || getrandom(rnd, sizeof(rnd), 0) != static_cast<ssize_t>(sizeof(rnd))) {
        release_hold(pp);
        return;
    }
    char unit[256];
    (void)make_scope_name(pp.outcome.id, rnd, unit);
    auto* bus = static_cast<sd_bus*>(bus_);
    sd_bus_message* m = nullptr;
    int r = sd_bus_message_new_method_call(bus, &m, "org.freedesktop.systemd1",
                                           "/org/freedesktop/systemd1",
                                           "org.freedesktop.systemd1.Manager", "StartTransientUnit");
    auto chk = [&](int v) {
        if (r >= 0 && v < 0)
            r = v;
    };
    if (r >= 0) {
        // Only properties every systemd with transient scopes knows.
        chk(sd_bus_message_append(m, "ss", unit, "fail"));
        chk(sd_bus_message_open_container(m, 'a', "(sv)"));
        chk(sd_bus_message_append(m, "(sv)", "Description", "s", pp.outcome.name));
        chk(sd_bus_message_append(m, "(sv)", "Slice", "s", "app.slice"));
        chk(sd_bus_message_append(m, "(sv)", "PIDs", "au", 1, static_cast<std::uint32_t>(pid)));
        chk(sd_bus_message_close_container(m));
        chk(sd_bus_message_append(m, "a(sa(sv))", 0));
    }
    sd_bus_slot* slot = nullptr;
    if (r >= 0)
        r = sd_bus_call_async(bus, &slot, m, events::started, u, 0);
    sd_bus_message_unref(m);
    if (r < 0) {
        release_hold(pp);
        return;
    }
    u->owner = this;
    u->used = true;
    u->replied = false;
    copy_str(u->unit, sizeof(u->unit), unit);
    u->scope_for = &pp;
    u->slot = slot;
    copy_str(pp.outcome.unit, sizeof(pp.outcome.unit), unit);
}

lx::shell::app_launcher::~app_launcher() {
    for (auto& pp : pipes_)
        release_hold(pp);
    for (auto& u : units_)
        if (u.slot)
            sd_bus_slot_unref(static_cast<sd_bus_slot*>(u.slot));
    if (match_slot_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(match_slot_));
    if (sub_slot_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(sub_slot_));
    if (version_slot_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(version_slot_));
    close_system_bus();
    if (bus_ && shared_bus_)
        sd_bus_unref(static_cast<sd_bus*>(bus_));
    else if (bus_)
        sd_bus_flush_close_unref(static_cast<sd_bus*>(bus_));
    for (auto& pp : pipes_)
        if (pp.fd >= 0)
            close(pp.fd);
}

void lx::shell::app_launcher::bus_lost() {
    if (!bus_)
        return;
    for (auto& u : units_)
        if (u.used && u.slot)
            u.slot = sd_bus_slot_unref(static_cast<sd_bus_slot*>(u.slot));
    match_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(match_slot_));
    sub_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(sub_slot_));
    version_slot_ = sd_bus_slot_unref(static_cast<sd_bus_slot*>(version_slot_));
    if (shared_bus_)
        sd_bus_unref(static_cast<sd_bus*>(bus_));
    else
        sd_bus_flush_close_unref(static_cast<sd_bus*>(bus_));
    bus_ = nullptr;
    shared_bus_ = nullptr; // the next launch opens its own connection
    // Launches still waiting for systemd: their outcome is unknown. A held process goes on
    // without its scope (its pipe reports it).
    for (auto& u : units_)
        if (u.used && u.scope_for) {
            release_hold(*u.scope_for);
            u = {};
        }
    for (auto& u : units_)
        if (u.used) {
            launch_outcome o{};
            copy_str(o.id, sizeof(o.id), u.launch ? u.launch->id : "");
            copy_str(o.name, sizeof(o.name), u.launch ? u.launch->name : "");
            copy_str(o.unit, sizeof(o.unit), u.unit);
            copy_str(o.detail, sizeof(o.detail), "bus connection lost");
            o.failure = launch_failure::systemd_error;
            u = {};
            report(o);
        }
}

#else // !LUMEN_HAS_LOGIND

struct lx::shell::app_launcher::events {};

bool lx::shell::app_launcher::open_bus() {
    systemd_gone("built without libsystemd");
    return false;
}
bool lx::shell::app_launcher::start_unit(const prepared_launch&, std::string_view,
                                         std::string_view) {
    return open_bus();
}
void lx::shell::app_launcher::register_scope(pending_pipe& pp, int) { release_hold(pp); }
bool lx::shell::read_switcheroo_gpus(void*, std::vector<switcheroo_gpu>& out) {
    out.clear();
    return false;
}
void lx::shell::app_launcher::probe_gpus() {
    probe_gpus(count_render_nodes("/dev/dri"), nullptr);
}
void lx::shell::app_launcher::probe_gpus(unsigned render_nodes, void*) {
    render_nodes_ = render_nodes;
    set_switcheroo(nullptr);
}
void lx::shell::app_launcher::query_switcheroo() {}
void lx::shell::app_launcher::close_system_bus() {}
lx::shell::app_launcher::~app_launcher() {
    for (auto& pp : pipes_) {
        release_hold(pp);
        if (pp.fd >= 0)
            close(pp.fd);
    }
}
void lx::shell::app_launcher::bus_lost() {}

#endif
