module;

#ifdef LUMEN_HAS_LOGIND
#include <string.h>
#include <time.h>
#include <systemd/sd-bus.h>
#endif

module lx.shell.panel;

import std;
import lx.foundation;
import lx.trace;
import lx.shell.shared;
import :shell_link;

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
    log_link.info("launcher link open on {} launcher_open={}", shell_, launcher_open_ ? 1 : 0);
    return true;
}

void shell_link::detach() {
#ifdef LUMEN_HAS_LOGIND
    if (failed_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(failed_));
    if (props_)
        sd_bus_slot_unref(static_cast<sd_bus_slot*>(props_));
    failed_ = props_ = nullptr;
#endif
    bus_ = nullptr;
    shell_[0] = '\0';
    notice_[0] = '\0';
    launcher_open_ = false;
    last_discover_ns_ = 0;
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
